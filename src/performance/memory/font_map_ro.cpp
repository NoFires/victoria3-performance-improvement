#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include "font_map_ro.hpp"
#include <MinHook.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

using namespace v3::font_map_ro;

struct EngineAlloc {
    void* const* vtbl;
};

using AllocDtorFn = void*(WINAPI*)(void* self, std::uint32_t flags);
using AllocFn = void*(WINAPI*)(void* self, std::size_t size);
using FreeFn = void(WINAPI*)(void* self, void* ptr);

unsigned char* g_base = nullptr;
std::uintptr_t g_image = 0;
EngineAlloc* g_orig_alloc = nullptr;
bool g_installed = false;

// Referenced by the naked asm thunk at kRvaFontAllocHook (0x3ab0cd8).
extern "C" {
void* g_font_map_ro_orig_3ab0cd8 = nullptr;
void* g_font_map_ro_done_3ab0d02 = nullptr;
}

FontMapTable g_table{};

std::atomic<std::uint64_t> g_mapped{0};
std::atomic<std::uint64_t> g_unmapped{0};
std::atomic<std::uint64_t> g_fallbacks{0};
std::atomic<std::uint64_t> g_sharing_denied{0};
std::atomic<std::uint64_t> g_mapped_bytes{0};
std::atomic<std::uint64_t> g_delegate_frees{0};

void* WINAPI custom_dtor(void* self, std::uint32_t) noexcept { return self; }

void* WINAPI custom_alloc(void*, std::size_t size) noexcept {
    if (!g_orig_alloc || !g_orig_alloc->vtbl) return nullptr;
    auto fn = reinterpret_cast<AllocFn>(g_orig_alloc->vtbl[1]);
    return fn ? fn(g_orig_alloc, size) : nullptr;
}

void WINAPI custom_free(void*, void* ptr) noexcept {
    if (!ptr) return;
    if (g_table.unmap(ptr)) {
        g_unmapped.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    if (g_orig_alloc && g_orig_alloc->vtbl) {
        auto fn = reinterpret_cast<FreeFn>(g_orig_alloc->vtbl[2]);
        if (fn) {
            g_delegate_frees.fetch_add(1u, std::memory_order_relaxed);
            fn(g_orig_alloc, ptr);
        }
    }
}

bool WINAPI custom_slot3(void*) noexcept { return false; }

void* const g_font_alloc_vtbl[4] = {
    reinterpret_cast<void*>(&custom_dtor),
    reinterpret_cast<void*>(&custom_alloc),
    reinterpret_cast<void*>(&custom_free),
    reinterpret_cast<void*>(&custom_slot3),
};

EngineAlloc g_font_unmap_alloc{g_font_alloc_vtbl};

template <class T>
bool safe_read(std::uintptr_t addr, T& out) noexcept {
    if (!addr) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(addr),
                             &out, sizeof(T), &got) != FALSE && got == sizeof(T);
}

bool safe_read_bytes(std::uintptr_t addr, void* out, std::size_t len) noexcept {
    if (!addr || !out || len == 0u) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(addr),
                             out, len, &got) != FALSE && got == len;
}

