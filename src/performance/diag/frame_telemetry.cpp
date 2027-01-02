#ifdef V3_PROFILE

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <MinHook.h>

#include "frame_telemetry.hpp"
#include "../memory/tex_upload_pace.hpp"
#include "../scheduling/features.hpp"
#include "../../shared/diag_log.hpp"
#include "../../framework/src/hook_registry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace v3::frame_telemetry {
namespace {

using LockWaitFn = void*(WINAPI*)(void* out, std::uint32_t a, std::uint32_t b, void* c);
using OnePtrFn = void(WINAPI*)(void* self);
using OnePtrFloatFn = void(WINAPI*)(void* self, float dt);
using TwoPtrFn = void(WINAPI*)(void* self, void* arg);

LockWaitFn g_orig_lock_wait = nullptr;
OnePtrFn g_orig_map_vis = nullptr;
OnePtrFn g_orig_city_gfx = nullptr;
OnePtrFloatFn g_orig_map_move = nullptr;
TwoPtrFn g_orig_tex_enq = nullptr;
TwoPtrFn g_orig_tex_up = nullptr;

std::atomic<bool> g_enabled{false};
std::atomic<std::uint32_t> g_hooks_mask{0};
std::atomic<bool> g_lock_hook_skipped{false};
long long g_hz = 0;

// Histograms (zero heap, zero emutls, zero atexit).
Histogram g_h_frame_dt{};
Histogram g_h_gfx_total{};
Histogram g_h_lock_wait{};
Histogram g_h_pure_render{};
Histogram g_h_cmd_lat{};
Histogram g_h_map_move{};

// Main-thread per-frame accumulators (written only by g_gfx_tid inside on_graphics).
// Use atomics so we emit zero __emutls_t and avoid any thread-local state issues.
std::atomic<DWORD> g_gfx_tid{0};
std::atomic<std::uint64_t> g_frame_lock_us{0};
std::atomic<std::uint64_t> g_frame_map430_us{0};
std::atomic<std::uint64_t> g_frame_map_vis_us{0};
std::atomic<std::uint64_t> g_frame_naval_us{0};
std::atomic<std::uint64_t> g_frame_city_gfx_us{0};
std::atomic<std::uint64_t> g_frame_map_move_us{0};
std::atomic<std::uint64_t> g_frame_tex_enq_us{0};

// Background texture uploader deltas (reset each rendered frame via exchange).
std::atomic<std::uint64_t> g_tex_up_delta_us{0};
std::atomic<std::uint32_t> g_tex_up_delta_cnt{0};

// Global totals / peaks for zoom/render sub-phases.
std::atomic<std::uint64_t> g_map430_calls{0};
std::atomic<std::uint64_t> g_map430_max_us{0};
std::atomic<std::uint64_t> g_map_vis_calls{0};
std::atomic<std::uint64_t> g_map_vis_max_us{0};
std::atomic<std::uint64_t> g_naval_calls{0};
std::atomic<std::uint64_t> g_naval_max_us{0};
std::atomic<std::uint64_t> g_city_gfx_calls{0};
std::atomic<std::uint64_t> g_city_gfx_max_us{0};
std::atomic<std::uint64_t> g_map_move_calls{0};
std::atomic<std::uint64_t> g_map_move_max_us{0};
std::atomic<std::uint64_t> g_tex_enq_calls{0};
std::atomic<std::uint64_t> g_tex_enq_max_us{0};
std::atomic<std::uint64_t> g_tex_up_calls{0};
std::atomic<std::uint64_t> g_tex_up_max_us{0};

// Pending command timestamp (main thread only; atomic for safety).
std::atomic<long long> g_pending_cmd_qpc{0};
std::atomic<unsigned> g_pending_cmd_id{0};
std::atomic<long long> g_last_gfx_exit_qpc{0};
std::atomic<long long> g_last_gfx_enter_qpc{0};

// Pre-15 frame ring & active crossing windows (render/main thread, guarded by g_zoom_lock).
std::atomic_flag g_zoom_lock = ATOMIC_FLAG_INIT;
bool g_has_prev_cam = false;
float g_prev_cam_h = 0.0f;
std::array<FrameSnap, kPreRingSize> g_pre_ring{};
std::size_t g_pre_pos = 0;
std::size_t g_pre_count = 0;
std::array<int, 4> g_post_rem{};             // [0]=in_300 [1]=out_300 [2]=in_600 [3]=out_600
std::array<CrossingStats, 4> g_crossings{};  // peak over +-15 frames around each crossing

SelClearTable g_sel_clear{};

inline std::uint64_t qpc_to_us(long long dt, long long hz) noexcept {
    if (dt <= 0 || hz <= 0) return 0u;
    const auto udt = static_cast<unsigned long long>(dt);
    const auto uhz = static_cast<unsigned long long>(hz);
    const unsigned long long q = udt / uhz;
    const unsigned long long r = udt % uhz;
    return q * 1000000ULL + (r * 1000000ULL) / uhz;
}

inline void update_max(std::atomic<std::uint64_t>& dst, std::uint64_t v) noexcept {
    std::uint64_t cur = dst.load(std::memory_order_relaxed);
    while (v > cur && !dst.compare_exchange_weak(
                          cur, v, std::memory_order_relaxed, std::memory_order_relaxed)) {
    }
}

inline std::uint32_t sat_u32(std::uint64_t v) noexcept {
    return v > 0xffffffffULL ? 0xffffffffu : static_cast<std::uint32_t>(v);
}

bool match_sig_n(const unsigned char* base, std::uintptr_t rva, const char* hex,
                 std::size_t n_bytes) noexcept {
    unsigned char expected[64]{};
    if (n_bytes == 0u || n_bytes > sizeof(expected)) return false;
    auto hv = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0u; i < n_bytes; ++i) {
        const int hi = hv(hex[i * 2u]);
        const int lo = hv(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) return false;
        expected[i] = static_cast<unsigned char>((hi << 4) | lo);
    }
    return std::memcmp(base + rva, expected, n_bytes) == 0;
}

