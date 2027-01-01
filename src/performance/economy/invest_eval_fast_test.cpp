#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "invest_eval_fast.hpp"

namespace {

using namespace v3::invest_eval_fast;
using v3::market_delta_fast::fixed_mul_100k;
using v3::market_delta_fast::kFixedScale;
using v3::market_delta_fast::load_pod;
using v3::market_delta_fast::store_pod;

struct FakeGoodsMap {
    std::int64_t vals[128]{};
    std::uint64_t bits[2]{};

    void set(int id, std::int64_t v) noexcept {
        vals[id] = v;
        bits[id >> 6] |= 1ULL << (id & 63);
    }

    void write_to(unsigned char* dst) const noexcept {
        store_pod<const std::int64_t*>(dst + kGoodsMapValsOff, vals);
        store_pod<std::uint64_t>(dst + kGoodsMapBitsOff + 0u, bits[0]);
        store_pod<std::uint64_t>(dst + kGoodsMapBitsOff + 8u, bits[1]);
    }
};

struct FakeGood {
    alignas(16) unsigned char bytes[0x60]{};

    void init(std::int32_t id, std::int16_t base_price) noexcept {
        std::memset(bytes, 0, sizeof(bytes));
        store_pod<std::int32_t>(bytes + kGoodIdOff, id);
        store_pod<std::int16_t>(bytes + kGoodBasePriceOff, base_price);
    }
};

struct FakeObj {
    alignas(16) unsigned char bytes[0x1300]{};
    bool valid = true;
};

int g_is_valid_calls = 0;
int g_resolve_mkt_calls = 0;
int g_qmin_calls = 0;
int g_demand_calls = 0;
int g_mkt_extra_calls = 0;
int g_state_extra_calls = 0;
int g_finalize_calls = 0;
std::int64_t g_next_qmin0 = 500000;
std::int64_t g_next_qmin1 = 300000;
std::int64_t g_next_demand = 0;
std::int64_t g_next_mkt_extra = 7777;
std::int64_t g_next_state_extra = 8888;
alignas(16) unsigned char g_fake_empty_map[0x50]{};
std::int64_t g_fake_vtbl = 0;
FakeGood g_fake_empty_good{};
FakeObj* g_cur_market = nullptr;
std::vector<std::pair<std::int64_t, std::int64_t>> g_ctx_seen_at_finalize;

void reset_counters() {
    g_is_valid_calls = 0;
    g_resolve_mkt_calls = 0;
    g_qmin_calls = 0;
    g_demand_calls = 0;
    g_mkt_extra_calls = 0;
    g_state_extra_calls = 0;
    g_finalize_calls = 0;
    g_ctx_seen_at_finalize.clear();
}

std::int64_t fake_query_min(unsigned char*, const unsigned char*,
                            const void* map_b, const void*) noexcept {
    ++g_qmin_calls;
    return (map_b == &g_fake_empty_map) ? g_next_qmin0 : g_next_qmin1;
}

std::int64_t fake_calc_demand(const unsigned char*, unsigned char*,
                              const void*, const void*, const void*) noexcept {
    ++g_demand_calls;
    return g_next_demand;
}

bool fake_is_valid(void* obj) noexcept {
    ++g_is_valid_calls;
    return reinterpret_cast<FakeObj*>(obj)->valid;
}

unsigned char* fake_resolve_market(unsigned char*) noexcept {
    ++g_resolve_mkt_calls;
    return g_cur_market ? g_cur_market->bytes : nullptr;
}

std::int64_t fake_mkt_extra(unsigned char*, const unsigned char*) noexcept {
    ++g_mkt_extra_calls;
    return g_next_mkt_extra;
}

std::int64_t fake_state_extra(unsigned char*, const unsigned char*) noexcept {
    ++g_state_extra_calls;
    return g_next_state_extra;
}

std::int64_t fake_finalize(unsigned char* price_ctx) noexcept {
    ++g_finalize_calls;
    const std::int64_t c10 = load_pod<std::int64_t>(price_ctx + 0x10u);
    const std::int64_t c18 = load_pod<std::int64_t>(price_ctx + 0x18u);
    g_ctx_seen_at_finalize.push_back({c10, c18});
    return 120000LL + (c10 / 10LL) - (c18 / 20LL);
}

LoopCallbacks make_fake_cb() noexcept {
    LoopCallbacks cb{};
    cb.empty_map = &g_fake_empty_map;
    cb.price_ctx_vtbl = &g_fake_vtbl;
    cb.empty_good_ptr = &g_fake_empty_good;
    cb.query_min = &fake_query_min;
    cb.calc_demand_diff = &fake_calc_demand;
    cb.is_obj_valid = &fake_is_valid;
    cb.resolve_market = &fake_resolve_market;
    cb.query_market_extra = &fake_mkt_extra;
    cb.query_state_extra = &fake_state_extra;
    cb.finalize_price = &fake_finalize;
    return cb;
}

void test_env_and_summary() {
    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env(""));
    assert(parse_enabled_env("1"));
    assert(parse_enabled_env("01"));
    assert(!parse_enabled_env("0"));

    assert(!parse_shadow_env(nullptr));
    assert(!parse_shadow_env("0"));
    assert(!parse_shadow_env("10"));
    assert(parse_shadow_env("1"));

    char buf[256]{};
    const std::size_t n = format_summary(buf, sizeof(buf), 1u, 1u, 5ULL, 40ULL, 2ULL, 5ULL, 0ULL);
    assert(n > 0);
    assert(std::strcmp(
        buf,
        "[diag_invest_eval] enabled=1 shadow=1 calls=5 goods=40 fallbacks=2 "
        "shadow_checked=5 shadow_mismatches=0\n") == 0);
    assert(format_summary(buf, 8, 1u, 0u, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL) == 0);
    assert(buf[0] == '\0');

    const std::size_t nc = format_summary_compact(
        buf, sizeof(buf), 1u, 1u, 1u, 1u, 42ULL, 1ULL, kDiffPriceCtx | kDiffSeedMoved);
    assert(nc > 0);
    assert(std::strcmp(
        buf,
        "[diag_invest_eval] enabled=1 shadow=1 ext_hook=1 tripped=1 "
        "shadow_checked=42 shadow_mismatches=1 diff_mask=0x24\n") == 0);
    assert(format_summary_compact(buf, 12, 1u, 0u, 0u, 0u, 0ULL, 0ULL, 0u) == 0);
    assert(buf[0] == '\0');
}

