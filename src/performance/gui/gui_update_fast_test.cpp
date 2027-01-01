#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <cstdint>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <initializer_list>

// Run the actual GUI callbacks against a synthetic session. No live hooks or wall clock.
namespace {
alignas(8) unsigned char game[0x5c9d6dc], app[0x610], logic[0x158], pause_state[0x21];
alignas(8) unsigned char gui[0x700], sub[0x158];
alignas(8) unsigned char tips[8][32];
uint32_t versions[16];
uint64_t epoch = 42 * (1ULL << 16);
uint64_t waits = 0;
unsigned mp_ms = 50;
uintptr_t caller;
long long now = 1;
}
#undef NOMINMAX
#define __builtin_return_address(depth) (game + caller)
#define QueryPerformanceCounter(q) ((q)->QuadPart = now)
#define GetForegroundWindow() nullptr
#include "gui_update_fast.cpp"
#undef GetForegroundWindow
#undef QueryPerformanceCounter
#undef __builtin_return_address

MH_STATUS WINAPI MH_CreateHook(void*, void*, void**) { return MH_ERROR_NOT_INITIALIZED; }
MH_STATUS WINAPI MH_RemoveHook(void*) { return MH_ERROR_NOT_INITIALIZED; }
uint64_t v3::pace::command_epoch() noexcept { return epoch; }
uint64_t v3::pace::command_wait_epoch() noexcept { return waits; }
unsigned v3::pace::mp_pace_ms() noexcept { return mp_ms; }
void v3::mp_gui_diag::on_gui_update_sample(uint32_t, uint32_t, bool, bool, bool, bool) noexcept {}

