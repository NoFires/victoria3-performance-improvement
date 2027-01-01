#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>

#include "token_lookup_fast.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace v3::token_lookup_fast {
namespace {

using TokenGetStringFn = const void*(WINAPI*)(std::int32_t id);
using WriteIndentFn = void(WINAPI*)(void* writer);

TokenSideCache g_cache{};
TokenGetStringFn g_orig_token_get{nullptr};
WriteIndentFn g_orig_write_indent{nullptr};
bool g_enabled{false};
bool g_tok_hooked{false};
bool g_ind_hooked{false};

#ifdef V3_PROFILE
// Cache-line-striped counters to avoid cross-thread contention even in profile builds.
constexpr std::size_t kStripes = 16u;
struct alignas(64) Stripe {
    std::atomic<unsigned long long> tok_hits{0};
    std::atomic<unsigned long long> tok_misses{0};
    std::atomic<unsigned long long> ind_hits{0};
    std::atomic<unsigned long long> ind_fb{0};
};
Stripe g_stripes[kStripes]{};

inline Stripe& cur_stripe() noexcept {
    return g_stripes[(static_cast<std::size_t>(GetCurrentThreadId()) >> 2u) & (kStripes - 1u)];
}
#endif

TokenSideCache::Chunk* alloc_heap_chunk() noexcept {
    HANDLE heap = GetProcessHeap();
    if (!heap) return nullptr;
    return static_cast<TokenSideCache::Chunk*>(
        HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(TokenSideCache::Chunk)));
}

void free_heap_chunk(TokenSideCache::Chunk* c) noexcept {
    if (!c) return;
    HANDLE heap = GetProcessHeap();
    if (heap) HeapFree(heap, 0, c);
}

void WINAPI hook_write_indent(void* writer) {
    if (g_enabled && !g_cache.exiting.load(std::memory_order_relaxed) &&
        !g_cache.tripped.load(std::memory_order_relaxed) && writer) {
        // Match vanilla WriteIndent (0x3e4ae8e, 0x3e4ae9b): check binary_flag and indent <= 0
        // strictly BEFORE loading [0x5c72830] or calling g_orig_token_get(17).
        const auto* wb = static_cast<const unsigned char*>(writer);
        if (wb[kWriterBinaryFlagOff] != 0) {
#ifdef V3_PROFILE
            cur_stripe().ind_hits.fetch_add(1, std::memory_order_relaxed);
#endif
            return;
        }
        std::int32_t indent = 0;
        std::memcpy(&indent, wb + kWriterIndentOff, sizeof(indent));
        if (indent <= 0) {
#ifdef V3_PROFILE
            cur_stripe().ind_hits.fetch_add(1, std::memory_order_relaxed);
#endif
            return;
        }
        if (g_orig_token_get) {
            const void* tok17 = g_cache.get_or_orig(kIndentTokenId, [](std::int32_t id) noexcept {
                return g_orig_token_get(id);
            });
            if (tok17 && write_indent_fast(writer, tok17)) {
#ifdef V3_PROFILE
                cur_stripe().ind_hits.fetch_add(1, std::memory_order_relaxed);
#endif
                return;
            }
        }
    }
#ifdef V3_PROFILE
    cur_stripe().ind_fb.fetch_add(1, std::memory_order_relaxed);
#endif
    g_orig_write_indent(writer);
}

} // namespace

extern "C" const void* WINAPI v3_token_get_string_detour_c(std::int32_t id) noexcept {
    if (!g_orig_token_get) return nullptr;
    if (!g_enabled || g_cache.exiting.load(std::memory_order_relaxed) ||
        g_cache.tripped.load(std::memory_order_relaxed)) {
        return g_orig_token_get(id);
    }
    bool hit = false;
    const void* ans = g_cache.get_or_orig(
        id,
        [](std::int32_t req_id) noexcept { return g_orig_token_get(req_id); },
        &hit);
#ifdef V3_PROFILE
    auto& st = cur_stripe();
    if (hit) st.tok_hits.fetch_add(1, std::memory_order_relaxed);
    else st.tok_misses.fetch_add(1, std::memory_order_relaxed);
#endif
    return ans;
}