void test_prologue_guard_and_shadow_trip() {
    // Allocate a fake sparse image covering all guarded RVAs and unique body bytes.
    std::vector<unsigned char> fake_img(kRvaMinPrice + 16u, 0x90u);
    const std::uintptr_t guarded[] = {
        kRvaInitPriceCtx, kRvaInitMarketCtx, kRvaApplyOrders,
        kRvaFinalizePrice, kRvaPriceHelperA, kRvaPriceHelperB, kRvaPriceHelperMin,
        kRvaShortageHelper, kRvaMaxPrice, kRvaMinPrice,
        kRvaQueryMin, kRvaQueryMinBody, kRvaQueryMinSell, kRvaQueryMinBuy,
        kRvaMarketExtraVal, kRvaMarketExtraBody, kRvaStateExtraVal, kRvaStateExtraBody,
        kRvaResolveStateMarket, kRvaResolveCountry, kRvaResolveMarket,
    };
    std::uint64_t seed = 0x1122334455667788ULL;
    for (std::uintptr_t rva : guarded) {
        store_pod<std::uint64_t>(fake_img.data() + rva, seed);
        seed += 0x0101010101010101ULL;
    }

    const PrologueGuard g = capture_prologue_guard(fake_img.data());
    assert(g.valid);
    assert(prologue_guard_intact(fake_img.data(), g));
    assert(!prologue_guard_intact(nullptr, g));
    assert(!prologue_guard_intact(fake_img.data(), PrologueGuard{}));

    // Simulate a delayed E9 jmp / body patch on every guarded entry and unique body site.
    for (std::uintptr_t rva : guarded) {
        const std::uint64_t saved = load_pod<std::uint64_t>(fake_img.data() + rva);
        for (std::size_t i = 0; i < sizeof(saved); ++i) {
            if (i == 0) fake_img[rva] = 0xE9u;
            else fake_img[rva + i] ^= 1u;
            assert(!prologue_guard_intact(fake_img.data(), g));
            store_pod<std::uint64_t>(fake_img.data() + rva, saved);
            assert(prologue_guard_intact(fake_img.data(), g));
        }
    }

    // Verify call_rel32_matches positive and negative checks.
    const std::int32_t rel = static_cast<std::int32_t>(kRvaQueryMin) -
                             static_cast<std::int32_t>(kSiteCallQueryMin0 + 5u);
    fake_img[kSiteCallQueryMin0] = 0xe8u;
    store_pod<std::int32_t>(fake_img.data() + kSiteCallQueryMin0 + 1u, rel);
    assert(call_rel32_matches(fake_img.data(), kSiteCallQueryMin0, kRvaQueryMin));
    assert(!call_rel32_matches(fake_img.data(), kSiteCallQueryMin0, kRvaQueryMinSell));
    fake_img[kSiteCallQueryMin0] = 0x90u;
    assert(!call_rel32_matches(fake_img.data(), kSiteCallQueryMin0, kRvaQueryMin));

    // Shadow compare: exact match with zero RNG advance -> diff == 0.
    alignas(16) unsigned char rbp_buf[0x500]{};
    unsigned char* const rbp = rbp_buf + 0x40u;
    alignas(16) unsigned char r13[0x1c0]{};
    std::uint32_t seed_cursor = 123456u;
    std::uint32_t diff = run_shadow_compare(
        rbp, r13, &seed_cursor,
        [&]() noexcept { store_pod<std::int64_t>(r13 + 0x08u, 42LL); },
        [&]() noexcept { store_pod<std::int64_t>(r13 + 0x08u, 42LL); });
    assert(diff == 0u);
    assert(seed_cursor == 123456u);

    // Output mismatch: diff records kDiffR13Acc and leaves authoritative ref output in place.
    diff = run_shadow_compare(
        rbp, r13, &seed_cursor,
        [&]() noexcept { store_pod<std::int64_t>(r13 + 0x08u, 999LL); },
        [&]() noexcept { store_pod<std::int64_t>(r13 + 0x08u, 777LL); });
    assert(diff == kDiffR13Acc);
    assert(load_pod<std::int64_t>(r13 + 0x08u) == 777LL);

    // The reference must see the original minima, price accumulators and iterator,
    // even when the trial modified all of them without changing the final sum.
    const unsigned char* goods[2]{};
    using It = const unsigned char* const*;
    auto write_state = [&](int i) {
        store_pod<std::int64_t>(r13 + kR13Min1Off, i);
        store_pod<std::int64_t>(rbp + kRbpAcc290Off, -i);
        store_pod<It>(rbp + kRbpItOff, goods + i);
    };
    auto check_state = [&](int i) {
        assert(load_pod<std::int64_t>(r13 + kR13Min1Off) == i);
        assert(load_pod<std::int64_t>(rbp + kRbpAcc290Off) == -i);
        assert(load_pod<It>(rbp + kRbpItOff) == goods + i);
    };
    write_state(1);
    diff = run_shadow_compare(rbp, r13, &seed_cursor,
                              [&] { write_state(0); },
                              [&] { check_state(1); write_state(2); });
    assert(diff == (kDiffR13Min | kDiffPriceCtx | kDiffIt));
    check_state(2);

    // RNG cursor movement in fast pass sets kDiffSeedMoved (never mutates global seed on restore).
    diff = run_shadow_compare(
        rbp, r13, &seed_cursor,
        [&]() noexcept { seed_cursor += 1u; },
        [&]() noexcept {});
    assert((diff & kDiffSeedMoved) != 0u);

    // RNG cursor movement in ref pass sets both kDiffSeed and kDiffSeedMoved.
    seed_cursor = 100u;
    diff = run_shadow_compare(
        rbp, r13, &seed_cursor,
        [&]() noexcept {},
        [&]() noexcept { seed_cursor += 1u; });
    assert((diff & kDiffSeed) != 0u && (diff & kDiffSeedMoved) != 0u);

    // Disable toggle verified explicitly (V3PERF_INVEST_EVAL_FAST=0).
    assert(!parse_enabled_env("0"));
}

