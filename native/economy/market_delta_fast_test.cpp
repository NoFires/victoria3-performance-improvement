#include "market_delta_fast.hpp"

#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <thread>
#include <vector>

namespace {

using namespace v3::market_delta_fast;

// Exact x86-64 magic division by 100000: imul 0x29f16b11c6d1e109; sar rdx, 14; add rdx, (rdx >> 63)
std::int64_t asm_div_100k(std::int64_t x) {
    const __int128 prod = static_cast<__int128>(x) * static_cast<__int128>(0x29f16b11c6d1e109LL);
    const std::int64_t hi = static_cast<std::int64_t>(prod >> 64);
    const std::int64_t shifted = hi >> 14;
    const std::uint64_t sign_bit = static_cast<std::uint64_t>(shifted) >> 63;
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(shifted) + sign_bit);
}

// Exact assembly model of 0x104341b..0x10434a1 / 0x1043743..0x1043b55.
std::int64_t asm_fixed_mul(std::int64_t a, std::int64_t b) {
    const std::uint64_t ua = static_cast<std::uint64_t>(a);
    const std::uint64_t ub = static_cast<std::uint64_t>(b);
    if (ua + 0xb504f333ULL <= 0x16a09e666ULL && ub + 0xb504f333ULL <= 0x16a09e666ULL) {
        return asm_div_100k(static_cast<std::int64_t>(ua * ub));
    }
    std::int64_t r8 = b;
    std::int64_t r9 = b;
    if (b < a) r8 = a;
    if (b > a) r9 = a;
    const std::int64_t rcx = asm_div_100k(r8);
    const std::uint64_t rax = static_cast<std::uint64_t>(rcx) * 0x186a0ULL;
    const std::uint64_t rem = static_cast<std::uint64_t>(r8) - rax;
    const std::int64_t prod = static_cast<std::int64_t>(rem * static_cast<std::uint64_t>(r9));
    const std::int64_t rdx = asm_div_100k(prod);
    const std::uint64_t hi_prod = static_cast<std::uint64_t>(rcx) * static_cast<std::uint64_t>(r9);
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(rdx) + hi_prod);
}

// Exact assembly model of 0x104333a..0x1043401 / 0x1043852..0x1043926.
std::int64_t asm_fixed_div(std::int64_t r11, std::int64_t rsi) {
    if (rsi == 0) {
        return 0x00000000ffffffffLL;
    }
    if (static_cast<std::uint64_t>(r11) + 0x53e2d6238da3ULL <= 0xa7c5ac471b46ULL) {
        const std::int64_t num = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(r11) * 0x186a0ULL);
        return num / rsi;
    }
    // neg rcx; cmovs rcx, rsi
    const std::int64_t neg_rsi = static_cast<std::int64_t>(0ULL - static_cast<std::uint64_t>(rsi));
    const std::int64_t rcx = (neg_rsi < 0) ? rsi : neg_rsi;
    if (rcx >= 0x2540be400LL) {
        const std::int64_t r8 = asm_div_100k(rsi);
        return r11 / r8;
    }
    const std::int64_t rdx = asm_div_100k(r11);
    const std::int64_t hi_c = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(rdx) * 0x186a0ULL);
    const std::int64_t lo_r11 = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(r11) - static_cast<std::uint64_t>(hi_c));
    const std::int64_t r10 = hi_c / rsi;
    const std::int64_t r9 = hi_c % rsi;
    const std::int64_t r8 = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(lo_r11) * 0x186a0ULL) / rsi;
    const std::int64_t rem_div = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(r9) * 0x186a0ULL) / rsi;
    const std::uint64_t q_scaled = static_cast<std::uint64_t>(r10) * 0x186a0ULL;
    return static_cast<std::int64_t>(
        static_cast<std::uint64_t>(rem_div) + static_cast<std::uint64_t>(r8) + q_scaled);
}

struct FakeGoodsMap {
    alignas(16) unsigned char raw[0x50]{};
    std::vector<std::int64_t> backing;

    void init_empty(std::int32_t keep_zero = 0) {
        std::memset(raw, 0, sizeof(raw));
        backing.clear();
        store_pod<std::int32_t>(raw + 0x48, keep_zero);
    }

    void init_alloc(std::int32_t len, std::int32_t keep_zero = 0) {
        std::memset(raw, 0, sizeof(raw));
        backing.assign(static_cast<std::size_t>(len), 0LL);
        store_pod<std::int64_t*>(raw + 0x08, backing.data());
        store_pod<std::int32_t>(raw + 0x10, len);
        store_pod<std::int32_t>(raw + 0x14, len);
        store_pod<std::int32_t>(raw + 0x48, keep_zero);
    }

    void set_entry(std::int32_t idx, std::int64_t val) {
        assert(idx >= 0 && idx < static_cast<std::int32_t>(backing.size()));
        backing[static_cast<std::size_t>(idx)] = val;
        const std::size_t off = (idx < 64) ? 0x20u : 0x28u;
        const std::uint64_t w = load_pod<std::uint64_t>(raw + off);
        store_pod<std::uint64_t>(raw + off, w | (1ULL << (idx & 63)));
    }
};

struct FakeGood {
    alignas(8) unsigned char raw[0x50]{};

    void init(std::int32_t idx, std::int16_t base_price) {
        std::memset(raw, 0, sizeof(raw));
        store_pod<std::int32_t>(raw + 0x10, idx);
        store_pod<std::int16_t>(raw + 0x44, base_price);
    }
};

struct FakeNeedEntry {
    alignas(8) unsigned char raw[0x28]{};

    void init(std::int64_t max_frac, std::int64_t min_frac,
              std::int64_t weight, const unsigned char* good_ptr) {
        std::memset(raw, 0, sizeof(raw));
        store_pod<std::int64_t>(raw + 0x08, max_frac);
        store_pod<std::int64_t>(raw + 0x10, min_frac);
        store_pod<std::int64_t>(raw + 0x18, weight);
        store_pod<const unsigned char*>(raw + 0x20, good_ptr);
    }
};

struct FakeNeed {
    alignas(8) unsigned char raw[0x58]{};
    std::vector<FakeNeedEntry> entries;

    void finalize() {
        std::memset(raw, 0, sizeof(raw));
        store_pod<const unsigned char*>(
            raw + 0x40,
            entries.empty() ? nullptr : reinterpret_cast<const unsigned char*>(entries.data()));
        store_pod<std::int32_t>(raw + 0x4c, static_cast<std::int32_t>(entries.size()));
    }
};