bool match_sig(const unsigned char* base, std::uintptr_t rva, const char* hex24) noexcept {
    return match_sig_n(base, rva, hex24, 24u);
}

bool env_is_one(const char* name) noexcept {
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA(name, buf, sizeof(buf));
    return n == 1u && buf[0] == '1';
}

inline bool in_gfx_this_thread() noexcept {
    const DWORD gfx_tid = g_gfx_tid.load(std::memory_order_relaxed);
    return gfx_tid != 0u && gfx_tid == GetCurrentThreadId();
}

void* WINAPI on_lock_wait(void* out, std::uint32_t a, std::uint32_t b, void* c) {
    if (!in_gfx_this_thread()) {
        return g_orig_lock_wait(out, a, b, c);
    }
    const long long t0 = qpc_now();
    void* res = g_orig_lock_wait(out, a, b, c);
    const std::uint64_t us = qpc_to_us(qpc_now() - t0, g_hz);
    g_frame_lock_us.fetch_add(us, std::memory_order_relaxed);
    return res;
}

void WINAPI on_map_vis(void* self) {
    const long long t0 = qpc_now();
    g_orig_map_vis(self);
    const std::uint64_t us = qpc_to_us(qpc_now() - t0, g_hz);
    g_map_vis_calls.fetch_add(1u, std::memory_order_relaxed);
    update_max(g_map_vis_max_us, us);
    if (in_gfx_this_thread()) {
        g_frame_map_vis_us.fetch_add(us, std::memory_order_relaxed);
    }
}

void WINAPI on_city_gfx(void* self) {
    const long long t0 = qpc_now();
    g_orig_city_gfx(self);
    const std::uint64_t us = qpc_to_us(qpc_now() - t0, g_hz);
    g_city_gfx_calls.fetch_add(1u, std::memory_order_relaxed);
    update_max(g_city_gfx_max_us, us);
    if (in_gfx_this_thread()) {
        g_frame_city_gfx_us.fetch_add(us, std::memory_order_relaxed);
    }
}

void WINAPI on_map_move(void* self, float dt) {
    const long long t0 = qpc_now();
    g_orig_map_move(self, dt);
    const std::uint64_t us = qpc_to_us(qpc_now() - t0, g_hz);
    g_map_move_calls.fetch_add(1u, std::memory_order_relaxed);
    update_max(g_map_move_max_us, us);
    g_h_map_move.record(us);
    if (in_gfx_this_thread()) {
        g_frame_map_move_us.fetch_add(us, std::memory_order_relaxed);
    }
}

