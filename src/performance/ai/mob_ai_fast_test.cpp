#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include "mob_ai_fast.hpp"

namespace {

using namespace v3::mob_ai_fast;
using v3::ai_a39_fast::GoodsMap50;

std::int64_t ref_mul_100k(std::int64_t a, std::int64_t b) noexcept {
    const __int128 p = static_cast<__int128>(a) * static_cast<__int128>(b);
    return static_cast<std::int64_t>(p / 100000);
}

std::int64_t ref_div_100k(std::int64_t a, std::int64_t b) noexcept {
    if (b == 0) return -1;
    const __int128 num = static_cast<__int128>(a) * 100000;
    return static_cast<std::int64_t>(num / static_cast<__int128>(b));
}

void test_env_and_gating() {
    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env(""));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));
    assert(!parse_shadow_env(nullptr));
    assert(!parse_shadow_env("0"));
    assert(parse_shadow_env("1"));

    std::int64_t out = 0;
    unsigned char market[8]{};
    GoodsMap50 map{};
    for (std::uint8_t r : {0u, 1u, 2u}) {
        assert(gate_15f5be0(true, false, r, &out, market, &map));
    }
    for (std::uint8_t r : {3u, 4u, 255u}) {
        assert(!gate_15f5be0(true, false, r, &out, market, &map));
    }
    assert(!gate_15f5be0(false, false, 0u, &out, market, &map));
    assert(!gate_15f5be0(true, true, 0u, &out, market, &map));
    assert(!gate_15f5be0(true, false, 0u, nullptr, market, &map));
    assert(!gate_15f5be0(true, false, 0u, &out, nullptr, &map));
    assert(!gate_15f5be0(true, false, 0u, &out, market, nullptr));

    assert(is_bmg_values_only_ret(kRetBmg5e90));
    assert(is_bmg_values_only_ret(kRetBmg7010_1));
    assert(is_bmg_values_only_ret(kRetBmg7010_2));
    assert(is_bmg_values_only_ret(kRetBmg7010_3));
    assert(!is_bmg_values_only_ret(0x15425fbu)); // MUST keep bd[]!
    assert(!is_bmg_values_only_ret(0x1542307u));
}

void test_div_100k() {
    assert(div_100k(100000LL, 0LL) == -1LL);
    assert(div_100k(0LL, 100000LL) == 0LL);
    const std::int64_t cases[][2] = {
        {100000LL, 100000LL},
        {350000LL, 100000LL},
        {123456LL, 78910LL},
        {-123456LL, 78910LL},
        {123456LL, -78910LL},
        {-123456LL, -78910LL},
        {50000000000000LL, 100000000LL},     // large a, medium b (split path)
        {-50000000000000LL, 123456789LL},    // negative large a, medium b
        {100000000000000LL, 25000000000LL},  // |b| >= 0x2540be400
    };
    for (const auto& c : cases) {
        const std::int64_t got = div_100k(c[0], c[1]);
        const std::int64_t exp = ref_div_100k(c[0], c[1]);
        if (std::llabs(c[1]) < 0x2540be400LL) {
            assert(got == exp);
        } else {
            // 0x15413fb divides a by trunc_div_100k(b) verbatim.
            assert(got == c[0] / v3::ai_a39_fast::dot_trunc_div_100k(c[1]));
        }
    }
}

struct FakeModTable {
    std::vector<unsigned char> slots;
    unsigned char hdr[0x20]{};
    std::int32_t mask = 0;

    explicit FakeModTable(std::int32_t pow2_size = 16) : slots(static_cast<std::size_t>(pow2_size + 4) * 0x18u, 0) {
        mask = pow2_size - 1;
        unsigned char* ptr = slots.data();
        std::memcpy(hdr + 0x08u, &ptr, sizeof(ptr));
        std::memcpy(hdr + 0x14u, &mask, sizeof(mask));
    }

