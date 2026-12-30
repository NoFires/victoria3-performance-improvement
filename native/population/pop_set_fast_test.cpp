// Offline unit, equivalence, and concurrency test for pop_set_fast.hpp.
#include "pop_set_fast.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <random>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace v3::pop_set_fast;

namespace {

// Reference Robin-Hood CPdxHashSet<u32> matching Victoria 3 layout.
struct MockHashSet {
    std::vector<Bucket8> buckets{};
    std::int32_t count = 0;
    std::int32_t mask = 0;
    std::uint8_t max_dist = 16;

    explicit MockHashSet(std::int32_t pow2_size)
        : mask(pow2_size - 1), max_dist(32) {
        buckets.assign(static_cast<std::size_t>(mask + max_dist + 2), Bucket8{0, {}, 0});
        buckets[static_cast<std::size_t>(mask + max_dist + 1)].dist = 0xffu;
    }

    bool insert(std::uint32_t key) {
        if (find_robin_bucket(buckets.data(), mask, max_dist, key) != nullptr) return false;
        std::size_t idx = static_cast<std::size_t>(fnv1a_u32(key) & static_cast<std::uint32_t>(mask));
        std::uint8_t d = 1;
        std::uint32_t cur_k = key;
        while (idx < static_cast<std::size_t>(mask + max_dist + 1)) {
            if (buckets[idx].dist == 0) {
                buckets[idx].dist = d;
                buckets[idx].key = cur_k;
                ++count;
                return true;
            }
            if (buckets[idx].dist < d) {
                std::swap(d, buckets[idx].dist);
                std::swap(cur_k, buckets[idx].key);
            }
            ++idx;
            ++d;
        }
        assert(false && "MockHashSet overflow");
        return false;
    }

    void vanilla_erase(std::uint32_t key) {
        Bucket8* b = find_robin_bucket(buckets.data(), mask, max_dist, key);
        if (!b) return;
        erase_robin_bucket(b, buckets.data(), mask, max_dist, count);
    }
};

// Exact vanilla swap-with-back array erase matching 0x0fb4ec0..0x0fb4ef8.
void vanilla_array_erase(std::vector<std::uint32_t>& arr, std::uint32_t pop_id) {
    std::int32_t new_len = erase_small_array(arr.data(), static_cast<std::int32_t>(arr.size()), pop_id);
    arr.resize(static_cast<std::size_t>(new_len));
}

} // namespace

