#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "mp_gui_diag.hpp"
#include "../economy/queue_eval_fast.hpp"
#include "../scheduling/features.hpp"

namespace v3::mp_gui_diag {
namespace {

unsigned char* g_image = nullptr;
std::uint64_t g_qpf = 0;
DiagState g_state{};

std::atomic<HotjoinSerObserver> g_hotjoin_ser_obs{nullptr};
std::atomic<XferStartObserver> g_xfer_start_obs{nullptr};
std::atomic<SteamSendObserver> g_steam_send_obs{nullptr};

using PdxLogFn = void (WINAPI*)(const char*, int, int, int, const PdxStringView*);
using OosDetectedFn = void (WINAPI*)(void*);
using OosDumpFn = void (WINAPI*)(void*, const void*, const void*);
using NakamaFinFn = void (WINAPI*)(void*);
using NakamaHandleFn = void (WINAPI*)(const void*);
using SteamP2PFailFn = void (WINAPI*)(void*, const void*);
using MpHostGateFn = std::uint8_t (WINAPI*)(void*);
using SessCmdExecFn = std::uint8_t (WINAPI*)(void*, std::uint8_t);
using HotjoinSerFn = std::uint8_t (WINAPI*)(void*, void*);
using XferStartFn = void* (WINAPI*)(void*, const void*);
using SteamSendFn = std::uint8_t (WINAPI*)(void*, const void*, const void*, std::uint32_t, std::uint8_t);
using InvScore167Fn = std::uintptr_t (WINAPI*)(void*, std::int32_t);

PdxLogFn orig_pdx_log = nullptr;
OosDetectedFn orig_oos_detected = nullptr;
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
    bool already_latched = false;
    if (g_image) {
        const auto* sync_mgr = load_pod<const unsigned char*>(g_image + 0x5c45ae8);
        if (sync_mgr) {
            already_latched = load_pod<std::uint8_t>(sync_mgr + 0xd0) != 0;
        }
    }
    g_state.on_oos_detected(already_latched, qpc_now(), g_qpf);
    orig_oos_detected(ctx);
}

void WINAPI hook_oos_dump(void* mgr_v, const void* remote_v, const void* meta) {
    if (mgr_v && remote_v) {
        const auto* mgr = static_cast<const unsigned char*>(mgr_v);
        const auto* remote = static_cast<const unsigned char*>(remote_v);
        const std::uint8_t already_dumped = load_pod<std::uint8_t>(mgr + 0xc8);
        if (already_dumped == 0) {
            const std::int32_t local_cnt = load_pod<std::int32_t>(mgr + 0x14);
            const std::int32_t remote_cnt = load_pod<std::int32_t>(remote + 0x0c);
            const auto* local_u32 = load_pod<const std::uint32_t*>(mgr + 0x08);
            const auto* remote_u32 = load_pod<const std::uint32_t*>(remote + 0x00);
            const std::uint32_t sync_tick = load_pod<std::uint32_t>(mgr + 0x80);

            bool differs = (local_cnt != remote_cnt);
            if (!differs && local_cnt > 0 && local_u32 && remote_u32) {
                differs = (std::memcmp(local_u32, remote_u32,
                                       static_cast<std::size_t>(local_cnt) * sizeof(std::uint32_t)) != 0);
            }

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
                g_state.record_oos_check(0, sync_tick, local_u32, local_cnt,
                                         remote_u32, remote_cnt, cat_ptrs, lim,
                                         qpc_now(), g_qpf);
            }
        }
    }
    orig_oos_dump(mgr_v, remote_v, meta);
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

std::uint8_t WINAPI hook_sess_cmd_exec(void* session, std::uint8_t flag) {
    const std::uint64_t t0 = qpc_now();
    const std::uint8_t res = orig_sess_cmd_exec(session, flag);
    const std::uint64_t t1 = qpc_now();
    g_state.on_sess_cmd(t1 > t0 ? (t1 - t0) : 0ULL, t1, g_qpf);
    return res;
}

std::uint8_t WINAPI hook_hotjoin_ser(void* self, void* out_buf) {
    const auto obs = g_hotjoin_ser_obs.load(std::memory_order_acquire);
    if (obs) obs(self, out_buf, false, false);
    const std::uint64_t t0 = qpc_now();
    const std::uint8_t res = orig_hotjoin_ser(self, out_buf);
    const std::uint64_t t1 = qpc_now();
    g_state.on_hotjoin_ser(t1 > t0 ? (t1 - t0) : 0ULL, t1, g_qpf);
    if (obs) obs(self, out_buf, true, res != 0);
    return res;
}

void* WINAPI hook_xfer_start(void* mgr, const void* info) {
    const auto obs = g_xfer_start_obs.load(std::memory_order_acquire);
    if (obs) obs(mgr, info, false, nullptr);
    g_state.on_xfer_start(qpc_now());
    void* res = orig_xfer_start(mgr, info);
    if (obs) obs(mgr, info, true, res);
    return res;
}

std::uint8_t WINAPI hook_steam_send(void* ctx, const void* peer, const void* data,
                                    std::uint32_t size, std::uint8_t reliable) {
    const auto obs = g_steam_send_obs.load(std::memory_order_acquire);
    if (obs) obs(ctx, peer, data, size, reliable, false, false);
    const std::uint64_t t0 = qpc_now();
    const std::uint8_t res = orig_steam_send(ctx, peer, data, size, reliable);
    const std::uint64_t t1 = qpc_now();
    g_state.on_steam_send(size, t1 > t0 ? (t1 - t0) : 0ULL, g_qpf);
    if (obs) obs(ctx, peer, data, size, reliable, true, res != 0);
    return res;
}

std::uintptr_t WINAPI hook_inv_score_167(void* pool, std::int32_t mode) {
    const std::uint64_t t0 = qpc_now();
    const std::uintptr_t res = orig_inv_score_167(pool, mode);
    const std::uint64_t t1 = qpc_now();
    g_state.on_inv_score_167(t1 > t0 ? (t1 - t0) : 0ULL);
    return res;
}

template <std::size_t N, typename Fn>
void try_hook_one(unsigned char* base, std::size_t rva, const char (&sig)[N],
                  Fn detour, Fn& orig, std::uint32_t bit, std::uint32_t& mask) noexcept {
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

void prepare(unsigned char* base, std::uint64_t mode) noexcept {
    if (!base) return;
    g_image = base;
    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
        g_qpf = static_cast<std::uint64_t>(freq.QuadPart);
    }
    g_state.init(qpc_now(), g_qpf, mode);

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

    g_state.hooks_mask.store(mask, std::memory_order_release);
}

bool is_167fca0_hooked() noexcept {
    return (g_state.hooks_mask.load(std::memory_order_acquire) & kHookInvScore167) != 0;
}

std::size_t format_summary(char* buf, std::size_t cap, bool reset_window) noexcept {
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
    return g_state.format_summary(buf, cap, reset_window, qpc_now(), g_qpf, qev);
}

bool has_pending_alert() noexcept {
    return g_state.has_pending_alert(qpc_now(), g_qpf);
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

void on_gui_update_sample(std::uint32_t tooltip_cnt, bool dirty_150,
                          bool focus_same, bool recent_input, bool skipped) noexcept {
    g_state.on_gui_update_sample(tooltip_cnt, dirty_150, focus_same, recent_input, skipped);
}

void on_mp_click_drop(std::uint32_t cmd_id, std::int32_t tick_hours) noexcept {
    g_state.on_mp_click_drop(cmd_id, tick_hours);
}

} // namespace v3::mp_gui_diag