// Pure SSE2 register-preserving thunk for TokenGetString (0x3e44d90).
// Vanilla 0x3e44d90 is an MSVC WPO leaf that only modifies rax, rcx, rdx, rflags;
// 49/523 call sites in 1.15.3 keep live values in r8/r9/r11 across the call.
// This thunk preserves r8..r11 and xmm0..xmm5 using SSE2 `movdqu` (STRICTLY ZERO AVX).
// Stack math: entry rsp = 8 mod 16 -> 4 pushes (32 B, still 8 mod 16) -> sub rsp, 0x88
// (136 B = 0x20 shadow + 0x60 xmm0..5 + 0x08 align) -> rsp = 0 mod 16 at call site.
extern "C" const void* WINAPI v3_token_get_string_thunk(std::int32_t id) noexcept;
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl v3_token_get_string_thunk\n"
    ".def v3_token_get_string_thunk; .scl 2; .type 32; .endef\n"
    ".p2align 4\n"
    "v3_token_get_string_thunk:\n"
    ".seh_proc v3_token_get_string_thunk\n\t"
    "push r8\n\t"
    ".seh_pushreg r8\n\t"
    "push r9\n\t"
    ".seh_pushreg r9\n\t"
    "push r10\n\t"
    ".seh_pushreg r10\n\t"
    "push r11\n\t"
    ".seh_pushreg r11\n\t"
    "sub rsp, 0x88\n\t"
    ".seh_stackalloc 0x88\n\t"
    ".seh_endprologue\n\t"
    "movdqu xmmword ptr [rsp + 0x20], xmm0\n\t"
    "movdqu xmmword ptr [rsp + 0x30], xmm1\n\t"
    "movdqu xmmword ptr [rsp + 0x40], xmm2\n\t"
    "movdqu xmmword ptr [rsp + 0x50], xmm3\n\t"
    "movdqu xmmword ptr [rsp + 0x60], xmm4\n\t"
    "movdqu xmmword ptr [rsp + 0x70], xmm5\n\t"
    "call v3_token_get_string_detour_c\n\t"
    "movdqu xmm0, xmmword ptr [rsp + 0x20]\n\t"
    "movdqu xmm1, xmmword ptr [rsp + 0x30]\n\t"
    "movdqu xmm2, xmmword ptr [rsp + 0x40]\n\t"
    "movdqu xmm3, xmmword ptr [rsp + 0x50]\n\t"
    "movdqu xmm4, xmmword ptr [rsp + 0x60]\n\t"
    "movdqu xmm5, xmmword ptr [rsp + 0x70]\n\t"
    "add rsp, 0x88\n\t"
    "pop r11\n\t"
    "pop r10\n\t"
    "pop r9\n\t"
    "pop r8\n\t"
    "ret\n"
    ".seh_endproc\n"
    ".att_syntax prefix\n");

bool prepare(unsigned char* base, bool enable) noexcept {
    if (g_tok_hooked || g_ind_hooked) return true;
    g_enabled = false;
    g_tok_hooked = false;
    g_ind_hooked = false;
    g_orig_token_get = nullptr;
    g_orig_write_indent = nullptr;
    if (!enable || !base) return true;

    wchar_t env_buf[16]{};
    const DWORD env_len = GetEnvironmentVariableW(L"V3PERF_TOKEN_LOOKUP_FAST", env_buf, 16);
    if (env_len > 0 && env_len < 16 && !parse_env_enabled(env_buf)) {
        return true;
    }

    if (!verify_anchors(base)) return true;  // Fail closed on anchor mismatch.

    g_cache.init(
        reinterpret_cast<const unsigned char* const*>(base + kRvaRegistryPtr),
        base + kRvaDefaultString,
        alloc_heap_chunk,
        free_heap_chunk);

    // Hook TokenGetString (0x3e44d90) via register-preserving pure SSE2 thunk.
    // Do NOT hook 0x3e4b180 (WriteToken) here: oos_checksum_fast owns that single hook.
    void* tok_target = base + kRvaTokenGetString;
    if (MH_CreateHook(tok_target,
                      reinterpret_cast<void*>(&v3_token_get_string_thunk),
                      reinterpret_cast<void**>(&g_orig_token_get)) != MH_OK) {
        return true;  // Non-fatal fail-closed.
    }
    g_tok_hooked = true;

    // Hook WriteIndent (0x3e4ae80) for lock-free tab chunking.
    void* ind_target = base + kRvaWriteIndent;
    if (MH_CreateHook(ind_target,
                      reinterpret_cast<void*>(&hook_write_indent),
                      reinterpret_cast<void**>(&g_orig_write_indent)) == MH_OK) {
        g_ind_hooked = true;
    }

    g_enabled = true;
    return true;
}

void shutdown() noexcept {
    g_cache.exiting.store(true, std::memory_order_release);
}

const void* lookup_token_fast(std::int32_t id) noexcept {
    if (!g_enabled || !g_tok_hooked) return nullptr;
    return g_cache.try_get(id);
}

const TokenSideCache* active_cache() noexcept {
    return (g_enabled && g_tok_hooked) ? &g_cache : nullptr;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    unsigned long long hits = 0;
    unsigned long long misses = 0;
    unsigned long long ind_hits = 0;
    unsigned long long ind_fb = 0;
#ifdef V3_PROFILE
    for (std::size_t i = 0; i < kStripes; ++i) {
        hits += g_stripes[i].tok_hits.load(std::memory_order_relaxed);
        misses += g_stripes[i].tok_misses.load(std::memory_order_relaxed);
        ind_hits += g_stripes[i].ind_hits.load(std::memory_order_relaxed);
        ind_fb += g_stripes[i].ind_fb.load(std::memory_order_relaxed);
    }
#endif
    return format_summary(buf, cap, g_enabled, g_tok_hooked, g_ind_hooked,
                          g_cache.tripped.load(std::memory_order_relaxed),
                          hits, misses, ind_hits, ind_fb);
}

} // namespace v3::token_lookup_fast
