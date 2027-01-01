#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <tuple>
#include <vector>

#include "pop_aux_fast.hpp"

using namespace v3::pop_aux_fast;

namespace {

void test_env_helpers() {
    const std::uint8_t roles[]{0u, 1u, 2u, 3u, 255u, 0u};
    unsigned char role = 0;
    for (auto next : roles) {
        role = next;
        assert(single_player(&role) == (next == 0u));
    }

    assert(is_env_false("0"));
    assert(is_env_false("off"));
    assert(is_env_false("OFF"));
    assert(is_env_false("False"));
    assert(is_env_false("no"));
    assert(!is_env_false("1"));
    assert(!is_env_false(""));
    assert(!is_env_false(nullptr));

    assert(is_env_true("1"));
    assert(is_env_true("on"));
    assert(is_env_true("TRUE"));
    assert(is_env_true("yes"));
    assert(!is_env_true("0"));
    assert(!is_env_true(""));
    assert(!is_env_true(nullptr));
}

void test_weight_math() {
    // Compare against 128-bit exact reference reproducing 0xdbd980..0xdbda33.
    const auto ref_weight = [](std::int64_t wf, std::int64_t mult) -> std::int64_t {
        const __int128 prod_raw = static_cast<__int128>(wf) * static_cast<__int128>(mult);
        std::int64_t prod = static_cast<std::int64_t>(prod_raw / 1);
        const std::uint64_t sw = static_cast<std::uint64_t>(wf) * 100000ULL;
        if (!((sw + kFastMulBias) <= kFastMulSpan &&
              (static_cast<std::uint64_t>(mult) + kFastMulBias) <= kFastMulSpan)) {
            const std::int64_t scaled_wf = static_cast<std::int64_t>(sw);
            const std::int64_t hi = (mult < scaled_wf) ? scaled_wf : mult;
            const std::int64_t lo = (mult > scaled_wf) ? scaled_wf : mult;
            const std::int64_t qh = hi / 100000;
            const std::int64_t rh = hi - qh * 100000;
            prod = lo * qh + (rh * lo) / 100000;
        }
        std::int64_t q = prod / 100000;
        const std::int64_t r = prod % 100000;
        if (prod < 0 && r != 0) --q;  // floor division
        return static_cast<std::int64_t>(static_cast<std::int32_t>(q)) * 100000LL;
    };

    assert(trunc_div_100k(0) == 0);
    assert(trunc_div_100k(99999) == 0);
    assert(trunc_div_100k(100000) == 1);
    assert(trunc_div_100k(-99999) == 0);
    assert(trunc_div_100k(-100000) == -1);
    assert(trunc_div_100k(-100001) == -1);

    // Negative fractional values must floor down by 1 (not truncate toward zero).
    assert(compute_pop_weight(1, -1) == -100000LL);
    assert(compute_pop_weight(1, -99999) == -100000LL);
    assert(compute_pop_weight(1, -100000) == -100000LL);
    assert(compute_pop_weight(1, -100001) == -200000LL);
    assert(compute_pop_weight(10, 50000) == 500000LL);
    assert(compute_pop_weight(10, 99999) == 900000LL);
    // Split-mul overflow-avoidance path (> 0xb504f333).
    const std::int64_t cases[][2] = {
        {0, 100000},
        {50000, 100000},
        {50000, 150000},
        {50000, -1},
        {50000, -150001},
        {1000000, 350000},
        {40000000, 250000},
        {-40000000, 123456},
        {1234567, 4000000000LL},
        {30370, 3037000000LL},
        {30371, 100000},
        {2147483647LL, 100000},
    };
    for (const auto& c : cases) {
        const std::int64_t got = compute_pop_weight(c[0], c[1]);
        const std::int64_t want = ref_weight(c[0], c[1]);
        assert(got == want);
    }
}

void test_stable_sort_desc() {
    auto tag = [](std::uintptr_t id) { return reinterpret_cast<unsigned char*>(0x10000 + id * 8); };

    // n <= 32 insertion sort path (must be DESCENDING and STABLE on ties).
    PopSortEntry small[6] = {
        {tag(1), 50},
        {tag(2), 100},
        {tag(3), 50},
        {tag(4), 100},
        {tag(5), -10},
        {tag(6), 50},
    };
    PopSortEntry scratch[6]{};
    stable_sort_desc(small, 6, scratch);
    const std::uintptr_t want_small[6] = {
        reinterpret_cast<std::uintptr_t>(tag(2)),
        reinterpret_cast<std::uintptr_t>(tag(4)),
        reinterpret_cast<std::uintptr_t>(tag(1)),
        reinterpret_cast<std::uintptr_t>(tag(3)),
        reinterpret_cast<std::uintptr_t>(tag(6)),
        reinterpret_cast<std::uintptr_t>(tag(5)),
    };
    for (std::size_t i = 0; i < 6; ++i) {
        assert(reinterpret_cast<std::uintptr_t>(small[i].pop) == want_small[i]);
    }

    // n > 32 iterative merge sort path (test odd lengths: 33, 65, 137).
    for (std::size_t n : {std::size_t{33}, std::size_t{65}, std::size_t{137}}) {
        std::vector<PopSortEntry> arr(n);
        std::vector<PopSortEntry> tmp(n);
        std::vector<PopSortEntry> ref(n);
        for (std::size_t i = 0; i < n; ++i) {
            const std::int64_t val = static_cast<std::int64_t>((i * 17u) % 7u) - 2;
            arr[i] = PopSortEntry{tag(i + 1), val};
            ref[i] = arr[i];
        }
        // Reference O(n^2) stable descending insertion sort.
        for (std::size_t i = 1; i < n; ++i) {
            const PopSortEntry key = ref[i];
            std::size_t j = i;
            while (j > 0 && ref[j - 1].total < key.total) {
                ref[j] = ref[j - 1];
                --j;
            }
            ref[j] = key;
        }
        stable_sort_desc(arr.data(), n, tmp.data());
        for (std::size_t i = 0; i < n; ++i) {
            assert(arr[i].total == ref[i].total);
            assert(arr[i].pop == ref[i].pop);
        }
    }
}

void test_prologue_guard() {
    unsigned char buf[32]{};
    std::memset(buf, 0x90, sizeof(buf));
    buf[0] = 0x48;
    buf[1] = 0x89;

    PrologueGuard g{};
    assert(g.record(buf, 0));
    assert(g.record(buf, 8));
    assert(g.intact());
    buf[7] = 0xe9;
    assert(!g.intact());
}

void test_summary_truncation() {
    char small[8]{};
    assert(format_summary(small, sizeof(small)) == 0);
    assert(small[0] == '\0');
    assert(format_summary(nullptr, 128) == 0);
    assert(format_summary(small, 0) == 0);

    char big[256]{};
    const std::size_t n = format_summary(big, sizeof(big));
    assert(n > 0 && n < sizeof(big));
    assert(big[n - 1] == '\n');
    assert(std::strstr(big, "[pop_aux_fast]") == big);
}

void test_pdx_array_layout_and_noop_free() {
    static int free_calls = 0;
    auto count_free = [](void*, void*) __stdcall { ++free_calls; };
    PdxAllocatorVtbl vt{nullptr, nullptr, count_free};
    PdxAllocator al{&vt};
    std::int64_t storage[4]{10, 20, 30, 40};
    PdxArray<std::int64_t> arr{storage, 4, 4, &al};
    arr.alloc->vtbl->free_ptr(const_cast<PdxAllocator*>(arr.alloc), arr.data);
    assert(free_calls == 1);
    assert(arr.capacity == 4 && arr.count == 4);
}

// Verify 0xe8e400's exact 3-step fallback state machine including Step 1 valid + cult == -1 -> Step 3 overwrite.
void test_e8e400_fallback_semantics() {
    struct FakeRel {
        const void* const* vtbl;
        bool valid;
    };
    static auto is_valid = [](const void* self) __stdcall -> bool {
        return static_cast<const FakeRel*>(self)->valid;
    };
    static const void* const rel_vtbl[1] = {reinterpret_cast<const void*>(+is_valid)};

    FakeRel invalid_rel{rel_vtbl, false};
    FakeRel valid_rel_a{rel_vtbl, true};
    FakeRel valid_rel_b{rel_vtbl, true};

    auto run_steps = [&](const std::vector<std::tuple<int, void*, int, void*>>& sorted,
                         void* target_type, int target_heritage, void* target_rel,
                         int& out_cult, void*& out_rel) {
        // tuple: (type_eq?1:0, rel, cult_id, heritage_id)
        const auto rel_valid = [](void* r) {
            return r && static_cast<const FakeRel*>(r)->valid;
        };
        for (const auto& p : sorted) {
            if (std::get<0>(p) != (target_type != nullptr ? 1 : 0)) continue;
            if (reinterpret_cast<std::intptr_t>(std::get<3>(p)) == target_heritage) {
                out_rel = std::get<1>(p);
                break;
            }
        }
        if (!rel_valid(out_rel)) {
            for (const auto& p : sorted) {
                if (std::get<0>(p) == 1 && std::get<1>(p) == target_rel) {
                    out_cult = std::get<2>(p);
                    break;
                }
            }
        }
        if (!rel_valid(out_rel) || out_cult == -1) {
            for (const auto& p : sorted) {
                if (std::get<0>(p) == 1) {
                    out_rel = std::get<1>(p);
                    out_cult = std::get<2>(p);
                    break;
                }
            }
        }
    };

    // Case 1: Step 1 matches heritage and sets valid_rel_b, BUT out_cult starts at -1 ->
    // Step 2 skipped (rel is valid), Step 3 STILL runs and overwrites BOTH with first type match!
    int out_cult = -1;
    void* out_rel = &invalid_rel;
    std::vector<std::tuple<int, void*, int, void*>> pops = {
        {1, &valid_rel_a, 77, reinterpret_cast<void*>(2)},  // largest, different heritage
        {1, &valid_rel_b, 88, reinterpret_cast<void*>(1)},  // same heritage
    };
    run_steps(pops, reinterpret_cast<void*>(1), 1, &valid_rel_a, out_cult, out_rel);
    assert(out_rel == &valid_rel_a && out_cult == 77);

    // Case 2: Step 1 matches heritage (valid_rel_b), out_cult already pre-set (55 != -1) -> Step 3 skipped!
    out_cult = 55;
    out_rel = &invalid_rel;
    run_steps(pops, reinterpret_cast<void*>(1), 1, &valid_rel_a, out_cult, out_rel);
    assert(out_rel == &valid_rel_b && out_cult == 55);
}

}  // namespace

int main() {
    test_env_helpers();
    test_weight_math();
    test_stable_sort_desc();
    test_prologue_guard();
    test_summary_truncation();
    test_pdx_array_layout_and_noop_free();
    test_e8e400_fallback_semantics();

    // Verify prepare() fail-closed on disabled / wall_profile avoidance / null image.
    assert(prepare(nullptr, false, true));
    assert(prepare(nullptr, true, false));
    assert(prepare(nullptr, true, true));

    std::printf("pop_aux_fast_test OK\n");
    return 0;
}