bool match_sig(const unsigned char* base, std::uintptr_t rva, const char* hex24) noexcept {
    unsigned char expected[24]{};
    auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (int i = 0; i < 24; ++i) {
        const int hi = hex_val(hex24[i * 2]);
        const int lo = hex_val(hex24[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        expected[i] = static_cast<unsigned char>((hi << 4) | lo);
    }
    return std::memcmp(base + rva, expected, 24) == 0;
}

bool parse_enabled(bool default_enabled) noexcept {
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA("V3PERF_FONT_MAP_RO", buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf)) {
        if (buf[0] == '0' && buf[1] == '\0') return false;
        if (buf[0] == '1' && buf[1] == '\0') return true;
    }
    if (!default_enabled) return false;
    return !has_debug_mode_flag(GetCommandLineW());
}

// Called from naked asm stub at 0x3ab0cd8 (while 0x5d3efd0 spinlock is held).
// Never calls engine VFS functions; [rsp+0x40] already holds the UTF-8 real OS path.
// Returns 1 iff arr was filled with a read-only file mapping (caller jumps to 0x3ab0d02).
extern "C" std::uint8_t font_map_ro_try(const MsvcString* path_ptr,
                                        std::int64_t size,
                                        PodArrayU8* arr) noexcept {
    if (!g_base || !g_orig_alloc || !path_ptr || !arr) return 0u;
    if (size <= 0 || size > INT32_MAX) return 0u;

    ULONG_PTR stack_low = 0, stack_high = 0;
    GetCurrentThreadStackLimits(&stack_low, &stack_high);
    const auto p_addr = reinterpret_cast<std::uintptr_t>(path_ptr);
    if (p_addr < stack_low || p_addr + sizeof(MsvcString) > stack_high) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    PodArrayU8 cur{};
    if (!safe_read(reinterpret_cast<std::uintptr_t>(arr), cur) ||
        cur.data != nullptr || cur.capacity != 0 || cur.size != 0 ||
        reinterpret_cast<std::uintptr_t>(cur.allocator) != g_image + kRvaDefaultAlloc) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    MsvcString raw{};
    if (!safe_read(p_addr, raw) || raw.len == 0u || raw.len >= kMaxPathUtf8 || raw.cap < raw.len) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    char utf8[kMaxPathUtf8]{};
    if (raw.cap > 15u) {
        if (!safe_read_bytes(reinterpret_cast<std::uintptr_t>(raw.storage.heap_ptr), utf8, raw.len)) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
    } else {
        std::memcpy(utf8, raw.storage.inline_buf, raw.len);
    }
    if (std::memchr(utf8, '\0', raw.len) != nullptr) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    wchar_t wpath[kMaxPathWide]{};
    const int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                       utf8, static_cast<int>(raw.len),
                                       wpath, static_cast<int>(kMaxPathWide - 1u));
    if (wn <= 0 || static_cast<std::size_t>(wn) >= kMaxPathWide) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }
    wpath[wn] = L'\0';

    DWORD err = 0;
    void* view = map_file_ro_into_table(wpath, size, g_table, &err);
    if (!view) {
        if (err == ERROR_SHARING_VIOLATION) {
            g_sharing_denied.fetch_add(1u, std::memory_order_relaxed);
        }
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    arr->data = view;
    arr->capacity = static_cast<std::int32_t>(size);
    arr->size = static_cast<std::int32_t>(size);
    arr->allocator = &g_font_unmap_alloc;
    g_mapped.fetch_add(1u, std::memory_order_relaxed);
    g_mapped_bytes.fetch_add(static_cast<std::uint64_t>(size), std::memory_order_relaxed);
    return 1u;
}

// Entry: orig_rsp = rbp + 8, so [orig_rsp + 0x40] == [rbp + 0x48].
// Preserves eflags and ALL GPRs (notably edi = 0xffffffff, rsi, rbx, rbp, r12..r15).
__attribute__((naked)) void font_alloc_detour() {
    __asm__ volatile(
        "pushq %rbp\n\t"
        "movq  %rsp, %rbp\n\t"
        "pushfq\n\t"
        "pushq %rax\n\t"
        "pushq %rbx\n\t"
        "pushq %rcx\n\t"
        "pushq %rdx\n\t"
        "pushq %rsi\n\t"
        "pushq %rdi\n\t"
        "pushq %r8\n\t"
        "pushq %r9\n\t"
        "pushq %r10\n\t"
        "pushq %r11\n\t"
        "pushq %r12\n\t"
        "pushq %r13\n\t"
        "pushq %r14\n\t"
        "pushq %r15\n\t"
        "leaq  72(%rbp), %rcx\n\t"
        "movq  %r12, %rdx\n\t"
        "movq  %r15, %r8\n\t"
        "andq  $-16, %rsp\n\t"
        "subq  $32, %rsp\n\t"
        "call  font_map_ro_try\n\t"
        "testb %al, %al\n\t"
        "leaq  -120(%rbp), %rsp\n\t"
        "popq  %r15\n\t"
        "popq  %r14\n\t"
        "popq  %r13\n\t"
        "popq  %r12\n\t"
        "popq  %r11\n\t"
        "popq  %r10\n\t"
        "popq  %r9\n\t"
        "popq  %r8\n\t"
        "popq  %rdi\n\t"
        "popq  %rsi\n\t"
        "popq  %rdx\n\t"
        "popq  %rcx\n\t"
        "popq  %rbx\n\t"
        "popq  %rax\n\t"
        "jnz   1f\n\t"
        "popfq\n\t"
        "popq  %rbp\n\t"
        "jmp   *g_font_map_ro_orig_3ab0cd8(%rip)\n\t"
        "1:\n\t"
        "popfq\n\t"
        "popq  %rbp\n\t"
        "jmp   *g_font_map_ro_done_3ab0d02(%rip)\n\t");
}

}  // namespace

