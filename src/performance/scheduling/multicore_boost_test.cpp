#include "multicore_boost.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace mb = v3::multicore_boost;

static void test_env_parsing() {
    assert(mb::env_enabled(nullptr));
    assert(mb::env_enabled(""));
    assert(mb::env_enabled("1"));
    assert(mb::env_enabled("01"));
    assert(!mb::env_enabled("0"));

    // Regression (V3DEFVER1 tick=3288): pool_rebalance is OFF by default.
    assert(!mb::pool_rebalance_enabled(nullptr, false, false));
    assert(!mb::pool_rebalance_enabled("", false, false));
    assert(!mb::pool_rebalance_enabled("0", false, false));
    assert(!mb::pool_rebalance_enabled("0", true, true));
    assert(mb::pool_rebalance_enabled("1", false, false));
    assert(mb::pool_rebalance_enabled(nullptr, true, false));
    assert(mb::pool_rebalance_enabled(nullptr, false, true));
    assert(mb::pool_rebalance_enabled("", true, true));

    // Regression (V3BISECT1 tick=3288): trade_grain & ai_lpt must only run in SP (role == 0).
    assert(mb::is_sp_role(0u));
    assert(!mb::is_sp_role(1u));
    assert(!mb::is_sp_role(2u));
    assert(!mb::is_sp_role(3u));
    assert(!mb::is_sp_role(255u));

    assert(mb::parse_bounded_int("4", 4, 64) == 4);
    assert(mb::parse_bounded_int("64", 4, 64) == 64);
    assert(mb::parse_bounded_int("3", 4, 64) == -1);
    assert(mb::parse_bounded_int("65", 4, 64) == -1);
    assert(mb::parse_bounded_int("-1", 4, 64) == -1);
    assert(mb::parse_bounded_int("12a", 4, 64) == -1);
    assert(mb::parse_bounded_int("", 4, 64) == -1);
    assert(mb::parse_bounded_int(nullptr, 4, 64) == -1);

    assert(mb::kDefaultSpinParkUs == 0u);
    assert(mb::parse_spin_park_us(nullptr) == 0u);
    assert(mb::parse_spin_park_us("") == 0u);
    assert(mb::parse_spin_park_us("0") == 0u);
    assert(mb::parse_spin_park_us("1") == 1u);
    assert(mb::parse_spin_park_us("20") == 20u);
    assert(mb::parse_spin_park_us("25") == 25u);
    assert(mb::parse_spin_park_us("50") == 50u);
    assert(mb::parse_spin_park_us("200") == 200u);
    assert(mb::parse_spin_park_us("201") == 0u);
    assert(mb::parse_spin_park_us("bad") == 0u);

    assert(mb::kDefaultStateTradesInlineMax == 4);
    assert(mb::parse_state_trades_inline_max(nullptr) == 4);
    assert(mb::parse_state_trades_inline_max("") == 4);
    assert(mb::parse_state_trades_inline_max("0") == 0);
    assert(mb::parse_state_trades_inline_max("1") == 1);
    assert(mb::parse_state_trades_inline_max("8") == 8);
    assert(mb::parse_state_trades_inline_max("64") == 64);
    assert(mb::parse_state_trades_inline_max("65") == 4);
    assert(mb::parse_state_trades_inline_max("-1") == 4);
    assert(mb::parse_state_trades_inline_max("4x") == 4);
}