struct FakeGoodsMgr {
    alignas(16) unsigned char raw[0xf20]{};
    std::vector<const unsigned char*> ptrs;

    void init(const std::vector<FakeGood>& goods, std::int32_t lock_flag = 0) {
        std::memset(raw, 0, sizeof(raw));
        ptrs.clear();
        for (const auto& g : goods) {
            ptrs.push_back(g.raw);
        }
        store_pod<const unsigned char* const*>(raw + 0x80, ptrs.empty() ? nullptr : ptrs.data());
        store_pod<std::int32_t>(raw + 0x8c, static_cast<std::int32_t>(ptrs.size()));
        store_pod<std::int32_t>(raw + 0xf08, lock_flag);
    }
};

// Naive vanilla oracle reproducing 0x10434d0 + 0x148b030 + 0x148acc0 + 0x1043290 literally.
std::int64_t oracle_read_map(const FakeGoodsMap& m, std::int32_t idx, std::int32_t goods_count) {
    if (idx < 0 || idx >= goods_count) return 0;
    const std::size_t off = (idx < 64) ? 0x20u : 0x28u;
    const std::uint64_t w = load_pod<std::uint64_t>(m.raw + off);
    if (((w >> (idx & 63)) & 1ULL) == 0ULL) return 0;
    return m.backing[static_cast<std::size_t>(idx)];
}

std::int64_t oracle_1043290(const unsigned char* sub_good,
                            const FakeGoodsMap& state_s,
                            const FakeGoodsMap& map,
                            std::int32_t goods_count,
                            std::int64_t global_div) {
    const std::int32_t g = load_pod<std::int32_t>(sub_good + 0x10);
    const std::int64_t map_v = oracle_read_map(map, g, goods_count);
    const std::int64_t state_v = oracle_read_map(state_s, g, goods_count);
    const std::int64_t term = asm_fixed_div(state_v, global_div);
    const std::int64_t diff = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(map_v) - static_cast<std::uint64_t>(term));
    const std::int16_t bp = load_pod<std::int16_t>(sub_good + 0x44);
    const std::int64_t scale = (bp > 0) ? (static_cast<std::int64_t>(bp) * 100000LL) : 100000LL;
    const std::int64_t prod = asm_fixed_mul(diff, scale);
    return (prod > 0) ? prod : 0LL;
}

NeedDeltaOut oracle_10434d0(const unsigned char* good,
                            const FakeNeed& need,
                            const FakeGoodsMap& delta,
                            const FakeGoodsMap& orig,
                            const FakeGoodsMap& state_s,
                            std::int32_t goods_count,
                            std::int64_t global_div) {
    // Vanilla step 1: copy orig into merged, then run 0x148b030(merged, delta)
    FakeGoodsMap merged;
    const std::int32_t keep_zero = load_pod<std::int32_t>(orig.raw + 0x48);
    merged.init_alloc(goods_count > 0 ? goods_count : 1, keep_zero);
    for (std::int32_t g = 0; g < goods_count; ++g) {
        const std::size_t off = (g < 64) ? 0x20u : 0x28u;
        const std::uint64_t w = load_pod<std::uint64_t>(orig.raw + off);
        if (((w >> (g & 63)) & 1ULL) != 0ULL) {
            merged.set_entry(g, orig.backing[static_cast<std::size_t>(g)]);
        }
    }
    for (std::int32_t g = 0; g < kMaxGoodsBitsetBits; ++g) {
        const std::size_t off = (g < 64) ? 0x20u : 0x28u;
        const std::uint64_t dw = load_pod<std::uint64_t>(delta.raw + off);
        if (((dw >> (g & 63)) & 1ULL) == 0ULL) continue;
        const std::int64_t dv = delta.backing[static_cast<std::size_t>(g)];
        if (dv == 0 || g >= goods_count) continue; // 0x148acc0 checks r8!=0 and valid_good_idx
        const std::int64_t cur = oracle_read_map(merged, g, goods_count);
        const std::int64_t nxt = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(cur) + static_cast<std::uint64_t>(dv));
        if (keep_zero == 0 && nxt == 0) {
            const std::uint64_t mw = load_pod<std::uint64_t>(merged.raw + off);
            store_pod<std::uint64_t>(merged.raw + off, mw & ~(1ULL << (g & 63)));
            merged.backing[static_cast<std::size_t>(g)] = 0;
        } else {
            merged.set_entry(g, nxt);
        }
    }

    NeedDeltaOut out{};
    const std::size_t n = need.entries.size();
    std::vector<std::int64_t> ow(n, 0);
    std::vector<std::int64_t> nw(n, 0);
    for (std::size_t j = 0; j < n; ++j) {
        const auto* sg = load_pod<const unsigned char*>(need.entries[j].raw + 0x20);
        ow[j] = oracle_1043290(sg, state_s, orig, goods_count, global_div);
        nw[j] = oracle_1043290(sg, state_s, merged, goods_count, global_div);
        out.sum_orig_raw = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(out.sum_orig_raw) + static_cast<std::uint64_t>(ow[j]));
        out.sum_new_raw = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(out.sum_new_raw) + static_cast<std::uint64_t>(nw[j]));
    }
    if (out.sum_orig_raw <= 0 || out.sum_new_raw <= 0 || n == 0) {
        return out;
    }
    for (std::size_t j = 0; j < n; ++j) {
        const std::int64_t max_f = load_pod<std::int64_t>(need.entries[j].raw + 0x08);
        const std::int64_t min_f = load_pod<std::int64_t>(need.entries[j].raw + 0x10);
        const std::int64_t wt = load_pod<std::int64_t>(need.entries[j].raw + 0x18);
        const auto* eg = load_pod<const unsigned char*>(need.entries[j].raw + 0x20);
        const std::int64_t lo = asm_fixed_mul(wt, min_f);
        const std::int64_t hi = asm_fixed_mul(wt, max_f);

        std::int64_t oc = asm_fixed_mul(asm_fixed_div(ow[j], out.sum_orig_raw), wt);
        if (oc < lo) oc = lo;
        else if (oc > hi) oc = hi;

        std::int64_t nc = asm_fixed_mul(asm_fixed_div(nw[j], out.sum_new_raw), wt);
        if (nc < lo) nc = lo;
        else if (nc > hi) nc = hi;

        out.sum_orig_clamped = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(out.sum_orig_clamped) + static_cast<std::uint64_t>(oc));
        out.sum_new_clamped = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(out.sum_new_clamped) + static_cast<std::uint64_t>(nc));
        if (eg == good) {
            out.target_orig_clamped = static_cast<std::int64_t>(
                static_cast<std::uint64_t>(out.target_orig_clamped) + static_cast<std::uint64_t>(oc));
            out.target_new_clamped = static_cast<std::int64_t>(
                static_cast<std::uint64_t>(out.target_new_clamped) + static_cast<std::uint64_t>(nc));
        }
    }
    return out;
}