namespace v3::font_map_ro {

bool prepare(unsigned char* base, bool enabled) noexcept {
    if (g_installed || !base || !parse_enabled(enabled)) return true;

    if (!match_sig(base, kRvaFontLoad,      "48895c2408488974241848897c2420554154415541564157") ||
        !match_sig(base, kRvaFontAllocHook, "453b670c7e0b418bd4498bcfe807b2d9fc4589670c4d85e4") ||
        !match_sig(base, kRvaFontAllocDone, "33db8bc38bd34885f6740af0ff460c498bc7488bd6498945") ||
        !match_sig(base, kRvaFontDtor,      "40534883ec20488b5110488bd94885d27420c7411c000000")) {
        return true;
    }

    auto* orig_alloc = reinterpret_cast<EngineAlloc*>(base + kRvaDefaultAlloc);
    if (!orig_alloc->vtbl || !orig_alloc->vtbl[1] || !orig_alloc->vtbl[2]) {
        return true;
    }

    g_base = base;
    g_image = reinterpret_cast<std::uintptr_t>(base);
    g_orig_alloc = orig_alloc;
    g_font_map_ro_done_3ab0d02 = base + kRvaFontAllocDone;

    if (MH_CreateHook(base + kRvaFontAllocHook,
                      reinterpret_cast<void*>(&font_alloc_detour),
                      &g_font_map_ro_orig_3ab0cd8) != MH_OK) {
        g_font_map_ro_orig_3ab0cd8 = nullptr;
        g_font_map_ro_done_3ab0d02 = nullptr;
        g_orig_alloc = nullptr;
        g_base = nullptr;
        g_image = 0;
        return true;
    }

    g_installed = true;
    return true;
}

Counters stats() noexcept {
    return Counters{
        g_mapped.load(std::memory_order_relaxed),
        g_unmapped.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_sharing_denied.load(std::memory_order_relaxed),
        g_mapped_bytes.load(std::memory_order_relaxed),
        g_delegate_frees.load(std::memory_order_relaxed),
    };
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (!buf || cap == 0u) return 0u;
    const Counters c = stats();
    const int n = std::snprintf(
        buf, cap,
        "[font_map_ro] installed=%d mapped=%llu unmapped=%llu fallbacks=%llu "
        "sharing_denied=%llu mapped_bytes=%llu delegate_frees=%llu\n",
        g_installed ? 1 : 0,
        static_cast<unsigned long long>(c.mapped),
        static_cast<unsigned long long>(c.unmapped),
        static_cast<unsigned long long>(c.fallbacks),
        static_cast<unsigned long long>(c.sharing_denied),
        static_cast<unsigned long long>(c.mapped_bytes),
        static_cast<unsigned long long>(c.delegate_frees));
    return n > 0 ? std::min<std::size_t>(static_cast<std::size_t>(n), cap - 1u) : 0u;
}

}  // namespace v3::font_map_ro
