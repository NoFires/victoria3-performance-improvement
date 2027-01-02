#pragma once

#include <cstdint>
#include <atomic>

struct V3PerfRenderingV1;

namespace v3::pace {

// One atomic read covers both the generation and up to 65535 concurrent/nested calls.
struct ActivityScope {
    static constexpr uint64_t step = 1ULL << 16;
    static constexpr unsigned depth(uint64_t stamp) noexcept { return stamp & (step - 1); }
    static constexpr bool busy(uint64_t stamp) noexcept { return depth(stamp) != 0; }

    std::atomic<uint64_t>& stamp;
    explicit ActivityScope(std::atomic<uint64_t>& value) noexcept : stamp(value) {
        stamp.fetch_add(step + 1, std::memory_order_acq_rel);
    }
    ActivityScope(const ActivityScope&) = delete;
    ~ActivityScope() { stamp.fetch_add(step - 1, std::memory_order_release); }
};

// A delayed completion must never undo a newer completion or a session reset.
inline void complete_through(std::atomic<unsigned long long>& completed,
                             unsigned long long seq) noexcept {
    auto prev = completed.load(std::memory_order_relaxed);
    while (prev < seq && !completed.compare_exchange_weak(
               prev, seq, std::memory_order_release, std::memory_order_relaxed)) {}
}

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

constexpr uint64_t adaptive_pace_bit = 1ULL << 52;
constexpr int32_t kHoursPerTick = 6;       // [logic+8] CDate advances +6 hours per tick (+24/day)
constexpr int32_t kStartupWarmupTicks = 16; // 4 in-game days (4 ticks/day)
constexpr int32_t kStartupWarmupHours = kStartupWarmupTicks * kHoursPerTick;

// CGameApplication::[+0x588,+0x58c] is one aligned pair on x64. A transition
// can publish its destination before replacing the current phase.
constexpr bool settled_game_phase(uint64_t phases) noexcept {
    return phases == (4ULL | (6ULL << 32));
}

// The global slot may still point at the previous session while loading or leaving a game.
constexpr const unsigned char* live_pause_byte(bool in_game, bool engine_running,
                                               const unsigned char* pause_obj) noexcept {
    return in_game && engine_running && pause_obj ? pause_obj + 0x20 : nullptr;
}

struct WarmupTracker {
    bool armed = false;
    int32_t start_tick = 0;
    int32_t last_tick = 0;

    constexpr void reset() noexcept {
        armed = false;
        start_tick = 0;
        last_tick = 0;
    }

    constexpr bool update_and_ready(bool in_game, bool running,
                                    bool first_start_pending, int32_t tick_date,
                                    int32_t grace_hours = kStartupWarmupHours) noexcept {
        if (!in_game || first_start_pending) {
            reset();
            return false;
        }
        if (!armed) {
            if (!running) return false;
            armed = true;
            start_tick = tick_date;
            last_tick = tick_date;
            return grace_hours <= 0;
        }
        if (tick_date < last_tick) {
            if (!running) {
                reset();
                return false;
            }
            start_tick = tick_date;
            last_tick = tick_date;
            return grace_hours <= 0;
        }
        last_tick = tick_date;
        const int64_t elapsed =
            static_cast<int64_t>(tick_date) - static_cast<int64_t>(start_tick);
        return elapsed >= static_cast<int64_t>(grace_hours);
    }
};

constexpr unsigned kDefaultPaceMs = 50u;
constexpr unsigned kDefaultPaceMaxMs = 150u;
constexpr unsigned kInteractivePaceMs = 33u;
constexpr uint32_t kDefaultMpPaceMs = 50u;
constexpr uint32_t kSpInputGraceMs = 250u;
constexpr uint32_t kMpInputGraceMs = 150u;

constexpr unsigned clamp_pace_ms(unsigned long long raw) noexcept {
    return raw > 100ULL ? 100u : static_cast<unsigned>(raw);
}

constexpr unsigned clamp_mp_pace_ms(unsigned long long raw) noexcept {
    if (raw == 0ULL) return 0u;
    if (raw < 25ULL) return 25u;
    return raw > 100ULL ? 100u : static_cast<unsigned>(raw);
}

struct MpPaceState {
    uint8_t mp_role = 0;
    bool in_game = false;
    bool running = false;
    bool first_start_pending = false;
    bool past_startup_grace = false;
    bool recent_user_input = false;
    bool force_render_next = false;
    int speed = -1;
    uint64_t cmd_epoch = 0;
    uint64_t last_render_cmd_epoch = 0;
    long long now_qpc = 0;
    long long last_render_qpc = 0;
    long long mp_pace_ticks = 0;
};

constexpr bool should_pace_mp(const MpPaceState& s) noexcept {
    return (s.mp_role == 1u || s.mp_role == 2u) &&
           s.mp_pace_ticks > 0 &&
           s.in_game &&
           s.running &&
           !s.first_start_pending &&
           s.past_startup_grace &&
           s.speed == 4 &&
           !s.recent_user_input &&
           !s.force_render_next &&
           s.cmd_epoch == s.last_render_cmd_epoch &&
           s.last_render_qpc > 0 &&
           s.now_qpc >= s.last_render_qpc &&
           (s.now_qpc - s.last_render_qpc) < s.mp_pace_ticks;
}

constexpr unsigned compute_mp_wait_ms(long long now_qpc, long long last_render_qpc,
                                      long long mp_pace_ticks, long long hz) noexcept {
    if (hz <= 0 || mp_pace_ticks <= 0 || now_qpc < last_render_qpc) return 0u;
    const long long deadline = last_render_qpc + mp_pace_ticks;
    if (now_qpc >= deadline) return 0u;
    const long long remaining = deadline - now_qpc;
    const long long rem_ms = (remaining * 1000LL + hz - 1LL) / hz;
    const long long cap_ms = (mp_pace_ticks * 1000LL + hz - 1LL) / hz;
    if (rem_ms <= 0LL) return 0u;
    return static_cast<unsigned>(rem_ms > cap_ms ? cap_ms : rem_ms);
}

constexpr unsigned clamp_pace_max_ms(unsigned long long raw, unsigned base_ms) noexcept {
    const unsigned clamped = raw < 16ULL ? 16u : (raw > 250ULL ? 250u : static_cast<unsigned>(raw));
    return clamped < base_ms ? base_ms : clamped;
}

// Render-thread EWMA (alpha = 1/4) so a single world-lock or GUI spike does not
// snap the adaptive pacing interval straight to max_pace_ticks.
struct AdaptivePaceTracker {
    long long ema_gfx_ticks = 0;