void assert_out_eq(const NeedDeltaOut& a, const NeedDeltaOut& b) {
    assert(a.target_orig_clamped == b.target_orig_clamped);
    assert(a.target_new_clamped == b.target_new_clamped);
    assert(a.sum_orig_clamped == b.sum_orig_clamped);
    assert(a.sum_new_clamped == b.sum_new_clamped);
    assert(a.sum_orig_raw == b.sum_orig_raw);
    assert(a.sum_new_raw == b.sum_new_raw);
}

void test_fixed_math() {
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    const std::vector<std::int64_t> edges = {
        0, 1, -1, 2, -2, 99999, -99999, 100000, -100000, 100001, -100001,
        0xb504f332LL, 0xb504f333LL, 0xb504f334LL, 0xb504f335LL,
        -0xb504f332LL, -0xb504f333LL, -0xb504f334LL, -0xb504f335LL,
        0x2540be3ffLL, 0x2540be400LL, 0x2540be401LL,
        -0x2540be3ffLL, -0x2540be400LL, -0x2540be401LL,
        0x53e2d6238da2LL, 0x53e2d6238da3LL, 0x53e2d6238da4LL,
        -0x53e2d6238da2LL, -0x53e2d6238da3LL, -0x53e2d6238da4LL,
        kMax, kMax - 1, kMin, kMin + 1, kMin + 100000
    };

    for (std::int64_t a : edges) {
        for (std::int64_t b : edges) {
            const std::int64_t m_got = fixed_mul_100k(a, b);
            const std::int64_t m_exp = asm_fixed_mul(a, b);
            assert(m_got == m_exp);

            // Avoid literal INT64_MIN / -1 when |num| <= kDivSafeBias (impossible here since kMin > bias),
            // and avoid Branch 2/3 UB traps if any: verify fixed_div_100k matches asm_fixed_div everywhere!
            const std::int64_t d_got = fixed_div_100k(a, b);
            const std::int64_t d_exp = asm_fixed_div(a, b);
            assert(d_got == d_exp);
        }
    }

    for (int p = -32768; p <= 32767; ++p) {
        const auto base_price = static_cast<std::int16_t>(p);
        const auto scale = (p > 0 ? p : 1) * 100000LL;
        for (std::int64_t diff : edges) {
            assert(price_product(diff, base_price) == asm_fixed_mul(diff, scale));
#ifdef V3_PROFILE
            assert(price_product<true>(diff, base_price) == asm_fixed_mul(diff, scale));
#endif
        }
    }

    std::mt19937_64 rng(0xB7DEC0DEULL);
    for (int i = 0; i < 200000; ++i) {
        std::int64_t a = 0;
        std::int64_t b = 0;
        switch (i & 7) {
            case 0: // small typical values
                a = static_cast<std::int64_t>(rng() % 2000000000ULL) - 1000000000LL;
                b = static_cast<std::int64_t>(rng() % 2000000000ULL) - 1000000000LL;
                break;
            case 1: // around mul overflow boundary
                a = 0xb504f333LL + static_cast<std::int64_t>(rng() % 1000000ULL) - 500000LL;
                b = -0xb504f333LL + static_cast<std::int64_t>(rng() % 1000000ULL) - 500000LL;
                break;
            case 2: // around div safe bias boundary with small den
                a = 0x53e2d6238da3LL + static_cast<std::int64_t>(rng() % 2000000ULL) - 1000000LL;
                b = static_cast<std::int64_t>(rng() % 500000000ULL) - 250000000LL;
                break;
            case 3: // around div safe bias boundary with large den >= 10^10
                a = -0x53e2d6238da3LL - static_cast<std::int64_t>(rng() % 1000000000000ULL);
                b = 0x2540be400LL + static_cast<std::int64_t>(rng() % 1000000000000ULL);
                if (rng() & 1) b = -b;
                break;
            default: // full 64-bit random
                a = static_cast<std::int64_t>(rng());
                b = static_cast<std::int64_t>(rng());
                break;
        }
        assert(fixed_mul_100k(a, b) == asm_fixed_mul(a, b));
        assert(asm_fixed_mul(a, kFixedScale) == a);
        assert(fixed_div_100k(a, b) == asm_fixed_div(a, b));
        const auto price = static_cast<std::int16_t>(b);
        assert(price_product(a, price) == asm_fixed_mul(a, (price > 0 ? price : 1) * 100000LL));
#ifdef V3_PROFILE
        assert(price_product<true>(a, price) == asm_fixed_mul(a, (price > 0 ? price : 1) * 100000LL));
#endif
    }
}

