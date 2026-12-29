#include "invest_priority_fast.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace ip = v3::invest_priority_fast;

static std::uint32_t ref_prng_step(std::uint32_t* rng) noexcept {
    const std::uint32_t idx = rng[0];
    const std::uint32_t base = rng[1];
    std::uint32_t t = base - idx * 0x4ad685b3u;
    t = (t >> 8) ^ t;
    t = t + 0x68e31da4u;
    t = (t << 8) ^ t;
    t = t * 0x1b56c4e9u;
    t = (t >> 8) ^ t;
    t = t * 0x92d68ca2u;
    rng[0] = idx + 1u;
    return (t >> 8) ^ t;
}

static void test_env_and_eligibility() {
    assert(ip::parse_enabled_env(nullptr));
    assert(ip::parse_enabled_env(""));
    assert(ip::parse_enabled_env("1"));
    assert(ip::parse_enabled_env("01"));
    assert(!ip::parse_enabled_env("0"));

    assert(!ip::parse_shadow_env(nullptr));
    assert(!ip::parse_shadow_env(""));
    assert(!ip::parse_shadow_env("0"));
    assert(!ip::parse_shadow_env("2"));
    assert(!ip::parse_shadow_env("10"));
    assert(ip::parse_shadow_env("1"));

    assert(ip::parse_min_states_env(nullptr) == ip::kDefaultMinStates);
    assert(ip::parse_min_states_env("") == ip::kDefaultMinStates);
    assert(ip::parse_min_states_env("7") == ip::kDefaultMinStates);
    assert(ip::parse_min_states_env("8") == 8);
    assert(ip::parse_min_states_env("96") == 96);
    assert(ip::parse_min_states_env("512") == 512);
    assert(ip::parse_min_states_env("513") == ip::kDefaultMinStates);
    assert(ip::parse_min_states_env("-5") == ip::kDefaultMinStates);
    assert(ip::parse_min_states_env("64a") == ip::kDefaultMinStates);

    unsigned char cand[ip::kCandCloneSize]{};
    const std::int32_t mode1 = 1;
    std::memcpy(cand + ip::kCandModeOff, &mode1, sizeof(mode1));
    int dummy = 0;

    for (std::uint8_t r : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}}) {
        assert(ip::eligible(r, cand, 64, &dummy, 64));
        assert(ip::eligible(r, cand, 512, &dummy, 64));
    }
    assert(!ip::eligible(3, cand, 64, &dummy, 64));
    assert(!ip::eligible(255, cand, 64, &dummy, 64));
    assert(!ip::eligible(0, nullptr, 64, &dummy, 64));
    assert(!ip::eligible(0, cand, 64, nullptr, 64));
    assert(!ip::eligible(0, cand, 63, &dummy, 64));
    assert(!ip::eligible(0, cand, 513, &dummy, 64));

    cand[ip::kCandFlag81Off] = 1;
    assert(!ip::eligible(0, cand, 64, &dummy, 64));
    cand[ip::kCandFlag81Off] = 0;

    const std::int32_t mode0 = 0;
    std::memcpy(cand + ip::kCandModeOff, &mode0, sizeof(mode0));
    assert(!ip::eligible(0, cand, 64, &dummy, 64));
}

static void test_busy_guard_reentrancy() {
    std::atomic<std::uint8_t> busy{0};
    {
        ip::BusyGuard g1(busy);
        assert(g1.acquired());
        ip::BusyGuard g2(busy);
        assert(!g2.acquired());
    }
    assert(busy.load() == 0);

    bool caught = false;
    try {
        ip::BusyGuard g1(busy);
        assert(g1.acquired());
        throw std::runtime_error("unwind");
    } catch (const std::runtime_error&) {
        caught = true;
    }
    assert(caught && busy.load() == 0);

    std::atomic<int> active{0};
    std::atomic<int> max_active{0};
    std::atomic<int> wins{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&]() {
            for (int k = 0; k < 2000; ++k) {
                ip::BusyGuard g(busy);
                if (!g.acquired()) continue;
                const int cur = active.fetch_add(1, std::memory_order_acq_rel) + 1;
                int prev = max_active.load(std::memory_order_relaxed);
                while (cur > prev && !max_active.compare_exchange_weak(prev, cur)) {}
                wins.fetch_add(1, std::memory_order_relaxed);
                active.fetch_sub(1, std::memory_order_release);
            }
        });
    }
    for (auto& t : threads) t.join();
    assert(max_active.load() == 1 && wins.load() > 0 && busy.load() == 0);
}

