#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "mp_gui_diag.hpp"
#include "auto_resync.hpp"
#include "../economy/queue_eval_fast.hpp"
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"
#include "../scheduling/session_reset.hpp"
#ifdef V3_PROFILE
#include "../profiling/weekly_cost.hpp"
#include "../profiling/valuation.hpp"
#include "formation_trace.hpp"
#include "region_order.hpp"
#include "../scheduling/join_transfer.hpp"
#include "../population/pop_set_fast.hpp"
#endif

namespace v3::mp_gui_diag {
namespace {

unsigned char* g_image = nullptr;
std::uint64_t g_qpf = 0;
DiagState g_state{};

std::atomic<HotjoinSerObserver> g_hotjoin_ser_obs{nullptr};
std::atomic<XferStartObserver> g_xfer_start_obs{nullptr};
std::atomic<SteamSendObserver> g_steam_send_obs{nullptr};
std::atomic<InvScore167Delegate> g_inv_score_167_delegate{nullptr};

using PdxLogFn = void (WINAPI*)(const char*, int, int, int, const PdxStringView*);
using OosDetectedFn = void (WINAPI*)(void*);
using OosDumpFn = void (WINAPI*)(void*, const void*, const void*);
using NakamaFinFn = void (WINAPI*)(void*);
using NakamaHandleFn = void (WINAPI*)(const void*);
using SteamP2PFailFn = void (WINAPI*)(void*, const void*);
using MpHostGateFn = std::uint8_t (WINAPI*)(void*);
using SessCmdExecFn = std::uint32_t (WINAPI*)(void*, std::uint8_t);
using HotjoinSerFn = std::uint8_t (WINAPI*)(void*, void*);
using XferStartFn = void* (WINAPI*)(void*, const void*);
using SteamSendFn = std::uint8_t (WINAPI*)(void*, const void*, const void*, std::uint32_t, std::uint8_t);
using InvScore167Fn = std::uintptr_t (WINAPI*)(void*, std::int32_t);
static_assert(std::is_same_v<InvScore167Fn, InvScore167OrigFn>);

PdxLogFn orig_pdx_log = nullptr;
OosDetectedFn orig_oos_detected = nullptr;
using InterfaceFn = void (WINAPI*)(unsigned char*);
InterfaceFn orig_interface_update = nullptr;
auto_resync::Request resync_request;
OosDumpFn orig_oos_dump = nullptr;
NakamaFinFn orig_nakama_fin = nullptr;
NakamaHandleFn orig_nakama_handle = nullptr;
SteamP2PFailFn orig_steam_p2p_fail = nullptr;
MpHostGateFn orig_mp_host_gate = nullptr;
SessCmdExecFn orig_sess_cmd_exec = nullptr;
HotjoinSerFn orig_hotjoin_ser = nullptr;
XferStartFn orig_xfer_start = nullptr;
SteamSendFn orig_steam_send = nullptr;
InvScore167Fn orig_inv_score_167 = nullptr;

template <typename T>
inline T load_pod(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template <std::size_t N>
inline bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline std::uint64_t qpc_now() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return q.QuadPart > 0 ? static_cast<std::uint64_t>(q.QuadPart) : 0ULL;
}

void WINAPI hook_pdx_log(const char* file, int line, int cat, int level,
                         const PdxStringView* msg) {
    g_state.on_pdx_log(file, line, cat, level, msg);
    orig_pdx_log(file, line, cat, level, msg);
}

void WINAPI hook_oos_detected(void* ctx) {
    const auto* mgr = g_image ? load_pod<const unsigned char*>(g_image + 0x5c45ae8) : nullptr;
    const bool already_latched = mgr && mgr[0xd0] != 0;
    const auto generation = session_reset::generation();
    g_state.on_oos_detected(already_latched, qpc_now(), g_qpf);
#ifndef V3_PROFILE
    if (!already_latched && g_image) {
        const auto role = mp_state::role_relaxed(g_image);
        g_state.record_oos_context(g_state.last_tick_hours.load(std::memory_order_relaxed),
                                   role, generation);
    }
#endif
    orig_oos_detected(ctx);
    // The first native call returns after writing the dump and dispatching the GUI event.
    if (orig_interface_update && mgr && !already_latched && generation == session_reset::generation() &&
        mgr == load_pod<const unsigned char*>(g_image + 0x5c45ae8) &&
        mp_state::role_relaxed(g_image) == 2u)
        resync_request.arm(generation);
}

#ifdef V3_PROFILE
char pop_run[33]{};
std::atomic_flag pop_signalled{};

// One empty table is a length mismatch. Two empty tables provide no comparison.
constexpr bool has_sync_sample(std::int32_t local, bool have_local,
                               std::int32_t remote, bool have_remote) noexcept {
    return (local || remote) && (local == 0 || (local > 0 && have_local)) &&
           (remote == 0 || (remote > 0 && have_remote));
}
static_assert(has_sync_sample(0, false, 1, true) && has_sync_sample(1, true, 0, false));
static_assert(!has_sync_sample(0, true, 0, true) && !has_sync_sample(1, false, 2, true) &&
              !has_sync_sample(-1, true, 2, true));

// Local logic clock at the callback, not a packet timestamp or the graphics frame.
std::optional<std::int32_t> sync_hour(std::uint64_t generation, unsigned role=1) noexcept {
    const auto app_slot = reinterpret_cast<const std::uintptr_t*>(g_image + 0x5c70d70);
    const auto app = __atomic_load_n(app_slot, __ATOMIC_ACQUIRE);
    const auto self = GetCurrentProcess();
    std::uintptr_t logic{}, again{};
    std::int32_t hour{};
    if (!app || !ReadProcessMemory(self, reinterpret_cast<const void*>(app + 0x608), &logic, sizeof(logic), nullptr) ||
        !logic || !ReadProcessMemory(self, reinterpret_cast<const void*>(logic + 8), &hour, sizeof(hour), nullptr) ||
        !ReadProcessMemory(self, reinterpret_cast<const void*>(app + 0x608), &again, sizeof(again), nullptr) ||
        again != logic || __atomic_load_n(app_slot, __ATOMIC_ACQUIRE) != app ||
        mp_state::role_relaxed(g_image) != role ||
        session_reset::generation() != generation) return {};
    return hour;
}

void signal_pop(auto_resync::Signal& event) noexcept {
    if (!event.bind(pop_run) || pop_signalled.test_and_set()) return;
    const auto error = GetLastError();
    if (!event.hour || event.hour%6 || event.hour>INT32_MAX ||
        event.generation != session_reset::generation() || session_reset::active_hotjoins.load() ||
        mp_state::role_relaxed(g_image) != event.role ||
        g_state.discon_total.load() || g_state.invalid_cmd_oos_count.load() || g_state.oos_detail_lost.load())
        event.reason = auto_resync::Signal::context;
    if (!formation_trace::write_frame(L"pop-sync",&event,sizeof(event),event.role,1))
        g_state.auto_resync_state.store("blocked_event");
    SetLastError(error);
}
#endif

void WINAPI hook_interface_update(unsigned char* owner) {
    orig_interface_update(owner);
    if (__builtin_return_address(0) != g_image + 0x239d820) return;
    const auto generation = resync_request.take();
    if (!generation) return;
    const bool valid = generation == session_reset::generation() && !g_state.discon_total.load() &&
        !g_state.invalid_cmd_oos_count.load() && auto_resync::current_window(g_image, owner);
    const bool links = valid && auto_resync::state_links_valid(g_image);
    // A native OOS report has only category checksums. Never issue the full-save GUI action.
    g_state.auto_resync_state.store(!valid ? "blocked" : links ? "blocked_no_delta" : "blocked_state_links");
#ifdef V3_PROFILE
    if (pop_run[0]) {
        const auto error = GetLastError();
        auto_resync::Signal event{};
        event.role = 2;
        event.generation = generation;
        event.hour = sync_hour(generation,2).value_or(0);
        if (!valid) event.reason = auto_resync::Signal::context;
        else if (!links) event.reason = auto_resync::Signal::links;
        signal_pop(event);
        SetLastError(error);
    }
#endif
}

void WINAPI hook_oos_dump(void* mgr_v, const void* remote_v, const void* meta) {
#ifdef V3_PROFILE
    const bool track = g_state.track_checks() && g_image && mp_state::role_relaxed(g_image) == 1u;
    const DWORD saved_error = track ? GetLastError() : 0;
    bool checked = false;
    std::optional<auto_resync::Signal> event;
#endif
    if (mgr_v && remote_v) {
        const auto* mgr = static_cast<const unsigned char*>(mgr_v);
        const auto* remote = static_cast<const unsigned char*>(remote_v);
        const std::uint8_t already_dumped = load_pod<std::uint8_t>(mgr + 0xc8);
        if (already_dumped == 0) {
            const std::int32_t local_cnt = load_pod<std::int32_t>(mgr + 0x14);
            const std::int32_t remote_cnt = load_pod<std::int32_t>(remote + 0x0c);
            const auto* local_u32 = load_pod<const std::uint32_t*>(mgr + 0x08);
            const auto* remote_u32 = load_pod<const std::uint32_t*>(remote + 0x00);
#ifdef V3_PROFILE
            const auto generation = track ? session_reset::generation() : 0;
#endif
            const std::uint32_t sync_tick = load_pod<std::uint32_t>(mgr + 0x80);

            bool differs = (local_cnt != remote_cnt);
            if (!differs && local_cnt > 0 && local_u32 && remote_u32) {
                differs = (std::memcmp(local_u32, remote_u32,
                                       static_cast<std::size_t>(local_cnt) * sizeof(std::uint32_t)) != 0);
            }

#ifdef V3_PROFILE
            if (track && has_sync_sample(local_cnt, local_u32, remote_cnt, remote_u32)) {
                const auto now = qpc_now();
                const auto hour = sync_hour(generation);
                g_state.on_sync_check(true, !differs, sync_tick, now, g_qpf, hour);
                if (differs && local_cnt && remote_cnt && pop_run[0]) {
                    event.emplace();
                    event->generation = generation;
                    event->role = 1;
                    event->hour = hour.value_or(0);
                    event->sync_tick = sync_tick;
                }
                checked = true;
            }
#else
            if (g_image) {
                const auto role = mp_state::role_relaxed(g_image);
                if (role == 1u || differs) {
                    const auto hour = g_state.last_tick_hours.load(std::memory_order_relaxed);
                    g_state.on_rel_sync_check(!differs, sync_tick, hour, role,
                                              session_reset::generation());
                }
            }
#endif
            if (differs) {
                const auto* cats_base = load_pod<const unsigned char*>(mgr + 0x50);
                const std::int32_t cat_cnt_raw = load_pod<std::int32_t>(mgr + 0x5c);
                const std::int32_t cat_cnt = (cat_cnt_raw > 0 && cats_base) ? cat_cnt_raw : 0;

                // Extract up to 256 MSVC 32B SSO std::string pointers on stack (zero heap alloc).
                constexpr std::int32_t kMaxCatExtract = 256;
                const char* cat_ptrs[kMaxCatExtract]{};
                const std::int32_t lim = cat_cnt < kMaxCatExtract ? cat_cnt : kMaxCatExtract;
                for (std::int32_t i = 0; i < lim; ++i) {
                    const unsigned char* s = cats_base + static_cast<std::size_t>(i) * 0x20u;
                    const std::uint64_t sz = load_pod<std::uint64_t>(s + 0x10);
                    const std::uint64_t cap = load_pod<std::uint64_t>(s + 0x18);
                    if (sz <= 256ULL) {
                        cat_ptrs[i] = (cap > 15ULL)
                                          ? load_pod<const char*>(s)
                                          : reinterpret_cast<const char*>(s);
                    }
                }
#ifdef V3_PROFILE
                if (event) event->classify(local_u32,local_cnt,remote_u32,remote_cnt,cat_ptrs,lim);
#endif
                g_state.record_oos_check(0, sync_tick, local_u32, local_cnt,
                                         remote_u32, remote_cnt, cat_ptrs, lim,
                                         qpc_now(), g_qpf);
            }
        }
    }
#ifdef V3_PROFILE
    if (track) {
        if (!checked) g_state.on_sync_check(false, false, 0, 0, g_qpf);
        SetLastError(saved_error);
    }
#endif
    orig_oos_dump(mgr_v, remote_v, meta);
#ifdef V3_PROFILE
    if (event) signal_pop(*event);
#endif
}

void WINAPI hook_nakama_fin(void* net_ctx) {
    g_state.on_disconnect(DisconKind::NakamaFin, 0, 0, qpc_now(), g_qpf);
    orig_nakama_fin(net_ctx);
}

void WINAPI hook_nakama_handle(const void* evt) {
    std::int32_t state_code = 0;
    if (evt) {
        state_code = load_pod<std::int32_t>(static_cast<const unsigned char*>(evt) + 0x08);
    }
    g_state.on_disconnect(DisconKind::NakamaHandle, state_code, 0, qpc_now(), g_qpf);
    orig_nakama_handle(evt);
}

void WINAPI hook_steam_p2p_fail(void* ctx, const void* err) {
    std::uint64_t steam_id = 0;
    std::int32_t err_code = 0;
    if (err) {
        const auto* p = static_cast<const unsigned char*>(err);
        steam_id = load_pod<std::uint64_t>(p + 0x00);
        err_code = static_cast<std::int32_t>(load_pod<std::uint8_t>(p + 0x08));
    }
    g_state.on_disconnect(DisconKind::SteamP2PFail, err_code, steam_id, qpc_now(), g_qpf);
    orig_steam_p2p_fail(ctx, err);
}

// Auditor Fix #2: NEVER walk [app+0x568] unlocked; read only scalars + return bool.
std::uint8_t WINAPI hook_mp_host_gate(void* sync_mgr) {
    std::uint32_t host_tick = 0;
    std::int32_t lag_bound = 0;
    if (g_image) {
        const auto* mgr = load_pod<const unsigned char*>(g_image + 0x5c45ae8);
        if (mgr) host_tick = load_pod<std::uint32_t>(mgr + 0x80);
        lag_bound = load_pod<std::int32_t>(g_image + 0x5c44c68);
    }
    const std::uint8_t blocked = orig_mp_host_gate(sync_mgr);
    g_state.on_lag_gate(host_tick, lag_bound, blocked != 0);
    return blocked;
}

std::uint32_t WINAPI hook_sess_cmd_exec(void* session, std::uint8_t flag) {
    // M2 without smart_pace has no graphics callback to sample the multiplayer role.
    const auto mode = g_state.active_mode.load(std::memory_order_relaxed);
    if (g_image && (mode & (feature::mp_resync_guard | feature::smart_pace)) == feature::mp_resync_guard)
        g_state.observe_role(mp_state::role_relaxed(g_image));
    const std::uint64_t t0 = qpc_now();
    const auto res = orig_sess_cmd_exec(session, flag);
    const std::uint64_t t1 = qpc_now();
#ifdef V3_PROFILE
    g_state.on_net_return(g_state.net_cmd, t0, t1, true); // Zero commands is valid.
#endif
    g_state.on_sess_cmd(t0 && t1 > t0 ? (t1 - t0) : 0ULL, t1, g_qpf);
    return res;
}
static_assert(sizeof(hook_sess_cmd_exec(nullptr, 0)) == 4); // 0x36777b9 consumes EAX, not AL.

std::uint8_t WINAPI hook_hotjoin_ser(void* self, void* out_buf) {
    const auto obs = g_hotjoin_ser_obs.load(std::memory_order_acquire);
    if (obs) obs(self, out_buf, false, g_image && __builtin_return_address(0) == g_image + 0x2de36e0);
    const std::uint64_t t0 = qpc_now();
    const std::uint8_t res = orig_hotjoin_ser(self, out_buf);
    const std::uint64_t t1 = qpc_now();
#ifdef V3_PROFILE
    g_state.on_net_return(g_state.net_ser, t0, t1, res != 0);
#endif
    g_state.on_hotjoin_ser(t0 && t1 > t0 ? (t1 - t0) : 0ULL, t1, g_qpf);
    if (obs) obs(self, out_buf, true, res != 0);
    return res;
}

void* WINAPI hook_xfer_start(void* mgr, const void* info) {
    const auto obs = g_xfer_start_obs.load(std::memory_order_acquire);
    XferStartScope scope(obs, mgr, info);
    const auto t0 = qpc_now();
    g_state.on_xfer_start(t0);
    void* res = orig_xfer_start(mgr, info);
    scope.result = res;
#ifdef V3_PROFILE
    if (g_state.track_checks()) g_state.on_net_return(g_state.net_xfer, t0, qpc_now(), res != nullptr);
#endif
    return res;
}

std::uint8_t WINAPI hook_steam_send(void* ctx, const void* peer, const void* data,
                                    std::uint32_t size, std::uint8_t reliable) {
    const auto obs = g_steam_send_obs.load(std::memory_order_acquire);
    if (obs) obs(ctx, peer, data, size, reliable, false, false);
    const std::uint64_t t0 = qpc_now();
    const std::uint8_t res = orig_steam_send(ctx, peer, data, size, reliable);
    const std::uint64_t t1 = qpc_now();
#ifdef V3_PROFILE
    g_state.on_net_return(g_state.net_send, t0, t1, res != 0);
#endif
    g_state.on_steam_send(size, t0 && t1 > t0 ? (t1 - t0) : 0ULL, g_qpf);
    if (obs) obs(ctx, peer, data, size, reliable, true, res != 0);
    return res;
}

std::uintptr_t WINAPI hook_inv_score_167(void* pool, std::int32_t mode) {
#ifdef V3_PROFILE
    v3::weekly::Child cost;
    v3::valuation::Pass pass(cost.parent && mode == 2, pool);
#endif
    const std::uint64_t t0 = qpc_now();
    const auto delegate = g_inv_score_167_delegate.load(std::memory_order_acquire);
    const std::uintptr_t res = delegate
        ? delegate(pool, mode, orig_inv_score_167)
        : orig_inv_score_167(pool, mode);
    const std::uint64_t t1 = qpc_now();
    g_state.on_inv_score_167(t1 > t0 ? (t1 - t0) : 0ULL);
#ifdef V3_PROFILE
    cost.score(mode, t1 > t0 ? (t1 - t0) : 0ULL);
#endif
    return res;
}

template <std::size_t N, typename Fn>
void try_hook_one(unsigned char* base, std::size_t rva, const char (&sig)[N],
                  Fn detour, Fn& orig, std::uint32_t bit, std::uint32_t& mask) noexcept {
    static_assert(N == 25);
    if (!matches(base, rva, sig)) return;
    if (MH_CreateHook(base + rva, reinterpret_cast<void*>(detour),
                      reinterpret_cast<void**>(&orig)) == MH_OK) {
        mask |= bit;
    }
}

} // namespace

void set_hotjoin_ser_observer(HotjoinSerObserver cb) noexcept {
    g_hotjoin_ser_obs.store(cb, std::memory_order_release);
}

void set_xfer_start_observer(XferStartObserver cb) noexcept {
    g_xfer_start_obs.store(cb, std::memory_order_release);
}

void set_steam_send_observer(SteamSendObserver cb) noexcept {
    g_steam_send_obs.store(cb, std::memory_order_release);
}

void set_inv_score_167_delegate(InvScore167Delegate cb) noexcept {
    g_inv_score_167_delegate.store(cb, std::memory_order_release);
}

std::uint32_t prepare(unsigned char* base, std::uint64_t mode, bool player_paths) noexcept {
    g_inv_score_167_delegate.store(nullptr, std::memory_order_release);
    if (!base) return 0;
    g_image = base;
    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
        g_qpf = static_cast<std::uint64_t>(freq.QuadPart);
    }
    g_state.init(qpc_now(), g_qpf, mode);
#ifdef V3_PROFILE
    v3::formation_trace::prepare(base, (mode & feature::mp_resync_guard) != 0);
    v3::region_order::prepare(base, (mode & feature::mp_resync_guard) != 0);
#endif

