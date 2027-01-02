#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include "ai_a39_fast.hpp"

namespace {

using namespace v3::ai_a39_fast;

std::int64_t ref_dot_mul_100k(std::int64_t a, std::int64_t b) noexcept {
    // Ground-truth signed 128-bit product divided by 100000 truncating toward 0.
    // Note: dot_mul_100k matches x64 0x15424b0..0x1542535 overflow split-mul bit-for-bit.
    const __int128 p = static_cast<__int128>(a) * static_cast<__int128>(b);
    return static_cast<std::int64_t>(p / 100000);
}

void test_env_and_gating() {
    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env(""));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));
    assert(!parse_shadow_env(nullptr));
    assert(!parse_shadow_env("0"));
    assert(parse_shadow_env("1"));

    unsigned char dummy[32]{};
    std::int64_t out_s = 0;
    constexpr std::int64_t base_s = 0x16e360; // R8 at the first 1902 war tick.
    const std::uint8_t roles[]{0u, 1u, 2u, 3u, 4u, 255u, 0u};
    for (auto role : roles) {
        const bool sp = role == 0u;
        const bool sim = role <= 2u;
        assert(gate_1535440(true, false, 1ULL, role, dummy, dummy, dummy, nullptr, nullptr) == sp);
        assert(gate_1533ae0(true, false, 1ULL, role, false, dummy, &out_s, base_s, dummy, nullptr) == sp);
        assert(gate_15422b0(true, false, role, dummy, &out_s) == sim);
    }
    assert(!gate_1535440(true, false, 0ULL, 0u, dummy, dummy, dummy, nullptr, nullptr));
    assert(!gate_1535440(false, false, 1ULL, 0u, dummy, dummy, dummy, nullptr, nullptr));
    assert(!gate_1535440(true, true, 1ULL, 0u, dummy, dummy, dummy, nullptr, nullptr));
    assert(!gate_1535440(true, false, 1ULL, 0u, dummy, dummy, dummy, dummy, nullptr));
    assert(!gate_1535440(true, false, 1ULL, 0u, nullptr, dummy, dummy, nullptr, nullptr));

    assert(!gate_1533ae0(true, false, 1ULL, 0u, true, dummy, &out_s, base_s, dummy, nullptr));
    assert(!gate_1533ae0(true, false, 0ULL, 0u, false, dummy, &out_s, base_s, dummy, nullptr));
    assert(!gate_1533ae0(true, false, 1ULL, 0u, false, dummy, &out_s, 0, dummy, nullptr));
    assert(!gate_1533ae0(true, false, 1ULL, 0u, false, dummy, &out_s, base_s, dummy, dummy));

    // Verify invalid destination detection.
    unsigned char dst[kPathNodeSize]{};
    assert(dst_node_is_invalid(dst)); // first 16 bytes all 0
    dst[0] = 1u;
    const std::uint16_t inv = 0xffffu;
    std::memcpy(dst + 0x10u, &inv, sizeof(inv));
    assert(dst_node_is_invalid(dst));
    const std::uint16_t ok_prov = 42u;
    std::memcpy(dst + 0x10u, &ok_prov, sizeof(ok_prov));
    assert(!dst_node_is_invalid(dst));
}

