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
std::int64_t g_fake_empty_map = 0;
std::int64_t g_fake_vtbl = 0;
std::int64_t g_fake_empty_good = 0;
FakeObj* g_cur_market = nullptr;
std::vector<std::pair<std::int64_t, std::int64_t>> g_ctx_seen_at_finalize;

void reset_counters() {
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
    return reinterpret_cast<FakeObj*>(obj)->valid;
}

unsigned char* fake_resolve_market(unsigned char*) noexcept {
    return g_cur_market->bytes;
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
    // Allocate a fake sparse image covering only the 3 inlined prologue RVAs via vector offsets.
    // Test capture/intact/tamper detection for each of the 3 guarded prologues.
    std::vector<unsigned char> fake_img(kRvaApplyOrders + 16u, 0x90u);
    store_pod<std::uint64_t>(fake_img.data() + kRvaInitPriceCtx, 0x1122334455667788ULL);
    store_pod<std::uint64_t>(fake_img.data() + kRvaInitMarketCtx, 0x2233445566778899ULL);
    store_pod<std::uint64_t>(fake_img.data() + kRvaApplyOrders, 0x33445566778899aaULL);

    const PrologueGuard g = capture_prologue_guard(fake_img.data());
    assert(g.valid);
    assert(prologue_guard_intact(fake_img.data(), g));
    assert(!prologue_guard_intact(nullptr, g));
    assert(!prologue_guard_intact(fake_img.data(), PrologueGuard{}));

    // #26: a late change can leave the first opcode intact. Check every guarded byte.
    for (std::uintptr_t rva : {kRvaInitPriceCtx, kRvaInitMarketCtx, kRvaApplyOrders}) {
        const std::uint64_t saved = load_pod<std::uint64_t>(fake_img.data() + rva);
        for (std::size_t i = 0; i < sizeof(saved); ++i) {
            if (i == 0) fake_img[rva] = 0xE9u;
            else fake_img[rva + i] ^= 1u;
            assert(!prologue_guard_intact(fake_img.data(), g));
            store_pod<std::uint64_t>(fake_img.data() + rva, saved);
            assert(prologue_guard_intact(fake_img.data(), g));
        }
    }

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
    std::printf("invest_eval_fast_test PASS\n");
    return 0;
}