namespace {
using namespace v3::gui_update_fast;

enum class Change { none, before_walk, between_walks, after_walks, close, reenter,
                    replace, transient, command, version, refocus, change_session,
                    pause, slow, new_stamp, cleanup, change_root, resume };
Change change;
unsigned walks;

int WINAPI native_clear() { return 17; }

void WINAPI native_walk(void*, void*, uint16_t, void**) { ++walks; }

void WINAPI native_update(unsigned char* ctx) {
    store<uint16_t>(ctx + 0x4bc, load<uint16_t>(ctx + 0x4bc) + 1);
    if (change == Change::reenter) {
        change = Change::none;
        on_update_ctx(ctx);
    }
    if (change == Change::before_walk) store<uint32_t>(ctx + 0x1c4, 1);
    if (change == Change::pause) pause_state[0x20] = 1;
    if (change == Change::slow) store<int32_t>(logic + 0x70, 3);
    if (change == Change::new_stamp) store<uint16_t>(ctx + 0x4bc, load<uint16_t>(ctx + 0x4bc) + 1);
    caller = 0x38cfe8b;
    on_walk_root(nullptr, nullptr, 0, nullptr);
    if (change == Change::between_walks) store<uint32_t>(ctx + 0x1c4, 1);
    if (change == Change::replace) ++tips[0][8];
    if (change == Change::transient) store<uint32_t>(ctx + 0x1c4, 1);
    if (change == Change::command) epoch += v3::pace::ActivityScope::step;
    if (change == Change::resume) waits += v3::pace::ActivityScope::step - 1;
    if (change == Change::version) ++versions[12];
    if (change == Change::cleanup) assert(on_clear_registry() == 17);
    if (change == Change::change_root) store<uintptr_t>(ctx + 0xd8, load<uintptr_t>(ctx + 0xd8) + 1);
    if (change == Change::change_session) ++v3::session_reset::g_session_gen;
    caller = 0x38cfeae;
    on_walk_root(nullptr, nullptr, 0, nullptr);
    if (change == Change::after_walks) store<uint32_t>(ctx + 0x1c4, 1);
    if (change == Change::close || change == Change::transient) store<uint32_t>(ctx + 0x1c4, 0);
    if (change == Change::refocus) {
        store<uintptr_t>(ctx + 0x110, 7);
        store<uintptr_t>(ctx + 0x698, 7);
    }
}

void frame(unsigned expected, bool cacheable, Change event = Change::none) {
    change = event;
    walks = 0;
    caller = 0x239e88d;
    const auto stamp = load<uint16_t>(gui + 0x4bc);
    on_update_ctx(gui);
    if (walks != expected || tl_cache.valid != cacheable) {
        std::fprintf(stderr, "GUI role=%u time=%d tooltips=%u event=%d walks=%u cache=%d "
                     "speed=%d paused=%d focus_changed=%d\n",
                     game[0x5c9d578], load<int32_t>(logic + 8), load<uint32_t>(gui + 0x1c4),
                     static_cast<int>(event), walks, tl_cache.valid, load<int32_t>(logic + 0x70),
                     pause_state[0x20], load<uintptr_t>(gui + 0x110) != 0);
    }
    assert(walks == expected && tl_cache.valid == cacheable);
    assert(!current);
    const int visits = event == Change::reenter || event == Change::new_stamp ? 2 : (walks != 0);
    assert(load<uint16_t>(gui + 0x4bc) == static_cast<uint16_t>(stamp + visits));
}

void check_widget_lifetime() {
    image = game;
    orig_update_ctx = native_update;
    orig_walk_root = native_walk;
    orig_clear_registry = native_clear;
    hz = 1000;
    game[0x5c9d6db] = 1;
    store(game + 0x5c70d70, app);
    store(game + 0x5c70d28, pause_state);
    store<uint64_t>(app + 0x588, 4ULL | (6ULL << 32));
    store(app + 0x608, logic);
    store(gui + 0x448, sub);
    store(gui + 0x1b8, tips);
    store<int32_t>(gui + 0x1c0, 8);
    store(logic + 0x108, versions);
    store<int32_t>(logic + 0x110, 16);
    store<int32_t>(logic + 0x114, 16);
    for (auto& tip : tips) {
        store<uintptr_t>(tip, 1);
        store<uintptr_t>(tip + 8, 2);
    }
    store<int32_t>(logic + 0x70, 4);
    for (unsigned role = 0; role <= 2; ++role) {
        game[0x5c9d578] = static_cast<uint8_t>(role);
        // #30: sampled game hours from both reports. Focus never changes.
        for (int32_t date : {60098616, 60243720}) {
            ++v3::session_reset::g_session_gen;
            const auto start = date - v3::pace::kHoursPerTick;
            store(logic + 8, start - v3::pace::kStartupWarmupHours);
            frame(2, false);
            store(logic + 8, start);
            frame(2, true);
            frame(0, true);
            store(logic + 8, date);
            store<uint32_t>(gui + 0x1c4, 1);
            frame(2, true);
            frame(0, true);
            // Keep the same tooltip open across expiration. Never skip the first
            // frame after a simulation, binding or widget identity change.
            store(logic + 8, date + v3::pace::kHoursPerTick);
            frame(2, true);
            frame(0, true);
            epoch += v3::pace::ActivityScope::step;
            frame(2, true);
            assert(on_clear_registry() == 17);
            frame(2, true);
            frame(0, true);
            {
                v3::pace::ActivityScope busy(registry_epoch);
                frame(2, false);
            }
            ++epoch;
            frame(2, false);
            // A single command parked on the world lock is quiescent. Different
            // waits across frames still require equal versions and command identity.
            ++waits;
            frame(2, true);
            waits += 2 * v3::pace::ActivityScope::step;
            frame(0, true);
            ++versions[1];
            frame(2, true);
            ++epoch;
            frame(2, false);
            --epoch;
            frame(2, true);
            frame(1, false, Change::resume);
            frame(2, false);
            --epoch;
            frame(2, true);
            orig_clear_registry = nullptr;
            frame(2, false);
            orig_clear_registry = native_clear;
            frame(2, true);
            ++versions[13];
            frame(2, true);
            ++tips[0][0];
            frame(2, true);
            frame(0, true);
            for (auto event : {Change::replace, Change::command, Change::version,
                               Change::cleanup, Change::change_root}) {
                frame(1, false, event);
                frame(2, true);
            }
            for (auto event : {Change::pause, Change::slow, Change::new_stamp}) {
                frame(2, false, event);
                pause_state[0x20] = 0;
                store<int32_t>(logic + 0x70, 4);
                frame(2, true);
            }
            if (role) {
                mp_ms = 0;
                const auto before = tl_bindings.versions[0];
                ++versions[0];
                frame(2, false);
                assert(tl_bindings.versions[0] == before);
                mp_ms = 50;
                frame(2, true);
            }
            store<uint32_t>(gui + 0x1c4, 8);
            frame(2, true);
            frame(0, true);
            ++tips[6][8]; // Interior entry changes without changing stack depth or top.
            frame(2, true);
            store<uint32_t>(gui + 0x1c4, 9);
            frame(2, false);
            store<uint32_t>(gui + 0x1c4, 1);
            frame(2, true);
            frame(0, false, Change::refocus);
            frame(2, true);
            store<uintptr_t>(gui + 0x110, 0);
            store<uintptr_t>(gui + 0x698, 0);
            frame(2, true);
            store<int32_t>(logic + 0x114, 17);
            frame(2, false);
            store<int32_t>(logic + 0x114, 16);
            frame(2, false, Change::close);
            frame(2, false, Change::transient);
            frame(2, true);
            frame(0, true);
            for (auto event : {Change::before_walk, Change::between_walks, Change::after_walks}) {
                frame(event == Change::before_walk ? 2 : event == Change::between_walks ? 1 : 0,
                      false, event);
                frame(2, true);
                frame(0, true);
                frame(0, false, Change::close);
                frame(2, true);
            }
            // Start every combination with a reusable idle frame. Only uninterrupted
            // idle speed five may reuse it. Resuming must rebuild once before reuse.
            for (int speed = 0; speed < 5; ++speed) {
                for (unsigned flags = 0; flags < 16; ++flags) {
                    store<int32_t>(logic + 0x70, speed);
                    pause_state[0x20] = flags & 1u;
                    store<uintptr_t>(gui + 0x110, flags & 2u);
                    store<uint32_t>(gui + 0x1c4, flags >> 2);
                    const bool idle = speed == 4 && flags == 0;
                    const bool stable = speed == 4 && (flags & 3u) == 0;
                    frame(idle ? 0 : 2, stable);
                    if (stable) frame(0, true);
                    store<int32_t>(logic + 0x70, 4);
                    pause_state[0x20] = 0;
                    store<uintptr_t>(gui + 0x110, 0);
                    store<uint32_t>(gui + 0x1c4, 0);
                    frame(idle ? 0 : 2, true);
                    frame(0, true);
                }
            }
            frame(4, false, Change::reenter);
            frame(2, false);
            store(logic + 8, date + v3::pace::kHoursPerTick + v3::pace::kStartupWarmupHours);
            frame(2, true);
            frame(1, false, Change::change_session);
        }
    }
}

struct FakeCtx {
    uint16_t stamp = 100;
};

struct SimHarness {
    GuiUpdateCache cache{};
    unsigned long long skips = 0;
    unsigned long long runs = 0;