    std::uint32_t mask = 0;

    // 11 M1 read-only diagnostic hooks (all 24B PE sigs verified against 1.15.3 victoria3.exe).
    try_hook_one(base, 0x3e560f0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x81\xec\x80\x00\x00\x00\x49",
                 hook_pdx_log, orig_pdx_log, kHookPdxLog, mask);
    try_hook_one(base, 0x2ddfc10,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x48\x8b\xec\x48\x83\xec\x60\x48",
                 hook_oos_detected, orig_oos_detected, kHookOosDetected, mask);
    try_hook_one(base, 0x2de95a0,
                 "\x48\x89\x5c\x24\x10\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c",
                 hook_oos_dump, orig_oos_dump, kHookOosDump, mask);
    try_hook_one(base, 0x3b6f790,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xc9\x48",
                 hook_nakama_fin, orig_nakama_fin, kHookNakamaFin, mask);
    // Auditor Fix #1 exact sig (55 57 41 56)
    try_hook_one(base, 0x3b7a3f0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x55\x57\x41\x56\x48\x8d\x6c\x24\xb9\x48\x81\xec\x90\x00",
                 hook_nakama_handle, orig_nakama_handle, kHookNakamaHandle, mask);
    try_hook_one(base, 0x3b6d780,
                 "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57",
                 hook_steam_p2p_fail, orig_steam_p2p_fail, kHookSteamP2PFail, mask);
    // Verified 1.15.3 bytes (48 89 5c 24 10 ...)
    try_hook_one(base, 0x0f9eb50,
                 "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x54\x41\x56\x41\x57\x48\x83\xec\x50\x4c\x8b",
                 hook_mp_host_gate, orig_mp_host_gate, kHookMpHostGate, mask);
    try_hook_one(base, 0x3672b50,
                 "\x48\x8b\xc4\x88\x50\x10\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d",
                 hook_sess_cmd_exec, orig_sess_cmd_exec, kHookSessCmdExec, mask);
    // Verified 1.15.3 bytes (48 89 74 24 10 ...)
    try_hook_one(base, 0x3695090,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55\x41\x56\x41\x57\x48\x8d\x6c\x24",
                 hook_hotjoin_ser, orig_hotjoin_ser, kHookHotjoinSer, mask);
    try_hook_one(base, 0x366bae0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57",
                 hook_xfer_start, orig_xfer_start, kHookXferStart, mask);
    try_hook_one(base, 0x3b6cb60,
                 "\x48\x89\x4c\x24\x08\x55\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\xf0\x00\x00\x00\x48\x8d\x6c",
                 hook_steam_send, orig_steam_send, kHookSteamSend, mask);