void test_c1_r15_vs_rsi() {
    alignas(16) unsigned char r13[0x1c0]{};
    StepADeltas d{};
    d.b_val = 200000LL;
    d.old_a = 100000LL;
    d.new_a = 300000LL;
    d.delta_a = 200000LL;
    d.old_b = 50000LL;
    d.new_b = 150000LL;
    d.delta_b = 100000LL;

    const std::int64_t p_old = 110000LL;
    const std::int64_t p_new = 130000LL;
    const std::int64_t base_p = 40LL * kFixedScale;
    const std::int64_t r15_distinct = 750000LL; // Intentionally != new_scale (rsi).

    step_d_accumulate(r13, d, p_old, p_new, base_p, r15_distinct);

    assert(load_pod<std::int64_t>(r13 + 0x40u) == fixed_mul_100k(d.delta_a, p_new));
    assert(load_pod<std::int64_t>(r13 + 0x18u) == fixed_mul_100k(d.new_a, p_new));
    assert(load_pod<std::int64_t>(r13 + 0x08u) == fixed_mul_100k(d.old_a, p_old));

    assert(load_pod<std::int64_t>(r13 + 0x38u) == fixed_mul_100k(d.delta_b, p_new));
    assert(load_pod<std::int64_t>(r13 + 0x10u) == fixed_mul_100k(d.new_b, p_new));
    assert(load_pod<std::int64_t>(r13 + 0x00u) == fixed_mul_100k(d.old_b, p_old));
    assert(load_pod<std::int64_t>(r13 + 0x28u) == fixed_mul_100k(d.new_b, base_p));
    assert(load_pod<std::int64_t>(r13 + 0x20u) == fixed_mul_100k(d.old_b, base_p));

    const std::int64_t expect_30 = fixed_mul_100k(fixed_mul_100k(r15_distinct, d.b_val), base_p);
    const std::int64_t wrong_rsi_30 = fixed_mul_100k(d.new_b, base_p);
    assert(expect_30 != wrong_rsi_30);
    assert(load_pod<std::int64_t>(r13 + 0x30u) == expect_30);
}

void test_c2_delta_b_64bit_nonzero() {
    alignas(16) unsigned char r13[0x1c0]{};
    StepADeltas d{};
    d.b_val = 100000LL;
    d.old_a = 0;
    d.new_a = 0;
    d.delta_a = 0;
    d.old_b = 0;
    d.new_b = (1LL << 32); // Low 32 bits are zero!
    d.delta_b = (1LL << 32);
    assert(static_cast<std::int32_t>(d.delta_b) == 0);

    step_d_accumulate(r13, d, 100000LL, 200000LL, 100000LL, 300000LL);
    assert(load_pod<std::int64_t>(r13 + 0x38u) == fixed_mul_100k(d.delta_b, 200000LL));
    assert(load_pod<std::int64_t>(r13 + 0x10u) == fixed_mul_100k(d.new_b, 200000LL));
    assert(load_pod<std::int64_t>(r13 + 0x28u) == fixed_mul_100k(d.new_b, 100000LL));
    assert(load_pod<std::int64_t>(r13 + 0x30u) == fixed_mul_100k(fixed_mul_100k(300000LL, d.b_val), 100000LL));
    // delta_a == 0 must leave a-fields untouched.
    assert(load_pod<std::int64_t>(r13 + 0x40u) == 0);
    assert(load_pod<std::int64_t>(r13 + 0x18u) == 0);
    assert(load_pod<std::int64_t>(r13 + 0x08u) == 0);
}

void test_c3_map_order_and_inline_c8d8a0() {
    alignas(16) unsigned char rbp_buf[0x500]{};
    unsigned char* const rbp = rbp_buf + 0x40u;
    alignas(16) unsigned char r13[0x1c0]{};

    FakeGoodsMap m1, m2, m3, m4;
    m1.set(65, 11111LL);
    m2.set(65, 22222LL);
    m3.set(65, 33333LL);
    m4.set(65, 44444LL);
    m1.write_to(r13 + kR13Map1Off);
    m2.write_to(r13 + kR13Map2Off);
    m3.write_to(r13 + kR13Map3Off);
    m4.write_to(r13 + kR13Map4Off);

    const GoodKey k = make_good_key(65, 100);
    assert(make_good_key(127, 128).valid);
    assert(!make_good_key(128, 129).valid);
    assert(k.valid && k.word_idx == 1u && k.mask == 2ULL);

    store_pod<std::int64_t>(rbp + kRbpAcc288Off, 1000LL);
    store_pod<std::int64_t>(rbp + kRbpAcc290Off, 2000LL);
    apply_r13_acc_maps(rbp, r13, k);
    assert(load_pod<std::int64_t>(rbp + kRbpAcc288Off) == 12111LL);
    assert(load_pod<std::int64_t>(rbp + kRbpAcc290Off) == 24222LL);

    // Clamp at 0 when negative.
    store_pod<std::int64_t>(rbp + kRbpAcc288Off, -50000LL);
    store_pod<std::int64_t>(rbp + kRbpAcc290Off, -50000LL);
    apply_r13_acc_maps(rbp, r13, k);
    assert(load_pod<std::int64_t>(rbp + kRbpAcc288Off) == 0LL);
    assert(load_pod<std::int64_t>(rbp + kRbpAcc290Off) == 0LL);

    // 0xc8d8a0(ctx, rdx=m4, r8=m3): r8->+0x10/+0x28, rdx->+0x18/+0x30.
    alignas(16) unsigned char ctx[kPriceCtxSize]{};
    store_pod<std::int64_t>(ctx + 0x10u, 10000LL);
    store_pod<std::int64_t>(ctx + 0x18u, 20000LL);
    store_pod<std::int64_t>(ctx + 0x28u, 5000LL);
    store_pod<std::int64_t>(ctx + 0x30u, 6000LL);
    store_pod<std::int64_t>(ctx + 0x60u, 50000LL); // 0.5
    inline_c8d8a0(ctx, read_goods_map_val(r13 + kR13Map4Off, k),
                  read_goods_map_val(r13 + kR13Map3Off, k));
    assert(load_pod<std::int64_t>(ctx + 0x10u) == 10000LL + 33333LL);
    assert(load_pod<std::int64_t>(ctx + 0x18u) == 20000LL + 44444LL);
    assert(load_pod<std::int64_t>(ctx + 0x28u) == 5000LL + fixed_mul_100k(33333LL, 50000LL));
    assert(load_pod<std::int64_t>(ctx + 0x30u) == 6000LL + fixed_mul_100k(44444LL, 50000LL));

    // Negative clamp inside inline_c8d8a0.
    inline_c8d8a0(ctx, -999999LL, -999999LL);
    assert(load_pod<std::int64_t>(ctx + 0x10u) == 0LL);
    assert(load_pod<std::int64_t>(ctx + 0x18u) == 0LL);
    assert(load_pod<std::int64_t>(ctx + 0x28u) == 0LL);
    assert(load_pod<std::int64_t>(ctx + 0x30u) == 0LL);
}

