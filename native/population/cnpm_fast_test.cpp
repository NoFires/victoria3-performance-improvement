// Offline unit & concurrency test for cnpm_fast.hpp (no game process or DLL loaded).
#include "cnpm_fast.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

using namespace v3::cnpm_fast;

static void check_feedback() {
    static_assert(BatchFeedback::bucket(64, 2) == BatchFeedback::bucket(127, 3));
    static_assert(BatchFeedback::bucket(64, 2) != BatchFeedback::bucket(128, 2));
    static_assert(BatchFeedback::bucket(64, 2) != BatchFeedback::bucket(64, 4));
    static_assert(BatchFeedback::bucket(SIZE_MAX, SIZE_MAX) < 64);
    BatchFeedback history{};
    auto train = [&] {
        for (int i = 0; i < 3; ++i) {
            assert(!history.probe(7, 4, 1));
            history.observe(800, 100);
        }
    };
    train();
    assert(history.probe(7, 4, 1) && !history.probe(7, 4, 1));
    train();
    assert(!history.probe(8, 4, 1));
    train();
    assert(!history.probe(7, 2, 1));
    train();
    assert(!history.probe(7, 4, 2));
    for (int tail : {-1, 0, 99, 801}) {
        train();
        history.observe(800, tail);
        assert(!history.probe(7, 4, 1));
    }
    train();
    history.observe(0, 0);
    assert(!history.probe(7, 4, 1));
}