void test_travel_cache_6byte_poison_and_epoch() {
    auto wc = std::make_unique<WorkerCache>();
    unsigned char formation[8]{};
    unsigned char dst1[kPathNodeSize]{};
    unsigned char dst2[kPathNodeSize]{};
    dst1[0] = 10u; dst1[0x10u] = 7u;
    dst2[0] = 10u; dst2[0x10u] = 8u;

    unsigned char res1[6]{0x34, 0x12, 0x00, 0x00, 0x00, 0x00};
    unsigned char out_buf[8]{0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x5a, 0xa5};

    unsigned char got[6]{};
    assert(!wc->travel.lookup(1ULL, formation, dst1, 0u, got));
    wc->travel.store(1ULL, formation, dst1, 0u, res1);
    assert(wc->travel.lookup(1ULL, formation, dst1, 0u, got));
    assert(travel_result6_equal(res1, got));

    // Poison bytes [6..7] must remain untouched by write_travel_result6.
    write_travel_result6(out_buf, got);
    assert(std::memcmp(out_buf, res1, 6u) == 0);
    assert(out_buf[6] == 0x5au && out_buf[7] == 0xa5u);

    // speed_flag / dst / epoch isolation.
    assert(!wc->travel.lookup(1ULL, formation, dst1, 1u, got));
    assert(!wc->travel.lookup(1ULL, formation, dst2, 0u, got));
    assert(!wc->travel.lookup(2ULL, formation, dst1, 0u, got));

    // 2-way conflict eviction stays sound.
    unsigned char dst_a[kPathNodeSize]{};
    unsigned char dst_b[kPathNodeSize]{};
    unsigned char dst_c[kPathNodeSize]{};
    dst_a[0] = 1; dst_b[0] = 2; dst_c[0] = 3;
    const unsigned char ra[6]{1, 0, 0, 0, 0, 0};
    const unsigned char rb[6]{2, 0, 0, 0, 0, 0};
    const unsigned char rc[6]{3, 0, 0, 0, 0, 0};
    wc->travel.store(3ULL, formation, dst_a, 0u, ra);
    wc->travel.store(3ULL, formation, dst_b, 0u, rb);
    wc->travel.store(3ULL, formation, dst_c, 0u, rc);
    assert(wc->travel.lookup(3ULL, formation, dst_c, 0u, got) && std::memcmp(got, rc, 6u) == 0);
    // Epoch 0 never hits or stores.
    wc->travel.store(0ULL, formation, dst1, 0u, res1);
    assert(!wc->travel.lookup(0ULL, formation, dst1, 0u, got));
}

void test_speed_cache_value_key() {
    auto wc = std::make_unique<WorkerCache>();
    unsigned char formation[8]{};
    unsigned char owner[8]{};
    std::int64_t base_speed_slot = 500000LL;
    std::int64_t got = 0;

    // Use the full fixed-point value as the key.
    wc->speed.store(10ULL, formation, owner, base_speed_slot, 750000LL);
    assert(wc->speed.lookup(10ULL, formation, owner, base_speed_slot, got) && got == 750000LL);

    // A changed speed must miss.
    base_speed_slot = 600000LL;
    assert(!wc->speed.lookup(10ULL, formation, owner, base_speed_slot, got));
    wc->speed.store(10ULL, formation, owner, base_speed_slot, 900000LL);

    // An equal speed must hit.
    const std::int64_t same_val = 500000LL;
    assert(wc->speed.lookup(10ULL, formation, owner, same_val, got) && got == 750000LL);
    assert(wc->speed.lookup(10ULL, formation, owner, 600000LL, got) && got == 900000LL);
    // Epoch bump invalidates O(1).
    assert(!wc->speed.lookup(11ULL, formation, owner, 500000LL, got));
}