static void test_trade_grain() {
    // Verify raw struct byte layout matches 0xe12523 / 0xe12526 / 0xe12545.
    unsigned char raw_desc[0x20]{};
    const std::int32_t raw_begin = 0, raw_end = 1000, raw_workers = 12, raw_grain = 40, raw_mode = 1;
    std::memcpy(raw_desc + 0x0cu, &raw_begin, sizeof(raw_begin));
    std::memcpy(raw_desc + 0x10u, &raw_end, sizeof(raw_end));
    std::memcpy(raw_desc + 0x14u, &raw_workers, sizeof(raw_workers));
    std::memcpy(raw_desc + 0x18u, &raw_grain, sizeof(raw_grain));
    std::memcpy(raw_desc + 0x1cu, &raw_mode, sizeof(raw_mode));
    mb::TradeRangeDesc d{};
    std::memcpy(&d, raw_desc, sizeof(d));
    assert(d.begin == 0 && d.end == 1000 && d.workers == 12 && d.grain == 40 && d.mode == 1);
    assert(mb::refine_trade_grain(d) == 10);

    d.grain = 12;
    assert(mb::refine_trade_grain(d) == 4); // clamped to kMinTradeGrain (never 1)

    d.grain = 5;
    assert(mb::refine_trade_grain(d) == 4);

    d.grain = 4;
    assert(mb::refine_trade_grain(d) == 4);

    d.grain = 2;
    assert(mb::refine_trade_grain(d) == 2); // never increases grain

    d.grain = 40;
    d.mode = 3;
    assert(mb::refine_trade_grain(d) == 40); // sequential mode untouched

    d.mode = 1;
    d.workers = 1;
    assert(mb::refine_trade_grain(d) == 40);

    d.workers = 12;
    d.begin = 10;
    d.end = 10;
    assert(mb::refine_trade_grain(d) == 40);

    // P0-1 inline threshold (single-player only, mode != 3, begin < end, n <= inline_max).
    mb::TradeRangeDesc b2{};
    b2.workers = 12;
    b2.grain = 1;
    b2.mode = 1;
    for (std::uint8_t r : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}}) {
        b2.begin = 0; b2.end = 0;
        assert(!mb::should_inline_trade_batch2(b2, 4, r));
        b2.begin = 5; b2.end = 4;
        assert(!mb::should_inline_trade_batch2(b2, 4, r));
        b2.begin = 0; b2.end = 1;
        assert(mb::should_inline_trade_batch2(b2, 4, r) == (r == 0u));
        assert(!mb::should_inline_trade_batch2(b2, 0, r));
        b2.begin = 0; b2.end = 2;
        assert(mb::should_inline_trade_batch2(b2, 4, r) == (r == 0u));
        b2.begin = 0; b2.end = 4;
        assert(mb::should_inline_trade_batch2(b2, 4, r) == (r == 0u));
        b2.begin = 0; b2.end = 5;
        assert(!mb::should_inline_trade_batch2(b2, 4, r));
        b2.begin = 0; b2.end = 2; b2.mode = 3;
        assert(!mb::should_inline_trade_batch2(b2, 4, r));
        b2.mode = 1;
    }
    b2.begin = 0; b2.end = 2; b2.mode = 1;
    assert(!mb::should_inline_trade_batch2(b2, 4, 3u));
    assert(!mb::should_inline_trade_batch2(b2, 4, 255u));
    // Signed wrap safety (INT32_MIN..INT32_MAX must not look <= inline_max).
    b2.begin = -2000000000; b2.end = 2000000000;
    assert(!mb::should_inline_trade_batch2(b2, 4, 0u));

    // 4-bucket classification for V3_PROFILE telemetry.
    assert(mb::classify_trade_batch2_bucket(0) == mb::TradeBatch2Bucket::n1);
    assert(mb::classify_trade_batch2_bucket(1) == mb::TradeBatch2Bucket::n1);
    assert(mb::classify_trade_batch2_bucket(2) == mb::TradeBatch2Bucket::n2);
    assert(mb::classify_trade_batch2_bucket(3) == mb::TradeBatch2Bucket::n3_4);
    assert(mb::classify_trade_batch2_bucket(4) == mb::TradeBatch2Bucket::n3_4);
    assert(mb::classify_trade_batch2_bucket(5) == mb::TradeBatch2Bucket::n5_plus);
    assert(mb::classify_trade_batch2_bucket(270) == mb::TradeBatch2Bucket::n5_plus);

    // Trade scope hooks must only activate when all 3 batch hooks (batch1/batch2/batch3) succeed.
    assert(mb::trade_scope_hooks_complete(true, true, true));
    assert(!mb::trade_scope_hooks_complete(false, true, true));
    assert(!mb::trade_scope_hooks_complete(true, false, true));
    assert(!mb::trade_scope_hooks_complete(true, true, false));
    assert(!mb::trade_scope_hooks_complete(false, true, false));

    // Function pointer type signatures stay lock-free and noexcept.
    mb::ParkIdleFn idle_fn = []() noexcept {};
    mb::TradeScopeFn scope_fn = []() noexcept {};
    assert(idle_fn != nullptr && scope_fn != nullptr);
}