int main() {
    check_feedback();
    // 1. Fixed-point multiply/divide, rounding & final support weighting.
    assert(fixed_mul_exact(50000, 200000) == 100000);
    assert(fixed_mul_exact(-50000, 200000) == -100000);
    assert(fixed_mul_exact(1000000000000LL, 300000LL) == 3000000000000LL);
    assert(fixed_div_exact(500000, 1000000) == 50000);
    assert(fixed_div_exact(500000, 0) == 0xffffffffLL);
    assert(fixed_div_exact(200000000000000LL, 100000000000LL) == 200000000LL);
    assert(fixed_div_exact(200000000000000LL, 500000LL) == 40000000000000LL);

    // Exact half-away-from-zero rounding (0xe5f7ff..0xe5f8b4).
    assert(round_div_100000(0) == 0);
    assert(round_div_100000(49999) == 0);
    assert(round_div_100000(50000) == 1);
    assert(round_div_100000(149999) == 1);
    assert(round_div_100000(150000) == 2);
    assert(round_div_100000(-49999) == 0);
    assert(round_div_100000(-50000) == -1);
    assert(round_div_100000(-150000) == -2);

    Accum6 a{1000, 2000, 500, 250, 1000, 100};
    assert(compute_final_support(a, 100000, 50000, 200000) == 25000 + 25000 + 40000);
    Accum6 zero{};
    assert(compute_final_support(zero, 100000, 100000, 100000) == 0);

    // 2. Worker selection thresholds (min_parallel_pops=64, min_chunk_pops=32).
    assert(choose_workers(0, 16) == 1);
    assert(choose_workers(63, 16) == 1);
    assert(choose_workers(64, 16) == 2);
    assert(choose_workers(128, 16) == 4);
    assert(choose_workers(512, 16) == max_workers);
    assert(choose_workers(4096, 1) == 1);
    assert(choose_workers(4096, 32) == max_workers);

    // 3. Per-pop accumulation exactness (cap vs ratio, can_pol=false, pop_sz<=0, sup_self<=0).
    {
        Accum6 acc{};
        // ratio = 50000 / (50000+50000) = 50000; cap = 50000 * 200000 / 100000 = 100000 -> share = 50000 (0.5).
        accumulate_pop_exact(acc, true, 1000, 4000, 300, 50000, 50000, 200000);
        assert(acc.d_pop == 1000 && acc.d_wealth == 4000 && acc.d_pol == 300);
        assert(acc.n_pop == 500 && acc.n_wealth == 2000 && acc.n_pol == 150);

        // Cap kicks in: sup_self=10000, sup_other=0 -> ratio=100000, cap=10000*100000/100000=10000 -> share=10000 (0.1).
        Accum6 acc_cap{};
        accumulate_pop_exact(acc_cap, false, 1000, 2505, 999, 10000, 0, 100000);
        assert(acc_cap.d_pop == 1000 && acc_cap.d_wealth == 2505 && acc_cap.d_pol == 0);
        assert(acc_cap.n_pop == 100);
        // 2505 * 10000 = 25050000 -> round_div_100000 = (25050000+50000)/100000 = 251.
        assert(acc_cap.n_wealth == 251);
        assert(acc_cap.n_pol == 0);

        // Zero/negative pop_sz or sup_self updates denominators only.
        Accum6 acc_skip{};
        accumulate_pop_exact(acc_skip, true, 0, 100, 50, 50000, 0, 100000);
        assert(acc_skip.d_pop == 0 && acc_skip.d_wealth == 100 && acc_skip.d_pol == 50);
        assert(acc_skip.n_pop == 0 && acc_skip.n_wealth == 0 && acc_skip.n_pol == 0);
        accumulate_pop_exact(acc_skip, true, 200, 300, 40, 0, 10000, 100000);
        assert(acc_skip.d_pop == 200 && acc_skip.d_wealth == 400 && acc_skip.d_pol == 90);
        assert(acc_skip.n_pop == 0 && acc_skip.n_wealth == 0 && acc_skip.n_pol == 0);
    }

    // 4. Flag pre-filter exactness + 1-entry culture lookup cache.
    {
        struct FakePop { std::int32_t cid; const void* rel; };
        int rel_a = 1, rel_b = 2;
        std::vector<FakePop> fps = {
            {10, &rel_a}, {10, &rel_b}, {10, &rel_b},
            {20, &rel_a}, {20, &rel_b}, {30, &rel_a}, {30, &rel_b}
        };
        std::vector<void*> ptrs;
        for (auto& fp : fps) ptrs.push_back(&fp);

        int cult_lookups = 0;
        FilterScratch filtered;
        auto& out = filtered.copied;
        // Both p_cult and p_rel false -> empty, zero lookups.
        filter_pops_by_flag(
            ptrs.data(), ptrs.size(), false, false, &rel_a,
            [](void* p) { return static_cast<const FakePop*>(p)->cid; },
            [&](std::int32_t cid) { ++cult_lookups; return cid == 10; },
            [](void* p) { return static_cast<const FakePop*>(p)->rel; },
            filtered, false);
        assert(out.empty() && cult_lookups == 0);

        // p_cult=true (matches cid==10), p_rel=true (matches &rel_a):
        // Expect indices {0, 1, 2, 3, 5}; cid runs (10,10,10,20,20,30,30) -> only 3 culture lookups!
        filter_pops_by_flag(
            ptrs.data(), ptrs.size(), true, true, &rel_a,
            [](void* p) { return static_cast<const FakePop*>(p)->cid; },
            [&](std::int32_t cid) { ++cult_lookups; return cid == 10; },
            [](void* p) { return static_cast<const FakePop*>(p)->rel; },
            filtered, false);
        assert(cult_lookups == 3);
        assert(out.size() == 5);
        assert(out[0] == ptrs[0] && out[1] == ptrs[1] && out[2] == ptrs[2] &&
               out[3] == ptrs[3] && out[4] == ptrs[5]);

        // p_cult=false, p_rel=true: zero culture lookups, indices {0, 3, 5}.
        cult_lookups = 0;
        filter_pops_by_flag(
            ptrs.data(), ptrs.size(), false, true, &rel_a,
            [](void* p) { return static_cast<const FakePop*>(p)->cid; },
            [&](std::int32_t) { ++cult_lookups; return true; },
            [](void* p) { return static_cast<const FakePop*>(p)->rel; },
            filtered, false);
        assert(cult_lookups == 0 && out.size() == 3);
        assert(out[0] == ptrs[0] && out[1] == ptrs[3] && out[2] == ptrs[5]);

        FilterScratch scratch;
        auto contiguous = filter_pops_by_flag(
            ptrs.data(), ptrs.size(), true, false, nullptr,
            [](void* p) { return static_cast<const FakePop*>(p)->cid; },
            [&](std::int32_t cid) { ++cult_lookups; return cid == 20; },
            [](void* p) { return static_cast<const FakePop*>(p)->rel; },
            scratch, true);
        assert(cult_lookups == 3 && !scratch.indices.capacity() && !scratch.copied.capacity());
        assert(contiguous.pops == ptrs.data() + 3 && contiguous.count == 2 && !contiguous.indices);

        // Every possible run pattern, including empty, leading gaps and fragmented tails.
        for (unsigned mask = 0; mask < 1u << ptrs.size(); ++mask) {
            std::vector<void*> expected;
            std::size_t first = 0, prefix = 0;
            for (size_t i = 0; i < ptrs.size(); ++i) {
                if (!(mask & (1u << i))) continue;
                if (expected.empty()) first = i;
                if (i == first + prefix) ++prefix;
                expected.push_back(ptrs[i]);
            }
            for (bool borrow : {false, true}) {
                size_t i = 0;
                auto result = filter_pops_by_flag(
                    ptrs.data(), ptrs.size(), false, true, &rel_a,
                    [](void*) { return 0; }, [](std::int32_t) { return false; },
                    [&](void*) { return mask & (1u << i++) ? &rel_a : &rel_b; },
                    scratch, borrow);
                assert(i == ptrs.size() && result.count == expected.size());
                assert(scratch.indices.size() == (borrow ? expected.size() - prefix : 0));
                assert(scratch.copied.size() == (borrow ? 0 : expected.size()));
                for (std::size_t split = 0; split <= result.count; ++split) {
                    std::size_t j = 0;
                    auto verify = [&](void* p) { assert(j < expected.size() && p == expected[j++]); };
                    result.each(0, split, verify);
                    result.each(split, result.count, verify);
                    assert(j == expected.size());
                }
            }
        }
        // Repeated pointers beyond 16-bit range must be visited in source order.
        std::vector<void*> sparse(131072, &fps[3]);
        sparse[2] = sparse[70000] = sparse.back() = &fps[0];
        auto result = filter_pops_by_flag(sparse.data(), sparse.size(), true, false, nullptr,
            [](void* p) { return static_cast<const FakePop*>(p)->cid; },
            [](int id) { return id == 10; }, [](void*) { return nullptr; }, scratch, true);
        assert(result.count == 3 && result.prefix == 1 && result.pops == sparse.data() + 2);
        assert(scratch.indices[0] == 69998 && scratch.indices[1] == 131069);
        result.each(0, result.count, [&](void* p) { assert(p == &fps[0]); });
    }

    // 5. TlsBindGuard exact bind/restore & TLS[0x86b0] upper-bit preservation.
    {
        std::vector<unsigned char> fake_tls(0x8800, 0);
        fake_tls[tls_off_dyn_init] = 1u;
        // Start with bit 0 = 0, bit 2 = 1 (simulating another lazy TLS init bit in same dword).
        store_u<std::uint32_t>(fake_tls.data() + tls_off_ctx_bits, 0x00000004u);
        store_u<std::uint64_t>(fake_tls.data() + tls_off_ctx_id, 0x1111ULL);
        store_u<std::uint64_t>(fake_tls.data() + tls_off_prev_ctx, 0xffffffffffffffffULL);
        store_u<std::uint16_t>(fake_tls.data() + tls_off_flag_6190, 0u);
        fake_tls[tls_off_flag_596c] = 0u;

        TlsContext snap{3ULL, 2ULL, 0x0101u, 1u};
        {
            TlsBindGuard guard(fake_tls.data(), snap);
            assert(load_u<std::uint32_t>(fake_tls.data() + tls_off_ctx_bits) == 0x00000005u);
            assert(load_u<std::uint64_t>(fake_tls.data() + tls_off_ctx_id) == 3ULL);
            assert(load_u<std::uint64_t>(fake_tls.data() + tls_off_prev_ctx) == 2ULL);
            assert(load_u<std::uint16_t>(fake_tls.data() + tls_off_flag_6190) == 0x0101u);
            assert(fake_tls[tls_off_flag_596c] == 1u);
            // Simulate lazy TLS init setting bit 3 inside the worker chunk.
            const std::uint32_t cur = load_u<std::uint32_t>(fake_tls.data() + tls_off_ctx_bits);
            store_u<std::uint32_t>(fake_tls.data() + tls_off_ctx_bits, cur | 0x08u);
        }
        // Bit 0 cleared back to 0, bits 2 & 3 preserved (0x0c), all 4 context fields restored!
        assert(load_u<std::uint32_t>(fake_tls.data() + tls_off_ctx_bits) == 0x0000000cu);
        assert(load_u<std::uint64_t>(fake_tls.data() + tls_off_ctx_id) == 0x1111ULL);
        assert(load_u<std::uint64_t>(fake_tls.data() + tls_off_prev_ctx) == 0xffffffffffffffffULL);
        assert(load_u<std::uint16_t>(fake_tls.data() + tls_off_flag_6190) == 0u);
        assert(fake_tls[tls_off_flag_596c] == 0u);

        // When bit 0 was already 1, it stays 1 after restore.
        store_u<std::uint32_t>(fake_tls.data() + tls_off_ctx_bits, 0x0000000du);
        {
            TlsBindGuard guard(fake_tls.data(), snap);
            assert(load_u<std::uint64_t>(fake_tls.data() + tls_off_ctx_id) == 3ULL);
        }
        assert(load_u<std::uint32_t>(fake_tls.data() + tls_off_ctx_bits) == 0x0000000du);
        assert(load_u<std::uint64_t>(fake_tls.data() + tls_off_ctx_id) == 0x1111ULL);
    }

    // 6. Map-reduce exact equivalence (1 worker vs 8 workers across odd sizes & negative terms).
    std::vector<std::int64_t> vals(2049);
    std::vector<void*> ptrs(vals.size());
    for (std::size_t i = 0; i < vals.size(); ++i) {
        vals[i] = static_cast<std::int64_t>((i * 37) % 101) - 23;
        ptrs[i] = &vals[i];
    }
    auto iter_fn = [](PopIterCtx* ctx, void* pop) {
        const std::int64_t v = *static_cast<const std::int64_t*>(pop);
        Accum6 local{};
        accumulate_pop_exact(local, (v & 1) != 0, v > 0 ? v * 10 : 0,
                             v * 30, v * 7, v > 5 ? v * 1200 : 0, 25000, 150000);
        *ctx->f08_dp = wrap_add_i64(*ctx->f08_dp, local.d_pop);
        *ctx->f10_dw = wrap_add_i64(*ctx->f10_dw, local.d_wealth);
        *ctx->f18_dl = wrap_add_i64(*ctx->f18_dl, local.d_pol);
        *ctx->f48_np = wrap_add_i64(*ctx->f48_np, local.n_pop);
        *ctx->f50_nw = wrap_add_i64(*ctx->f50_nw, local.n_wealth);
        *ctx->f58_nl = wrap_add_i64(*ctx->f58_nl, local.n_pol);
    };
    auto threaded_dispatch = [](unsigned w, auto&& fn) {
        std::vector<std::thread> ts;
        ts.reserve(w);
        for (unsigned tid = 0; tid < w; ++tid) {
            ts.emplace_back([tid, &fn]() { fn(tid); });
        }
        for (auto& t : ts) t.join();
    };
    PopIterCtx tmpl{};
    const Accum6 ref = map_reduce_pops(ptrs.data(), ptrs.size(), tmpl, 1, iter_fn, threaded_dispatch);
    for (unsigned w : {2u, 3u, 5u, 8u}) {
        const Accum6 got = map_reduce_pops(ptrs.data(), ptrs.size(), tmpl, w, iter_fn, threaded_dispatch);
        assert(got.d_pop == ref.d_pop && got.d_wealth == ref.d_wealth && got.d_pol == ref.d_pol);
        assert(got.n_pop == ref.n_pop && got.n_wealth == ref.n_wealth && got.n_pol == ref.n_pol);
    }

    std::puts("cnpm_fast_test: fixed-point math, rounding, pop accum, flag filter, TlsBindGuard, 8-way map-reduce OK");
    return 0;
}
