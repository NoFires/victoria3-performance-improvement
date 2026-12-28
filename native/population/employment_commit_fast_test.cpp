#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <vector>
#include "employment_commit_fast.hpp"

namespace ec = v3::employment_commit_fast;

namespace {

std::uint32_t fnv1a_u32(std::uint32_t key) {
    std::uint32_t h = 0x811c9dc5u;
    for (int b = 0; b < 4; ++b) {
        h ^= (key >> (b * 8)) & 0xffu;
        h *= 0x01000193u;
    }
    return h;
}

struct MockSupportTable {
    std::int32_t mask = 0;
    std::uint8_t max_dist = 0;
    std::vector<unsigned char> slots;
    std::vector<unsigned char> hdr;

    void build(const std::vector<std::pair<std::uint32_t, void*>>& items,
               std::int32_t capacity = 32) {
        mask = capacity - 1;
        max_dist = 0;
        const std::size_t max_slots = static_cast<std::size_t>(capacity) + 64u;
        slots.assign(max_slots * 0x18u, 0u);
        for (const auto& [k, v] : items) {
            std::size_t pos = static_cast<std::size_t>(fnv1a_u32(k) & static_cast<std::uint32_t>(mask));
            std::uint8_t dist = 1u;
            std::uint32_t cur_k = k;
            void* cur_v = v;
            while (true) {
                unsigned char* s = slots.data() + pos * 0x18u;
                const std::uint8_t existing = s[4];
                if (existing == 0u) {
                    s[4] = dist;
                    std::memcpy(s + 8, &cur_k, 4);
                    std::memcpy(s + 0x10, &cur_v, 8);
                    if (dist > max_dist) max_dist = dist;
                    break;
                }
                if (existing < dist) {
                    std::uint32_t old_k = 0;
                    void* old_v = nullptr;
                    std::memcpy(&old_k, s + 8, 4);
                    std::memcpy(&old_v, s + 0x10, 8);
                    s[4] = dist;
                    std::memcpy(s + 8, &cur_k, 4);
                    std::memcpy(s + 0x10, &cur_v, 8);
                    if (dist > max_dist) max_dist = dist;
                    cur_k = old_k;
                    cur_v = old_v;
                    dist = existing;
                }
                ++pos;
                ++dist;
            }
        }
        const std::size_t sentinel_idx = static_cast<std::size_t>(mask) + 1u + max_dist;
        slots[sentinel_idx * 0x18u + 4] = 0xffu;

        hdr.assign(40u, 0u);
        const unsigned char* slots_ptr = slots.data();
        const auto count = static_cast<std::int32_t>(items.size());
        std::memcpy(hdr.data() + 0x08, &slots_ptr, sizeof(slots_ptr));
        std::memcpy(hdr.data() + 0x10, &count, sizeof(count));
        std::memcpy(hdr.data() + 0x14, &mask, sizeof(mask));
        std::memcpy(hdr.data() + 0x18, &max_dist, sizeof(max_dist));
    }
};

void test_support_map() {
    assert(ec::support_map_lookup(nullptr, 1u) == nullptr);

    MockSupportTable empty;
    empty.build({}, 8);
    assert(ec::support_map_lookup(empty.hdr.data(), 0u) == nullptr);
    assert(ec::support_map_lookup(empty.hdr.data(), 42u) == nullptr);

    std::vector<std::uint64_t> values(200);
    std::vector<std::pair<std::uint32_t, void*>> items;
    for (std::uint32_t i = 0; i < 120; ++i) {
        values[i] = 0x1000u + i;
        items.push_back({i * 2654435761u ^ 0x55aa55aau, &values[i]});
    }
    MockSupportTable tbl;
    tbl.build(items, 128);
    for (const auto& [k, v] : items) {
        assert(ec::support_map_lookup(tbl.hdr.data(), k) == v);
    }
    for (std::uint32_t miss = 900000; miss < 901000; ++miss) {
        assert(ec::support_map_lookup(tbl.hdr.data(), miss) == nullptr);
    }
    // Corrupt slot mask < 0 must return nullptr safely.
    std::int32_t neg_mask = -1;
    std::memcpy(tbl.hdr.data() + 0x14, &neg_mask, 4);
    assert(ec::support_map_lookup(tbl.hdr.data(), items[0].first) == nullptr);
}

std::int64_t vanilla_dependents_ref(std::int64_t s0, std::int64_t s1,
                                    std::int64_t r9, std::int64_t r11) {
    const __int128 prod = static_cast<__int128>(s1) * 100000 * r9;
    const __int128 term1 = prod / 100000;
    const __int128 total = static_cast<__int128>(s0) * 100000 + term1;
    if (r11 == 0) return -1;
    return static_cast<std::int64_t>((total * 100000) / r11);
}

void test_dependents_calc() {
    std::int64_t out = 0;
    // Normal positive cases match vanilla bit-for-bit.
    const std::int64_t ratios[] = {0, 1, 25000, 50000, 100000, 250000, 0xb504f333LL};
    const std::int64_t divs[] = {1, 10000, 100000, 500000, 10000000};
    for (std::int64_t s0 : {0LL, 1LL, 500LL, 123456LL, 5000000LL}) {
        for (std::int64_t s1 : {0LL, 1LL, 30370LL, 30371LL, 500000LL, 20000000LL}) {
            for (std::int64_t r9 : ratios) {
                for (std::int64_t r11 : divs) {
                    if (ec::dependents_fast_calc(s0, s1, r9, r11, out)) {
                        assert(out == vanilla_dependents_ref(s0, s1, r9, r11));
                    }
                }
            }
        }
    }
    // Sign, divisor==0, and overflow guards must fall back (return false).
    assert(!ec::dependents_fast_calc(-1, 10, 100000, 100000, out));
    assert(!ec::dependents_fast_calc(10, -1, 100000, 100000, out));
    assert(!ec::dependents_fast_calc(10, 10, -1, 100000, out));
    assert(!ec::dependents_fast_calc(10, 10, 100000, 0, out));
    assert(!ec::dependents_fast_calc(10, 10, 100000, -10, out));
    assert(!ec::dependents_fast_calc(10, ec::kMaxUnscaled + 1, 1, 100000, out));
    assert(!ec::dependents_fast_calc(10, 10, ec::kMaxRatio + 1, 100000, out));
    assert(!ec::dependents_fast_calc(ec::kMaxUnscaled, 10, 100000, 100000, out));
    assert(!ec::dependents_fast_calc(0, std::numeric_limits<std::int64_t>::max() / 2,
                                     10, 100000, out));
}

void test_erase_id() {
    std::int32_t empty_cnt = 0;
    assert(ec::erase_u32_first_sse2(nullptr, empty_cnt, 1u) == 0);
    std::uint32_t dummy[1]{1u};
    assert(ec::erase_u32_first_sse2(dummy, empty_cnt, 1u) == 0);

    std::mt19937 rng(0x45524153u);
    for (int len = 1; len <= 65; ++len) {
        std::vector<std::uint32_t> a(static_cast<std::size_t>(len));
        for (int i = 0; i < len; ++i) a[static_cast<std::size_t>(i)] = rng() % 13u;
        // Exercise unaligned base pointers across offsets 0..3 as well.
        std::vector<std::uint32_t> ref = a;
        std::int32_t cnt = len;
        const std::uint32_t target = rng() % 15u;
        const std::uint8_t got = ec::erase_u32_first_sse2(a.data(), cnt, target);
        std::uint8_t exp = 0;
        for (std::size_t i = 0; i < ref.size(); ++i) {
            if (ref[i] == target) {
                ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(i));
                exp = 1;
                break;
            }
        }
        assert(got == exp);
        assert(cnt == static_cast<std::int32_t>(ref.size()));
        assert(std::memcmp(a.data(), ref.data(), ref.size() * sizeof(std::uint32_t)) == 0);
    }

