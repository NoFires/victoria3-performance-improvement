#pragma once

#include "../scheduling/pace.hpp"

namespace v3 {
// Recheck after a native callback, before reading any pointer from its old session.
struct UiLogic {
    const unsigned char* app{};
    const unsigned char* logic{};

    bool operator==(const UiLogic&) const noexcept = default;
};

inline UiLogic live_logic(const unsigned char* image) noexcept {
    if (!image || !__atomic_load_n(image + 0x5c9d6db, __ATOMIC_ACQUIRE)) return {};
    const auto* app = __atomic_load_n(
        reinterpret_cast<const unsigned char* const*>(image + 0x5c70d70), __ATOMIC_ACQUIRE);
    if (!app || !pace::settled_game_phase(__atomic_load_n(
            reinterpret_cast<const uint64_t*>(app + 0x588), __ATOMIC_ACQUIRE))) return {};
    const auto* logic = __atomic_load_n(
        reinterpret_cast<const unsigned char* const*>(app + 0x608), __ATOMIC_ACQUIRE);
    return {app, logic};
}
} // namespace v3