void test_dot_product_and_overflow_split_mul() {
    // Fast domain exact parity.
    assert(dot_mul_100k(0, 123456) == 0);
    assert(dot_mul_100k(100000, 250000) == 250000);
    assert(dot_mul_100k(-350000, 200000) == -700000);
    assert(dot_mul_100k(-150000, -150000) == 225000);
    assert(dot_mul_100k(99999, 1) == 0);
    assert(dot_mul_100k(-99999, 1) == 0);

    // Overflow split-mul domain (|arg| > 0xb504f333 = 3,037,000,499) + max/min swap.
    const std::int64_t big_pos = 5000000000LL; // 50,000.0
    const std::int64_t big_neg = -4000000000LL;
    const std::int64_t pairs[][2] = {
        {big_pos, 100000LL},
        {100000LL, big_pos},
        {big_pos, big_pos},
        {big_pos, big_neg},
        {big_neg, big_pos},
        {big_neg, big_neg},
        {big_pos, 123456789LL},
        {-123456789LL, big_neg},
        {std::numeric_limits<std::int64_t>::max() / 1000000LL, 250000LL},
    };
    for (const auto& p : pairs) {
        const std::int64_t got = dot_mul_100k(p[0], p[1]);
        const std::int64_t exp = ref_dot_mul_100k(p[0], p[1]);
        assert(got == exp);
    }

    // Full GoodsMap50 dot product test (both bitmap words + bounds / flag checks).
    alignas(16) unsigned char goods_mgr[0xf10]{};
    alignas(16) unsigned char g0[0x60]{}, g1[0x60]{}, g64[0x60]{}, g127[0x60]{};
    const std::int64_t w0 = 200000LL, w1 = -300000LL, w64 = big_pos, w127 = 150000LL;
    std::memcpy(g0 + kGoodDotWeightOff, &w0, sizeof(w0));
    std::memcpy(g1 + kGoodDotWeightOff, &w1, sizeof(w1));
    std::memcpy(g64 + kGoodDotWeightOff, &w64, sizeof(w64));
    std::memcpy(g127 + kGoodDotWeightOff, &w127, sizeof(w127));
    const unsigned char* goods_arr[128]{};
    goods_arr[0] = g0;
    goods_arr[1] = g1;
    goods_arr[64] = g64;
    goods_arr[127] = g127;
    const unsigned char* const* arr_ptr = goods_arr;
    std::int32_t gcount = 128;
    std::memcpy(goods_mgr + kGoodsMgrArrOff, &arr_ptr, sizeof(arr_ptr));
    std::memcpy(goods_mgr + kGoodsMgrCountOff, &gcount, sizeof(gcount));

    std::int64_t vals[128]{};
    vals[0] = 350000LL;     // 2 * 3.5 = +7.0 = +700000
    vals[1] = 200000LL;     // -3 * 2 = -6.0 = -600000
    vals[64] = 300000LL;    // 50000 * 3 = +150000.0 = +15000000000
    vals[127] = -400000LL;  // 1.5 * -4 = -6.0 = -600000
    GoodsMap50 map{};
    map.values.ptr = vals;
    map.values.len = 128;
    map.bitmap[0] = (1ULL << 0) | (1ULL << 1);
    map.bitmap[1] = (1ULL << 0) | (1ULL << 63);
    std::int64_t sum = -1;
    assert(compute_dot_product_fast(map, goods_mgr, sum));
    assert(sum == 700000LL - 600000LL + 15000000000LL - 600000LL);

    // Non-zero goods_mgr flag (+0xf08) -> fallback.
    std::int32_t nonzero_flag = 1;
    std::memcpy(goods_mgr + kGoodsMgrFlagOff, &nonzero_flag, sizeof(nonzero_flag));
    assert(!compute_dot_product_fast(map, goods_mgr, sum));
    nonzero_flag = 0;
    std::memcpy(goods_mgr + kGoodsMgrFlagOff, &nonzero_flag, sizeof(nonzero_flag));

    // >128 goods -> fallback.
    gcount = 129;
    std::memcpy(goods_mgr + kGoodsMgrCountOff, &gcount, sizeof(gcount));
    assert(!compute_dot_product_fast(map, goods_mgr, sum));
    gcount = 128;
    std::memcpy(goods_mgr + kGoodsMgrCountOff, &gcount, sizeof(gcount));

    // Empty bitmap returns true with sum=0 even with null goods_mgr.
    map.bitmap[0] = map.bitmap[1] = 0ULL;
    assert(compute_dot_product_fast(map, nullptr, sum) && sum == 0);

    // Truncated summary returns 0 and clears buf[0].
    char sbuf[16]{};
    assert(format_summary(sbuf, sizeof(sbuf), 1u, 1u, 1u, 0u, 0u, 0u, 0u, 0u
#ifdef V3_PROFILE
                          , 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 1.5, 14, 2.5, 15, 16, 17, 18
#endif
                          ) == 0);
    assert(sbuf[0] == '\0');
    char okbuf[512]{};
    const std::size_t n = format_summary(okbuf, sizeof(okbuf), 1u, 1u, 1u, 0u, 0u, 0u, 0u, 0u
#ifdef V3_PROFILE
                                         , 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 1.5, 14, 2.5, 15, 16, 17, 18
#endif
                                         );
    assert(n > 0 && okbuf[n - 1] == '\n');
#ifdef V3_PROFILE
    assert(std::string(okbuf).find("ui_dot_hit=17 ai_dot_hit=18\n") != std::string::npos);
#endif
}

