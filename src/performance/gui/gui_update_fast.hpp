#pragma once

#include <cstdint>
#include "../scheduling/pace.hpp"

namespace v3::gui_update_fast {

struct GuiRoots {
    uintptr_t focus{}, manager{}, main{}, overlay{};

    bool operator==(const GuiRoots&) const noexcept = default;
};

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
    GuiRoots roots{};
    uint16_t stamp = 0;
    uint64_t wait_epoch = 0;

    constexpr bool quiescent() const noexcept {
        return !pace::ActivityScope::busy(cmd_epoch) ||
               (pace::ActivityScope::depth(cmd_epoch) == 1 && pace::ActivityScope::depth(wait_epoch) == 1);
    }
};

struct GuiUpdateCache {
    bool valid = false;
    GuiUpdateInput last{};

    constexpr void invalidate() noexcept { valid = false; }

    constexpr void record(const GuiUpdateInput& in) noexcept {
        last = in;
        valid = in.gui_ctx != 0;
    }

    constexpr bool matches(const GuiUpdateInput& in) const noexcept {
        if (!valid || last.gui_ctx != in.gui_ctx || last.mp_role != in.mp_role ||
            last.roots != in.roots || last.stamp != in.stamp || last.tt_cnt != in.tt_cnt) return false;
        // Live bindings also require the same simulation instant and an idle command stream.
        return !in.tt_cnt || (last.tick_date == in.tick_date && last.cmd_epoch == in.cmd_epoch &&
                              in.quiescent());
    }
};

constexpr uint32_t kDefaultGuiTicks = 4u;

constexpr uint32_t clamp_gui_ticks(unsigned long long raw) noexcept {
    if (raw < 1ULL) return 1u;
    return raw > 8ULL ? 8u : static_cast<uint32_t>(raw);
}

constexpr bool is_gui_skip_env_eligible(const GuiUpdateInput& in) noexcept {
    return in.in_game && in.running && !in.first_start_pending && in.speed == 4 &&
           !in.recent_input && !in.dirty_150 && in.focus_same && in.past_startup_grace &&
           in.gui_ctx != 0;
}

constexpr bool should_skip_widget_walk(const GuiUpdateInput& in,
                                       const GuiUpdateCache& cache,
                                       uint32_t max_tick_span = kDefaultGuiTicks) noexcept {
    if (!in.single_player || in.mp_role != 0u || !is_gui_skip_env_eligible(in) || !cache.matches(in)) {
        return false;
    }
    if (in.tick_date < cache.last.tick_date) return false;
    const uint64_t delta_hours = static_cast<uint64_t>(
        static_cast<int64_t>(in.tick_date) - static_cast<int64_t>(cache.last.tick_date));
    const uint64_t span_hours = static_cast<uint64_t>(max_tick_span) *
                                static_cast<uint64_t>(v3::pace::kHoursPerTick);
    return delta_hours < span_hours;
}

constexpr bool should_skip_widget_walk_mp(const GuiUpdateInput& in,
                                          const GuiUpdateCache& cache,
                                          long long mp_pace_ticks) noexcept {
    if ((in.mp_role != 1u && in.mp_role != 2u) || mp_pace_ticks <= 0 ||
        !is_gui_skip_env_eligible(in) || !cache.matches(in) ||
        in.cmd_epoch != cache.last.cmd_epoch ||
        cache.last.now_qpc <= 0 || in.now_qpc < cache.last.now_qpc) return false;
    return (in.now_qpc - cache.last.now_qpc) < mp_pace_ticks;
}

constexpr bool should_record_after_run(const GuiUpdateInput& pre, const GuiUpdateInput& post,
                                       unsigned ran_walks) noexcept {
    return ran_walks == 2u && is_gui_skip_env_eligible(post) &&
           pre.mp_role == post.mp_role && pre.cmd_epoch == post.cmd_epoch &&
           pre.wait_epoch == post.wait_epoch &&
           pre.tick_date == post.tick_date && pre.tt_cnt == post.tt_cnt &&
           pre.roots == post.roots && pre.gui_ctx == post.gui_ctx &&
           (post.mp_role == 0u || (post.mp_role <= 2u && post.now_qpc > 0));
}

bool prepare(unsigned char* base, bool enabled);
void stats(unsigned long long* out);

} // namespace v3::gui_update_fast
