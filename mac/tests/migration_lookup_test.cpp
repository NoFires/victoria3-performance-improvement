// Tests migration_lookup.hpp against the native path transcribed from 1.15.3 arm64: probe the
// country table (100c4ae64), deep copy the culture table (100c4b028), look one culture up
// (100c45c54..100c45d14) and release the copy.
#include "../src/migration_lookup.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include <vector>

using namespace v3mac::migration_lookup;
using v3mac::read;

namespace {

using Bytes = std::vector<std::uint8_t>;
using Entries = std::vector<std::pair<std::uint32_t, Bytes>>;

std::uint32_t fnv(std::uint32_t key) {
    std::uint32_t h = 0x811c9dc5u;
    for (int i = 0; i < 4; ++i) h = (h ^ reinterpret_cast<const std::uint8_t*>(&key)[i]) * 0x01000193u;
    return h;
}

struct Owned {
    Bytes bytes;
    Table table{};
};

// Robin-hood table as built by Rehash (1005baef8): 2^log2 buckets, max distance log2 + 2 and a
// 0xff end marker behind the last slot. log2 = 0 gives the shared empty table.
std::unique_ptr<Owned> build(std::size_t stride, std::size_t distance, std::size_t value, const Entries& entries, int log2) {
    for (;; ++log2) {
        auto out = std::make_unique<Owned>();
        const std::int32_t mask = log2 ? (1 << log2) - 1 : 0;
        const int furthest = log2 ? log2 + 2 : 0;
        out->bytes.assign(static_cast<std::size_t>(mask + furthest + 2) * stride, 0);
        out->bytes[static_cast<std::size_t>(mask + furthest + 1) * stride + distance] = 0xff;
        bool fits = log2 || entries.empty();
        for (const auto& [key, payload] : entries) {
            if (!fits) break;
            Bytes element(stride);
            std::memcpy(&element[distance + 4], &key, 4);
            std::copy(payload.begin(), payload.end(), element.begin() + static_cast<std::ptrdiff_t>(value));
            element[distance] = 1;
            for (std::size_t i = fnv(key) & static_cast<std::uint32_t>(mask);; ++i) {
                auto* slot = &out->bytes[i * stride];
                if (!slot[distance]) {
                    std::copy(element.begin(), element.end(), slot);
                    break;
                }
                if (slot[distance] < element[distance]) std::swap_ranges(element.begin(), element.end(), slot);
                if (++element[distance] > furthest) {
                    fits = false;
                    break;
                }
            }
        }
        if (!fits) continue;
        out->table = {out->bytes.data(), static_cast<std::int32_t>(entries.size()), mask,
                      static_cast<std::uint8_t>(furthest), {}, 0.9f, nullptr};
        return out;
    }
}

template<class T>
Bytes bytes_of(const T& v) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
    return {p, p + sizeof(T)};
}

// CopyOther: nothing to do below one element, else rehash to a size derived from the count.
std::unique_ptr<Owned> copy_other(const Table& source) {
    if (source.count < 1) return build(0xc, 0, 8, {}, 0);
    const float spread = std::max(1.0f / source.load_factor, 1.9f);
    const int wanted = static_cast<int>(static_cast<float>(source.count) * spread + 1.0f);
    const int log2 = wanted < 2 ? 3 : std::max(32 - __builtin_clz(static_cast<unsigned>(wanted - 1)), 3);
    Entries entries;
    const auto* slot = source.slots;
    for (std::int32_t left = source.count; left > 0; slot += 0xc)
        if (*slot) {
            entries.push_back({read<std::uint32_t>(slot, 4), bytes_of(read<std::int32_t>(slot, 8))});
            --left;
        }
    return build(0xc, 0, 8, entries, log2);
}

