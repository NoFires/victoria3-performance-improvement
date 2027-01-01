#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include "features.hpp"
#include "join_transfer.hpp"
#include "pace.hpp"
#include "session_reset.hpp"
#include "../diag/mp_gui_diag.hpp"
#include "../memory/low_mem_gfx.hpp"

#ifdef V3_PROFILE
#include "../diag/frame_telemetry.hpp"
#include "../profiling/wall_profile.hpp"
namespace v3::opt_probe {
void on_yield_enter(uintptr_t ret_rva, unsigned char enabled, unsigned char limited) noexcept;
void on_yield_after(uintptr_t ret_rva, unsigned char active) noexcept;
}
#endif

namespace v3::pace {
namespace {
using ObjectFn = void (WINAPI*)(unsigned char*);
using CommandFn = void (WINAPI*)(void*, unsigned, int);
using SleepFn = void (WINAPI*)(const int64_t*);
using BeginFn = unsigned char* (WINAPI*)(unsigned char*, unsigned char, unsigned char, const void*);

ObjectFn orig_poll = nullptr;
CommandFn orig_command = nullptr;
SleepFn orig_sleep = nullptr;
ObjectFn orig_graphics = nullptr;
BeginFn orig_yield_ctor = nullptr;
using VoidFn = void (WINAPI*)();
VoidFn orig_render_if_needed = nullptr;
using SteadyNowFn = int64_t* (WINAPI*)(int64_t*);
SteadyNowFn orig_steady_now = nullptr;
uint64_t active_mode = 0;
#ifdef V3_PROFILE
bool probe_yields = false;
#endif

unsigned char* image = nullptr;
DWORD self_pid = 0;
long long hz = 0;
long long pace_ticks = 0;
long long pace_max_ticks = 0;
long long mp_pace_ticks = 0;
long long last_gfx_ticks = 0;
long long last_render_qpc = 0;
long long unattended_since_qpc = 0;
AdaptivePaceTracker adaptive_tracker{};
uint64_t last_mp_render_cmd_epoch = 0;
bool mp_force_render_next = false;
WarmupTracker warmup_tracker{};
HANDLE wake_session = nullptr;
HANDLE wake_main = nullptr;

std::atomic<long long> last_dispatch_qpc{};
std::atomic<long long> last_render_qpc_atomic{};
std::atomic<long long> effective_pace_ticks_atomic{};
std::atomic<unsigned> mp_pace_ms_atomic{0};
std::atomic<uint64_t> cmd_epoch{ActivityScope::step};
std::atomic<uint64_t> cmd_wait_epoch{};
thread_local unsigned command_depth = 0;
VoidFn orig_world_access = nullptr;

void WINAPI on_world_access() {
    if (command_depth != 1) return orig_world_access();
    ActivityScope waiting(cmd_wait_epoch);
    orig_world_access();
}

std::atomic<unsigned long long> dispatch_seq{};
std::atomic<unsigned long long> completed_seq{};
std::atomic<bool> last_pending{};
std::atomic<bool> pacing_armed{};
std::atomic<bool> recent_input_atomic{};
std::atomic<unsigned> idle_skips{};

std::atomic<unsigned long long> frames_paced{};
std::atomic<unsigned long long> frames_rendered{};
std::atomic<unsigned long long> wake_hits{};
std::atomic<unsigned long long> labels_avoided{};
std::atomic<unsigned long long> yield_fast_skips{};
std::atomic<unsigned long long> frame_pacer_yields{};
std::atomic<bool> past_startup_grace_atomic{false};

struct Label {
    const char* text;
    int length;
    unsigned char flag;
};

template<class T>
T load(const void* p) noexcept {
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

long long qpc_now() noexcept {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

template<size_t N>
bool matches(const unsigned char* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

unsigned read_pace_ms() noexcept {
    wchar_t buf[32]{};
    const DWORD len = GetEnvironmentVariableW(L"V3PERF_PACE_MS", buf, sizeof(buf) / sizeof(*buf));
    if (!len || len >= sizeof(buf) / sizeof(*buf)) return kDefaultPaceMs;
    if (std::wcsspn(buf, L"0123456789") != len) return kDefaultPaceMs;
    wchar_t* end = nullptr;
    const unsigned long long val = std::wcstoull(buf, &end, 10);
    if (!end || *end) return kDefaultPaceMs;
    return clamp_pace_ms(val);
}

unsigned read_pace_max_ms(unsigned base_ms) noexcept {
    wchar_t buf[32]{};
    const DWORD len = GetEnvironmentVariableW(L"V3PERF_PACE_MAX_MS", buf, sizeof(buf) / sizeof(*buf));
    if (!len || len >= sizeof(buf) / sizeof(*buf)) return clamp_pace_max_ms(kDefaultPaceMaxMs, base_ms);
    if (std::wcsspn(buf, L"0123456789") != len) return clamp_pace_max_ms(kDefaultPaceMaxMs, base_ms);
    wchar_t* end = nullptr;
    const unsigned long long val = std::wcstoull(buf, &end, 10);
    if (!end || *end) return clamp_pace_max_ms(kDefaultPaceMaxMs, base_ms);
    return clamp_pace_max_ms(val, base_ms);
}

unsigned read_mp_pace_ms() noexcept {
    wchar_t buf[32]{};
    const DWORD len = GetEnvironmentVariableW(L"V3PERF_MP_PACE_MS", buf, sizeof(buf) / sizeof(*buf));
    if (!len || len >= sizeof(buf) / sizeof(*buf)) return kDefaultMpPaceMs;
    if (std::wcsspn(buf, L"0123456789") != len) return kDefaultMpPaceMs;
    wchar_t* end = nullptr;
    const unsigned long long val = std::wcstoull(buf, &end, 10);
    if (!end || *end) return kDefaultMpPaceMs;
    return clamp_mp_pace_ms(val);
}

bool has_recent_foreground_input(uint32_t grace_ms = kSpInputGraceMs) noexcept {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    if (fg_pid != self_pid) return false;
    LASTINPUTINFO lii{sizeof(lii), 0};
    if (!GetLastInputInfo(&lii)) return false;
    return input_is_recent(GetTickCount(), lii.dwTime, grace_ms);
}

void WINAPI on_poll(unsigned char* p) {
    if (__builtin_return_address(0) != image + 0xf9d874 || !p) return orig_poll(p);
    const auto session = session_reset::generation();
    const int32_t before = load<int32_t>(p + 0xd8);
#ifdef V3_PROFILE
    const bool wp_on = v3::wall_profile::active.load(std::memory_order_relaxed);
    bool wp_queue_busy = false;
    bool wp_pending_before = false;
    if (wp_on) {
        const auto* q = load<const unsigned char*>(image + 0x5c9d6c0);
        wp_queue_busy = (q && (load<int32_t>(q + 0x24) != 0 ||
                               load<int32_t>(q + 0x0c) != 0 ||
                               load<int32_t>(q + 0x6c) != 0)) ||
                        (load<uint8_t>(image + 0x5c9d6df) != 0);
        wp_pending_before = load<uint8_t>(p + 0x10a) != 0;
    }
#endif
    orig_poll(p);
    if (session != session_reset::generation()) return;
    const int32_t after = load<int32_t>(p + 0xd8);
    const uint8_t pending = load<uint8_t>(p + 0x10a);
    const bool advanced = after > before && __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == 0;
    const long long adv = advanced ? qpc_now() : 0;
    if (session != session_reset::generation()) return;
    last_pending.store(pending != 0, std::memory_order_relaxed);
    unsigned long long seq = 0;
    if (advanced) {
        last_dispatch_qpc.store(adv, std::memory_order_relaxed);
        seq = dispatch_seq.fetch_add(1, std::memory_order_release) + 1;
    }
    // A concurrent reset may have retired the queue before this publication.
    if (session != session_reset::generation()) {
        if (advanced) {
            complete_through(completed_seq, seq);
            long long stale = adv;
            if (!last_dispatch_qpc.compare_exchange_strong(stale, 0, std::memory_order_release)) return;
        }
        last_pending.store(false, std::memory_order_release);
        return;
    }
    if (advanced) {
        idle_skips.store(0, std::memory_order_relaxed);
#ifdef V3_PROFILE
        v3::wall_profile::on_poll_advance(adv);
#endif
        if (wake_session) SetEvent(wake_session);
    }
#ifdef V3_PROFILE
    else if (wp_on && __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == 0) {
        v3::wall_profile::on_poll_no_advance(wp_queue_busy, wp_pending_before || pending != 0);
    }
#endif
}

inline bool record_completion(unsigned long long seq, uint64_t session) noexcept {
    if (active_mode & feature::mp_resync_guard) {
        if (session != session_reset::generation() ||
            !last_dispatch_qpc.load(std::memory_order_acquire)) return false;
        complete_through(completed_seq, seq);
        return true;
    }
    completed_seq.store(seq, std::memory_order_release);
    return true;
}

void WINAPI on_command(void* cmd, unsigned id, int nested) {
    const auto session = session_reset::generation();
#ifdef V3_PROFILE
    const long long wp_cmd_t0 = v3::wall_profile::on_command_enter();
    v3::frame_telemetry::on_command(
        id, nested,
        wp_cmd_t0 > 0 ? wp_cmd_t0
                      : (v3::frame_telemetry::enabled() ? v3::frame_telemetry::qpc_now() : 0LL));
#endif
    const uint8_t mp_role = image ? __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) : 0u;
    bool has_serial_before = false;
    uint32_t serial_before = 0;
    int32_t cmd_tick_hours = 0;
    if (mp_role != 0u && !nested && image) {
        const auto* app = load<const unsigned char*>(image + 0x5c70d70);
        const auto* logic = app ? load<const unsigned char*>(app + 0x608) : nullptr;
        if (logic) {
            cmd_tick_hours = load<int32_t>(logic + 8);
            const auto* svec = load<const uint32_t*>(logic + 0x108);
            const uint32_t slen = load<uint32_t>(logic + 0x114);
            if (svec && slen > 0u) {
                serial_before = __atomic_load_n(svec, __ATOMIC_ACQUIRE);
                has_serial_before = true;
            }
        }
    }
#ifdef V3_PROFILE
    mp_gui_diag::WeekScope week(mp_gui_diag::week_slot(active_mode, mp_role, id, nested, cmd_tick_hours,
                                                     mp_gui_diag::week_task.image_size != 0));
#endif
    {
        ActivityScope active(cmd_epoch);
        struct CommandDepth {
            CommandDepth() { ++command_depth; }
            ~CommandDepth() { --command_depth; }
        } depth;
        orig_command(cmd, id, nested);
    }
#ifdef V3_PROFILE
    if (week.slot >= 0)
        week.finish(cmd_tick_hours, session == session_reset::generation() &&
                    __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == mp_role, mp_role);
#endif
    if (has_serial_before && image && session == session_reset::generation()) {
        const auto* app = load<const unsigned char*>(image + 0x5c70d70);
        const auto* logic = app ? load<const unsigned char*>(app + 0x608) : nullptr;
        if (logic) {
            const auto* svec = load<const uint32_t*>(logic + 0x108);
            const uint32_t slen = load<uint32_t>(logic + 0x114);
            if (svec && slen > 0u) {
                const uint32_t serial_after = __atomic_load_n(svec, __ATOMIC_ACQUIRE);
                if (serial_after == serial_before) {
                    v3::mp_gui_diag::on_mp_click_drop(id, cmd_tick_hours);
                }
            }
        }
    }
#ifdef V3_PROFILE
    v3::wall_profile::on_command_exit(id, nested, wp_cmd_t0);
#endif
    if ((active_mode & feature::smart_pace) && !nested && (id == 0x308a || id == 0x5b22) &&
        session == session_reset::generation() &&
        __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == 0) {
        const auto* q = load<const unsigned char*>(image + 0x5c9d6c0);
        const bool queue_empty = !q || (!load<int32_t>(q + 0x24) &&
                                        !load<int32_t>(q + 0x0c) &&
                                        !load<int32_t>(q + 0x6c));
        if (queue_empty || id == 0x5b22) {
            record_completion(dispatch_seq.load(std::memory_order_acquire), session);
        }
        if (wake_main) SetEvent(wake_main);
    }
}

void WINAPI on_sleep(const int64_t* ms) {
    const auto session = session_reset::generation();
    if (__builtin_return_address(0) == image + 0x3677837 && ms && *ms == 5 &&
        join_transfer::active()) {
        const int64_t short_sleep = 1;
        return orig_sleep(&short_sleep);
    }
    if ((active_mode & feature::smart_pace) && __builtin_return_address(0) == image + 0x3677837 && ms &&
        __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == 0 &&
        (*ms == 1 || *ms == 5)) {
        const auto dseq = dispatch_seq.load(std::memory_order_acquire);
        if (dseq > 0 && record_completion(dseq, session) && wake_main) SetEvent(wake_main);
        if (pacing_armed.load(std::memory_order_acquire) && wake_session) {
            const DWORD res = WaitForSingleObject(wake_session, static_cast<DWORD>(*ms));
            if (res == WAIT_OBJECT_0) {
                wake_hits.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            if (res == WAIT_TIMEOUT) return;
        }
    }
    orig_sleep(ms);
}

bool settled_game(const unsigned char* app) noexcept {
    return app && settled_game_phase(__atomic_load_n(
        reinterpret_cast<const uint64_t*>(app + 0x588), __ATOMIC_ACQUIRE));
}

void disarm_frame() noexcept {
    pacing_armed.store(false, std::memory_order_release);
    past_startup_grace_atomic.store(false, std::memory_order_release);
    last_render_qpc_atomic.store(0, std::memory_order_release);
    recent_input_atomic.store(false, std::memory_order_release);
    effective_pace_ticks_atomic.store(0, std::memory_order_release);
    idle_skips.store(0, std::memory_order_release);
}

// Only the graphics thread owns the non-atomic frame history.
void discard_frame() noexcept {
    disarm_frame();
    warmup_tracker.reset();
    adaptive_tracker.reset();
    unattended_since_qpc = 0;
    last_gfx_ticks = last_render_qpc = 0;
    last_mp_render_cmd_epoch = 0;
    mp_force_render_next = false;
}

void WINAPI on_graphics(unsigned char* p) {
    if (__builtin_return_address(0) != image + 0x36ace86 || !p) return orig_graphics(p);
    static uint64_t seen = 1;
    const auto session = session_reset::generation();
    if (seen != session) {
        seen = session;
        discard_frame();
    }
    const uint8_t mp_role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    const bool single_player = mp_role == 0u;
    const auto* published_app = load<const unsigned char*>(image + 0x5c70d70);
    const auto* app = load<const unsigned char*>(p + 0x28);
    const bool in_game = settled_game(app);
    const bool engine_running = __atomic_load_n(image + 0x5c9d6db, __ATOMIC_ACQUIRE) != 0;
    const auto* logic = in_game && engine_running ? load<const unsigned char*>(app + 0x608) : nullptr;
    const int speed = logic ? load<int32_t>(logic + 0x70) : -1;
    const auto* pause_obj = load<const unsigned char*>(image + 0x5c70d28);
    const bool pause_obj_ok = pause_obj != nullptr;
    const auto* pause_flag = live_pause_byte(logic != nullptr, engine_running, pause_obj);
    const bool pause_byte = pause_flag && load<uint8_t>(pause_flag) != 0;
    const int32_t tick_date = logic ? load<int32_t>(logic + 8) : 0;
    const bool first_start_pending = !logic || load<uint8_t>(logic + 0x150) != 0;
    const bool raw_running = pause_flag && !pause_byte;
    const bool sim_running = raw_running && !first_start_pending;
    const v3::mp_gui_diag::GraphicsRawFlags raw_flags{
        raw_running, pause_obj_ok, pause_byte, first_start_pending
    };
    const bool warmup_done = warmup_tracker.update_and_ready(
        in_game, raw_running, first_start_pending, tick_date);
    const bool running = sim_running && warmup_done;
    const long long now = qpc_now();
    const long long ld = last_dispatch_qpc.load(std::memory_order_relaxed);
    const bool is_mp_role = (mp_role == 1u || mp_role == 2u);
    const bool mp_pace_on = is_mp_role && mp_pace_ticks > 0 && (active_mode & feature::smart_pace) != 0;
    const bool recent_input =
        (single_player && in_game && running && speed == 4 && ld > 0)
            ? has_recent_foreground_input(kSpInputGraceMs)
            : ((mp_pace_on && in_game && running && speed == 4)
                   ? has_recent_foreground_input(kMpInputGraceMs)
                   : false);
    const uint64_t cur_cmd_epoch = cmd_epoch.load(std::memory_order_acquire);
    const bool in_flight = (completed_seq.load(std::memory_order_acquire) <
                            dispatch_seq.load(std::memory_order_acquire)) ||
                           last_pending.load(std::memory_order_relaxed);
    const long long active_timeout = in_flight ? (hz * 120LL) : hz;
    const bool active = single_player && in_game && running && speed == 4 &&
                        ld > 0 && now >= ld && (now - ld) < active_timeout;
    const bool adaptive_on = (active_mode & adaptive_pace_bit) != 0;
    if (!active || recent_input || !adaptive_on) {
        unattended_since_qpc = 0;
    } else if (unattended_since_qpc == 0) {
        unattended_since_qpc = now;
    }
    const long long unattended_ticks =
        (unattended_since_qpc > 0 && now >= unattended_since_qpc)
            ? (now - unattended_since_qpc)
            : 0LL;
    const long long elapsed_since_dispatch = (ld > 0 && now >= ld) ? (now - ld) : 0LL;
    const long long eff_pace_ticks =
        active ? compute_effective_pace_ticks(pace_ticks, pace_max_ticks, hz, in_flight,
                                              elapsed_since_dispatch, adaptive_tracker.ema_gfx_ticks,
                                              unattended_ticks, recent_input, adaptive_on)
               : pace_ticks;
    const PaceState state{
        single_player, in_game, running, ld > 0, recent_input, in_flight, speed,
        now, ld, last_render_qpc, eff_pace_ticks, hz
    };
    const bool skip_sp = should_pace(state);
    const MpPaceState mp_state{
        mp_role, in_game, running, first_start_pending, warmup_done, recent_input,
        mp_force_render_next, speed, cur_cmd_epoch, last_mp_render_cmd_epoch,
        now, last_render_qpc, mp_pace_ticks
    };
    const bool skip_mp = mp_pace_on && should_pace_mp(mp_state);
    const bool skip = skip_sp || skip_mp;
    // After native rendering only module slots are safe to inspect.
    const auto changed = [&] {
        return session_reset::generation() != session ||
            (in_game && engine_running && (!__atomic_load_n(image + 0x5c9d6db, __ATOMIC_ACQUIRE) ||
                __atomic_load_n(image + 0x5c9d578, __ATOMIC_ACQUIRE) != mp_role ||
                load<const unsigned char*>(image + 0x5c70d70) != published_app ||
                load<const unsigned char*>(image + 0x5c70d28) != pause_obj));
    };
    // Input and wait can both cross an unload. Never follow the saved logic/pause objects.
    const auto invalid = [&] {
        return changed() || ((active || skip_mp) && (load<const unsigned char*>(p + 0x28) != app ||
            !settled_game(app) || load<const unsigned char*>(app + 0x608) != logic ||
            session_reset::generation() != session));
    };
    bool invalidated = invalid();
    if (!invalidated) {
        past_startup_grace_atomic.store(warmup_done, std::memory_order_release);
        recent_input_atomic.store(recent_input, std::memory_order_release);
        effective_pace_ticks_atomic.store(eff_pace_ticks, std::memory_order_release);
        pacing_armed.store(active, std::memory_order_release);
        invalidated = session_reset::generation() != session;
    }
    bool wake_for_input = false;
    if (skip && !invalidated) {
        if (skip_mp) {
            const unsigned wait_ms = compute_mp_wait_ms(now, last_render_qpc, mp_pace_ticks, hz);
            if (wait_ms > 0 &&
                MsgWaitForMultipleObjects(0, nullptr, FALSE, wait_ms, QS_ALLINPUT) == WAIT_OBJECT_0) {
                mp_force_render_next = true;
                wake_for_input = true;
            }
        } else {
            const unsigned skips = in_flight ? 0u : idle_skips.fetch_add(1, std::memory_order_relaxed);
            const unsigned wait_ms = compute_wait_ms(now, last_render_qpc, eff_pace_ticks, hz, in_flight, skips);
            if (wait_ms > 0 && wake_main &&
                MsgWaitForMultipleObjects(1, &wake_main, FALSE, wait_ms, QS_ALLINPUT) ==
                    (WAIT_OBJECT_0 + 1)) {
                wake_for_input = true;
            }
        }
        invalidated = invalid();
    }
    if (invalidated) {
        discard_frame();
    } else if (skip && !wake_for_input) {
        frames_paced.fetch_add(1, std::memory_order_relaxed);
        v3::mp_gui_diag::on_graphics_sample(now, hz, in_game, sim_running, speed, mp_role,
                                            tick_date, recent_input, active, warmup_done, 0LL,
                                            raw_flags);
        return;
    }
    idle_skips.store(0, std::memory_order_relaxed);
    const long long render_start = qpc_now();
#ifdef V3_PROFILE
    const long long wp_t0 = v3::wall_profile::on_graphics_enter();
    v3::frame_telemetry::on_graphics_enter(render_start);
#endif
    orig_graphics(p);
#ifdef V3_PROFILE
    v3::wall_profile::on_graphics_exit(wp_t0);
#endif
    frames_rendered.fetch_add(1, std::memory_order_relaxed);
    if (invalidated) {
#ifdef V3_PROFILE
        v3::frame_telemetry::on_graphics_exit(qpc_now(), hz);
#endif
        return;
    }
    const long long done = qpc_now();
#ifdef V3_PROFILE
    v3::frame_telemetry::on_graphics_exit(done, hz);
#endif
    if (changed()) return discard_frame();
    last_gfx_ticks = done >= render_start ? (done - render_start) : 0LL;
    adaptive_tracker.record_gfx(last_gfx_ticks);
    last_render_qpc = done;
    last_render_qpc_atomic.store(done, std::memory_order_release);
    if (is_mp_role) {
        last_mp_render_cmd_epoch = cur_cmd_epoch;
        mp_force_render_next = false;
    }
    if (session_reset::generation() != session) return discard_frame();
    v3::low_mem_gfx::maybe_trim_on_render_thread(in_game && !sim_running, GetTickCount64(), session);
    v3::mp_gui_diag::on_graphics_sample(done, hz, in_game, sim_running, speed, mp_role,
                                        tick_date, recent_input, active, warmup_done, last_gfx_ticks,
                                        raw_flags);
}

inline unsigned char* init_inactive_yield(unsigned char* p) noexcept {
    p[0] = 0;
    p[0x48] = 0;
    p[0x50] = 0;
    const uint64_t zero = 0, sso_cap = 15;
    std::memcpy(p + 0x60, &zero, sizeof(zero));
    std::memcpy(p + 0x68, &sso_cap, sizeof(sso_cap));
    return p;
}

void WINAPI fast_render_if_needed() {
    if (__atomic_load_n(image + 0x5c403cd, __ATOMIC_ACQUIRE) == 0 ||
        __atomic_load_n(image + 0x543a574, __ATOMIC_RELAXED) == 0) {
        labels_avoided.fetch_add(1, std::memory_order_relaxed);
        yield_fast_skips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    orig_render_if_needed();
}

unsigned char* WINAPI short_label_begin(unsigned char* p, unsigned char enabled,
                                        unsigned char limited, const void* label) {
    const auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                      reinterpret_cast<uintptr_t>(image);
#ifdef V3_PROFILE
    if (probe_yields) v3::opt_probe::on_yield_enter(site, enabled, limited);
    v3::wall_profile::on_yield_begin_enter(site, enabled, limited);
#endif
    if ((active_mode & feature::yield_fast_skip) &&
        enabled == 0 && limited == 1 && p && is_voluntary_yield_site(site)) {
        if (site == 0xe6c7d2 || site == 0x147be4a || site == 0x165c77d) {
            labels_avoided.fetch_add(1, std::memory_order_relaxed);
        }
        yield_fast_skips.fetch_add(1, std::memory_order_relaxed);
        init_inactive_yield(p);
#ifdef V3_PROFILE
        if (probe_yields) v3::opt_probe::on_yield_after(site, 0);
        v3::wall_profile::on_yield_begin_exit(site, 0);
#endif
        return p;
    }
    if ((active_mode & feature::smart_lock_gate) &&
        site == 0x1480316 && enabled == 1 && limited == 0 && p) {
        const bool sp = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == 0;
        const bool render_req = __atomic_load_n(image + 0x5c403cd, __ATOMIC_ACQUIRE) != 0;
        if (should_gate_lock(pacing_armed.load(std::memory_order_acquire),
                             recent_input_atomic.load(std::memory_order_acquire),
                             sp, render_req, qpc_now(),
                             last_render_qpc_atomic.load(std::memory_order_acquire),
                             effective_pace_ticks_atomic.load(std::memory_order_acquire), hz)) {
            init_inactive_yield(p);
#ifdef V3_PROFILE
            if (probe_yields) v3::opt_probe::on_yield_after(site, 0);
            v3::wall_profile::on_yield_begin_exit(site, 0);
#endif
            return p;
        }
    }
    unsigned char* res = nullptr;
    bool handled = false;
    if ((active_mode & feature::release_short_label) && limited == 1 && label &&
        (site == 0xe6c7d2 || site == 0x147be4a || site == 0x165c77d)) {
        Label empty{};
        std::memcpy(&empty, label, offsetof(Label, flag) + 1);
        if (empty.length == 19 && !empty.flag &&
            reinterpret_cast<uintptr_t>(empty.text) ==
                reinterpret_cast<uintptr_t>(image) + 0x4788c30) {
            empty.length = 0;
            labels_avoided.fetch_add(1, std::memory_order_relaxed);
            res = orig_yield_ctor(p, enabled, limited, &empty);
            handled = true;
        }
    }
    if (!handled) res = orig_yield_ctor(p, enabled, limited, label);
#ifdef V3_PROFILE
    if (probe_yields) v3::opt_probe::on_yield_after(site, p ? *p : 0);
    v3::wall_profile::on_yield_begin_exit(site, p ? *p : 0);
#endif
    return res;
}
} // namespace

void reset_session() noexcept {
    // The graphics thread resets non-atomic frame history on its next entry.
    cmd_epoch.fetch_add(ActivityScope::step, std::memory_order_release);
    last_dispatch_qpc.store(0, std::memory_order_release);
    disarm_frame();
    // Keep sequence numbers unique across sessions, retire the old dispatches.
    complete_through(completed_seq, dispatch_seq.load(std::memory_order_acquire));
    last_pending.store(false, std::memory_order_release);
}

uint64_t command_epoch() noexcept {
    return cmd_epoch.load(std::memory_order_acquire);
}

uint64_t command_wait_epoch() noexcept {
    return cmd_wait_epoch.load(std::memory_order_acquire);
}

unsigned mp_pace_ms() noexcept {
    return mp_pace_ms_atomic.load(std::memory_order_acquire);
}

// Idea adapted from MIT-licensed Victoria 3 frame-limiter spin-yield (MinHook runtime detour).
// Verified 1.15.3 0x0682060: returns out_rcx filled with qpc * 100 ns when QPF == 10 MHz.
int64_t* WINAPI on_steady_now(int64_t* out) {
    if (out && __builtin_return_address(0) == image + 0x37c0bec) {
        thread_local uint32_t spin_count = 0;
        if (should_frame_pacer_yield(++spin_count)) {
            frame_pacer_yields.fetch_add(1, std::memory_order_relaxed);
            SwitchToThread();
        }
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        *out = qpc_10mhz_to_ns(q.QuadPart);
        return out;
    }
    return orig_steady_now(out);
}

unsigned long long fast_skip_count() noexcept {
    return yield_fast_skips.load(std::memory_order_relaxed);
}

bool is_past_startup_grace() noexcept {
    return past_startup_grace_atomic.load(std::memory_order_acquire);
}

bool prepare(unsigned char* base, uint64_t mode) {
    image = base;
    active_mode = mode;
    mp_pace_ticks = 0;
    mp_pace_ms_atomic.store(0u, std::memory_order_release);
#ifdef V3_PROFILE
    probe_yields = (mode & feature::opt_probe) != 0;
#endif
    const bool need_command_hook =
        (mode & (feature::smart_pace | feature::map_diorama_opt | feature::military_gui_cache
#ifdef V3_PROFILE
                 | feature::wall_profile
#endif
                 )) != 0;
    if (need_command_hook) {
        if (!matches(base, 0x1097c70, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd0\x48") ||
            MH_CreateHook(base + 0x1097c70, reinterpret_cast<void*>(on_command),
                          reinterpret_cast<void**>(&orig_command)) != MH_OK) return false;
    }
    // One shared sleep detour. Join-only mode needs no graphics, poll or wake events.
    if (mode & (feature::smart_pace | feature::mp_join_fast | feature::mp_resync_guard)) {
        if (!matches(base, 0x6c2360, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xf9\x48\x8d\x4c\x24\x30\xe8") ||
            !matches(base, 0x3677832, "\xe8\x29\xab\x04\xfd\xb0\x01") ||
            MH_CreateHook(base + 0x6c2360, reinterpret_cast<void*>(on_sleep),
                          reinterpret_cast<void**>(&orig_sleep)) != MH_OK) return false;
    }
    // Without this optional observer, commands always block live GUI reuse.
    if ((mode & feature::gui_update_skip) &&
        matches(base, 0x36af660, "\x40\x53\x48\x83\xec\x20\x48\x8d\x0d\xeb\xdd\xd9\x01\xff\x15\xd5\x01\xec\x00\x48\x8d\x0d\x26\xda") &&
        MH_CreateHook(base + 0x36af660, reinterpret_cast<void*>(on_world_access),
                      reinterpret_cast<void**>(&orig_world_access)) != MH_OK)
        orig_world_access = nullptr;
    if (mode & feature::smart_pace) {
        LARGE_INTEGER freq;
        if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;
        hz = freq.QuadPart;
        self_pid = GetCurrentProcessId();
        const unsigned pace_ms = read_pace_ms();
        const unsigned pace_max_ms = read_pace_max_ms(pace_ms);
        const unsigned mp_ms = read_mp_pace_ms();
        pace_ticks = (hz * static_cast<long long>(pace_ms)) / 1000LL;
        pace_max_ticks = (hz * static_cast<long long>(pace_max_ms)) / 1000LL;
        mp_pace_ticks = (hz * static_cast<long long>(mp_ms)) / 1000LL;
        mp_pace_ms_atomic.store(mp_ms, std::memory_order_release);
        effective_pace_ticks_atomic.store(pace_ticks, std::memory_order_relaxed);
        if (!matches(base, 0xf9ecf0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x48\x8d\x6c\x24\xb9\x48\x81\xec\x90\x00\x00\x00\xc5\xf8\x29\xb4") ||
            !matches(base, 0xf9d86f, "\xe8\x7c\x14\x00\x00") ||
            !matches(base, 0xf9ed4d, "\x0f\xb6\x05\x24\xe8\xcf\x04\xa8\xfd") ||
            !matches(base, 0xf9ed5c, "\x80\x3d\x78\xe9\xcf\x04\x00") ||
            !matches(base, 0xf9ed7d, "\x48\x8b\x05\x3c\xe9\xcf\x04") ||
            !matches(base, 0xf9edb4, "\x48\x8b\x05\x6d\x1f\xcd\x04\x80\x78\x20\x00\x0f") ||
            !matches(base, 0xf9ee09, "\x8b\x70\x08\x39\xb3\xd8\x00\x00\x00") ||
            !matches(base, 0xf9eead, "\x89\xbb\xd0\x00\x00\x00\x89\xb3\xd8\x00\x00\x00") ||
            !matches(base, 0x23dc8b0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57\x48\x81\xec\xb0\x00\x00\x00\xc5\xf8\x29\xb4\x24") ||
            !matches(base, 0x36aee70, "\x8b\x81\x8c\x05\x00\x00\x89\x81\x88\x05\x00\x00\xc7\x81\x8c\x05\x00\x00\x06\x00\x00\x00\xc3\xcc") ||
            !matches(base, 0x36ace83, "\xff\x50\x20\x48\x8b\x9e\x18\x05\x00\x00") ||
            !matches(base, 0x239ddec, "\x48\x8b\x88\x08\x06\x00\x00\x80\xb9\x50\x01\x00\x00\x00\x0f\x84") ||
            !matches(base, 0x0cb3cc3, "\xc6\x86\x50\x01\x00\x00\x00") ||
            !matches(base, 0x1471e28, "\xc6\x87\x50\x01\x00\x00\x01")) return false;
        wake_session = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        wake_main = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!wake_session || !wake_main) return false;
        if (MH_CreateHook(base + 0xf9ecf0, reinterpret_cast<void*>(on_poll),
                          reinterpret_cast<void**>(&orig_poll)) != MH_OK ||
            MH_CreateHook(base + 0x23dc8b0, reinterpret_cast<void*>(on_graphics),
                          reinterpret_cast<void**>(&orig_graphics)) != MH_OK) return false;
        if (hz == 10'000'000LL) {
            if (!matches(base, 0x0682060, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\xd9\xe8\x62\xe7\xd8\x03\x48\x8b\xf8\xe8\x3e\xe7") ||
                !matches(base, 0x37c0be7, "\xe8\x74\x14\xec\xfc") ||
                MH_CreateHook(base + 0x0682060, reinterpret_cast<void*>(on_steady_now),
                              reinterpret_cast<void**>(&orig_steady_now)) != MH_OK) return false;
        }
    }
    const bool need_yield_hook =
        (mode & (feature::release_short_label | feature::yield_fast_skip | feature::smart_lock_gate)) != 0;
    if (need_yield_hook) {
        const unsigned char ctor[] = {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,
            0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x41,0x0f,0xb6,0xd8};
        const unsigned char gate[] = {0x84,0xdb,0x74,0x10,0x48,0x63,0x05,0x1a,0x80,0xfc,
            0x03,0x48,0x3b,0xc8,0x0f,0x8c,0x8c,0,0,0};
        if (std::memcmp(base + 0x147bb50, ctor, sizeof(ctor)) ||
            std::memcmp(base + 0x147bc0b, gate, sizeof(gate)) ||
            std::memcmp(base + 0xe6c7cd, "\xe8\x7e\xf3\x60\0\x48\x8d\x4d\xa7\xe8\xf5\xf4\x60\0", 14)) return false;
        if (mode & feature::yield_fast_skip) {
            if (!matches(base, 0x147be00, "\x48\x81\xec\xa8\x00\x00\x00\x80\x3d\xbf\x45\x7c\x04\x00\x74\x0d\x80\x3d\x5d\xe7\xfb\x03\x00\x74") ||
                !matches(base, 0x147bcd0, "\x48\x83\xec\x28\x80\x39\x00\x48\x89\x5c\x24\x38\x48\x8b\xd9\x0f") ||
                !matches(base, 0x8eec48, "\xe8\x03\xcf\xb8\x00\x48\x8d\x8c\x24\xf0\x00\x00\x00\xe8\x76\xd0\xb8\x00") ||
                !matches(base, 0x9bbf13, "\xe8\x38\xfc\xab\x00\x48\x8d\x4c\x24\x40\xe8\xae\xfd\xab\x00") ||
                !matches(base, 0xbce749, "\xe8\x02\xd4\x8a\x00\x48\x8d\x4d\x90\xe8\x79\xd5\x8a\x00") ||
                !matches(base, 0xde16ec, "\xe8\x5f\xa4\x69\x00\x48\x8d\x8d\x70\x02\x00\x00\xe8\xd3\xa5\x69\x00") ||
                !matches(base, 0xe6c7cd, "\xe8\x7e\xf3\x60\x00\x48\x8d\x4d\xa7\xe8\xf5\xf4\x60\x00") ||
                !matches(base, 0xfc68a2, "\xe8\xa9\x52\x4b\x00\x48\x8d\x4c\x24\x40\xe8\x1f\x54\x4b\x00") ||
                !matches(base, 0x147be45, "\xe8\x06\xfd\xff\xff\x48\x8d\x4c\x24\x30\xe8\x7c\xfe\xff\xff") ||
                !matches(base, 0x1480278, "\xe8\xd3\xb8\xff\xff\x48\x8d\x8d\x90\x01\x00\x00\xe8\x47\xba\xff\xff") ||
                !matches(base, 0x14871a5, "\xe8\xa6\x49\xff\xff\x48\x8d\x8d\xd0\x00\x00\x00\xe8\x1a\x4b\xff\xff") ||
                !matches(base, 0x14ea41e, "\xe8\x2d\x17\xf9\xff\x48\x8d\x8d\x70\x01\x00\x00\xe8\xa1\x18\xf9\xff") ||
                !matches(base, 0x165c778, "\xe8\xd3\xf3\xe1\xff\x48\x8d\x4c\x24\x40\xe8\x49\xf5\xe1\xff")) return false;
            if (MH_CreateHook(base + 0x147be00, reinterpret_cast<void*>(fast_render_if_needed),
                              reinterpret_cast<void**>(&orig_render_if_needed)) != MH_OK) return false;
        }
        if (mode & feature::smart_lock_gate) {
            if (!matches(base, 0x1480311, "\xe8\x3a\xb8\xff\xff\xc6\x85\x80\x01\x00\x00\x01")) return false;
        }
        if (MH_CreateHook(base + 0x147bb50, reinterpret_cast<void*>(short_label_begin),
                          reinterpret_cast<void**>(&orig_yield_ctor)) != MH_OK) return false;
    }
    return true;
}

void stats(unsigned long long* out) {
    out[0] = frames_paced.load(std::memory_order_relaxed);
    out[1] = frames_rendered.load(std::memory_order_relaxed);
    out[2] = wake_hits.load(std::memory_order_relaxed);
    out[3] = labels_avoided.load(std::memory_order_relaxed);
}

} // namespace v3::pace