void WINAPI on_tex_enq(void* streamer, void* queue) {
    const long long t0 = qpc_now();
    g_orig_tex_enq(streamer, queue);
    const std::uint64_t us = qpc_to_us(qpc_now() - t0, g_hz);
    g_tex_enq_calls.fetch_add(1u, std::memory_order_relaxed);
    update_max(g_tex_enq_max_us, us);
    g_frame_tex_enq_us.fetch_add(us, std::memory_order_relaxed);
}

void record_tex_up_dt(long long dt_qpc) noexcept {
    const std::uint64_t us = qpc_to_us(dt_qpc, g_hz);
    g_tex_up_calls.fetch_add(1u, std::memory_order_relaxed);
    update_max(g_tex_up_max_us, us);
    g_tex_up_delta_us.fetch_add(us, std::memory_order_relaxed);
    g_tex_up_delta_cnt.fetch_add(1u, std::memory_order_relaxed);
}

void on_tex_up_observed(long long dt_qpc) noexcept {
    record_tex_up_dt(dt_qpc);
}

void WINAPI on_tex_up(void* streamer, void* item) {
    const long long t0 = qpc_now();
    g_orig_tex_up(streamer, item);
    record_tex_up_dt(qpc_now() - t0);
}

std::size_t append_hist_line(char* buf, std::size_t cap, const char* tag,
                             const Histogram& h) noexcept {
    const HistSummary s = h.summarize();
    const int n = std::snprintf(
        buf, cap,
        "[%s] n=%llu avg_ms=%.2f p50_ms=%.2f p95_ms=%.2f p99_ms=%.2f max_ms=%.2f "
        "low1_fps=%.1f low01_fps=%.1f gt33=%llu gt50=%llu gt100=%llu\n",
        tag,
        static_cast<unsigned long long>(s.count),
        s.avg_ms,
        static_cast<double>(s.p50_us) / 1000.0,
        static_cast<double>(s.p95_us) / 1000.0,
        static_cast<double>(s.p99_us) / 1000.0,
        static_cast<double>(s.max_us) / 1000.0,
        s.low1_fps,
        s.low01_fps,
        static_cast<unsigned long long>(s.gt33),
        static_cast<unsigned long long>(s.gt50),
        static_cast<unsigned long long>(s.gt100));
    return n > 0 ? std::min<std::size_t>(static_cast<std::size_t>(n), cap - 1u) : 0u;
}

}  // namespace

long long qpc_now() noexcept {
    LARGE_INTEGER v{};
    QueryPerformanceCounter(&v);
    return v.QuadPart;
}

bool trace_requested() noexcept {
    return env_is_one("V3PERF_FRAME_TRACE");
}

bool enabled() noexcept {
    return g_enabled.load(std::memory_order_relaxed);
}

