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

namespace v3::gfx_driver_opt {
namespace {

static_assert(kFlagPreventInternalThreading == D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS);

using CreateDeviceFn = HRESULT (WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                         const D3D_FEATURE_LEVEL*, UINT, UINT,
                                         ID3D11Device**, D3D_FEATURE_LEVEL*,
                                         ID3D11DeviceContext**);

unsigned char* g_image = nullptr;
std::atomic<CreateDeviceFn> g_orig_create_device{nullptr};
std::atomic<Mode> g_mode{Mode::Off};
bool g_hooked = false;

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
    g_image = base;
    g_mode.store(Mode::Off, std::memory_order_release);
    g_hooked = false;
    g_calls.store(0u, std::memory_order_relaxed);
    g_applied.store(0u, std::memory_order_relaxed);
    g_retries.store(0u, std::memory_order_relaxed);
    g_skipped.store(0u, std::memory_order_relaxed);
    if (!enable || !base) return true;

    char env_buf[32]{};
    if (!read_env("V3PERF_DX11_NO_DRIVER_MT", env_buf, sizeof(env_buf))) {
        return true; // Strict opt-in: leave .rdata IAT completely untouched when unset.
    }
    const Mode mode = parse_mode(env_buf);
    if (mode == Mode::Off) return true;

    if (!matches(base, kRvaCallSite1, kSigCallSite1) ||
        !matches(base, kRvaCallSite2, kSigCallSite2)) {
        return true;
    }

    void** const iat_slot = reinterpret_cast<void**>(base + kRvaIatD3D11CreateDevice);
    void* current = *iat_slot;
    if (!current || current == reinterpret_cast<void*>(&on_d3d11_create_device)) {
        return true;
    }

    // If d3d11.dll is already mapped, verify IAT target matches exported D3D11CreateDevice.
    if (HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll")) {
        const FARPROC proc = GetProcAddress(d3d11, "D3D11CreateDevice");
        if (proc != nullptr && current != reinterpret_cast<void*>(proc)) {
            return true;
        }
    }

    // Publish orig and mode with release semantics strictly before exposing detour via IAT CAS.
    g_orig_create_device.store(reinterpret_cast<CreateDeviceFn>(current),
                               std::memory_order_release);
    g_mode.store(mode, std::memory_order_release);
    if (!patch_iat_slot_cas(iat_slot, current,
                            reinterpret_cast<void*>(&on_d3d11_create_device))) {
        g_orig_create_device.store(nullptr, std::memory_order_release);
        g_mode.store(Mode::Off, std::memory_order_release);
        return true;
    }
    g_hooked = true;
    return true;
}

std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0u;
    Stats st{};
    st.calls = g_calls.load(std::memory_order_relaxed);
    st.applied = g_applied.load(std::memory_order_relaxed);
    st.retries = g_retries.load(std::memory_order_relaxed);
    st.skipped = g_skipped.load(std::memory_order_relaxed);
    return format_summary(buf, cap, g_hooked ? 1u : 0u,
                          g_mode.load(std::memory_order_relaxed), st);
}

} // namespace v3::gfx_driver_opt
