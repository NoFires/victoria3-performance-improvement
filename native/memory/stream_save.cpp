#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>

#include "stream_save.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

namespace {

using namespace v3::stream_save;

// Victoria 3 1.15.3 RVAs (base 0x140000000).
inline constexpr std::uintptr_t rva_save_write = 0x3686130u;
inline constexpr std::uintptr_t rva_save_write_ret = 0x3689672u;
inline constexpr std::uintptr_t rva_pre_merge_call = 0x3686793u;
inline constexpr std::uintptr_t rva_zip_call_site = 0x36868a3u;
inline constexpr std::uintptr_t rva_zip_call_ret = 0x36868b8u + 5u;  // 0x36868bd
inline constexpr std::uintptr_t rva_merge_loop_hook = 0x1473594u;
inline constexpr std::uintptr_t rva_merge_loop_done = 0x14735d2u;
inline constexpr std::uintptr_t rva_seg_dtor = 0x14a4c40u;
inline constexpr std::uintptr_t rva_zip_fn = 0x3ba8dd0u;
inline constexpr std::uintptr_t rva_deflate_fn = 0x3ba7a50u;
inline constexpr std::uintptr_t rva_ifile_vtbl = 0x4b31bc8u;
inline constexpr std::uintptr_t rva_default_alloc = 0x5439dc0u;
inline constexpr std::uintptr_t rva_mp_flag = 0x5c9d578u;

using SaveWriteFn = bool(WINAPI*)(void* out, std::uint8_t format, const void* meta,
                                  int method, int level, std::uintptr_t arg6, void* ctx);
using SegDtorFn = void(WINAPI*)(Buffer** slot);
using NativeZipFn = bool(WINAPI*)(unsigned char* archive, unsigned char* input,
                                  const void* name, int method, int level);

unsigned char* g_base = nullptr;
std::uintptr_t g_image = 0;
SaveWriteFn g_orig_save_write = nullptr;
NativeZipFn g_orig_zip = nullptr;
SegDtorFn g_seg_dtor = nullptr;
bool g_installed = false;

// Referenced by the naked asm thunk at rva_merge_loop_hook.
extern "C" {
void* g_stream_save_orig_1473594 = nullptr;
void* g_stream_save_done_14735d2 = nullptr;
}

std::atomic<unsigned long long> g_saves_streamed{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_segs_freed{0};
std::atomic<unsigned long long> g_bytes_streamed{0};
std::atomic<unsigned long long> g_peak_bytes_saved{0};
std::atomic<unsigned long long> g_seek_fails{0};

template <class T>
bool safe_read(std::uintptr_t addr, T& out) noexcept {
    if (!addr) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(addr),
                             &out, sizeof(T), &got) != FALSE && got == sizeof(T);
}

void update_max(std::atomic<unsigned long long>& dst, unsigned long long value) noexcept {
    unsigned long long cur = dst.load(std::memory_order_relaxed);
    while (value > cur &&
           !dst.compare_exchange_weak(cur, value, std::memory_order_relaxed,
                                      std::memory_order_relaxed)) {
    }
}

void release_buffer_native(Buffer** slot) noexcept {
    if (!slot || !*slot || !g_seg_dtor) return;
    g_seg_dtor(slot);
}

struct CaptureCtx {
    bool active = false;
    bool captured = false;
    bool zip_used = false;
    std::uint8_t format = 0;
    std::uintptr_t save_frame_sp = 0;
    std::uintptr_t in_file = 0;
    std::uintptr_t meta_ptr = 0;
    const std::uint8_t* meta_data = nullptr;
    std::uint32_t meta_size = 0;
    std::uint64_t total_size = 0;
    std::uint32_t seg_count = 0;
    VirtualSaveStream::Seg* segs = nullptr;
    std::uint8_t* ring = nullptr;
    std::array<VirtualSaveStream::Seg, kInlineSegs> inline_segs{};

    void release_remaining() noexcept {
        if (segs) {
            for (std::uint32_t i = 0; i < seg_count; ++i) {
                if (segs[i].buf) {
                    Buffer* b = segs[i].buf;
                    segs[i].buf = nullptr;
                    release_buffer_native(&b);
                    g_segs_freed.fetch_add(1, std::memory_order_relaxed);
                }
            }
            if (segs != inline_segs.data()) {
                std::free(segs);
            }
            segs = nullptr;
        }
        if (ring) {
            std::free(ring);
            ring = nullptr;
        }
        seg_count = 0u;
    }