void test_10434d0_exact_and_edges() {
    std::vector<FakeGood> goods(128);
    for (int i = 0; i < 128; ++i) {
        goods[static_cast<std::size_t>(i)].init(i, static_cast<std::int16_t>((i % 7 == 0) ? 0 : (10 + i)));
    }
    FakeGood invalid_neg;
    invalid_neg.init(-1, 20);
    FakeGood invalid_hi;
    invalid_hi.init(128, 30);

    FakeGoodsMgr mgr;
    mgr.init(goods);
    ScratchBuf scratch{};

    // Case 1: N == 0
    {
        FakeNeed need;
        need.finalize();
        FakeGoodsMap delta, orig, state_s;
        delta.init_empty();
        orig.init_empty();
        state_s.init_empty();
        NeedDeltaOut got{};
        got.sum_orig_raw = 777;
        assert(eval_10434d0_fast(&got, goods[0].raw, need.raw, delta.raw, orig.raw,
                                 state_s.raw, mgr.raw, 500000LL, &scratch));
        NeedDeltaOut exp = oracle_10434d0(goods[0].raw, need, delta, orig, state_s, 128, 500000LL);
        assert_out_eq(got, exp);
    }

    // Case 2: high bit indices (63, 64, 127), lo > hi clamp order, invalid goods, zero-clear, keep_zero
    for (std::int32_t keep_zero : {0, 1}) {
        for (std::int64_t gdiv : {0LL, 100000LL, 250000LL, 15000000000LL, -200000LL}) {
            FakeNeed need;
            need.entries.resize(6);
            need.entries[0].init(80000, 10000, 100000, goods[63].raw);
            need.entries[1].init(50000, 90000, 200000, goods[64].raw); // lo > hi intentionally!
            need.entries[2].init(100000, 0, 150000, goods[127].raw);
            need.entries[3].init(100000, 0, 100000, invalid_neg.raw);
            need.entries[4].init(100000, 0, 100000, invalid_hi.raw);
            need.entries[5].init(100000, 5000, 120000, goods[63].raw); // duplicate target good
            need.finalize();

            FakeGoodsMap orig, state_s, delta;
            orig.init_alloc(128, keep_zero);
            state_s.init_alloc(128, 0);
            delta.init_alloc(128, 0);

            orig.set_entry(63, 500000);
            orig.set_entry(64, 300000);
            state_s.set_entry(63, 100000);
            state_s.set_entry(127, 50000);

            delta.set_entry(63, -500000); // clears to 0
            delta.set_entry(127, 700000); // newly added (!orig.has_bit)

            NeedDeltaOut got{};
            assert(eval_10434d0_fast(&got, goods[63].raw, need.raw, delta.raw, orig.raw,
                                     state_s.raw, mgr.raw, gdiv, &scratch));
            NeedDeltaOut exp = oracle_10434d0(goods[63].raw, need, delta, orig, state_s, 128, gdiv);
            assert_out_eq(got, exp);
#ifdef V3_PROFILE
            assert(eval_10434d0_fast<true>(&got, goods[63].raw, need.raw, delta.raw, orig.raw,
                                           state_s.raw, mgr.raw, gdiv, &scratch));
            assert_out_eq(got, exp);
#endif
        }
    }

    // Case 3: N = 80 (> kStackScratchCap = 64) exercising TLS scratch buffer + cancelling deltas
    {
        FakeNeed need;
        need.entries.resize(80);
        for (int j = 0; j < 80; ++j) {
            need.entries[static_cast<std::size_t>(j)].init(
                90000, 5000, 100000 + j * 1000, goods[static_cast<std::size_t>(j)].raw);
        }
        need.finalize();

        FakeGoodsMap orig, state_s, delta;
        orig.init_alloc(128);
        state_s.init_alloc(128);
        delta.init_alloc(128);
        for (int j = 0; j < 80; ++j) {
            orig.set_entry(j, 1000000 + j * 10000);
        }
        // Same base_price for goods 1 and 1? Different base_price -> test both same_sum and diff_sum
        delta.set_entry(1, 200000);
        delta.set_entry(2, -100000);

        NeedDeltaOut got{};
        assert(eval_10434d0_fast(&got, goods[1].raw, need.raw, delta.raw, orig.raw,
                                 state_s.raw, mgr.raw, 400000LL, &scratch));
        NeedDeltaOut exp = oracle_10434d0(goods[1].raw, need, delta, orig, state_s, 128, 400000LL);
        assert_out_eq(got, exp);

        // Without tls_scratch, N=80 must cleanly fallback!
        assert(!eval_10434d0_fast(&got, goods[1].raw, need.raw, delta.raw, orig.raw,
                                  state_s.raw, mgr.raw, 400000LL, nullptr));
    }

    // Case 4: 5,000 randomized fuzzing trials (popcnt 0, 1, 2..15, empty maps, negative/overflow values)
    std::mt19937_64 rng(0x10434D0ULL);
    for (int trial = 0; trial < 5000; ++trial) {
        const std::int32_t gcount = 16 + static_cast<std::int32_t>(rng() % 113); // 16..128
        std::vector<FakeGood> trial_goods(static_cast<std::size_t>(gcount));
        for (std::int32_t i = 0; i < gcount; ++i) {
            std::int16_t bp = static_cast<std::int16_t>(rng() % 120) - 5;
            trial_goods[static_cast<std::size_t>(i)].init(i, bp);
        }
        FakeGoodsMgr tmgr;
        tmgr.init(trial_goods);

        const int n = 1 + static_cast<int>(rng() % 14);
        FakeNeed need;
        need.entries.resize(static_cast<std::size_t>(n));
        for (int j = 0; j < n; ++j) {
            const std::int32_t gi = static_cast<std::int32_t>(rng() % static_cast<std::uint64_t>(gcount));
            const std::int64_t min_f = static_cast<std::int64_t>(rng() % 60000);
            const std::int64_t max_f = static_cast<std::int64_t>(rng() % 150000);
            const std::int64_t wt = static_cast<std::int64_t>(rng() % 5000000) + 10000;
            need.entries[static_cast<std::size_t>(j)].init(
                max_f, min_f, wt, trial_goods[static_cast<std::size_t>(gi)].raw);
        }
        need.finalize();

        FakeGoodsMap orig, state_s, delta;
        const std::int32_t kz = static_cast<std::int32_t>(rng() & 1);
        if ((rng() & 7) == 0) {
            orig.init_empty(kz);
        } else {
            orig.init_alloc(gcount, kz);
            const int k = static_cast<int>(rng() % 12);
            for (int c = 0; c < k; ++c) {
                const std::int32_t gi = static_cast<std::int32_t>(rng() % static_cast<std::uint64_t>(gcount));
                const std::int64_t v = static_cast<std::int64_t>(rng() % 2000000000ULL) - 300000000LL;
                orig.set_entry(gi, v);
            }
        }
        if ((rng() & 3) == 0) {
            state_s.init_empty();
        } else {
            state_s.init_alloc(gcount);
            const int k = static_cast<int>(rng() % 8);
            for (int c = 0; c < k; ++c) {
                const std::int32_t gi = static_cast<std::int32_t>(rng() % static_cast<std::uint64_t>(gcount));
                const std::int64_t v = static_cast<std::int64_t>(rng() % 1000000000ULL) - 100000000LL;
                state_s.set_entry(gi, v);
            }
        }

        const int delta_mode = trial % 4;
        if (delta_mode == 0) {
            delta.init_empty(); // popcnt == 0
        } else if (delta_mode == 1) {
            delta.init_alloc(gcount); // popcnt == 1
            const std::int32_t gi = static_cast<std::int32_t>(rng() % static_cast<std::uint64_t>(gcount));
            delta.set_entry(gi, static_cast<std::int64_t>(rng() % 10000000ULL) - 5000000LL);
        } else {
            delta.init_alloc(gcount); // popcnt == 2..10
            const int k = 2 + static_cast<int>(rng() % 9);
            for (int c = 0; c < k; ++c) {
                const std::int32_t gi = static_cast<std::int32_t>(rng() % static_cast<std::uint64_t>(gcount));
                delta.set_entry(gi, static_cast<std::int64_t>(rng() % 10000000ULL) - 5000000LL);
            }
        }

        const std::int64_t gdiv = ((rng() & 31) == 0)
            ? 0LL
            : (100000LL + static_cast<std::int64_t>(rng() % 2000000ULL));
        const auto* target = load_pod<const unsigned char*>(
            need.entries[static_cast<std::size_t>(rng() % static_cast<std::uint64_t>(n))].raw + 0x20);

        NeedDeltaOut got{};
        assert(eval_10434d0_fast(&got, target, need.raw, delta.raw, orig.raw,
                                 state_s.raw, tmgr.raw, gdiv, &scratch));
        NeedDeltaOut exp = oracle_10434d0(target, need, delta, orig, state_s, gcount, gdiv);
        assert_out_eq(got, exp);
#ifdef V3_PROFILE
        assert(eval_10434d0_fast<true>(&got, target, need.raw, delta.raw, orig.raw,
                                       state_s.raw, tmgr.raw, gdiv, &scratch));
        assert_out_eq(got, exp);
#endif
    }
}

