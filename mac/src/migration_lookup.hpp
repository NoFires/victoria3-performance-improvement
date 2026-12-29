#pragma once
// Borrowed view of one country's culture table, for the two callers that look up a single culture
// in a deep copy and free it again (1.15.3 arm64). Free of game dependencies.
#include "read.hpp"

namespace v3mac::migration_lookup {

struct Allocator {
    struct Methods {
        void* reserved[2];
        void* (*allocate)(Allocator*, std::size_t bytes, std::size_t align);
        void (*release)(Allocator*, void* data);
    };
    const Methods* methods;
};
static_assert(offsetof(Allocator::Methods, release) == 0x18);

// Header of CPdxHashMap and CPdxUnorderedMap: robin-hood slots, distance 0 = empty.
struct Table {
    const std::uint8_t* slots;
    std::int32_t count;
    std::int32_t mask;
    std::uint8_t max_distance;  // the slot at mask + max_distance + 1 marks the end
    std::uint8_t unused[3];
    float load_factor;
    Allocator* allocator;
};
static_assert(sizeof(Table) == 0x20);

inline void keep(Allocator*, void*) {}
inline constexpr Allocator::Methods kKeep{{}, nullptr, keep};
inline Allocator keeper{&kKeep};

// The native probe of both levels: a 4-byte FNV-1a key that sits 4 bytes after the distance.
// Countries: stride 0x30, distance at +4, Table at +0x10. Cultures: stride 0xc, distance at +0, int at +8.
template<std::size_t Stride, std::size_t Distance>
const std::uint8_t* find(const Table& table, std::uint32_t key) {
    std::uint32_t hash = 0x811c9dc5u;
    for (int shift = 0; shift < 32; shift += 8) hash = (hash ^ (key >> shift & 0xff)) * 0x01000193u;
    const auto* slot = table.slots + std::size_t{hash & static_cast<std::uint32_t>(table.mask)} * Stride;
    const auto* end = table.slots + (static_cast<std::size_t>(table.mask) + table.max_distance + 1) * Stride;
    for (std::uint8_t distance = 1; slot[Distance] >= distance; ++distance, slot += Stride)
        if (read<std::uint32_t>(slot, Distance + 4) == key) return slot == end ? nullptr : slot;
    return nullptr;
}

// The found table itself, with a release that does nothing. False if the country is absent.
inline bool borrow(const Table& countries, std::uint32_t country, Table& out) {
    const auto* slot = find<0x30, 4>(countries, country);
    if (!slot) return false;
    out = read<Table>(slot, 0x10);
    out.allocator = &keeper;
    return true;
}

// Same culture -> value pairs. The native copy is rehashed to a capacity of its own, so mask and
// max_distance may differ and only the contents can be compared.
inline bool same(const Table& copy, const Table& view) {
    const auto slots = [](const Table& t) { return static_cast<std::size_t>(t.mask) + t.max_distance + 1; };
    std::int32_t held = 0, matched = 0;
    for (std::size_t i = 0; i < slots(view); ++i) held += view.slots[i * 0xc] != 0;
    for (std::size_t i = 0; i < slots(copy); ++i) {
        const auto* slot = copy.slots + i * 0xc;
        if (!*slot) continue;
        const auto* other = find<0xc, 0>(view, read<std::uint32_t>(slot, 4));
        if (!other || read<std::int32_t>(other, 8) != read<std::int32_t>(slot, 8)) return false;
        ++matched;
    }
    return view.count == copy.count && held == copy.count && matched == copy.count;
}

} // namespace v3mac::migration_lookup
