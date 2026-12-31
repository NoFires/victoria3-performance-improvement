#pragma once

#include <cstdint>
#include <span>

namespace v3::auto_place {

// Offline snapshots for 1.15.3. Pointers identify entries in a frozen catalog,
// never live engine objects. Validity and the regional type are resolved by the owner.
struct Type {
    std::uint32_t id;
    bool valid;
};
struct Group {
    std::uint64_t flags;
    const Type* fixed;
};
struct State {
    std::uint32_t id;
    std::span<const Group> groups;
    const Type* regional;
    const Type* last; // null for a state skipped at 0xdcf54f

    // 0xdcf6f0..0xdcf86c. Keep duplicates. The reserved type is appended
    // once, even when the group loop accepted nothing.
    template<class Visit>
    void candidates(Visit&& visit) const {
        if (!last) return;
        for (const auto& group : groups) {
            if (!(group.flags & (1u << 9))) continue;
            const Type* type = group.flags & (1u << 6) ? regional : group.fixed;
            if (type && type->valid && type != last) visit(*type);
        }
        visit(*last);
    }
};

constexpr std::uint32_t missing = UINT32_MAX;
struct Bucket {
    std::uint64_t key;
    std::uint32_t building;
    std::uint8_t distance;
};

// 0xdcf968 -> 0xb033d0. The span includes the overflow area, excludes the end
// sentinel and contains one occupied bucket per key. Distance starts at one.
struct Index {
    std::span<const Bucket> buckets;
    std::uint32_t mask;

    std::uint32_t find(std::uint64_t key) const noexcept {
        std::uint32_t h = 0x811c9dc5u;
        for (unsigned shift = 0; shift < 64; shift += 8)
            h = (h ^ std::uint8_t(key >> shift)) * 0x01000193u;
        std::uint32_t pos = h & mask;
        for (unsigned d = 1; pos < buckets.size() && d <= buckets[pos].distance; ++d, ++pos)
            if (buckets[pos].key == key) return pos;
        return missing;
    }

    std::uint32_t resolve(std::uint64_t key, std::uint32_t hint) const noexcept {
        if (hint >= buckets.size() || !buckets[hint].distance || buckets[hint].key != key)
            hint = find(key);
        return hint == missing ? missing : buckets[hint].building;
    }
};

constexpr std::uint64_t key(std::uint32_t state, const Type& type) noexcept {
    return (std::uint64_t(type.id) << 32) | state;
}

// Caller-owned storage. Workers query disjoint [first, end) ranges, then join.
// Store bucket positions only. A cached miss or building ID would be stale
// after an earlier placement, including a duplicate type in the same state.
struct Batch {
    std::span<std::uint32_t> hints;
    std::size_t stride;

    bool query(std::span<const State> states, Index index, std::size_t first,
               std::size_t end) const noexcept {
        if (!stride || first > end || end > states.size() || end > hints.size() / stride)
            return false;
        for (auto i = first; i < end; ++i) {
            const State& state = states[i];
            auto row = hints.subspan(i * stride, stride);
            std::size_t n = 0;
            state.candidates([&](const Type& type) {
                if (n < stride) row[n++] = index.find(key(state.id, type));
            });
            while (n < stride) row[n++] = missing;
        }
        return true;
    }

    // Only the owner executes the state preamble (including 0xdcf5f8), then
    // supplies a fresh, frozen candidate view. Reacquire the live index before
    // EACH lookup. The original placement rules and writes stay in apply().
    template<class Prepare, class CurrentIndex, class Apply>
    bool commit(std::size_t count, Prepare&& prepare, CurrentIndex&& current_index,
                Apply&& apply) const {
        if (!stride || count > hints.size() / stride) return false;
        for (std::size_t i = 0; i < count; ++i) {
            const State state = prepare(i);
            const auto row = hints.subspan(i * stride, stride);
            std::size_t n = 0;
            state.candidates([&](const Type& type) {
                const auto hint = n < stride ? row[n++] : missing;
                const auto building = current_index().resolve(key(state.id, type), hint);
                apply(i, type, building);
            });
        }
        return true;
    }
};

} // namespace v3::auto_place