#ifdef V3_PROFILE
void test_incremental_weights() {
    std::vector<FakeGood> goods(4);
    FakeGoodsMap orig, state, delta;
    orig.init_alloc(4);
    state.init_alloc(4);
    delta.init_alloc(4);
    FakeNeed need;
    need.entries.resize(4);
    for (int i = 0; i < 4; ++i) {
        goods[i].init(i, 1);
        orig.set_entry(i, 100000);
        need.entries[i].init(100000, 0, 100000, goods[i == 3 ? 2 : i].raw);
    }
    FakeGoodsMgr mgr;
    mgr.init(goods);
    ScratchBuf scratch{};
    std::int64_t divisor = 100000;
    const auto check = [&](int target = 2) {
        need.finalize();
        NeedDeltaOut out{};
        const auto* good = goods[target].raw;
        assert(eval_10434d0_fast<true>(&out, good, need.raw, delta.raw, orig.raw, state.raw,
                                      mgr.raw, divisor, &scratch));
        assert_out_eq(out, oracle_10434d0(good, need, delta, orig, state, 4, divisor));
        return out;
    };
    const auto both = check();
    assert(scratch.incremental[0] == 1 && scratch.incremental[1] == 0);
    FakeGood alias;
    alias.init(2, 1);
    need.entries[3].init(100000, 0, 100000, alias.raw);
    assert(check().target_orig_clamped * 2 == both.target_orig_clamped);
    assert(scratch.incremental[1] == 4 && scratch.incremental[2] == 4);
    delta.set_entry(1, 10000);
    check();
    assert(scratch.incremental[1] == 7 && scratch.incremental[2] == 4 && scratch.incremental[3] == 1);
    need.entries[2].init(30000, 30000, 100000, goods[2].raw);
    check();
    assert(scratch.incremental[1] == 11 && scratch.incremental[2] == 7);
    std::swap(need.entries[0], need.entries[1]);
    check(1);
    assert(scratch.incremental[1] == 13 && scratch.incremental[2] == 9);
    assert(scratch.sparse[3] == 2);
    ++v3::session_reset::g_session_gen;
    check();
    assert(scratch.incremental[1] == 13 && scratch.incremental[2] == 9);
    orig.set_entry(0, std::numeric_limits<std::int64_t>::max());
    assert(check().sum_orig_raw < 0);
    orig.set_entry(0, 100000);
    assert(check().sum_orig_raw == 400000);
    need.entries[3].init(0, 0, 0, nullptr);
    NeedDeltaOut invalid{};
    assert(!eval_10434d0_fast<true>(&invalid, goods[0].raw, need.raw, delta.raw, orig.raw, state.raw,
                                   mgr.raw, divisor, &scratch));
    assert(scratch.history.count == 0);
    need.entries[3] = need.entries[1];
    need.entries.resize(NeedHistory::capacity, need.entries[3]);
    check();
    assert(scratch.history.count == NeedHistory::capacity);
    need.entries.push_back(need.entries[0]);
    check();
    assert(scratch.history.count == 0 && scratch.incremental[4] == 1);
    need.entries.pop_back();

    std::mt19937_64 rng(0x10434d0);
    for (int i = 0; i < 2000; ++i) {
        const auto g = static_cast<int>(rng() % 4);
        const auto j = rng() % need.entries.size();
        const auto value = static_cast<std::int64_t>(rng());
        switch (i % 10) {
            case 0: orig.set_entry(g, value); break;
            case 1: state.set_entry(g, value); break;
            case 2: delta.set_entry(g, value); break;
            case 3: divisor = (rng() & 1) ? value : 0; break;
            case 4: goods[g].init(g, static_cast<std::int16_t>(value)); break;
            case 5: need.entries[j].init(100000, value, 200000, goods[g].raw); break;
            case 6: std::swap(need.entries[j], need.entries[g]); break;
            case 7: need.entries[j] = need.entries[g]; break;
            case 8: ++v3::session_reset::g_session_gen; break;
            default: break;
        }
        check(g);
    }
}

