#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include "gfx_driver_opt.hpp"
#ifdef V3_TASK_QUEUE
#include "../../framework/src/hook_registry.h"
#endif

namespace v3::gfx_driver_opt {
namespace {

static_assert(kFlagPreventInternalThreading == D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS);

using CreateDeviceFn = HRESULT (WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                         const D3D_FEATURE_LEVEL*, UINT, UINT,
                                         ID3D11Device**, D3D_FEATURE_LEVEL*,
                                         ID3D11DeviceContext**);

unsigned char* g_image = nullptr;
void** g_iat_slot = nullptr;
std::atomic<CreateDeviceFn> g_orig_create_device{nullptr};
std::atomic<Mode> g_mode{Mode::Off};
std::atomic<bool> g_hooked{false};

#ifdef V3_TASK_QUEUE
// Preserve global lock order: g_hook_lock -> r->writer -> r->lock (leaf).
struct WriterLockGuard {
    SRWLOCK* lock = v3_hook_writer_lock();
    WriterLockGuard() noexcept { AcquireSRWLockExclusive(lock); }
    ~WriterLockGuard() noexcept { ReleaseSRWLockExclusive(lock); }
    WriterLockGuard(const WriterLockGuard&) = delete;
    WriterLockGuard& operator=(const WriterLockGuard&) = delete;
};
#endif

std::atomic<std::uint64_t> g_calls{0};
std::atomic<std::uint64_t> g_applied{0};
std::atomic<std::uint64_t> g_retries{0};
std::atomic<std::uint64_t> g_skipped{0};

bool read_env(const char* name, char* out, DWORD cap) noexcept {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const DWORD n = GetEnvironmentVariableA(name, out, cap);
    if (n == 0u || n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

bool probe_adapter(IDXGIAdapter* adapter, bool& is_shared_igpu) noexcept {
    is_shared_igpu = false;
    if (!adapter) return false;
    IDXGIAdapter1* adapter1 = nullptr;
    if (FAILED(adapter->QueryInterface(__uuidof(IDXGIAdapter1),
                                       reinterpret_cast<void**>(&adapter1))) ||
        !adapter1) {
        return false;
    }
    DXGI_ADAPTER_DESC1 desc{};
    const HRESULT hr = adapter1->GetDesc1(&desc);
    adapter1->Release();
    if (FAILED(hr)) return false;
    is_shared_igpu = is_shared_memory_adapter(
        static_cast<std::uint64_t>(desc.DedicatedVideoMemory),
        static_cast<std::uint64_t>(desc.SharedSystemMemory),
        static_cast<std::uint32_t>(desc.Flags));
    return true;
}

HRESULT WINAPI on_d3d11_create_device(IDXGIAdapter* adapter,
                                      D3D_DRIVER_TYPE driver_type,
                                      HMODULE software,
                                      UINT flags,
                                      const D3D_FEATURE_LEVEL* feature_levels,
                                      UINT feature_level_count,
                                      UINT sdk_version,
                                      ID3D11Device** device,
                                      D3D_FEATURE_LEVEL* feature_level_out,
                                      ID3D11DeviceContext** immediate_context) {
    const Mode mode = g_mode.load(std::memory_order_acquire);
    CreateDeviceFn orig = g_orig_create_device.load(std::memory_order_acquire);
    if (!orig) return E_FAIL;

    bool adapter_known = false;
    bool is_shared_igpu = false;
    if (mode == Mode::Auto) {
        adapter_known = probe_adapter(adapter, is_shared_igpu);
    }

    Stats local{};
    const long hr = invoke_with_fallback(
        mode, static_cast<std::uint32_t>(flags), adapter_known, is_shared_igpu,
        [&](std::uint32_t effective_flags) -> long {
            return static_cast<long>(orig(
                adapter, driver_type, software, static_cast<UINT>(effective_flags),
                feature_levels, feature_level_count, sdk_version,
                device, feature_level_out, immediate_context));
        },
        local);

    g_calls.fetch_add(local.calls, std::memory_order_relaxed);
    g_applied.fetch_add(local.applied, std::memory_order_relaxed);
    g_retries.fetch_add(local.retries, std::memory_order_relaxed);
    g_skipped.fetch_add(local.skipped, std::memory_order_relaxed);
    return static_cast<HRESULT>(hr);
}

bool patch_iat_slot_cas(void** slot, void* expected, void* replacement) noexcept {
    if (!slot || !expected || !replacement) return false;
    DWORD old_protect = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_protect)) {
        return false;
    }
    void* prev = InterlockedCompareExchangePointer(slot, replacement, expected);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void*), old_protect, &ignored);
    return prev == expected;
}

} // namespace