bool prepare(unsigned char* base, std::uint64_t mode) noexcept {
    g_lock_hook_skipped.store(false, std::memory_order_release);
    if (!base || !trace_requested()) return true;
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    g_hz = f.QuadPart;
    if (g_hz <= 0) return true;

    std::uint32_t mask = 0u;
    // Skip 0x36af840 when wall_profile/timing owns it, when V3PERF_SKIP_ACCESS_HOOKS=1,
    // or when v3_hook_query reports the slot is already claimed by another manager.
    if (!(mode & (feature::wall_profile | feature::timing))) {
        V3MF_HookInfo info{};
        info.struct_size = sizeof(info);
        if (env_is_one("V3PERF_SKIP_ACCESS_HOOKS")) {
            g_lock_hook_skipped.store(true, std::memory_order_release);
            v3::diag::mirror_to_host_log(v3::diag::kHostLogWarn, "frame_telemetry",
                                         "access_hook_skipped", 0, "rva=0x36af840 cause=env_skip");
        } else if (v3_hook_query(base + kRvaLockWait, &info) == V3MF_OK) {
            g_lock_hook_skipped.store(true, std::memory_order_release);
            v3::diag::mirror_to_host_log(v3::diag::kHostLogWarn, "frame_telemetry",
                                         "access_hook_skipped", 0, "rva=0x36af840 cause=already_claimed");
        } else if (match_sig(base, kRvaLockWait, "48895c2408574883ec30c60100488d057460db0148894108")) {
            const MH_STATUS st = MH_CreateHook(base + kRvaLockWait, reinterpret_cast<void*>(&on_lock_wait),
                                               reinterpret_cast<void**>(&g_orig_lock_wait));
            if (st == MH_OK) {
                mask |= (1u << 0);
            } else if (st == MH_ERROR_ALREADY_CREATED) {
                g_lock_hook_skipped.store(true, std::memory_order_release);
                v3::diag::mirror_to_host_log(v3::diag::kHostLogWarn, "frame_telemetry",
                                             "access_hook_skipped", 0, "rva=0x36af840 cause=already_created");
            }
        }
    }
    // Use 32B unique signature for 0x28b88d0 (its bare 24B prologue matches 802 functions).
    // Skip when opt_probe owns 0x28b88d0 (no double-hooking).
    if (!(mode & feature::opt_probe) &&
        match_sig_n(base, kRvaMapVis,
                    "48895c240848896c2410488974241848897c242041564883ec50488be9c74424", 32u) &&
        MH_CreateHook(base + kRvaMapVis, reinterpret_cast<void*>(&on_map_vis),
                      reinterpret_cast<void**>(&g_orig_map_vis)) == MH_OK) {
        mask |= (1u << 1);
    }
    if (match_sig(base, kRvaCityGfx, "48894c2408555356574154415541564157488dac24b8cbff") &&
        MH_CreateHook(base + kRvaCityGfx, reinterpret_cast<void*>(&on_city_gfx),
                      reinterpret_cast<void**>(&g_orig_city_gfx)) == MH_OK) {
        mask |= (1u << 2);
    }
    if (match_sig(base, kRvaTexEnq, "4889542410555641564883ec6033f64c8bf18b89e4010000") &&
        MH_CreateHook(base + kRvaTexEnq, reinterpret_cast<void*>(&on_tex_enq),
                      reinterpret_cast<void**>(&g_orig_tex_enq)) == MH_OK) {
        mask |= (1u << 3);
    }
    if (v3::tex_upload_pace::is_hooked()) {
        // Reuse tex_upload_pace's hook on 0x3c89120 instead of double-hooking.
        v3::tex_upload_pace::set_observer(&on_tex_up_observed);
        mask |= (1u << 4);
    } else if (match_sig(base, kRvaTexUp, "48895c24085556574883ec20488bf2488be94c8b42084983") &&
               MH_CreateHook(base + kRvaTexUp, reinterpret_cast<void*>(&on_tex_up),
                             reinterpret_cast<void**>(&g_orig_tex_up)) == MH_OK) {
        mask |= (1u << 4);
    }
    // Skip 0x28afb20 when opt_probe or timing owns it (no double-hooking).
    // 32B unique signature verified on 1.15.3 (cnt_in_text=1); ABI is (void* self, float dt).
    if (!(mode & (feature::opt_probe | feature::timing)) &&
        match_sig_n(base, kRvaMapMove,
                    "48895c241048896c2418565741564883ec40c5f829742430c5f828f1488bf94c", 32u) &&
        MH_CreateHook(base + kRvaMapMove, reinterpret_cast<void*>(&on_map_move),
                      reinterpret_cast<void**>(&g_orig_map_move)) == MH_OK) {
        mask |= (1u << 5);
    }

    g_hooks_mask.store(mask, std::memory_order_release);
    g_enabled.store(true, std::memory_order_release);
    return true;
}

void on_graphics_enter(long long t0_qpc) noexcept {
    if (!enabled()) return;
    g_frame_lock_us.store(0u, std::memory_order_relaxed);
    g_frame_map430_us.store(0u, std::memory_order_relaxed);
    g_frame_map_vis_us.store(0u, std::memory_order_relaxed);
    g_frame_naval_us.store(0u, std::memory_order_relaxed);
    g_frame_city_gfx_us.store(0u, std::memory_order_relaxed);
    g_frame_map_move_us.store(0u, std::memory_order_relaxed);
    g_last_gfx_enter_qpc.store(t0_qpc, std::memory_order_relaxed);
    g_gfx_tid.store(GetCurrentThreadId(), std::memory_order_relaxed);
}