void test_sparse_weights() {
    std::vector<FakeGood> goods(3);
    for (int i = 0; i < 3; ++i) goods[i].init(i, 1);
    FakeGoodsMgr mgr;
    mgr.init(goods);
    FakeGoodsMap orig, state;
    orig.init_alloc(3);
    state.init_empty();
    for (int i = 0; i < 3; ++i) orig.set_entry(i, 100000);
    for (int n : {3, 64, 65, 1024}) {
        FakeNeed need;
        need.entries.resize(n);
        need.entries[0].init(-10000, -10000, 100000, goods[0].raw);
        for (int i = 1; i < n; ++i)
            need.entries[i].init(100000, 0, 100000, goods[i == n - 1 ? 1 : 2].raw);
        need.finalize();
        for (int changes : {0, 1, 2, 3}) {
            FakeGoodsMap delta;
            delta.init_alloc(3);
            if (changes >= 1) delta.set_entry(0, 50000);
            if (changes >= 2) delta.set_entry(1, -50000);
            if (changes == 3) delta.set_entry(2, -100000);
            ScratchBuf scratch{};
            for (auto& row : scratch.new_w) row = -1;
            NeedDeltaOut out{};
            assert(eval_10434d0_fast<true>(&out, goods[2].raw, need.raw, delta.raw, orig.raw,
                                           state.raw, mgr.raw, 100000, &scratch));
            assert_out_eq(out, oracle_10434d0(goods[2].raw, need, delta, orig, state, 3, 100000));
            assert(scratch.sparse[changes < 2 ? changes : 2] == 1 && scratch.sparse[3] == 1);
            if (changes == 1 && n == 3) assert(out.target_orig_clamped != out.target_new_clamped);
            if (changes == 2) assert(out.sum_orig_raw == out.sum_new_raw);
            if (n > 64) {
                const int start = changes < 2 ? n : changes == 2 ? n - 1 : 1;
                for (int j = 0; j < n; ++j) assert((scratch.new_w[j] == -1) == (j < start));
            }
        }
        if (n == 3) {
            // The old total wraps negative. A single changed row restores a positive total.
            FakeGoodsMap delta;
            delta.init_alloc(3);
            delta.set_entry(0, -300000);
            const auto max = std::numeric_limits<std::int64_t>::max();
            orig.set_entry(0, max);
            NeedDeltaOut out{};
            assert(eval_10434d0_fast<true>(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                                           state.raw, mgr.raw, 100000, nullptr));
            assert_out_eq(out, oracle_10434d0(goods[0].raw, need, delta, orig, state, 3, 100000));
            assert(out.sum_orig_raw < 0 && out.sum_new_raw == max - 100000);
            orig.set_entry(0, 100000);
        }
    }
}
#endif

void test_10434d0_fallbacks() {
    std::vector<FakeGood> goods(16);
    for (int i = 0; i < 16; ++i) goods[static_cast<std::size_t>(i)].init(i, 20);
    FakeGoodsMgr mgr;
    mgr.init(goods);

    FakeNeed need;
    need.entries.resize(1);
    need.entries[0].init(100000, 0, 100000, goods[0].raw);
    need.finalize();

    FakeGoodsMap orig, state_s, delta;
    orig.init_alloc(16);
    state_s.init_empty();
    delta.init_alloc(16);
    delta.set_entry(0, 100000);
    NeedDeltaOut out{};
    ScratchBuf scratch{};

    // Non-empty breakdown vector on delta_map -> fallback
    store_pod<std::int32_t>(delta.raw + 0x3c, 1);
    assert(!eval_10434d0_fast(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                              state_s.raw, mgr.raw, 100000LL, &scratch));
    store_pod<std::int32_t>(delta.raw + 0x3c, 0);

    // mgr lock flag != 0 -> fallback
    store_pod<std::int32_t>(mgr.raw + 0xf08, 1);
    assert(!eval_10434d0_fast(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                              state_s.raw, mgr.raw, 100000LL, &scratch));
    store_pod<std::int32_t>(mgr.raw + 0xf08, 0);

    // goods_count > 128 -> fallback
    store_pod<std::int32_t>(mgr.raw + 0x8c, 129);
    assert(!eval_10434d0_fast(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                              state_s.raw, mgr.raw, 100000LL, &scratch));
    store_pod<std::int32_t>(mgr.raw + 0x8c, 16);

    // Corrupted bitset exceeding arr_len -> fallback
    store_pod<std::int32_t>(delta.raw + 0x14, 0);
    assert(!eval_10434d0_fast(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                              state_s.raw, mgr.raw, 100000LL, &scratch));
    store_pod<std::int32_t>(delta.raw + 0x14, 16);

    // Null sub_good pointer -> fallback
    store_pod<const unsigned char*>(need.entries[0].raw + 0x20, nullptr);
#ifdef V3_PROFILE
    assert(!eval_10434d0_fast<true>(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                                    state_s.raw, mgr.raw, 100000LL, &scratch));
    for (auto count : scratch.sparse) assert(count == 0);
#endif
    assert(!eval_10434d0_fast(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                              state_s.raw, mgr.raw, 100000LL, &scratch));
    store_pod<const unsigned char*>(need.entries[0].raw + 0x20, goods[0].raw);

    // Negative count or > kTlsScratchCap -> fallback
    store_pod<std::int32_t>(need.raw + 0x4c, -1);
    assert(!eval_10434d0_fast(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                              state_s.raw, mgr.raw, 100000LL, &scratch));
    store_pod<std::int32_t>(need.raw + 0x4c, static_cast<std::int32_t>(kTlsScratchCap + 1));
    assert(!eval_10434d0_fast(&out, goods[0].raw, need.raw, delta.raw, orig.raw,
                              state_s.raw, mgr.raw, 100000LL, &scratch));
}

namespace fake_c89450 {

int g_calls_need = 0;
int g_calls_init = 0;
int g_calls_orders = 0;
int g_calls_fin = 0;
int g_calls_vt0 = 0;
std::uint8_t g_vt0_ret = 0;

const unsigned char* g_seen_good = nullptr;
unsigned char* g_seen_state = nullptr;
const unsigned char* g_seen_maps = nullptr;
const unsigned char* g_seen_orig = nullptr;
const unsigned char* g_seen_state_s = nullptr;
std::int64_t g_need_ret = 0;
std::int64_t g_seen_sell = 0;
std::int64_t g_seen_buy = 0;
std::int64_t g_init_f28 = 0;
std::int64_t g_init_f30 = 0;
std::int64_t g_seen_f28_at_fin = 0;
std::int64_t g_seen_f30_at_fin = 0;
std::int64_t g_fin_price = 0;

void reset() {
    g_calls_need = g_calls_init = g_calls_orders = g_calls_fin = g_calls_vt0 = 0;
    g_vt0_ret = 0;
    g_seen_good = nullptr;
    g_seen_state = nullptr;
    g_seen_maps = nullptr;
    g_seen_orig = nullptr;
    g_seen_state_s = nullptr;
    g_need_ret = g_seen_sell = g_seen_buy = 0;
    g_init_f28 = g_init_f30 = g_seen_f28_at_fin = g_seen_f30_at_fin = g_fin_price = 0;
}

std::uint8_t dummy_vt0(void*) {
    ++g_calls_vt0;
    return g_vt0_ret;
}

std::uint8_t custom_vt0(void*) {
    ++g_calls_vt0;
    return g_vt0_ret;
}

void calc_need_delta(std::int64_t* out, const unsigned char* good,
                     unsigned char* state_or_tc, const unsigned char* maps,
                     const unsigned char* orig_map, const unsigned char* state_s) {
    ++g_calls_need;
    g_seen_good = good;
    g_seen_state = state_or_tc;
    g_seen_maps = maps;
    g_seen_orig = orig_map;
    g_seen_state_s = state_s;
    *out = g_need_ret;
}

void* init_price_calc(unsigned char* buf, unsigned char* state_or_tc, const unsigned char* good) {
    ++g_calls_init;
    assert(state_or_tc == g_seen_state);
    assert(good == g_seen_good);
    std::memset(buf, 0, 0x70);
    store_pod<std::int64_t>(buf + 0x28u, g_init_f28);
    store_pod<std::int64_t>(buf + 0x30u, g_init_f30);
    return buf;
}

void apply_orders(unsigned char* buf, std::int64_t sell_delta, std::int64_t buy_delta) {
    ++g_calls_orders;
    (void)buf;
    g_seen_sell = sell_delta;
    g_seen_buy = buy_delta;
}

std::int64_t* finalize_price(unsigned char* buf, std::int64_t* out_price) {
    ++g_calls_fin;
    g_seen_f28_at_fin = load_pod<std::int64_t>(buf + 0x28u);
    g_seen_f30_at_fin = load_pod<std::int64_t>(buf + 0x30u);
    *out_price = g_fin_price;
    return out_price;
}

} // namespace fake_c89450