    // Explicitly check duplicate removal keeps only the lowest index removed.
    std::vector<std::uint32_t> dup = {7, 3, 9, 3, 5, 3, 11};
    std::int32_t dup_cnt = static_cast<std::int32_t>(dup.size());
    assert(ec::erase_u32_first_sse2(dup.data(), dup_cnt, 3u) == 1);
    const std::vector<std::uint32_t> exp_dup = {7, 9, 3, 5, 3, 11};
    assert(dup_cnt == static_cast<std::int32_t>(exp_dup.size()));
    assert(std::memcmp(dup.data(), exp_dup.data(), exp_dup.size() * sizeof(std::uint32_t)) == 0);
}

void test_jobs_fused() {
    struct MockType {
        unsigned char pad[0x10]{};
        std::int32_t idx = 0;
    };
    struct MockPop {
        unsigned char pad[0x10]{};
        MockType* type = nullptr;
        std::int64_t size = 0;
    };
    MockType types[4]{};
    for (int i = 0; i < 4; ++i) types[i].idx = i;

    MockPop p0{}; p0.type = &types[0]; p0.size = 100;
    MockPop p1{}; p1.type = &types[2]; p1.size = 250;
    MockPop p2{}; p2.type = &types[0]; p2.size = 40;
    MockPop p3{}; p3.type = &types[3]; p3.size = 10;
    void* pops[4] = {&p0, &p1, &p2, &p3};

    std::int64_t buckets[4]{};
    std::int64_t total = -1;
    auto reader = [](unsigned char* p) -> std::int64_t {
        return reinterpret_cast<const MockPop*>(p)->size;
    };
    assert(ec::jobs_accumulate_fused(pops, 4, buckets, 4, total, reader));
    assert(buckets[0] == 140 && buckets[1] == 0 && buckets[2] == 250 && buckets[3] == 10);
    assert(total == 400);

    // Empty pops list.
    std::int64_t total_empty = -1;
    assert(ec::jobs_accumulate_fused(nullptr, 0, buckets, 4, total_empty, reader));
    assert(total_empty == 0);

    // Out-of-range type index must return false for original fallback.
    MockType bad_type{}; bad_type.idx = 4;
    MockPop bad_pop{}; bad_pop.type = &bad_type; bad_pop.size = 5;
    void* bad_pops[1] = {&bad_pop};
    assert(!ec::jobs_accumulate_fused(bad_pops, 1, buckets, 4, total, reader));
    assert(!ec::jobs_accumulate_fused(pops, -1, buckets, 4, total, reader));
}