void test_ui_dot_cache() {
    auto wc = std::make_unique<WorkerCache>();
    unsigned char app_buf[16]{};
    unsigned char logic_buf[16]{};
    unsigned char form_buf[0x480]{};

    std::uint64_t fid = 42ULL;
    std::uint32_t cid = 7u;
    std::int32_t mode = 0;
    std::int32_t units = 12;
    std::uint8_t mobilized = 1u;
    std::int64_t mob_prog = 50000LL;
    std::uintptr_t opts[2]{0x1000u, 0x2000u};
    const std::uintptr_t* opts_ptr = opts;
    std::int32_t opts_cnt = 2;

    auto sync_form = [&]() {
        std::memcpy(form_buf + kObjIdOff, &fid, sizeof(fid));
        std::memcpy(form_buf + kObjCountryIdOff, &cid, sizeof(cid));
        std::memcpy(form_buf + kObjModeOff, &mode, sizeof(mode));
        std::memcpy(form_buf + kObjCountOff, &units, sizeof(units));
        std::memcpy(form_buf + kObjMobilizedByteOff, &mobilized, sizeof(mobilized));
        std::memcpy(form_buf + kObjMobProgOff, &mob_prog, sizeof(mob_prog));
        std::memcpy(form_buf + kObjOtherArgOff, &opts_ptr, sizeof(opts_ptr));
        std::memcpy(form_buf + kObjActiveOptsCountOff, &opts_cnt, sizeof(opts_cnt));
    };
    sync_form();

    UiDotKey k{};
    assert(read_ui_dot_key(form_buf, 0u, k));
    wc->ui_dot.sync_epoch(1ULL, app_buf, logic_buf, 100, 10ULL, 20ULL);
    std::int64_t got = 0;
    assert(!wc->ui_dot.lookup(k, got));
    wc->ui_dot.store(k, 123456789LL);
    assert(wc->ui_dot.lookup(k, got) && got == 123456789LL);

    // Mutually exclusive option swap (same count=2, different ptrs) must miss.
    opts[1] = 0x3000u;
    UiDotKey k_swap{};
    assert(read_ui_dot_key(form_buf, 0u, k_swap));
    assert(k_swap.active_count == k.active_count && k_swap.active_hash != k.active_hash);
    assert(!wc->ui_dot.lookup(k_swap, got));
    opts[1] = 0x2000u;

    // mobilized_byte and mob_prog changes must miss.
    mobilized = 0u;
    sync_form();
    UiDotKey k_mob{};
    assert(read_ui_dot_key(form_buf, 0u, k_mob));
    assert(!wc->ui_dot.lookup(k_mob, got));
    mobilized = 1u;
    mob_prog = 75000LL;
    sync_form();
    UiDotKey k_prog{};
    assert(read_ui_dot_key(form_buf, 0u, k_prog));
    assert(!wc->ui_dot.lookup(k_prog, got));
    mob_prog = 50000LL;
    sync_form();

    // Invalid active_count (< 0 or > 256) or null ptr must fail closed.
    opts_cnt = -1;
    sync_form();
    assert(!read_ui_dot_key(form_buf, 0u, k_prog));
    opts_cnt = kMaxActiveOpts + 1;
    sync_form();
    assert(!read_ui_dot_key(form_buf, 0u, k_prog));
    opts_cnt = 1;
    opts_ptr = nullptr;
    sync_form();
    assert(!read_ui_dot_key(form_buf, 0u, k_prog));

    // Navy mode (mode == 1) ignores active_opts pointer/count.
    mode = 1;
    sync_form();
    UiDotKey k_navy{};
    assert(read_ui_dot_key(form_buf, 0u, k_navy));
    assert(k_navy.active_count == 0 && k_navy.active_hash == 0ULL);

    // Table-level invalidation on logic_ver / cmd_epoch / sel_epoch / session_gen.
    wc->ui_dot.sync_epoch(1ULL, app_buf, logic_buf, 101, 10ULL, 20ULL);
    assert(!wc->ui_dot.lookup(k, got));
    wc->ui_dot.store(k, 111LL);
    wc->ui_dot.sync_epoch(1ULL, app_buf, logic_buf, 101, 11ULL, 20ULL);
    assert(!wc->ui_dot.lookup(k, got));
    wc->ui_dot.store(k, 222LL);
    wc->ui_dot.sync_epoch(1ULL, app_buf, logic_buf, 101, 11ULL, 21ULL);
    assert(!wc->ui_dot.lookup(k, got));
    wc->ui_dot.store(k, 333LL);
    wc->ui_dot.sync_epoch(2ULL, app_buf, logic_buf, 101, 11ULL, 21ULL);
    assert(!wc->ui_dot.lookup(k, got));
}