void test_c89450_fast() {
    std::vector<FakeGood> goods(70);
    for (int i = 0; i < 70; ++i) goods[static_cast<std::size_t>(i)].init(i, 30);
    FakeGoodsMgr mgr;
    mgr.init(goods);

    // 4 sub-maps inside maps_block (at offsets 0x00, 0x50, 0xa0, 0xf0)
    alignas(16) unsigned char maps_block[0x280]{};
    std::array<std::vector<std::int64_t>, 4> map_arrs;
    const std::size_t offsets[4] = {0x00u, 0x50u, 0xa0u, 0xf0u};
    for (int k = 0; k < 4; ++k) {
        map_arrs[static_cast<std::size_t>(k)].assign(70, 0LL);
        store_pod<std::int64_t*>(maps_block + offsets[k] + 0x08u,
                                 map_arrs[static_cast<std::size_t>(k)].data());
        store_pod<std::int32_t>(maps_block + offsets[k] + 0x10u, 70);
        store_pod<std::int32_t>(maps_block + offsets[k] + 0x14u, 70);
    }
    auto set_sub = [&](int k, std::int32_t g, std::int64_t v) {
        map_arrs[static_cast<std::size_t>(k)][static_cast<std::size_t>(g)] = v;
        const std::size_t boff = offsets[k] + ((g < 64) ? 0x20u : 0x28u);
        store_pod<std::uint64_t>(maps_block + boff,
                                 load_pod<std::uint64_t>(maps_block + boff) | (1ULL << (g & 63)));
    };
    set_sub(0, 66, 111000LL);   // sell
    set_sub(1, 66, 222000LL);   // buy
    set_sub(2, 66, -500000LL);  // c0 -> clamps f28 to 0
    set_sub(3, 66, 333000LL);   // f0 -> positive

    alignas(16) unsigned char state_block[0x1000]{};
    const void* dummy_vtbl[2] = {reinterpret_cast<const void*>(&fake_c89450::dummy_vt0), nullptr};
    const void* custom_vtbl[2] = {reinterpret_cast<const void*>(&fake_c89450::custom_vt0), nullptr};
    struct DummyObj { const void* const* vtbl; };
    DummyObj dummy_obj{dummy_vtbl};
    DummyObj custom_obj{custom_vtbl};

    NativeC89450 native{
        &fake_c89450::calc_need_delta,
        &fake_c89450::init_price_calc,
        &fake_c89450::apply_orders,
        &fake_c89450::finalize_price,
        reinterpret_cast<const void*>(&fake_c89450::dummy_vt0),
    };

    for (std::int64_t price : std::array<std::int64_t, 9>{
             std::numeric_limits<std::int64_t>::min(), -0xb504f334LL, -0xb504f333LL,
             -1, 0, 1, 0xb504f333LL, 0xb504f334LL, std::numeric_limits<std::int64_t>::max()}) {
        fake_c89450::reset();
        fake_c89450::g_fin_price = price;
        std::int64_t out = 0;
        bool skipped = false;
        assert(eval_c89450_fast(&out, goods[66].raw, state_block, maps_block,
                                mgr.raw, &dummy_obj, native, &skipped));
        assert(out == asm_fixed_mul(price, kFixedScale));
        assert(fake_c89450::g_calls_need == 1 && fake_c89450::g_calls_fin == 1);
#ifdef V3_PROFILE
        assert(skipped);
#else
        assert(!skipped);
#endif
    }

    // 1. Normal fast path (with good alias pointing to non-canonical copy -> resolves canonical_good!)
    {
        fake_c89450::reset();
        fake_c89450::g_need_ret = 444000LL;
        fake_c89450::g_init_f28 = 100000LL; // 100000 + (-500000) < 0 -> clamped to 0
        fake_c89450::g_init_f30 = 200000LL; // 200000 + 333000 = 533000
        fake_c89450::g_fin_price = 0x1000000000LL; // exercises overflow mul path with 100000

        FakeGood alias_good;
        alias_good.init(66, 30);
        std::int64_t out = -1;
        assert(eval_c89450_fast(&out, alias_good.raw, state_block, maps_block,
                                mgr.raw, &dummy_obj, native));
        assert(fake_c89450::g_calls_vt0 == 0); // skipped indirect call via dummy_vt0_addr match!
        assert(fake_c89450::g_calls_need == 1);
        assert(fake_c89450::g_calls_init == 1);
        assert(fake_c89450::g_calls_orders == 1);
        assert(fake_c89450::g_calls_fin == 1);
        assert(fake_c89450::g_seen_good == goods[66].raw); // canonical good!
        assert(fake_c89450::g_seen_orig == state_block + 0xce8u);
        assert(fake_c89450::g_seen_state_s == state_block + 0xd88u);
        assert(fake_c89450::g_seen_sell == 111000LL);
        assert(fake_c89450::g_seen_buy == 444000LL + 222000LL);
        assert(fake_c89450::g_seen_f28_at_fin == 0LL);
        assert(fake_c89450::g_seen_f30_at_fin == 533000LL);
        assert(out == asm_fixed_mul(0x1000000000LL, 100000LL));
    }

    // 2. Custom vtable returning 0 -> invokes vt[0] and succeeds
    {
        fake_c89450::reset();
        fake_c89450::g_vt0_ret = 0;
        fake_c89450::g_fin_price = -0x2000000000LL;
        std::int64_t out = 0;
        assert(eval_c89450_fast(&out, goods[66].raw, state_block, maps_block,
                                mgr.raw, &custom_obj, native));
        assert(fake_c89450::g_calls_vt0 == 1);
        assert(out == asm_fixed_mul(-0x2000000000LL, 100000LL));
    }

    // 3. Active breakdown map (vt[0] returns 1) -> clean fallback, zero native calls, *out untouched
    {
        fake_c89450::reset();
        fake_c89450::g_vt0_ret = 1;
        std::int64_t out = 987654321LL;
        assert(!eval_c89450_fast(&out, goods[66].raw, state_block, maps_block,
                                 mgr.raw, &custom_obj, native));
        assert(fake_c89450::g_calls_vt0 == 1);
        assert(fake_c89450::g_calls_need == 0);
        assert(out == 987654321LL);
    }

    // 4. Invalid good_idx (-1 or >= goods_count) -> sets *out = 0, zero native calls
    {
        fake_c89450::reset();
        FakeGood bad;
        bad.init(-1, 20);
        std::int64_t out = 555LL;
        bool skipped = false;
        assert(eval_c89450_fast(&out, bad.raw, state_block, maps_block,
                                mgr.raw, &dummy_obj, native, &skipped));
        assert(!skipped);
        assert(out == 0LL);
        assert(fake_c89450::g_calls_need == 0);

        bad.init(70, 20);
        out = 555LL;
        assert(eval_c89450_fast(&out, bad.raw, state_block, maps_block,
                                mgr.raw, &dummy_obj, native));
        assert(out == 0LL);
        assert(fake_c89450::g_calls_need == 0);
    }

    // 5. Corrupted maps sub-map length -> clean fallback before any native call
    {
        fake_c89450::reset();
        store_pod<std::int32_t>(maps_block + 0x50u + 0x14u, 10);
        std::int64_t out = 123LL;
        assert(!eval_c89450_fast(&out, goods[66].raw, state_block, maps_block,
                                 mgr.raw, &dummy_obj, native));
        assert(fake_c89450::g_calls_need == 0);
        assert(out == 123LL);
        store_pod<std::int32_t>(maps_block + 0x50u + 0x14u, 70);
    }

    fake_c89450::reset();
}

