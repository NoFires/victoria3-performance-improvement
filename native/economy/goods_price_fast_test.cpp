#include "goods_price_fast.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

namespace gp = v3::goods_price_fast;
namespace md = v3::market_delta_fast;

namespace {

struct FakeGood {
    alignas(8) unsigned char raw[0x50]{};
    void init(std::int32_t idx, std::uint8_t category, std::int16_t base_price) {
        std::memset(raw, 0, sizeof(raw));
        gp::store_pod<std::int32_t>(raw + 0x10u, idx);
        gp::store_pod<std::uint8_t>(raw + 0x41u, category);
        gp::store_pod<std::int16_t>(raw + 0x44u, base_price);
    }
};

struct FakeGoodsMgr {
    alignas(16) unsigned char raw[0xf20]{};
    std::vector<const unsigned char*> ptrs;
    void init(const std::vector<FakeGood>& goods, std::int32_t lock_flag = 0) {
        std::memset(raw, 0, sizeof(raw));
        ptrs.clear();
        for (const auto& g : goods) ptrs.push_back(g.raw);
        gp::store_pod<const unsigned char* const*>(raw + 0x80u, ptrs.empty() ? nullptr : ptrs.data());
        gp::store_pod<std::int32_t>(raw + 0x8cu, static_cast<std::int32_t>(ptrs.size()));
        gp::store_pod<std::int32_t>(raw + 0xf08u, lock_flag);
    }
};

struct FakeBreakdown {
    alignas(8) unsigned char raw[gp::kBreakdownStride]{};
    void init(std::int16_t good_idx, std::int64_t v0, std::int64_t v1, std::int64_t v2) {
        std::memset(raw, 0, sizeof(raw));
        gp::store_pod<std::int16_t>(raw + 0x00u, good_idx);
        gp::store_pod<std::int64_t>(raw + 0x08u, v0);
        gp::store_pod<std::int64_t>(raw + 0x10u, v1);
        gp::store_pod<std::int64_t>(raw + 0x18u, v2);
    }
};

struct FakeMap {
    alignas(16) unsigned char raw[0x50]{};
    std::vector<std::int64_t> arr;
    std::vector<FakeBreakdown> bds;

    void init(std::int32_t len, std::int32_t keep_zero = 0) {
        std::memset(raw, 0, sizeof(raw));
        arr.assign(static_cast<std::size_t>(len), 0LL);
        gp::store_pod<std::int64_t*>(raw + 0x08u, arr.empty() ? nullptr : arr.data());
        gp::store_pod<std::int32_t>(raw + 0x10u, len);
        gp::store_pod<std::int32_t>(raw + 0x14u, len);
        gp::store_pod<std::int32_t>(raw + 0x48u, keep_zero);
    }

    void set(std::int32_t g, std::int64_t val) {
        arr[static_cast<std::size_t>(g)] = val;
        const std::size_t off = (g < 64) ? 0x20u : 0x28u;
        gp::store_pod<std::uint64_t>(
            raw + off, gp::load_pod<std::uint64_t>(raw + off) | (1ULL << (g & 63)));
    }

    void sync_bds() {
        gp::store_pod<const unsigned char*>(
            raw + 0x30u, bds.empty() ? nullptr : reinterpret_cast<const unsigned char*>(bds.data()));
        gp::store_pod<std::int32_t>(raw + 0x3cu, static_cast<std::int32_t>(bds.size()));
    }

