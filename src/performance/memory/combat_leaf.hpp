#pragma once
#include <cstdint>
#include <cstring>

namespace v3::combat_leaf {
template<class T>
inline T read(const unsigned char* p) noexcept {
    T v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

// 0x850830 uses both bytes of the modifier key in little-endian order.
inline std::uint32_t hash(std::uint16_t key) noexcept {
    const auto low = (0x811c9dc5u ^ (key & 255u)) * 0x1000193u;
    return (low ^ (key >> 8)) * 0x1000193u;
}

// Only the key hash is shared. Always re-read the table, probe distance and value.
inline std::uint64_t lookup_hash(const unsigned char* table, std::uint16_t key,
                                 std::uint32_t h) noexcept {
    const auto* slots = read<const unsigned char*>(table + 8);
    const auto mask = read<std::uint32_t>(table + 0x14);
    // 0x850875 probes the first in-range bucket before consulting the tail length.
    auto i = h & mask;
    auto slot = slots + 24ull * i;
    if (!slot[4]) return 0;
    if (read<std::uint16_t>(slot + 8) == key) return read<std::uint64_t>(slot + 16);
    const auto end = mask + table[0x18] + 1u;
    for (std::uint32_t distance = 2; ++i < end; ++distance) {
        slot += 24;
        if (slot[4] < distance) break;
        if (read<std::uint16_t>(slot + 8) == key) return read<std::uint64_t>(slot + 16);
    }
    return 0;
}

inline std::uint64_t lookup(const unsigned char* table, std::uint16_t key) noexcept {
    return lookup_hash(table, key, hash(key));
}
} // namespace v3::combat_leaf