void test_truncation_no_algebraic_combine() {
    FakeGoodsMap map_a, map_b;
    map_a.set(0, 1LL);
    map_b.set(0, 0LL);
    alignas(16) unsigned char buf_a[0x40]{};
    alignas(16) unsigned char buf_b[0x40]{};
    map_a.write_to(buf_a);
    map_b.write_to(buf_b);

    const GoodKey k = make_good_key(0, 10);
    // old_scale = 50000, new_scale = 150000, a = 1:
    // fixed_mul_100k(50000, 1) = 0, fixed_mul_100k(150000, 1) = 1 -> delta_a = 1 (same),
    // try old_scale = 60000, new_scale = 120000, a = 1:
    // old_a = 0, new_a = 1 -> delta_a = 1, whereas fixed_mul_100k(60000, 1) = 0!
    const StepADeltas d = step_a_deltas(buf_a, buf_b, k, 60000LL, 120000LL);
    assert(d.old_a == 0LL);
    assert(d.new_a == 1LL);
    assert(d.delta_a == 1LL);
    assert(d.delta_a != fixed_mul_100k(120000LL - 60000LL, 1LL));
}

void test_build_price_ctx_branches() {
    FakeObj state, market;
    g_cur_market = &market;
    FakeGood g;
    g.init(3, 25);
    const GoodKey k = make_good_key(3, 10);

    FakeGoodsMap s10, s18, m28, m30, m38, m40, m48, m50;
    s10.set(3, 10);
    s18.set(3, 20);
    m28.set(3, 28);
    m30.set(3, 30);
    m38.set(3, 38);
    m40.set(3, 40);
    m48.set(3, 48);
    m50.set(3, 50);
    s10.write_to(state.bytes + kStateMap10Off);
    s18.write_to(state.bytes + kStateMap18Off);
    store_pod<std::int64_t>(state.bytes + kStateVal60Off, 60000LL);
    store_pod<std::int64_t>(state.bytes + kStateVal68Off, 68000LL);
    m28.write_to(market.bytes + kMarketMap28Off);
    m30.write_to(market.bytes + kMarketMap30Off);
    m38.write_to(market.bytes + kMarketMap38Off);
    m40.write_to(market.bytes + kMarketMap40Off);
    m48.write_to(market.bytes + kMarketMap48Off);
    m50.write_to(market.bytes + kMarketMap50Off);

    alignas(16) unsigned char ctx[kPriceCtxSize]{};
    // Case 1: state valid, market valid, m50 > 0, s18 > 0.
    reset_counters();
    build_price_ctx_inlined(ctx, state.bytes, g.bytes, k, &g_fake_vtbl, &g_fake_empty_good,
                            &fake_is_valid, &fake_resolve_market, &fake_mkt_extra, &fake_state_extra);
    assert(load_pod<void*>(ctx + 0x00u) == &g_fake_vtbl);
    assert(load_pod<const void*>(ctx + 0x08u) == g.bytes);
    assert(load_pod<std::int64_t>(ctx + 0x10u) == 10);
    assert(load_pod<std::int64_t>(ctx + 0x18u) == 20);
    assert(load_pod<std::int64_t>(ctx + 0x20u) == g_next_state_extra);
    assert(load_pod<std::int64_t>(ctx + 0x28u) == 28);
    assert(load_pod<std::int64_t>(ctx + 0x30u) == 30);
    assert(load_pod<std::int64_t>(ctx + 0x38u) == 38);
    assert(load_pod<std::int64_t>(ctx + 0x40u) == 40);
    assert(load_pod<std::int64_t>(ctx + 0x48u) == 48);
    assert(load_pod<std::int64_t>(ctx + 0x50u) == 50);
    assert(load_pod<std::int64_t>(ctx + 0x58u) == g_next_mkt_extra);
    assert(load_pod<std::int64_t>(ctx + 0x60u) == 60000LL);
    assert(load_pod<std::int64_t>(ctx + 0x68u) == 68000LL);
    assert(g_mkt_extra_calls == 1 && g_state_extra_calls == 1);

    // Case 2: state valid, market invalid -> ctx+0x08 empty good, market fields 0, state fields kept.
    reset_counters();
    market.valid = false;
    build_price_ctx_inlined(ctx, state.bytes, g.bytes, k, &g_fake_vtbl, &g_fake_empty_good,
                            &fake_is_valid, &fake_resolve_market, &fake_mkt_extra, &fake_state_extra);
    assert(load_pod<const void*>(ctx + 0x08u) == &g_fake_empty_good);
    assert(load_pod<std::int64_t>(ctx + 0x10u) == 10);
    assert(load_pod<std::int64_t>(ctx + 0x18u) == 20);
    assert(load_pod<std::int64_t>(ctx + 0x20u) == g_next_state_extra);
    assert(load_pod<std::int64_t>(ctx + 0x28u) == 0);
    assert(load_pod<std::int64_t>(ctx + 0x58u) == 0);
    assert(load_pod<std::int64_t>(ctx + 0x60u) == 60000LL);
    assert(g_mkt_extra_calls == 0 && g_state_extra_calls == 1);

    // Case 3: state invalid -> all fields 0x10..0x68 zeroed.
    reset_counters();
    state.valid = false;
    std::memset(ctx, 0xaa, sizeof(ctx));
    build_price_ctx_inlined(ctx, state.bytes, g.bytes, k, &g_fake_vtbl, &g_fake_empty_good,
                            &fake_is_valid, &fake_resolve_market, &fake_mkt_extra, &fake_state_extra);
    assert(load_pod<void*>(ctx + 0x00u) == &g_fake_vtbl);
    assert(load_pod<const void*>(ctx + 0x08u) == &g_fake_empty_good);
    for (std::size_t off = 0x10u; off < kPriceCtxSize; off += 8u) {
        assert(load_pod<std::int64_t>(ctx + off) == 0);
    }
    assert(g_mkt_extra_calls == 0 && g_state_extra_calls == 0);
}