    bool has(std::int32_t g) const {
        const std::size_t off = (g < 64) ? 0x20u : 0x28u;
        return ((gp::load_pod<std::uint64_t>(raw + off) >> (g & 63)) & 1ULL) != 0ULL;
    }
};

// Exact assembly model of 0x148a570 fixed_mul_100k(val, price_scale).
std::int64_t oracle_price_mul(std::int64_t v, std::int16_t bp) {
    const std::int64_t scale = (bp > 0) ? (static_cast<std::int64_t>(bp) * 100000LL) : 100000LL;
    return md::fixed_mul_100k(v, scale);
}

std::int64_t oracle_148a380(const FakeMap& m, const std::vector<FakeGood>& goods,
                            std::uint8_t filter_type) {
    std::uint64_t sum_v = 0;
    std::uint64_t sum_bd = 0;
    for (std::int32_t g = 0; g < static_cast<std::int32_t>(goods.size()); ++g) {
        if (!m.has(g)) continue;
        const std::uint8_t cat = gp::load_pod<std::uint8_t>(goods[g].raw + 0x41u);
        if (filter_type != 4u && cat != filter_type) continue;
        const std::int16_t bp = gp::load_pod<std::int16_t>(goods[g].raw + 0x44u);
        sum_v += static_cast<std::uint64_t>(oracle_price_mul(m.arr[g], bp));
        const std::int32_t pos = gp::find_breakdown_lower_bound(
            m.bds.empty() ? nullptr : reinterpret_cast<const unsigned char*>(m.bds.data()),
            static_cast<std::int32_t>(m.bds.size()), g);
        if (pos >= 0) {
            const unsigned char* e = m.bds[static_cast<std::size_t>(pos)].raw;
            const std::uint64_t bsum =
                static_cast<std::uint64_t>(gp::load_pod<std::int64_t>(e + 0x08u)) +
                static_cast<std::uint64_t>(gp::load_pod<std::int64_t>(e + 0x10u)) +
                static_cast<std::uint64_t>(gp::load_pod<std::int64_t>(e + 0x18u));
            sum_bd += static_cast<std::uint64_t>(
                oracle_price_mul(static_cast<std::int64_t>(bsum), bp));
        }
    }
    const std::int64_t sv = static_cast<std::int64_t>(sum_v);
    const std::int64_t sb = static_cast<std::int64_t>(sum_bd);
    if (sv <= 0 || sb <= 0) return 0;
    return md::fixed_div_100k(sb, sv);
}

void test_goods_add_sub() {
    std::vector<FakeGood> goods(128);
    for (int i = 0; i < 128; ++i) goods[i].init(i, static_cast<std::uint8_t>(i & 3), static_cast<std::int16_t>(10 + i));
    FakeGoodsMgr mgr;
    mgr.init(goods);

    // 1. Empty src fast exit (even with unallocated dst).
    {
        FakeMap dst, src;
        dst.init(0);
        src.init(0);
        assert(gp::apply_goods_map_fast<false>(dst.raw, src.raw, mgr.raw));
        assert(gp::apply_goods_map_fast<true>(dst.raw, src.raw, mgr.raw));
    }

    // 2. Normal add & sub across low/high 64-bit words (0, 63, 64, 127) + zero delta skipped.
    {
        FakeMap dst, src;
        dst.init(128);
        src.init(128);
        dst.set(0, 500);
        dst.set(63, 1000);
        dst.set(127, 250);
        src.set(0, 200);
        src.set(63, 0);      // zero delta -> must leave dst unchanged
        src.set(64, 700);    // new entry in upper word
        src.set(127, -100);
        assert(gp::apply_goods_map_fast<false>(dst.raw, src.raw, mgr.raw));
        assert(dst.has(0) && dst.arr[0] == 700);
        assert(dst.has(63) && dst.arr[63] == 1000);
        assert(dst.has(64) && dst.arr[64] == 700);
        assert(dst.has(127) && dst.arr[127] == 150);

        // 700 - 700 == 0 with keep_zero==0 must fall back with dst completely untouched!
        assert(!gp::apply_goods_map_fast<true>(dst.raw, src.raw, mgr.raw));
        assert(dst.arr[0] == 700 && dst.arr[63] == 1000 && dst.arr[64] == 700 && dst.arr[127] == 150);
    }

    // Re-test clean subtract without zero-clear, then exact zero-clear fallback (dst untouched!).
    {
        FakeMap dst, src;
        dst.init(128);
        src.init(128);
        dst.set(0, 500);
        dst.set(64, 900);
        dst.set(127, 300);
        src.set(0, 200);
        src.set(64, 400);
        src.set(127, 100);
        assert(gp::apply_goods_map_fast<true>(dst.raw, src.raw, mgr.raw));
        assert(dst.arr[0] == 300 && dst.arr[64] == 500 && dst.arr[127] == 200);

        // Zero-clear on bit 64 while bit 0 overlaps and bit 5 is new -> MUST return false & mutate NOTHING!
        src.set(5, 111);
        src.set(64, 500); // 500 - 500 == 0!
        assert(!gp::apply_goods_map_fast<true>(dst.raw, src.raw, mgr.raw));
        assert(dst.arr[0] == 300);   // untouched!
        assert(!dst.has(5));         // untouched!
        assert(dst.arr[64] == 500);  // untouched!
        assert(dst.arr[127] == 200); // untouched!

        // With keep_zero == 1, zero result stays set and succeeds!
        gp::store_pod<std::int32_t>(dst.raw + 0x48u, 1);
        assert(gp::apply_goods_map_fast<true>(dst.raw, src.raw, mgr.raw));
        assert(dst.has(64) && dst.arr[64] == 0);
        assert(dst.has(5) && dst.arr[5] == -111);
        assert(dst.arr[0] == 100 && dst.arr[127] == 100);
    }

    // 3. Fallback guards: aliasing, src breakdown != 0, lock != 0, goods_count > 128, unalloc dst, goods >= count.
    {
        FakeMap dst, src;
        dst.init(128);
        src.init(128);
        dst.set(1, 10);
        src.set(1, 5);
        assert(!gp::apply_goods_map_fast<false>(dst.raw, dst.raw, mgr.raw));

        FakeBreakdown bd;
        bd.init(1, 1, 2, 3);
        src.bds.push_back(bd);
        src.sync_bds();
        assert(!gp::apply_goods_map_fast<false>(dst.raw, src.raw, mgr.raw));
        src.bds.clear();
        src.sync_bds();

        gp::store_pod<std::int32_t>(mgr.raw + 0xf08u, 1);
        assert(!gp::apply_goods_map_fast<false>(dst.raw, src.raw, mgr.raw));
        gp::store_pod<std::int32_t>(mgr.raw + 0xf08u, 0);

        gp::store_pod<std::int32_t>(mgr.raw + 0x8cu, 129);
        assert(!gp::apply_goods_map_fast<false>(dst.raw, src.raw, mgr.raw));
        gp::store_pod<std::int32_t>(mgr.raw + 0x8cu, 128);

        FakeMap unalloc;
        unalloc.init(0);
        assert(!gp::apply_goods_map_fast<false>(unalloc.raw, src.raw, mgr.raw));

        // 128 boundary: goods_count == 64 ignores bit 65 while keeping src bounds check.
        gp::store_pod<std::int32_t>(mgr.raw + 0x8cu, 64);
        FakeMap dst64;
        dst64.init(64);
        FakeMap src_hi;
        src_hi.init(128);
        src_hi.set(65, 999);
        assert(gp::apply_goods_map_fast<false>(dst64.raw, src_hi.raw, mgr.raw));
        assert(!dst64.has(65));
        gp::store_pod<std::int32_t>(mgr.raw + 0x8cu, 128);
    }

    // 4. Random differential test against exact add/sub model (2000 trials).
    std::mt19937_64 rng(0x148B170ULL);
    for (int t = 0; t < 2000; ++t) {
        const std::int32_t gc = 1 + static_cast<std::int32_t>(rng() % 128);
        std::vector<FakeGood> gs(static_cast<std::size_t>(gc));
        for (std::int32_t i = 0; i < gc; ++i) gs[i].init(i, 0, 20);
        FakeGoodsMgr tmgr;
        tmgr.init(gs);
        FakeMap dst, src, ref;
        const std::int32_t kz = static_cast<std::int32_t>(rng() & 1);
        dst.init(gc, kz);
        src.init(gc, 0);
        ref.init(gc, kz);
        for (int k = 0; k < 12; ++k) {
            const std::int32_t g = static_cast<std::int32_t>(rng() % static_cast<std::uint64_t>(gc));
            const std::int64_t v = static_cast<std::int64_t>(rng() % 200ULL) - 100LL;
            dst.set(g, v);
            ref.set(g, v);
        }
        for (int k = 0; k < 8; ++k) {
            const std::int32_t g = static_cast<std::int32_t>(rng() % static_cast<std::uint64_t>(gc));
            const std::int64_t v = static_cast<std::int64_t>(rng() % 200ULL) - 100LL;
            src.set(g, v);
        }
        const bool sub = (rng() & 1) != 0;
        bool expect_fb = false;
        for (std::int32_t g = 0; g < gc; ++g) {
            if (!src.has(g) || src.arr[g] == 0) continue;
            const std::uint64_t ov = ref.has(g) ? static_cast<std::uint64_t>(ref.arr[g]) : 0ULL;
            const std::uint64_t nv = sub ? (ov - static_cast<std::uint64_t>(src.arr[g]))
                                         : (ov + static_cast<std::uint64_t>(src.arr[g]));
            if (!kz && nv == 0ULL && ref.has(g)) expect_fb = true;
        }
        const bool ok = sub ? gp::apply_goods_map_fast<true>(dst.raw, src.raw, tmgr.raw)
                            : gp::apply_goods_map_fast<false>(dst.raw, src.raw, tmgr.raw);
        assert(ok == !expect_fb);
        if (!ok) {
            // Confirm dst remained 100% untouched on fallback!
            for (std::int32_t g = 0; g < gc; ++g) {
                assert(dst.has(g) == ref.has(g) && dst.arr[g] == ref.arr[g]);
            }
        } else {
            for (std::int32_t g = 0; g < gc; ++g) {
                if (!src.has(g) || src.arr[g] == 0) {
                    assert(dst.has(g) == ref.has(g) && dst.arr[g] == ref.arr[g]);
                } else {
                    const std::uint64_t ov = ref.has(g) ? static_cast<std::uint64_t>(ref.arr[g]) : 0ULL;
                    const std::uint64_t nv = sub ? (ov - static_cast<std::uint64_t>(src.arr[g]))
                                                 : (ov + static_cast<std::uint64_t>(src.arr[g]));
                    assert(dst.has(g) && dst.arr[g] == static_cast<std::int64_t>(nv));
                }
            }
        }
    }
}

void test_prices_ratio_and_accum() {
    std::vector<FakeGood> goods(128);
    for (int i = 0; i < 128; ++i) {
        const std::int16_t bp = (i % 9 == 0) ? static_cast<std::int16_t>(-(i % 5))
                                             : static_cast<std::int16_t>(1 + (i * 17) % 32767);
        goods[i].init(i, static_cast<std::uint8_t>(i & 3), bp);
    }
    FakeGoodsMgr mgr;
    mgr.init(goods);

    // 1. Empty map -> 0.
    {
        FakeMap m;
        m.init(0);
        std::int64_t out = 999;
        assert(gp::eval_148a380_fast(m.raw, &out, 4, mgr.raw) && out == 0);
    }

    // 2. Normal sorted breakdown with filters 0..4 and high bits 63/64/127.
    {
        FakeMap m;
        m.init(128);
        m.set(0, 100000);
        m.set(3, 450000);
        m.set(63, 250000);
        m.set(64, 500000);
        m.set(127, 800000);
        FakeBreakdown bd;
        bd.init(0, 10000, 20000, 30000);
        m.bds.push_back(bd);
        bd.init(63, 50000, -10000, 5000);
        m.bds.push_back(bd);
        bd.init(64, 100000, 50000, 25000);
        m.bds.push_back(bd);
        bd.init(127, 0, 100000, 0);
        m.bds.push_back(bd);
        m.sync_bds();

        for (std::uint8_t filter = 0; filter <= 4; ++filter) {
            std::int64_t got = -1;
            assert(gp::eval_148a380_fast(m.raw, &got, filter, mgr.raw));
            assert(got == oracle_148a380(m, goods, filter));

            std::int64_t sum_v = 0, sum_bd = 0;
            gp::PriceAccumCtx ctx{&filter, &sum_v, m.raw, &sum_bd};
            for (std::int32_t g : {0, 3, 63, 64, 127}) {
                assert(gp::eval_148a570_fast(&ctx, g, mgr.raw));
            }
            const std::int64_t ratio = (sum_v > 0 && sum_bd > 0)
                ? md::fixed_div_100k(sum_bd, sum_v)
                : 0;
            assert(ratio == got);
        }

        // Unsorted breakdown -> eval_148a380_fast falls back with *out untouched!
        std::swap(m.bds[1], m.bds[2]);
        m.sync_bds();
        std::int64_t sentinel = 123456789LL;
        assert(!gp::eval_148a380_fast(m.raw, &sentinel, 4, mgr.raw));
        assert(sentinel == 123456789LL);
    }

    // 3. Overflow fallback guards for both 0x148a380 and 0x148a570 (outputs untouched).
    {
        FakeMap m;
        m.init(128);
        m.set(1, std::numeric_limits<std::int64_t>::max()); // max * 18 overflows!
        std::int64_t sentinel = 42;
        assert(!gp::eval_148a380_fast(m.raw, &sentinel, 4, mgr.raw));
        assert(sentinel == 42);

        std::uint8_t all = 4;
        std::int64_t sv = 7, sb = 9;
        gp::PriceAccumCtx ctx{&all, &sv, m.raw, &sb};
        assert(!gp::eval_148a570_fast(&ctx, 1, mgr.raw));
        assert(sv == 7 && sb == 9);
    }

    // 4. Exhaustive equivalence check: qty * price == oracle_price_mul when no int64 overflow.
    {
        const std::int64_t qtys[] = {
            std::numeric_limits<std::int64_t>::min(), -0x2540be401LL, -0xb504f334LL,
            -0xb504f333LL, -100001, -100000, -99999, -1, 0, 1, 99999, 100000, 100001,
            0xb504f333LL, 0xb504f334LL, 0x2540be401LL, std::numeric_limits<std::int64_t>::max()
        };
        for (int p = -100; p <= 32767; p += (p < 100 ? 1 : 97)) {
            const auto bp = static_cast<std::int16_t>(p);
            const std::int64_t price = (bp > 0) ? static_cast<std::int64_t>(bp) : 1LL;
            for (std::int64_t q : qtys) {
                std::int64_t prod = 0;
                if (!__builtin_mul_overflow(q, price, &prod)) {
                    assert(prod == oracle_price_mul(q, bp));
                }
            }
        }
    }

    // 5. Randomized fuzzing (2000 trials) comparing eval_148a380_fast & eval_148a570_fast vs oracle.
    std::mt19937_64 rng(0x148A380ULL);
    for (int t = 0; t < 2000; ++t) {
        const std::int32_t gc = 1 + static_cast<std::int32_t>(rng() % 128);
        std::vector<FakeGood> gs(static_cast<std::size_t>(gc));
        for (std::int32_t i = 0; i < gc; ++i) {
            gs[i].init(i, static_cast<std::uint8_t>(rng() & 3),
                       static_cast<std::int16_t>(rng() % 200) - 20);
        }
        FakeGoodsMgr tmgr;
        tmgr.init(gs);
        FakeMap m;
        m.init(gc);
        for (int k = 0; k < 16; ++k) {
            const std::int32_t g = static_cast<std::int32_t>(rng() % static_cast<std::uint64_t>(gc));
            m.set(g, static_cast<std::int64_t>(rng() % 20000000ULL) - 2000000LL);
        }
        std::int16_t cur = 0;
        for (int k = 0; k < 8 && cur < gc; ++k) {
            cur = static_cast<std::int16_t>(cur + 1 + (rng() % 16));
            if (cur >= gc) break;
            FakeBreakdown bd;
            bd.init(cur,
                    static_cast<std::int64_t>(rng() % 5000000ULL) - 1000000LL,
                    static_cast<std::int64_t>(rng() % 5000000ULL) - 1000000LL,
                    static_cast<std::int64_t>(rng() % 5000000ULL) - 1000000LL);
            m.bds.push_back(bd);
        }
        m.sync_bds();
        const std::uint8_t filter = static_cast<std::uint8_t>(rng() % 5);
        std::int64_t got = -1;
        assert(gp::eval_148a380_fast(m.raw, &got, filter, tmgr.raw));
        assert(got == oracle_148a380(m, gs, filter));

        std::int64_t sv = 0, sb = 0;
        gp::PriceAccumCtx ctx{&filter, &sv, m.raw, &sb};
        for (std::int32_t g = 0; g < gc; ++g) {
            if (m.has(g)) assert(gp::eval_148a570_fast(&ctx, g, tmgr.raw));
        }
        const std::int64_t got_acc = (sv > 0 && sb > 0) ? md::fixed_div_100k(sb, sv) : 0;
        assert(got_acc == got);
    }
}

} // namespace

int main() {
    test_goods_add_sub();
    test_prices_ratio_and_accum();
    std::puts("goods_price_fast_test: ok");
    return 0;
}