    void insert(std::uint16_t key, std::int64_t val, std::uint8_t extra_psl = 0u) {
        std::uint32_t h = (static_cast<std::uint32_t>(key & 0xffu) ^ 0x811c9dc5u) * 0x1000193u;
        h = (h ^ static_cast<std::uint32_t>((key >> 8) & 0xffu)) * 0x1000193u;
        const std::size_t home = static_cast<std::size_t>(static_cast<std::int32_t>(h) & mask);
        for (std::uint8_t d = 0; d < extra_psl; ++d) {
            unsigned char* occ = slots.data() + (home + d) * 0x18u;
            if (occ[4] == 0u) {
                occ[4] = 1u;
                const std::uint16_t sentinel = 0xfffeu;
                std::memcpy(occ + 0x08u, &sentinel, sizeof(sentinel));
            }
        }
        unsigned char* p = slots.data() + (home + extra_psl) * 0x18u;
        p[4] = static_cast<std::uint8_t>(1u + extra_psl);
        std::memcpy(p + 0x08u, &key, sizeof(key));
        std::memcpy(p + 0x10u, &val, sizeof(val));
    }
};

void test_mod_lookup_and_collapse() {
    FakeModTable tbl(16);
    tbl.insert(0x0012u, 25000LL);
    tbl.insert(0x0034u, -40000LL, 1u); // simulated PSL=2 linear probe
    assert(mod_lookup(tbl.hdr, 0x0012u) == 25000LL);
    assert(mod_lookup(tbl.hdr, 0x0034u) == -40000LL);
    assert(mod_lookup(tbl.hdr, 0x0056u) == 0LL);
    assert(mod_lookup(nullptr, 0x0012u) == 0LL);

    // All 5 modifiers accumulate into mult_sum (add stays fixed at 100000).
    assert(collapse_unit_mod(0, 0, 0, 0, 0) == 100000LL);
    assert(collapse_unit_mod(10000, 20000, 30000, 40000, 50000) == 250000LL);
    // Negative mult_sum clamps to 0.
    assert(collapse_unit_mod(-80000, -50000, 0, 0, 0) == 0LL);
    // Non-zero tiny mult_sum where mul_100k(100000, mult_sum) == 0 -> not triggered for 1;
    // test exact branch parity with 0xcc9dc0 for small positive mult_sum.
    assert(collapse_unit_mod(-99999, 0, 0, 0, 0) == 1LL);

    // 0x0a9d11e: u28 != 100000 skips BOTH unit_mod and form_mod.
    assert(select_form_mod_for_unit(100000LL, 50000LL) == 50000LL);
    assert(select_form_mod_for_unit(99999LL, 50000LL) == 0LL);
    assert(select_form_mod_for_unit(0LL, 50000LL) == 0LL);
    assert(collapse_unit_mod(10000, 20000, 30000, 0, select_form_mod_for_unit(50000LL, 40000LL)) == 160000LL);
}