    // 12th hook: read-only QPC timer on 0x167fca0 ONLY when neither timing nor wall_profile is enabled.
    if ((mode & (feature::timing | feature::wall_profile)) == 0) {
        try_hook_one(base, 0x167fca0,
                     "\x48\x8b\xc4\x48\x89\x58\x20\x89\x50\x10\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41",
                     hook_inv_score_167, orig_inv_score_167, kHookInvScore167, mask);
    }

    wchar_t opt[2]{};
    if ((player_paths || (mode & feature::mp_resync_guard)) &&
        GetEnvironmentVariableW(L"V3PERF_CHECK_RESYNC", opt, 2) == 1 && opt[0] == L'1') {
        std::uint32_t installed = 0;
        constexpr auto needed = kHookOosDetected | kHookNakamaFin | kHookNakamaHandle | kHookSteamP2PFail;
        if ((mask & needed) == needed && auto_resync::verified(base)) {
            const auto& site = auto_resync::sites[0];
            try_hook_one(base, site.rva, site.bytes, hook_interface_update, orig_interface_update, 1, installed);
        }
        g_state.auto_resync_state.store(installed ? "ready" : "unavailable");
    }
#ifdef V3_PROFILE
    constexpr auto required = kHookOosDetected | kHookOosDump | kHookNakamaFin | kHookNakamaHandle | kHookSteamP2PFail;
    if ((mask & required) == required && formation_trace::enabled.load() && region_order::enabled.load() &&
        GetEnvironmentVariableA("VC_POP_SYNC_RUN",pop_run,sizeof(pop_run)) != 32)
        pop_run[0] = 0;
#endif
    g_state.hooks_mask.store(mask, std::memory_order_release);
    return mask;
}