// The caller's inline lookup.
std::int32_t caller_lookup(const Table& t, std::uint32_t culture, std::int32_t otherwise) {
    const auto* slot = t.slots + std::size_t{fnv(culture) & static_cast<std::uint32_t>(t.mask)} * 12;
    const auto* end = t.slots + (static_cast<std::size_t>(t.mask) + t.max_distance) * 12 + 12;
    const auto* hit = end;
    if (slot[0]) {
        std::uint32_t distance = 1;
        do {
            if (read<std::uint32_t>(slot, 4) == culture) {
                hit = slot;
                break;
            }
            ++distance;
            slot += 12;
        } while (slot[0] >= (distance & 0xff));
    }
    return hit != end ? read<std::int32_t>(hit, 8) : otherwise;
}

long checks = 0, failures = 0;
#define CHECK(c)                                                                     \
    do {                                                                             \
        ++checks;                                                                    \
        if (!(c) && ++failures <= 20) std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); \
    } while (0)

} // namespace

int main() {
    std::mt19937 random(1);
    const auto below = [&](std::uint32_t n) { return random() % n; };
    const auto missing = build(0xc, 0, 8, {}, 0);  // both callers pass an empty fallback

    for (int round = 0; round < 1500; ++round) {
        const std::uint32_t range = round % 3 ? 80 : 0xffffffff;  // dense ids collide more
        std::map<std::uint32_t, std::map<std::uint32_t, std::int32_t>> reference;
        std::map<std::uint32_t, std::unique_ptr<Owned>> inner;
        Entries countries;
        for (auto n = below(30); n > 0; --n) {
            const std::uint32_t country = random() % range;
            if (reference.contains(country)) continue;
            auto& cultures = reference[country];
            for (auto m = below(4) ? below(50) : 0; m > 0; --m)
                cultures[random() % range] = static_cast<std::int32_t>(random());
            Entries entries;
            for (const auto& [culture, people] : cultures) entries.push_back({culture, bytes_of(people)});
            std::shuffle(entries.begin(), entries.end(), random);
            // log2 0 is the shared empty table; a larger one stands for an emptied or reserved map
            const int log2 = entries.empty() && below(2) ? 0 : 3 + static_cast<int>(below(4));
            auto& owned = inner[country] = build(0xc, 0, 8, entries, log2);
            countries.push_back({country, bytes_of(owned->table)});
        }
        const auto outer = build(0x30, 4, 0x10, countries, countries.empty() ? 0 : 3);

        for (int query = 0; query < 60; ++query) {
            std::uint32_t country = random() % range, culture = random() % range;
            if (!reference.empty() && below(4)) {
                auto it = std::next(reference.begin(), below(static_cast<std::uint32_t>(reference.size())));
                country = it->first;
                if (!it->second.empty() && below(4))
                    culture = std::next(it->second.begin(), below(static_cast<std::uint32_t>(it->second.size())))->first;
            }
            const bool present = reference.contains(country);
            const std::int32_t otherwise = -7;
            std::int32_t expected = otherwise;
            if (present && reference[country].contains(culture)) expected = reference[country][culture];

            const auto copy = copy_other(present ? inner[country]->table : missing->table);
            CHECK(caller_lookup(copy->table, culture, otherwise) == expected);

            Table view{};
            const bool borrowed = borrow(outer->table, country, view);
            CHECK(borrowed == present);
            CHECK(caller_lookup(borrowed ? view : copy->table, culture, otherwise) == expected);
            if (!borrowed) continue;

            const auto& source = *inner[country];
            CHECK(view.slots == source.table.slots && view.mask == source.table.mask &&
                  view.max_distance == source.table.max_distance && view.allocator == &keeper);
            const Bytes before = source.bytes;
            view.allocator->methods->release(view.allocator, const_cast<std::uint8_t*>(view.slots));
            CHECK(source.bytes == before);
            CHECK(same(copy->table, view));
            if (!copy->table.count) continue;
            std::size_t at = 0;
            while (!copy->bytes[at]) at += 12;
            copy->bytes[at + 8] ^= 1;
            CHECK(!same(copy->table, view));
            copy->bytes[at + 8] ^= 1;
            --copy->table.count;
            CHECK(!same(copy->table, view));
        }
    }
    std::printf("migration_lookup_test: %ld checks, %ld failures\n", checks, failures);
    return failures != 0;
}
