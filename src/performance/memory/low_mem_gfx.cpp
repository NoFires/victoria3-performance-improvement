#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dxgi1_3.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "modifier_pool.hpp"
#include "segment_reuse.hpp"
#include "mesh_share.hpp"
#include "tex_share.hpp"
#include "tex_upload_pace.hpp"
#include "options.hpp"

namespace v3::low_mem_gfx {
namespace {

using CreateRenderBackendFn = std::uint8_t (WINAPI*)(unsigned char*);
using Dx11InitFn = std::uint8_t (WINAPI*)(unsigned char*, void*, void*, void*);
using Dx11ShutdownFn = void (WINAPI*)(unsigned char*);
using Dx11DtorFn = void* (WINAPI*)(unsigned char*, unsigned);

unsigned char* g_image = nullptr;
CreateRenderBackendFn g_orig_create_backend = nullptr;
Dx11InitFn g_orig_dx11_init = nullptr;
Dx11ShutdownFn g_orig_dx11_shutdown = nullptr;
Dx11DtorFn g_orig_dx11_dtor = nullptr;

bool g_low_mem_active = false;
bool g_want_tex_stream = false;
bool g_tex_hooked = false;
bool g_tex_late = false;
std::atomic<bool> g_tex_applied{false};
unsigned g_tex_cache_mb = kDefaultTexStreamCacheMb;
std::atomic<bool> g_trim_enabled{false};
bool g_trim_hooks_ok = false;
bool g_tex_share_hooked = false;

// Raw non-owning pointer to the live Clausewitz DX11 backend (0x5c71208).
// Cleared strictly BEFORE vtbl[3] shutdown releases +0x2d8/+0x2c8/+0x2c0,
// and cleared again in vtbl[0] dtor for defense-in-depth. No COM ref is held.
std::atomic<unsigned char*> g_dx11_backend{nullptr};
std::atomic<unsigned long long> g_trim_calls{0};
std::atomic<unsigned long long> g_physical_trims{0};

// Owned exclusively by the main/render thread (pace.cpp::on_graphics).
TrimEdgeTracker g_trim_tracker{};
std::uint64_t g_next_commit_check_ms = 0;
HWND g_main_hwnd = nullptr;
std::uint64_t g_last_hwnd_scan_ms = 0;

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

bool read_env(const char* name, char* buf, DWORD cap) noexcept {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    const DWORD n = GetEnvironmentVariableA(name, buf, cap);
    return n > 0 && n < cap;
}

BOOL CALLBACK enum_main_window(HWND hwnd, LPARAM param) noexcept {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    if (!IsWindowVisible(hwnd) && !IsIconic(hwnd)) return TRUE;
    *reinterpret_cast<HWND*>(param) = hwnd;
    return FALSE;
}

HWND find_main_window(std::uint64_t now_ms) noexcept {
    if (g_main_hwnd && IsWindow(g_main_hwnd)) return g_main_hwnd;
    if (g_last_hwnd_scan_ms != 0 && now_ms >= g_last_hwnd_scan_ms &&
        (now_ms - g_last_hwnd_scan_ms) < 5000ULL) {
        return nullptr;
    }
    g_last_hwnd_scan_ms = now_ms;
    HWND found = nullptr;
    EnumWindows(&enum_main_window, reinterpret_cast<LPARAM>(&found));
    g_main_hwnd = found;
    return g_main_hwnd;
}

std::uint8_t WINAPI hook_create_render_backend(unsigned char* render_cfg) {
    const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    const bool valid_site =
        ret == reinterpret_cast<std::uintptr_t>(g_image) + kRetCreateRenderBackend;
    if (valid_site && g_low_mem_active) modifier_pool::configure(g_image);
    TexStreamOverrideGuard guard(
        valid_site ? render_cfg : nullptr, valid_site && g_want_tex_stream, g_tex_cache_mb);
    if (guard.applied) g_tex_applied.store(true, std::memory_order_relaxed);
    return g_orig_create_backend(render_cfg);
}

std::uint8_t WINAPI hook_dx11_init(unsigned char* self, void* desc, void* a3, void* a4) {
    const std::uint8_t ok = g_orig_dx11_init(self, desc, a3, a4);
    if (ok && self) {
        const auto* live = __atomic_load_n(
            reinterpret_cast<unsigned char* const*>(g_image + kRvaDx11BackendPtr),
            __ATOMIC_ACQUIRE);
        if (live == self) {
            auto* previous = g_dx11_backend.exchange(self, std::memory_order_acq_rel);
            if (previous && previous != self) {
                mesh_share::close();
                tex_share::close();
            }
        }
    }
    return ok;
}

mesh_share::Byte WINAPI hook_mesh(IUnknown** out, const mesh_share::Desc* desc, unsigned bind,
                                 const unsigned char* bytes, unsigned n) {
    if (!mesh_share::done.load(std::memory_order_acquire) &&
        __builtin_return_address(0) == g_image + 0x3c90f9f &&
        out && !*out && desc && mesh_share::eligible(*desc, bind, bytes, n)) {
        auto* backend = g_dx11_backend.load(std::memory_order_acquire);
        if (backend && backend == __atomic_load_n(
                reinterpret_cast<unsigned char* const*>(g_image + kRvaDx11BackendPtr), __ATOMIC_ACQUIRE)) {
            auto* device = __atomic_load_n(reinterpret_cast<void* const*>(backend + kDx11DeviceOff),
                                           __ATOMIC_ACQUIRE);
            if (device) return mesh_share::try_share(device, out, desc, bind, bytes, n);
        }
    }
    return mesh_share::original(out, desc, bind, bytes, n);
}

void prepare_mesh(unsigned char* base) noexcept {
    // Validate the wrapper, usage mapping, flags and device call before sharing immutable buffers.
    if (!matches(base, 0x3c8c30c, "\x45\x85\xc9\x74\x1a") ||
        !matches(base, 0x3c8c2c0, "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x70\x10\x48\x89\x78\x18\x55\x48\x8d\x68\xc8\x48\x81\xec\x30") ||
        !matches(base, 0x3c90f88, "\x8b\x45\x7f\x89\x44\x24\x20\x4d\x8b\xce\x48\x8d\x55\xe7\x48\x8d\x4b\x38\xe8\x21\xb3\xff\xff\x84") ||
        !matches(base, 0x3c8c372, "\x8b\x4a\x0c\x8b\xc1\xf7\xd8\x1b\xd2\x83\xe2\x40\x89\x55\xa0\x89\x4d\xa4\x41\xf6\x42\x08\x10\x74") ||
        !matches(base, 0x3c8c3c5, "\x48\x8b\x8b\xc0\x02\x00\x00\x4c\x8d\x45\xd0\x84\xd2\x4c\x0f\x44\xc6\x48\x8b\x01\x4c\x8d\x4d\xa8")) return;
    if (MH_CreateHook(base + 0x3c8c2c0, reinterpret_cast<void*>(hook_mesh),
                      reinterpret_cast<void**>(&mesh_share::original)) == MH_OK)
        mesh_share::done.store(false, std::memory_order_release);
}

tex_share::Byte WINAPI hook_tex2d(unsigned char* self, const tex_share::SubresEntry* entries,
                                  unsigned count) {
    if (!tex_share::done.load(std::memory_order_acquire) &&
        __builtin_return_address(0) == g_image + tex_share::kRetTexCreate2D) {
        auto* backend = g_dx11_backend.load(std::memory_order_acquire);
        if (backend && backend == __atomic_load_n(
                reinterpret_cast<unsigned char* const*>(g_image + kRvaDx11BackendPtr),
                __ATOMIC_ACQUIRE)) {
            auto* device = __atomic_load_n(reinterpret_cast<void* const*>(backend + kDx11DeviceOff),
                                           __ATOMIC_ACQUIRE);
            tex_share::Plan plan{};
            if (device && tex_share::build_plan(self, entries, count, plan)) {
                return tex_share::try_share(device, self, entries, count, plan);
            }
        }
    }
    return tex_share::original(self, entries, count);
}

void prepare_tex(unsigned char* base) noexcept {
    char opt[16]{};
    if (read_env("V3PERF_TEX_SHARE", opt, sizeof(opt)) && env_is_zero(opt)) return;
    if (!tex_share::verify_block_table(base) ||
        !matches(base, tex_share::kRvaTexCreate2D,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55\x41\x54\x41\x55\x41\x56\x41\x57") ||
        !matches(base, tex_share::kRvaTexCreate2DCall,
                 "\xe8\xdc\x3b\x00\x00\xeb\x13\x44\x8b\x84\x24\xe0\x00\x00\x00\x48\x8b\xd6\x48\x8b\xcb\xe8\xe7\x42") ||
        !matches(base, tex_share::kRvaTexDtor,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x8b\xfa\x48\x8b\xd9\x48\x8d\x05\xb2\xdb\xe7\x00\x48\x89") ||
        !matches(base, tex_share::kRvaSubresHelper,
                 "\x48\x89\x5c\x24\x20\x4c\x89\x44\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x83\xec\x20\x44\x0f") ||
        !matches(base, tex_share::kRvaUsageMap,
                 "\x44\x0f\xb6\x4b\x2d\x41\x8b\xc9\x45\x85\xc9\x74\x1b\x41\x2b\xca\x74\x0a\x41\x2b\xca\x74\x0a\x41") ||
        !matches(base, tex_share::kRvaDeviceCall,
                 "\x49\x8b\x8f\xc0\x02\x00\x00\x48\x8b\x01\x4c\x8b\x45\x50\x83\x7d\x5c\x00\x4d\x0f\x44\xc4\x4c\x8d") ||
        !matches(base, tex_share::kRvaStoreTex,
                 "\x48\x8b\x45\xd0\x48\x89\x43\x30\xb3\x01\x48\x8b\x55\x50\x48\x85") ||
        !matches(base, tex_share::kRvaBppFn,
                 "\x0f\xb6\xc1\xff\xc8\x83\xf8\x44\x77\x4d\x48\x8d\x15\xaf\xba\x39\xfc\x48\x98\x0f\xb6\x84\x02\xbc") ||
        !matches(base, tex_share::kRvaOwnsFlag,
                 "\x48\x89\x03\x4c\x89\x73\x30\xc6\x43\x38\x01\x48\x89\x9c\x24\x80")) {
        return;
    }
    if (MH_CreateHook(base + tex_share::kRvaTexCreate2D, reinterpret_cast<void*>(hook_tex2d),
                      reinterpret_cast<void**>(&tex_share::original)) == MH_OK) {
        g_tex_share_hooked = true;
        tex_share::done.store(false, std::memory_order_release);
    }
}

void prepare_city_reuse(unsigned char* base) noexcept {
    if (!matches(base, 0x4401230, "\x48\x83\xec\x28\x83\xf9\x19\x77\x30\x48\x89\x5c\x24\x20\x48\x63\xd9\x48\x8d\x0d\x68\x59\x03\x01") ||
        !matches(base, 0x440a7bd, "\xe8\x6e\x1b\x00\x00\x84\xc0\x0f\x84\x6a\x01\x00\x00\x48\x8b\x44\x24\x68\x4c\x89\x64\x24\x60\x4c") ||
        !matches(base, 0x440a87d, "\xb9\x16\x00\x00\x00\xe8\x59\x6a\xff\xff\x84\xc0\x74\x71\xb9\x17\x00\x00\x00\xe8\x9b\x69\xff\xff") ||
        !matches(base, 0x440a8ea, "\xe8\x01\xc2\xff\xff\x90\x4c\x8d\x0c\x38\x4e\x89\x8c\x26\x98\x00\x00\x00\x80\xbc\x24\x88\x00\x00") ||
        !matches(base, 0x4402983, "\x30\x0f\xb6\x47\x09\x88\x44\x24\x28\x48\x89\x4c\x24\x20\x48\x8b\xcf\xe8\x47\x7d\x00\x00\x84\xc0") ||
        !matches(base, 0x4404846, "\x4c\x8d\x43\x20\x33\xd2\x48\x8b\xcf\xe8\x5c\xd0\xff\xff\x90\x48\x8b\x5c\x24\x30\x48\x83\xc4\x20") ||
        !matches(base, 0x29596d2, "\x48\x8b\x4d\x20\x48\x8b\x55\x08\x48\x8b\x01\xff\x50\x10\x48\x8b\x7c\x24\x38\x48\x8b\x5c\x24\x48") ||
        !matches(base, 0x2945655, "\x89\x5d\xd8\x48\x8d\x4c\x24\x40\xe8\xee\x3f\x01\x00\x90\x48\x8d\x4c\x24\x68\xe8\x53\x3f\x01\x00"))
        return;
    segment_reuse::image = base;
    MH_CreateHook(base + 0x4401230, reinterpret_cast<void*>(segment_reuse::get),
                  reinterpret_cast<void**>(&segment_reuse::original));
}

void retire_backend(unsigned char* backend) noexcept {
    // An old device's late destructor must not retire its replacement.
    if (g_dx11_backend.compare_exchange_strong(backend, nullptr, std::memory_order_release)) {
        mesh_share::close();
        tex_share::close();
    }
}

void WINAPI hook_dx11_shutdown(unsigned char* self) {
    retire_backend(self);
    g_orig_dx11_shutdown(self);
}

void* WINAPI hook_dx11_dtor(unsigned char* self, unsigned flags) {
    retire_backend(self);
    return g_orig_dx11_dtor(self, flags);
}

bool physical_pressure() noexcept {
    // Scoped to the once-a-second check. No notification handle spans a
    // device replacement, session reset or DLL shutdown.
    const HANDLE signal = CreateMemoryResourceNotification(LowMemoryResourceNotification);
    if (!signal) return false;
    BOOL low = FALSE;
    const BOOL ok = QueryMemoryResourceNotification(signal, &low);
    CloseHandle(signal);
    return ok && g_trim_tracker.physical_pressure(low != FALSE);
}

bool invoke_dxgi_trim(unsigned char* backend, bool physical) noexcept {
    if (g_dx11_backend.load(std::memory_order_acquire) != backend ||
        __atomic_load_n(reinterpret_cast<unsigned char* const*>(g_image + kRvaDx11BackendPtr),
                        __ATOMIC_ACQUIRE) != backend) return false;
    IUnknown* const dxgi_dev = __atomic_load_n(
        reinterpret_cast<IUnknown* const*>(backend + kDx11DxgiDeviceOff),
        __ATOMIC_ACQUIRE);
    IUnknown* const d3d_dev = __atomic_load_n(
        reinterpret_cast<IUnknown* const*>(backend + kDx11DeviceOff),
        __ATOMIC_ACQUIRE);
    IUnknown* const source = dxgi_dev ? dxgi_dev : d3d_dev;
    if (!source) return false;
    // QueryInterface + Trim + immediate Release so no persistent COM ref outlives vtbl[3].
    static constexpr GUID kIidIdxgiDevice3 = {
        0x6007896c, 0x3244, 0x4afd,
        {0xbf, 0x18, 0xa6, 0xd3, 0xbe, 0xda, 0x50, 0x23}
    };
    IDXGIDevice3* dev3 = nullptr;
    if (SUCCEEDED(source->QueryInterface(kIidIdxgiDevice3, reinterpret_cast<void**>(&dev3))) &&
        dev3 != nullptr) {
        dev3->Trim();
        dev3->Release();
        g_trim_calls.fetch_add(1, std::memory_order_relaxed);
        if (physical) g_physical_trims.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}

void prepare_tex_stream(unsigned char* base, bool want_tex, bool want_modifier_pool) noexcept {
    g_want_tex_stream = false;
    if (!want_tex && !want_modifier_pool) return;
    if (__atomic_load_n(reinterpret_cast<const void* const*>(base + kRvaDx11BackendPtr),
                        __ATOMIC_ACQUIRE) != nullptr) {
        if (want_tex) g_tex_late = true;
        return;
    }
    if (!matches(base, kRvaCreateRenderBackend,
                 "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x81\xec\x80\x00\x00\x00") ||
        !matches(base, kCallCreateRenderBackend, "\x48\x8d\x4d\xe7\xe8")) {
        return;
    }
    if (MH_CreateHook(base + kRvaCreateRenderBackend,
                      reinterpret_cast<void*>(&hook_create_render_backend),
                      reinterpret_cast<void**>(&g_orig_create_backend)) == MH_OK) {
        g_want_tex_stream = want_tex;
        g_tex_hooked = want_tex;
    } else {
        g_orig_create_backend = nullptr;
    }
}

void prepare_trim_hooks(unsigned char* base, bool want_trim) noexcept {
    if (!want_trim) return;
    if (!matches(base, kRvaDx11Init,
                 "\x48\x8b\xc4\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\xd0\x04\x00\x00\xc5\xf8\x29") ||
        !matches(base, kRvaDx11Shutdown,
                 "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\x89\xe8\x02\x00\x00\x48\x85\xc9\x74") ||
        !matches(base, kRvaDx11Dtor,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8d\x05\xe2\x49\xe8\x00\x48\x8b")) {
        return;
    }
    if (MH_CreateHook(base + kRvaDx11Init, reinterpret_cast<void*>(&hook_dx11_init),
                      reinterpret_cast<void**>(&g_orig_dx11_init)) != MH_OK) {
        g_orig_dx11_init = nullptr;
        return;
    }
    if (MH_CreateHook(base + kRvaDx11Shutdown, reinterpret_cast<void*>(&hook_dx11_shutdown),
                      reinterpret_cast<void**>(&g_orig_dx11_shutdown)) != MH_OK) {
        MH_RemoveHook(base + kRvaDx11Init);
        g_orig_dx11_init = nullptr;
        g_orig_dx11_shutdown = nullptr;
        return;
    }
    if (MH_CreateHook(base + kRvaDx11Dtor, reinterpret_cast<void*>(&hook_dx11_dtor),
                      reinterpret_cast<void**>(&g_orig_dx11_dtor)) != MH_OK) {
        MH_RemoveHook(base + kRvaDx11Shutdown);
        MH_RemoveHook(base + kRvaDx11Init);
        g_orig_dx11_init = nullptr;
        g_orig_dx11_shutdown = nullptr;
        g_orig_dx11_dtor = nullptr;
        return;
    }
    g_trim_hooks_ok = true;
    g_trim_enabled.store(true, std::memory_order_release);
}

} // namespace

bool prepare(unsigned char* base, bool enabled, bool graphics_tick) noexcept {
    g_low_mem_active = false;
    g_want_tex_stream = false;
    g_tex_hooked = false;
    g_tex_late = false;
    g_trim_hooks_ok = false;
    g_tex_share_hooked = false;
    g_trim_enabled.store(false, std::memory_order_release);
    if (!enabled || !base) return true;
    g_image = base;

    char opt[32]{};
    g_low_mem_active = memory::low_memory_enabled();

    const bool has_force = read_env("V3PERF_FORCE_TEX_STREAM", opt, sizeof(opt));
    const bool want_tex = resolve_tex_stream_enabled(g_low_mem_active, has_force ? opt : nullptr);

    if (read_env("V3PERF_TEX_STREAM_MB", opt, sizeof(opt))) {
        g_tex_cache_mb = parse_tex_stream_mb(opt);
    }

    const bool has_trim = read_env("V3PERF_DXGI_TRIM", opt, sizeof(opt));
    const bool want_trim = !(has_trim && env_is_zero(opt)) &&
                           (g_low_mem_active || (has_trim && env_is_one(opt)));

    prepare_tex_stream(base, want_tex, g_low_mem_active);
    // Avoid installing dead DX11 trim/lifecycle hooks when no render-thread tick will pump them.
    prepare_trim_hooks(base, want_trim && graphics_tick);
    tex_upload_pace::prepare(base, want_tex || g_low_mem_active);
    if (g_low_mem_active && g_trim_hooks_ok && graphics_tick) {
        prepare_mesh(base);
        prepare_tex(base);
        prepare_city_reuse(base);
    }
    return true;
}

bool active() noexcept { return g_low_mem_active; }

void maybe_trim_on_render_thread(bool paused, std::uint64_t now_ms,
                                 std::uint64_t session_gen) noexcept {
    mesh_share::idle(now_ms);
    tex_share::idle(now_ms);
    if (!g_trim_enabled.load(std::memory_order_relaxed)) return;
    unsigned char* const backend = g_dx11_backend.load(std::memory_order_acquire);
    if (!backend) return;
    const HWND hwnd = find_main_window(now_ms);
    const bool iconic = hwnd != nullptr && IsIconic(hwnd) != FALSE;
    const bool trim = g_trim_tracker.update(iconic, paused, now_ms, session_gen);
    if (g_low_mem_active && now_ms >= g_next_commit_check_ms) {
        g_next_commit_check_ms = now_ms + 1000;
        const auto before_pressure = g_trim_tracker;
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        const bool commit = GlobalMemoryStatusEx(&ms) &&
                            g_trim_tracker.commit_pressure(ms.ullAvailPageFile);
        const bool physical = physical_pressure();
        segment_reuse::sample(now_ms, ms.ullAvailPhys, ms.ullAvailPageFile,
                              !paused && !iconic && !g_trim_tracker.under_pressure &&
                              g_trim_tracker.normal_samples == TrimEdgeTracker::rearm_samples);
        if (commit || physical) {
            // A retiring backend or failed QueryInterface must not consume a
            // pressure edge. Retry only if still low at the next timed sample.
            if (!invoke_dxgi_trim(backend, physical)) g_trim_tracker = before_pressure;
            return;
        }
    }
    if (trim) invoke_dxgi_trim(backend, false);
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (!buf || !cap) return 0;
    const auto ts = tex_share::snapshot_stats();
    const auto tp = tex_upload_pace::snapshot_stats();
    const int n = std::snprintf(
        buf, cap,
        "[low_mem_gfx] active=%u tex_hook=%u tex_stream_late=%u tex_applied=%u cache_mb=%u "
        "trim_hook=%u trims=%llu physical_trims=%llu "
        "tex_share_hook=%u tex_share_hits=%llu tex_share_bytes=%llu tex_share_stored=%llu "
        "tex_share_full=%llu "
        "tex_up_hook=%u tex_up_mb=%u tex_up_seen=%llu tex_up_waits=%llu tex_up_wait_ms=%llu "
        "tex_up_abort=%llu\n",
        g_low_mem_active ? 1u : 0u,
        g_tex_hooked ? 1u : 0u,
        g_tex_late ? 1u : 0u,
        g_tex_applied.load(std::memory_order_relaxed) ? 1u : 0u,
        g_tex_cache_mb,
        g_trim_hooks_ok ? 1u : 0u,
        g_trim_calls.load(std::memory_order_relaxed),
        g_physical_trims.load(std::memory_order_relaxed),
        g_tex_share_hooked ? 1u : 0u,
        ts.hits,
        ts.dedup_bytes,
        ts.stored,
        ts.budget_full,
        tp.hooked ? 1u : 0u,
        tp.budget_mb,
        tp.uploads_seen,
        tp.waits,
        tp.wait_ms,
        tp.aborts);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

} // namespace v3::low_mem_gfx