static void test_prng_and_clamp_math() {
    std::uint32_t r1[2] = {0u, 0x12345678u};
    std::uint32_t r2[2] = {0u, 0x12345678u};
    for (int i = 0; i < 1000; ++i) {
        assert(ip::prng_next_u32(r1) == ref_prng_step(r2));
    }
    assert(r1[0] == r2[0] && r1[1] == r2[1]);

    // Wraparound index
    r1[0] = r2[0] = UINT32_MAX;
    assert(ip::prng_next_u32(r1) == ref_prng_step(r2));
    assert(r1[0] == 0u && r2[0] == 0u);

    // Jitter factor
    r1[0] = r2[0] = 7u;
    r1[1] = r2[1] = 0xdeadbeefu;
    const std::int64_t thr = 250000LL;
    const std::int64_t got = ip::prng_jitter_factor(r1, thr);
    const std::int64_t step = static_cast<std::int64_t>((ref_prng_step(r2) & 0x7fffffffu) % 100000u);
    const std::int64_t expected = 100000LL + v3::market_delta_fast::fixed_mul_100k(thr, step);
    assert(got == expected && got >= 100000LL && got < 350000LL);

    // W1: mode PRNG threshold & selection (0x166d0a9..0x166d1c7)
    assert(ip::calc_mode_prng_threshold(100000LL, 500000LL) == 0LL);
    assert(ip::calc_mode_prng_threshold(0LL, 500000LL) == 500000LL);
    assert(ip::calc_mode_prng_threshold(25000LL, 200000LL) == 150000LL);
    r1[0] = r2[0] = 19u;
    r1[1] = r2[1] = 0x51a7c3d1u;
    const std::int64_t mode_thr = 5000000LL; // 50% boundary (r * 100 <= 5,000,000 => r <= 50,000)
    const bool pick2 = ip::pick_mode_from_prng(r1, mode_thr);
    const std::int64_t r_ref = static_cast<std::int64_t>((ref_prng_step(r2) & 0x7fffffffu) % 100000u);
    assert(pick2 == (r_ref * 100LL <= mode_thr));
    assert(r1[0] == r2[0]);

    // Clamp multiplier (0x166bd5d..0x166befb)
    assert(ip::calc_score_clamp_mult(100, 100, 50000, 300000) == 100000);
    assert(ip::calc_score_clamp_mult(50, 100, 50000, 300000) == 100000);
    assert(ip::calc_score_clamp_mult(-10, -5, 50000, 300000) == 100000);
    assert(ip::calc_score_clamp_mult(100, 0, 50000, 300000) == 300000);
    assert(ip::calc_score_clamp_mult(200, 100, 100000, 300000) == 200000);
    assert(ip::calc_score_clamp_mult(1000, 100, 100000, 300000) == 300000);
    assert(ip::calc_score_clamp_mult(200, 100, -100000, 300000) == 100000);
    assert(ip::calc_score_clamp_mult(200, 100, 100000, 50000) == 50000);   // mult>=100k takes cmovg max_mult (0x166bef4)
    assert(ip::calc_score_clamp_mult(200, 100, -100000, 50000) == 100000); // mult<100k takes floor 100k (0x166beec)
}