std::uint32_t prepare(unsigned char* base, std::uint64_t mode) noexcept {
    return prepare(base, mode, feature::player_paths(mode));
}

bool is_167fca0_hooked() noexcept {
    return (g_state.hooks_mask.load(std::memory_order_acquire) & kHookInvScore167) != 0;
}

#ifdef V3_PROFILE
static bool week_cpu(std::uint64_t& owner, std::uint64_t& process) noexcept {
    const auto time = [](FILETIME v) {
        return (std::uint64_t(v.dwHighDateTime) << 32) | v.dwLowDateTime;
    };
    FILETIME begin{}, end{}, user{}, kernel{};
    if (!GetThreadTimes(GetCurrentThread(), &begin, &end, &kernel, &user)) return false;
    owner = time(user) + time(kernel);
    if (!GetProcessTimes(GetCurrentProcess(), &begin, &end, &kernel, &user)) return false;
    process = time(user) + time(kernel);
    return true;
}

static WeekPoint week_point(bool task_only = false) noexcept {
    std::uint64_t owner{}, process{};
    if (!week_cpu(owner, process)) return {};
    if (task_only) return {qpc_now(), owner, process};
    unsigned long long pop[4]{};
    pop_set_fast::stats(pop);
    return {qpc_now(), owner, process, queue_eval_fast::qev_0918_qpc_total(),
            g_state.inv_167_qpc_total.load(std::memory_order_relaxed), pop[1], pop[3]};
}

