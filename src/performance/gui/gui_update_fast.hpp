#pragma once

#include <cstdint>
#include "../scheduling/pace.hpp"

namespace v3::gui_update_fast {

struct GuiUpdateInput {
    bool single_player = false;
    bool in_game = false;
    bool running = false;
    bool first_start_pending = false;
    bool recent_input = false;
    bool dirty_150 = false;
    bool focus_same = false;
    bool past_startup_grace = false;
    int speed = -1;
    uintptr_t gui_ctx = 0;
    int32_t tick_date = 0;
    uint8_t mp_role = 0;
    uint32_t tt_cnt = 0;
    uint64_t cmd_epoch = 0;
    long long now_qpc = 0;
};

struct GuiUpdateCache {
    bool valid = false;
    uintptr_t last_ctx = 0;
    int32_t last_tick_date = 0;
    uint8_t last_mp_role = 0;
    uint32_t last_tt_cnt = 0;
    uint64_t last_cmd_epoch = 0;
    long long last_qpc = 0;

    constexpr void invalidate() noexcept {
        valid = false;
        last_ctx = 0;
        last_tick_date = 0;
        last_mp_role = 0;
        last_tt_cnt = 0;
        last_cmd_epoch = 0;
        last_qpc = 0;
    }

    constexpr void record(uintptr_t ctx, int32_t tick_date,
                          uint8_t mp_role = 0u, uint32_t tt_cnt = 0u,
                          uint64_t cmd_epoch = 0u, long long qpc = 0LL) noexcept {
        valid = (ctx != 0);
        last_ctx = ctx;
        last_tick_date = tick_date;
        last_mp_role = mp_role;
        last_tt_cnt = tt_cnt;
        last_cmd_epoch = cmd_epoch;
        last_qpc = qpc;
    }
};

constexpr uint32_t kDefaultGuiTicks = 4u;

constexpr uint32_t clamp_gui_ticks(unsigned long long raw) noexcept {
    if (raw < 1ULL) return 1u;
    return raw > 8ULL ? 8u : static_cast<uint32_t>(raw);
}

constexpr bool is_gui_skip_env_eligible(const GuiUpdateInput& in) noexcept {
    return in.single_player &&
           in.tt_cnt == 0u &&
           in.in_game &&
           in.running &&
           !in.first_start_pending &&
           in.speed == 4 &&
           !in.recent_input &&
           !in.dirty_150 &&
           in.focus_same &&
           in.past_startup_grace &&
           in.gui_ctx != 0;
}

constexpr bool is_mp_gui_skip_env_eligible(const GuiUpdateInput& in) noexcept {
    return (in.mp_role == 1u || in.mp_role == 2u) &&
           in.tt_cnt == 0u &&
           in.in_game &&
           in.running &&
           !in.first_start_pending &&
           in.speed == 4 &&
           !in.recent_input &&
           !in.dirty_150 &&
           in.focus_same &&
           in.past_startup_grace &&
           in.gui_ctx != 0;
}

constexpr bool should_skip_widget_walk(const GuiUpdateInput& in,
                                       const GuiUpdateCache& cache,
                                       uint32_t max_tick_span = kDefaultGuiTicks) noexcept {
    if (!is_gui_skip_env_eligible(in) || !cache.valid || cache.last_mp_role != 0u ||
        in.gui_ctx != cache.last_ctx) {
        return false;
    }
    if (in.tick_date < cache.last_tick_date) return false;
    const uint64_t delta_hours = static_cast<uint64_t>(
        static_cast<int64_t>(in.tick_date) - static_cast<int64_t>(cache.last_tick_date));
    const uint64_t span_hours = static_cast<uint64_t>(max_tick_span) *
                                static_cast<uint64_t>(v3::pace::kHoursPerTick);
    return delta_hours < span_hours;
}

constexpr bool should_skip_widget_walk_mp(const GuiUpdateInput& in,
                                          const GuiUpdateCache& cache,
                                          long long mp_pace_ticks) noexcept {
    if (!is_mp_gui_skip_env_eligible(in) || mp_pace_ticks <= 0 ||
        !cache.valid || cache.last_mp_role != in.mp_role ||
        in.gui_ctx != cache.last_ctx ||
        in.tt_cnt != cache.last_tt_cnt ||
        in.cmd_epoch != cache.last_cmd_epoch ||
        cache.last_qpc <= 0 || in.now_qpc < cache.last_qpc) {
        return false;
    }
    return (in.now_qpc - cache.last_qpc) < mp_pace_ticks;
}

constexpr bool should_record_after_run(const GuiUpdateInput& post,
                                       unsigned ran_walks,
                                       int32_t pre_tick_date) noexcept {
    return ran_walks == 2u &&
           is_gui_skip_env_eligible(post) &&
           post.tick_date == pre_tick_date;
}

constexpr bool should_record_after_run_mp(const GuiUpdateInput& post,
                                          unsigned ran_walks,
                                          uint8_t pre_role,
                                          uint64_t pre_cmd_epoch) noexcept {
    return ran_walks == 2u &&
           post.mp_role == pre_role &&
           post.cmd_epoch == pre_cmd_epoch &&
           is_mp_gui_skip_env_eligible(post) &&
           post.now_qpc > 0;
}

bool prepare(unsigned char* base, bool enabled);
void stats(unsigned long long* out);

} // namespace v3::gui_update_fast