void test_ai_dot_cache_and_stack_dot() {
    auto wc = std::make_unique<WorkerCache>();
    unsigned char obj1[8]{}, obj2[8]{};
    std::int64_t got = 0;

    // Epoch 0 never caches.
    wc->ai_dot.store(0ULL, obj1, 0u, 999LL);
    assert(!wc->ai_dot.lookup(0ULL, obj1, 0u, got));
    // Hit, flag isolation, obj isolation, epoch invalidation.
    wc->ai_dot.store(5ULL, obj1, 0u, 999LL);
    assert(wc->ai_dot.lookup(5ULL, obj1, 0u, got) && got == 999LL);
    assert(!wc->ai_dot.lookup(5ULL, obj1, 1u, got));
    assert(!wc->ai_dot.lookup(5ULL, obj2, 0u, got));
    assert(!wc->ai_dot.lookup(6ULL, obj1, 0u, got));

    // Stack dot product parity.
    alignas(16) unsigned char goods_mgr[0xf10]{};
    alignas(16) unsigned char g0[0x60]{}, g64[0x60]{};
    const std::int64_t w0 = 200000LL, w64 = -300000LL;
    std::memcpy(g0 + kGoodDotWeightOff, &w0, sizeof(w0));
    std::memcpy(g64 + kGoodDotWeightOff, &w64, sizeof(w64));
    const unsigned char* goods_arr[128]{};
    goods_arr[0] = g0;
    goods_arr[64] = g64;
    const unsigned char* const* arr_ptr = goods_arr;
    std::int32_t gcount = 128;
    std::memcpy(goods_mgr + kGoodsMgrArrOff, &arr_ptr, sizeof(arr_ptr));
    std::memcpy(goods_mgr + kGoodsMgrCountOff, &gcount, sizeof(gcount));
    std::int64_t vals[kMaxFastGoods];
    std::memset(vals, 0x5a, sizeof(vals));
    vals[0] = 350000LL;
    vals[64] = 200000LL;
    const std::uint64_t bm[2]{1ULL, 1ULL};
    std::int64_t sum = 0;
    assert(compute_dot_product_stack(vals, bm, goods_mgr, sum) && sum == 100000LL);
}

} // namespace

int main() {
    test_env_and_gating();
    test_travel_cache_6byte_poison_and_epoch();
    test_speed_cache_value_key();
    test_dot_product_and_overflow_split_mul();
    test_ui_dot_cache();
    test_ai_dot_cache_and_stack_dot();
    std::puts("ai_a39_fast_test PASS");
    return 0;
}