void test_option_goods_and_override_loops() {
    FakeModTable opt_tbl_368(16);
    opt_tbl_368.insert(10u, 200000LL); // w0 for good 0: base = 2.0
    opt_tbl_368.insert(11u, 50000LL);  // w1 for good 0: mult = 1.5 -> v = 3.0
    opt_tbl_368.insert(20u, 400000LL); // w0 for good 1 (w1 == 0xffff): v = 4.0 (keeps base!)
    opt_tbl_368.insert(30u, -300000LL); // cancels out good 0 in second option test
    unsigned char opt_368_obj[0x30]{};
    std::memcpy(opt_368_obj, opt_tbl_368.hdr, sizeof(opt_tbl_368.hdr));

    unsigned char opt_buf[0x380]{};
    const unsigned char* p368 = opt_368_obj;
    std::memcpy(opt_buf + 0x368u, &p368, sizeof(p368));
    FakeModTable opt_ovr(16);
    opt_ovr.insert(11u, 50000LL); // +0.5 override on good 0 w1=11
    opt_ovr.insert(41u, -200000LL); // drives good 2 negative -> clamped to 0 & bit cleared
    const unsigned char* povr = opt_ovr.hdr;
    std::memcpy(opt_buf + 0x370u, &povr, sizeof(povr));

    unsigned char g0[0x18]{}, g1[0x18]{}, g2[0x18]{};
    std::int32_t id0 = 0, id1 = 1, id2 = 2;
    std::memcpy(g0 + 0x10u, &id0, sizeof(id0));
    std::memcpy(g1 + 0x10u, &id1, sizeof(id1));
    std::memcpy(g2 + 0x10u, &id2, sizeof(id2));
    const unsigned char* goods_arr[3]{g0, g1, g2};

    std::uint16_t mod_words[3 * 14]{};
    mod_words[0 * 14 + 0] = 10u; mod_words[0 * 14 + 1] = 11u;
    mod_words[1 * 14 + 0] = 20u; mod_words[1 * 14 + 1] = 0xffffu;
    mod_words[2 * 14 + 0] = 0xffffu; mod_words[2 * 14 + 1] = 41u;

    // Uninitialized opt_vals/u_vals parity: unset bits must be treated as 0.
    std::int64_t opt_vals[128];
    std::memset(opt_vals, 0x5a, sizeof(opt_vals));
    std::uint64_t opt_bm[2]{};
    // Empty ModTable short-circuits cleanly and returns true.
    unsigned char empty_opt[0x380]{};
    unsigned char empty_tbl_hdr[0x20]{};
    const unsigned char* empty_ptr = empty_tbl_hdr;
    std::memcpy(empty_opt + 0x368u, &empty_ptr, sizeof(empty_ptr));
    assert(accumulate_option_goods_vals(empty_opt, goods_arr, 3, mod_words, 100000LL, opt_vals, opt_bm));
    assert(opt_bm[0] == 0ULL && opt_bm[1] == 0ULL);

    // First test ng=2 (valid w0).
    assert(accumulate_option_goods_vals(opt_buf, goods_arr, 2, mod_words, 100000LL, opt_vals, opt_bm));
    assert(opt_vals[0] == 300000LL);
    assert(opt_vals[1] == 400000LL);
    assert((opt_bm[0] & 3ULL) == 3ULL);
    // Canceling delta clears bitmap bit.
    add_goods_val(opt_vals, opt_bm, 1u, -400000LL);
    assert(opt_vals[1] == 0LL && (opt_bm[0] & 2ULL) == 0ULL);
    // ng=3 hits w0 == 0xffff on good 2 -> contributes 0 (no fallback) and keeps goods 0 & 1.
    assert(accumulate_option_goods_vals(opt_buf, goods_arr, 3, mod_words, 100000LL, opt_vals, opt_bm));
    assert(opt_vals[0] == 600000LL);
    assert(opt_vals[1] == 400000LL);
    assert(opt_vals[2] == 0x5a5a5a5a5a5a5a5aLL && (opt_bm[0] & 4ULL) == 0ULL);

    // Out-of-range good index (>= 128) still returns false (triggers native fallback).
    unsigned char g_oob[0x18]{};
    std::int32_t id_oob = 128;
    std::memcpy(g_oob + 0x10u, &id_oob, sizeof(id_oob));
    const unsigned char* oob_arr[1]{g_oob};
    assert(!accumulate_option_goods_vals(opt_buf, oob_arr, 1, mod_words, 100000LL, opt_vals, opt_bm));

    // has_any_override_table detects empty vs populated override tables.
    const unsigned char* empty_opts[1]{empty_opt};
    assert(!has_any_override_table(empty_opts, 1));
    const unsigned char* opts_list[1]{opt_buf};
    assert(has_any_override_table(opts_list, 1));

    // Override loop: good 0 gets factor 1 + 0.5*1*1 = 1.5; good 2 gets clamped to 0 & bit cleared.
    mod_words[2 * 14 + 0] = 0u;
    std::int64_t u_vals[128];
    std::memset(u_vals, 0x33, sizeof(u_vals));
    std::uint64_t u_bm[2]{};
    add_goods_val(u_vals, u_bm, 0u, 200000LL);
    add_goods_val(u_vals, u_bm, 2u, 100000LL);
    OverrideScaleCache ov_cache{};
    std::memset(ov_cache.scaled, 0x7a, sizeof(ov_cache.scaled));
    apply_unit_overrides_cached(u_vals, u_bm, mod_words, opts_list, 1, 100000LL, 100000LL, ov_cache);
    assert(u_vals[0] == 300000LL && (u_bm[0] & 1ULL) == 1ULL);
    assert(u_vals[2] == 0LL && (u_bm[0] & 4ULL) == 0ULL);
    // Second unit reuses cached scaled[idx] with different r14=200000 (factor 1 + 0.5*2 = 2.0)
    // and checks inactive good 1 stays skipped without modifying u_vals[1].
    std::int64_t u_vals2[128]{};
    std::uint64_t u_bm2[2]{};
    add_goods_val(u_vals2, u_bm2, 0u, 200000LL);
    add_goods_val(u_vals2, u_bm2, 1u, 123456LL);
    apply_unit_overrides_cached(u_vals2, u_bm2, mod_words, opts_list, 1, 100000LL, 200000LL, ov_cache);
    assert(u_vals2[0] == 400000LL && (u_bm2[0] & 1ULL) == 1ULL);
    assert(u_vals2[1] == 123456LL && (u_bm2[0] & 2ULL) == 2ULL);
    // Parity check with uncached wrapper.
    std::int64_t u_vals_ref[128]{};
    std::uint64_t u_bm_ref[2]{};
    add_goods_val(u_vals_ref, u_bm_ref, 0u, 200000LL);
    add_goods_val(u_vals_ref, u_bm_ref, 1u, 123456LL);
    apply_unit_overrides(u_vals_ref, u_bm_ref, mod_words, opts_list, 1, 100000LL, 200000LL);
    assert(u_vals2[0] == u_vals_ref[0] && u_vals2[1] == u_vals_ref[1] && u_bm2[0] == u_bm_ref[0]);
    // sum != 0 with dot_mul_100k(sum, scale) == 0 still stays active so negative u_vals clamp to 0.
    FakeModTable opt_tiny_ovr(16);
    opt_tiny_ovr.insert(11u, 10LL);
    unsigned char tiny_opt[0x380]{};
    const unsigned char* ptiny = opt_tiny_ovr.hdr;
    std::memcpy(tiny_opt + 0x370u, &ptiny, sizeof(ptiny));
    const unsigned char* tiny_opts[1]{tiny_opt};
    OverrideScaleCache tiny_cache{};
    std::memset(tiny_cache.scaled, 0x7a, sizeof(tiny_cache.scaled));
    std::int64_t neg_u[128];
    std::memset(neg_u, 0x33, sizeof(neg_u));
    std::uint64_t neg_bm[2]{};
    add_goods_val(neg_u, neg_bm, 0u, -500LL);
    apply_unit_overrides_cached(neg_u, neg_bm, mod_words, tiny_opts, 1, 100LL, 100000LL, tiny_cache);
    assert(neg_u[0] == 0LL && (neg_bm[0] & 1ULL) == 0ULL && (tiny_cache.active[0] & 1ULL) == 1ULL);
    std::int64_t neg_u2[128];
    std::memset(neg_u2, 0x33, sizeof(neg_u2));
    std::uint64_t neg_bm2[2]{};
    add_goods_val(neg_u2, neg_bm2, 0u, -500LL);
    apply_unit_overrides_cached(neg_u2, neg_bm2, mod_words, tiny_opts, 1, 100LL, 100000LL, tiny_cache);
    assert(neg_u2[0] == 0LL && (neg_bm2[0] & 1ULL) == 0ULL);
}