int main() {
    // 1. FNV-1a vector check (standard 32-bit FNV-1a on 4 little-endian bytes).
    {
        const std::uint32_t h0 = fnv1a_u32(0u);
        std::uint32_t ref = 0x811c9dc5u;
        for (int i = 0; i < 4; ++i) ref = (ref ^ 0u) * 0x01000193u;
        assert(h0 == ref);
        assert(fnv1a_u32(0x12345678u) != fnv1a_u32(0x12345679u));
    }

    // 2. FlatU32Map randomized 50,000-op stress vs std::unordered_map (tests cyclic backward-shift erase).
    {
        FlatU32Map fm;
        std::unordered_map<std::uint32_t, std::uint32_t> ref;
        std::mt19937 rng(0xC0DE60u);
        for (int step = 0; step < 50000; ++step) {
            const std::uint32_t k = rng() % 512u;
            const std::uint32_t op = rng() % 10u;
            if (op < 5u) {
                const std::uint32_t v = static_cast<std::uint32_t>(step);
                const bool ok_fm = fm.insert_unique(k, v, nullptr);
                const bool ok_ref = ref.emplace(k, v).second;
                assert(ok_fm == ok_ref);
            } else if (op < 8u) {
                const bool ok_fm = fm.erase(k, nullptr);
                const bool ok_ref = ref.erase(k) > 0;
                assert(ok_fm == ok_ref);
            } else {
                const std::uint32_t nv = static_cast<std::uint32_t>(step ^ 0x5555u);
                const bool ok_fm = fm.assign_existing(k, nv, nullptr);
                auto it = ref.find(k);
                const bool ok_ref = (it != ref.end());
                if (ok_ref) it->second = nv;
                assert(ok_fm == ok_ref);
            }
            if ((step & 255) == 0) {
                assert(fm.size() == ref.size());
                for (std::uint32_t probe = 0; probe < 512u; ++probe) {
                    std::uint32_t got = 0;
                    const bool found = fm.find(probe, got, nullptr);
                    auto it = ref.find(probe);
                    assert(found == (it != ref.end()));
                    if (found) assert(got == it->second);
                }
            }
        }
    }

    // 3. All layouts must give the same array and bucket order after every edit.
    auto stress = []<class Index>() {
        MockHashSet hs_fast(1024), hs_van(1024);
        std::vector<std::uint32_t> arr_fast, arr_van;
        Index shadow{};
        std::mt19937 rng(0x5E760u);

        // Populate 200 unique pops (well above kSmallArrayLimit = 64).
        for (std::uint32_t id = 1000; id < 1200; ++id) {
            assert(hs_fast.insert(id) && hs_van.insert(id));
            const std::int32_t prev = static_cast<std::int32_t>(arr_fast.size());
            arr_fast.push_back(id);
            arr_van.push_back(id);
            shadow.on_post_add(77u, arr_fast.data(), prev, prev + 1);
        }

        // Interleave adds (forcing reallocs!), removes (present + absent), and boundary at <=64.
        std::uint32_t next_id = 1200;
        for (int step = 0; step < 3000; ++step) {
            const int act = static_cast<int>(rng() % 10);
            if (act < 4 && hs_fast.count < 400) {
                const std::uint32_t id = next_id++;
                assert(hs_fast.insert(id) && hs_van.insert(id));
                const std::int32_t prev = static_cast<std::int32_t>(arr_fast.size());
                arr_fast.push_back(id);
                arr_van.push_back(id);
                shadow.on_post_add(77u, arr_fast.data(), prev, prev + 1);
            } else {
                // Pick either an existing id or an absent id.
                std::uint32_t target = 999999u;
                if (!arr_van.empty() && (rng() % 5 != 0)) {
                    target = arr_van[rng() % arr_van.size()];
                }
                // Vanilla path:
                Bucket8* bv = find_robin_bucket(hs_van.buckets.data(), hs_van.mask, hs_van.max_dist, target);
                if (bv) {
                    vanilla_array_erase(arr_van, target);
                    hs_van.vanilla_erase(target);
                }
                // Fast path:
                Bucket8* bf = find_robin_bucket(hs_fast.buckets.data(), hs_fast.mask, hs_fast.max_dist, target);
                assert((bf != nullptr) == (bv != nullptr));
                if (bf) {
                    std::int32_t len = static_cast<std::int32_t>(arr_fast.size());
                    if (len <= kSmallArrayLimit) {
                        len = erase_small_array(arr_fast.data(), len, target);
                        shadow.valid = false;
                    } else {
                        assert(shadow.remove_o1(77u, arr_fast.data(), len, target));
                    }
                    arr_fast.resize(static_cast<std::size_t>(len));
                    erase_robin_bucket(bf, hs_fast.buckets.data(), hs_fast.mask, hs_fast.max_dist, hs_fast.count);
                }
            }
            // Verify BIT-EXACT array contents AND hash bucket contents after every single step!
            assert(arr_fast == arr_van);
            assert(hs_fast.count == hs_van.count);
            assert(std::memcmp(hs_fast.buckets.data(), hs_van.buckets.data(),
                               hs_fast.buckets.size() * sizeof(Bucket8)) == 0);
        }
    };
    stress.operator()<ShadowIndex>();
    stress.operator()<OffsetIndex>();
    stress.operator()<NarrowIndex>();

    // The last usable narrow row is 65534. Never truncate the full population ID.
    {
        std::vector<std::uint32_t> ids(UINT16_MAX);
        for (std::uint32_t i = 0; i < ids.size(); ++i) ids[i] = i;
        ids.back() = 0x01000000;
        NarrowIndex small;
        int len = UINT16_MAX;
        assert(small.rebuild(17, ids.data(), len));
        assert(small.pos.bytes() == 131072 * sizeof(std::uint16_t));
        assert(small.remove_o1(17, ids.data(), len, 0));
        assert(ids[0] == 0x01000000);
        ids[len] = 0;
        small.on_post_add(17, ids.data(), len, len + 1);
        assert(small.valid);
        ++len;
        ids.push_back(0x02000000);
        small.on_post_add(17, ids.data(), len, len + 1);
        assert(!small.valid);
        ++len;
        assert(!small.remove_o1(17, ids.data(), len, 0x01000000));
        assert(len == 65536 && ids[0] == 0x01000000);
        OffsetIndex wide;
        assert(wide.remove_o1(17, ids.data(), len, 0x01000000));
        assert(len == 65535 && ids[0] == 0x02000000);
        while (len > 16384) assert(wide.remove_o1(17, ids.data(), len, ids[len - 1]));
        assert(!wide.pos.oversized());
        assert(wide.remove_o1(17, ids.data(), len, ids[len - 1]));
        assert(wide.pos.oversized());
    }

    // Full ID generation, native reallocation, shrink and lookup failure without a partial write.
    {
        std::vector<std::uint32_t> ids;
        for (std::uint32_t i = 0; i < 8192; ++i) ids.push_back(i);
        OffsetIndex s;
        assert(s.rebuild(17, ids.data(), 8192));
        assert(s.pos.bytes() == 16384 * sizeof(std::uint32_t));
        ids.resize(80);
        ids[1] = 0x01000000;
        assert(s.rebuild(17, ids.data(), 80));
        assert(s.pos.bytes() == 128 * sizeof(std::uint32_t));
        auto len = 80;
        for (std::uint32_t i = 0; i < 512; ++i) {
            std::vector<std::uint32_t> moved(ids);
            moved.push_back(0x02000000 + i);
            ids.swap(moved);
            s.on_post_add(17, ids.data(), len, len + 1);
            ++len;
            assert(s.valid && s.len == len);
        }
        assert(s.remove_o1(17, ids.data(), len, 0x01000000));
        assert(ids[0] == 0 && ids[1] == 0x020001ff);
        ids.resize(len);
        const auto before = ids;
        assert(!s.remove_o1(17, ids.data(), len, 0x01000000));
        assert(!s.valid && ids == before && len == int(before.size()));
        assert(s.rebuild(17, ids.data(), len));
        ids.back() = ids.front();
        const auto duplicate_tail = ids;
        assert(!s.remove_o1(17, ids.data(), len, ids[7]));
        assert(!s.valid && ids == duplicate_tail && len == int(duplicate_tail.size()));
        assert(!s.rebuild(17, ids.data(), len));
    }

    // 4. Safety guards: duplicate detection, id_lo save-reload invalidation, stale arr_data/len mismatch.
    {
        std::vector<std::uint32_t> dup_arr(80);
        for (std::uint32_t i = 0; i < 80; ++i) dup_arr[i] = i + 1;
        dup_arr[50] = dup_arr[10]; // duplicate!
        ShadowIndex s{};
        std::int32_t len = 80;
        assert(!s.remove_o1(1u, dup_arr.data(), len, 11u));
        assert(!s.valid && len == 80); // untouched -> triggers fallback to orig_remove

        // Save-reload: id_lo changes -> rebuilds cleanly on new array without stale hit.
        std::vector<std::uint32_t> clean1(80), clean2(80);
        for (std::uint32_t i = 0; i < 80; ++i) {
            clean1[i] = i + 100;
            clean2[i] = i + 500;
        }
        std::int32_t l1 = 80;
        assert(s.remove_o1(1u, clean1.data(), l1, 120u) && l1 == 79 && clean1[20] == 179u);
        std::int32_t l2 = 80;
        assert(s.remove_o1(2u, clean2.data(), l2, 520u) && l2 == 79 && clean2[20] == 579u);
        assert(s.id_lo == 2u && s.arr_data == clean2.data() && s.len == 79);
    }

    // 5. Sentinel boundary safety: erasing bucket immediately before sentinel (0xff).
    {
        MockHashSet hs(16);
        // Place synthetic occupied bucket right before sentinel to prove cur[1].dist != 0xff guard.
        const std::size_t sent_idx = static_cast<std::size_t>(hs.mask + hs.max_dist + 1);
        hs.buckets[sent_idx - 1].dist = 2;
        hs.buckets[sent_idx - 1].key = 42;
        hs.count = 1;
        erase_robin_bucket(&hs.buckets[sent_idx - 1], hs.buckets.data(), hs.mask, hs.max_dist, hs.count);
        assert(hs.buckets[sent_idx - 1].dist == 0);
        assert(hs.buckets[sent_idx].dist == 0xffu);
        assert(hs.count == 0);
    }

    // 6. 8-thread independent ShadowIndex concurrency check.
    {
        std::vector<std::thread> ts;
        for (int t = 0; t < 8; ++t) {
            ts.emplace_back([t]() {
                ShadowIndex s{};
                std::vector<std::uint32_t> arr(128);
                for (std::uint32_t i = 0; i < 128; ++i) arr[i] = static_cast<std::uint32_t>(t * 1000 + i);
                std::int32_t len = 128;
                for (std::uint32_t i = 0; i < 64; ++i) {
                    const std::uint32_t victim = static_cast<std::uint32_t>(t * 1000 + i);
                    assert(s.remove_o1(static_cast<std::uint32_t>(t), arr.data(), len, victim));
                }
                assert(len == 64);
            });
        }
        for (auto& th : ts) th.join();
    }

    std::puts("pop_set_fast_test: FNV-1a, FlatU32Map 50k stress, bit-exact O(1) vs vanilla, reload/dup/sentinel, 8-thread OK");
    return 0;
}
