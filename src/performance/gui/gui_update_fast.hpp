#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include "../scheduling/pace.hpp"

namespace v3::gui_update_fast {

inline std::atomic<uint64_t> g_external_gui_epoch{};

inline void mark_gui_dirty() noexcept {
    g_external_gui_epoch.fetch_add(1, std::memory_order_release);
}

inline uint64_t gui_dirty_epoch() noexcept {
    return g_external_gui_epoch.load(std::memory_order_acquire);
}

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
    uint64_t external_gui_epoch = 0;
};

struct GuiUpdateCache {
    bool valid = false;
    GuiUpdateInput last{};

    constexpr void invalidate() noexcept { valid = false; }

    constexpr void record(const GuiUpdateInput& in) noexcept {
        last = in;
        valid = in.gui_ctx != 0;
    }

    // Issue #30 root-cause invariant: DataWrappers hold non-owning raw pointers that can be
    // freed mid-tick or across ticks without notifying the GUI. Only reuse both widget walks
    // within the exact same quiescent simulation instant with zero open tooltips.
    constexpr bool matches(const GuiUpdateInput& in) const noexcept {
        return valid &&
               last.gui_ctx == in.gui_ctx &&
               last.mp_role == in.mp_role &&
               last.roots == in.roots &&
               last.stamp == in.stamp &&
               last.tt_cnt == 0u &&
               in.tt_cnt == 0u &&
               last.tick_date == in.tick_date &&
               last.cmd_epoch == in.cmd_epoch &&
               last.external_gui_epoch == in.external_gui_epoch &&
               !pace::ActivityScope::busy(in.cmd_epoch);
    }
};

constexpr uint32_t kDefaultGuiTicks = 4u;

// 0 explicitly disables walk_root skipping; nonzero values are clamped to [1, 8].
constexpr uint32_t clamp_gui_ticks(unsigned long long raw) noexcept {
    if (raw == 0ULL) return 0u;
    return raw > 8ULL ? 8u : static_cast<uint32_t>(raw);
}

inline bool is_ci_ascii_eq(const wchar_t* s, const wchar_t* lower_lit) noexcept {
    if (!s || !lower_lit) return false;
    for (std::size_t i = 0; ; ++i) {
        wchar_t a = s[i];
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a + (L'a' - L'A'));
        const wchar_t b = lower_lit[i];
        if (a != b) return false;
        if (b == L'\0') return true;
    }
}

inline uint32_t parse_gui_ticks_env(const wchar_t* value) noexcept {
    if (!value || value[0] == L'\0') return kDefaultGuiTicks;
    if (is_ci_ascii_eq(value, L"off") || is_ci_ascii_eq(value, L"false")) return 0u;
    const std::size_t len = std::wcslen(value);
    if (std::wcsspn(value, L"0123456789") != len) return kDefaultGuiTicks;
    wchar_t* end = nullptr;
    const unsigned long long val = std::wcstoull(value, &end, 10);
    if (!end || *end != L'\0') return kDefaultGuiTicks;
    return clamp_gui_ticks(val);
}

constexpr bool is_gui_skip_env_eligible(const GuiUpdateInput& in) noexcept {
    return in.in_game && in.running && !in.first_start_pending && in.speed == 4 &&
           !in.recent_input && !in.dirty_150 && in.focus_same && in.past_startup_grace &&
           in.gui_ctx != 0 && in.tt_cnt == 0u &&
           !pace::ActivityScope::busy(in.cmd_epoch);
}

constexpr bool should_skip_widget_walk(const GuiUpdateInput& in,
                                       const GuiUpdateCache& cache,
                                       uint32_t max_tick_span = kDefaultGuiTicks) noexcept {
    if (max_tick_span == 0u || !in.single_player || in.mp_role != 0u ||
        !is_gui_skip_env_eligible(in) || !cache.matches(in)) {
        return false;
    }
    return true;
}

constexpr bool should_skip_widget_walk_mp(const GuiUpdateInput& in,
                                          const GuiUpdateCache& cache,
                                          long long mp_pace_ticks) noexcept {
    if ((in.mp_role != 1u && in.mp_role != 2u) || mp_pace_ticks <= 0 ||
        !is_gui_skip_env_eligible(in) || !cache.matches(in) ||
        cache.last.now_qpc <= 0 || in.now_qpc < cache.last.now_qpc) {
        return false;
    }
    return (in.now_qpc - cache.last.now_qpc) < mp_pace_ticks;
}

constexpr bool should_record_after_run(const GuiUpdateInput& pre, const GuiUpdateInput& post,
                                       unsigned ran_walks) noexcept {
    return ran_walks == 2u && is_gui_skip_env_eligible(pre) && is_gui_skip_env_eligible(post) &&
           pre.mp_role == post.mp_role && pre.cmd_epoch == post.cmd_epoch &&
           pre.external_gui_epoch == post.external_gui_epoch &&
           pre.tick_date == post.tick_date && pre.tt_cnt == 0u && post.tt_cnt == 0u &&
           pre.roots == post.roots && pre.gui_ctx == post.gui_ctx &&
           (post.mp_role == 0u || (post.mp_role <= 2u && post.now_qpc > 0));
}

bool prepare(unsigned char* base, bool enabled);
void stats(unsigned long long* out);

} // namespace v3::gui_update_fast