void test_zero_and_ascending_dot_with_overflow() {
    std::int64_t sum = -123;
    GoodsMap50 empty{};
    assert(compute_market_dot_fast(empty, nullptr, nullptr, sum,
        [](std::uint32_t, const unsigned char*, std::int64_t&) {
            assert(false);
            return false;
        }));
    assert(sum == 0);

    alignas(16) unsigned char goods_mgr[0xf10]{};
    unsigned char goods_storage[128][8]{};
    const unsigned char* goods_arr[128]{};
    for (std::size_t i = 0; i < 128; ++i) {
        goods_storage[i][0] = static_cast<unsigned char>(i);
        goods_arr[i] = goods_storage[i];
    }
    const unsigned char* const* arr_ptr = goods_arr;
    std::int32_t gcount = 128;
    std::memcpy(goods_mgr + v3::ai_a39_fast::kGoodsMgrArrOff, &arr_ptr, sizeof(arr_ptr));
    std::memcpy(goods_mgr + v3::ai_a39_fast::kGoodsMgrCountOff, &gcount, sizeof(gcount));

    const std::int64_t big_pos = 5000000000LL;
    const std::int64_t big_neg = -4000000000LL;
    std::int64_t vals[128]{};
    std::int64_t prices[128]{};
    vals[0] = 250000LL;     prices[0] = 300000LL;
    vals[3] = -150000LL;    prices[3] = 200000LL;
    vals[64] = big_pos;     prices[64] = 123456789LL;
    vals[95] = big_neg;     prices[95] = big_pos;
    vals[127] = 100000LL;   prices[127] = std::numeric_limits<std::int64_t>::max() / 1000000LL;

    GoodsMap50 map{};
    map.values.ptr = vals;
    map.values.len = 128;
    map.bitmap[0] = (1ULL << 0) | (1ULL << 3);
    map.bitmap[1] = (1ULL << 0) | (1ULL << 31) | (1ULL << 63);
    unsigned char market[8]{};
    std::vector<std::uint32_t> order;
    assert(compute_market_dot_fast(map, market, goods_mgr, sum,
        [&](std::uint32_t idx, const unsigned char* g, std::int64_t& p) {
            assert(g == goods_arr[idx]);
            order.push_back(idx);
            p = prices[idx];
            return true;
        }));
    assert((order == std::vector<std::uint32_t>{0u, 3u, 64u, 95u, 127u}));
    std::int64_t expected = 0;
    for (std::uint32_t idx : order) {
        expected += ref_mul_100k(vals[idx], prices[idx]);
    }
    assert(sum == expected);

    assert(!compute_market_dot_fast(map, market, goods_mgr, sum,
        [](std::uint32_t idx, const unsigned char*, std::int64_t& p) {
            if (idx == 64u) return false;
            p = 100000LL;
            return true;
        }));

    std::int32_t nz = 1;
    std::memcpy(goods_mgr + v3::ai_a39_fast::kGoodsMgrFlagOff, &nz, sizeof(nz));
    assert(!compute_market_dot_fast(map, market, goods_mgr, sum,
        [](std::uint32_t, const unsigned char*, std::int64_t& p) { p = 0; return true; }));
    nz = 0;
    std::memcpy(goods_mgr + v3::ai_a39_fast::kGoodsMgrFlagOff, &nz, sizeof(nz));
    gcount = 129;
    std::memcpy(goods_mgr + v3::ai_a39_fast::kGoodsMgrCountOff, &gcount, sizeof(gcount));
    assert(!compute_market_dot_fast(map, market, goods_mgr, sum,
        [](std::uint32_t, const unsigned char*, std::int64_t& p) { p = 0; return true; }));
}

