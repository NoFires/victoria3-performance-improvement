#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dxgi1_3.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "low_mem_gfx.hpp"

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
bool g_tex_hooked = false;
bool g_tex_late = false;
bool g_tex_applied = false;
unsigned g_tex_cache_mb = kDefaultTexStreamCacheMb;
std::atomic<bool> g_trim_enabled{false};
bool g_trim_hooks_ok = false;

// Raw non-owning pointer to the live Clausewitz DX11 backend (0x5c71208).
// Cleared strictly BEFORE vtbl[3] shutdown releases +0x2d8/+0x2c8/+0x2c0,
// and cleared again in vtbl[0] dtor for defense-in-depth. No COM ref is held.
std::atomic<unsigned char*> g_dx11_backend{nullptr};
std::atomic<unsigned long long> g_trim_calls{0};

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

std::uint64_t query_total_phys_bytes() noexcept {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return 0;
    return static_cast<std::uint64_t>(ms.ullTotalPhys);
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
    TexStreamOverrideGuard guard(valid_site ? render_cfg : nullptr, valid_site, g_tex_cache_mb);
    if (guard.applied) g_tex_applied = true;
    return g_orig_create_backend(render_cfg);
}

std::uint8_t WINAPI hook_dx11_init(unsigned char* self, void* desc, void* a3, void* a4) {
    const std::uint8_t ok = g_orig_dx11_init(self, desc, a3, a4);
    if (ok && self) {
        const auto* live = __atomic_load_n(
            reinterpret_cast<unsigned char* const*>(g_image + kRvaDx11BackendPtr),
            __ATOMIC_ACQUIRE);
        if (live == self) {
            g_dx11_backend.store(self, std::memory_order_release);
        }
    }
    return ok;
}

void WINAPI hook_dx11_shutdown(unsigned char* self) {
    g_dx11_backend.store(nullptr, std::memory_order_release);
    g_orig_dx11_shutdown(self);
}

void* WINAPI hook_dx11_dtor(unsigned char* self, unsigned flags) {
    g_dx11_backend.store(nullptr, std::memory_order_release);
    return g_orig_dx11_dtor(self, flags);
}

void invoke_dxgi_trim(unsigned char* backend) noexcept {
    if (!backend) return;
    IUnknown* const dxgi_dev = __atomic_load_n(
        reinterpret_cast<IUnknown* const*>(backend + kDx11DxgiDeviceOff),
        __ATOMIC_ACQUIRE);
    IUnknown* const d3d_dev = __atomic_load_n(
        reinterpret_cast<IUnknown* const*>(backend + kDx11DeviceOff),
        __ATOMIC_ACQUIRE);
    IUnknown* const source = dxgi_dev ? dxgi_dev : d3d_dev;
    if (!source) return;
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
    }
}

void prepare_tex_stream(unsigned char* base, bool want_tex) noexcept {
    if (!want_tex) return;
    if (__atomic_load_n(reinterpret_cast<const void* const*>(base + kRvaDx11BackendPtr),
                        __ATOMIC_ACQUIRE) != nullptr) {
        g_tex_late = true;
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
        g_tex_hooked = true;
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

bool prepare(unsigned char* base, bool enabled) noexcept {
    if (!enabled || !base) return true;
    g_image = base;

    char opt[32]{};
    const LowMemMode mode = read_env("V3PERF_LOW_MEM", opt, sizeof(opt))
        ? parse_low_mem_mode(opt)
        : LowMemMode::auto_detect;
    g_low_mem_active = is_low_mem_active(mode, query_total_phys_bytes());

    const bool has_force = read_env("V3PERF_FORCE_TEX_STREAM", opt, sizeof(opt));
    const bool want_tex = resolve_tex_stream_enabled(g_low_mem_active, has_force ? opt : nullptr);

    if (read_env("V3PERF_TEX_STREAM_MB", opt, sizeof(opt))) {
        g_tex_cache_mb = parse_tex_stream_mb(opt);
    }

    const bool has_trim = read_env("V3PERF_DXGI_TRIM", opt, sizeof(opt));
    const bool want_trim = !(has_trim && env_is_zero(opt)) &&
                           (g_low_mem_active || (has_trim && env_is_one(opt)));

    prepare_tex_stream(base, want_tex);
    prepare_trim_hooks(base, want_trim);
    return true;
}

bool active() noexcept { return g_low_mem_active; }

void maybe_trim_on_render_thread(bool paused, std::uint64_t now_ms,
                                 std::uint64_t session_gen) noexcept {
    if (!g_trim_enabled.load(std::memory_order_relaxed)) return;
    unsigned char* const backend = g_dx11_backend.load(std::memory_order_acquire);
    if (!backend) return;
    const HWND hwnd = find_main_window(now_ms);
    const bool iconic = hwnd != nullptr && IsIconic(hwnd) != FALSE;
    bool trim = g_trim_tracker.update(iconic, paused, now_ms, session_gen);
    if (g_low_mem_active && now_ms >= g_next_commit_check_ms) {
        g_next_commit_check_ms = now_ms + 1000;
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms) && g_trim_tracker.commit_pressure(ms.ullAvailPageFile))
            trim = true;
    }
    if (trim) invoke_dxgi_trim(backend);
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[low_mem_gfx] active=%u tex_hook=%u tex_stream_late=%u tex_applied=%u cache_mb=%u "
        "trim_hook=%u trims=%llu\n",
        g_low_mem_active ? 1u : 0u,
        g_tex_hooked ? 1u : 0u,
        g_tex_late ? 1u : 0u,
        g_tex_applied ? 1u : 0u,
        g_tex_cache_mb,
        g_trim_hooks_ok ? 1u : 0u,
        g_trim_calls.load(std::memory_order_relaxed));
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

} // namespace v3::low_mem_gfx
