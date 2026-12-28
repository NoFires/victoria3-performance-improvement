#include "mp_unlock.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace mu = v3::mp_unlock;

namespace {

void test_unlock_gate() {
#if defined(_WIN32) && defined(V3_PROFILE)
    namespace f = v3::feature;
    constexpr auto guard = f::mp_resync_guard;
    constexpr auto full = f::player | guard | f::mp_join_fast;
    constexpr auto ship = f::queue_eval_fast | guard;
    auto check = [](std::uint64_t mode, bool trace, const wchar_t* task, const wchar_t* unlock,
                    unsigned expected, const wchar_t* probe = nullptr, bool expect_probe = false) {
        ::SetEnvironmentVariableW(L"V3PERF_TASK_TEST", task);
        ::SetEnvironmentVariableW(L"V3PERF_MP_UNLOCK", unlock);
        ::SetEnvironmentVariableW(L"V3PERF_AI_PROBE", probe);
        mu::init(mode, trace);
        assert(mu::mask() == expected);
        assert(mu::probe_enabled() == expect_probe);
    };
    const auto task = std::to_wstring(full);
    check(full, true, task.c_str(), L"63", mu::kUnlockValidMask & ~mu::kUnlockJoinCombat);
    assert(mu::enabled_for_role(mu::kUnlockAstar, 1));
    assert(mu::enabled_for_role(mu::kUnlockAstar, 2));
    assert(!mu::enabled_for_role(mu::kUnlockAstar, 0));
    assert(!mu::enabled_for_role(mu::kUnlockAstar, 3));
    assert(!mu::enabled_for_role(mu::kUnlockAstar, 255));
    assert(!mu::enabled(65));
    check(f::player, true, nullptr, L"1", 0);
    check(f::player, true, std::to_wstring(f::player).c_str(), L"23", 0, L"1");
    check(full, true, nullptr, L"32", 0, L"1");
    check(full, false, task.c_str(), L"32", 0, L"1");
    check(full, true, std::to_wstring(ship).c_str(), L"32", 0);
    check(full, true, L"18446744073709551616", L"32", 0);
    check(full, true, L"+17651365469197731844", L"32", 0);
    check(full, true, task.c_str(), L"65", 0, L"1");
    check(full, true, task.c_str(), L"96", 96);
    check(full, false, task.c_str(), L"96", 0);
    for (auto value : {L"65", L"97", L"127", L"128", L"+96", L"0x60"})
        check(full, true, task.c_str(), value, 0);
    for (auto bit : {guard, f::mp_join_fast, f::queue_eval_fast, f::smart_pace})
        check(full ^ bit, true, std::to_wstring(full ^ bit).c_str(), L"96", 0);
    constexpr auto join = f::mp_join_fast | guard;
    const auto join_task = std::to_wstring(join);
    check(join, true, join_task.c_str(), L"64", mu::kUnlockJoinCombat);
    constexpr auto combined = join | f::smart_pace | f::queue_eval_fast;
    const auto both = std::to_wstring(combined);
    check(combined, true, both.c_str(), L"96", 96, L"1");
    for (auto role : {0,1,2,3,255}) {
        bool mp = role == 1 || role == 2;
        assert(mu::enabled_for_role(mu::kUnlockJoinCombat, role) == mp);
        assert(mu::enabled_for_role(mu::kUnlockShipQueueBatch, role) == mp);
    }
    for (auto bit : {f::smart_pace, f::queue_eval_fast, guard, f::mp_join_fast})
        check(combined ^ bit, true, std::to_wstring(combined ^ bit).c_str(), L"96", 0);
    for (auto value : {L"65", L"97", L"127", L"128", L"+96", L"0x60"})
        check(combined, true, both.c_str(), value, 0);
    check(combined, false, both.c_str(), L"96", 0);
    check(combined, true, task.c_str(), L"96", 0);
    check(combined, true, both.c_str(), L"64", 64);
    check(combined, true, both.c_str(), L"32", 32);
    check(join, false, join_task.c_str(), L"64", 0);
    check(join, true, task.c_str(), L"64", 0);
    for (auto bit : {f::mp_join_fast, guard})
        check(join ^ bit, true, std::to_wstring(join ^ bit).c_str(), L"64", 0);
    check(full, true, task.c_str(), L"32x", 0, L"1");
    check(ship, true, std::to_wstring(ship).c_str(), L"32", 32, L"1");
    assert(mu::enabled(mu::kUnlockShipQueueBatch));
    assert(!mu::enabled_for_role(mu::kUnlockDiplomacy, 1));
    assert(!mu::has_activity());
    constexpr std::uint64_t parents[]{f::diplomacy_fast, f::astar_fast, f::supply_astar_fast,
                                      f::supply_astar_fast, f::market_delta_fast, f::queue_eval_fast};
    for (unsigned i = 0; i < 6; ++i) {
        const auto raw = std::to_wstring(1u << i);
        const auto mode = guard | parents[i];
        check(mode, true, std::to_wstring(mode).c_str(), raw.c_str(), 1u << i);
        check(full & ~parents[i], true, std::to_wstring(full & ~parents[i]).c_str(), raw.c_str(), 0);
    }
    check(ship, true, std::to_wstring(ship).c_str(), L"33", 0);
    constexpr auto retired = ship | (1ULL << 47);
    check(retired, true, std::to_wstring(retired).c_str(), L"32", 0);
    check(full, true, task.c_str(), nullptr, 0, L"1", true);
    check(full, true, task.c_str(), L"0", 0, L"1", true);
    check(full, true, task.c_str(), nullptr, 0, L"01");
    check(full, true, task.c_str(), nullptr, 0);
    check(full, false, task.c_str(), nullptr, 0, L"1");
    check(full, true, nullptr, nullptr, 0, L"1");
    check(f::player, true, std::to_wstring(f::player).c_str(), nullptr, 0, L"1");
    check(full, true, nullptr, nullptr, 0);
#else
    assert(!mu::enabled(mu::kUnlockShipQueueBatch));
    assert(!mu::enabled_for_role(mu::kUnlockAstar, 1));
    assert(!mu::probe_enabled());
#endif
}

void test_parse_digits() {
    std::uint64_t v = 999;
    assert(!mu::parse_unlock_env_digits(nullptr, v));
    assert(!mu::parse_unlock_env_digits(L"", v));
    assert(!mu::parse_unlock_env_digits(L"abc", v));
    assert(!mu::parse_unlock_env_digits(L"12a", v));
    assert(!mu::parse_unlock_env_digits(L"1234567890123456789", v)); // 19 digits rejected
    assert(mu::parse_unlock_env_digits(L"0", v) && v == 0ULL);
    assert(mu::parse_unlock_env_digits(L"31", v) && v == 31ULL);
}

void test_ema_inversion_no_overflow() {
    // Normal sample: before=500, true_us=1200 -> new = (1200 + 4*500)*20000/100000 = 640
    assert(mu::invert_updateai_ema_us(500, 640) == 1200LL);
    // Exact 21.8s spike: before=100, true_us=21,800,000 -> new = 4,360,080
    // Would overflow if 5*after or 4*before were wrong or near int32 boundary.
    assert(mu::invert_updateai_ema_us(100, 4360080) == 21800000LL);
    // Large int32 values where 5*after exceeds INT32_MAX (2,147,483,647)
    const std::int32_t big_before = 1000000000;
    const std::int32_t big_after = 1200000000;
    assert(mu::invert_updateai_ema_us(big_before, big_after) == 2000000000LL);
    // Exact formula preserves negative deltas before tracker clamping.
    assert(mu::invert_updateai_ema_us(1000, 799) == -5LL);
    // Simulated 0x161a4f1..0x161a536 half-away-from-zero rounding bound (<= 2 us error)
    const std::int32_t cases_old[] = {0, 1, 17, 500, 12345, 5000000};
    const std::int64_t cases_us[] = {0, 1, 3, 7, 999, 21813500, 47200100};
    for (std::int32_t old_v : cases_old) {
        for (std::int64_t us : cases_us) {
            const std::int64_t num = (us + 4LL * old_v) * 20000LL;
            const std::int32_t after_v = static_cast<std::int32_t>((num + 50000LL) / 100000LL);
            const std::int64_t est = mu::invert_updateai_ema_us(old_v, after_v);
            const std::int64_t err = est >= us ? (est - us) : (us - est);
            assert(err <= 2LL);
        }
    }
}

void test_tracker_top8_and_format_bounds() {
    static mu::UpdateAiEmaTracker tr{};
    tr.reset();
    assert(!tr.has_activity(0u));
    assert(tr.has_activity(mu::kUnlockDiplomacy));

    tr.record_prep(25000);
    tr.record_overflow();
    tr.record_invalid();

    // Insert 12 actions in a single batched lock acquisition; verify descending Top-8 keeps 10000..3000.
    mu::UpdateAiEmaTracker::ActionSample batch[12]{};
    for (int i = 1; i <= 10; ++i) {
        batch[i - 1] = mu::UpdateAiEmaTracker::ActionSample{
            i, static_cast<std::uint32_t>(100 + i), static_cast<std::int64_t>(i) * 1000LL};
    }
    batch[10] = mu::UpdateAiEmaTracker::ActionSample{99, 777u, 500LL}; // unknown action_id >= 64
    batch[11] = mu::UpdateAiEmaTracker::ActionSample{3, 555u, -42LL};  // negative clamped to 0
    tr.record_worker_batch(20000, batch, 12);

    // Simulate contended leaf spinlock -> lock_drops increments instead of silent loss.
    assert(!tr.lock_.test_and_set(std::memory_order_acquire));
    tr.record_worker_batch(1234, batch, 1);
    tr.lock_.clear(std::memory_order_release);

    assert(tr.lock_drops_.load(std::memory_order_relaxed) == 1u);
    assert(tr.action_samples_ == 12u);
    assert(tr.unknown_action_calls_ == 1u);
    assert(tr.overflow_batches_ == 1u);
    assert(tr.invalid_batches_ == 1u);
    assert(tr.top_[0].action_id == 10 && tr.top_[0].us == 10000LL && tr.top_[0].owner_id == 110u);
    assert(tr.top_[7].action_id == 3 && tr.top_[7].us == 3000LL && tr.top_[7].owner_id == 103u);

    // Bounds checks: cap=0, cap=1, cap=32, full cap.
    char tiny[32]{};
    assert(tr.format_summary(nullptr, 32, 0x15u) == 0u);
    assert(tr.format_summary(tiny, 0, 0x15u) == 0u);
    assert(tr.format_summary(tiny, 1, 0x15u) == 0u && tiny[0] == '\0');
    const std::size_t n32 = tr.format_summary(tiny, sizeof(tiny), 0x15u);
    assert(n32 < sizeof(tiny) && tiny[n32] == '\0');

    char full[2048]{};
    const std::size_t nf = tr.format_summary(full, sizeof(full), 0x15u);
    assert(nf > 0 && nf < sizeof(full) && full[nf] == '\0');
    assert(std::strstr(full, "[updateai_ema_top]") != nullptr);
    assert(std::strstr(full, "mp_unlock_mask=0x15") != nullptr);
    assert(std::strstr(full, "prep_calls=1") != nullptr);
    assert(std::strstr(full, "prep_us_total=25000") != nullptr);
    assert(std::strstr(full, "worker_us_sum=20000") != nullptr);
    assert(std::strstr(full, "outer_minus_worker_us") == nullptr);
    assert(std::strstr(full, "overflow_batches=1") != nullptr);
    assert(std::strstr(full, "invalid_batches=1") != nullptr);
    assert(std::strstr(full, "lock_drops=1") != nullptr);
    assert(std::strstr(full, "#1(a=10,own=110,us=10000)") != nullptr);
    assert(std::strstr(full, "#8(a=3,own=103,us=3000)") != nullptr);
    assert(std::strstr(full, "actions_top=a10(c=1,tot=10000,max=10000)") != nullptr);
}

} // namespace

int main() {
    test_unlock_gate();
    test_parse_digits();
    test_ema_inversion_no_overflow();
    test_tracker_top8_and_format_bounds();
    std::printf("mp_unlock_test: ok\n");
    return 0;
}
