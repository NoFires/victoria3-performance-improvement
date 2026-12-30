#pragma once

#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace v3::load_crash_guard {

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
// Guards CStateRegionTemplate lookup (0x1925d40) against null app / logic / state_regions
// during load-time UI DataModel queries, returning the engine's own invalid sentinel object.
inline constexpr std::uintptr_t kRvaResolveStateRegion = 0x1925d40u;
inline constexpr std::uintptr_t kRvaStateRegionCheck = 0x1925d6eu;
inline constexpr std::uintptr_t kRvaSentinelLea = 0x1925d8fu;
inline constexpr std::uintptr_t kRvaCallsite = 0x2200efbu;
inline constexpr std::uintptr_t kRvaDownstream = 0x95d240u;

inline constexpr std::uintptr_t kRvaAppPtr = 0x5c70d70u;
inline constexpr std::uintptr_t kRvaInvalidSentinelPtr = 0x5ca72f8u;
inline constexpr std::size_t kOffAppLogic = 0x608u;
inline constexpr std::size_t kOffLogicStateRegions = 0x120u;

using ResolveFn = const void* (WINAPI*)(const void*);

inline unsigned char* g_image = nullptr;
inline ResolveFn g_orig = nullptr;
inline bool g_hooked = false;
inline std::atomic<unsigned long long> g_guarded{0};

inline bool env_enabled(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

template <std::size_t N>
inline bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline const void* try_sentinel(const unsigned char* base) noexcept {
    if (!base) return nullptr;
    const auto* app = __atomic_load_n(
        reinterpret_cast<const unsigned char* const*>(base + kRvaAppPtr), __ATOMIC_ACQUIRE);
    if (app) {
        const auto* logic = __atomic_load_n(
            reinterpret_cast<const unsigned char* const*>(app + kOffAppLogic), __ATOMIC_ACQUIRE);
        if (logic) {
            const void* regions = __atomic_load_n(
                reinterpret_cast<const void* const*>(logic + kOffLogicStateRegions),
                __ATOMIC_ACQUIRE);
            if (regions) return nullptr;
        }
    }
    return __atomic_load_n(
        reinterpret_cast<const void* const*>(base + kRvaInvalidSentinelPtr), __ATOMIC_ACQUIRE);
}

inline const void* WINAPI hook_resolve_state_region(const void* self) {
    if (const void* sentinel = try_sentinel(g_image)) {
        g_guarded.fetch_add(1, std::memory_order_relaxed);
        return sentinel;
    }
    return g_orig(self);
}

inline bool prepare(unsigned char* base, bool enabled = true) noexcept {
    g_image = base;
    g_hooked = false;
    g_orig = nullptr;
    if (!enabled || !base) return true;

    char opt[16]{};
    const DWORD n = GetEnvironmentVariableA("V3PERF_LOAD_CRASH_GUARD", opt, sizeof(opt));
    if (n > 0 && n < sizeof(opt) && !env_enabled(opt)) return true;

    if (!matches(base, kRvaResolveStateRegion,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x83\x3d\x77\xfb\xb3\x03\x00\x48\x8b\xd9\x75\x18\x48\x8d") ||
        !matches(base, kRvaStateRegionCheck,
                 "\x48\x8b\x05\xfb\xaf\x34\x04\x48\x8b\xcb\x48\x8b\x90\x08\x06\x00\x00\x48\x8b\x03\x48\x8b\xba\x20") ||
        !matches(base, kRvaSentinelLea, "\x48\x8b\x05\x62\x15\x38\x04") ||
        !matches(base, kRvaCallsite,
                 "\x48\x8b\xcb\xe8\x3d\x4e\x72\xff\x48\x8b\xc8\x48\x8b\x5c\x24\x58\x48\x83\xc4\x40\x5f\xe9\x2b\xc3") ||
        !matches(base, kRvaDownstream,
                 "\x48\x83\xec\x48\x8b\x41\x08\x48\x8b\x0d\xca\xf6\x34\x05\x89\x44\x24\x50\x48\x85\xc9\x75\x37\x48")) {
        return true;
    }

    if (MH_CreateHook(base + kRvaResolveStateRegion,
                      reinterpret_cast<void*>(&hook_resolve_state_region),
                      reinterpret_cast<void**>(&g_orig)) == MH_OK) {
        g_hooked = true;
    } else {
        g_orig = nullptr;
    }
    return true;
}

inline bool hooked() noexcept { return g_hooked; }

inline unsigned long long guarded_count() noexcept {
    return g_guarded.load(std::memory_order_relaxed);
}

inline std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap, "[load_crash_guard] hook=%u guarded=%llu\n",
        g_hooked ? 1u : 0u, guarded_count());
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

} // namespace v3::load_crash_guard