static void test_commit_accept_branches() {
    std::uint32_t rng[2] = {3u, 0x99887766u};

    // er.b45 && !cand.b75 -> immediate win
    {
        ip::CommitInputs in{};
        in.er_b45 = 1;
        in.score = -999;
        in.cand_score = 999999;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::win);
        assert(rng[0] == 3u);
    }

    // bad_home && !has_any && !bt_bit7 && er.i58 > 0 -> immediate win
    {
        ip::CommitInputs in{};
        in.bad_home = 1;
        in.er_i58 = 1;
        in.score = -10;
        in.cand_score = 999;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::win);
    }

    // Subtle 0x166c4a3 branch: cand.b81 != 0 && eval_mode != 2 -> reject_keep (NOT reject_restore!)
    {
        ip::CommitInputs in{};
        in.cand_b81 = 1;
        in.eval_mode = 1;
        in.score = 999999;
        in.cand_score = 0;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::reject_keep);
    }

    // W3 regressions (0x166c44f..0x166c492): i50 <= 0 enters compare_score even when i60 < 0.
    {
        ip::CommitInputs in{};
        in.cand_b81 = 1;
        in.eval_mode = 1;
        in.er_b46 = 1;
        in.er_i50 = 0;      // <= 0 -> compare_score (NOT reject_keep!)
        in.er_i60 = -500;
        in.score = 200;
        in.cand_score = 100;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::win);
        in.score = 50;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::reject_restore);
        in.er_i50 = -10;
        in.score = 200;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::win);
        // When er_i50 > 0 && er_i60 < 0 -> skip er_b46 branch -> falls through to reject_keep!
        in.er_i50 = 10;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::reject_keep);
        // When er_i50 > 0 && er_i60 >= 0 -> enters compare_score!
        in.er_i60 = 0;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::win);
    }
    {
        ip::CommitInputs in{};
        in.cand_b81 = 1;
        in.eval_mode = 1;
        in.cand_b76 = 1;
        in.cand_i50 = 0;    // <= 0 -> compare_score (NOT reject_keep!)
        in.cand_i60 = -1;
        in.score = 200;
        in.cand_score = 100;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::win);
        in.cand_i50 = -7;
        in.score = 50;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::reject_restore);
        in.cand_i50 = 5;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::reject_keep);
        in.cand_i60 = 1;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::reject_restore);
    }

    // W2: cand[0x81] gating helper
    assert(ip::slot_passes_flag81(0, 0));
    assert(ip::slot_passes_flag81(0, 1));
    assert(!ip::slot_passes_flag81(1, 0));
    assert(ip::slot_passes_flag81(1, 1));

    // !cand.b81 && eval_mode == 2 -> immediate win
    {
        ip::CommitInputs in{};
        in.cand_b81 = 0;
        in.eval_mode = 2;
        in.score = -1;
        in.cand_score = 100000;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::win);
    }

    // Score comparisons and PRNG tie-break
    {
        ip::CommitInputs in{};
        in.eval_mode = 1;
        in.score = 500;
        in.cand_score = 400;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::win);
        in.score = 300;
        assert(ip::evaluate_commit_accept(in, rng) == ip::CommitOutcome::reject_restore);
        in.score = 400;
        std::uint32_t rng_copy[2] = {rng[0], rng[1]};
        const bool expect_win = (ref_prng_step(rng_copy) & 1u) != 0u;
        const auto got = ip::evaluate_commit_accept(in, rng);
        assert(got == (expect_win ? ip::CommitOutcome::win : ip::CommitOutcome::reject_restore));
        assert(rng[0] == rng_copy[0]);
    }
}