void test_eval_loop_fast_and_shadow() {
    alignas(16) unsigned char rbp_buf[0x500]{};
    unsigned char* const rbp = rbp_buf + 0x40u;
    alignas(16) unsigned char r13[0x1c0]{};
    alignas(16) unsigned char input[0x20]{};
    FakeObj state, market;
    g_cur_market = &market;
    store_pod<unsigned char*>(input + 0x00u, state.bytes);
    store_pod<std::int32_t>(input + 0x18u, 0); // demand_diff enabled
    store_pod<unsigned char*>(rbp + kRbpInputPtrOff, input);
    store_pod<const void*>(rbp + kRbpTooltipPtrOff, nullptr);
    store_pod<std::int64_t>(r13 + kR13Min0Off, 1000000LL);
    store_pod<std::int64_t>(r13 + kR13Min1Off, 1000000LL);

    FakeGood g0, g1, g2;
    g0.init(0, 30);  // normal active good
    g1.init(1, 0);   // zero delta early-out
    g2.init(-1, -5); // invalid id early-out + base_price <= 0 defaults to 100000
    FakeGood g3;
    g3.init(2, -5);  // valid id with base_price <= 0
    const unsigned char* goods_list[4] = {g0.bytes, g1.bytes, g2.bytes, g3.bytes};
    store_pod<const unsigned char* const*>(rbp + kRbpItOff, goods_list);
    store_pod<const unsigned char* const*>(rbp + kRbpEndOff, goods_list + 4);

    FakeGoodsMap map_a, map_b, m1, m2, m3, m4;
    map_a.set(0, 100000LL);
    map_b.set(0, 200000LL);
    map_a.set(1, 0LL);
    map_b.set(1, 0LL);
    map_b.set(2, 100000LL);
    m1.set(0, 5000LL);
    m2.set(0, 6000LL);
    m3.set(0, 7000LL);
    m4.set(0, 8000LL);
    map_a.write_to(rbp + kRbpMapAOff);
    map_b.write_to(rbp + kRbpMapBOff);
    m1.write_to(r13 + kR13Map1Off);
    m2.write_to(r13 + kR13Map2Off);
    m3.write_to(r13 + kR13Map3Off);
    m4.write_to(r13 + kR13Map4Off);

    store_pod<std::int64_t>(state.bytes + kStateVal60Off, 100000LL);
    g_next_qmin0 = 400000LL;
    g_next_qmin1 = 250000LL;
    g_next_demand = 12345LL;

    ShadowSnapshot pre{}, out1{}, out2{};
    capture_shadow(pre, rbp, r13);
    reset_counters();
    const LoopCallbacks cb = make_fake_cb();
    const unsigned long long visited = eval_loop_fast(
        rbp, r13, 100000LL, 200000LL, 400000LL, 10, cb);
    capture_shadow(out1, rbp, r13);

    assert(visited == 4ULL);
    assert(g_is_valid_calls == 2);     // Hoisted once for state and once for market.
    assert(g_resolve_mkt_calls == 1);  // Hoisted once per loop instead of per good.
    assert(g_qmin_calls == 4); // Only g0 and g3 passed delta != 0.
    assert(g_demand_calls == 2);
    assert(g_finalize_calls == 4);
    assert(load_pod<const unsigned char* const*>(rbp + kRbpItOff) == goods_list + 4);
    assert(load_pod<std::int64_t>(r13 + kR13Min0Off) == 400000LL);
    assert(load_pod<std::int64_t>(r13 + kR13Min1Off) == 250000LL);
    // g0: m1=5000, m3=7000, demand=12345, delta_a=100000 -> finalize #0 (7000, 8000), #1 (119345, 208000).
    assert(g_ctx_seen_at_finalize[0].first == 7000LL);
    assert(g_ctx_seen_at_finalize[0].second == 8000LL);
    assert(g_ctx_seen_at_finalize[1].first == 7000LL + 12345LL + 100000LL);
    assert(g_ctx_seen_at_finalize[1].second == 8000LL + 200000LL);
    // g3 has base_price <= 0 -> defaults to 100000.
    assert(good_base_price_scaled(g3.bytes) == kFixedScale);

    // Restore and re-run to confirm deterministic ShadowSnapshot equality.
    restore_shadow(pre, rbp, r13);
    (void)eval_loop_fast(rbp, r13, 100000LL, 200000LL, 400000LL, 10, cb);
    capture_shadow(out2, rbp, r13);
    assert(shadow_equal(out1, out2));
    out2.price_ctx[0x28u] ^= 1u;
    assert(!shadow_equal(out1, out2));

    // Both an invalid market object and a missing market must use native queries.
    market.valid = false;
    const PriceParams params{100000, 100000, 75000};
    for (int i = 0; i < 2; ++i) {
        if (i == 1) g_cur_market = nullptr;
        restore_shadow(pre, rbp, r13);
        reset_counters();
        (void)eval_loop_fast(rbp, r13, 100000LL, 200000LL, 400000LL, 10, cb, &params);
        assert(g_qmin_calls == 4 && g_finalize_calls == 4);
        assert(g_is_valid_calls == (i == 0 ? 2 : 1));
    }
}