    // Mirrors on_update_ctx + on_walk_root behavior including #80a visit-stamp restore
    bool step(FakeCtx& ctx, const GuiUpdateInput& pre, const GuiUpdateInput& post,
              uint32_t tick_span = 1u, unsigned walks_called = 2u) {
        const bool skip = should_skip_widget_walk(pre, cache, tick_span);
        const uint16_t old_stamp = ctx.stamp;
        // 0x38cfe13 always increments [ctx+0x4bc]
        ctx.stamp = static_cast<uint16_t>(ctx.stamp + 1u);

        unsigned skipped = 0;
        unsigned ran = 0;
        for (unsigned i = 0; i < walks_called; ++i) {
            if (skip) ++skipped;
            else ++ran;
        }
        if (skip && skipped == 2u) {
            if (post.tt_cnt != pre.tt_cnt) cache.invalidate();
            ctx.stamp = old_stamp;
            ++skips;
            return true;
        }
        ++runs;
        if (!skip && should_record_after_run(pre, post, ran)) {
            cache.record(post);
        } else {
            cache.invalidate();
        }
        return false;
    }
};
} // namespace

int main() {
    using namespace v3::gui_update_fast;

    // clamp_gui_ticks ([1, 8]) & default kDefaultGuiTicks == 4u
    static_assert(kDefaultGuiTicks == 4u);
    assert(clamp_gui_ticks(0) == 1u);
    assert(clamp_gui_ticks(1) == 1u);
    assert(clamp_gui_ticks(4) == 4u);
    assert(clamp_gui_ticks(8) == 8u);
    assert(clamp_gui_ticks(99) == 8u);

    const GuiUpdateInput base{
        true,  // single_player
        true,  // in_game
        true,  // running
        false, // first_start_pending
        false, // recent_input
        false, // dirty_150
        true,  // focus_same
        true,  // past_startup_grace
        4,     // speed
        0x12340000ULL,
        60258576
    };

    // Cold cache never skips
    GuiUpdateCache c{};
    assert(!should_skip_widget_walk(base, c));
    c.record(base);
    assert(should_skip_widget_walk(base, c));

    // Every single guard must block skipping when violated
    auto t = base; t.single_player = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.in_game = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.running = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.first_start_pending = true; assert(!should_skip_widget_walk(t, c));
    t = base; t.recent_input = true; assert(!should_skip_widget_walk(t, c));
    t = base; t.dirty_150 = true; assert(!should_skip_widget_walk(t, c));
    t = base; t.focus_same = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.past_startup_grace = false; assert(!should_skip_widget_walk(t, c));
    for (int spd : {-1, 0, 1, 2, 3, 5}) {
        t = base; t.speed = spd; assert(!should_skip_widget_walk(t, c));
    }
    constexpr int32_t kH = v3::pace::kHoursPerTick; // 6 in-game hours per tick ([logic+8])
    static_assert(kH == 6);

    t = base; t.gui_ctx = 0; assert(!should_skip_widget_walk(t, c));
    t = base; t.gui_ctx = 0x56780000ULL; assert(!should_skip_widget_walk(t, c));
    // Default span is kDefaultGuiTicks == 4u (24h): skips +0..+18h, runs at +24h; explicit T=1 runs at +6h
    t = base; t.tick_date = base.tick_date + kH; assert(should_skip_widget_walk(t, c));
    t = base; t.tick_date = base.tick_date + 3 * kH; assert(should_skip_widget_walk(t, c));
    t = base; t.tick_date = base.tick_date + 4 * kH; assert(!should_skip_widget_walk(t, c));
    t = base; t.tick_date = base.tick_date + kH; assert(!should_skip_widget_walk(t, c, 1u));
    t = base; t.tick_date = base.tick_date - kH; assert(!should_skip_widget_walk(t, c, 4u)); // save reload backward jump

    // U1b cadence (V3PERF_GUI_TICKS=4 => 24 hours: skip ticks T, T+1 (+6h), T+2 (+12h), T+3 (+18h); run at T+4 (+24h))
    for (int d = 0; d < 4; ++d) {
        t = base; t.tick_date = base.tick_date + d * kH;
        assert(should_skip_widget_walk(t, c, 4u));
    }
    t = base; t.tick_date = base.tick_date + 4 * kH;
    assert(!should_skip_widget_walk(t, c, 4u));
    // User input still breaks U1b immediately even within tick span
    t = base; t.tick_date = base.tick_date + 2 * kH; t.recent_input = true;
    assert(!should_skip_widget_walk(t, c, 4u));

    // should_record_after_run guards
    assert(should_record_after_run(base, base, 2u));
    assert(!should_record_after_run(base, base, 1u));
    assert(!should_record_after_run(base, base, 0u));
    assert(!should_record_after_run(base, t, 2u));
    t = base; t.recent_input = true;
    assert(!should_record_after_run(base, t, 2u));

    // Stateful harness: U1a stamp preservation (#80a), intra-tick skip, instant invalidation
    SimHarness h{};
    FakeCtx ctx{42};
    assert(!h.step(ctx, base, base, 1u));
    assert(ctx.stamp == 43);
    assert(h.cache.valid && h.runs == 1 && h.skips == 0);

    // Intra-tick renders skip and preserve stamp 43
    assert(h.step(ctx, base, base, 1u));
    assert(ctx.stamp == 43);
    assert(h.step(ctx, base, base, 1u));
    assert(ctx.stamp == 43);
    assert(h.skips == 2 && h.runs == 1);

    // User input arrives mid-tick: runs immediately, increments stamp 43 -> 44, invalidates cache
    auto inp = base; inp.recent_input = true;
    assert(!h.step(ctx, inp, inp, 1u));
    assert(ctx.stamp == 44);
    assert(!h.cache.valid);

    // Next frame after input grace expires: runs once -> re-arms cache
    assert(!h.step(ctx, base, base, 1u));
    assert(ctx.stamp == 45);
    assert(h.cache.valid);
    assert(h.step(ctx, base, base, 1u));
    assert(ctx.stamp == 45);

    // Tick advances T -> T+1 (+6h) under U1a (span=1): runs full walk once, then skips again
    auto tnext = base; tnext.tick_date += kH;
    assert(!h.step(ctx, tnext, tnext, 1u));
    assert(ctx.stamp == 46);
    assert(h.step(ctx, tnext, tnext, 1u));
    assert(ctx.stamp == 46);

    // U1b (span=4 => 24h): skips T+1 (+6h), T+2 (+12h), T+3 (+18h); runs full walk at T+4 (+24h)
    for (int d = 1; d <= 3; ++d) {
        auto td = tnext; td.tick_date += d * kH;
        assert(h.step(ctx, td, td, 4u));
        assert(ctx.stamp == 46);
    }
    auto t4 = tnext; t4.tick_date += 4 * kH;
    assert(!h.step(ctx, t4, t4, 4u));
    assert(ctx.stamp == 47);
    assert(h.cache.last.tick_date == t4.tick_date);

    // Dirty flag set before call, cleared by 0x38cfe00 during run: runs full walk, re-arms cleanly
    auto dirty_pre = t4; dirty_pre.dirty_150 = true;
    assert(!h.step(ctx, dirty_pre, t4, 4u));
    assert(ctx.stamp == 48);
    assert(h.cache.valid);
    assert(h.step(ctx, t4, t4, 4u));
    assert(ctx.stamp == 48);

    // Startup grace not yet elapsed (e.g. Day 1..4 / #105): runs and invalidates
    auto warmup_not_done = t4; warmup_not_done.past_startup_grace = false;
    assert(!h.step(ctx, warmup_not_done, warmup_not_done, 4u));
    assert(!h.cache.valid);
    assert(ctx.stamp == 49);

    check_widget_lifetime();

    // End-to-end #105 WarmupTracker: ticks T0..T0+15 never skip, reload resets.
    {
        v3::pace::WarmupTracker wt{};
        SimHarness wh{};
        FakeCtx wctx{200};
        const int32_t t0 = 60258576;
        // Pre-unpause (first_start_pending=true) never arms or skips
        auto s = base; s.tick_date = t0; s.first_start_pending = true;
        s.past_startup_grace = wt.update_and_ready(s.in_game, s.running, s.first_start_pending, s.tick_date);
        assert(!s.past_startup_grace && !wt.armed);
        assert(!wh.step(wctx, s, s, 1u));

        // T0..T0+15 (+0..+90h): multiple frames per tick must NEVER skip during 16-tick warmup grace
        for (int d = 0; d < v3::pace::kStartupWarmupTicks; ++d) {
            auto f = base; f.tick_date = t0 + d * kH;
            f.past_startup_grace = wt.update_and_ready(f.in_game, f.running, f.first_start_pending, f.tick_date);
            assert(!f.past_startup_grace);
            assert(!wh.step(wctx, f, f, 1u));
            assert(!wh.step(wctx, f, f, 1u));
            assert(!wh.cache.valid);
        }
        assert(wh.skips == 0);

        // T0+16 (+96h): grace reached -> first frame runs full walk and populates cache, next frame skips!
        auto f16 = base; f16.tick_date = t0 + v3::pace::kStartupWarmupHours;
        f16.past_startup_grace = wt.update_and_ready(f16.in_game, f16.running, f16.first_start_pending, f16.tick_date);
        assert(f16.past_startup_grace);
        assert(!wh.step(wctx, f16, f16, 1u));
        assert(wh.cache.valid);
        assert(wh.step(wctx, f16, f16, 1u));
        assert(wh.skips == 1);

        // T=4 (1 day = 24h): ticks T0+17..T0+19 (+6,+12,+18h) skip; T0+20 (+24h) runs!
        for (int d = 1; d <= 3; ++d) {
            auto fd = f16; fd.tick_date = f16.tick_date + d * kH;
            fd.past_startup_grace = wt.update_and_ready(fd.in_game, fd.running, fd.first_start_pending, fd.tick_date);
            assert(fd.past_startup_grace);
            assert(wh.step(wctx, fd, fd, 4u));
        }
        auto f20 = f16; f20.tick_date = f16.tick_date + 4 * kH;
        f20.past_startup_grace = wt.update_and_ready(f20.in_game, f20.running, f20.first_start_pending, f20.tick_date);
        assert(!wh.step(wctx, f20, f20, 4u));

        // Pause mid-session does not reset warmup; unpause resumes skipping after one full walk
        auto paused = f20; paused.running = false;
        paused.past_startup_grace = wt.update_and_ready(paused.in_game, paused.running, paused.first_start_pending, paused.tick_date);
        assert(paused.past_startup_grace);
        assert(!wh.step(wctx, paused, paused, 1u));
        assert(!wh.cache.valid);
        f20.past_startup_grace = wt.update_and_ready(f20.in_game, f20.running, f20.first_start_pending, f20.tick_date);
        assert(f20.past_startup_grace);
        assert(!wh.step(wctx, f20, f20, 1u));
        assert(wh.step(wctx, f20, f20, 1u));

        // Reload (backward tick_date jump) resets warmup and blocks skipping for another 16 ticks (96h)
        auto rel = base; rel.tick_date = t0 + 2 * kH;
        rel.past_startup_grace = wt.update_and_ready(rel.in_game, rel.running, rel.first_start_pending, rel.tick_date);
        assert(!rel.past_startup_grace && wt.start_tick == t0 + 2 * kH);
        assert(!wh.step(wctx, rel, rel, 1u));
        assert(!wh.step(wctx, rel, rel, 1u));
    }

    // uint16_t wraparound on stamp restore (0xffff -> 0x0000 -> restored to 0xffff)
    ctx.stamp = 0xffffu;
    assert(!h.step(ctx, base, base, 1u));
    assert(ctx.stamp == 0x0000u);
    ctx.stamp = 0xffffu;
    assert(h.step(ctx, base, base, 1u));
    assert(ctx.stamp == 0xffffu);

    // Partial walks (< 2) must not record cache or restore stamp
    auto partial = base; partial.tick_date += 5;
    ctx.stamp = 70;
    assert(!h.step(ctx, partial, partial, 1u, 1u));
    assert(ctx.stamp == 71);
    assert(!h.cache.valid);

    // Multiplayer wall-clock skip (role 1 & 2, ignores tick_date, requires tt_cnt & cmd_epoch & all guards)
    {
        constexpr long long hz = 10'000'000LL;
        constexpr long long ms = hz / 1000LL;
        constexpr long long mp50 = 50 * ms;
        GuiUpdateInput mp_base{
            false, // single_player
            true,  // in_game
            true,  // running
            false, // first_start_pending
            false, // recent_input (150 ms)
            false, // dirty_150
            true,  // focus_same
            true,  // past_startup_grace
            4,     // speed
            0x22220000ULL,
            60258576,
            1u,    // mp_role = client
            0u,    // tt_cnt
            11u,   // cmd_epoch
            hz * 20
        };
        GuiUpdateCache mc{};
        assert(!should_skip_widget_walk_mp(mp_base, mc, mp50));
        assert(should_record_after_run(mp_base, mp_base, 2u));
        assert(!should_record_after_run(mp_base, mp_base, 1u));
        auto changed = mp_base;
        changed.mp_role = 2u;
        assert(!should_record_after_run(mp_base, changed, 2u));
        changed = mp_base;
        ++changed.cmd_epoch;
        assert(!should_record_after_run(mp_base, changed, 2u));
        mc.record(mp_base);

        // Within 50ms wall-clock window skips even when tick_date advances across a full game day!
        auto mt = mp_base;
        mt.tick_date += 4 * kH;
        mt.now_qpc = mp_base.now_qpc + 49 * ms;
        assert(should_skip_widget_walk_mp(mt, mc, mp50));
        // SP cache must never leak into MP, and MP cache must never leak into SP.
        auto sp_probe = base;
        assert(!should_skip_widget_walk(sp_probe, mc, 4u));
        GuiUpdateCache sc{};
        auto single = base; single.gui_ctx = mp_base.gui_ctx;
        sc.record(single);
        assert(!should_skip_widget_walk_mp(mt, sc, mp50));

        // Exact 50ms boundary runs full walk.
        mt = mp_base; mt.now_qpc = mp_base.now_qpc + 50 * ms;
        assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        // Every individual guard blocks MP skip.
        mt = mp_base; mt.mp_role = 0u; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.mp_role = 2u; assert(!should_skip_widget_walk_mp(mt, mc, mp50)); // role mismatch
        mt = mp_base; mt.mp_role = 3u; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.mp_role = 255u; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.in_game = false; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.running = false; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.first_start_pending = true; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.past_startup_grace = false; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.speed = 3; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.recent_input = true; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.dirty_150 = true; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.focus_same = false; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.tt_cnt = 4u; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.cmd_epoch = 12u; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.gui_ctx = 0x33330000ULL; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        mt = mp_base; mt.now_qpc = mp_base.now_qpc - 1; assert(!should_skip_widget_walk_mp(mt, mc, mp50));
        // V3PERF_MP_PACE_MS=0 disables MP skipping completely.
        assert(!should_skip_widget_walk_mp(mp_base, mc, 0));

        // Host role=2 works identically when recorded with role=2.
        auto host_in = mp_base; host_in.mp_role = 2u;
        mc.record(host_in);
        host_in.now_qpc += 20 * ms;
        assert(should_skip_widget_walk_mp(host_in, mc, mp50));
        for (uint8_t role : {1u, 2u}) {
            auto tip = mp_base; tip.mp_role = role; tip.tt_cnt = 1u;
            tip.cmd_epoch = v3::pace::ActivityScope::step;
            mc.record(tip);
            tip.now_qpc += ms;
            assert(should_skip_widget_walk_mp(tip, mc, mp50));
            tip.tick_date += kH;
            assert(!should_skip_widget_walk_mp(tip, mc, mp50));
        }
        mc.invalidate();
        assert(!should_skip_widget_walk_mp(host_in, mc, mp50));
    }

    std::puts("PASS gui_update_fast U1a-v2 guards, #105 +16-tick warmup grace, U1a/U1b cadence, stamp preservation, wrap-around, and MP wall-clock pacing");
    return 0;
}
