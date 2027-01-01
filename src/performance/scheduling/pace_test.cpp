#include "pace.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <initializer_list>

static void test_late_completion_after_reset() {
    using namespace v3::pace;
    std::atomic<unsigned long long> dispatched{100}, completed{99};
    const auto old = dispatched.load();
    complete_through(completed, dispatched.load());
    assert(completed.load() == 100);
    ++dispatched;
    complete_through(completed, old);
    assert(completed.load() < dispatched.load());
    complete_through(completed, dispatched.load());
    complete_through(completed, old);
    assert(completed.load() == 101);
}

int main() {
    using namespace v3::pace;
    test_late_completion_after_reset();
    std::atomic<uint64_t> activity{ActivityScope::step};
    const auto start = activity.load();
    {
        ActivityScope outer(activity);
        const auto first = activity.load();
        assert(ActivityScope::busy(first));
        {
            ActivityScope nested(activity);
            activity.fetch_add(ActivityScope::step); // Session reset during a command.
            assert(ActivityScope::busy(activity.load()));
        }
        assert(activity.load() != first && ActivityScope::busy(activity.load()));
    }
    assert(activity.load() != start && !ActivityScope::busy(activity.load()));
    assert(settled_game_phase(4ULL | (6ULL << 32)));
    for (uint64_t next : {0ULL, 1ULL, 2ULL, 3ULL, 4ULL, 5ULL, 7ULL, 0xffffffffULL})
        assert(!settled_game_phase(4ULL | (next << 32)));
    assert(!settled_game_phase(6ULL | (6ULL << 32)));
    assert(!settled_game_phase(6ULL | (4ULL << 32)));
    unsigned char pause[0x21]{};
    assert(!live_pause_byte(false, true, pause));
    assert(!live_pause_byte(true, false, pause));
    assert(!live_pause_byte(true, true, nullptr));
    assert(live_pause_byte(true, true, pause) == pause + 0x20);
    constexpr long long hz = 10'000'000LL;
    constexpr long long pace50 = hz / 20;
    PaceState base{true, true, true, true, false, false, 4, hz * 10 + pace50 / 2, hz * 10, hz * 10, pace50, hz};
    assert(should_pace(base));

    auto s = base;
    s.single_player = false; assert(!should_pace(s));
    s = base; s.in_game = false; assert(!should_pace(s));
    s = base; s.running = false; assert(!should_pace(s));
    s = base; s.has_dispatched = false; assert(!should_pace(s));
    s = base; s.recent_user_input = true; assert(!should_pace(s));
    for (int spd : {-1, 0, 1, 2, 3, 5}) {
        s = base; s.speed = spd; assert(!should_pace(s));
    }
    s = base; s.pace_ticks = 0; assert(!should_pace(s));
    s = base; s.last_render_qpc = 0; assert(!should_pace(s));
    s = base; s.now_qpc = s.last_dispatch_qpc + hz; assert(!should_pace(s));
    s = base; s.tick_in_flight = true;
    s.last_render_qpc = hz * 15; s.now_qpc = hz * 15 + pace50 / 2;
    assert(should_pace(s));
    s.last_render_qpc = hz * 70; s.now_qpc = hz * 70 + pace50 / 2;
    assert(should_pace(s));
    s.recent_user_input = true; assert(!should_pace(s));
    s.recent_user_input = false; s.running = false; assert(!should_pace(s));
    s.running = true; s.speed = 3; assert(!should_pace(s));
    s.speed = 4; s.last_render_qpc = hz * 130; s.now_qpc = hz * 130 + pace50 / 2;
    assert(!should_pace(s));
    s = base; s.activity_timeout_ticks = 0; assert(!should_pace(s));
    s = base; s.now_qpc = s.last_render_qpc + pace50; assert(!should_pace(s));
    s = base; s.now_qpc = s.last_render_qpc - 1; assert(!should_pace(s));

    // Wrap-safe 32-bit GetTickCount() check
    assert(input_is_recent(0x00000010u, 0xFFFFFFF0u, 250u));
    assert(!input_is_recent(0x00000100u, 0xFFFFFFF0u, 250u));
    assert(input_is_recent(500u, 251u, 250u));
    assert(!input_is_recent(500u, 250u, 250u));

    // clamp_pace_ms
    assert(clamp_pace_ms(0) == 0u);
    assert(clamp_pace_ms(33) == 33u);
    assert(clamp_pace_ms(50) == 50u);
    assert(clamp_pace_ms(100) == 100u);
    assert(clamp_pace_ms(250) == 100u);

    // compute_wait_ms
    assert(compute_wait_ms(100, 100, pace50, hz, false, 0) == 0u);
    assert(compute_wait_ms(100, 100, pace50, hz, false, 1) == 1u);
    assert(compute_wait_ms(100, 100, pace50, hz, false, 5) == 1u);
    assert(compute_wait_ms(hz * 10, hz * 10, pace50, hz, true, 0) == 16u);
    assert(compute_wait_ms(hz * 10 + pace50 - hz / 100, hz * 10, pace50, hz, true, 0) == 10u);
    assert(compute_wait_ms(hz * 10 + pace50 - 1, hz * 10, pace50, hz, true, 0) == 1u);
    assert(compute_wait_ms(hz * 10 + pace50, hz * 10, pace50, hz, true, 0) == 1u);

    // should_gate_lock (4 ms margin on 50 ms pace window -> gate up to 46 ms)
    constexpr long long margin4 = hz / 250LL;
    assert(should_gate_lock(true, false, true, false, hz * 10, hz * 10, pace50, hz));
    assert(should_gate_lock(true, false, true, false, hz * 10 + pace50 - margin4 - 1, hz * 10, pace50, hz));
    assert(!should_gate_lock(true, false, true, false, hz * 10 + pace50 - margin4, hz * 10, pace50, hz));
    assert(!should_gate_lock(false, false, true, false, hz * 10, hz * 10, pace50, hz));
    assert(!should_gate_lock(true, true, true, false, hz * 10, hz * 10, pace50, hz));
    assert(!should_gate_lock(true, false, false, false, hz * 10, hz * 10, pace50, hz));
    assert(!should_gate_lock(true, false, true, true, hz * 10, hz * 10, pace50, hz));
    assert(!should_gate_lock(true, false, true, false, hz * 10 - 1, hz * 10, pace50, hz));
    assert(!should_gate_lock(true, false, true, false, hz * 10, 0, pace50, hz));
    assert(!should_gate_lock(true, false, true, false, hz * 10, hz * 10, margin4, hz));
    assert(!should_gate_lock(true, false, true, false, hz * 10, hz * 10, pace50, 0));

    // is_voluntary_yield_site
    for (uintptr_t rva : {0x8eec4du, 0x9bbf18u, 0xbce74eu, 0xde16f1u, 0xe6c7d2u, 0xfc68a7u,
                          0x147be4au, 0x148027du, 0x14871aau, 0x14ea423u, 0x165c77du}) {
        assert(is_voluntary_yield_site(rva));
    }
    assert(!is_voluntary_yield_site(0x1480167u));
    assert(!is_voluntary_yield_site(0x1480316u));
    assert(!is_voluntary_yield_site(0u));

    // Post-render timestamping (Contract P1): slow render still enforces full pace_ms sim interval
    {
        constexpr long long ms = hz / 1000LL;
        const long long render_start = hz * 20;
        const long long render_60ms_done = render_start + 60 * ms;
        // Pre-render stamp regression check: stamping render_start allows back-to-back render at 0 ms
        PaceState pre_stamp{true, true, true, true, false, true, 4,
                            render_60ms_done, render_start, render_start, pace50, hz};
        assert(!should_pace(pre_stamp));
        // Post-render stamp: stamping render_60ms_done enforces full 50 ms sim interval after completion
        PaceState post_stamp = pre_stamp;
        post_stamp.last_render_qpc = render_60ms_done;
        assert(should_pace(post_stamp));
        assert(compute_wait_ms(post_stamp.now_qpc, post_stamp.last_render_qpc, pace50, hz, true, 0) == 16u);
        assert(should_gate_lock(true, false, true, false, post_stamp.now_qpc,
                                post_stamp.last_render_qpc, pace50, hz));
        post_stamp.now_qpc = render_60ms_done + 25 * ms;
        assert(should_pace(post_stamp));
        assert(should_gate_lock(true, false, true, false, post_stamp.now_qpc,
                                post_stamp.last_render_qpc, pace50, hz));
        post_stamp.now_qpc = render_60ms_done + 46 * ms - 1;
        assert(should_pace(post_stamp));
        assert(should_gate_lock(true, false, true, false, post_stamp.now_qpc,
                                post_stamp.last_render_qpc, pace50, hz));
        post_stamp.now_qpc = render_60ms_done + 46 * ms;
        assert(should_pace(post_stamp));
        assert(!should_gate_lock(true, false, true, false, post_stamp.now_qpc,
                                 post_stamp.last_render_qpc, pace50, hz));
        post_stamp.now_qpc = render_60ms_done + 50 * ms;
        assert(!should_pace(post_stamp));
        // Recent foreground input still bypasses pacing immediately after a slow render
        post_stamp.now_qpc = render_60ms_done + 1 * ms;
        post_stamp.recent_user_input = true;
        assert(!should_pace(post_stamp));
        // Moderate 30 ms render also enforces full 50 ms sim (not 20 ms)
        const long long render_30ms_done = render_start + 30 * ms;
        PaceState mod_post{true, true, true, true, false, true, 4,
                           render_30ms_done + 25 * ms, render_start, render_30ms_done, pace50, hz};
        assert(should_pace(mod_post));
        mod_post.last_render_qpc = render_start;
        assert(!should_pace(mod_post));
    }

    // Adaptive smooth speed-5 pacing (unattended 50/150 ms, interactive grace full FPS / 33 ms ref,
    // clamp_pace_max_ms >= 16, EWMA + ~1 s ramp)
    {
        constexpr long long ms = hz / 1000LL;
        constexpr long long pace33 = 33 * ms;
        constexpr long long pace66 = 66 * ms;
        constexpr long long pace150 = 150 * ms;
        constexpr long long pace250 = 250 * ms;

        assert(kDefaultPaceMs == 50u && kDefaultPaceMaxMs == 150u && kInteractivePaceMs == 33u);

        // clamp_pace_max_ms: [16, 250] and >= base_ms
        assert(clamp_pace_max_ms(0, 16u) == 16u);
        assert(clamp_pace_max_ms(10, 16u) == 16u);
        assert(clamp_pace_max_ms(16, 16u) == 16u);
        assert(clamp_pace_max_ms(33, 16u) == 33u);
        assert(clamp_pace_max_ms(66, 33u) == 66u);
        assert(clamp_pace_max_ms(150, 50u) == 150u);
        assert(clamp_pace_max_ms(250, 50u) == 250u);
        assert(clamp_pace_max_ms(400, 50u) == 250u);
        assert(clamp_pace_max_ms(30, 50u) == 50u);
        assert(clamp_pace_max_ms(60, 80u) == 80u);
        assert(clamp_pace_max_ms(100, 100u) == 100u);

        // EWMA dampens a single 70 ms spike (alpha = 1/4)
        AdaptivePaceTracker tr{};
        tr.record_gfx(0);
        assert(tr.ema_gfx_ticks == 0);
        tr.record_gfx(7 * ms);
        assert(tr.ema_gfx_ticks == 7 * ms);
        tr.record_gfx(70 * ms);
        assert(tr.ema_gfx_ticks == (21 * ms + 70 * ms) / 4LL);  // 22.75 ms, not 70 ms
        tr.reset();
        assert(tr.ema_gfx_ticks == 0);

        // adaptive_enabled=false preserves base_pace_ticks identically
        assert(compute_effective_pace_ticks(pace33, pace66, hz, true, 1200 * ms, 40 * ms, 3000 * ms, false, false) == pace33);

        // Below stall threshold and before 1 s unattended ramp stays at base_pace_ticks
        assert(compute_effective_pace_ticks(pace33, pace66, hz, true, 0, 0, 0, false, true) == pace33);
        assert(compute_effective_pace_ticks(pace33, pace66, hz, true, 250 * ms, 15 * ms, 1000 * ms, false, true) == pace33);
        assert(compute_effective_pace_ticks(pace33, pace66, hz, true, 100 * ms, 70 * ms, 999 * ms, false, true) == pace33);
        assert(compute_effective_pace_ticks(pace33, pace66, hz, true, -10 * ms, -1, -1, false, true) == pace33);

        // Heavy sustained gfx load ramps smoothly over [1 s, 2 s] unattended
        const long long mid_gfx =
            compute_effective_pace_ticks(pace33, pace66, hz, true, 0, 35 * ms, 1500 * ms, false, true);
        assert(mid_gfx == pace33 + (pace66 - pace33) / 2LL);
        assert(compute_effective_pace_ticks(pace33, pace66, hz, true, 0, 35 * ms, 2000 * ms, false, true) == pace66);
        // Single 70 ms spike (EMA 22.75 ms) even after 2 s only lifts gently, never jumps 3x
        const long long spike_eff =
            compute_effective_pace_ticks(pace33, pace66, hz, true, 0, (21 * ms + 70 * ms) / 4LL, 2000 * ms, false, true);
        assert(spike_eff > pace33 && spike_eff < pace66);

        // Long in-flight stall ramps smoothly over [250 ms, 1000 ms]
        const long long mid_stall =
            compute_effective_pace_ticks(pace33, pace66, hz, true, 625 * ms, 0, 0, false, true);
        assert(mid_stall == pace33 + (pace66 - pace33) / 2LL);
        assert(compute_effective_pace_ticks(pace33, pace66, hz, true, 1000 * ms, 0, 0, false, true) == pace66);
        assert(compute_effective_pace_ticks(pace50, pace250, hz, true, 1000 * ms, 5 * ms, 0, false, true) == pace250);

        // Instant dropback on recent foreground input or tick completion (idle)
        assert(compute_effective_pace_ticks(pace33, pace66, hz, true, 1200 * ms, 40 * ms, 3000 * ms, true, true) == pace33);
        assert(compute_effective_pace_ticks(pace33, pace66, hz, false, 1200 * ms, 40 * ms, 3000 * ms, false, true) == pace33);

        // Degenerate / disabled base or max <= base guards
        assert(compute_effective_pace_ticks(0, pace150, hz, true, 1000 * ms, 40 * ms, 2000 * ms, false, true) == 0);
        assert(compute_effective_pace_ticks(pace50, pace50, hz, true, 1000 * ms, 40 * ms, 2000 * ms, false, true) == pace50);
        assert(compute_effective_pace_ticks(pace50, pace50 / 2, hz, true, 1000 * ms, 40 * ms, 2000 * ms, false, true) == pace50);
        assert(compute_effective_pace_ticks(pace50, pace150, 0, true, 1000 * ms, 40 * ms, 2000 * ms, false, true) == pace50);

        // End-to-end unattended 50/150 dual-state vs interactive grace (full FPS / should_pace == false).
        {
            constexpr long long p50 = kDefaultPaceMs * ms;
            constexpr long long p150 = kDefaultPaceMaxMs * ms;
            assert(compute_effective_pace_ticks(p50, p150, hz, true, 100 * ms, 35 * ms, 0, false, true) == p50);
            assert(compute_effective_pace_ticks(p50, p150, hz, true, 100 * ms, 35 * ms, 1500 * ms, false, true) == 100 * ms);
            assert(compute_effective_pace_ticks(p50, p150, hz, true, 100 * ms, 35 * ms, 2000 * ms, false, true) == p150);
            assert(compute_effective_pace_ticks(p50, p150, hz, true, 100 * ms, 35 * ms, 2000 * ms, true, true) == p50);
            PaceState interactive{true, true, true, true, true, true, 4, hz * 31, hz * 30, hz * 31 - 10 * ms, p50, hz};
            assert(!should_pace(interactive));
            PaceState unattended = interactive;
            unattended.recent_user_input = false;
            unattended.pace_ticks = p150;
            assert(should_pace(unattended));
        }

        // End-to-end integration with should_pace & should_gate_lock at 66 ms max
        const long long eff = compute_effective_pace_ticks(pace33, pace66, hz, true, 1000 * ms, 35 * ms, 2000 * ms, false, true);
        assert(eff == pace66);
        const long long t_disp = hz * 30;
        const long long t_ren = t_disp + 1000 * ms;
        PaceState st{true, true, true, true, false, true, 4,
                     t_ren + 50 * ms, t_disp, t_ren, eff, hz};
        assert(should_pace(st));
        assert(should_gate_lock(true, false, true, false, t_ren + 62 * ms - 1, t_ren, eff, hz));
        assert(!should_gate_lock(true, false, true, false, t_ren + 62 * ms, t_ren, eff, hz));
        st.now_qpc = t_ren + 66 * ms;
        assert(!should_pace(st));
        st.now_qpc = t_ren + 20 * ms;
        st.recent_user_input = true;
        assert(!should_pace(st));
        st.recent_user_input = false;
        st.speed = 3;
        assert(!should_pace(st));
        st.speed = 4;
        st.running = false;
        assert(!should_pace(st));
    }

    // Startup warmup grace window (#105: 16 ticks = 96 in-game hours = 4 days, [logic+8] steps +6/tick)
    {
        WarmupTracker wt{};
        constexpr int32_t kH = kHoursPerTick;       // 6 hours/tick
        constexpr int32_t kG = kStartupWarmupHours; // 96 hours (16 ticks)
        static_assert(kH == 6 && kG == 96);

        // Menu / loading / first_start_pending / paused never arm
        assert(!wt.update_and_ready(false, true, false, 100));
        assert(!wt.armed);
        assert(!wt.update_and_ready(true, true, true, 100));
        assert(!wt.armed);
        assert(!wt.update_and_ready(true, false, false, 100));
        assert(!wt.armed);

        // First active frame arms start_tick=60257832 (1878.10.1.0); ticks +0..+15 (+0..+90h) stay unpaced
        assert(!wt.update_and_ready(true, true, false, 60257832));
        assert(wt.armed && wt.start_tick == 60257832);
        assert(!wt.update_and_ready(true, true, false, 60257832 + 15 * kH));
        // Pause mid-warmup preserves arming without resetting start_tick
        assert(!wt.update_and_ready(true, false, false, 60257832 + 15 * kH));
        assert(wt.armed && wt.start_tick == 60257832);
        // Exact +16 ticks (+96h = 1878.10.5.0) boundary enables pacing
        assert(wt.update_and_ready(true, true, false, 60257832 + kG));
        assert(wt.update_and_ready(true, true, false, 60257832 + 500 * kH));

        // Reset on leaving in_game (menu)
        assert(!wt.update_and_ready(false, true, false, 60260000));
        assert(!wt.armed);
        assert(!wt.update_and_ready(true, true, false, 60260000));
        assert(wt.start_tick == 60260000);
        assert(!wt.update_and_ready(true, true, false, 60260000 + kG - 1));
        assert(wt.update_and_ready(true, true, false, 60260000 + kG));

        // Reset on first_start_pending (save reload)
        assert(!wt.update_and_ready(true, true, true, 60257832));
        assert(!wt.armed);
        assert(!wt.update_and_ready(true, true, false, 60257832));
        assert(!wt.update_and_ready(true, true, false, 60257832 + 15 * kH));
        assert(wt.update_and_ready(true, true, false, 60257832 + 16 * kH));

        // Backward tick jump (even to start_tick < tick < last_tick) re-arms
        assert(!wt.update_and_ready(true, true, false, 60257832 + 5 * kH));
        assert(wt.armed && wt.start_tick == 60257832 + 5 * kH);
        assert(!wt.update_and_ready(true, true, false, 60257832 + 20 * kH));
        assert(wt.update_and_ready(true, true, false, 60257832 + 21 * kH));
        assert(!wt.update_and_ready(true, true, false, 60257000));
        assert(wt.armed && wt.start_tick == 60257000);
        assert(!wt.update_and_ready(true, true, false, 60257000 + 15 * kH));
        assert(wt.update_and_ready(true, true, false, 60257000 + 16 * kH));
        // Backward tick jump while paused resets cleanly
        assert(!wt.update_and_ready(true, false, false, 60256000));
        assert(!wt.armed);

        // Signed 32-bit extreme/negative wrap safety (int64_t diff)
        wt.reset();
        assert(!wt.update_and_ready(true, true, false, -120));
        assert(!wt.update_and_ready(true, true, false, -25));
        assert(wt.update_and_ready(true, true, false, -24));
        wt.reset();
        assert(!wt.update_and_ready(true, true, false, 0x7fffffa0));
        assert(!wt.update_and_ready(true, true, false, 0x7fffffff));
        wt.reset();
        assert(!wt.update_and_ready(true, true, false, -2147483648));
        assert(wt.update_and_ready(true, true, false, 100));
    }

    // Frame-limiter spin-yield cadence (1 yield per 256 calls) and 10 MHz QPC -> ns conversion
    {
        unsigned yields = 0;
        for (uint32_t i = 1; i <= 1024; ++i) {
            if (should_frame_pacer_yield(i)) {
                assert(i % 256u == 0u);
                ++yields;
            }
        }
        assert(yields == 4u);
        assert(qpc_10mhz_to_ns(0) == 0LL);
        assert(qpc_10mhz_to_ns(123456789LL) == 12345678900LL);
    }

    // Multiplayer idle render pacing (wall-clock 25..100ms, 0 disables, <1ms wakeup guards)
    {
        constexpr long long ms = hz / 1000LL;
        assert(kDefaultMpPaceMs == 50u && kMpInputGraceMs == 150u);
        assert(clamp_mp_pace_ms(0) == 0u);
        assert(clamp_mp_pace_ms(1) == 25u);
        assert(clamp_mp_pace_ms(24) == 25u);
        assert(clamp_mp_pace_ms(25) == 25u);
        assert(clamp_mp_pace_ms(50) == 50u);
        assert(clamp_mp_pace_ms(100) == 100u);
        assert(clamp_mp_pace_ms(250) == 100u);

        MpPaceState mb{1u, true, true, false, true, false, false, 4, 7u, 7u,
                       hz * 10 + 20 * ms, hz * 10, 50 * ms};
        assert(should_pace_mp(mb));
        auto m = mb; m.mp_role = 2u; assert(should_pace_mp(m));
        m = mb; m.mp_role = 0u; assert(!should_pace_mp(m));
        m = mb; m.mp_role = 3u; assert(!should_pace_mp(m));
        m = mb; m.mp_role = 255u; assert(!should_pace_mp(m));
        m = mb; m.mp_pace_ticks = 0; assert(!should_pace_mp(m));
        m = mb; m.in_game = false; assert(!should_pace_mp(m));
        m = mb; m.running = false; assert(!should_pace_mp(m));
        m = mb; m.first_start_pending = true; assert(!should_pace_mp(m));
        m = mb; m.past_startup_grace = false; assert(!should_pace_mp(m));
        m = mb; m.recent_user_input = true; assert(!should_pace_mp(m));
        m = mb; m.force_render_next = true; assert(!should_pace_mp(m)); // QS_ALLINPUT wakeup
        m = mb; m.speed = 3; assert(!should_pace_mp(m));
        m = mb; m.cmd_epoch = 8u; assert(!should_pace_mp(m));
        m = mb; m.last_render_qpc = 0; assert(!should_pace_mp(m));
        m = mb; m.now_qpc = m.last_render_qpc - 1; assert(!should_pace_mp(m));
        m = mb; m.now_qpc = m.last_render_qpc + 50 * ms; assert(!should_pace_mp(m));

        assert(compute_mp_wait_ms(hz * 10, hz * 10, 50 * ms, hz) == 50u);
        assert(compute_mp_wait_ms(hz * 10 + 20 * ms, hz * 10, 50 * ms, hz) == 30u);
        assert(compute_mp_wait_ms(hz * 10 + 50 * ms, hz * 10, 50 * ms, hz) == 0u);
        assert(compute_mp_wait_ms(hz * 10 + 1, hz * 10, 50 * ms, 0) == 0u);
        // 150ms MP input grace vs 250ms SP input grace
        assert(input_is_recent(1000u, 851u, kMpInputGraceMs));
        assert(!input_is_recent(1000u, 850u, kMpInputGraceMs));
    }

    // Issue #30 regression: gui_update_skip requires quiescent cmd_epoch tracking.
    // Verify ActivityScope busy transitions cleanly across single & nested commands.
    {
        std::atomic<uint64_t> cmd{ActivityScope::step};
        assert(!ActivityScope::busy(cmd.load()));
        {
            ActivityScope s1(cmd);
            assert(ActivityScope::busy(cmd.load()));
            {
                ActivityScope s2(cmd);
                assert(ActivityScope::busy(cmd.load()) && ActivityScope::depth(cmd.load()) == 2u);
            }
            assert(ActivityScope::busy(cmd.load()) && ActivityScope::depth(cmd.load()) == 1u);
        }
        assert(!ActivityScope::busy(cmd.load()));
        assert(cmd.load() != ActivityScope::step); // generation strictly advanced
    }
    std::puts("PASS pace guards, lock gate, yield sites, input wrap-around, wait scheduling, post-render stamp, adaptive pace, startup warmup, frame-pacer yield, and MP render pacing");
}