void test_gates_and_concurrency() {
    int dummy = 0;
    for (std::uint8_t role : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}}) {
        assert(gate_10434d0(role, kRet10434d0Site, &dummy, &dummy, &dummy, &dummy, &dummy, &dummy));
        assert(gate_c89450(role, kRetC89450Site, &dummy, &dummy, &dummy, &dummy));
    }
    assert(!gate_10434d0(3, kRet10434d0Site, &dummy, &dummy, &dummy, &dummy, &dummy, &dummy));
    assert(!gate_10434d0(255, kRet10434d0Site, &dummy, &dummy, &dummy, &dummy, &dummy, &dummy));
    assert(!gate_10434d0(0, 0x1043dfdu, &dummy, &dummy, &dummy, &dummy, &dummy, &dummy));
    assert(!gate_10434d0(0, 0x1044621u, &dummy, &dummy, &dummy, &dummy, &dummy, &dummy));
    assert(!gate_10434d0(0, kRet10434d0Site, nullptr, &dummy, &dummy, &dummy, &dummy, &dummy));

    assert(!gate_c89450(3, kRetC89450Site, &dummy, &dummy, &dummy, &dummy));
    assert(!gate_c89450(255, kRetC89450Site, &dummy, &dummy, &dummy, &dummy));
    assert(!gate_c89450(0, 0xc8c293u, &dummy, &dummy, &dummy, &dummy));
    assert(!gate_c89450(0, kRetC89450Site, &dummy, nullptr, &dummy, &dummy));

    // 8-thread concurrency test (shared read-only inputs, thread-private scratch)
    std::vector<FakeGood> goods(96);
    for (int i = 0; i < 96; ++i) goods[static_cast<std::size_t>(i)].init(i, static_cast<std::int16_t>(15 + i));
    FakeGoodsMgr mgr;
    mgr.init(goods);

    FakeNeed need;
    need.entries.resize(72); // > kStackScratchCap
    for (int j = 0; j < 72; ++j) {
        need.entries[static_cast<std::size_t>(j)].init(
            95000, 2000, 100000 + j * 500, goods[static_cast<std::size_t>(j)].raw);
    }
    need.finalize();

    FakeGoodsMap orig, state_s, delta;
    orig.init_alloc(96);
    state_s.init_alloc(96);
    delta.init_alloc(96);
    for (int j = 0; j < 72; ++j) {
        orig.set_entry(j, 500000 + j * 10000);
        if (j % 3 == 0) state_s.set_entry(j, 100000 + j * 1000);
    }
    delta.set_entry(5, 250000);
    delta.set_entry(68, -100000);

    const NeedDeltaOut expected = oracle_10434d0(goods[5].raw, need, delta, orig, state_s, 96, 300000LL);
    std::atomic<int> passed{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < 8; ++t) {
        workers.emplace_back([&]() {
            ScratchBuf local_scratch{};
            for (int iter = 0; iter < 5000; ++iter) {
                NeedDeltaOut got{};
                assert(eval_10434d0_fast(&got, goods[5].raw, need.raw, delta.raw, orig.raw,
                                         state_s.raw, mgr.raw, 300000LL, &local_scratch));
                assert_out_eq(got, expected);
            }
            passed.fetch_add(1, std::memory_order_relaxed);
        });
    }
    for (auto& th : workers) th.join();
    assert(passed.load() == 8);
}

} // namespace

int main() {
    test_fixed_math();
    test_10434d0_exact_and_edges();
#ifdef V3_PROFILE
    test_sparse_weights();
    test_incremental_weights();
#endif
    test_10434d0_fallbacks();
    test_c89450_fast();
    test_gates_and_concurrency();
    std::printf("market_delta_fast_test: ok\n");
    return 0;
}