void test_price_cache_epoch_and_2way() {
    auto ws = std::make_unique<WorkerState>();
    unsigned char m1[8]{}, m2[8]{};
    std::int64_t got = 0;

    ws->prices.store(0ULL, m1, 5u, 420000LL);
    assert(!ws->prices.lookup(0ULL, m1, 5u, got));
    ws->prices.store(1ULL, m1, 5u, 420000LL);
    assert(ws->prices.lookup(1ULL, m1, 5u, got) && got == 420000LL);
    assert(!ws->prices.lookup(1ULL, m2, 5u, got));
    assert(!ws->prices.lookup(1ULL, m1, 6u, got));
    assert(!ws->prices.lookup(2ULL, m1, 5u, got));

    std::vector<std::uint32_t> colliding;
    const std::size_t target_set = hash_price_key(m1, 0u) & MarketPriceCache::kMask;
    for (std::uint32_t g = 0; g < 100000u && colliding.size() < 3u; ++g) {
        if ((hash_price_key(m1, g) & MarketPriceCache::kMask) == target_set) {
            colliding.push_back(g);
        }
    }
    assert(colliding.size() == 3u);
    ws->prices.store(3ULL, m1, colliding[0], 100LL);
    ws->prices.store(3ULL, m1, colliding[1], 200LL);
    assert(ws->prices.lookup(3ULL, m1, colliding[0], got) && got == 100LL);
    assert(ws->prices.lookup(3ULL, m1, colliding[1], got) && got == 200LL);
    ws->prices.store(3ULL, m1, colliding[2], 300LL);
    assert(ws->prices.lookup(3ULL, m1, colliding[2], got) && got == 300LL);
    const bool keep0 = ws->prices.lookup(3ULL, m1, colliding[0], got) && got == 100LL;
    const bool keep1 = ws->prices.lookup(3ULL, m1, colliding[1], got) && got == 200LL;
    assert(keep0 != keep1);
}

