#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include "gui_update_fast.hpp"
#include "live_logic.hpp"
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"
#include "../diag/mp_gui_diag.hpp"

namespace v3::gui_update_fast {
namespace {
using UpdateCtxFn = void (WINAPI*)(unsigned char*);
using WalkRootFn = void (WINAPI*)(void*, void*, uint16_t, void**);

UpdateCtxFn orig_update_ctx = nullptr;
WalkRootFn orig_walk_root = nullptr;
unsigned char* image = nullptr;
DWORD self_pid = 0;
long long hz = 0;
uint32_t gui_tick_span = kDefaultGuiTicks;

std::atomic<unsigned long long> skip_count{};
std::atomic<unsigned long long> run_count{};

// Main-thread GUI state (0x38cfe00 at ret 0x239e88d runs on the UI/main thread)
thread_local GuiUpdateCache tl_cache{};
thread_local uint64_t tl_session = 1;
thread_local UiLogic tl_owner{};
thread_local v3::pace::WarmupTracker tl_warmup{};
thread_local bool tl_in_update_ctx = false;
thread_local const unsigned char* tl_skip_ctx = nullptr;
thread_local uint8_t tl_skip_role = 0;
thread_local uint64_t tl_skip_cmd_epoch = 0;
thread_local unsigned tl_skipped_walks = 0;
thread_local unsigned tl_ran_walks = 0;

long long qpc_now() noexcept {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

long long current_mp_pace_ticks() noexcept {
    const unsigned ms = v3::pace::mp_pace_ms();
    return (ms > 0u && hz > 0) ? (hz * static_cast<long long>(ms)) / 1000LL : 0LL;
}

template<class T>
inline T load(const void* p) noexcept {
    T val;
    std::memcpy(&val, p, sizeof(val));
    return val;
}

template<class T>
inline void store(void* p, T val) noexcept {
    std::memcpy(p, &val, sizeof(val));
}

template<size_t N>
bool matches(const unsigned char* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

uint32_t read_gui_ticks_env() noexcept {
    wchar_t buf[32]{};
    const DWORD len = GetEnvironmentVariableW(L"V3PERF_GUI_TICKS", buf,
                                              sizeof(buf) / sizeof(*buf));
    if (!len || len >= sizeof(buf) / sizeof(*buf)) return kDefaultGuiTicks;
    if (std::wcsspn(buf, L"0123456789") != len) return kDefaultGuiTicks;
    wchar_t* end = nullptr;
    const unsigned long long val = std::wcstoull(buf, &end, 10);
    if (!end || *end) return kDefaultGuiTicks;
    return clamp_gui_ticks(val);
}

bool has_recent_foreground_input(uint32_t grace_ms = v3::pace::kSpInputGraceMs) noexcept {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    if (fg_pid != self_pid) return false;
    LASTINPUTINFO lii{sizeof(lii), 0};
    if (!GetLastInputInfo(&lii)) return false;
    return v3::pace::input_is_recent(GetTickCount(), lii.dwTime, grace_ms);
}

bool read_dirty_150(const unsigned char* gui_ctx) noexcept {
    const auto* sub_448 = load<const unsigned char*>(gui_ctx + 0x448);
    if (!sub_448) return true;
    const auto* sub_150 = load<const unsigned char*>(sub_448 + 0x150);
    if (!sub_150) return false;
    return load<uintptr_t>(sub_150 + 0x58) != 0 &&
           load<uint8_t>(sub_150 + 0x60) != 0;
}

GuiUpdateInput sample_state(const unsigned char* gui_ctx, long long mp_pace_ticks) noexcept {
    GuiUpdateInput in{};
    if (!gui_ctx || !image) return in;
    in.gui_ctx = reinterpret_cast<uintptr_t>(gui_ctx);
    in.mp_role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    in.single_player = (in.mp_role == 0u);
    in.tt_cnt = load<uint32_t>(gui_ctx + 0x1c4);
    in.cmd_epoch = v3::pace::command_epoch();
    const auto owner = live_logic(image);
    if (session_reset::changed(tl_session) || tl_owner != owner) {
        tl_cache.invalidate();
        tl_warmup.reset();
        tl_owner = owner;
    }
    const auto* logic = owner.logic;
    if (!logic) return in;
    in.in_game = true;
    in.speed = load<int32_t>(logic + 0x70);
    in.tick_date = load<int32_t>(logic + 8);
    in.first_start_pending = load<uint8_t>(logic + 0x150) != 0;
    const auto* pause_obj = load<const unsigned char*>(image + 0x5c70d28);
    const auto* pause_flag = v3::pace::live_pause_byte(in.in_game,
        __atomic_load_n(image + 0x5c9d6db, __ATOMIC_ACQUIRE) != 0, pause_obj);
    in.running = pause_flag && load<uint8_t>(pause_flag) == 0;
    in.dirty_150 = read_dirty_150(gui_ctx);
    in.focus_same = load<uintptr_t>(gui_ctx + 0x110) == load<uintptr_t>(gui_ctx + 0x698);
    in.past_startup_grace = tl_warmup.update_and_ready(
        in.in_game, in.running, in.first_start_pending, in.tick_date);
    const bool mp_eligible = (in.mp_role == 1u || in.mp_role == 2u) && mp_pace_ticks > 0;
    if (in.in_game && in.running && !in.first_start_pending &&
        in.past_startup_grace && in.speed == 4 && !in.dirty_150 && in.focus_same) {
        if (in.single_player) {
            in.recent_input = has_recent_foreground_input(v3::pace::kSpInputGraceMs);
        } else if (mp_eligible) {
            in.recent_input = has_recent_foreground_input(v3::pace::kMpInputGraceMs);
        }
    }
    if (mp_eligible) in.now_qpc = qpc_now();
    return in;
}

struct UpdateScopeGuard {
    bool prev_in = false;
    const unsigned char* prev_skip = nullptr;
    uint8_t prev_role = 0;
    uint64_t prev_cmd_epoch = 0;
    unsigned prev_skipped = 0;
    unsigned prev_ran = 0;

    UpdateScopeGuard(const unsigned char* skip_ctx, uint8_t role, uint64_t epoch) noexcept
        : prev_in(tl_in_update_ctx),
          prev_skip(tl_skip_ctx),
          prev_role(tl_skip_role),
          prev_cmd_epoch(tl_skip_cmd_epoch),
          prev_skipped(tl_skipped_walks),
          prev_ran(tl_ran_walks) {
        tl_in_update_ctx = true;
        tl_skip_ctx = skip_ctx;
        tl_skip_role = role;
        tl_skip_cmd_epoch = epoch;
        tl_skipped_walks = 0;
        tl_ran_walks = 0;
    }

    ~UpdateScopeGuard() noexcept {
        tl_in_update_ctx = prev_in;
        tl_skip_ctx = prev_skip;
        tl_skip_role = prev_role;
        tl_skip_cmd_epoch = prev_cmd_epoch;
        tl_skipped_walks = prev_skipped;
        tl_ran_walks = prev_ran;
    }
};

void WINAPI on_update_ctx(unsigned char* gui_ctx) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (tl_in_update_ctx) {
        // A reentrant update must neither inherit the skip nor restore the outer widget stamp.
        tl_skip_ctx = nullptr;
        tl_owner = {};
    }
    if (ret != 0x239e88d || !gui_ctx || tl_in_update_ctx) {
        orig_update_ctx(gui_ctx);
        return;
    }

    const long long mp_pace_ticks = current_mp_pace_ticks();
    const GuiUpdateInput pre = sample_state(gui_ctx, mp_pace_ticks);
    if (!pre.in_game) return orig_update_ctx(gui_ctx);
    const bool skip = pre.single_player
                          ? should_skip_widget_walk(pre, tl_cache, gui_tick_span)
                          : should_skip_widget_walk_mp(pre, tl_cache, mp_pace_ticks);
    const uint16_t old_stamp = load<uint16_t>(gui_ctx + 0x4bc);

    unsigned skipped = 0;
    unsigned ran = 0;
    {
        UpdateScopeGuard guard(skip ? gui_ctx : nullptr, pre.mp_role, pre.cmd_epoch);
        orig_update_ctx(gui_ctx);
        skipped = tl_skipped_walks;
        ran = tl_ran_walks;
    }

    if (!tl_owner.logic || tl_session != session_reset::generation() || tl_owner != live_logic(image) ||
        pre.mp_role != __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED)) {
        tl_cache.invalidate();
        tl_warmup.reset();
        return;
    }
    const uint32_t post_tt = load<uint32_t>(gui_ctx + 0x1c4);
    const uint32_t tt_cnt = pre.tt_cnt > post_tt ? pre.tt_cnt : post_tt;

    if (skip && skipped == 2u) {
        // A tooltip may have opened after the walks, before native text binding.
        if (tt_cnt != 0u) tl_cache.invalidate();
        // Auditor guard #80a: preserve widget visit stamp when both 0x38d6550 walks are skipped.
        store<uint16_t>(gui_ctx + 0x4bc, old_stamp);
        skip_count.fetch_add(1, std::memory_order_relaxed);
        v3::mp_gui_diag::on_gui_update_sample(tt_cnt, pre.dirty_150, pre.focus_same, pre.recent_input, true);
        return;
    }

    run_count.fetch_add(1, std::memory_order_relaxed);
    v3::mp_gui_diag::on_gui_update_sample(tt_cnt, pre.dirty_150, pre.focus_same, pre.recent_input, false);
    if (!skip && ran == 2u && tt_cnt == 0u) {
        const GuiUpdateInput post = sample_state(gui_ctx, mp_pace_ticks);
        if (pre.single_player && post.single_player) {
            if (should_record_after_run(post, ran, pre.tick_date)) {
                tl_cache.record(post.gui_ctx, post.tick_date);
                return;
            }
        } else if (!pre.single_player && should_record_after_run_mp(post, ran, pre.mp_role, pre.cmd_epoch)) {
            tl_cache.record(post.gui_ctx, post.tick_date, post.mp_role, post.tt_cnt,
                            post.cmd_epoch, post.now_qpc);
            return;
        }
    }
    tl_cache.invalidate();
}

void WINAPI on_walk_root(void* mgr, void* root, uint16_t stamp, void** out) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (tl_in_update_ctx && (ret == 0x38cfe8b || ret == 0x38cfeae)) {
        const uint8_t cur_role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
        const bool role_ok = (cur_role == tl_skip_role) &&
                             (cur_role == 0u ||
                              ((cur_role == 1u || cur_role == 2u) &&
                               v3::pace::command_epoch() == tl_skip_cmd_epoch));
        // #30: a stationary tooltip can retain an expired TimedModifier across ticks.
        if (tl_skip_ctx && tl_session == session_reset::generation() &&
            role_ok && tl_owner == live_logic(image) &&
            load<uint32_t>(tl_skip_ctx + 0x1c4) == 0u) {
            ++tl_skipped_walks;
            return;
        }
        tl_skip_ctx = nullptr;
        orig_walk_root(mgr, root, stamp, out);
        ++tl_ran_walks;
        return;
    }
    orig_walk_root(mgr, root, stamp, out);
}
} // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    image = base;
    self_pid = GetCurrentProcessId();
    LARGE_INTEGER freq{};
    hz = (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) ? freq.QuadPart : 0LL;
    gui_tick_span = read_gui_ticks_env();

    const bool sigs_ok =
        matches(base, 0x38cfe00,
                "\x40\x53\x55\x56\x57\x41\x56\x41\x57\x48\x81\xec\x98\x00\x00\x00"
                "\x48\x8b\xf9\x66\xff\x81\xbc\x04\x00\x00\x48\x8b\x81\x48\x04\x00") &&
        matches(base, 0x38cfe21,
                "\x48\x8b\x88\x50\x01\x00\x00\x48\x85\xc9\x74\x16\x48\x83\x79\x58\x00\x74\x0f\x80\x79\x60\x00") &&
        matches(base, 0x38cfec3,
                "\x48\x8b\x87\x10\x01\x00\x00\x48\x39\x87\x98\x06\x00\x00") &&
        matches(base, 0x239e880,
                "\xe8\x9b\x36\x59\x01\x48\x8b\xc8\xe8\x73\x15\x53\x01\x48\x8b\x96") &&
        matches(base, 0x38d6550,
                "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57"
                "\x48\x8d\xac\x24\x70\xf9\xff\xff\x48\x81\xec\x90\x07\x00\x00\x49") &&
        matches(base, 0x38cfe7f,
                "\x48\x8b\x8f\x28\x04\x00\x00\xe8\xc5\x66\x00\x00\x4c\x8d\x8c\x24") &&
        matches(base, 0x38cfea2,
                "\x48\x8b\x8f\x28\x04\x00\x00\xe8\xa2\x66\x00\x00\x48\x8b\x84\x24");
    if (!sigs_ok) return false;

    if (MH_CreateHook(base + 0x38cfe00, reinterpret_cast<void*>(on_update_ctx),
                      reinterpret_cast<void**>(&orig_update_ctx)) != MH_OK) {
        return false;
    }
    if (MH_CreateHook(base + 0x38d6550, reinterpret_cast<void*>(on_walk_root),
                      reinterpret_cast<void**>(&orig_walk_root)) != MH_OK) {
        MH_RemoveHook(base + 0x38cfe00);
        orig_update_ctx = nullptr;
        return false;
    }
    return true;
}

void stats(unsigned long long* out) {
    out[0] = skip_count.load(std::memory_order_relaxed);
    out[1] = run_count.load(std::memory_order_relaxed);
}

} // namespace v3::gui_update_fast