void on_graphics_exit(long long t1_qpc, long long hz) noexcept {
    if (!enabled() || hz <= 0) return;
    g_gfx_tid.store(0u, std::memory_order_relaxed);

    const long long t0 = g_last_gfx_enter_qpc.load(std::memory_order_relaxed);
    const std::uint64_t gfx_us = qpc_to_us(t1_qpc - t0, hz);
    const std::uint64_t lock_us = g_frame_lock_us.load(std::memory_order_relaxed);
    const std::uint64_t pure_us = gfx_us > lock_us ? (gfx_us - lock_us) : 0u;
    g_h_gfx_total.record(gfx_us);
    g_h_lock_wait.record(lock_us);
    g_h_pure_render.record(pure_us);

    const long long prev_done = g_last_gfx_exit_qpc.exchange(t1_qpc, std::memory_order_relaxed);
    std::uint64_t dt_us = 0u;
    if (prev_done > 0 && t1_qpc > prev_done) {
        dt_us = qpc_to_us(t1_qpc - prev_done, hz);
        if (dt_us <= 5000000ULL) {
            g_h_frame_dt.record(dt_us);
        }
    }

    const long long cmd_t0 = g_pending_cmd_qpc.exchange(0, std::memory_order_relaxed);
    if (cmd_t0 > 0 && t1_qpc >= cmd_t0) {
        const std::uint64_t cmd_us = qpc_to_us(t1_qpc - cmd_t0, hz);
        if (cmd_us <= 10000000ULL) {
            g_h_cmd_lat.record(cmd_us);
        }
    }

    FrameSnap snap{};
    snap.dt_us = sat_u32(dt_us);
    snap.gfx_us = sat_u32(gfx_us);
    snap.lock_us = sat_u32(lock_us);
    snap.map430_us = sat_u32(g_frame_map430_us.load(std::memory_order_relaxed));
    snap.map_vis_us = sat_u32(g_frame_map_vis_us.load(std::memory_order_relaxed));
    snap.naval_us = sat_u32(g_frame_naval_us.load(std::memory_order_relaxed));
    snap.city_gfx_us = sat_u32(g_frame_city_gfx_us.load(std::memory_order_relaxed));
    snap.tex_enq_us = sat_u32(g_frame_tex_enq_us.exchange(0u, std::memory_order_relaxed));
    snap.tex_up_us = sat_u32(g_tex_up_delta_us.exchange(0u, std::memory_order_relaxed));
    snap.tex_up_cnt = g_tex_up_delta_cnt.exchange(0u, std::memory_order_relaxed);
    snap.map_move_us = sat_u32(g_frame_map_move_us.load(std::memory_order_relaxed));

    if (!g_zoom_lock.test_and_set(std::memory_order_acquire)) {
        g_pre_ring[g_pre_pos] = snap;
        g_pre_pos = (g_pre_pos + 1u) % kPreRingSize;
        if (g_pre_count < kPreRingSize) ++g_pre_count;
        for (std::size_t i = 0u; i < 4u; ++i) {
            if (g_post_rem[i] > 0) {
                merge_peak(g_crossings[i], snap);
                --g_post_rem[i];
            }
        }
        g_zoom_lock.clear(std::memory_order_release);
    }
}

void on_command(unsigned id, int nested, long long t0_qpc) noexcept {
    if (!enabled() || nested || t0_qpc <= 0) return;
    // Ignore periodic tick/heartbeat commands (0x308a, 0x5b22).
    if (id == 0x308au || id == 0x5b22u) return;
    long long expected = 0;
    if (g_pending_cmd_qpc.compare_exchange_strong(
            expected, t0_qpc, std::memory_order_relaxed, std::memory_order_relaxed)) {
        g_pending_cmd_id.store(id, std::memory_order_relaxed);
    }
}