std::int64_t ref_c8da50(const unsigned char* good,
                        std::int64_t sell,
                        std::int64_t buy,
                        std::int64_t extra,
                        const PriceParams& p) noexcept {
    using v3::market_delta_fast::fixed_div_100k;
    const std::int64_t base_p = good_base_price_scaled(good);
    if ((good[kGoodFlagsOff] & kGoodFlagFixedPrice) != 0u || (sell == 0 && buy == 0)) return base_p;
    const std::int64_t max_p = fixed_mul_100k(base_p, kFixedScale + p.price_range);
    if (sell == 0) return max_p;
    std::int64_t raw_p = 0;
    if (buy == 0) {
        raw_p = fixed_mul_100k(base_p, kFixedScale - p.price_range);
    } else {
        const std::int64_t hi = buy < sell ? sell : buy;
        const std::int64_t lo = buy < sell ? buy : sell;
        const std::int64_t c_m1 = p.global_div - kFixedScale;
        const std::int64_t t = fixed_div_100k(hi, lo) - kFixedScale;
        const std::int64_t num = t < c_m1 ? t : c_m1;
        const std::int64_t delta = fixed_mul_100k(fixed_mul_100k(base_p, p.price_range),
                                                  fixed_div_100k(num, c_m1));
        raw_p = buy > sell ? (base_p + delta) : (base_p - delta);
    }
    if (extra <= 0) return raw_p;
    const std::int64_t cand = fixed_mul_100k(raw_p, fixed_mul_100k(extra, p.shortage_mult) + kFixedScale);
    return cand >= max_p ? max_p : cand;
}

