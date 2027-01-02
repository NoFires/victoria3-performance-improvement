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
#include <thread>

// Run the actual GUI callbacks against a synthetic session. No live hooks or wall clock.
namespace {
alignas(8) unsigned char game[0x5c9d6dc], app[0x610], logic[0x158], pause_state[0x21];
alignas(8) unsigned char gui[0x700], sub[0x158];
uint64_t epoch = 42 * (1ULL << 16);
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
unsigned v3::pace::mp_pace_ms() noexcept { return mp_ms; }
void v3::mp_gui_diag::on_gui_update_sample(uint32_t, uint32_t, bool, bool, bool, bool) noexcept {}

namespace {
using namespace v3::gui_update_fast;

void reset_ui_thread_for_test() noexcept {
    g_ui_tid.store(0u, std::memory_order_release);
    g_ui = {};
}

enum class Change { none, before_walk, between_walks, after_walks, open_tip_between,
                    close, reenter, command, refocus, change_session,
                    pause, slow, new_stamp, change_root, tick_between, external_dirty };
Change change;
unsigned walks;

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
    if (change == Change::open_tip_between) store<uint32_t>(ctx + 0x1c4, 1);
    if (change == Change::command) epoch += v3::pace::ActivityScope::step;
    if (change == Change::external_dirty) mark_gui_dirty();
    if (change == Change::tick_between) store<int32_t>(logic + 8, load<int32_t>(logic + 8) + 6);
    if (change == Change::change_root) store<uintptr_t>(ctx + 0xd8, load<uintptr_t>(ctx + 0xd8) + 1);
    if (change == Change::change_session) ++v3::session_reset::g_session_gen;
    caller = 0x38cfeae;
    on_walk_root(nullptr, nullptr, 0, nullptr);
    if (change == Change::after_walks) store<uint32_t>(ctx + 0x1c4, 1);
    if (change == Change::close) store<uint32_t>(ctx + 0x1c4, 0);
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
    if (walks != expected || g_ui.cache.valid != cacheable) {
        std::fprintf(stderr, "GUI role=%u time=%d tooltips=%u event=%d walks=%u cache=%d "
                     "speed=%d paused=%d focus_changed=%d epoch=%llu\n",
                     game[0x5c9d578], load<int32_t>(logic + 8), load<uint32_t>(gui + 0x1c4),
                     static_cast<int>(event), walks, g_ui.cache.valid, load<int32_t>(logic + 0x70),
                     pause_state[0x20], load<uintptr_t>(gui + 0x110) != 0,
                     static_cast<unsigned long long>(epoch));
    }
    assert(walks != 1u); // Strictly all-or-nothing: NEVER half-skip!
    assert(walks == expected && g_ui.cache.valid == cacheable);
    assert(!g_ui.current);
    const int visits = event == Change::reenter || event == Change::new_stamp
                           ? 2
                           : (event == Change::change_session ? 1 : (walks != 0));
    assert(load<uint16_t>(gui + 0x4bc) == static_cast<uint16_t>(stamp + visits));
}

void check_issue30_and_all_or_nothing() {
    reset_ui_thread_for_test();
    image = game;
    orig_update_ctx = native_update;
    orig_walk_root = native_walk;
    hz = 1000;
    gui_tick_span = kDefaultGuiTicks;
    game[0x5c9d6db] = 1;
    store(game + 0x5c70d70, app);
    store(game + 0x5c70d28, pause_state);
    store<uint64_t>(app + 0x588, 4ULL | (6ULL << 32));
    store(app + 0x608, logic);
    store(gui + 0x448, sub);
    store<int32_t>(logic + 0x70, 4);
    store<uint32_t>(gui + 0x1c4, 0);
    store<uintptr_t>(gui + 0x110, 0);
    store<uintptr_t>(gui + 0x698, 0);
    pause_state[0x20] = 0;

    for (unsigned role = 0; role <= 2; ++role) {
        game[0x5c9d578] = static_cast<uint8_t>(role);
        // Issue #30 exact sampled game hours from both crash reports.
        for (int32_t date : {60098616, 60243720}) {
            ++v3::session_reset::g_session_gen;
            epoch = 42 * v3::pace::ActivityScope::step;
            const auto start = date - v3::pace::kHoursPerTick;
            store(logic + 8, start - v3::pace::kStartupWarmupHours);
            frame(2, false); // warmup not ready
            store(logic + 8, start);
            frame(2, true);  // arms cache
            frame(0, true);  // same tick, quiescent, tt_cnt==0 -> skips both walks!
            const auto before_dirty = gui_dirty_epoch();
            std::thread(mark_gui_dirty).join();
            assert(gui_dirty_epoch() == before_dirty + 1);
            frame(2, true);  // external update forces a fresh pair without touching dirty_150
            frame(0, true);

            // Cross-tick (+6h) MUST run even when tt_cnt == 0 (closes Issue #30 cross-tick hole!).
            store(logic + 8, date);
            frame(2, true);
            frame(0, true);

            // Any tooltip open (tt_cnt > 0) MUST NEVER cache or skip!
            store<uint32_t>(gui + 0x1c4, 1);
            frame(2, false);
            frame(2, false);
            store<uint32_t>(gui + 0x1c4, 8);
            frame(2, false);
            store<uint32_t>(gui + 0x1c4, 0);
            frame(2, true);
            frame(0, true);

            // In-flight command / tick (ActivityScope::busy) MUST NEVER skip or record even at same tick_date!
            epoch += v3::pace::ActivityScope::step + 1ULL; // depth == 1
            frame(2, false);
            frame(2, false);
            epoch += v3::pace::ActivityScope::step - 1ULL; // depth == 0
            frame(2, true);
            frame(0, true);

            // Event between Walk 1 and Walk 2 when Walk 1 was skipped: MUST still skip Walk 2
            // (all-or-nothing, walks == 0, NEVER walks == 1), restore stamp, and invalidate cache!
            for (auto event : {Change::between_walks, Change::open_tip_between,
                               Change::command, Change::tick_between, Change::external_dirty,
                               Change::change_root, Change::change_session}) {
                const auto saved_date = load<int32_t>(logic + 8);
                const auto saved_root = load<uintptr_t>(gui + 0xd8);
                const auto saved_tip = load<uint32_t>(gui + 0x1c4);
                frame(0, false, event);
                store(logic + 8, saved_date);
                store<uintptr_t>(gui + 0xd8, saved_root);
                store<uint32_t>(gui + 0x1c4, saved_tip);
                if (event == Change::change_session) {
                    // Session change resets warmup grace; require advancing past grace before caching.
                    frame(2, false);
                    store(logic + 8, saved_date + v3::pace::kStartupWarmupHours);
                }
                frame(2, true);
                frame(0, true);
            }

            // Events before/after walks invalidate cleanly with all-or-nothing.
            frame(2, false, Change::before_walk);
            store<uint32_t>(gui + 0x1c4, 0);
            frame(2, true);
            frame(0, false, Change::after_walks);
            store<uint32_t>(gui + 0x1c4, 0);
            frame(2, true);
            frame(0, false, Change::refocus);
            store<uintptr_t>(gui + 0x110, 0);
            store<uintptr_t>(gui + 0x698, 0);
            frame(2, true);

            for (auto event : {Change::pause, Change::slow, Change::new_stamp}) {
                frame(2, false, event);
                pause_state[0x20] = 0;
                store<int32_t>(logic + 0x70, 4);
                frame(2, true);
            }

            // V3PERF_GUI_TICKS=0 truly disables skipping even in idle same-tick SP+MP frames!
            frame(0, true);
            gui_tick_span = 0u;
            frame(2, false);
            frame(2, false);
            gui_tick_span = kDefaultGuiTicks;
            frame(2, true);
            frame(0, true);

            // Reentrancy invalidates cleanly and resets warmup grace.
            frame(4, false, Change::reenter);
            frame(2, false);
            store(logic + 8, load<int32_t>(logic + 8) + v3::pace::kStartupWarmupHours);
            frame(2, true);
        }
    }

    // Foreign thread passthrough: never touches g_ui or corrupts main UI thread's cache.
    game[0x5c9d578] = 0u;
    frame(2, true);
    frame(0, true);
    unsigned foreign_walks = 0;
    std::thread foreign([&]() {
        change = Change::none;
        walks = 0;
        caller = 0x239e88d;
        on_update_ctx(gui);
        foreign_walks = walks;
    });
    foreign.join();
    assert(foreign_walks == 2u);
    assert(g_ui.cache.valid); // untouched by foreign thread
    store<uint16_t>(gui + 0x4bc, static_cast<uint16_t>(load<uint16_t>(gui + 0x4bc) - 1u));
    frame(0, true); // main thread still hits cleanly!

    // Non-0x239e88d UI-thread call sites: unbound never claims g_ui_tid, top-level invalidates
    // cache, and nested cross-context calls never skip the inner gui_ctx2 walks.
    {
        alignas(8) unsigned char gui2[0x700]{};
        alignas(8) unsigned char mgr2[0x10]{}, main2[0x10]{}, overlay2[0x10]{};
        store(gui2 + 0x428, mgr2);
        store(gui2 + 0xd0, main2);
        store(gui2 + 0xd8, overlay2);

        unsigned gui2_walks = 0;
        orig_walk_root = +[](void*, void*, uint16_t, void**) { ++walks; };
        auto nested_update = +[](unsigned char* ctx) {
            store<uint16_t>(ctx + 0x4bc, load<uint16_t>(ctx + 0x4bc) + 1);
            caller = 0x38cfe8b;
            on_walk_root(load<void*>(ctx + 0x428), load<void*>(ctx + 0xd0), 0, nullptr);
            caller = 0x38cfeae;
            on_walk_root(load<void*>(ctx + 0x428), load<void*>(ctx + 0xd8), 0, nullptr);
        };
        static unsigned char* nested_ctx = nullptr;
        static unsigned* nested_walks_ptr = nullptr;
        static int nested_phase = 0; // 1 = before Walk 1, 2 = between Walk 1 and Walk 2
        static void (WINAPI* nested_fn)(unsigned char*) = nullptr;
        nested_ctx = gui2;
        nested_walks_ptr = &gui2_walks;
        nested_fn = nested_update;

        // Unbound non-0x239e88d call must pass through without claiming g_ui_tid.
        reset_ui_thread_for_test();
        orig_update_ctx = nested_update;
        walks = 0;
        caller = 0x2345d06;
        on_update_ctx(gui);
        assert(walks == 2u);
        assert(g_ui_tid.load(std::memory_order_acquire) == 0u);

        // Bind on 0x239e88d, warm cache, then verify top-level 0x2345d06 invalidates cache.
        store(logic + 8, 60098616);
        frame(2, false);
        store(logic + 8, 60098616 + v3::pace::kStartupWarmupHours);
        frame(2, true);
        frame(0, true);
        walks = 0;
        caller = 0x2345d06;
        on_update_ctx(gui);
        assert(walks == 2u && !g_ui.cache.valid);

        // Nested 0x2345d06 on gui2 BEFORE outer Walk 1: inner runs 2, outer runs 2, cache invalid.
        orig_update_ctx = +[](unsigned char* ctx) {
            if (ctx == nested_ctx) {
                const unsigned before = walks;
                nested_fn(ctx);
                *nested_walks_ptr += walks - before;
                return;
            }
            store<uint16_t>(ctx + 0x4bc, load<uint16_t>(ctx + 0x4bc) + 1);
            if (nested_phase == 1) {
                nested_phase = 0;
                caller = 0x2345d06;
                on_update_ctx(nested_ctx);
            }
            caller = 0x38cfe8b;
            on_walk_root(load<void*>(ctx + 0x428), load<void*>(ctx + 0xd0), 0, nullptr);
            if (nested_phase == 2) {
                nested_phase = 0;
                caller = 0x2345d06;
                on_update_ctx(nested_ctx);
            }
            caller = 0x38cfeae;
            on_walk_root(load<void*>(ctx + 0x428), load<void*>(ctx + 0xd8), 0, nullptr);
        };
        store(logic + 8, load<int32_t>(logic + 8) + v3::pace::kStartupWarmupHours);
        frame(2, true);
        gui2_walks = 0;
        nested_phase = 1;
        walks = 0;
        caller = 0x239e88d;
        on_update_ctx(gui);
        assert(gui2_walks == 2u && walks == 4u && !g_ui.cache.valid && !g_ui.current);

        // Nested 0x2345d06 on gui2 BETWEEN outer Walk 1 (skipped) and Walk 2:
        // gui2 MUST still run both walks (never skipped), outer stays all-or-nothing (0 walks),
        // cache invalidated, and outer stamp left untouched due to !same_owner().
        store(logic + 8, load<int32_t>(logic + 8) + v3::pace::kStartupWarmupHours);
        frame(2, false);
        store(logic + 8, load<int32_t>(logic + 8) + v3::pace::kStartupWarmupHours);
        frame(2, true);
        const auto outer_stamp = load<uint16_t>(gui + 0x4bc);
        gui2_walks = 0;
        nested_phase = 2;
        walks = 0;
        caller = 0x239e88d;
        on_update_ctx(gui);
        assert(gui2_walks == 2u && walks == 2u && !g_ui.cache.valid && !g_ui.current);
        assert(load<uint16_t>(gui + 0x4bc) == static_cast<uint16_t>(outer_stamp + 1u));

        orig_update_ctx = native_update;
        orig_walk_root = native_walk;
    }
}

struct FakeCtx {
    uint16_t stamp = 100;
};

struct SimHarness {
    GuiUpdateCache cache{};
    unsigned long long skips = 0;
    unsigned long long runs = 0;