void on_cam_height(float cam_h, float cut300, float cut600) noexcept {
    if (!enabled()) return;
    if (g_zoom_lock.test_and_set(std::memory_order_acquire)) return;
    const unsigned cross = detect_threshold_crossing(g_has_prev_cam, g_prev_cam_h, cam_h, cut300, cut600);
    g_has_prev_cam = true;
    g_prev_cam_h = cam_h;
    if (cross != 0u) {
        for (std::size_t idx = 0u; idx < 4u; ++idx) {
            if ((cross & (1u << idx)) == 0u) continue;
            ++g_crossings[idx].crossings;
            g_post_rem[idx] = 15;
            // Fold up to 15 preceding frames into the crossing peak window.
            for (std::size_t k = 0u; k < g_pre_count && k < 15u; ++k) {
                const std::size_t pos = (g_pre_pos + kPreRingSize - 1u - k) % kPreRingSize;
                merge_peak(g_crossings[idx], g_pre_ring[pos]);
            }
        }
    }
    g_zoom_lock.clear(std::memory_order_release);
}

void on_map430_done(long long dt_qpc, long long hz) noexcept {
    if (!enabled() || dt_qpc < 0 || hz <= 0) return;
    const std::uint64_t us = qpc_to_us(dt_qpc, hz);
    g_map430_calls.fetch_add(1u, std::memory_order_relaxed);
    update_max(g_map430_max_us, us);
    if (in_gfx_this_thread()) {
        g_frame_map430_us.fetch_add(us, std::memory_order_relaxed);
    }
}

void on_naval_side_done(long long dt_qpc, long long hz) noexcept {
    if (!enabled() || dt_qpc < 0 || hz <= 0) return;
    const std::uint64_t us = qpc_to_us(dt_qpc, hz);
    g_naval_calls.fetch_add(1u, std::memory_order_relaxed);
    update_max(g_naval_max_us, us);
    if (in_gfx_this_thread()) {
        g_frame_naval_us.fetch_add(us, std::memory_order_relaxed);
    }
}

void on_sel_clear_rva(std::uintptr_t rva) noexcept {
    if (!enabled()) return;
    g_sel_clear.record(rva);
}

