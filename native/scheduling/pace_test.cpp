#include "pace.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <initializer_list>

int main() {
    using namespace v3::pace;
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
    std::puts("PASS pace guards, lock gate, yield sites, input wrap-around, and wait scheduling");
}
