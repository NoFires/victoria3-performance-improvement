#pragma once

#include <cstdint>

namespace v3::pace {

struct PaceState {
    bool single_player = false;
    bool in_game = false;
    bool running = false;
    bool has_dispatched = false;
    bool recent_user_input = false;
    bool tick_in_flight = false;
    int speed = -1;
    long long now_qpc = 0;
    long long last_dispatch_qpc = 0;
    long long last_render_qpc = 0;
    long long pace_ticks = 0;
    long long activity_timeout_ticks = 0;
};

constexpr unsigned clamp_pace_ms(unsigned long long raw) noexcept {
    return raw > 100ULL ? 100u : static_cast<unsigned>(raw);
}

constexpr bool input_is_recent(uint32_t now_ms, uint32_t last_input_ms,
                               uint32_t grace_ms = 250u) noexcept {
    return static_cast<uint32_t>(now_ms - last_input_ms) < grace_ms;
}

constexpr bool should_pace(const PaceState& s) noexcept {
    const long long timeout = s.tick_in_flight ? (s.activity_timeout_ticks * 120LL)
                                               : s.activity_timeout_ticks;
    return s.single_player &&
           s.in_game &&
           s.running &&
           s.speed == 4 &&
           s.pace_ticks > 0 &&
           s.activity_timeout_ticks > 0 &&
           s.has_dispatched &&
           !s.recent_user_input &&
           s.last_render_qpc > 0 &&
           s.now_qpc >= s.last_dispatch_qpc &&
           (s.now_qpc - s.last_dispatch_qpc) < timeout &&
           s.now_qpc >= s.last_render_qpc &&
           (s.now_qpc - s.last_render_qpc) < s.pace_ticks;
}

constexpr unsigned compute_wait_ms(long long now_qpc, long long last_render_qpc,
                                   long long pace_ticks, long long hz,
                                   bool tick_in_flight,
                                   unsigned consecutive_idle_skips) noexcept {
    if (!tick_in_flight) return consecutive_idle_skips == 0u ? 0u : 1u;
    if (hz <= 0 || pace_ticks <= 0 || now_qpc < last_render_qpc) return 1u;
    const long long deadline = last_render_qpc + pace_ticks;
    if (now_qpc >= deadline) return 1u;
    const long long remaining = deadline - now_qpc;
    const long long rem_ms = (remaining * 1000LL + hz - 1LL) / hz;
    if (rem_ms <= 1LL) return 1u;
    return rem_ms >= 16LL ? 16u : static_cast<unsigned>(rem_ms);
}

constexpr bool should_gate_lock(bool pacing_armed, bool recent_input, bool single_player,
                                bool render_requested, long long now_qpc,
                                long long last_render_qpc, long long pace_ticks,
                                long long hz) noexcept {
    if (!pacing_armed || recent_input || !single_player || render_requested ||
        hz <= 0 || pace_ticks <= 0 || last_render_qpc <= 0 || now_qpc < last_render_qpc) {
        return false;
    }
    const long long margin = hz / 250LL; // 4 ms safety margin before next render deadline
    if (pace_ticks <= margin) return false;
    return (now_qpc - last_render_qpc) < (pace_ticks - margin);
}

constexpr bool is_voluntary_yield_site(uintptr_t rva) noexcept {
    switch (rva) {
        case 0x8eec4d:
        case 0x9bbf18:
        case 0xbce74e:
        case 0xde16f1:
        case 0xe6c7d2:
        case 0xfc68a7:
        case 0x147be4a:
        case 0x148027d:
        case 0x14871aa:
        case 0x14ea423:
        case 0x165c77d:
            return true;
        default:
            return false;
    }
}

uint64_t command_epoch() noexcept;
unsigned long long fast_skip_count() noexcept;

} // namespace v3::pace