WeekScope::WeekScope(int index) noexcept {
    if (index < 0) return;
    SpinGuard guard(g_state.week_lock, 1);
    if (!guard.locked || week_live.load(std::memory_order_acquire)) {
        g_state.lose_week(index);
        return;
    }
    start = week_point(index == kTaskOnly);
    if (!start.at) {
        g_state.lose_week(index);
        return;
    }
    if (index != kTaskOnly) g_state.current = {};
    g_state.owner_id = GetCurrentThreadId();
    slot = index;
    week_task.begin(slot, g_state.owner_id, week_cpu);
    // Reserve the task owner without enabling remove sampling on every tick.
    week_live.store(index == kTaskOnly ? UINT64_MAX : start.at, std::memory_order_release);
}

void WeekScope::finish(int h, bool valid, unsigned role) noexcept {
    if (slot < 0) return;
    week_task.owner.store(0, std::memory_order_release);
    const auto end = !valid ? WeekPoint{} : slot == kTaskOnly ? WeekPoint{qpc_now()} : week_point();
    // Task-only commands already hold this sentinel. Read their final CPU only at the slow threshold.
    if (slot != kTaskOnly) week_live.store(UINT64_MAX, std::memory_order_release);
    g_state.on_week(slot, h, start, end, role, week_cpu);
    week_live.store(0, std::memory_order_release);
    slot = -1;
}