static void test_lpt_whitelist_and_sort() {
    const std::uintptr_t base = 0x140000000ULL;
    assert(mb::is_lpt_whitelisted_vtbl(base + mb::kRvaUpdateAiCbVtbl, base));
    assert(!mb::is_lpt_whitelisted_vtbl(base + mb::kRvaUpdateEmpCbVtbl, base));
    assert(!mb::is_lpt_whitelisted_vtbl(base + 0x123456u, base));
    assert(!mb::is_lpt_whitelisted_vtbl(0u, base));

    const std::int32_t costs[] = {10, 500, 500, 25, 1000, 0, -5};
    std::int32_t outliers[] = {0, 2, 1, 6, 4, 3};
    assert(mb::sort_outliers_lpt(outliers, 6, costs, 7));
    const std::int32_t expected[] = {4, 1, 2, 3, 0, 6}; // cost desc, orig_idx asc on tie (1 before 2)
    assert(std::memcmp(outliers, expected, sizeof(expected)) == 0);

    // Out-of-bounds index leaves array completely untouched.
    std::int32_t bad[] = {1, 7, 2};
    const std::int32_t bad_orig[] = {1, 7, 2};
    assert(!mb::sort_outliers_lpt(bad, 3, costs, 7));
    assert(std::memcmp(bad, bad_orig, sizeof(bad_orig)) == 0);

    std::int32_t neg[] = {1, -1};
    assert(!mb::sort_outliers_lpt(neg, 2, costs, 7));
    assert(neg[0] == 1 && neg[1] == -1);

    assert(!mb::sort_outliers_lpt(outliers, 1, costs, 7));
    assert(!mb::sort_outliers_lpt(nullptr, 3, costs, 7));
    assert(!mb::sort_outliers_lpt(outliers, 3, nullptr, 7));
    assert(!mb::sort_outliers_lpt(outliers, 3, costs, 0));
}

static void test_pool_rebalance() {
    // 9700X (16T) default (ctor_arg = -1): b=15 -> N=12, BN=6 -> rebalance N=14, BN=4.
    const auto v9700 = mb::compute_vanilla_pool_counts(-1, 16u);
    assert(v9700.n == 12 && v9700.bn == 6);
    const auto r9700 = mb::compute_pool_rebalance(v9700.n, v9700.bn, 16u);
    assert(r9700.n == 14 && r9700.bn == 4 && r9700.n + r9700.bn == v9700.n + v9700.bn);

    // 12700H (20LP) with -taskthreads=12: N=10, BN=4 -> already at BN floor, stays 10,4.
    const auto v12700 = mb::compute_vanilla_pool_counts(12, 20u);
    assert(v12700.n == 10 && v12700.bn == 4);
    const auto r12700 = mb::compute_pool_rebalance(v12700.n, v12700.bn, 20u);
    assert(r12700.n == 10 && r12700.bn == 4);

    // 12700H default (b=19): N=16, BN=7 -> rebalance N=19, BN=4 (total preserved = 23).
    const auto v12700d = mb::compute_vanilla_pool_counts(-1, 20u);
    assert(v12700d.n == 16 && v12700d.bn == 7);
    const auto r12700d = mb::compute_pool_rebalance(v12700d.n, v12700d.bn, 20u);
    assert(r12700d.n == 19 && r12700d.bn == 4 && r12700d.n + r12700d.bn == 23);

    // Explicit overrides clamped to [4, min(64, hw)].
    const auto ov1 = mb::compute_pool_rebalance(10, 4, 20u, 14, 0);
    assert(ov1.n == 14 && ov1.bn == 4);
    const auto ov2 = mb::compute_pool_rebalance(12, 6, 16u, 15, 0);
    assert(ov2.n == 15 && ov2.bn == 4);
    const auto ov3 = mb::compute_pool_rebalance(12, 6, 16u, 99, 2);
    assert(ov3.n == 16 && ov3.bn == 4);
    const auto ov4 = mb::compute_pool_rebalance(12, 6, 128u, 80, 10);
    assert(ov4.n == 64 && ov4.bn == 10);
}