void test_deep_inline_math_and_parity() {
    using v3::market_delta_fast::fixed_div_100k;

    const PriceParams p{200000LL, 50000LL, 75000LL}; // 2.0, 0.5, 0.75
    FakeGood g_norm, g_local, g_fixed, g_zero;
    g_norm.init(0, 40);
    g_local.init(1, 30);
    g_local.bytes[kGoodFlagsOff] = kGoodFlagLocalOnly;
    g_fixed.init(2, 20);
    g_fixed.bytes[kGoodFlagsOff] = kGoodFlagFixedPrice;
    g_zero.init(3, 0); // base_price <= 0 -> 100000

    // 1. query_min base: verify s58 multiplies market, (100000 - s58) multiplies state, and local flag ignores market.
    FakeObj state, market;
    FakeGoodsMap s_sell, s_buy, m_sell, m_buy, s_ex_d, s_ex_n, m_ex_n, out_a, out_b, empty_map;
    s_sell.set(0, 1000000LL);
    m_sell.set(0, 3000000LL);
    s_buy.set(0, 500000LL);
    m_buy.set(0, 2500000LL);
    s_sell.set(1, 800000LL);
    m_sell.set(1, 9999999LL); // must be ignored for kGoodFlagLocalOnly!
    s_buy.set(1, 400000LL);
    m_buy.set(1, 8888888LL);
    s_ex_d.set(0, 400000LL);
    s_ex_n.set(0, 1000000LL);
    m_ex_n.set(0, 500000LL);
    out_a.set(0, 200000LL); // 5th arg (sell delta!)
    out_b.set(0, 700000LL); // 4th arg (buy delta!)

    s_sell.write_to(state.bytes + kStateMap10Off);
    s_buy.write_to(state.bytes + kStateMap18Off);
    s_ex_d.write_to(state.bytes + kStateExtraDenMapOff);
    s_ex_n.write_to(state.bytes + kStateExtraNumMapOff);
    m_sell.write_to(market.bytes + kMarketMap28Off);
    m_buy.write_to(market.bytes + kMarketMap30Off);
    m_ex_n.write_to(market.bytes + kMarketExtraNumMapOff);

    const std::int64_t s58 = 25000LL; // 0.25 market, 0.75 state
    const std::int64_t inv_s58 = kFixedScale - s58;
    const GoodKey k0 = make_good_key(0, 10);
    const GoodKey k1 = make_good_key(1, 10);

    const std::int64_t base_s0 = eval_query_min_base(state.bytes, market.bytes, 0u, k0, s58, inv_s58,
                                                     kStateMap10Off, kMarketMap28Off);
    assert(base_s0 == fixed_mul_100k(inv_s58, 1000000LL) + fixed_mul_100k(s58, 3000000LL)); // 1.5M
    const std::int64_t base_b0 = eval_query_min_base(state.bytes, market.bytes, 0u, k0, s58, inv_s58,
                                                     kStateMap18Off, kMarketMap30Off);
    assert(base_b0 == fixed_mul_100k(inv_s58, 500000LL) + fixed_mul_100k(s58, 2500000LL)); // 1.0M

    // Verify 4th arg (map_b) goes to buy, 5th arg (map_a) goes to sell!
    alignas(16) unsigned char buf_oa[0x40]{}, buf_ob[0x40]{}, buf_empty[0x40]{};
    out_a.write_to(buf_oa);
    out_b.write_to(buf_ob);
    empty_map.write_to(buf_empty);
    assert(eval_query_min_from_base(base_s0, base_b0, buf_ob, buf_oa, k0) ==
           fixed_div_100k(1000000LL + 700000LL, 1500000LL + 200000LL));
    assert(eval_query_min_from_base(0LL, 500000LL, buf_ob, buf_empty, k0) == kFixedScale);
    assert(eval_query_min_base(state.bytes, market.bytes, kGoodFlagLocalOnly, k1, s58, inv_s58,
                               kStateMap10Off, kMarketMap28Off) == 800000LL);
    assert(eval_query_min_base(state.bytes, market.bytes, kGoodFlagLocalOnly, k1, s58, inv_s58,
                               kStateMap18Off, kMarketMap30Off) == 400000LL);

    // 2. market/state extra_val inline checks (including den <= 0).
    assert(eval_market_extra_inlined(market.bytes, k0, 2500000LL) == fixed_div_100k(500000LL, 2500000LL));
    assert(eval_market_extra_inlined(market.bytes, k0, 0LL) == 0LL);
    assert(eval_market_extra_inlined(market.bytes, k0, -10LL) == 0LL);
    assert(eval_state_extra_inlined(state.bytes, k0) == fixed_div_100k(1000000LL, 400000LL));
    assert(eval_state_extra_inlined(state.bytes, k1) == 0LL);

    // 3. eval_c8da50_inlined: all branches + overflow-range + negative rejection.
    std::int64_t out = 0;
    assert(!eval_c8da50_inlined(g_norm.bytes, -1LL, 100LL, 0LL, p, out));
    assert(!eval_c8da50_inlined(g_norm.bytes, 100LL, -1LL, 0LL, p, out));
    assert(eval_c8da50_inlined(g_fixed.bytes, 100LL, 500000LL, 0LL, p, out) && out == 20LL * kFixedScale);
    assert(eval_c8da50_inlined(g_norm.bytes, 0LL, 0LL, 0LL, p, out) && out == 40LL * kFixedScale);
    assert(eval_c8da50_inlined(g_norm.bytes, 0LL, 100000LL, 0LL, p, out) && out == ref_c8da50(g_norm.bytes, 0LL, 100000LL, 0LL, p));
    assert(eval_c8da50_inlined(g_norm.bytes, 100000LL, 0LL, 0LL, p, out) && out == ref_c8da50(g_norm.bytes, 100000LL, 0LL, 0LL, p));
    assert(eval_c8da50_inlined(g_norm.bytes, 100000LL, 0LL, 100000LL, p, out) && out == ref_c8da50(g_norm.bytes, 100000LL, 0LL, 100000LL, p));
    // Huge extra clamps at max_price.
    assert(eval_c8da50_inlined(g_norm.bytes, 100000LL, 0LL, 50000000LL, p, out) &&
           out == fixed_mul_100k(40LL * kFixedScale, kFixedScale + p.price_range));
    // Explicit #901 regression tests:
    // (a) c_minus1 divisor (200k-100k=100k): base_price=20, buy=200k, sell=100k -> +75% = 3,500,000;
    //     buy=100k, sell=200k -> -75% = 500,000 (NOT +37.5% / -37.5%).
    assert(eval_c8da50_inlined(g_fixed.bytes, 100000LL, 200000LL, 0LL, p, out) && out == 2000000LL);
    FakeGood g20;
    g20.init(4, 20);
    assert(eval_c8da50_inlined(g20.bytes, 100000LL, 200000LL, 0LL, p, out) && out == 3500000LL);
    assert(eval_c8da50_inlined(g20.bytes, 200000LL, 100000LL, 0LL, p, out) && out == 500000LL);
    // (b) buy > 0 && sell > 0 && extra > 0 applies 0xc8df00 shortage scaling + max_price clamp.
    assert(eval_c8da50_inlined(g20.bytes, 100000LL, 150000LL, 40000LL, p, out) &&
           out == ref_c8da50(g20.bytes, 100000LL, 150000LL, 40000LL, p));
    assert(out > ref_c8da50(g20.bytes, 100000LL, 150000LL, 0LL, p));
    assert(eval_c8da50_inlined(g20.bytes, 200000LL, 100000LL, 100000LL, p, out) &&
           out == fixed_mul_100k(500000LL, kFixedScale + fixed_mul_100k(100000LL, p.shortage_mult)));
    assert(eval_c8da50_inlined(g20.bytes, 100000LL, 150000LL, 50000000LL, p, out) &&
           out == 3500000LL); // Clamped at max_price.
    // (c) c_global == 100000 (c_minus1 == 0) must return false to fall back to native 0xc8cfa0.
    const PriceParams p_zero_div{100000LL, 50000LL, 75000LL};
    assert(!eval_c8da50_inlined(g20.bytes, 100000LL, 150000LL, 0LL, p_zero_div, out));
    // Both > 0: buy > sell, buy < sell, buy == sell, and ratio beyond global_div (clamped).
    for (auto [s, b] : {std::pair{100000LL, 150000LL}, {150000LL, 100000LL},
                        {200000LL, 200000LL}, {100000LL, 900000LL},
                        {900000LL, 100000LL}, {100000000000LL, 150000000000LL}}) {
        assert(eval_c8da50_inlined(g_norm.bytes, s, b, 0LL, p, out));
        assert(out == ref_c8da50(g_norm.bytes, s, b, 0LL, p));
    }
    assert(eval_c8da50_inlined(g_zero.bytes, 100000LL, 100000LL, 0LL, p, out) && out == kFixedScale);

    // 4. eval_c8cfa0_inlined: s58 <= 0, s58 > 0 blending, local-only zero blend, blend > 100000 clamp,
    //    and negative blend (must NOT clamp to 0 — matches 0x0c8d028..0x0c8d03f).
    alignas(16) unsigned char ctx[kPriceCtxSize]{};
    store_pod<const void*>(ctx + 0x08u, g_norm.bytes);
    store_pod<std::int64_t>(ctx + 0x10u, 150000LL); // buy state
    store_pod<std::int64_t>(ctx + 0x18u, 100000LL); // sell state
    store_pod<std::int64_t>(ctx + 0x20u, 0LL);
    store_pod<std::int64_t>(ctx + 0x28u, 100000LL); // buy market
    store_pod<std::int64_t>(ctx + 0x30u, 200000LL); // sell market
    store_pod<std::int64_t>(ctx + 0x58u, 0LL);
    store_pod<std::int64_t>(ctx + 0x60u, 0LL);
    const std::int64_t ps = ref_c8da50(g_norm.bytes, 100000LL, 150000LL, 0LL, p);
    const std::int64_t pm = ref_c8da50(g_norm.bytes, 200000LL, 100000LL, 0LL, p);
    assert(eval_c8cfa0_inlined(ctx, 50000LL, p, out) && out == ps);
    store_pod<std::int64_t>(ctx + 0x60u, 50000LL);
    assert(eval_c8cfa0_inlined(ctx, 40000LL, p, out) &&
           out == fixed_mul_100k(ps, 60000LL) + fixed_mul_100k(pm, 40000LL));
    assert(eval_c8cfa0_inlined(ctx, 150000LL, p, out) &&
           out == fixed_mul_100k(ps, 0LL) + fixed_mul_100k(pm, 150000LL));
    assert(eval_c8cfa0_inlined(ctx, -20000LL, p, out) &&
           out == fixed_mul_100k(ps, 120000LL) + fixed_mul_100k(pm, -20000LL));
    store_pod<const void*>(ctx + 0x08u, g_local.bytes);
    assert(eval_c8cfa0_inlined(ctx, 40000LL, p, out) &&
           out == fixed_mul_100k(ref_c8da50(g_local.bytes, 100000LL, 150000LL, 0LL, p), kFixedScale));

    // 5. End-to-end eval_loop_fast with non-null PriceParams must match callback path bit-for-bit
    //    while making 0 calls to query_min, query_market_extra, query_state_extra, finalize_price!
    alignas(16) unsigned char rbp_buf[0x500]{};
    unsigned char* const rbp = rbp_buf + 0x40u;
    alignas(16) unsigned char r13[0x1c0]{};
    alignas(16) unsigned char input[0x20]{};
    g_cur_market = &market;
    state.valid = true;
    market.valid = true;
    store_pod<std::int64_t>(state.bytes + kStateVal60Off, s58);
    store_pod<std::int64_t>(state.bytes + kStateVal68Off, 120000LL);
    FakeGoodsMap m50;
    m50.set(0, 100000LL);
    m50.write_to(market.bytes + kMarketMap50Off);
    store_pod<unsigned char*>(input + 0x00u, state.bytes);
    store_pod<std::int32_t>(input + 0x18u, 0);
    store_pod<unsigned char*>(rbp + kRbpInputPtrOff, input);
    store_pod<const void*>(rbp + kRbpTooltipPtrOff, nullptr);
    out_a.write_to(rbp + kRbpOutMapAOff);
    out_b.write_to(rbp + kRbpOutMapBOff);
    FakeGoodsMap map_a, map_b;
    map_a.set(0, 50000LL);
    map_b.set(0, 80000LL);
    map_a.set(1, 20000LL);
    map_b.set(1, 10000LL);
    map_a.write_to(rbp + kRbpMapAOff);
    map_b.write_to(rbp + kRbpMapBOff);
    store_pod<std::int64_t>(r13 + kR13Min0Off, 9999999LL);
    store_pod<std::int64_t>(r13 + kR13Min1Off, 9999999LL);
    const unsigned char* goods_list[2] = {g_norm.bytes, g_local.bytes};
    store_pod<const unsigned char* const*>(rbp + kRbpItOff, goods_list);
    store_pod<const unsigned char* const*>(rbp + kRbpEndOff, goods_list + 2);

    static const PriceParams* s_ref_p = nullptr;
    s_ref_p = &p;
    static FakeObj* s_ref_state = nullptr;
    static FakeObj* s_ref_market = nullptr;
    s_ref_state = &state;
    s_ref_market = &market;
    static std::int64_t s_ref_s58 = s58;
    static std::int64_t s_ref_s68 = 120000LL;
    LoopCallbacks ref_cb = make_fake_cb();
    ref_cb.query_min = [](unsigned char*, const unsigned char* g,
                          const void* map_b_arg, const void* map_a_arg) noexcept -> std::int64_t {
        const GoodKey k = make_good_key(load_pod<std::int32_t>(g + kGoodIdOff), 10);
        const std::int64_t bs = eval_query_min_base(
            s_ref_state->bytes, s_ref_market->bytes, g[kGoodFlagsOff], k,
            s_ref_s58, kFixedScale - s_ref_s58, kStateMap10Off, kMarketMap28Off);
        const std::int64_t bb = eval_query_min_base(
            s_ref_state->bytes, s_ref_market->bytes, g[kGoodFlagsOff], k,
            s_ref_s58, kFixedScale - s_ref_s58, kStateMap18Off, kMarketMap30Off);
        return eval_query_min_from_base(bs, bb, map_b_arg, map_a_arg, k);
    };
    ref_cb.query_market_extra = [](unsigned char*, const unsigned char* g) noexcept -> std::int64_t {
        const GoodKey k = make_good_key(load_pod<std::int32_t>(g + kGoodIdOff), 10);
        return eval_market_extra_inlined(s_ref_market->bytes, k,
                                         read_goods_map_val(s_ref_market->bytes + kMarketMap30Off, k));
    };
    ref_cb.query_state_extra = [](unsigned char*, const unsigned char* g) noexcept -> std::int64_t {
        const GoodKey k = make_good_key(load_pod<std::int32_t>(g + kGoodIdOff), 10);
        return eval_state_extra_inlined(s_ref_state->bytes, k);
    };
    ref_cb.finalize_price = [](unsigned char* pctx) noexcept -> std::int64_t {
        std::int64_t v = 0;
        const bool ok = eval_c8cfa0_inlined(
            pctx, fixed_mul_100k(s_ref_s58, s_ref_s68), *s_ref_p, v);
        assert(ok);
        return v;
    };

    const std::uint32_t diff = run_shadow_compare(
        rbp, r13, nullptr,
        [&]() noexcept {
            reset_counters();
            const LoopCallbacks fast_cb = make_fake_cb();
            (void)eval_loop_fast(rbp, r13, 100000LL, 200000LL, 300000LL, 10, fast_cb, &p);
            assert(g_is_valid_calls == 2);
            assert(g_resolve_mkt_calls == 1);
            assert(g_qmin_calls == 0);
            assert(g_mkt_extra_calls == 0);
            assert(g_state_extra_calls == 0);
            assert(g_finalize_calls == 0);
            assert(g_demand_calls == 2);
        },
        [&]() noexcept {
            (void)eval_loop_fast(rbp, r13, 100000LL, 200000LL, 300000LL, 10, ref_cb, nullptr);
        });
    assert(diff == 0u);
}

} // namespace

int main() {
    test_env_and_summary();
    test_prologue_guard_and_shadow_trip();
    test_c1_r15_vs_rsi();
    test_c2_delta_b_64bit_nonzero();
    test_c3_map_order_and_inline_c8d8a0();
    test_truncation_no_algebraic_combine();
    test_build_price_ctx_branches();
    test_eval_loop_fast_and_shadow();
    test_deep_inline_math_and_parity();
    std::printf("invest_eval_fast_test PASS\n");
    return 0;
}