    void reset() noexcept {
        release_remaining();
        active = false;
        captured = false;
        zip_used = false;
        format = 0;
        save_frame_sp = 0;
        in_file = 0;
        meta_ptr = 0;
        meta_data = nullptr;
        meta_size = 0;
        total_size = 0;
    }
};

// Keep tl_capture trivially destructible (no __tls_guard / __cxa_thread_atexit on callers).
thread_local CaptureCtx* tl_capture = nullptr;

__attribute__((noinline)) CaptureCtx* alloc_capture_once() noexcept {
    struct Holder {
        CaptureCtx* p = nullptr;
        ~Holder() noexcept {
            if (p) {
                p->reset();
                delete p;
                p = nullptr;
            }
        }
    };
    thread_local Holder holder{};
    if (!holder.p) holder.p = new (std::nothrow) CaptureCtx();
    return holder.p;
}

CaptureCtx* get_capture() noexcept { return tl_capture; }

CaptureCtx* ensure_capture() noexcept {
    if (!tl_capture) tl_capture = alloc_capture_once();
    return tl_capture;
}

struct VirtualFileAdapter {
    const void* const* vtbl;
    VirtualSaveStream* stream;
};

bool WINAPI ifile_noop() noexcept { return false; }

bool WINAPI ifile_read(VirtualFileAdapter* self, void* dst, std::uint32_t len) noexcept {
    if (!self || !self->stream) return false;
    return self->stream->read(dst, len);
}

bool WINAPI ifile_seek(VirtualFileAdapter* self, std::int64_t pos) noexcept {
    if (!self || !self->stream) return false;
    return self->stream->seek(pos);
}

std::int64_t WINAPI ifile_tell(VirtualFileAdapter* self) noexcept {
    if (!self || !self->stream) return 0;
    return self->stream->tell();
}

std::int64_t WINAPI ifile_get_size(VirtualFileAdapter* self) noexcept {
    if (!self || !self->stream) return 0;
    return self->stream->get_size();
}

const void* make_noop() noexcept {
    return reinterpret_cast<const void*>(&ifile_noop);
}

const void* const* virtual_ifile_vtable() noexcept {
    static const std::array<const void*, 24> vtbl = [] {
        std::array<const void*, 24> t{};
        t.fill(make_noop());
        t[0x20 / sizeof(void*)] = reinterpret_cast<const void*>(&ifile_read);
        t[0x68 / sizeof(void*)] = reinterpret_cast<const void*>(&ifile_seek);
        t[0x88 / sizeof(void*)] = reinterpret_cast<const void*>(&ifile_tell);
        t[0x90 / sizeof(void*)] = reinterpret_cast<const void*>(&ifile_get_size);
        return t;
    }();
    return vtbl.data();
}

// Called from naked asm stub at 0x1473594. Returns 1 iff all segments were detached into tl_capture
// and nulled out in `parts` (so caller skips 0x14735b0 and jumps to 0x14735d2).
extern "C" std::uint8_t stream_save_capture(std::int32_t count, Section* parts,
                                            void* r15_ptr, std::uintptr_t caller_rsp) noexcept {
    CaptureCtx* ctx = get_capture();
    if (!ctx || !ctx->active || ctx->captured || !g_base) return 0u;
    if (count <= 0 || count > kMaxSegs || !parts || !r15_ptr) return 0u;
    if (__atomic_load_n(g_base + rva_mp_flag, __ATOMIC_RELAXED) != 0) return 0u;

    ULONG_PTR stack_low = 0, stack_high = 0;
    GetCurrentThreadStackLimits(&stack_low, &stack_high);

    std::uintptr_t wrapper = 0;
    std::uintptr_t in_file = 0;
    if (!safe_read(reinterpret_cast<std::uintptr_t>(r15_ptr) + 0x10u, wrapper) || !wrapper) {
        return 0u;
    }
    if (!safe_read(wrapper + 0x08u, in_file) || !in_file) return 0u;
    // Ensure in_file resides in the active 0x3686130 stack frame above 0x1473594's rsp.
    if (in_file < stack_low || in_file + 0x58u > stack_high ||
        in_file <= caller_rsp || in_file >= ctx->save_frame_sp) {
        return 0u;
    }

    std::uintptr_t vtbl = 0;
    std::uint32_t text_flag = 0;
    std::int32_t mode_flag = 0;
    std::uint32_t err_flags = 0;
    std::uintptr_t meta_ptr = 0;
    std::int32_t file_pos = 0;
    if (!safe_read(in_file + 0x00u, vtbl) || vtbl != g_image + rva_ifile_vtbl ||
        !safe_read(in_file + 0x10u, text_flag) ||
        text_flag != (1u - (ctx->format & 1u)) ||
        !safe_read(in_file + 0x14u, mode_flag) || mode_flag != 1 ||
        !safe_read(in_file + 0x54u, err_flags) || (err_flags & 0xffffu) != 0u ||
        !safe_read(in_file + 0x38u, meta_ptr) || !meta_ptr ||
        !safe_read(in_file + 0x4cu, file_pos)) {
        return 0u;
    }

    Buffer meta{};
    if (!safe_read(meta_ptr, meta) ||
        !validate_buffer_shape(meta, g_image + rva_default_alloc, true) ||
        file_pos != meta.size) {
        return 0u;
    }

    const std::uint32_t ucount = static_cast<std::uint32_t>(count);
    VirtualSaveStream::Seg* segs = ctx->inline_segs.data();
    std::uintptr_t* scratch_ptrs = nullptr;
    std::array<std::uintptr_t, kInlineSegs> inline_ptrs{};
    bool heap_segs = false;
    bool heap_ptrs = false;
    auto cleanup_temp = [&]() noexcept {
        if (heap_segs && segs) std::free(segs);
        if (heap_ptrs && scratch_ptrs) std::free(scratch_ptrs);
    };

    if (ucount > kInlineSegs) {
        segs = static_cast<VirtualSaveStream::Seg*>(
            std::malloc(ucount * sizeof(VirtualSaveStream::Seg)));
        if (!segs) return 0u;
        heap_segs = true;
        scratch_ptrs = static_cast<std::uintptr_t*>(
            std::malloc(ucount * sizeof(std::uintptr_t)));
        if (!scratch_ptrs) {
            cleanup_temp();
            return 0u;
        }
        heap_ptrs = true;
    } else {
        scratch_ptrs = inline_ptrs.data();
    }

    std::uint64_t total = static_cast<std::uint64_t>(meta.size);
    const std::uintptr_t expected_owner = g_image + rva_default_alloc;
    for (std::uint32_t i = 0; i < ucount; ++i) {
        Section sec{};
        if (!safe_read(reinterpret_cast<std::uintptr_t>(parts + i), sec) || !sec.buf) {
            cleanup_temp();
            return 0u;
        }
        Buffer b{};
        if (!safe_read(reinterpret_cast<std::uintptr_t>(sec.buf), b) ||
            !validate_buffer_shape(b, expected_owner, false)) {
            cleanup_temp();
            return 0u;
        }
        if (static_cast<std::uint64_t>(b.size) > kMaxStreamSize - total) {
            cleanup_temp();
            return 0u;
        }
        total += static_cast<std::uint64_t>(b.size);
        segs[i] = VirtualSaveStream::Seg{
            sec.buf,
            reinterpret_cast<const std::uint8_t*>(b.data),
            static_cast<std::uint32_t>(b.size),
        };
    }

    if (!validate_unique_and_disjoint(meta, segs, ucount, scratch_ptrs)) {
        cleanup_temp();
        return 0u;
    }
    if (heap_ptrs) {
        std::free(scratch_ptrs);
        scratch_ptrs = nullptr;
        heap_ptrs = false;
    }

    // Point of no return: detach all segment buffers so 0x14735f0 skips them as nullptr.
    for (std::uint32_t i = 0; i < ucount; ++i) {
        parts[i].buf = nullptr;
    }
    ctx->in_file = in_file;
    ctx->meta_ptr = meta_ptr;
    ctx->meta_data = reinterpret_cast<const std::uint8_t*>(meta.data);
    ctx->meta_size = static_cast<std::uint32_t>(meta.size);
    ctx->total_size = total;
    ctx->seg_count = ucount;
    ctx->segs = segs;
    ctx->captured = true;
    return 1u;
}

__attribute__((naked)) void merge_loop_detour() {
    __asm__ volatile(
        "pushq %rbp\n\t"
        "movq  %rsp, %rbp\n\t"
        "pushfq\n\t"
        "pushq %rax\n\t"
        "pushq %rcx\n\t"
        "pushq %rdx\n\t"
        "pushq %r8\n\t"
        "pushq %r9\n\t"
        "pushq %r10\n\t"
        "pushq %r11\n\t"
        "movl  %edi, %ecx\n\t"
        "movq  %rbx, %rdx\n\t"
        "movq  %r15, %r8\n\t"
        "movq  %rbp, %r9\n\t"
        "andq  $-16, %rsp\n\t"
        "subq  $32, %rsp\n\t"
        "call  stream_save_capture\n\t"
        "testb %al, %al\n\t"
        "leaq  -64(%rbp), %rsp\n\t"
        "popq  %r11\n\t"
        "popq  %r10\n\t"
        "popq  %r9\n\t"
        "popq  %r8\n\t"
        "popq  %rdx\n\t"
        "popq  %rcx\n\t"
        "popq  %rax\n\t"
        "jnz   1f\n\t"
        "popfq\n\t"
        "popq  %rbp\n\t"
        "jmp   *g_stream_save_orig_1473594(%rip)\n\t"
        "1:\n\t"
        "popfq\n\t"
        "popq  %rbp\n\t"
        "jmp   *g_stream_save_done_14735d2(%rip)\n\t");
}

struct ScopeGuard {
    CaptureCtx* ctx = nullptr;
    ~ScopeGuard() noexcept {
        if (!ctx) return;
        if (ctx->captured && !ctx->zip_used) {
            g_fallbacks.fetch_add(1, std::memory_order_relaxed);
        }
        ctx->reset();
    }
};

bool WINAPI on_save_write(void* out, std::uint8_t format, const void* meta,
                          int method, int level, std::uintptr_t arg6, void* ctx_arg) {
    const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    if (!g_base || ret != g_image + rva_save_write_ret ||
        (format != 2u && format != 3u) ||
        __atomic_load_n(g_base + rva_mp_flag, __ATOMIC_RELAXED) != 0) {
        return g_orig_save_write(out, format, meta, method, level, arg6, ctx_arg);
    }

    CaptureCtx* existing = get_capture();
    if (existing && existing->active) {
        return g_orig_save_write(out, format, meta, method, level, arg6, ctx_arg);
    }

    CaptureCtx* cap = ensure_capture();
    if (!cap) {
        g_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return g_orig_save_write(out, format, meta, method, level, arg6, ctx_arg);
    }
    cap->reset();
    // Reserve before the writers fill their buffers. A late failure would require a full merge.
    cap->ring = static_cast<std::uint8_t*>(std::malloc(kRingCap));
    if (!cap->ring) {
        g_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return g_orig_save_write(out, format, meta, method, level, arg6, ctx_arg);
    }
    cap->active = true;
    cap->format = format;
    cap->save_frame_sp = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    ScopeGuard guard{cap};
    return g_orig_save_write(out, format, meta, method, level, arg6, ctx_arg);
}

bool WINAPI on_zip(unsigned char* archive, unsigned char* input, const void* name,
                   int method, int level) {
    const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    if (ret != g_image + rva_zip_call_ret) {
        return g_orig_zip(archive, input, name, method, level);
    }
    return dispatch_zip(archive, input, name, method, level,
                        reinterpret_cast<ZipFn>(g_orig_zip));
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

bool parse_override(const char* name, bool default_value) noexcept {
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA(name, buf, 16);
    if (n == 0 || n >= 16) return default_value;
    if (buf[0] == '0' && buf[1] == '\0') return false;
    if (buf[0] == '1' && buf[1] == '\0') return true;
    return default_value;
}

}  // namespace

namespace v3::stream_save {

bool dispatch_zip(unsigned char* archive, unsigned char* input, const void* name,
                  int method, int level, ZipFn orig_zip) {
    if (!orig_zip) return false;
    CaptureCtx* cap = get_capture();
    if (!cap || !cap->active || !cap->captured || cap->zip_used ||
        reinterpret_cast<std::uintptr_t>(input) != cap->in_file) {
        return orig_zip(archive, input, name, method, level);
    }

    cap->zip_used = true;
    std::uintptr_t vtbl = 0;
    std::uintptr_t meta_ptr = 0;
    std::int32_t file_pos = -1;
    Buffer meta{};
    if ((method != 0 && method != 8) ||
        !safe_read(cap->in_file + 0x00u, vtbl) || vtbl != g_image + rva_ifile_vtbl ||
        !safe_read(cap->in_file + 0x4cu, file_pos) || file_pos != 0 ||
        !safe_read(cap->in_file + 0x38u, meta_ptr) || meta_ptr != cap->meta_ptr ||
        !safe_read(meta_ptr, meta) ||
        reinterpret_cast<const std::uint8_t*>(meta.data) != cap->meta_data ||
        static_cast<std::uint32_t>(meta.size) != cap->meta_size) {
        g_fallbacks.fetch_add(1, std::memory_order_relaxed);
        cap->release_remaining();
        return false;
    }

    VirtualSaveStream stream(cap->meta_data, cap->meta_size,
                             cap->segs, cap->seg_count,
                             cap->ring, &release_buffer_native);
    VirtualFileAdapter adapter{virtual_ifile_vtable(), &stream};
    const bool ok = orig_zip(archive, reinterpret_cast<unsigned char*>(&adapter),
                             name, method, level);
    stream.release_all();

    g_saves_streamed.fetch_add(1, std::memory_order_relaxed);
    g_segs_freed.fetch_add(stream.freed_count(), std::memory_order_relaxed);
    g_bytes_streamed.fetch_add(cap->total_size, std::memory_order_relaxed);
    update_max(g_peak_bytes_saved, cap->total_size - cap->meta_size);
    if (stream.seek_fails() != 0u) {
        g_seek_fails.fetch_add(stream.seek_fails(), std::memory_order_relaxed);
    }

    // Segments are already freed by stream.release_all(); release ring/overflow array now.
    if (cap->segs && cap->segs != cap->inline_segs.data()) {
        std::free(cap->segs);
    }
    cap->segs = nullptr;
    cap->seg_count = 0u;
    if (cap->ring) {
        std::free(cap->ring);
        cap->ring = nullptr;
    }
    return ok;
}

bool prepare(unsigned char* base, bool enabled, bool hook_zip) {
    if (g_installed) return true;
    const bool active = parse_override("V3PERF_STREAM_SAVE", enabled);
    if (!active || !base) return true;

    // Verify all 24-byte signatures on Victoria 3 1.15.3 (leaving 0x14735b0 untouched for save_capacity).
    // Degrade gracefully (return true) on signature or hook failure so other hooks stay enabled.
    if (!match_sig(base, rva_save_write,       "44894c24204c89442418555356574154415541564157488d") ||
        !match_sig(base, rva_pre_merge_call,   "e8a8fb7600498b4f384885c90f84a3040000488b01488d35") ||
        !match_sig(base, rva_zip_call_site,    "448b8d780100004c8d442440488d542450488d4df0e81325") ||
        !match_sig(base, rva_merge_loop_hook,  "4863f748c1e6044803f3483bde74330f1f4000660f1f8400") ||
        !match_sig(base, rva_merge_loop_done,  "8b7c243c48837c243000744285ff7e29498bde6666660f1f") ||
        !match_sig(base, rva_seg_dtor,         "40534883ec20488b194885db7464488b4b78488d0577c168") ||
        !match_sig(base, rva_zip_fn,           "48895c2408488974241048897c2418554154415541564157") ||
        !match_sig(base, rva_deflate_fn,       "488bc4448948204c89401848895010488948085553565741")) {
        return true;
    }

    g_base = base;
    g_image = reinterpret_cast<std::uintptr_t>(base);
    g_seg_dtor = reinterpret_cast<SegDtorFn>(base + rva_seg_dtor);
    g_stream_save_done_14735d2 = base + rva_merge_loop_done;

    if (MH_CreateHook(base + rva_save_write, reinterpret_cast<void*>(&on_save_write),
                      reinterpret_cast<void**>(&g_orig_save_write)) != MH_OK) {
        g_base = nullptr;
        g_image = 0;
        g_seg_dtor = nullptr;
        g_stream_save_done_14735d2 = nullptr;
        return true;
    }
    if (MH_CreateHook(base + rva_merge_loop_hook, reinterpret_cast<void*>(&merge_loop_detour),
                      &g_stream_save_orig_1473594) != MH_OK) {
        MH_RemoveHook(base + rva_save_write);
        g_orig_save_write = nullptr;
        g_base = nullptr;
        g_image = 0;
        g_seg_dtor = nullptr;
        g_stream_save_done_14735d2 = nullptr;
        return true;
    }
    if (hook_zip) {
        if (MH_CreateHook(base + rva_zip_fn, reinterpret_cast<void*>(&on_zip),
                          reinterpret_cast<void**>(&g_orig_zip)) != MH_OK) {
            MH_RemoveHook(base + rva_merge_loop_hook);
            MH_RemoveHook(base + rva_save_write);
            g_stream_save_orig_1473594 = nullptr;
            g_orig_save_write = nullptr;
            g_base = nullptr;
            g_image = 0;
            g_seg_dtor = nullptr;
            g_stream_save_done_14735d2 = nullptr;
            return true;
        }
    }

    g_installed = true;
    return true;
}

void stats(unsigned long long* out) noexcept {
    if (!out) return;
    out[0] = g_saves_streamed.load(std::memory_order_relaxed);
    out[1] = g_fallbacks.load(std::memory_order_relaxed);
    out[2] = g_segs_freed.load(std::memory_order_relaxed);
    out[3] = g_bytes_streamed.load(std::memory_order_relaxed);
    out[4] = g_peak_bytes_saved.load(std::memory_order_relaxed);
    out[5] = g_seek_fails.load(std::memory_order_relaxed);
}

}  // namespace v3::stream_save