    constexpr void reset() noexcept { ema_gfx_ticks = 0; }

    constexpr void record_gfx(long long gfx_ticks) noexcept {
        if (gfx_ticks <= 0) return;
        ema_gfx_ticks = (ema_gfx_ticks <= 0)
                            ? gfx_ticks
                            : ((ema_gfx_ticks * 3LL + gfx_ticks) / 4LL);
    }
};

constexpr long long ramp_permille(long long value, long long start, long long span) noexcept {
    if (value <= start || span <= 0) return 0LL;
    const long long delta = value - start;
    if (delta >= span) return 1000LL;
    return (delta * 1000LL) / span;
}

constexpr long long compute_effective_pace_ticks(
    long long base_pace_ticks, long long max_pace_ticks, long long hz,
    bool tick_in_flight, long long elapsed_since_dispatch,
    long long ema_gfx_ticks, long long unattended_ticks,
    bool recent_input, bool adaptive_enabled) noexcept {
    if (base_pace_ticks <= 0 || !adaptive_enabled || !tick_in_flight || recent_input ||
        hz <= 0 || max_pace_ticks <= base_pace_ticks) {
        return base_pace_ticks;
    }
    // Wait ~1 s unattended before easing up rendering under sustained heavy graphics load,
    // and ramp smoothly over 1 s instead of hard-jumping 3x on one slow frame.
    const long long unattended_ramp = ramp_permille(unattended_ticks, hz, hz);
    const long long gfx_start = (hz * 15LL) / 1000LL;
    const long long gfx_span = (hz * 20LL) / 1000LL;
    const long long gfx_load = ramp_permille(ema_gfx_ticks, gfx_start, gfx_span);
    const long long gfx_pressure = (unattended_ramp * gfx_load) / 1000LL;

    // Stall ramp kicks in gently after 250 ms in-flight and reaches max at 1000 ms.
    const long long stall_start = hz / 4LL;
    const long long stall_span = (hz * 3LL) / 4LL;
    const long long stall_pressure = ramp_permille(elapsed_since_dispatch, stall_start, stall_span);

    const long long pressure = gfx_pressure > stall_pressure ? gfx_pressure : stall_pressure;
    if (pressure <= 0LL) return base_pace_ticks;
    return base_pace_ticks + ((max_pace_ticks - base_pace_ticks) * pressure) / 1000LL;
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

// Idea adapted from MIT-licensed Victoria 3 frame-limiter spin-yield (10 MHz QPC -> ns).
constexpr bool should_frame_pacer_yield(uint32_t call_index) noexcept {
    return (call_index & 0xFFu) == 0u;
}

constexpr int64_t qpc_10mhz_to_ns(int64_t qpc) noexcept {
    return qpc * 100LL;
}

#ifdef V3_PROFILE
using RenderIfNeededObserver = void (*)(uintptr_t ret_rva) noexcept;
void set_render_if_needed_observer(RenderIfNeededObserver fn) noexcept;
#endif

uint64_t command_epoch() noexcept;
unsigned mp_pace_ms() noexcept;
unsigned long long fast_skip_count() noexcept;
bool is_past_startup_grace() noexcept;
bool prepare(unsigned char* base, uint64_t mode, const V3PerfRenderingV1* policy);
bool prepare(unsigned char* base, uint64_t mode, const V3PerfRenderingV1& policy);

} // namespace v3::pace
