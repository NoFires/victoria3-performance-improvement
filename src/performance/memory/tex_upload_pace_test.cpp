#include "tex_upload_pace.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>

namespace tp = v3::tex_upload_pace;

int main() {
    assert(tp::parse_budget_mb(nullptr) == 24u);
    assert(tp::parse_budget_mb("") == 24u);
    assert(tp::parse_budget_mb("bad") == 24u);
    assert(tp::parse_budget_mb("-5") == 24u);
    assert(tp::parse_budget_mb("0") == 0u);
    assert(tp::parse_budget_mb("1") == 1u);
    assert(tp::parse_budget_mb("48") == 48u);
    assert(tp::parse_budget_mb("256") == 256u);
    assert(tp::parse_budget_mb("999") == 256u);

    alignas(16) unsigned char streamer[0x200]{};
    std::uint64_t fake_now = 1000ULL;
    unsigned sleeps = 0;
    bool advance_clock = true;
    auto now_fn = [&]() noexcept { return fake_now; };
    auto sleep_fn = [&]() noexcept {
        ++sleeps;
        if (advance_clock) fake_now += 1ULL;
    };

    tp::Bucket b{};
    bool aborted = false;
    constexpr std::uint32_t kBudget = 24u << 20;

    // 1. Evictions (delta <= 0) never wait and never consume budget.
    assert(tp::pace_upgrade(b, streamer, -(32LL << 20), kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(tp::pace_upgrade(b, streamer, 0, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(!aborted && sleeps == 0u && b.count == 0u && b.bytes == 0u);

    // 2. Six 1 MiB uploads fit in one 16 ms window with zero wait; 7th waits until window elapses.
    for (int i = 0; i < 6; ++i) {
        assert(tp::pace_upgrade(b, streamer, 1LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
        assert(!aborted);
    }
    assert(sleeps == 0u && b.count == 6u);
    const unsigned waited_cnt = tp::pace_upgrade(b, streamer, 1LL << 20, kBudget, 6, now_fn, sleep_fn, aborted);
    assert(!aborted && waited_cnt == 16u && sleeps == 16u && b.count == 1u);

    // 3. Byte budget: 16 MiB + 8 MiB pass, next 4 MiB waits.
    b = {};
    sleeps = 0;
    fake_now = 2000ULL;
    assert(tp::pace_upgrade(b, streamer, 16LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(tp::pace_upgrade(b, streamer, 8LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(sleeps == 0u);
    assert(tp::pace_upgrade(b, streamer, 4LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 16u);
    assert(!aborted && b.bytes == (4u << 20) && b.count == 1u);

    // 4. Single oversized texture on fresh window never deadlocks.
    b = {};
    sleeps = 0;
    fake_now = 3000ULL;
    assert(tp::pace_upgrade(b, streamer, 32LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(!aborted && sleeps == 0u && b.count == 1u);

    // 5. Stop / pause flags abort waiting immediately without sleeping.
    streamer[tp::kOffStopFlag] = 1u;
    assert(tp::pace_upgrade(b, streamer, 1LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(aborted && sleeps == 0u);
    streamer[tp::kOffStopFlag] = 0u;
    streamer[tp::kOffPauseFlag] = 1u;
    assert(tp::pace_upgrade(b, streamer, 1LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(aborted && sleeps == 0u);
    streamer[tp::kOffPauseFlag] = 0u;

    // 6. Stalled clock is hard-capped at 25 ms slices and resets the window cleanly.
    b = {};
    sleeps = 0;
    fake_now = 4000ULL;
    advance_clock = false;
    assert(tp::pace_upgrade(b, streamer, 24LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(tp::pace_upgrade(b, streamer, 1LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 25u);
    assert(!aborted && sleeps == 25u && b.count == 1u && b.bytes == (1u << 20));

    // 7. Clock backwards refills safely.
    fake_now = 100ULL;
    advance_clock = true;
    sleeps = 0;
    assert(tp::pace_upgrade(b, streamer, 1LL << 20, kBudget, 6, now_fn, sleep_fn, aborted) == 0u);
    assert(!aborted && b.start_ms == 100ULL && b.count == 1u);

    // 8. Hook status accessor (and V3_PROFILE observer forwarding without frame_telemetry.hpp).
    assert(!tp::is_hooked());
#ifdef V3_PROFILE
    static int obs_calls = 0;
    static long long obs_last_dt = -1;
    tp::g_orig = [](unsigned char*, const tp::StreamReq*) noexcept {};
    tp::set_observer([](long long dt_qpc) noexcept {
        ++obs_calls;
        obs_last_dt = dt_qpc;
    });
    tp::StreamReq req{0, 0, nullptr, 0};
    tp::hook_stream_apply(streamer, &req);
    assert(obs_calls == 1 && obs_last_dt >= 0);
    tp::set_observer(nullptr);
    tp::g_orig = nullptr;
#endif

    std::puts("PASS tex_upload_pace_test: env parse, evictions, byte/count bucket, oversize, abort, 25ms cap");
    return 0;
}