void on_remove_sample(std::uint64_t token, bool ig, std::uint64_t a,
                      std::uint64_t b, std::uint64_t c) noexcept {
    SpinGuard guard(g_state.week_lock, 1);
    if (!guard.locked || !a || b < a || c < b || token != week_live.load(std::memory_order_acquire)) {
        g_state.sample_lost.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    auto& s = g_state.current;
    const auto i = ig ? 0 : 1;
    ++s.calls[i];
    s.ticks[i] += c - b;
    s.counter_ticks += b - a;
    if (GetCurrentThreadId() == g_state.owner_id) {
        ++s.owner_calls;
        s.owner_ticks += c - b;
    }
}

std::uint64_t start_qpc() noexcept {
    return g_state.start_qpc.load(std::memory_order_relaxed);
}
#endif

std::size_t format_summary(char* buf, std::size_t cap, bool reset_window) noexcept {
    g_state.last_session_gen.store(session_reset::generation(), std::memory_order_relaxed);
    v3::queue_eval_fast::QevDiagSnapshot snap{};
    v3::queue_eval_fast::diag_snapshot(snap);
    QevDiagInput qev{};
    qev.on_0918e00_calls = snap.on_0918e00_calls;
    qev.on_0918e00_qpc_total = snap.on_0918e00_qpc_total;
    qev.on_0918e00_qpc_max = snap.on_0918e00_qpc_max;
    qev.mp_bypass_calls = snap.mp_bypass_calls;
    qev.tooltip_bypass_calls = snap.tooltip_bypass_calls;
    qev.ungated_08c60a0_calls = snap.ungated_08c60a0_calls;
    qev.ungated_09649b0_calls = snap.ungated_09649b0_calls;
    qev.ungated_0dda1c0_calls = snap.ungated_0dda1c0_calls;
#ifdef V3_PROFILE
    if (buf && cap) {
        auto n = v3::formation_trace::summary(buf, cap);
        n += v3::region_order::summary(buf + n, cap - n);
        if (g_state.active_mode.load(std::memory_order_relaxed) & feature::mp_join_fast)
            n += join_transfer::summary(buf + n, cap - n);
        return n + g_state.format_summary(buf + n, cap - n, reset_window, qpc_now(), g_qpf, qev);
    }
#endif
    return g_state.format_summary(buf, cap, reset_window, qpc_now(), g_qpf, qev);
}

bool has_pending_alert() noexcept {
    return g_state.has_pending_alert(qpc_now(), g_qpf);
}

void on_graphics_sample(std::int64_t now_qpc, std::int64_t qpf,
                        bool in_game, bool running, std::int32_t speed,
                        std::uint8_t mp_role, std::int32_t tick_hours,
                        bool recent_input, bool pacing_armed,
                        bool past_startup_grace, std::int64_t gfx_qpc_dur,
                        GraphicsRawFlags raw_flags) noexcept {
    const std::uint64_t now_u = now_qpc > 0 ? static_cast<std::uint64_t>(now_qpc) : 0ULL;
    const std::uint64_t qpf_u = qpf > 0 ? static_cast<std::uint64_t>(qpf) : g_qpf;
    const std::uint64_t gfx_u = gfx_qpc_dur > 0 ? static_cast<std::uint64_t>(gfx_qpc_dur) : 0ULL;
    const std::uint64_t qev_qpc = v3::queue_eval_fast::qev_0918_qpc_total();
    g_state.on_graphics_sample(now_u, qpf_u, in_game, running, speed, mp_role, tick_hours,
                               recent_input, pacing_armed, past_startup_grace, gfx_u, qev_qpc,
                               true, raw_flags.raw_running, raw_flags.pause_obj_ok,
                               raw_flags.pause_byte, raw_flags.first_start_pending);
}

void on_graphics_sample(std::int64_t now_qpc, std::int64_t qpf,
                        bool in_game, bool running, std::int32_t speed,
                        std::uint8_t mp_role, std::int32_t tick_hours,
                        bool recent_input, bool pacing_armed,
                        bool past_startup_grace, std::int64_t gfx_qpc_dur) noexcept {
    const std::uint64_t now_u = now_qpc > 0 ? static_cast<std::uint64_t>(now_qpc) : 0ULL;
    const std::uint64_t qpf_u = qpf > 0 ? static_cast<std::uint64_t>(qpf) : g_qpf;
    const std::uint64_t gfx_u = gfx_qpc_dur > 0 ? static_cast<std::uint64_t>(gfx_qpc_dur) : 0ULL;
    const std::uint64_t qev_qpc = v3::queue_eval_fast::qev_0918_qpc_total();
    g_state.on_graphics_sample(now_u, qpf_u, in_game, running, speed, mp_role, tick_hours,
                               recent_input, pacing_armed, past_startup_grace, gfx_u, qev_qpc);
}

void on_gui_update_sample(std::uint32_t before, std::uint32_t after, bool dirty_150,
                          bool focus_same, bool recent_input, bool skipped) noexcept {
    g_state.on_gui_update_sample(before, after, dirty_150, focus_same, recent_input, skipped);
}

void on_mp_click_drop(std::uint32_t cmd_id, std::int32_t tick_hours) noexcept {
    g_state.on_mp_click_drop(cmd_id, tick_hours);
}

void on_mp_astar_bypass() noexcept {
    g_state.astar_mp_bypass.fetch_add(1, std::memory_order_relaxed);
}

} // namespace v3::mp_gui_diag