static void test_resolve_and_spin_park() {
    alignas(16) unsigned char pool[0x800]{};
    alignas(16) unsigned char slots[4 * mb::kSlotStride]{};
    alignas(16) unsigned char worker[0x200]{};
    alignas(16) unsigned char shared[0x100]{};
    alignas(16) unsigned char foreign_slot[mb::kSlotStride]{};

    unsigned char* const n_queue = pool + mb::kPoolNormalOffset;
    unsigned char* const slots_ptr = slots;
    std::memcpy(n_queue, &slots_ptr, sizeof(slots_ptr));
    const std::uint32_t count = 4u;
    std::memcpy(n_queue + 0x18u, &count, sizeof(count));
    unsigned char* const worker_ptr = worker;
    std::memcpy(n_queue + 0x88u + 2u * 8u, &worker_ptr, sizeof(worker_ptr));
    unsigned char* const shared_ptr = shared;
    std::memcpy(n_queue + 0x298u, &shared_ptr, sizeof(shared_ptr));
    const std::uint32_t tier1 = 1u;
    const std::uint32_t idx2 = 2u;
    std::memcpy(worker + 0x3cu, &tier1, sizeof(tier1));
    std::memcpy(worker + 0x38u, &idx2, sizeof(idx2));

    const unsigned char* out_q = nullptr;
    const unsigned char* out_w = nullptr;
    unsigned char* const slot2 = slots + 2u * mb::kSlotStride;
    assert(mb::resolve_normal_pool_worker(pool, slot2, out_q, out_w) &&
           out_q == n_queue && out_w == worker);
    assert(!mb::resolve_normal_pool_worker(pool, slot2 + 1u, out_q, out_w)); // misaligned
    assert(!mb::resolve_normal_pool_worker(pool, foreign_slot, out_q, out_w));
    assert(!mb::resolve_normal_pool_worker(pool, slots, out_q, out_w)); // null worker

    // Wrong tier (e.g., BN = 0) rejected.
    const std::uint32_t tier0 = 0u;
    std::memcpy(worker + 0x3cu, &tier0, sizeof(tier0));
    assert(!mb::resolve_normal_pool_worker(pool, slot2, out_q, out_w));
    std::memcpy(worker + 0x3cu, &tier1, sizeof(tier1));

    // state == 2 immediately calls orig_park to clear state under mutex.
    long long fake_clock = 0;
    int pauses = 0;
    slot2[0x98u] = 2u;
    assert(mb::spin_before_park_loop(slot2, worker, n_queue, 100,
                                     [&] { return fake_clock; },
                                     [&] { ++pauses; ++fake_clock; }) ==
           mb::ParkSpinResult::call_orig_park);
    assert(pauses == 0);
    slot2[0x98u] = 0u;

    // Exit flag (worker+0x13 == 2) wakes early immediately (no shutdown deadlock).
    worker[0x13u] = 2u;
    assert(mb::spin_before_park_loop(slot2, worker, n_queue, 100,
                                     [&] { return fake_clock; },
                                     [&] { ++pauses; ++fake_clock; }) ==
           mb::ParkSpinResult::wake_early);
    assert(pauses == 0);
    worker[0x13u] = 1u;

    // Incoming work on shared ring wakes early during spin.
    fake_clock = 0;
    pauses = 0;
    assert(mb::spin_before_park_loop(slot2, worker, n_queue, 50,
                                     [&] { return fake_clock; },
                                     [&] {
                                         ++pauses;
                                         ++fake_clock;
                                         if (pauses == 3) {
                                             const std::uint32_t h = 1u;
                                             std::memcpy(shared + 0x80u, &h, sizeof(h));
                                         }
                                     }) == mb::ParkSpinResult::wake_early);
    assert(pauses == 3);
    const std::uint32_t zero = 0u;
    std::memcpy(shared + 0x80u, &zero, sizeof(zero));

    // Timeout with no work returns call_orig_park, even when n_queue+0x40 (active worker
    // count, NOT pending work) is nonzero while both private and shared rings are empty.
    const std::int32_t active_workers = 3;
    std::memcpy(n_queue + 0x40u, &active_workers, sizeof(active_workers));
    assert(!mb::normal_queue_has_work(worker, n_queue));
    fake_clock = 0;
    pauses = 0;
    assert(mb::spin_before_park_loop(slot2, worker, n_queue, 16,
                                     [&] { return fake_clock; },
                                     [&] { ++pauses; ++fake_clock; }) ==
           mb::ParkSpinResult::call_orig_park);
    assert(pauses == 16);
    const std::int32_t zero_active = 0;
    std::memcpy(n_queue + 0x40u, &zero_active, sizeof(zero_active));

    // Zero spin_ticks skips spinning entirely.
    pauses = 0;
    assert(mb::spin_before_park_loop(slot2, worker, n_queue, 0,
                                     [&] { return fake_clock; },
                                     [&] { ++pauses; }) ==
           mb::ParkSpinResult::call_orig_park);
    assert(pauses == 0);

    // Wraparound safety on ring_non_empty.
    const std::uint32_t head_wrap = 2u;
    const std::uint32_t tail_wrap = 0xffffffffu;
    std::memcpy(shared + 0x80u, &head_wrap, sizeof(head_wrap));
    std::memcpy(shared + 0xc0u, &tail_wrap, sizeof(tail_wrap));
    assert(mb::normal_queue_has_work(worker, n_queue));
}

int main() {
    test_env_parsing();
    test_trade_grain();
    test_lpt_whitelist_and_sort();
    test_pool_rebalance();
    test_resolve_and_spin_park();
    std::puts("PASS multicore_boost_test: env, trade grain, LPT whitelist/sort, pool rebalance, N-pool spin-park");
    return 0;
}
