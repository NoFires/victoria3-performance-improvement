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
    PaceState base{true, true, true, true, false, 4, hz * 10 + pace50 / 2, hz * 10, hz * 10, pace50, hz};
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
    std::puts("PASS pace guards, input wrap-around, and wait scheduling");
}