static void test_slots_equal_and_parallel_determinism() {
    ip::EvalSlot a{}, b{};
    a.ready = b.ready = 0;
    a.eval_mode = 1;
    b.eval_mode = 2;
    assert(ip::slots_equal(a, b)); // payload ignored when both !ready

    a.ready = b.ready = 1;
    assert(!ip::slots_equal(a, b));
    b.eval_mode = 1;
    assert(ip::slots_equal(a, b));

    b.cand_scope[ip::kScopeBytes - 1] = 1;
    assert(!ip::slots_equal(a, b));
    b.cand_scope[ip::kScopeBytes - 1] = 0;

    b.eval_result[ip::kEvalResultSize - 1] = 0x55;
    assert(!ip::slots_equal(a, b));
    b.eval_result[ip::kEvalResultSize - 1] = 0;
    assert(ip::slots_equal(a, b));

    // W1/W2 slot fields checked by slots_equal
    b.pass_if_b81 = 1;
    assert(!ip::slots_equal(a, b));
    b.pass_if_b81 = 0;
    b.needs_mode_prng = 1;
    assert(!ip::slots_equal(a, b));
    a.needs_mode_prng = 1;
    a.eval_result_alt[0] = 0xaa;
    assert(!ip::slots_equal(a, b));
    b.eval_result_alt[0] = 0xaa;
    a.mode_threshold = 123;
    assert(!ip::slots_equal(a, b));
    b.mode_threshold = 123;
    assert(ip::slots_equal(a, b));

    // W4: cand_outputs_equal masks only the 11 uninitialized stack padding bytes (0x24..0x27, 0x29..0x2f)
    unsigned char c1[ip::kCandCloneSize]{}, c2[ip::kCandCloneSize]{};
    std::memset(c2 + 0x24, 0xff, 4);
    std::memset(c2 + 0x29, 0xee, 7);
    assert(ip::cand_outputs_equal(c1, c2));
    c2[0x28] = 3;
    assert(!ip::cand_outputs_equal(c1, c2));
    c2[0x28] = 0;
    c2[0x23] = 1;
    assert(!ip::cand_outputs_equal(c1, c2));
    c2[0x23] = 0;
    c2[0x8f] = 1;
    assert(!ip::cand_outputs_equal(c1, c2));

    // 8-thread deterministic parallel Stage 1 vs serial reference across 512 states
    constexpr int kN = ip::kMaxStates;
    std::vector<ip::EvalSlot> ser(kN), par(kN);
    auto fill_slot = [](int i, ip::EvalSlot& s) {
        s.ready = static_cast<std::uint8_t>((i % 3) != 0 ? 1 : 0);
        s.eval_mode = (i & 1) ? 2 : 1;
        s.cand_state_id = static_cast<std::uint32_t>(1000 + i);
        std::memset(s.cand_scope, static_cast<int>(i & 0xff), ip::kScopeBytes);
        std::memset(s.eval_result, static_cast<int>((i * 13 + 7) & 0xff), ip::kEvalResultSize);
        s.computed = 1;
    };
    for (int i = 0; i < kN; ++i) fill_slot(i, ser[i]);

    std::atomic<int> next{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < 8; ++t) {
        workers.emplace_back([&]() {
            for (;;) {
                const int lo = next.fetch_add(ip::kChunkStates, std::memory_order_relaxed);
                if (lo >= kN) break;
                const int hi = (lo + ip::kChunkStates < kN) ? (lo + ip::kChunkStates) : kN;
                for (int i = lo; i < hi; ++i) fill_slot(i, par[i]);
            }
        });
    }
    for (auto& th : workers) th.join();
    for (int i = 0; i < kN; ++i) {
        assert(par[i].computed == 1);
        assert(ip::slots_equal(par[i], ser[i]));
    }
}

static void test_summary_format() {
    char buf[256]{};
    const std::size_t n = ip::format_summary(buf, sizeof(buf), 1, 1, 10, 8, 1024, 2, 0);
    assert(n > 0);
    assert(std::string(buf) ==
           "[diag_wave3] enabled=1 shadow=1 calls=10 par_calls=8 par_states=1024 "
           "shadow_checked=2 shadow_mismatches=0\n");

    char tiny[12]{};
    assert(ip::format_summary(tiny, sizeof(tiny), 1, 0, 1, 1, 64, 0, 0) == 0);
    assert(tiny[0] == '\0');
    assert(ip::format_summary(nullptr, 16, 1, 0, 1, 1, 64, 0, 0) == 0);
}

int main() {
    test_env_and_eligibility();
    test_busy_guard_reentrancy();
    test_prng_and_clamp_math();
    test_commit_accept_branches();
    test_slots_equal_and_parallel_determinism();
    test_summary_format();
    std::puts("PASS invest_priority_fast env, eligibility, reentrancy, PRNG/clamp, commit branches, shadow/parallel, summary");
    return 0;
}