    bool step(FakeCtx& ctx, const GuiUpdateInput& pre, const GuiUpdateInput& post,
              uint32_t tick_span = kDefaultGuiTicks) {
        const bool skip = should_skip_widget_walk(pre, cache, tick_span);
        const uint16_t old_stamp = ctx.stamp;
        ctx.stamp = static_cast<uint16_t>(ctx.stamp + 1u);
        if (skip) {
            if (post.tt_cnt != 0u) cache.invalidate();
            ctx.stamp = old_stamp;
            ++skips;
            return true;
        }
        ++runs;
        if (should_record_after_run(pre, post, 2u)) cache.record(post);
        else cache.invalidate();
        return false;
    }
};
} // namespace

int main() {
    using namespace v3::gui_update_fast;

    // 0 explicitly disables skipping; nonzero clamps to [1, 8].
    static_assert(kDefaultGuiTicks == 4u);
    assert(clamp_gui_ticks(0) == 0u);
    assert(clamp_gui_ticks(1) == 1u);
    assert(clamp_gui_ticks(4) == 4u);
    assert(clamp_gui_ticks(8) == 8u);
    assert(clamp_gui_ticks(99) == 8u);
    assert(parse_gui_ticks_env(nullptr) == 4u);
    assert(parse_gui_ticks_env(L"") == 4u);
    assert(parse_gui_ticks_env(L"0") == 0u);
    assert(parse_gui_ticks_env(L"off") == 0u);
    assert(parse_gui_ticks_env(L"OFF") == 0u);
    assert(parse_gui_ticks_env(L"false") == 0u);
    assert(parse_gui_ticks_env(L"FaLsE") == 0u);
    assert(parse_gui_ticks_env(L"1") == 1u);
    assert(parse_gui_ticks_env(L"12") == 8u);
    assert(parse_gui_ticks_env(L"bad") == 4u);

    constexpr int32_t kH = v3::pace::kHoursPerTick;
    static_assert(kH == 6);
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
        60258576,
        0u,    // mp_role
        0u,    // tt_cnt
        42ULL * v3::pace::ActivityScope::step // idle cmd_epoch
    };

    GuiUpdateCache c{};
    assert(!should_skip_widget_walk(base, c));
    c.record(base);
    assert(should_skip_widget_walk(base, c));
    assert(!should_skip_widget_walk(base, c, 0u)); // V3PERF_GUI_TICKS=0 disables!

    // Every single guard must block skipping when violated.
    auto t = base; t.single_player = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.in_game = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.running = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.first_start_pending = true; assert(!should_skip_widget_walk(t, c));
    t = base; t.recent_input = true; assert(!should_skip_widget_walk(t, c));
    t = base; t.dirty_150 = true; assert(!should_skip_widget_walk(t, c));
    t = base; t.focus_same = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.past_startup_grace = false; assert(!should_skip_widget_walk(t, c));
    t = base; t.tt_cnt = 1u; assert(!should_skip_widget_walk(t, c));
    t = base; t.cmd_epoch = base.cmd_epoch + 1ULL; assert(!should_skip_widget_walk(t, c)); // busy!
    t = base; t.cmd_epoch = base.cmd_epoch + v3::pace::ActivityScope::step; assert(!should_skip_widget_walk(t, c));
    for (int spd : {-1, 0, 1, 2, 3, 5}) {
        t = base; t.speed = spd; assert(!should_skip_widget_walk(t, c));
    }
    t = base; t.gui_ctx = 0; assert(!should_skip_widget_walk(t, c));
    t = base; t.gui_ctx = 0x56780000ULL; assert(!should_skip_widget_walk(t, c));
    // Strictly same tick_date: +6h and -6h both MUST NOT skip even when tt_cnt == 0!
    t = base; t.tick_date = base.tick_date + kH; assert(!should_skip_widget_walk(t, c, 4u));
    t = base; t.tick_date = base.tick_date - kH; assert(!should_skip_widget_walk(t, c, 4u));

    // should_record_after_run guards
    assert(should_record_after_run(base, base, 2u));
    assert(!should_record_after_run(base, base, 1u));
    assert(!should_record_after_run(base, base, 0u));
    t = base; t.tt_cnt = 1u;
    assert(!should_record_after_run(t, base, 2u));
    assert(!should_record_after_run(base, t, 2u));
    t = base; t.cmd_epoch = base.cmd_epoch + 1ULL;
    assert(!should_record_after_run(base, t, 2u));
    assert(!should_record_after_run(t, base, 2u));

    // Stateful harness: intra-tick reuse & stamp restore, immediate invalidation on tick/input.
    SimHarness h{};
    FakeCtx ctx{42};
    assert(!h.step(ctx, base, base));
    assert(ctx.stamp == 43 && h.cache.valid);
    assert(h.step(ctx, base, base));
    assert(ctx.stamp == 43);
    auto inp = base; inp.recent_input = true;
    assert(!h.step(ctx, inp, inp));
    assert(ctx.stamp == 44 && !h.cache.valid);
    assert(!h.step(ctx, base, base));
    assert(ctx.stamp == 45 && h.cache.valid);
    auto tnext = base; tnext.tick_date += kH;
    assert(!h.step(ctx, tnext, tnext));
    assert(ctx.stamp == 46 && h.cache.last.tick_date == tnext.tick_date);
    assert(h.step(ctx, tnext, tnext));
    assert(ctx.stamp == 46);

    // uint16_t wraparound on stamp restore (0xffff -> 0x0000 -> restored to 0xffff)
    ctx.stamp = 0xffffu;
    assert(!h.step(ctx, base, base));
    assert(ctx.stamp == 0x0000u);
    ctx.stamp = 0xffffu;
    assert(h.step(ctx, base, base));
    assert(ctx.stamp == 0xffffu);

    // Live callback suite: Issue #30 dates, tt_cnt>0, cross-tick, busy cmd, all-or-nothing, foreign thread.
    check_issue30_and_all_or_nothing();

    // Multiplayer same-tick quiescent wall-clock pacing (role 1 & 2).
    {
        constexpr long long hz = 10'000'000LL;
        constexpr long long ms = hz / 1000LL;
        constexpr long long mp50 = 50 * ms;
        GuiUpdateInput mp_base{
            false, true, true, false, false, false, true, true, 4,
            0x22220000ULL, 60258576, 1u, 0u,
            11ULL * v3::pace::ActivityScope::step, hz * 20
        };
        GuiUpdateCache mc{};
        assert(!should_skip_widget_walk_mp(mp_base, mc, mp50));
        mc.record(mp_base);

        // Same tick, idle cmd_epoch, within 50ms -> skips!
        auto mt = mp_base;
        mt.now_qpc = mp_base.now_qpc + 49 * ms;
        assert(should_skip_widget_walk_mp(mt, mc, mp50));

        // Cross-tick (+6h) even within 50ms -> MUST NOT skip!
        mt.tick_date += kH;
        assert(!should_skip_widget_walk_mp(mt, mc, mp50));

        // Busy cmd_epoch even at same tick -> MUST NOT skip!
        mt = mp_base;
        mt.cmd_epoch += 1ULL;
        mt.now_qpc += ms;
        assert(!should_skip_widget_walk_mp(mt, mc, mp50));

        // Any tooltip open -> MUST NOT skip!
        mt = mp_base;
        mt.tt_cnt = 1u;
        mt.now_qpc += ms;
        assert(!should_skip_widget_walk_mp(mt, mc, mp50));

        // Exact 50ms boundary runs full walk.
        mt = mp_base;
        mt.now_qpc += 50 * ms;
        assert(!should_skip_widget_walk_mp(mt, mc, mp50));

        // Host role=2 works identically when same-tick & quiescent.
        auto host_in = mp_base;
        host_in.mp_role = 2u;
        mc.record(host_in);
        host_in.now_qpc += 20 * ms;
        assert(should_skip_widget_walk_mp(host_in, mc, mp50));
        assert(!should_skip_widget_walk_mp(host_in, mc, 0));
    }

    std::puts("PASS gui_update_fast Issue #30 quiescent same-tick, tt_cnt==0, all-or-nothing, V3PERF_GUI_TICKS=0, foreign-thread, SP+MP");
    return 0;
}
