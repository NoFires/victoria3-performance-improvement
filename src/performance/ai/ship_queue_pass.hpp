#pragma once

#include "ship_queue_seen.hpp"
#include <bit>
#include <cstdint>
#include <cstring>

namespace v3::ship_queue_batch_fast::pass {

using I64 = std::int64_t;
using Entry = const unsigned char*;
struct Pair {
    I64 used, allocated;
    bool operator==(const Pair&) const = default;
};
struct Modifiers { void* owner; I64 value; };
static_assert(sizeof(Pair) == 16 && sizeof(Modifiers) == 16);

template<class T>
T read(const unsigned char* data) {
    T value{};
    std::memcpy(&value, data, sizeof(value));
    return value;
}

inline I64 subtract(I64 lhs, I64 rhs) {
    return std::bit_cast<I64>(static_cast<std::uint64_t>(lhs) - static_cast<std::uint64_t>(rhs));
}

inline I64 available(I64 total, I64 spent) {
    const auto d = subtract(total, spent);
    return d > 0 ? d : 0;
}

struct Scratch {
    ship_dedup::Seen<4096> ids;
    bool busy = false;
};
struct Range { const Entry* entries; std::int32_t count; };

// Only needed if the native budget calculation itself grew the list beyond
// the preflight bound. Do not start another transaction in this case.
inline bool first_linear(const Entry* rows, std::int32_t index, std::uint32_t id) {
    for (std::int32_t j = 0; j < index; ++j)
        if (read<std::uint32_t>(rows[j] + 8) == id) return false;
    return true;
}

// Only the direct d4e850 caller owns this inline vector (d80190).
// The caller still destroys its own storage. The native append helper handles growth.
inline bool can_enter(const unsigned char* queue, const unsigned char* out,
                      unsigned flags, bool active, const Scratch& scratch) {
    if (!active || scratch.busy || !queue || !out || (flags & (2u | (1u << 26))) || queue[0x54])
        return false;
    const auto n = read<std::int32_t>(queue + 0x1c);
    return n >= 64 && n <= 4096 && n <= read<std::int32_t>(queue + 0x18) &&
           read<const void*>(queue + 0x10) &&
           read<const void*>(out) == out + 0x20 && read<std::int32_t>(out + 8) == 13 &&
           read<std::int32_t>(out + 12) == 0 && read<const void*>(out + 16) == out + 0x18;
}

// 0xd4e3c0 checks budget before processing each ID. Duplicates append one
// zero pair but never consume budget. Keep every original fixed-point call.
template<class Source, class Prepare, class Compute, class Append>
bool run(Scratch& scratch, Source source, Prepare prepare, Compute compute, Append append) {
    if (scratch.busy) return false;
    const auto input = source();
    if (!input.entries || input.count < 1 || input.count > 4096) return false;
    struct Guard {
        bool& busy;
        ~Guard() { busy = false; }
    } guard{scratch.busy};
    scratch.busy = true;
    // No restart beyond this line: the native transaction and append can have effects.
    I64 budget = prepare();
    const auto [entries, count] = source(); // 0xd4e395, after native prefix
    const bool use_set = scratch.ids.reset(count);
    for (std::int32_t i = 0; i < count && budget > 0; ++i) {
        const auto item = entries[i];
        // One output buffer per item, alive through the synchronous native append.
        Pair pair{};
        const auto id = read<std::uint32_t>(item + 8);
        if (use_set ? scratch.ids.first(id) : first_linear(entries, i, id)) {
            compute(item, budget, pair);
            budget = subtract(budget, pair.used);
        }
        append(pair);
    }
    return true;
}

} // namespace v3::ship_queue_batch_fast::pass
