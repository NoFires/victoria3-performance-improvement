#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../scheduling/mp_state.hpp"
#ifdef V3_PROFILE
#include "infra_parallel.hpp"
#endif

namespace v3::infra_sync_fix {

// CTickTask_UpdateStateInfrastructure setup (victoria3.exe 1.15.3).
// Sets desc[0] |= 1 (parallel) and binds lambda 0xe314c0 -> 0xdde0f0, whose
// downstream 0xcbb2e0 -> 0xcbb150 -> 0x1526fe0 path mutates edge/node/region
// order state without locking. In multiplayer (role 1/2), flip bit 0 -> bit 1
// so 0x14803bc runs one deterministic serial [0, count) pass.
inline constexpr std::uintptr_t kInfraTaskSetupRva = 0xdde080u;
inline constexpr std::uintptr_t kMpRoleRva = mp_state::kRvaMpRole;
inline constexpr char kInfraTaskSetupSig[25] =
    "\x48\x83\xec\x68\x48\x8b\x42\x08\x48\x8b\x88\x20\x01\x00\x00\x48\x81\xc1\x78\x1c\x00\x00\x48\x89";

inline constexpr std::uint32_t kFlagParallel = 1u;
inline constexpr std::uint32_t kFlagSerialSinglePass = 2u;

using SetupFn = void (WINAPI*)(void*, std::uint32_t*);

inline bool parse_env_enabled(const wchar_t* value) noexcept {
    if (!value || !value[0]) return true;
    return !(value[0] == L'0' && value[1] == L'\0');
}

inline bool should_serialize_role(unsigned role) noexcept {
    return role == 1u || role == 2u;
}

inline std::uint32_t rewrite_flags(unsigned role, std::uint32_t flags, bool* changed = nullptr) noexcept {
    const bool flip = should_serialize_role(role) && (flags & kFlagParallel) != 0u;
    if (changed) *changed = flip;
    return flip ? ((flags & ~kFlagParallel) | kFlagSerialSinglePass) : flags;
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  bool enabled, std::uint64_t serialized) noexcept {
    if (!buf || !cap || !enabled) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[diag_infra_fix] enabled=1 serialized=%llu\n",
        static_cast<unsigned long long>(serialized));
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

inline const unsigned char* g_image{nullptr};
inline std::atomic<bool> g_enabled{false};
inline SetupFn orig_setup{nullptr};
#ifdef V3_PROFILE
inline std::atomic<std::uint64_t> g_serialized{0};
#endif

inline bool env_enabled() noexcept {
    wchar_t buf[16]{};
    const DWORD n = GetEnvironmentVariableW(L"V3PERF_INFRA_SERIAL", buf, 16);
    if (n == 0 || n >= 16) return true;
    return parse_env_enabled(buf);
}

inline void apply_post_setup(const unsigned char* base, std::uint32_t* desc) noexcept {
    if (!base || !desc) return;
    const unsigned role = mp_state::role_relaxed(base);
    bool changed = false;
    const std::uint32_t next = rewrite_flags(role, *desc, &changed);
    if (changed) {
#ifdef V3_PROFILE
        if (infra_parallel::eligible(desc)) return;
#endif
        *desc = next;
#ifdef V3_PROFILE
        g_serialized.fetch_add(1, std::memory_order_relaxed);
#endif
    }
}

inline void WINAPI hook_setup(void* self, std::uint32_t* desc) {
    orig_setup(self, desc);
    if (g_enabled.load(std::memory_order_acquire)) {
        apply_post_setup(g_image, desc);
    }
}

inline bool install(unsigned char* base, bool enabled) noexcept {
    g_enabled.store(false, std::memory_order_release);
#ifdef V3_PROFILE
    g_serialized.store(0, std::memory_order_relaxed);
#endif
    if (!enabled || !env_enabled()) return true;
    if (!base || std::memcmp(base + kInfraTaskSetupRva, kInfraTaskSetupSig, 24) != 0) return false;
    auto* target = base + kInfraTaskSetupRva;
    void* original = nullptr;
    if (MH_CreateHook(target, reinterpret_cast<void*>(hook_setup), &original) != MH_OK) {
        orig_setup = nullptr;
        g_image = nullptr;
        return false;
    }
    orig_setup = reinterpret_cast<SetupFn>(original);
    g_image = base;
    if (!orig_setup || MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        orig_setup = nullptr;
        g_image = nullptr;
        return false;
    }
    g_enabled.store(true, std::memory_order_release);
#ifdef V3_PROFILE
    infra_parallel::install(base);
#endif
    return true;
}

inline std::size_t summary(char* buf, std::size_t cap) noexcept {
#ifdef V3_PROFILE
    if (!buf || !cap || !g_enabled.load(std::memory_order_acquire)) return 0;
    const auto n = format_summary(buf, cap, true, g_serialized.load(std::memory_order_relaxed));
    return n + infra_parallel::summary(buf + n, cap - n);
#else
    (void)buf;
    (void)cap;
    return 0;
#endif
}

} // namespace v3::infra_sync_fix