void test_shadow_trip_and_summary() {
    std::atomic<unsigned long long> chk{0}, diff{0};
    std::atomic<std::uint8_t> tripped{0};
    assert(record_shadow_check(555LL, 555LL, chk, diff, tripped));
    assert(chk.load() == 1ULL && diff.load() == 0ULL && tripped.load() == 0u);
    assert(!record_shadow_check(555LL, 556LL, chk, diff, tripped));
    assert(chk.load() == 2ULL && diff.load() == 1ULL && tripped.load() == 1u);

    char buf[320]{};
    const std::size_t n = format_summary(buf, sizeof(buf), 1u, 1u, 1u, 0u, 10, 2, 30, 5, 1, 9, 0, 7, 1, 6, 0
#ifdef V3_PROFILE
                                         , 1.25, 2.5
#endif
                                         );
    assert(n > 0);
#ifdef V3_PROFILE
    assert(std::string(buf) ==
           "[mob_ai_fast] hooked=1 enabled=1 shadow=1 tripped=0 "
           "calls=10 zero=2 price_hit=30 price_miss=5 fb=1 shadow_chk=9 shadow_diff=0 "
           "bmg=7 bmg_fb=1 bmg_shk=6 bmg_sdiff=0 eval_ms=1.250 bmg_ms=2.500\n");
#else
    assert(std::string(buf) ==
           "[mob_ai_fast] hooked=1 enabled=1 shadow=1 tripped=0 "
           "calls=10 zero=2 price_hit=30 price_miss=5 fb=1 shadow_chk=9 shadow_diff=0 "
           "bmg=7 bmg_fb=1 bmg_shk=6 bmg_sdiff=0\n");
#endif

    char tiny[16]{};
    assert(format_summary(tiny, sizeof(tiny), 1u, 1u, 0u, 0u, 0, 0, 0, 0, 0, 0, 0) == 0);
    assert(tiny[0] == '\0');
}

} // namespace

int main() {
    test_env_and_gating();
    test_div_100k();
    test_mod_lookup_and_collapse();
    test_option_goods_and_override_loops();
    test_zero_and_ascending_dot_with_overflow();
    test_price_cache_epoch_and_2way();
    test_shadow_trip_and_summary();
    std::puts("mob_ai_fast_test PASS");
    return 0;
}