bool prepare(unsigned char* base, bool enable) {
    if (!enable) {
        g_image = base;
        g_mode.store(Mode::Off, std::memory_order_release);
        return true;
    }
    if (!base) return false;
    g_image = base;

    char env_buf[32]{};
    if (!read_env("V3PERF_DX11_NO_DRIVER_MT", env_buf, sizeof(env_buf))) {
        g_mode.store(Mode::Off, std::memory_order_release);
        return true; // Strict opt-in: leave .rdata IAT completely untouched when unset.
    }
    const Mode mode = parse_mode(env_buf);
    if (mode == Mode::Off) {
        g_mode.store(Mode::Off, std::memory_order_release);
        return true;
    }

    if (!matches(base, kRvaCallSite1, kSigCallSite1) ||
        !matches(base, kRvaCallSite2, kSigCallSite2)) {
        return false;
    }

    void** const iat_slot = reinterpret_cast<void**>(base + kRvaIatD3D11CreateDevice);
    void* const detour = reinterpret_cast<void*>(&on_d3d11_create_device);

    // If d3d11.dll is already mapped, resolve expected D3D11CreateDevice before locking.
    FARPROC expected_d3d11 = nullptr;
    if (HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll")) {
        expected_d3d11 = GetProcAddress(d3d11, "D3D11CreateDevice");
    }

#ifdef V3_TASK_QUEUE
    WriterLockGuard writer_guard;
#endif
    void* const current = *iat_slot;
    if (!current) return false;
    if (current == detour) {
        if (g_hooked.load(std::memory_order_acquire) && g_iat_slot == iat_slot &&
            g_orig_create_device.load(std::memory_order_acquire) != nullptr) {
            g_mode.store(mode, std::memory_order_release);
            return true;
        }
        return false;
    }
    if (expected_d3d11 != nullptr && current != reinterpret_cast<void*>(expected_d3d11)) {
        return false;
    }

#ifdef V3_TASK_QUEUE
    if (v3_hook_claim(iat_slot, V3MF_HOOK_PATCH, sizeof(void*)) != V3MF_OK) {
        return false;
    }
#endif

    g_calls.store(0u, std::memory_order_relaxed);
    g_applied.store(0u, std::memory_order_relaxed);
    g_retries.store(0u, std::memory_order_relaxed);
    g_skipped.store(0u, std::memory_order_relaxed);

    // Publish orig and mode with release semantics strictly before exposing detour via IAT CAS.
    g_orig_create_device.store(reinterpret_cast<CreateDeviceFn>(current),
                               std::memory_order_release);
    g_mode.store(mode, std::memory_order_release);
    if (!patch_iat_slot_cas(iat_slot, current, detour)) {
        g_orig_create_device.store(nullptr, std::memory_order_release);
        g_mode.store(Mode::Off, std::memory_order_release);
#ifdef V3_TASK_QUEUE
        v3_hook_release(iat_slot, V3MF_HOOK_PATCH);
#endif
        return false;
    }
#ifdef V3_TASK_QUEUE
    v3_hook_update(iat_slot, V3MF_HOOK_PATCH, V3MF_HOOK_ACTIVE, 1u);
#endif
    g_iat_slot = iat_slot;
    g_hooked.store(true, std::memory_order_release);
    return true;
}

bool rollback() noexcept {
#ifdef V3_TASK_QUEUE
    WriterLockGuard writer_guard;
#endif
    if (!g_hooked.load(std::memory_order_acquire) || !g_iat_slot) {
        g_mode.store(Mode::Off, std::memory_order_release);
        return true;
    }
    CreateDeviceFn const orig = g_orig_create_device.load(std::memory_order_acquire);
    void* const detour = reinterpret_cast<void*>(&on_d3d11_create_device);
    g_mode.store(Mode::Off, std::memory_order_release);
    if (!orig || !patch_iat_slot_cas(g_iat_slot, detour, reinterpret_cast<void*>(orig))) {
#ifdef V3_TASK_QUEUE
        v3_hook_update(g_iat_slot, V3MF_HOOK_PATCH, V3MF_HOOK_RETAINED, 0u);
#endif
        return false;
    }
#ifdef V3_TASK_QUEUE
    v3_hook_release(g_iat_slot, V3MF_HOOK_PATCH);
#endif
    g_iat_slot = nullptr;
    g_hooked.store(false, std::memory_order_release);
    return true;
}

bool is_hooked() noexcept {
    return g_hooked.load(std::memory_order_acquire);
}

std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0u;
    Stats st{};
    st.calls = g_calls.load(std::memory_order_relaxed);
    st.applied = g_applied.load(std::memory_order_relaxed);
    st.retries = g_retries.load(std::memory_order_relaxed);
    st.skipped = g_skipped.load(std::memory_order_relaxed);
    return format_summary(buf, cap, g_hooked.load(std::memory_order_acquire) ? 1u : 0u,
                          g_mode.load(std::memory_order_relaxed), st);
}

} // namespace v3::gfx_driver_opt
