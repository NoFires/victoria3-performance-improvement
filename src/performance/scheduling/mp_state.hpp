#pragma once

#include <cstdint>
#include <stdint.h>

namespace v3::mp_state {

// Single source of truth for Victoria 3 1.15.3 multiplayer role and alternate flag RVAs.
// Header-only, lock-free, zero cross-DLL overhead. Callers MUST preserve their existing
// single-flag vs dual-flag semantics and RELAXED vs ACQUIRE memory ordering.
inline constexpr std::uintptr_t kRvaMpRole = 0x5c9d578u;
inline constexpr std::uintptr_t kRvaMpFlagAlt = 0x5c9d6d0u;

inline uint8_t role_relaxed(const unsigned char* base) noexcept {
    return base ? __atomic_load_n(base + kRvaMpRole, __ATOMIC_RELAXED) : UINT8_MAX;
}

inline uint8_t role_acquire(const unsigned char* base) noexcept {
    return base ? __atomic_load_n(base + kRvaMpRole, __ATOMIC_ACQUIRE) : UINT8_MAX;
}

inline uint8_t flag_alt_relaxed(const unsigned char* base) noexcept {
    if (!base) return UINT8_MAX;
    const auto* ptr = reinterpret_cast<const uint32_t*>(base + kRvaMpFlagAlt);
    return __atomic_load_n(ptr, __ATOMIC_RELAXED) != 0u ? 1u : 0u;
}

inline bool is_singleplayer(const unsigned char* base) noexcept {
    return base && role_relaxed(base) == 0u && flag_alt_relaxed(base) == 0u;
}

} // namespace v3::mp_state
