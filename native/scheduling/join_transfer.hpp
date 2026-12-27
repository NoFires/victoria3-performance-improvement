#pragma once
#include <cstddef>
#include <cstdint>

namespace v3::join_transfer {
inline void track_create(unsigned& depth, bool target, bool post) noexcept {
    // Nested transfers from other managers must not inherit the outer authorization.
    if (!depth && !target) return;
    if (!post) ++depth;
    else if (depth) --depth;
}

struct Config {
    std::int32_t chunk, simultaneous;
    std::uint8_t fast, initialized;
};
static_assert(sizeof(Config) == 12);

constexpr bool tune(Config& cfg, int iface, unsigned role) noexcept {
    if (iface != 2 || !cfg.initialized || cfg.fast ||
        cfg.chunk <= 0 || cfg.simultaneous <= 0) return false;
    // The sender divides by chunk, the receiver limits outstanding requests.
    if (role == 2 && cfg.chunk > 0x78000) cfg.chunk = 0x78000;
    else if (role == 1 && cfg.simultaneous < 3) ++cfg.simultaneous;
    else return false;
    return true;
}

constexpr bool due(double elapsed) noexcept {
    return elapsed >= 0.008 && elapsed <= 1.0 / 12;
}

bool active() noexcept;
bool prepare(unsigned char* base, std::uint32_t mask);
std::size_t summary(char* out, std::size_t cap) noexcept;
} // namespace v3::join_transfer