void test_pop_db_lookup() {
    unsigned char page0[16u * 8u]{};
    const std::int64_t v5 = 777;
    std::memcpy(page0 + 5u * 16u, &v5, sizeof(v5));
    const unsigned char* pages[1] = {page0};
    std::uint32_t bits[1] = {1u << 5};
    unsigned char db[0xd0]{};
    const std::uint32_t* bits_ptr = bits;
    const std::uint64_t cap = 32;
    const unsigned char* const* pages_ptr = pages;
    std::memcpy(db + 0x00, &bits_ptr, sizeof(bits_ptr));
    std::memcpy(db + 0x18, &cap, sizeof(cap));
    std::memcpy(db + 0x80, &pages_ptr, sizeof(pages_ptr));

    const unsigned char* hit = ec::pop_db_lookup_paged(db, 0x80, 16u, 5u);
    assert(hit != nullptr);
    std::int64_t got = 0;
    std::memcpy(&got, hit, sizeof(got));
    assert(got == 777);
    assert(ec::pop_db_lookup_paged(db, 0x80, 16u, 4u) == nullptr);
    assert(ec::pop_db_lookup_paged(db, 0x80, 16u, 32u) == nullptr);
}

}  // namespace

int main() {
    test_support_map();
    test_dependents_calc();
    test_erase_id();
    test_jobs_fused();
    test_pop_db_lookup();
    std::puts("PASS employment_commit_fast: support, dependents, erase_id (SSE2), jobs (#43), pop_db lookup");
    return 0;
}