std::size_t format_summary(char* buf, std::size_t cap,
                           unsigned long long mc_hits,
                           unsigned long long mc_misses,
                           unsigned long long mc_inv) noexcept {
    if (!buf || cap == 0u || !enabled()) return 0u;
    std::size_t n = 0u;
    const int hdr = std::snprintf(
        buf + n, cap - n,
        "[frame_trace] hooks=0x%x lock_hook_skipped=%u map430=%llu(max=%.2fms) map_vis=%llu(max=%.2fms) "
        "naval=%llu(max=%.2fms) city_gfx=%llu(max=%.2fms) map_move=%llu(max=%.2fms) "
        "tex_enq=%llu(max=%.2fms) tex_up=%llu(max=%.2fms)\n",
        g_hooks_mask.load(std::memory_order_relaxed),
        g_lock_hook_skipped.load(std::memory_order_relaxed) ? 1u : 0u,
        static_cast<unsigned long long>(g_map430_calls.load(std::memory_order_relaxed)),
        static_cast<double>(g_map430_max_us.load(std::memory_order_relaxed)) / 1000.0,
        static_cast<unsigned long long>(g_map_vis_calls.load(std::memory_order_relaxed)),
        static_cast<double>(g_map_vis_max_us.load(std::memory_order_relaxed)) / 1000.0,
        static_cast<unsigned long long>(g_naval_calls.load(std::memory_order_relaxed)),
        static_cast<double>(g_naval_max_us.load(std::memory_order_relaxed)) / 1000.0,
        static_cast<unsigned long long>(g_city_gfx_calls.load(std::memory_order_relaxed)),
        static_cast<double>(g_city_gfx_max_us.load(std::memory_order_relaxed)) / 1000.0,
        static_cast<unsigned long long>(g_map_move_calls.load(std::memory_order_relaxed)),
        static_cast<double>(g_map_move_max_us.load(std::memory_order_relaxed)) / 1000.0,
        static_cast<unsigned long long>(g_tex_enq_calls.load(std::memory_order_relaxed)),
        static_cast<double>(g_tex_enq_max_us.load(std::memory_order_relaxed)) / 1000.0,
        static_cast<unsigned long long>(g_tex_up_calls.load(std::memory_order_relaxed)),
        static_cast<double>(g_tex_up_max_us.load(std::memory_order_relaxed)) / 1000.0);
    if (hdr > 0) n += std::min<std::size_t>(static_cast<std::size_t>(hdr), cap - n - 1u);

    if (n + 1u < cap) n += append_hist_line(buf + n, cap - n, "frame_dt", g_h_frame_dt);
    if (n + 1u < cap) n += append_hist_line(buf + n, cap - n, "frame_gfx", g_h_gfx_total);
    if (n + 1u < cap) n += append_hist_line(buf + n, cap - n, "frame_lock_wait", g_h_lock_wait);
    if (n + 1u < cap) n += append_hist_line(buf + n, cap - n, "frame_pure_render", g_h_pure_render);
    if (n + 1u < cap) n += append_hist_line(buf + n, cap - n, "frame_cmd_lat", g_h_cmd_lat);
    if (n + 1u < cap) n += append_hist_line(buf + n, cap - n, "frame_map_move", g_h_map_move);

    static constexpr const char* kNames[4] = {"in300", "out300", "in600", "out600"};
    std::array<CrossingStats, 4> csnap{};
    bool got_zoom = false;
    if (!g_zoom_lock.test_and_set(std::memory_order_acquire)) {
        csnap = g_crossings;
        g_zoom_lock.clear(std::memory_order_release);
        got_zoom = true;
    }
    if (got_zoom) {
        for (std::size_t i = 0u; i < 4u && n + 1u < cap; ++i) {
            const CrossingStats& c = csnap[i];
            if (c.crossings == 0u) continue;
            const int w = std::snprintf(
                buf + n, cap - n,
                "[frame_zoom_%s] n=%llu pk_dt=%.2f pk_map430=%.2f pk_map_vis=%.2f "
                "pk_naval=%.2f pk_city=%.2f pk_map_move=%.2f pk_tex_enq=%.2f pk_tex_up=%.2f(cnt=%u)\n",
                kNames[i],
                static_cast<unsigned long long>(c.crossings),
                static_cast<double>(c.peak_dt_us) / 1000.0,
                static_cast<double>(c.peak_map430_us) / 1000.0,
                static_cast<double>(c.peak_map_vis_us) / 1000.0,
                static_cast<double>(c.peak_naval_us) / 1000.0,
                static_cast<double>(c.peak_city_gfx_us) / 1000.0,
                static_cast<double>(c.peak_map_move_us) / 1000.0,
                static_cast<double>(c.peak_tex_enq_us) / 1000.0,
                static_cast<double>(c.peak_tex_up_us) / 1000.0,
                c.peak_tex_up_cnt);
            if (w > 0) n += std::min<std::size_t>(static_cast<std::size_t>(w), cap - n - 1u);
        }
    }

    if (n + 1u < cap) {
        std::array<SelClearTable::Slot, kSelClearSlots> top{};
        std::uint64_t other = 0u;
        const std::size_t cnt = g_sel_clear.top_sorted(top, other);
        int w = std::snprintf(
            buf + n, cap - n,
            "[frame_military] mc_hits=%llu mc_misses=%llu mc_inv=%llu sel_other=%llu top=",
            mc_hits, mc_misses, mc_inv, static_cast<unsigned long long>(other));
        if (w > 0) n += std::min<std::size_t>(static_cast<std::size_t>(w), cap - n - 1u);
        const std::size_t limit = std::min<std::size_t>(cnt, 8u);
        for (std::size_t i = 0u; i < limit && n + 1u < cap; ++i) {
            w = std::snprintf(buf + n, cap - n, "%s0x%llx:%llu",
                              i == 0u ? "" : ",",
                              static_cast<unsigned long long>(top[i].rva),
                              static_cast<unsigned long long>(top[i].count));
            if (w > 0) n += std::min<std::size_t>(static_cast<std::size_t>(w), cap - n - 1u);
        }
        if (n + 1u < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
    }
    return n;
}

}  // namespace v3::frame_telemetry

#endif  // V3_PROFILE
