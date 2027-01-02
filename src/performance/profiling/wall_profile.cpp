#ifdef V3_PROFILE
// Diagnostic build only (-DV3_PROFILE).
// Fixed-capacity atomic/TLS wall-clock breakdown across graphics, world-lock wait,
// between-tick gaps, per-task active/yield/parallel time, and optional Wave-2 inner stages.
// Zero heap allocations and zero locks inside hooks; atomic write via .tmp + MoveFileExW.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <tuple>
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"
#include "../economy/queue_eval_fast.hpp"
#include "../diag/mp_gui_diag.hpp"
#include "../diag/seed_trace.hpp"
#include "../ai/updateai_commit_probe.hpp"
#include "../../shared/diag_log.hpp"
#include "../../framework/src/hook_registry.h"
#include "wall_profile.hpp"
#include "timing_hooks.hpp"
#include "schedule_trace.hpp"

namespace v3::wall_profile {

std::atomic<bool> active{false};
bool score_profile = false;

namespace {
using Byte = unsigned char;
using P = void*;

constexpr size_t kBuckets = 2; // 0 = all, 1 = [win_start, win_end)
// A single 1.15.3 replay registered 267 task keys across both windows.
constexpr size_t kMaxTasks = 512;
constexpr size_t kTaskMask = kMaxTasks - 1;
static_assert(kMaxTasks != 0 && (kMaxTasks & kTaskMask) == 0);
constexpr size_t kMaxGapBuckets = 32;
constexpr size_t kGapMask = kMaxGapBuckets - 1;
constexpr size_t kMaxCountries = 512;
constexpr size_t kCountryMask = kMaxCountries - 1;
constexpr size_t kMaxTypes = 256;
constexpr size_t kTypeMask = kMaxTypes - 1;
constexpr size_t kMaxAiActions = 64;
constexpr size_t kMaxCmdIds = 128;
constexpr size_t kCmdMask = kMaxCmdIds - 1;
constexpr size_t kMaxFirstCmds = 64;
constexpr size_t kMaxYieldDepth = 16;

constexpr size_t kYieldSiteCount = 15;
constexpr uintptr_t kYieldSites[kYieldSiteCount - 1] = {
    0x8eec4d, 0x9bbf18, 0xbce74e, 0xde16f1, 0xe6c7d2, 0xfc68a7,
    0x147be4a, 0x148027d, 0x14871aa, 0x14ea423, 0x165c77d,
    0x1480167, 0x1480316, 0x1480311
};

constexpr size_t kDtorSiteCount = 11;
constexpr uintptr_t kDtorSites[kDtorSiteCount - 1] = {
    0x8eec5a, 0x9bbf22, 0xbce753, 0xde16fd, 0x147be54,
    0x1480289, 0x14802f8, 0x148058c, 0x14871b6, 0x165c787
};

enum StageId {
    ST_GFX_TOTAL = 0,
    ST_GFX_PRE_LOCK,
    ST_LOCK_WAIT,
    ST_LOCK_HELD,
    ST_LOCK_HELD_OTHER,
    ST_LOCK_UNLOCK,
    ST_POST_UNLOCK,
    ST_UPDATE_UI,
    ST_UI_EXCL,
    ST_MAP_TOTAL,
    ST_MAP_EXCL,
    ST_MAP_IN_UI,
    ST_MAP_IN_POST_UNLOCK,
    ST_MAP_OUT_UI,
    ST_CITIES,
    ST_MARKERS,
    // UpdateUI (0x239d620) 11 callees (always active when wall_profile enabled)
    ST_UI_38CFE00,
    ST_UI_24E0A20,
    ST_UI_393B970,
    ST_UI_0B5D610,
    ST_UI_23129F0,
    ST_UI_0F90BC0,
    ST_UI_2392A10,
    ST_UI_2395040,
    ST_UI_22CA860,
    ST_UI_2946E80,
    ST_UI_2313820,
    ST_EXEC_TOTAL,
    ST_EXEC_EXCL,
    ST_TASK_SUM,
    ST_GAP_TOTAL,
    ST_GAP_EXEC_TO_POLL,
    ST_GAP_POLL_TO_EXEC,
    ST_GAP_UNSPLIT,
    // Inner Wave-2 hooks (only when hook_inner_stages == true)
    ST_I_1575070,
    ST_I_14EE2B0,
    ST_I_15997F0,
    ST_I_167FCA0,
    ST_I_166B2D0,
    ST_I_164D390,
    ST_I_DA5A40,
    ST_I_DA5940,
    ST_I_0E5D210,
    ST_I_1710F40,
    ST_I_1619480,
    ST_I_43FD790,
    // Track A/B Wave-2 sub-probes
    ST_I_08E3930,
    ST_I_166D420,
    ST_I_1681E50,
    ST_I_16676E0,
    ST_I_16677D0,
    ST_I_0DA4650,
    ST_I_0DA48F0,
    ST_I_0DD0FA0,
    // Track C CNPM sub-probes
    ST_I_0E5EDD0,
    ST_I_0E5CDE0,
    ST_I_0E66510,
    // Track C AI Action 39/19/20 sub-probes
    ST_I_1022780,
    ST_I_150A790,
    ST_I_1516D30,
    ST_I_164AA90,
    ST_I_164BDA0,
    ST_I_164C490,
    ST_I_15FD5B0,
    ST_I_15FE750,
    ST_I_165A110,
    ST_I_16284C0,
    ST_I_15F4990,
    ST_I_15F55F0,
    ST_I_15F6550,
    ST_I_15F9BF0,
    ST_I_15F8460,
    // Wave-4 sub-probes (always active when wall_profile enabled; skips colliding active hooks)
    ST_W4_0CB41D0,
    ST_W4_0BCD5D0,
    ST_W4_0BCE210,
    ST_W4_0CB4310,
    ST_W4_0CB4C00,
    ST_W4_0CC14C0,
    ST_W4_155DA50,
    ST_W4_1535440,
    ST_W4_15422B0,
    ST_W4_08C6E80,
    ST_W4_0927DD0,
    ST_W4_0A3F5D0,
    ST_W4_359CE10,
    ST_W4_14F2F40,
    ST_W4_1599470,
    ST_W4_1599C60,
    ST_W4_1599FE0,
    ST_W4_15D40F0,
    ST_W4_0DD7890,
    ST_W4_0DFF3B0,
    ST_W4_0E8DF50,
    // Wave-5 sub-probes: INV-PROBE (8) + POP-PROBE (11 + 3 caller splits) + PT-PROBE (14)
    ST_W5_0926450,
    ST_W5_0918D90,
    ST_W5_0918940,
    ST_W5_0918E00,
    ST_W5_0919010,
    ST_W5_09190E0,
    ST_W5_0DD0610,
    ST_W5_0F986C0,
    ST_W5_0DCDF90,
    ST_W5_0DCDF90_MIG,
    ST_W5_0DCDF90_EMP,
    ST_W5_0DCDF90_MSP,
    ST_W5_0E8FFE0,
    ST_W5_0B614C0,
    ST_W5_0BD1DC0,
    ST_W5_0E87190,
    ST_W5_0E869C0,
    ST_W5_0E891E0,
    ST_W5_0E8E400,
    ST_W5_0DBD4B0,
    ST_W5_0E00390,
    ST_W5_0E968B0,
    ST_W5_15AEF40,
    ST_W5_1567710,
    ST_W5_1592150,
    ST_W5_1464DB0,
    ST_W5_1567590,
    ST_W5_1046FB0,
    ST_W5_1052610,
    ST_W5_0DCF490,
    ST_W5_094DC80,
    ST_W5_0DE5AF0,
    ST_W5_102AF20,
    ST_W5_08E8F00,
    ST_W5_0B09EA0,
    ST_W5_16603A0,
    // Wave-6 W7-QUEUE-2 recon sub-probes (5 hooks, 0 collision with queue_eval_fast)
    ST_W6_0918F80,
    ST_W6_08C60A0,
    ST_W6_09649B0,
    ST_W6_0990FE0,
    ST_W6_08F72B0,
    ST_W8_LOOP_SELF,
    ST_W8_EVAL_SELF,
    ST_W8_SCORE_QUEUE,
    ST_W8_SCORE_INVESTOR,
    ST_W8_OTHER_QUEUE,
    ST_W8_OTHER_INVESTOR,
    ST_W8_DOMESTIC,
    ST_W8_FOREIGN,
    ST_W8_KIND0,
    ST_W8_KIND1,
    ST_W8_KIND2,
    ST_W8_MODE2,
    ST_W8_CHECK,
    ST_W8_REPEAT,
    ST_W8_CHANGED,
    ST_W8_ESTIMATE,
    ST_W8_ESTIMATE_EMPTY,
    ST_W8_MARKET_INIT,
    ST_W8_MARKET_DIRECT,
    ST_W8_NEED_DELTA,
    ST_COUNT
};

const char* const kStageNames[ST_COUNT] = {
    "gfx_total_23dc8b0",
    "gfx_pre_lock",
    "lock_wait_36af840",
    "lock_held",
    "lock_held_other",
    "lock_unlock_36af950",
    "post_unlock",
    "update_ui_239d620",
    "ui_excl",
    "map_282a600",
    "map_excl",
    "map_in_ui",
    "map_in_post_unlock",
    "map_out_ui",
    "cities_293f1b0",
    "markers_2522b70",
    "ui_38cfe00_gui_ctx",
    "ui_24e0a20_outliner",
    "ui_393b970",
    "ui_0b5d610_coas",
    "ui_23129f0",
    "ui_0f90bc0",
    "ui_2392a10_hud",
    "ui_2395040_float",
    "ui_22ca860",
    "ui_2946e80",
    "ui_2313820",
    "exec_total_0cb3dd0",
    "exec_excl",
    "task_sum_1480100",
    "gap_total",
    "gap_exec_to_poll",
    "gap_poll_to_exec",
    "gap_unsplit",
    "inner_1575070",
    "inner_14ee2b0",
    "inner_15997f0",
    "inner_167fca0",
    "inner_166b2d0",
    "inner_164d390",
    "inner_da5a40",
    "inner_da5940",
    "inner_0e5d210",
    "inner_1710f40",
    "inner_1619480",
    "inner_43fd790",
    "inner_08e3930",
    "inner_166d420",
    "inner_1681e50",
    "inner_16676e0",
    "inner_16677d0",
    "inner_0da4650",
    "inner_0da48f0",
    "inner_0dd0fa0",
    "inner_0e5edd0_cnpm_eval",
    "inner_0e5cde0_cnpm_create",
    "inner_0e66510_cnpm_onformed",
    "inner_1022780_a39_astar",
    "inner_150a790_a39",
    "inner_1516d30_a39",
    "inner_164aa90_a39",
    "inner_164bda0_a39",
    "inner_164c490_a39",
    "inner_15fd5b0_a39",
    "inner_15fe750_a39_peace",
    "inner_165a110_a39",
    "inner_16284c0_a19",
    "inner_15f4990_a19",
    "inner_15f55f0_a19",
    "inner_15f6550_a19",
    "inner_15f9bf0_a20",
    "inner_15f8460_a20",
    "w4_0cb41d0_evtick",
    "w4_0bcd5d0_pulses",
    "w4_0bce210_aiopt",
    "w4_0cb4310_synctick",
    "w4_0cb4c00_autosave",
    "w4_0cc14c0_a39_path",
    "w4_155da50_a39",
    "w4_1535440_a39",
    "w4_15422b0_a39",
    "w4_08c6e80_inv",
    "w4_0927dd0_inv",
    "w4_0a3f5d0_inv",
    "w4_359ce10_onact",
    "w4_14f2f40_mig",
    "w4_1599470_mig",
    "w4_1599c60_mig",
    "w4_1599fe0_mig",
    "w4_15d40f0_mig",
    "w4_0dd7890_emp",
    "w4_0dff3b0_emp",
    "w4_0e8df50_msp",
    "w5_0926450_inv",
    "w5_0918d90_inv",
    "w5_0918940_inv",
    "w5_0918e00_inv",
    "w5_0919010_inv",
    "w5_09190e0_inv",
    "w5_0dd0610_inv",
    "w5_0f986c0_inv",
    "w5_0dcdf90_pop",
    "w5_0dcdf90_mig",
    "w5_0dcdf90_emp",
    "w5_0dcdf90_msp",
    "w5_0e8ffe0_pop",
    "w5_0b614c0_pop",
    "w5_0bd1dc0_pop",
    "w5_0e87190_pop",
    "w5_0e869c0_pop",
    "w5_0e891e0_pop",
    "w5_0e8e400_pop",
    "w5_0dbd4b0_pop",
    "w5_0e00390_pop",
    "w5_0e968b0_pop",
    "w5_15aef40_pt",
    "w5_1567710_pt",
    "w5_1592150_pt",
    "w5_1464db0_pt",
    "w5_1567590_pt",
    "w5_1046fb0_pt",
    "w5_1052610_pt",
    "w5_0dcf490_pt",
    "w5_094dc80_pt",
    "w5_0de5af0_pt",
    "w5_102af20_pt",
    "w5_08e8f00_pt",
    "w5_0b09ea0_pt",
    "w5_16603a0_pt",
    "w6_0918f80_inv",
    "w6_08c60a0_inv",
    "w6_09649b0_inv",
    "w6_0990fe0_inv",
    "w6_08f72b0_inv",
    "w8_166b2d0_self",
    "w8_164d390_self",
    "w8_score_08c60a0_self",
    "w8_score_09649b0_self",
    "w8_other_08c60a0_self",
    "w8_other_09649b0_self",
    "w8_loop_domestic_self",
    "w8_loop_foreign_self",
    "w8_eval_kind0_self",
    "w8_eval_kind1_self",
    "w8_eval_kind2_self",
    "w8_167fca0_mode2",
    "w8_domestic_1664580",
    "w8_domestic_1664580_repeat",
    "w8_domestic_1664580_changed",
    "w8_kind1_0c86710",
    "w8_kind1_0c86710_empty",
    "w8_kind1_0c86710_0c8d1d0",
    "w8_kind1_0c8d1d0_direct",
    "w8_kind1_0c86710_1043ce0"
};

struct Agg {
    std::atomic<unsigned long long> calls{};
    std::atomic<unsigned long long> ticks{};
    std::atomic<unsigned long long> max_ticks{};
};

struct TaskBucket {
    std::atomic<unsigned long long> calls{};
    std::atomic<unsigned long long> total_ticks{};
    std::atomic<unsigned long long> yield_ticks{};
    std::atomic<unsigned long long> parallel_ticks{};
    std::atomic<unsigned long long> dtor_wait_ticks{};
    std::atomic<unsigned long long> max_ticks{};
};

struct TaskEntry {
    std::atomic<uintptr_t> key{}; // 0 = empty, else task key RVA
    TaskBucket b[kBuckets]{};
};

struct GapBucketData {
    std::atomic<unsigned long long> count{};
    std::atomic<unsigned long long> gap_ticks{};
    std::atomic<unsigned long long> exec_to_poll_ticks{};
    std::atomic<unsigned long long> poll_to_exec_ticks{};
    std::atomic<unsigned long long> unsplit_ticks{};
    std::atomic<unsigned long long> max_gap_ticks{};
};

struct GapEntry {
    std::atomic<uintptr_t> key{}; // 0 = empty, 1 = no_prev_task, else task key RVA + 2
    GapBucketData b[kBuckets]{};
};

struct YieldBucket {
    std::atomic<unsigned long long> disabled{};
    std::atomic<unsigned long long> enabled{};
    std::atomic<unsigned long long> released{};
    std::atomic<unsigned long long> dtor_calls{};
    std::atomic<unsigned long long> span_ticks{};
    std::atomic<unsigned long long> dtor_wait_ticks{};
    std::atomic<unsigned long long> max_span_ticks{};
};

struct KeyEntry {
    std::atomic<uintptr_t> key{}; // 0 = empty
    Agg b[kBuckets]{};
};

struct CmdBucket {
    std::atomic<unsigned long long> top_calls{};
    std::atomic<unsigned long long> nested_calls{};
    std::atomic<unsigned long long> top_ticks{};
    std::atomic<unsigned long long> nested_ticks{};
    std::atomic<unsigned long long> max_top_ticks{};
};

struct CmdEntry {
    std::atomic<uintptr_t> key{}; // 0 = empty, else cmd_id + 1
    CmdBucket b[kBuckets]{};
};

struct FirstCmdEntry {
    std::atomic<uint8_t> ready{};
    uint8_t first_start_pending = 0;
    unsigned id = 0;
    int nested = 0;
    int32_t tick_date = 0;
    unsigned long long ticks_seen_snap = 0;
    unsigned long long dt_ticks = 0;
    long long t0_qpc = 0;
};

Byte* image = nullptr;
long long qpf = 0;
long long prepare_qpc = 0;
bool inner_hooked = false;
bool inner_skip_167fca0 = false;
bool ui_skip_38cfe00 = false;
bool w4_skip_0cc14c0 = false;
bool w5_skip_0918e00 = false;
bool w6_skip_qev2 = false;
bool lock_hook_skipped = false;
unsigned long long win_start = 0;
unsigned long long win_end = 999999;

Agg stage_stats[kBuckets][ST_COUNT]{};
TaskEntry task_table[kMaxTasks]{};
std::atomic<unsigned long long> task_overflow{};
GapEntry gap_table[kMaxGapBuckets]{};
std::atomic<unsigned long long> gap_overflow{};
YieldBucket yield_stats[kBuckets][kYieldSiteCount]{};
Agg dtor_ret_stats[kBuckets][kDtorSiteCount]{};
KeyEntry cnpm_countries[kMaxCountries]{};
std::atomic<unsigned long long> cnpm_country_overflow{};
KeyEntry cnpm_types[kMaxTypes]{};
std::atomic<unsigned long long> cnpm_type_overflow{};
Agg ai_action_stats[kBuckets][kMaxAiActions]{};
CmdEntry cmd_table[kMaxCmdIds]{};
std::atomic<unsigned long long> cmd_overflow{};
FirstCmdEntry first_nontick_cmds[kMaxFirstCmds]{};
std::atomic<unsigned> first_nontick_count{};

std::atomic<unsigned long long> ticks_seen{};
std::atomic<unsigned long long> ticks_in_win{};
std::atomic<long long> first_exec_qpc{};
std::atomic<long long> last_exec_qpc{};
std::atomic<long long> win_start_qpc{};
std::atomic<long long> win_end_qpc{};
std::atomic<long long> exec_end_qpc{};
std::atomic<long long> first_poll_after_exec_qpc{};
std::atomic<bool> in_exec_atomic{false};
std::atomic<uintptr_t> prev_last_task_key{};
struct PollEarlyStats {
    std::atomic<unsigned long long> total{};
    std::atomic<unsigned long long> queue_busy{};
    std::atomic<unsigned long long> pending_10a{};
    std::atomic<unsigned long long> pending_any{};
    std::atomic<unsigned long long> in_gfx{};
    std::atomic<unsigned long long> other{};
};

std::atomic<bool> in_gfx_atomic{false};
std::atomic<DWORD> gfx_thread_id{0};
std::atomic<unsigned long long> map_other_tid_calls[kBuckets]{};
PollEarlyStats poll_early[kBuckets]{};
std::atomic<unsigned long long> poll_adv_total[kBuckets]{};
std::atomic<unsigned long long> poll_adv_in_exec[kBuckets]{};

// Per-thread nesting state (zero heap allocations)
thread_local bool tls_in_gfx = false;
thread_local ScoreBatch tls_score{};
thread_local long long tls_gfx_start_qpc = 0;
thread_local bool tls_gfx_saw_lock_acq = false;
thread_local long long tls_gfx_lock_acq_qpc = 0;
thread_local long long tls_gfx_post_unlock_qpc = 0;
thread_local unsigned long long tls_gfx_ui_in_lock = 0;

thread_local int tls_ui_depth = 0;
thread_local unsigned long long tls_map_in_ui = 0;
thread_local unsigned long long tls_markers_in_ui = 0;

thread_local int tls_map_depth = 0;
thread_local unsigned long long tls_cities_in_map = 0;

thread_local bool tls_in_exec = false;
thread_local unsigned long long tls_tick_task_ticks = 0;
thread_local uintptr_t tls_tick_last_task_key = 0;

struct PendingYield {
    uintptr_t site = 0;
    long long t0 = 0;
};
thread_local PendingYield tls_pending_yield{};
thread_local bool tls_has_pending_yield = false;
thread_local PendingYield tls_yield_stack[kMaxYieldDepth]{};
thread_local size_t tls_yield_sp = 0;

thread_local bool tls_in_task = false;
thread_local int tls_task_par_depth = 0;
thread_local int tls_task_render_depth = 0;
thread_local long long tls_task_par_start = 0;
thread_local long long tls_task_yield_start = 0;
thread_local unsigned long long tls_task_nested_yield_in_par = 0;
thread_local unsigned long long tls_task_yield_ticks = 0;
thread_local unsigned long long tls_task_parallel_ticks = 0;
thread_local unsigned long long tls_task_dtor_wait_ticks = 0;

template<class T>
T load(const void* p) noexcept {
    T v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

long long qpc_now() noexcept {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart ? q.QuadPart : 1LL;
}

unsigned long long pos_dt(long long t0, long long t1) noexcept {
    return t1 > t0 ? static_cast<unsigned long long>(t1 - t0) : 0ULL;
}

void update_max(std::atomic<unsigned long long>& dst, unsigned long long val) noexcept {
    auto cur = dst.load(std::memory_order_relaxed);
    while (val > cur && !dst.compare_exchange_weak(cur, val, std::memory_order_relaxed)) {}
}

void add_agg(Agg& a, unsigned long long dt) noexcept {
    a.calls.fetch_add(1, std::memory_order_relaxed);
    a.ticks.fetch_add(dt, std::memory_order_relaxed);
    update_max(a.max_ticks, dt);
}

bool in_window_now() noexcept {
    const unsigned long long t = ticks_seen.load(std::memory_order_relaxed);
    return t > win_start && t <= win_end;
}

void record_stage(int id, unsigned long long dt, bool in_win) noexcept {
    add_agg(stage_stats[0][id], dt);
    if (in_win) add_agg(stage_stats[1][id], dt);
}

void record_stage(int id, unsigned long long dt) noexcept {
    record_stage(id, dt, in_window_now());
}

size_t hash_key(uintptr_t k) noexcept {
    uint64_t x = static_cast<uint64_t>(k);
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return static_cast<size_t>(x);
}

template<class Entry, size_t Mask>
Entry* lookup_or_claim(Entry* table, uintptr_t key,
                       std::atomic<unsigned long long>& overflow) noexcept {
    if (key == 0) return nullptr;
    const size_t start = hash_key(key) & Mask;
    for (size_t i = 0; i <= Mask; ++i) {
        Entry& e = table[(start + i) & Mask];
        uintptr_t cur = e.key.load(std::memory_order_acquire);
        if (cur == key) return &e;
        if (cur == 0) {
            uintptr_t expected = 0;
            if (e.key.compare_exchange_strong(expected, key, std::memory_order_acq_rel)) {
                return &e;
            }
            if (expected == key) return &e;
        }
    }
    overflow.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
}

size_t yield_site_idx(uintptr_t site) noexcept {
    for (size_t i = 0; i < kYieldSiteCount - 1; ++i) {
        if (kYieldSites[i] == site) return i;
    }
    return kYieldSiteCount - 1;
}

size_t dtor_site_idx(uintptr_t ret_rva) noexcept {
    for (size_t i = 0; i < kDtorSiteCount - 1; ++i) {
        if (kDtorSites[i] == ret_rva) return i;
    }
    return kDtorSiteCount - 1;
}

bool is_parallel_site(uintptr_t site) noexcept {
    return site == 0x1480316 || site == 0x1480311;
}

template<size_t N>
bool matches(const Byte* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

template<class T>
bool hook_fn(size_t rva, T wrapper, T& orig) {
    return MH_CreateHook(image + rva, reinterpret_cast<void*>(wrapper),
                         reinterpret_cast<void**>(&orig)) == MH_OK;
}

void parse_window_env() noexcept {
    wchar_t buf[64]{};
    const DWORD n = GetEnvironmentVariableW(L"V3PERF_WALL_WIN", buf,
                                            sizeof(buf) / sizeof(*buf));
    if (!n || n >= sizeof(buf) / sizeof(*buf)) return;
    const wchar_t* comma = std::wcschr(buf, L',');
    if (!comma || comma == buf || !comma[1]) return;
    wchar_t* end1 = nullptr;
    const unsigned long long a = std::wcstoull(buf, &end1, 10);
    if (end1 != comma) return;
    wchar_t* end2 = nullptr;
    const unsigned long long b = std::wcstoull(comma + 1, &end2, 10);
    if (!end2 || *end2 != L'\0' || b <= a) return;
    win_start = a;
    win_end = b;
}

// ---------------- Core hooks ----------------
using LockAcqFn = P (WINAPI*)(P, uint32_t, uint32_t, P);
using LockRelFn = void (WINAPI*)(P);
using OnePtrFn = void (WINAPI*)(P);
using CitiesFn = void (WINAPI*)(P, float);
using MarkersFn = void (WINAPI*)(P, P);
using TaskExecFn = void (WINAPI*)(P, const Byte*);
using YieldDtorFn = void (WINAPI*)(Byte*);

LockAcqFn orig_lock_acq = nullptr;
LockRelFn orig_lock_rel = nullptr;
OnePtrFn orig_update_ui = nullptr;
CitiesFn orig_cities = nullptr;
MarkersFn orig_markers = nullptr;
OnePtrFn orig_on_execute = nullptr;
TaskExecFn orig_task_exec = nullptr;
YieldDtorFn orig_yield_dtor = nullptr;

P WINAPI hook_lock_acq(P self, uint32_t a, uint32_t b, P c) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x23dc902) return orig_lock_acq(self, a, b, c);
    const long long t0 = qpc_now();
    if (tls_in_gfx && !tls_gfx_saw_lock_acq && tls_gfx_start_qpc > 0) {
        record_stage(ST_GFX_PRE_LOCK, pos_dt(tls_gfx_start_qpc, t0));
        tls_gfx_saw_lock_acq = true;
    }
    P res = orig_lock_acq(self, a, b, c);
    const long long t1 = qpc_now();
    const unsigned long long dt = pos_dt(t0, t1);
    record_stage(ST_LOCK_WAIT, dt);
    if (tls_in_gfx) {
        tls_gfx_lock_acq_qpc = t1;
        tls_gfx_ui_in_lock = 0;
    }
    return res;
}

void WINAPI hook_lock_rel(P self) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x23dc948) {
        orig_lock_rel(self);
        return;
    }
    const long long t0 = qpc_now();
    if (tls_in_gfx && tls_gfx_lock_acq_qpc > 0) {
        const unsigned long long held = pos_dt(tls_gfx_lock_acq_qpc, t0);
        const unsigned long long other =
            held > tls_gfx_ui_in_lock ? (held - tls_gfx_ui_in_lock) : 0ULL;
        const bool w = in_window_now();
        record_stage(ST_LOCK_HELD, held, w);
        record_stage(ST_LOCK_HELD_OTHER, other, w);
        tls_gfx_lock_acq_qpc = 0;
    }
    orig_lock_rel(self);
    const long long t1 = qpc_now();
    const unsigned long long dt = pos_dt(t0, t1);
    record_stage(ST_LOCK_UNLOCK, dt);
    if (tls_in_gfx) {
        tls_gfx_post_unlock_qpc = t1;
    }
}

void WINAPI hook_update_ui(P self) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x23dc937) {
        orig_update_ui(self);
        return;
    }
    const int prev_depth = tls_ui_depth++;
    if (prev_depth == 0) {
        tls_map_in_ui = 0;
        tls_markers_in_ui = 0;
    }
    const long long t0 = qpc_now();
    orig_update_ui(self);
    const long long t1 = qpc_now();
    tls_ui_depth = prev_depth;
    if (prev_depth == 0) {
        const unsigned long long total = pos_dt(t0, t1);
        const unsigned long long children = tls_map_in_ui + tls_markers_in_ui;
        const unsigned long long excl = total > children ? (total - children) : 0ULL;
        const bool w = in_window_now();
        record_stage(ST_UPDATE_UI, total, w);
        record_stage(ST_UI_EXCL, excl, w);
        if (tls_in_gfx && tls_gfx_lock_acq_qpc > 0) {
            tls_gfx_ui_in_lock += total;
        }
    }
}

void WINAPI hook_cities(P self, float delta) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x282ae7f) {
        orig_cities(self, delta);
        return;
    }
    const long long t0 = qpc_now();
    orig_cities(self, delta);
    const unsigned long long dt = pos_dt(t0, qpc_now());
    record_stage(ST_CITIES, dt);
    if (tls_map_depth > 0) tls_cities_in_map += dt;
}

void WINAPI hook_markers(P self, P ctx) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x239e8a4) {
        orig_markers(self, ctx);
        return;
    }
    const long long t0 = qpc_now();
    orig_markers(self, ctx);
    const unsigned long long dt = pos_dt(t0, qpc_now());
    record_stage(ST_MARKERS, dt);
    if (tls_ui_depth > 0) tls_markers_in_ui += dt;
}

void WINAPI hook_on_execute(P self) {
    const long long t_enter = qpc_now();
    const unsigned long long cur_tick = ticks_seen.fetch_add(1, std::memory_order_relaxed);
    const bool exec_in_win = (cur_tick >= win_start && cur_tick < win_end);
    const bool gap_in_win = (cur_tick > win_start && cur_tick <= win_end);

    long long zero = 0;
    first_exec_qpc.compare_exchange_strong(zero, t_enter, std::memory_order_relaxed);
    if (cur_tick == win_start) {
        long long z = 0;
        win_start_qpc.compare_exchange_strong(z, t_enter, std::memory_order_relaxed);
    } else if (cur_tick == win_end) {
        long long z = 0;
        win_end_qpc.compare_exchange_strong(z, t_enter, std::memory_order_relaxed);
    }
    if (exec_in_win) ticks_in_win.fetch_add(1, std::memory_order_relaxed);

    in_exec_atomic.store(true, std::memory_order_release);
    const long long le = exec_end_qpc.load(std::memory_order_acquire);
    const long long fp = first_poll_after_exec_qpc.load(std::memory_order_acquire);
    if (le > 0 && t_enter >= le) {
        const unsigned long long gap = static_cast<unsigned long long>(t_enter - le);
        record_stage(ST_GAP_TOTAL, gap, gap_in_win);
        unsigned long long e2p = 0, p2e = 0, unsplit = 0;
        if (fp >= le && fp <= t_enter) {
            e2p = static_cast<unsigned long long>(fp - le);
            p2e = static_cast<unsigned long long>(t_enter - fp);
            record_stage(ST_GAP_EXEC_TO_POLL, e2p, gap_in_win);
            record_stage(ST_GAP_POLL_TO_EXEC, p2e, gap_in_win);
        } else {
            unsplit = gap;
            record_stage(ST_GAP_UNSPLIT, unsplit, gap_in_win);
        }
        const uintptr_t prev_key = prev_last_task_key.load(std::memory_order_relaxed);
        const uintptr_t bucket_key = prev_key ? (prev_key + 2ULL) : 1ULL;
        if (GapEntry* ge = lookup_or_claim<GapEntry, kGapMask>(gap_table, bucket_key, gap_overflow)) {
            auto add_gb = [&](GapBucketData& g) noexcept {
                g.count.fetch_add(1, std::memory_order_relaxed);
                g.gap_ticks.fetch_add(gap, std::memory_order_relaxed);
                g.exec_to_poll_ticks.fetch_add(e2p, std::memory_order_relaxed);
                g.poll_to_exec_ticks.fetch_add(p2e, std::memory_order_relaxed);
                g.unsplit_ticks.fetch_add(unsplit, std::memory_order_relaxed);
                update_max(g.max_gap_ticks, gap);
            };
            add_gb(ge->b[0]);
            if (gap_in_win) add_gb(ge->b[1]);
        }
    }

    const bool prev_in_exec = tls_in_exec;
    const unsigned long long prev_task_sum = tls_tick_task_ticks;
    const uintptr_t prev_tk = tls_tick_last_task_key;
    tls_in_exec = true;
    tls_tick_task_ticks = 0;
    tls_tick_last_task_key = 0;

    orig_on_execute(self);

    const long long t_exit = qpc_now();
    const unsigned long long total = pos_dt(t_enter, t_exit);
    const unsigned long long excl =
        total > tls_tick_task_ticks ? (total - tls_tick_task_ticks) : 0ULL;
    record_stage(ST_EXEC_TOTAL, total, exec_in_win);
    record_stage(ST_EXEC_EXCL, excl, exec_in_win);
    prev_last_task_key.store(tls_tick_last_task_key, std::memory_order_relaxed);
    last_exec_qpc.store(t_exit, std::memory_order_relaxed);
    first_poll_after_exec_qpc.store(0, std::memory_order_relaxed);
    exec_end_qpc.store(t_exit, std::memory_order_release);
    in_exec_atomic.store(false, std::memory_order_release);

    tls_in_exec = prev_in_exec;
    tls_tick_task_ticks = prev_task_sum;
    tls_tick_last_task_key = prev_tk;
}

void WINAPI hook_task_exec(P logic, const Byte* task) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x1486d6d || !task) {
        orig_task_exec(logic, task);
        return;
    }
    auto seed_guard = v3::seed_trace::make_guard(static_cast<const unsigned char*>(logic), task);
    if (schedule_trace::enabled) {
        const auto rva = load<uintptr_t>(task + 8) - reinterpret_cast<uintptr_t>(image);
        return schedule_trace::measure(rva,
            [] { return mp_state::role_acquire(image) == 0u; },
            [&] { orig_task_exec(logic, task); }, schedule_trace::now, schedule_trace::cpu);
    }
    auto& window = mp_gui_diag::week_task;
    if (window.image_size) {
        const auto tid = window.owner.load(std::memory_order_acquire);
        if (!tid || tid != GetCurrentThreadId()) return orig_task_exec(logic, task);
        const auto rva = load<uintptr_t>(task + 8) - reinterpret_cast<uintptr_t>(image);
        if (rva == 0x5c880c0)
            return window.time(tid, rva, [&] { updateai_commit_probe::time_ai_task(logic, task, orig_task_exec); }, qpc_now);
        return window.time(tid, rva, [&] { orig_task_exec(logic, task); }, qpc_now);
    }
    const uintptr_t key_abs = load<uintptr_t>(task + 8);
    const uintptr_t img = reinterpret_cast<uintptr_t>(image);
    const uintptr_t key = key_abs >= img ? (key_abs - img) : key_abs;
    const bool w = in_window_now();

    const bool prev_in_task = tls_in_task;
    const size_t saved_sp = tls_yield_sp;
    const int saved_par_depth = tls_task_par_depth;
    const int saved_ren_depth = tls_task_render_depth;
    const long long saved_par_start = tls_task_par_start;
    const long long saved_ren_start = tls_task_yield_start;
    const unsigned long long saved_nested = tls_task_nested_yield_in_par;
    const unsigned long long saved_y = tls_task_yield_ticks;
    const unsigned long long saved_p = tls_task_parallel_ticks;
    const unsigned long long saved_d = tls_task_dtor_wait_ticks;

    tls_in_task = true;
    tls_task_par_depth = 0;
    tls_task_render_depth = 0;
    tls_task_par_start = 0;
    tls_task_yield_start = 0;
    tls_task_nested_yield_in_par = 0;
    tls_task_yield_ticks = 0;
    tls_task_parallel_ticks = 0;
    tls_task_dtor_wait_ticks = 0;

    const long long t0 = qpc_now();
    orig_task_exec(logic, task);
    const long long t1 = qpc_now();

    // Defensive close if any active yield guard was unbalanced during this task
    if (tls_task_render_depth > 0 && tls_task_yield_start > 0) {
        const unsigned long long y_span = pos_dt(tls_task_yield_start, t1);
        tls_task_yield_ticks += y_span;
        if (tls_task_par_depth > 0) tls_task_nested_yield_in_par += y_span;
    }
    if (tls_task_par_depth > 0 && tls_task_par_start > 0) {
        const unsigned long long p_span = pos_dt(tls_task_par_start, t1);
        const unsigned long long p_excl =
            p_span > tls_task_nested_yield_in_par ? (p_span - tls_task_nested_yield_in_par) : 0ULL;
        tls_task_parallel_ticks += p_excl;
    }

    const unsigned long long total = pos_dt(t0, t1);
    const unsigned long long y_ticks = tls_task_yield_ticks;
    const unsigned long long p_ticks = tls_task_parallel_ticks;
    const unsigned long long d_ticks = tls_task_dtor_wait_ticks;

    tls_yield_sp = saved_sp;
    tls_in_task = prev_in_task;
    tls_task_par_depth = saved_par_depth;
    tls_task_render_depth = saved_ren_depth;
    tls_task_par_start = saved_par_start;
    tls_task_yield_start = saved_ren_start;
    tls_task_nested_yield_in_par = saved_nested;
    tls_task_yield_ticks = saved_y;
    tls_task_parallel_ticks = saved_p;
    tls_task_dtor_wait_ticks = saved_d;

    record_stage(ST_TASK_SUM, total, w);
    if (tls_in_exec) {
        tls_tick_task_ticks += total;
        tls_tick_last_task_key = key;
    }
    if (TaskEntry* te = lookup_or_claim<TaskEntry, kTaskMask>(task_table, key, task_overflow)) {
        auto add_tb = [&](TaskBucket& tb) noexcept {
            tb.calls.fetch_add(1, std::memory_order_relaxed);
            tb.total_ticks.fetch_add(total, std::memory_order_relaxed);
            tb.yield_ticks.fetch_add(y_ticks, std::memory_order_relaxed);
            tb.parallel_ticks.fetch_add(p_ticks, std::memory_order_relaxed);
            tb.dtor_wait_ticks.fetch_add(d_ticks, std::memory_order_relaxed);
            update_max(tb.max_ticks, total);
        };
        add_tb(te->b[0]);
        if (w) add_tb(te->b[1]);
    }
}

void WINAPI hook_yield_dtor(Byte* p) {
    if (!p || p[0] == 0) {
        orig_yield_dtor(p);
        return;
    }
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    const long long t0 = qpc_now();
    orig_yield_dtor(p);
    const long long t1 = qpc_now();
    const unsigned long long wait = pos_dt(t0, t1);
    const bool w = in_window_now();

    const size_t di = dtor_site_idx(ret);
    add_agg(dtor_ret_stats[0][di], wait);
    if (w) add_agg(dtor_ret_stats[1][di], wait);

    if (tls_yield_sp > 0) {
        const PendingYield py = tls_yield_stack[--tls_yield_sp];
        const unsigned long long span = pos_dt(py.t0, t1);
        const size_t si = yield_site_idx(py.site);
        auto add_yb = [&](YieldBucket& yb) noexcept {
            yb.dtor_calls.fetch_add(1, std::memory_order_relaxed);
            yb.span_ticks.fetch_add(span, std::memory_order_relaxed);
            yb.dtor_wait_ticks.fetch_add(wait, std::memory_order_relaxed);
            update_max(yb.max_span_ticks, span);
        };
        add_yb(yield_stats[0][si]);
        if (w) add_yb(yield_stats[1][si]);

        if (tls_in_task) {
            tls_task_dtor_wait_ticks += wait;
            if (is_parallel_site(py.site)) {
                if (tls_task_par_depth > 0 && --tls_task_par_depth == 0) {
                    const unsigned long long p_span = pos_dt(tls_task_par_start, t1);
                    const unsigned long long p_excl =
                        p_span > tls_task_nested_yield_in_par
                            ? (p_span - tls_task_nested_yield_in_par)
                            : 0ULL;
                    tls_task_parallel_ticks += p_excl;
                    tls_task_nested_yield_in_par = 0;
                    tls_task_par_start = 0;
                }
            } else {
                if (tls_task_render_depth > 0 && --tls_task_render_depth == 0) {
                    const unsigned long long y_span = pos_dt(tls_task_yield_start, t1);
                    tls_task_yield_ticks += y_span;
                    if (tls_task_par_depth > 0) tls_task_nested_yield_in_par += y_span;
                    tls_task_yield_start = 0;
                }
            }
        }
    } else if (tls_in_task) {
        tls_task_dtor_wait_ticks += wait;
    }
}

// ---------------- Generic & ret-gated timing hook wrappers ----------------
template<int Id, class R, class... Args>
struct InnerHook {
    static inline R (WINAPI* orig)(Args...) = nullptr;
    static R WINAPI run(Args... args) {
        if constexpr (Id == ST_I_166B2D0 || Id == ST_I_164D390) {
            if (score_profile) {
                auto detail = ScoreBatch::count;
                if constexpr (Id == ST_I_166B2D0) {
                    const auto site = reinterpret_cast<Byte*>(__builtin_return_address(0));
                    if (site == image + 0x166b20a) detail = ScoreBatch::domestic;
                    if (site == image + 0x166b244) detail = ScoreBatch::foreign;
                } else {
                    const auto kind = std::get<1>(std::tie(args...));
                    if (kind <= 2) detail = static_cast<ScoreBatch::Slot>(ScoreBatch::kind0 + kind);
                }
                ScoreTimer timer(Id == ST_I_166B2D0 ? ScoreBatch::loop : ScoreBatch::eval, detail);
                return orig(args...);
            }
        }
        const long long t0 = qpc_now();
        R res = orig(args...);
        const auto dt = pos_dt(t0, qpc_now());
        record_stage(Id, dt);
        if constexpr (Id == ST_I_167FCA0) {
            if (score_profile && std::get<1>(std::tie(args...)) == 2) record_stage(ST_W8_MODE2, dt);
        }
        return res;
    }
};

template<int Id, uintptr_t RetRva, class R, class... Args>
struct RetGatedHook {
    static inline R (WINAPI* orig)(Args...) = nullptr;
    static R WINAPI run(Args... args) {
        const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                              reinterpret_cast<uintptr_t>(image);
        if (ret != RetRva) return orig(args...);
        const long long t0 = qpc_now();
        R res = orig(args...);
        record_stage(Id, pos_dt(t0, qpc_now()));
        return res;
    }
};

bool install_ui_hooks(Byte* base, uint64_t active_mode) {
    const bool ok =
        matches(base, 0x38cfe00, "\x40\x53\x55\x56\x57\x41\x56\x41\x57\x48\x81\xec\x98\x00\x00\x00\x48\x8b\xf9\x66\xff\x81\xbc\x04") &&
        matches(base, 0x24e0a20, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57\x48\x8d\x6c\x24\xc9\x48\x81\xec\xa0\x00\x00\x00") &&
        matches(base, 0x393b970, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8b\xec\x48") &&
        matches(base, 0x0b5d610, "\x48\x89\x5c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x40\xfe\xff\xff") &&
        matches(base, 0x23129f0, "\x48\x8b\xc4\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x18\xff\xff\xff\x48\x81") &&
        matches(base, 0x0f90bc0, "\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
        matches(base, 0x2392a10, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
        matches(base, 0x2395040, "\x48\x8b\xc4\x48\x89\x58\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\xf0\x00\x00") &&
        matches(base, 0x22ca860, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x60\x64\xff\xff") &&
        matches(base, 0x2946e80, "\x48\x8b\xc4\x48\x89\x58\x18\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
        matches(base, 0x2313820, "\x48\x89\x4c\x24\x08\x53\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\xc8\x00\x00\x00") &&
        matches(base, 0x239e888, "\xe8\x73\x15\x53\x01") &&
        matches(base, 0x239e83b, "\xe8\xe0\x21\x14\x00") &&
        matches(base, 0x239e87b, "\xe8\xf0\xd0\x59\x01") &&
        matches(base, 0x239dfc5, "\xe8\x46\xf6\x7b\xfe") &&
        matches(base, 0x239e138, "\xe8\xb3\x48\xf7\xff") &&
        matches(base, 0x239e25f, "\xe8\x5c\x29\xbf\xfe") &&
        matches(base, 0x239e238, "\xe8\xd3\x47\xff\xff") &&
        matches(base, 0x239d83b, "\xe8\x00\x78\xff\xff") &&
        matches(base, 0x239e49d, "\xe8\xbe\xc3\xf2\xff") &&
        matches(base, 0x239d694, "\xe8\xe7\x97\x5a\x00") &&
        matches(base, 0x239e0f8, "\xe8\x23\x57\xf7\xff");
    if (!ok) return false;

    using U_38CFE00 = RetGatedHook<ST_UI_38CFE00, 0x239e88d, P, P, P, P, P>;
    using U_24E0A20 = RetGatedHook<ST_UI_24E0A20, 0x239e840, P, P, P, P, P>;
    using U_393B970 = RetGatedHook<ST_UI_393B970, 0x239e880, P, P, P, P, P>;
    using U_0B5D610 = RetGatedHook<ST_UI_0B5D610, 0x239dfca, P, P, P, P, P>;
    using U_23129F0 = RetGatedHook<ST_UI_23129F0, 0x239e13d, P, P, P, P, P>;
    using U_0F90BC0 = RetGatedHook<ST_UI_0F90BC0, 0x239e264, P, P, P, P, P>;
    using U_2392A10 = RetGatedHook<ST_UI_2392A10, 0x239e23d, P, P, P, P, P>;
    using U_2395040 = RetGatedHook<ST_UI_2395040, 0x239d840, P, P, float>;
    using U_22CA860 = RetGatedHook<ST_UI_22CA860, 0x239e4a2, P, P, P, P, P>;
    using U_2946E80 = RetGatedHook<ST_UI_2946E80, 0x239d699, P, P, P, P, P>;
    using U_2313820 = RetGatedHook<ST_UI_2313820, 0x239e0fd, P, P, P, P, P>;

    ui_skip_38cfe00 = (active_mode & feature::gui_update_skip) != 0;
    const bool ok_38cfe00 =
        ui_skip_38cfe00 || hook_fn(0x38cfe00, U_38CFE00::run, U_38CFE00::orig);

    return ok_38cfe00 &&
           hook_fn(0x24e0a20, U_24E0A20::run, U_24E0A20::orig) &&
           hook_fn(0x393b970, U_393B970::run, U_393B970::orig) &&
           hook_fn(0x0b5d610, U_0B5D610::run, U_0B5D610::orig) &&
           hook_fn(0x23129f0, U_23129F0::run, U_23129F0::orig) &&
           hook_fn(0x0f90bc0, U_0F90BC0::run, U_0F90BC0::orig) &&
           hook_fn(0x2392a10, U_2392A10::run, U_2392A10::orig) &&
           hook_fn(0x2395040, U_2395040::run, U_2395040::orig) &&
           hook_fn(0x22ca860, U_22CA860::run, U_22CA860::orig) &&
           hook_fn(0x2946e80, U_2946E80::run, U_2946E80::orig) &&
           hook_fn(0x2313820, U_2313820::run, U_2313820::orig);
}

P (WINAPI* orig_cnpm_country)(P, P, P, P) = nullptr;
P WINAPI hook_cnpm_country(P a, P b, P country, P d) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x0ed0123) return orig_cnpm_country(a, b, country, d);
    const long long t0 = qpc_now();
    P res = orig_cnpm_country(a, b, country, d);
    const unsigned long long dt = pos_dt(t0, qpc_now());
    const bool w = in_window_now();
    record_stage(ST_I_0E5D210, dt, w);
    const uintptr_t key = country
                              ? (static_cast<uintptr_t>(load<uint32_t>(
                                     static_cast<const Byte*>(country) + 0x18)) +
                                 1ULL)
                              : 0x1ffffffffULL;
    if (KeyEntry* ke = lookup_or_claim<KeyEntry, kCountryMask>(
            cnpm_countries, key, cnpm_country_overflow)) {
        add_agg(ke->b[0], dt);
        if (w) add_agg(ke->b[1], dt);
    }
    return res;
}

P (WINAPI* orig_cnpm_type)(P, P, P) = nullptr;
P WINAPI hook_cnpm_type(P type_ptr, P b, P c) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x0e5d2e5) return orig_cnpm_type(type_ptr, b, c);
    const long long t0 = qpc_now();
    P res = orig_cnpm_type(type_ptr, b, c);
    const unsigned long long dt = pos_dt(t0, qpc_now());
    const bool w = in_window_now();
    record_stage(ST_I_1710F40, dt, w);
    const uintptr_t key = type_ptr ? reinterpret_cast<uintptr_t>(type_ptr) : 1ULL;
    if (KeyEntry* ke = lookup_or_claim<KeyEntry, kTypeMask>(
            cnpm_types, key, cnpm_type_overflow)) {
        add_agg(ke->b[0], dt);
        if (w) add_agg(ke->b[1], dt);
    }
    return res;
}

P (WINAPI* orig_ai_action)(P, P, P, P) = nullptr;
P WINAPI hook_ai_action(P action, P b, P c, P d) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (ret != 0x16e1ec8) return orig_ai_action(action, b, c, d);
    const long long t0 = qpc_now();
    P res = orig_ai_action(action, b, c, d);
    const unsigned long long dt = pos_dt(t0, qpc_now());
    const bool w = in_window_now();
    record_stage(ST_I_1619480, dt, w);
    size_t slot = kMaxAiActions - 1;
    if (action) {
        const int32_t kind = load<int32_t>(static_cast<const Byte*>(action) + 0xc);
        if (kind >= 0 && static_cast<size_t>(kind) < kMaxAiActions - 1) {
            slot = static_cast<size_t>(kind);
        }
    }
    add_agg(ai_action_stats[0][slot], dt);
    if (w) add_agg(ai_action_stats[1][slot], dt);
    return res;
}

uint8_t (WINAPI* orig_1664580)(P, P);
uint8_t WINAPI on_1664580(P country, P type) {
    if (!tls_score.domestic_loop || tls_score.depth != 1 ||
        __builtin_return_address(0) != image + 0x166ae24) return orig_1664580(country, type);
    const auto start = qpc_now();
    const auto value = orig_1664580(country, type);
    tls_score.observe(country, type, value, pos_dt(start, qpc_now()));
    return value;
}

P (WINAPI* orig_c86710)(P, const Byte*, P);
P WINAPI on_c86710(P out, const Byte* args, P breakdown) {
    if (tls_score.current != ScoreBatch::kind1 || __builtin_return_address(0) != image + 0x164de5b ||
        breakdown || !args) return orig_c86710(out, args, breakdown);
    // The original takes an immediate exit on equality, even for nonzero bounds.
    const bool empty = load<uint64_t>(args + 0x20) == load<uint64_t>(args + 0x30);
    ScoreTimer timer(ScoreBatch::estimate, empty ? ScoreBatch::estimate_empty : ScoreBatch::count);
    return orig_c86710(out, args, breakdown);
}

P (WINAPI* orig_c8d1d0)(P, P, P);
P WINAPI on_c8d1d0(P out, P market, P good) {
    const auto site = __builtin_return_address(0);
    const bool nested = tls_score.current == ScoreBatch::estimate && site == image + 0xc8d53f;
    const bool direct = tls_score.current == ScoreBatch::kind1 && site == image + 0x164fd7e;
    if (!nested && !direct) return orig_c8d1d0(out, market, good);
    ScoreTimer timer(nested ? ScoreBatch::market_init : ScoreBatch::market_direct);
    return orig_c8d1d0(out, market, good);
}

P (WINAPI* orig_1043ce0)(P, P, P, P, P, P);
P WINAPI on_1043ce0(P out, P good, P state, P maps, P orig_map, P state_s) {
    if (tls_score.current != ScoreBatch::estimate || __builtin_return_address(0) != image + 0xc877e6)
        return orig_1043ce0(out, good, state, maps, orig_map, state_s);
    ScoreTimer timer(ScoreBatch::need_delta);
    return orig_1043ce0(out, good, state, maps, orig_map, state_s);
}

bool install_score_hooks(Byte* base) {
    const bool ok =
        matches(base, 0x167fca0, "\x48\x8b\xc4\x48\x89\x58\x20\x89\x50\x10\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41") &&
        matches(base, 0x166b2d0, "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x50\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
        matches(base, 0x164d390, "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x89\x54\x24\x10\x55\x56\x57\x41\x54") &&
        matches(base, 0x08e3930, "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x56\x41\x57\x48\x83\xec\x60\x41\x0f\xb6\x40\x28\x49\x8b\xf0");
    if (!ok) return false;

    using H_167FCA0 = InnerHook<ST_I_167FCA0, P, P, uint32_t>;
    using H_166B2D0 = InnerHook<ST_I_166B2D0, P, P, P>;
    using H_164D390 = InnerHook<ST_I_164D390, P, P, uint32_t, P, P, P, P, P, P>;
    using H_08E3930 = InnerHook<ST_I_08E3930, P, P, P, P, P>;
    if (score_profile &&
        (!matches(base, 0x1664580, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xfa\x48\x8b\xf1\x48\x8b\x89") ||
         !matches(base, 0x166ae1f, "\xe8\x5c\x97\xff\xff\x84\xc0\x0f\x84\xf5\x00\x00\x00\x41\x83\xff\x01\x75\x09\x41\x0f\xb6\xc7\xe9") ||
         !matches(base, 0xc86710, "\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56") ||
         !matches(base, 0x164de56, "\xe8\xb5\x88\x63\xff\x48\x8d\x95\x68\x01\x00\x00\x48\x8d\x8d\x50\x10\x00\x00\xe8\x42\x5e\x62\xff") ||
         !matches(base, 0xc877ff, "\xe8\x4c\x5c\x00\x00\x48\x8b\x4c\x24\x70\x8b\x41\x10\x89\x85\x58\x04\x00\x00\x8b\xc8\xe8\x67\x21") ||
         !matches(base, 0xc8d450, "\x48\x89\x5c\x24\x20\x56\x57\x41\x56\x48\x81\xec\x90\x00\x00\x00\x48\x8b\x02\x48\x8b\xf9\x48\x8b") ||
         !matches(base, 0xc8d53a, "\xe8\x91\xfc\xff\xff\x49\x63\x5e\x10\x8b\xcb\xe8\x36\xc4\x7f\x00\x84\xc0\x0f\x85\xf9\x00\x00\x00") ||
         !matches(base, 0x164fd79, "\xe8\x52\xd4\x63\xff\x90\x4c\x8b\x06\x48\x8d\x95\x20\x02\x00\x00\x48\x8d\x8d\xd0\x10\x00\x00\xe8") ||
         !matches(base, 0xc8d1d0, "\x40\x53\x55\x57\x41\x56\x41\x57\x48\x83\xec\x40\x48\x8b\x02\x48\x8b\xf9\x33\xed\x48\x8b\xca\x4d") ||
         !matches(base, 0xc877e1, "\xe8\xfa\xc4\x3b\x00\x4c\x8b\x20\x48\x8b\x85\x48\x04\x00\x00\x4c\x8b\x44\x24\x70\x48\x8b\x10\x48") ||
         !matches(base, 0x1043ce0, "\x4c\x8b\xdc\x4d\x89\x4b\x20\x49\x89\x4b\x08\x53\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48") ||
         !hook_fn(0x1664580, on_1664580, orig_1664580) ||
         !hook_fn(0xc86710, on_c86710, orig_c86710) ||
         !hook_fn(0x1043ce0, on_1043ce0, orig_1043ce0) ||
         !hook_fn(0xc8d1d0, on_c8d1d0, orig_c8d1d0))) return false;
    inner_skip_167fca0 = v3::mp_gui_diag::is_167fca0_hooked();
    return (inner_skip_167fca0 || hook_fn(0x167fca0, H_167FCA0::run, H_167FCA0::orig)) &&
           hook_fn(0x166b2d0, H_166B2D0::run, H_166B2D0::orig) &&
           hook_fn(0x164d390, H_164D390::run, H_164D390::orig) &&
           hook_fn(0x08e3930, H_08E3930::run, H_08E3930::orig);
}

bool install_inner_hooks(Byte* base) {
    const bool ok =
        matches(base, 0x1575070, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec\x48\x81\xec\x80\x00") &&
        matches(base, 0x14ee2b0, "\x48\x8b\xc4\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x98\xfe") &&
        matches(base, 0x15997f0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec\x48\x81\xec\x80\x00") &&
        matches(base, 0x0da5a40, "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x53\x55\x56\x57\x41\x54\x41\x55\x41") &&
        matches(base, 0x0da5940, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x48\x89\x54\x24\x10\x57\x41\x56\x41") &&
        matches(base, 0x0e5d210, "\x4c\x89\x4c\x24\x20\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41") &&
        matches(base, 0x1710f40, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\x6c\x24") &&
        matches(base, 0x1619480, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x48\x89\x48\x08\x55\x41\x54\x41\x55") &&
        matches(base, 0x43fd790, "\x48\x89\x5c\x24\x18\x48\x89\x74\x24\x20\x55\x57\x41\x56\x48\x8d\xac\x24\x30\xff\xff\xff\x48\x81") &&
        // Wave-2 Track A/B/C sub-probes
        matches(base, 0x166d420, "\x48\x89\x5c\x24\x10\x4c\x89\x44\x24\x18\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56") &&
        matches(base, 0x1681e50, "\x40\x56\x48\x83\xec\x30\x8b\x41\x50\x48\x8b\xf1\xc7\x81\x50\x02\x00\x00\xff\xff\xff\xff\x48\x8d") &&
        matches(base, 0x16676e0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xda\x48\x8b\xf9\x48\x8d\x91") &&
        matches(base, 0x16677d0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xda\x48\x8b\xf9\x48\x8d\x91") &&
        matches(base, 0x0da4650, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x81\xec\xb0\x02\x00\x00\x48\x8b\xea") &&
        matches(base, 0x0da48f0, "\x40\x55\x56\x57\x41\x54\x41\x55\x41\x56\x48\x83\xec\x38\x4c\x8b\xf1\x4c\x8b\xea\x48\x83\xc1\x28") &&
        matches(base, 0x0dd0fa0, "\x44\x88\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57") &&
        matches(base, 0x0e5edd0, "\x48\x89\x5c\x24\x10\x44\x89\x4c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c") &&
        matches(base, 0x0e5c31f, "\xe8\xac\x2a\x00\x00") &&
        matches(base, 0x0e5cde0, "\x48\x89\x5c\x24\x20\x55\x56\x57\x41\x56\x41\x57\x48\x83\xec\x40\x49\x8b\x40\x10\x48\x8b\xf1\x49") &&
        matches(base, 0x0e5c348, "\xe8\x93\x0a\x00\x00") &&
        matches(base, 0x0e66510, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x74\x24\x20\x55\x48\x8d\xac") &&
        matches(base, 0x1022780, "\x4c\x8b\xdc\x49\x89\x5b\x08\x49\x89\x6b\x10\x49\x89\x73\x20\x57\x41\x56\x41\x57\x48\x83\xec\x50") &&
        matches(base, 0x150a790, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec") &&
        matches(base, 0x1516d30, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec\x48\x81\xec\x80\x00") &&
        matches(base, 0x164aa90, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x41\x54\x41") &&
        matches(base, 0x164bda0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
        matches(base, 0x164c490, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x56\x41\x57\x48\x8d\x6c\x24\xc9\x48\x81\xec\xd0\x00\x00\x00") &&
        matches(base, 0x15fd5b0, "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c") &&
        matches(base, 0x15fe750, "\x4c\x8b\xdc\x49\x89\x5b\x08\x49\x89\x73\x18\x4d\x89\x4b\x20\x49\x89\x53\x10\x57\x48\x81\xec\x50") &&
        matches(base, 0x165a110, "\x4c\x8b\xdc\x49\x89\x4b\x08\x56\x41\x54\x48\x81\xec\x88\x00\x00\x00\x8b\x42\x0c\x45\x33\xe4\x8b") &&
        matches(base, 0x16284c0, "\x48\x8b\xc4\x4c\x89\x40\x18\x48\x89\x50\x10\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41") &&
        matches(base, 0x15f4990, "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x55\x56\x57\x41") &&
        matches(base, 0x15f55f0, "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x55\x56\x57\x41") &&
        matches(base, 0x15f6550, "\x48\x89\x5c\x24\x10\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac") &&
        matches(base, 0x15f9bf0, "\x48\x8b\xc4\x4c\x89\x48\x20\x4c\x89\x40\x18\x48\x89\x50\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41") &&
        matches(base, 0x15f8460, "\x48\x8b\xc4\x4c\x89\x48\x20\x4c\x89\x40\x18\x48\x89\x50\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41");
    if (!ok) return false;

    using H_1575070 = InnerHook<ST_I_1575070, int, P, P>;
    using H_14EE2B0 = InnerHook<ST_I_14EE2B0, P, P>;
    using H_15997F0 = InnerHook<ST_I_15997F0, int, P, P>;
    using H_DA5A40 = InnerHook<ST_I_DA5A40, uint8_t, P, P, P, P, P, P, P>;
    using H_DA5940 = InnerHook<ST_I_DA5940, P, P, P, P, P, P, P, P, P>;
    using H_43FD790 = InnerHook<ST_I_43FD790, P, P, P>;

    using H_166D420 = InnerHook<ST_I_166D420, P, P, P, P, P>;
    using H_1681E50 = InnerHook<ST_I_1681E50, P, P, P, P, P>;
    using H_16676E0 = InnerHook<ST_I_16676E0, P, P, P, P, P>;
    using H_16677D0 = InnerHook<ST_I_16677D0, P, P, P, P, P>;
    using H_0DA4650 = InnerHook<ST_I_0DA4650, P, P, P, P, P>;
    using H_0DA48F0 = InnerHook<ST_I_0DA48F0, P, P, P, P, P>;
    using H_0DD0FA0 = InnerHook<ST_I_0DD0FA0, P, P, P, P, P>;
    using H_0E5EDD0 = RetGatedHook<ST_I_0E5EDD0, 0x0e5c324, P, P, P, P, P>;
    using H_0E5CDE0 = RetGatedHook<ST_I_0E5CDE0, 0x0e5c34d, P, P, P, P, P>;
    using H_0E66510 = InnerHook<ST_I_0E66510, P, P, P, P, P>;
    using H_1022780 = InnerHook<ST_I_1022780, P, P, P, P, P, P>;
    using H_150A790 = InnerHook<ST_I_150A790, P, P, P, P, P>;
    using H_1516D30 = InnerHook<ST_I_1516D30, P, P, P, P, P>;
    using H_164AA90 = InnerHook<ST_I_164AA90, P, P, P, P, P>;
    using H_164BDA0 = InnerHook<ST_I_164BDA0, P, P, P, P, P, P, P>;
    using H_164C490 = InnerHook<ST_I_164C490, P, P, P, P, P>;
    using H_15FD5B0 = InnerHook<ST_I_15FD5B0, P, P, P, P, P>;
    using H_15FE750 = InnerHook<ST_I_15FE750, P, P, P, P, P>;
    using H_165A110 = InnerHook<ST_I_165A110, P, P, P, P, P>;
    using H_16284C0 = InnerHook<ST_I_16284C0, P, P, P, P, P>;
    using H_15F4990 = InnerHook<ST_I_15F4990, P, P, P, P, P, P>;
    using H_15F55F0 = InnerHook<ST_I_15F55F0, P, P, P, P, P, P>;
    using H_15F6550 = InnerHook<ST_I_15F6550, P, P, P, P, P, P>;
    using H_15F9BF0 = InnerHook<ST_I_15F9BF0, P, P, P, P, P>;
    using H_15F8460 = InnerHook<ST_I_15F8460, P, P, P, P, P>;

    return hook_fn(0x1575070, H_1575070::run, H_1575070::orig) &&
           hook_fn(0x14ee2b0, H_14EE2B0::run, H_14EE2B0::orig) &&
           hook_fn(0x15997f0, H_15997F0::run, H_15997F0::orig) &&
           hook_fn(0x0da5a40, H_DA5A40::run, H_DA5A40::orig) &&
           hook_fn(0x0da5940, H_DA5940::run, H_DA5940::orig) &&
           hook_fn(0x0e5d210, hook_cnpm_country, orig_cnpm_country) &&
           hook_fn(0x1710f40, hook_cnpm_type, orig_cnpm_type) &&
           hook_fn(0x1619480, hook_ai_action, orig_ai_action) &&
           hook_fn(0x43fd790, H_43FD790::run, H_43FD790::orig) &&
           hook_fn(0x166d420, H_166D420::run, H_166D420::orig) &&
           hook_fn(0x1681e50, H_1681E50::run, H_1681E50::orig) &&
           hook_fn(0x16676e0, H_16676E0::run, H_16676E0::orig) &&
           hook_fn(0x16677d0, H_16677D0::run, H_16677D0::orig) &&
           hook_fn(0x0da4650, H_0DA4650::run, H_0DA4650::orig) &&
           hook_fn(0x0da48f0, H_0DA48F0::run, H_0DA48F0::orig) &&
           hook_fn(0x0dd0fa0, H_0DD0FA0::run, H_0DD0FA0::orig) &&
           hook_fn(0x0e5edd0, H_0E5EDD0::run, H_0E5EDD0::orig) &&
           hook_fn(0x0e5cde0, H_0E5CDE0::run, H_0E5CDE0::orig) &&
           hook_fn(0x0e66510, H_0E66510::run, H_0E66510::orig) &&
           hook_fn(0x1022780, H_1022780::run, H_1022780::orig) &&
           hook_fn(0x150a790, H_150A790::run, H_150A790::orig) &&
           hook_fn(0x1516d30, H_1516D30::run, H_1516D30::orig) &&
           hook_fn(0x164aa90, H_164AA90::run, H_164AA90::orig) &&
           hook_fn(0x164bda0, H_164BDA0::run, H_164BDA0::orig) &&
           hook_fn(0x164c490, H_164C490::run, H_164C490::orig) &&
           hook_fn(0x15fd5b0, H_15FD5B0::run, H_15FD5B0::orig) &&
           hook_fn(0x15fe750, H_15FE750::run, H_15FE750::orig) &&
           hook_fn(0x165a110, H_165A110::run, H_165A110::orig) &&
           hook_fn(0x16284c0, H_16284C0::run, H_16284C0::orig) &&
           hook_fn(0x15f4990, H_15F4990::run, H_15F4990::orig) &&
           hook_fn(0x15f55f0, H_15F55F0::run, H_15F55F0::orig) &&
           hook_fn(0x15f6550, H_15F6550::run, H_15F6550::orig) &&
           hook_fn(0x15f9bf0, H_15F9BF0::run, H_15F9BF0::orig) &&
           hook_fn(0x15f8460, H_15F8460::run, H_15F8460::orig);
}

bool install_w4_hooks(Byte* base, uint64_t active_mode) {
    const bool ok =
        matches(base, 0x0cb41d0, "\x40\x53\x55\x57\x48\x83\xec\x30\x83\x3d\xe9\x16\x7b\x04\x02\x74\x21\x83\x3d\xd0\x16\x7b\x04\x01") &&
        matches(base, 0x0bcd5d0, "\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x98\xfc\xff") &&
        matches(base, 0x0bce210, "\x48\x8b\xc4\x48\x89\x58\x20\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
        matches(base, 0x0cb4310, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x48\x8b\xf9\x48\x8b\x0d\x04\xca\xfb\x04\x48\x85\xc9\x74") &&
        matches(base, 0x0cb4c00, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83") &&
        matches(base, 0x0cc14c0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x6c\x24\x20\x55\x41\x56\x41") &&
        matches(base, 0x155da50, "\x4c\x89\x44\x24\x18\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x88\xed\xff") &&
        matches(base, 0x1535440, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x54\x41\x56\x41\x57\x48\x81\xec\xf0\x00\x00") &&
        matches(base, 0x15422b0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
        matches(base, 0x08c6e80, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x54\x41\x56\x41\x57\x48\x83\xec\x30\x8b\x41") &&
        matches(base, 0x0927dd0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
        matches(base, 0x0a3f5d0, "\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
        matches(base, 0x359ce10, "\x48\x85\xd2\x0f\x84\x14\x03\x00\x00\x48\x8b\xc4\x48\x89\x58\x18\x48\x89\x48\x08\x55\x56\x57\x41") &&
        matches(base, 0x14f2f40, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\xb8\x60\x10\x00\x00\xe8\x16\x2a") &&
        matches(base, 0x1599470, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec\x48\x81\xec\x80\x00") &&
        matches(base, 0x1599c60, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec\x48\x81\xec\x80\x00") &&
        matches(base, 0x1599fe0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec\x48\x81\xec\x80\x00") &&
        matches(base, 0x15d40f0, "\x40\x57\x48\x83\xec\x20\x48\x8b\x41\x18\x48\x2b\x41\x10\x48\x8b\x79\x08\x48\xc1\xf8\x03\x85\xc0") &&
        matches(base, 0x0dd7890, "\x48\x89\x5c\x24\x20\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac") &&
        matches(base, 0x0dff3b0, "\x40\x53\x41\x57\x48\x83\xec\x38\x4d\x8b\xf9\x49\x8b\xd8\xe8\xad\x1f\x09\x00\x48\x8b\xd0\x48\x63") &&
        matches(base, 0x0e8df50, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55\x41\x54\x41\x55\x41\x56\x41\x57");
    if (!ok) return false;

    using H_0CB41D0 = InnerHook<ST_W4_0CB41D0, P, P, P, P, P>;
    using H_0BCD5D0 = InnerHook<ST_W4_0BCD5D0, P, P, P, P, P>;
    using H_0BCE210 = InnerHook<ST_W4_0BCE210, P, P, P, P, P>;
    using H_0CB4310 = InnerHook<ST_W4_0CB4310, P, P, P, P, P>;
    using H_0CB4C00 = InnerHook<ST_W4_0CB4C00, P, P, P, P, P>;
    using H_0CC14C0 = InnerHook<ST_W4_0CC14C0, P, P, P, P, P>;
    using H_155DA50 = InnerHook<ST_W4_155DA50, P, P, P, P, P>;
    using H_1535440 = InnerHook<ST_W4_1535440, P, P, P, P, P, P, P>;
    using H_15422B0 = InnerHook<ST_W4_15422B0, P, P, P, P, P>;
    using H_08C6E80 = InnerHook<ST_W4_08C6E80, P, P, P, P, P, P>;
    using H_0927DD0 = InnerHook<ST_W4_0927DD0, P, P, P, P, P, P, P>;
    using H_0A3F5D0 = InnerHook<ST_W4_0A3F5D0, P, P, P, P, P>;
    using H_359CE10 = InnerHook<ST_W4_359CE10, P, P, P, P, P, P, P>;
    using H_14F2F40 = InnerHook<ST_W4_14F2F40, P, P, P, P, P>;
    using H_1599470 = InnerHook<ST_W4_1599470, P, P, P, P, P>;
    using H_1599C60 = InnerHook<ST_W4_1599C60, P, P, P, P, P>;
    using H_1599FE0 = InnerHook<ST_W4_1599FE0, P, P, P, P, P>;
    using H_15D40F0 = InnerHook<ST_W4_15D40F0, P, P, P, P, P>;
    using H_0DD7890 = InnerHook<ST_W4_0DD7890, P, P, P, P, P>;
    using H_0DFF3B0 = InnerHook<ST_W4_0DFF3B0, P, P, P, P, P>;
    using H_0E8DF50 = InnerHook<ST_W4_0E8DF50, P, P, P, P, P, P>;

    w4_skip_0cc14c0 = (active_mode & feature::supply_astar_fast) != 0;
    const bool ok_0cc14c0 =
        w4_skip_0cc14c0 || hook_fn(0x0cc14c0, H_0CC14C0::run, H_0CC14C0::orig);

    return ok_0cc14c0 &&
           hook_fn(0x08c6e80, H_08C6E80::run, H_08C6E80::orig) &&
           hook_fn(0x0cb41d0, H_0CB41D0::run, H_0CB41D0::orig) &&
           hook_fn(0x0bcd5d0, H_0BCD5D0::run, H_0BCD5D0::orig) &&
           hook_fn(0x0bce210, H_0BCE210::run, H_0BCE210::orig) &&
           hook_fn(0x0cb4310, H_0CB4310::run, H_0CB4310::orig) &&
           hook_fn(0x0cb4c00, H_0CB4C00::run, H_0CB4C00::orig) &&
           hook_fn(0x155da50, H_155DA50::run, H_155DA50::orig) &&
           hook_fn(0x1535440, H_1535440::run, H_1535440::orig) &&
           hook_fn(0x15422b0, H_15422B0::run, H_15422B0::orig) &&
           hook_fn(0x0927dd0, H_0927DD0::run, H_0927DD0::orig) &&
           hook_fn(0x0a3f5d0, H_0A3F5D0::run, H_0A3F5D0::orig) &&
           hook_fn(0x359ce10, H_359CE10::run, H_359CE10::orig) &&
           hook_fn(0x14f2f40, H_14F2F40::run, H_14F2F40::orig) &&
           hook_fn(0x1599470, H_1599470::run, H_1599470::orig) &&
           hook_fn(0x1599c60, H_1599C60::run, H_1599C60::orig) &&
           hook_fn(0x1599fe0, H_1599FE0::run, H_1599FE0::orig) &&
           hook_fn(0x15d40f0, H_15D40F0::run, H_15D40F0::orig) &&
           hook_fn(0x0dd7890, H_0DD7890::run, H_0DD7890::orig) &&
           hook_fn(0x0dff3b0, H_0DFF3B0::run, H_0DFF3B0::orig) &&
           hook_fn(0x0e8df50, H_0E8DF50::run, H_0E8DF50::orig);
}

P (WINAPI* orig_w5_dcdf90)(P, P, P, P) = nullptr;
P WINAPI hook_w5_dcdf90(P a, P b, P c, P d) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    const long long t0 = qpc_now();
    P res = orig_w5_dcdf90(a, b, c, d);
    const unsigned long long dt = pos_dt(t0, qpc_now());
    const bool w = in_window_now();
    record_stage(ST_W5_0DCDF90, dt, w);
    if (ret == 0x0dd7fd2) record_stage(ST_W5_0DCDF90_MIG, dt, w);
    else if (ret == 0x0bc24f0) record_stage(ST_W5_0DCDF90_EMP, dt, w);
    else if (ret == 0x0ec0063) record_stage(ST_W5_0DCDF90_MSP, dt, w);
    return res;
}

bool install_w5_hooks(Byte* base, uint64_t active_mode) {
    const bool ok =
        // INV-PROBE (8)
        matches(base, 0x0926450, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xf1\x48\x81\xc1\x88\x02\x00") &&
        matches(base, 0x0918d90, "\x40\x53\x48\x83\xec\x20\x44\x0f\xb7\x05\x42\x12\xb2\x04\x48\x8d\x54\x24\x30\x48\x8b\xd9\x48\x8b") &&
        matches(base, 0x0918940, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xd0\xbf") &&
        matches(base, 0x0918e00, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x48\x8b\xec\x48\x83\xec\x60\x48") &&
        matches(base, 0x0919010, "\x40\x53\x48\x83\xec\x20\x48\x8d\x99\xa0\x0b\x00\x00\x33\xc0\x4c\x63\x53\x6c\x45\x85\xd2\x7e\x1d") &&
        matches(base, 0x09190e0, "\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x81\xec\x80\x00\x00\x00\x48\x8d\x54\x24\x30\x48") &&
        matches(base, 0x0dd0610, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x83\xec\x50\x48\x8b\x82\xd8") &&
        matches(base, 0x0f986c0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\x6c\x24") &&
        // POP-PROBE (11 + 3 caller callsites for 0x0dcdf90)
        matches(base, 0x0dcdf90, "\x48\x8b\xc4\x48\x89\x58\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xb0\x48") &&
        matches(base, 0x0dd7fcd, "\xe8\xbe\x5f\xff\xff") &&
        matches(base, 0x0bc24eb, "\xe8\xa0\xba\x20\x00") &&
        matches(base, 0x0ec005e, "\xe8\x2d\xdf\xf0\xff") &&
        matches(base, 0x0e8ffe0, "\x48\x89\x5c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56") &&
        matches(base, 0x0b614c0, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x56\x41\x57\x48\x8d\xac\x24\x60\xff\xff\xff\x48\x81\xec\xa0") &&
        matches(base, 0x0bd1dc0, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xe0\xfe\xff\xff") &&
        matches(base, 0x0e87190, "\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c") &&
        matches(base, 0x0e869c0, "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56") &&
        matches(base, 0x0e891e0, "\x48\x8b\xc4\x4c\x89\x48\x20\x4c\x89\x40\x18\x89\x50\x10\x53\x55\x57\x41\x56\x48\x83\xec\x68\x48") &&
        matches(base, 0x0e8e400, "\x48\x89\x5c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56") &&
        matches(base, 0x0dbd4b0, "\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41") &&
        matches(base, 0x0e00390, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xfa\x48\x8b\xf1\xe8\x86\xc6") &&
        matches(base, 0x0e968b0, "\x44\x89\x44\x24\x18\x48\x83\xec\x28\x48\x01\x51\x08\x4c\x8d\x51\x30\x49\x63\x42\x0c\x33\xd2\x85") &&
        // PT-PROBE (14)
        matches(base, 0x15aef40, "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x40\x48\x8b\xda\x48\x8b\xf9\x48\x3b\xca\x0f\x84\x2a\x01\x00") &&
        matches(base, 0x1567710, "\x88\x4c\x24\x08\x53\x56\x57\x48\x83\xec\x70\x48\x8d\x35\x5f\x7c\x74\x04\x83\x3d\x9f\xe1\xef\x03") &&
        matches(base, 0x1592150, "\x48\x89\x5c\x24\x10\x44\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c") &&
        matches(base, 0x1464db0, "\x48\x8b\xc4\x48\x89\x58\x18\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
        matches(base, 0x1567590, "\x48\x89\x6c\x24\x10\x4c\x89\x44\x24\x18\x56\x57\x41\x56\x48\x83\xec\x20\x48\x8b\xea\x4c\x8d\x81") &&
        matches(base, 0x1046fb0, "\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xd8\xee\xff") &&
        matches(base, 0x1052610, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x30\xd6\xff\xff") &&
        matches(base, 0x0dcf490, "\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x68\xff\xff\xff\x48\x81\xec") &&
        matches(base, 0x094dc80, "\x48\x89\x5c\x24\x18\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24") &&
        matches(base, 0x0de5af0, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x48\x89\x48\x08\x55\x41\x54\x41\x55") &&
        matches(base, 0x102af20, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xc9\x48") &&
        matches(base, 0x08e8f00, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xb0\x48\x81\xec") &&
        matches(base, 0x0b09ea0, "\x48\x8b\xc4\x48\x89\x58\x20\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
        matches(base, 0x16603a0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\xac\x24");
    if (!ok) return false;

    using H_0926450 = InnerHook<ST_W5_0926450, P, P, P, P, P>;
    using H_0918D90 = InnerHook<ST_W5_0918D90, P, P, P, P, P>;
    using H_0918940 = InnerHook<ST_W5_0918940, P, P, P, P, P>;
    using H_0918E00 = InnerHook<ST_W5_0918E00, P, P, P, P, P>;
    using H_0919010 = InnerHook<ST_W5_0919010, P, P, P, P, P>;
    using H_09190E0 = InnerHook<ST_W5_09190E0, P, P, P, P, P>;
    using H_0DD0610 = InnerHook<ST_W5_0DD0610, P, P, P, P, P>;
    using H_0F986C0 = InnerHook<ST_W5_0F986C0, P, P, P, P, P>;

    using H_0E8FFE0 = InnerHook<ST_W5_0E8FFE0, P, P, P, P, P>;
    using H_0B614C0 = InnerHook<ST_W5_0B614C0, P, P, P, P, P>;
    using H_0BD1DC0 = InnerHook<ST_W5_0BD1DC0, P, P, P, P, P>;
    using H_0E87190 = InnerHook<ST_W5_0E87190, P, P, P, P, P>;
    using H_0E869C0 = InnerHook<ST_W5_0E869C0, P, P, P, P, P, P, P>; // 6 args
    using H_0E891E0 = InnerHook<ST_W5_0E891E0, P, P, P, P, P, P, P>; // 6 args
    using H_0E8E400 = InnerHook<ST_W5_0E8E400, P, P, P, P, P>;
    using H_0DBD4B0 = InnerHook<ST_W5_0DBD4B0, P, P, P, P, P>;
    using H_0E00390 = InnerHook<ST_W5_0E00390, P, P, P, P, P>;
    using H_0E968B0 = InnerHook<ST_W5_0E968B0, P, P, P, P, P>;

    using H_15AEF40 = InnerHook<ST_W5_15AEF40, P, P, P, P, P>;
    using H_1567710 = InnerHook<ST_W5_1567710, P, P, P, P, P>;
    using H_1592150 = InnerHook<ST_W5_1592150, P, P, P, P, P>;
    using H_1464DB0 = InnerHook<ST_W5_1464DB0, P, P, P, P, P>;
    using H_1567590 = InnerHook<ST_W5_1567590, P, P, P, P, P>;
    using H_1046FB0 = InnerHook<ST_W5_1046FB0, P, P, P, P, P>;
    using H_1052610 = InnerHook<ST_W5_1052610, P, P, P, P, P>;
    using H_0DCF490 = InnerHook<ST_W5_0DCF490, P, P, P, P, P>;
    using H_094DC80 = InnerHook<ST_W5_094DC80, P, P, P, P, P>;
    using H_0DE5AF0 = InnerHook<ST_W5_0DE5AF0, P, P, P, P, P>;
    using H_102AF20 = InnerHook<ST_W5_102AF20, P, P, P, P, P>;
    using H_08E8F00 = InnerHook<ST_W5_08E8F00, P, P, P, P, P>;
    using H_0B09EA0 = InnerHook<ST_W5_0B09EA0, P, P, P, P, P>;
    using H_16603A0 = InnerHook<ST_W5_16603A0, P, P, P, P, P>;

    w5_skip_0918e00 = (active_mode & feature::queue_eval_fast) != 0;
    const bool ok_0918e00 =
        w5_skip_0918e00 || hook_fn(0x0918e00, H_0918E00::run, H_0918E00::orig);

    return ok_0918e00 &&
           hook_fn(0x0926450, H_0926450::run, H_0926450::orig) &&
           hook_fn(0x0918d90, H_0918D90::run, H_0918D90::orig) &&
           hook_fn(0x0918940, H_0918940::run, H_0918940::orig) &&
           hook_fn(0x0919010, H_0919010::run, H_0919010::orig) &&
           hook_fn(0x09190e0, H_09190E0::run, H_09190E0::orig) &&
           hook_fn(0x0dd0610, H_0DD0610::run, H_0DD0610::orig) &&
           hook_fn(0x0f986c0, H_0F986C0::run, H_0F986C0::orig) &&
           hook_fn(0x0dcdf90, hook_w5_dcdf90, orig_w5_dcdf90) &&
           hook_fn(0x0e8ffe0, H_0E8FFE0::run, H_0E8FFE0::orig) &&
           hook_fn(0x0b614c0, H_0B614C0::run, H_0B614C0::orig) &&
           hook_fn(0x0bd1dc0, H_0BD1DC0::run, H_0BD1DC0::orig) &&
           hook_fn(0x0e87190, H_0E87190::run, H_0E87190::orig) &&
           hook_fn(0x0e869c0, H_0E869C0::run, H_0E869C0::orig) &&
           hook_fn(0x0e891e0, H_0E891E0::run, H_0E891E0::orig) &&
           hook_fn(0x0e8e400, H_0E8E400::run, H_0E8E400::orig) &&
           hook_fn(0x0dbd4b0, H_0DBD4B0::run, H_0DBD4B0::orig) &&
           hook_fn(0x0e00390, H_0E00390::run, H_0E00390::orig) &&
           hook_fn(0x0e968b0, H_0E968B0::run, H_0E968B0::orig) &&
           hook_fn(0x15aef40, H_15AEF40::run, H_15AEF40::orig) &&
           hook_fn(0x1567710, H_1567710::run, H_1567710::orig) &&
           hook_fn(0x1592150, H_1592150::run, H_1592150::orig) &&
           hook_fn(0x1464db0, H_1464DB0::run, H_1464DB0::orig) &&
           hook_fn(0x1567590, H_1567590::run, H_1567590::orig) &&
           hook_fn(0x1046fb0, H_1046FB0::run, H_1046FB0::orig) &&
           hook_fn(0x1052610, H_1052610::run, H_1052610::orig) &&
           hook_fn(0x0dcf490, H_0DCF490::run, H_0DCF490::orig) &&
           hook_fn(0x094dc80, H_094DC80::run, H_094DC80::orig) &&
           hook_fn(0x0de5af0, H_0DE5AF0::run, H_0DE5AF0::orig) &&
           hook_fn(0x102af20, H_102AF20::run, H_102AF20::orig) &&
           hook_fn(0x08e8f00, H_08E8F00::run, H_08E8F00::orig) &&
           hook_fn(0x0b09ea0, H_0B09EA0::run, H_0B09EA0::orig) &&
           hook_fn(0x16603a0, H_16603A0::run, H_16603A0::orig);
}

bool install_w6_hooks(Byte* base, uint64_t active_mode) {
    const bool ok =
        matches(base, 0x0918f80, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x30\x83\x3d\x32\xc9\xb4\x04\x00\x48\x8b") &&
        matches(base, 0x08c60a0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48\x8b\x02\x48\x8b\xf1\x48\x8b\xca") &&
        matches(base, 0x09649b0, "\x4c\x89\x4c\x24\x20\x55\x56\x57\x48\x83\xec\x20\x49\x8b\x00\x48\x8b\xe9\x49\x8b\xc8\x49\x8b\xf0") &&
        matches(base, 0x0990fe0, "\x40\x53\x48\x83\xec\x20\x48\x8b\x01\x48\x8b\xd9\x80\x78\x20\x02\x74\x07\xb8\xff\xff\xff\xff\xeb") &&
        matches(base, 0x08f72b0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48");
    if (!ok) return false;

    using H_0918F80 = InnerHook<ST_W6_0918F80, P, P, P, P, P>;
    using H_08C60A0 = InnerHook<ST_W6_08C60A0, P, P, P, P, P>;
    using H_09649B0 = InnerHook<ST_W6_09649B0, P, P, P, P, P>;
    using H_0990FE0 = InnerHook<ST_W6_0990FE0, P, P, P, P, P>;
    using H_08F72B0 = InnerHook<ST_W6_08F72B0, P, P, P, P, P, P, P>; // 6 args (arg5 = out_ptr, arg6 = tooltip)

    w6_skip_qev2 = (active_mode & feature::queue_eval_fast) != 0;
    const bool ok_qev2 = w6_skip_qev2 || (
        hook_fn(0x08c60a0, H_08C60A0::run, H_08C60A0::orig) &&
        hook_fn(0x09649b0, H_09649B0::run, H_09649B0::orig) &&
        hook_fn(0x08f72b0, H_08F72B0::run, H_08F72B0::orig));

    return ok_qev2 &&
           hook_fn(0x0918f80, H_0918F80::run, H_0918F80::orig) &&
           hook_fn(0x0990fe0, H_0990FE0::run, H_0990FE0::orig);
}

double to_ms(unsigned long long t) noexcept {
    return (static_cast<double>(t) * 1000.0) / static_cast<double>(qpf);
}

struct TaskSnap {
    uintptr_t key = 0;
    unsigned long long calls = 0;
    unsigned long long total = 0;
    unsigned long long yield = 0;
    unsigned long long parallel = 0;
    unsigned long long dtor_wait = 0;
    unsigned long long max_t = 0;
};

struct GapSnap {
    uintptr_t key = 0;
    unsigned long long count = 0;
    unsigned long long gap = 0;
    unsigned long long e2p = 0;
    unsigned long long p2e = 0;
    unsigned long long unsplit = 0;
    unsigned long long max_gap = 0;
};

struct KeySnap {
    uintptr_t key = 0;
    unsigned long long calls = 0;
    unsigned long long ticks = 0;
    unsigned long long max_t = 0;
};

struct CmdSnap {
    unsigned id = 0;
    unsigned long long top_calls = 0;
    unsigned long long nested_calls = 0;
    unsigned long long top_ticks = 0;
    unsigned long long nested_ticks = 0;
    unsigned long long max_top = 0;
};

void write_bucket(FILE* f, size_t bi, const char* tag) {
    const unsigned long long tks =
        bi == 0 ? ticks_seen.load(std::memory_order_relaxed)
                : ticks_in_win.load(std::memory_order_relaxed);
    const long long s_qpc =
        bi == 0 ? first_exec_qpc.load(std::memory_order_relaxed)
                : win_start_qpc.load(std::memory_order_relaxed);
    long long e_qpc =
        bi == 0 ? last_exec_qpc.load(std::memory_order_relaxed)
                : win_end_qpc.load(std::memory_order_relaxed);
    if (bi == 1 && s_qpc > 0 && e_qpc == 0) e_qpc = qpc_now();
    const double wall_ms = (s_qpc > 0 && e_qpc > s_qpc) ? to_ms(static_cast<unsigned long long>(e_qpc - s_qpc)) : 0.0;

    std::fprintf(f, "\n# ================= [%s] ticks=%llu wall_span_ms=%.3f poll_adv=%llu poll_adv_in_exec=%llu map_in_ui_calls=%llu map_other_tid=%llu =================\n",
                 tag, tks, wall_ms,
                 poll_adv_total[bi].load(std::memory_order_relaxed),
                 poll_adv_in_exec[bi].load(std::memory_order_relaxed),
                 stage_stats[bi][ST_MAP_IN_UI].calls.load(std::memory_order_relaxed),
                 map_other_tid_calls[bi].load(std::memory_order_relaxed));

    std::fprintf(f, "\n[%s.stages]\n", tag);
    std::fprintf(f, "stage,calls,total_ms,avg_ms,max_ms\n");
    for (int i = 0; i < (score_profile ? ST_COUNT : ST_W8_LOOP_SELF); ++i) {
        const auto c = stage_stats[bi][i].calls.load(std::memory_order_relaxed);
        const auto t = stage_stats[bi][i].ticks.load(std::memory_order_relaxed);
        const auto m = stage_stats[bi][i].max_ticks.load(std::memory_order_relaxed);
        const double ms = to_ms(t);
        std::fprintf(f, "%s,%llu,%.3f,%.4f,%.3f\n",
                     kStageNames[i], c, ms,
                     c ? ms / static_cast<double>(c) : 0.0, to_ms(m));
    }

    // Between-tick gap buckets by previous tick's last task key
    GapSnap gaps[kMaxGapBuckets]{};
    size_t gn = 0;
    for (size_t i = 0; i < kMaxGapBuckets; ++i) {
        const uintptr_t k = gap_table[i].key.load(std::memory_order_acquire);
        if (!k) continue;
        const auto cnt = gap_table[i].b[bi].count.load(std::memory_order_relaxed);
        if (!cnt) continue;
        gaps[gn++] = GapSnap{
            k == 1ULL ? 0ULL : (k - 2ULL),
            cnt,
            gap_table[i].b[bi].gap_ticks.load(std::memory_order_relaxed),
            gap_table[i].b[bi].exec_to_poll_ticks.load(std::memory_order_relaxed),
            gap_table[i].b[bi].poll_to_exec_ticks.load(std::memory_order_relaxed),
            gap_table[i].b[bi].unsplit_ticks.load(std::memory_order_relaxed),
            gap_table[i].b[bi].max_gap_ticks.load(std::memory_order_relaxed)
        };
    }
    std::sort(gaps, gaps + gn, [](const GapSnap& a, const GapSnap& b) { return a.gap > b.gap; });
    std::fprintf(f, "\n[%s.gap_by_prev_last_task]\n", tag);
    std::fprintf(f, "prev_last_task_key,count,gap_ms,avg_gap_ms,exec_to_poll_ms,poll_to_exec_ms,unsplit_ms,max_gap_ms\n");
    for (size_t i = 0; i < gn; ++i) {
        const double gms = to_ms(gaps[i].gap);
        std::fprintf(f, "0x%llx,%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n",
                     static_cast<unsigned long long>(gaps[i].key),
                     gaps[i].count, gms, gms / static_cast<double>(gaps[i].count),
                     to_ms(gaps[i].e2p), to_ms(gaps[i].p2e),
                     to_ms(gaps[i].unsplit), to_ms(gaps[i].max_gap));
    }

    const auto& pe = poll_early[bi];
    std::fprintf(f, "\n[%s.poll_early_gap]\n", tag);
    std::fprintf(f, "total=%llu queue_busy=%llu pending_10a=%llu pending_any=%llu in_gfx=%llu other=%llu\n",
                 pe.total.load(std::memory_order_relaxed),
                 pe.queue_busy.load(std::memory_order_relaxed),
                 pe.pending_10a.load(std::memory_order_relaxed),
                 pe.pending_any.load(std::memory_order_relaxed),
                 pe.in_gfx.load(std::memory_order_relaxed),
                 pe.other.load(std::memory_order_relaxed));

    // Per-task exact breakdown sorted by total_ticks desc
    TaskSnap tasks[kMaxTasks]{};
    size_t tn = 0;
    for (size_t i = 0; i < kMaxTasks; ++i) {
        const uintptr_t k = task_table[i].key.load(std::memory_order_acquire);
        if (!k) continue;
        const auto c = task_table[i].b[bi].calls.load(std::memory_order_relaxed);
        if (!c) continue;
        tasks[tn++] = TaskSnap{
            k, c,
            task_table[i].b[bi].total_ticks.load(std::memory_order_relaxed),
            task_table[i].b[bi].yield_ticks.load(std::memory_order_relaxed),
            task_table[i].b[bi].parallel_ticks.load(std::memory_order_relaxed),
            task_table[i].b[bi].dtor_wait_ticks.load(std::memory_order_relaxed),
            task_table[i].b[bi].max_ticks.load(std::memory_order_relaxed)
        };
    }
    std::sort(tasks, tasks + tn, [](const TaskSnap& a, const TaskSnap& b) { return a.total > b.total; });
    std::fprintf(f, "\n[%s.tasks]\n", tag);
    std::fprintf(f, "task_key,calls,total_ms,active_ms,yield_ms,parallel_ms,dtor_wait_ms,max_ms\n");
    for (size_t i = 0; i < tn; ++i) {
        const auto& t = tasks[i];
        const unsigned long long paused = t.yield + t.parallel;
        const unsigned long long act = t.total > paused ? (t.total - paused) : 0ULL;
        std::fprintf(f, "0x%llx,%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n",
                     static_cast<unsigned long long>(t.key),
                     t.calls, to_ms(t.total), to_ms(act),
                     to_ms(t.yield), to_ms(t.parallel),
                     to_ms(t.dtor_wait), to_ms(t.max_t));
    }

    // Yield ctor sites (active spans + dtor lock waits)
    std::fprintf(f, "\n[%s.yield_sites]\n", tag);
    std::fprintf(f, "ctor_site,disabled,enabled,released,dtor_calls,span_ms,dtor_wait_ms,max_span_ms\n");
    for (size_t i = 0; i < kYieldSiteCount; ++i) {
        const auto& y = yield_stats[bi][i];
        const auto d = y.disabled.load(std::memory_order_relaxed);
        const auto e = y.enabled.load(std::memory_order_relaxed);
        const auto r = y.released.load(std::memory_order_relaxed);
        const auto dc = y.dtor_calls.load(std::memory_order_relaxed);
        if (!d && !e && !r && !dc) continue;
        if (i < kYieldSiteCount - 1) {
            std::fprintf(f, "0x%llx,%llu,%llu,%llu,%llu,%.3f,%.3f,%.3f\n",
                         static_cast<unsigned long long>(kYieldSites[i]),
                         d, e, r, dc,
                         to_ms(y.span_ticks.load(std::memory_order_relaxed)),
                         to_ms(y.dtor_wait_ticks.load(std::memory_order_relaxed)),
                         to_ms(y.max_span_ticks.load(std::memory_order_relaxed)));
        } else {
            std::fprintf(f, "other,%llu,%llu,%llu,%llu,%.3f,%.3f,%.3f\n",
                         d, e, r, dc,
                         to_ms(y.span_ticks.load(std::memory_order_relaxed)),
                         to_ms(y.dtor_wait_ticks.load(std::memory_order_relaxed)),
                         to_ms(y.max_span_ticks.load(std::memory_order_relaxed)));
        }
    }

    std::fprintf(f, "\n[%s.yield_dtor_ret]\n", tag);
    std::fprintf(f, "dtor_ret,calls,wait_ms,max_wait_ms\n");
    for (size_t i = 0; i < kDtorSiteCount; ++i) {
        const auto c = dtor_ret_stats[bi][i].calls.load(std::memory_order_relaxed);
        if (!c) continue;
        const auto t = dtor_ret_stats[bi][i].ticks.load(std::memory_order_relaxed);
        const auto m = dtor_ret_stats[bi][i].max_ticks.load(std::memory_order_relaxed);
        if (i < kDtorSiteCount - 1) {
            std::fprintf(f, "0x%llx,%llu,%.3f,%.3f\n",
                         static_cast<unsigned long long>(kDtorSites[i]), c, to_ms(t), to_ms(m));
        } else {
            std::fprintf(f, "other,%llu,%.3f,%.3f\n", c, to_ms(t), to_ms(m));
        }
    }

    // Per-command-id QPC histogram (from pace.cpp::on_command 0x1097c70)
    CmdSnap cmds[kMaxCmdIds]{};
    size_t cmdn = 0;
    for (size_t i = 0; i < kMaxCmdIds; ++i) {
        const uintptr_t k = cmd_table[i].key.load(std::memory_order_acquire);
        if (!k) continue;
        const auto tc = cmd_table[i].b[bi].top_calls.load(std::memory_order_relaxed);
        const auto nc = cmd_table[i].b[bi].nested_calls.load(std::memory_order_relaxed);
        if (!tc && !nc) continue;
        cmds[cmdn++] = CmdSnap{
            static_cast<unsigned>(k - 1ULL),
            tc, nc,
            cmd_table[i].b[bi].top_ticks.load(std::memory_order_relaxed),
            cmd_table[i].b[bi].nested_ticks.load(std::memory_order_relaxed),
            cmd_table[i].b[bi].max_top_ticks.load(std::memory_order_relaxed)
        };
    }
    std::sort(cmds, cmds + cmdn, [](const CmdSnap& a, const CmdSnap& b) {
        return (a.top_ticks + a.nested_ticks) > (b.top_ticks + b.nested_ticks);
    });
    std::fprintf(f, "\n[%s.commands]\n", tag);
    std::fprintf(f, "cmd_id,top_calls,nested_calls,top_ms,nested_ms,max_top_ms\n");
    for (size_t i = 0; i < cmdn; ++i) {
        std::fprintf(f, "0x%x,%llu,%llu,%.3f,%.3f,%.3f\n",
                     cmds[i].id, cmds[i].top_calls, cmds[i].nested_calls,
                     to_ms(cmds[i].top_ticks), to_ms(cmds[i].nested_ticks),
                     to_ms(cmds[i].max_top));
    }

    if (inner_hooked) {
        // Top 16 CNPM countries
        KeySnap cs[kMaxCountries]{};
        size_t cn = 0;
        for (size_t i = 0; i < kMaxCountries; ++i) {
            const uintptr_t k = cnpm_countries[i].key.load(std::memory_order_acquire);
            if (!k) continue;
            const auto c = cnpm_countries[i].b[bi].calls.load(std::memory_order_relaxed);
            if (!c) continue;
            cs[cn++] = KeySnap{
                k == 0x1ffffffffULL ? 0xffffffffULL : (k - 1ULL),
                c,
                cnpm_countries[i].b[bi].ticks.load(std::memory_order_relaxed),
                cnpm_countries[i].b[bi].max_ticks.load(std::memory_order_relaxed)
            };
        }
        std::sort(cs, cs + cn, [](const KeySnap& a, const KeySnap& b) { return a.ticks > b.ticks; });
        std::fprintf(f, "\n[%s.cnpm_top16_countries]\n", tag);
        std::fprintf(f, "country_id,calls,total_ms,max_ms\n");
        const size_t clim = cn < 16 ? cn : 16;
        for (size_t i = 0; i < clim; ++i) {
            std::fprintf(f, "%llu,%llu,%.3f,%.3f\n",
                         static_cast<unsigned long long>(cs[i].key),
                         cs[i].calls, to_ms(cs[i].ticks), to_ms(cs[i].max_t));
        }

        // Top 16 CNPM movement types
        KeySnap ts[kMaxTypes]{};
        size_t tyn = 0;
        for (size_t i = 0; i < kMaxTypes; ++i) {
            const uintptr_t k = cnpm_types[i].key.load(std::memory_order_acquire);
            if (!k) continue;
            const auto c = cnpm_types[i].b[bi].calls.load(std::memory_order_relaxed);
            if (!c) continue;
            ts[tyn++] = KeySnap{
                k, c,
                cnpm_types[i].b[bi].ticks.load(std::memory_order_relaxed),
                cnpm_types[i].b[bi].max_ticks.load(std::memory_order_relaxed)
            };
        }
        std::sort(ts, ts + tyn, [](const KeySnap& a, const KeySnap& b) { return a.ticks > b.ticks; });
        std::fprintf(f, "\n[%s.cnpm_top16_types]\n", tag);
        std::fprintf(f, "type_ptr,calls,total_ms,max_ms\n");
        const size_t tlim = tyn < 16 ? tyn : 16;
        for (size_t i = 0; i < tlim; ++i) {
            std::fprintf(f, "0x%llx,%llu,%.3f,%.3f\n",
                         static_cast<unsigned long long>(ts[i].key),
                         ts[i].calls, to_ms(ts[i].ticks), to_ms(ts[i].max_t));
        }

        // Top 16 AI action types
        KeySnap as[kMaxAiActions]{};
        size_t an = 0;
        for (size_t i = 0; i < kMaxAiActions; ++i) {
            const auto c = ai_action_stats[bi][i].calls.load(std::memory_order_relaxed);
            if (!c) continue;
            as[an++] = KeySnap{
                i, c,
                ai_action_stats[bi][i].ticks.load(std::memory_order_relaxed),
                ai_action_stats[bi][i].max_ticks.load(std::memory_order_relaxed)
            };
        }
        std::sort(as, as + an, [](const KeySnap& a, const KeySnap& b) { return a.ticks > b.ticks; });
        std::fprintf(f, "\n[%s.ai_top16_actions]\n", tag);
        std::fprintf(f, "action_type,calls,total_ms,max_ms\n");
        const size_t alim = an < 16 ? an : 16;
        for (size_t i = 0; i < alim; ++i) {
            std::fprintf(f, "%llu,%llu,%.3f,%.3f\n",
                         static_cast<unsigned long long>(as[i].key),
                         as[i].calls, to_ms(as[i].ticks), to_ms(as[i].max_t));
        }
    }
}
} // namespace

ScoreTimer::ScoreTimer(ScoreBatch::Slot s, ScoreBatch::Slot d) noexcept
    : slot(s), detail(d), before(tls_score.enter(s, d)), start(qpc_now()) {}

ScoreTimer::~ScoreTimer() {
    if (!tls_score.leave(slot, before, pos_dt(start, qpc_now()), detail)) return;
    // Share one window decision and publish once per outermost call.
    constexpr int stages[] = {ST_I_166B2D0, ST_I_164D390, ST_W8_LOOP_SELF, ST_W8_EVAL_SELF,
                              ST_W8_SCORE_QUEUE, ST_W8_SCORE_INVESTOR, ST_W8_OTHER_QUEUE, ST_W8_OTHER_INVESTOR,
                              ST_W8_DOMESTIC, ST_W8_FOREIGN, ST_W8_KIND0, ST_W8_KIND1, ST_W8_KIND2,
                              ST_W8_CHECK, ST_W8_REPEAT, ST_W8_CHANGED,
                              ST_W8_ESTIMATE, ST_W8_ESTIMATE_EMPTY, ST_W8_MARKET_INIT, ST_W8_MARKET_DIRECT,
                              ST_W8_NEED_DELTA};
    static_assert(std::size(stages) == ScoreBatch::count);
    const int buckets = in_window_now() ? 2 : 1;
    for (int i = 0; i < ScoreBatch::count; ++i) {
        auto& s = tls_score.samples[i];
        if (!s.calls) continue;
        for (int b = 0; b < buckets; ++b) {
            auto& dst = stage_stats[b][stages[i]];
            dst.calls.fetch_add(s.calls, std::memory_order_relaxed);
            dst.ticks.fetch_add(s.ticks, std::memory_order_relaxed);
            update_max(dst.max_ticks, s.max_ticks);
        }
        s = {};
    }
}

long long record_graphics_enter() noexcept {
    const long long t0 = qpc_now();
    in_gfx_atomic.store(true, std::memory_order_release);
    gfx_thread_id.store(GetCurrentThreadId(), std::memory_order_relaxed);
    tls_in_gfx = true;
    tls_gfx_start_qpc = t0;
    tls_gfx_saw_lock_acq = false;
    tls_gfx_lock_acq_qpc = 0;
    tls_gfx_post_unlock_qpc = 0;
    tls_gfx_ui_in_lock = 0;
    return t0;
}

void record_graphics_exit(long long t0) noexcept {
    const long long t1 = qpc_now();
    const bool w = in_window_now();
    const unsigned long long total = pos_dt(t0, t1);
    record_stage(ST_GFX_TOTAL, total, w);
    if (tls_gfx_post_unlock_qpc > 0) {
        record_stage(ST_POST_UNLOCK, pos_dt(tls_gfx_post_unlock_qpc, t1), w);
    }
    if (tls_gfx_lock_acq_qpc > 0) {
        // Defensive: unlock was not seen on expected call site
        record_stage(ST_LOCK_HELD, pos_dt(tls_gfx_lock_acq_qpc, t1), w);
    }
    in_gfx_atomic.store(false, std::memory_order_release);
    tls_in_gfx = false;
    tls_gfx_start_qpc = 0;
    tls_gfx_saw_lock_acq = false;
    tls_gfx_lock_acq_qpc = 0;
    tls_gfx_post_unlock_qpc = 0;
    tls_gfx_ui_in_lock = 0;
}

long long record_command_enter() noexcept {
    return qpc_now();
}

void record_command_exit(unsigned id, int nested, long long t0) noexcept {
    const long long t1 = qpc_now();
    const unsigned long long dt = pos_dt(t0, t1);
    const bool w = in_window_now();
    const uintptr_t key = static_cast<uintptr_t>(id) + 1ULL;
    if (CmdEntry* ce = lookup_or_claim<CmdEntry, kCmdMask>(cmd_table, key, cmd_overflow)) {
        auto add_cmd = [&](CmdBucket& cb) noexcept {
            if (nested) {
                cb.nested_calls.fetch_add(1, std::memory_order_relaxed);
                cb.nested_ticks.fetch_add(dt, std::memory_order_relaxed);
            } else {
                cb.top_calls.fetch_add(1, std::memory_order_relaxed);
                cb.top_ticks.fetch_add(dt, std::memory_order_relaxed);
                update_max(cb.max_top_ticks, dt);
            }
        };
        add_cmd(ce->b[0]);
        if (w) add_cmd(ce->b[1]);
    }
    if (id != 0x308a && id != 0x5b22 &&
        first_nontick_count.load(std::memory_order_relaxed) < kMaxFirstCmds && image) {
        const auto* app = load<const Byte*>(image + 0x5c70d70);
        if (app && load<int32_t>(app + 0x588) == 4) {
            const unsigned slot = first_nontick_count.fetch_add(1, std::memory_order_relaxed);
            if (slot < kMaxFirstCmds) {
                const auto* logic = load<const Byte*>(app + 0x608);
                auto& e = first_nontick_cmds[slot];
                e.id = id;
                e.nested = nested;
                e.first_start_pending = (!logic || load<uint8_t>(logic + 0x150) != 0) ? 1u : 0u;
                e.tick_date = logic ? load<int32_t>(logic + 8) : 0;
                e.ticks_seen_snap = ticks_seen.load(std::memory_order_relaxed);
                e.dt_ticks = dt;
                e.t0_qpc = t0;
                e.ready.store(1, std::memory_order_release);
            }
        }
    }
}

void record_poll_advance(long long qpc) noexcept {
    const bool w = in_window_now();
    poll_adv_total[0].fetch_add(1, std::memory_order_relaxed);
    if (w) poll_adv_total[1].fetch_add(1, std::memory_order_relaxed);
    if (in_exec_atomic.load(std::memory_order_acquire)) {
        poll_adv_in_exec[0].fetch_add(1, std::memory_order_relaxed);
        if (w) poll_adv_in_exec[1].fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const long long le = exec_end_qpc.load(std::memory_order_acquire);
    if (le > 0 && qpc >= le) {
        long long expected = 0;
        first_poll_after_exec_qpc.compare_exchange_strong(expected, qpc, std::memory_order_acq_rel);
    }
}

void record_poll_no_advance(bool queue_busy, bool pending_10a) noexcept {
    if (in_exec_atomic.load(std::memory_order_acquire)) return;
    if (exec_end_qpc.load(std::memory_order_acquire) <= 0) return;
    if (first_poll_after_exec_qpc.load(std::memory_order_acquire) != 0) return;
    const bool in_g = in_gfx_atomic.load(std::memory_order_relaxed);
    const bool w = in_window_now();
    auto add_pe = [&](PollEarlyStats& pe) noexcept {
        pe.total.fetch_add(1, std::memory_order_relaxed);
        if (queue_busy) pe.queue_busy.fetch_add(1, std::memory_order_relaxed);
        else if (pending_10a) pe.pending_10a.fetch_add(1, std::memory_order_relaxed);
        if (pending_10a) pe.pending_any.fetch_add(1, std::memory_order_relaxed);
        if (in_g) pe.in_gfx.fetch_add(1, std::memory_order_relaxed);
        if (!queue_busy && !pending_10a && !in_g) pe.other.fetch_add(1, std::memory_order_relaxed);
    };
    add_pe(poll_early[0]);
    if (w) add_pe(poll_early[1]);
}

void record_yield_begin_enter(uintptr_t site, unsigned char enabled,
                              unsigned char /*limited*/) noexcept {
    const size_t si = yield_site_idx(site);
    const bool w = in_window_now();
    if (enabled) {
        yield_stats[0][si].enabled.fetch_add(1, std::memory_order_relaxed);
        if (w) yield_stats[1][si].enabled.fetch_add(1, std::memory_order_relaxed);
    } else {
        yield_stats[0][si].disabled.fetch_add(1, std::memory_order_relaxed);
        if (w) yield_stats[1][si].disabled.fetch_add(1, std::memory_order_relaxed);
    }
    tls_pending_yield = PendingYield{site, qpc_now()};
    tls_has_pending_yield = true;
}

void record_yield_begin_exit(uintptr_t site, unsigned char active_flag) noexcept {
    const long long t0 =
        (tls_has_pending_yield && tls_pending_yield.site == site) ? tls_pending_yield.t0 : qpc_now();
    tls_has_pending_yield = false;
    if (active_flag != 1) return;
    const size_t si = yield_site_idx(site);
    const bool w = in_window_now();
    yield_stats[0][si].released.fetch_add(1, std::memory_order_relaxed);
    if (w) yield_stats[1][si].released.fetch_add(1, std::memory_order_relaxed);
    if (tls_yield_sp < kMaxYieldDepth) {
        tls_yield_stack[tls_yield_sp++] = PendingYield{site, t0};
    }
    if (tls_in_task) {
        if (is_parallel_site(site)) {
            if (tls_task_par_depth++ == 0) tls_task_par_start = t0;
        } else {
            if (tls_task_render_depth++ == 0) tls_task_yield_start = t0;
        }
    }
}

long long record_map_enter() noexcept {
    if (tls_map_depth++ == 0) tls_cities_in_map = 0;
    return qpc_now();
}

void record_map_exit(long long t0) noexcept {
    const long long t1 = qpc_now();
    if (tls_map_depth <= 0) return;
    if (--tls_map_depth == 0) {
        const unsigned long long total = pos_dt(t0, t1);
        const unsigned long long excl =
            total > tls_cities_in_map ? (total - tls_cities_in_map) : 0ULL;
        const bool w = in_window_now();
        record_stage(ST_MAP_TOTAL, total, w);
        record_stage(ST_MAP_EXCL, excl, w);
        const DWORD gtid = gfx_thread_id.load(std::memory_order_relaxed);
        if (gtid != 0 && GetCurrentThreadId() != gtid) {
            map_other_tid_calls[0].fetch_add(1, std::memory_order_relaxed);
            if (w) map_other_tid_calls[1].fetch_add(1, std::memory_order_relaxed);
        }
        if (tls_ui_depth > 0) {
            tls_map_in_ui += total;
            record_stage(ST_MAP_IN_UI, total, w);
        } else if (tls_in_gfx && tls_gfx_post_unlock_qpc > 0) {
            record_stage(ST_MAP_IN_POST_UNLOCK, total, w);
        } else {
            record_stage(ST_MAP_OUT_UI, total, w);
        }
    }
}

bool prepare(unsigned char* base, bool enabled, bool hook_inner_stages, uint64_t active_mode) {
    mp_gui_diag::week_task.image_size = 0;
    if (!enabled) {
        active.store(false, std::memory_order_release);
        if (schedule_trace::enabled) {
            image = base;
            return base && profiling::task_signature(base) && profiling::install_task(base, hook_task_exec, orig_task_exec);
        }
        if (!mp_gui_diag::week_tasks_enabled(active_mode)) return true;
        MODULEINFO info{};
        image = base;
        if (!base || !profiling::task_signature(base) ||
            !K32GetModuleInformation(GetCurrentProcess(), reinterpret_cast<HMODULE>(base), &info, sizeof(info)) ||
            !info.SizeOfImage || !profiling::install_task(base, hook_task_exec, orig_task_exec)) return false;
        mp_gui_diag::week_task.image_size = info.SizeOfImage;
        return updateai_commit_probe::prepare_phases(base, info.SizeOfImage, active_mode);
    }
    LARGE_INTEGER freq;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;
    image = base;
    qpf = freq.QuadPart;
    prepare_qpc = qpc_now();
    lock_hook_skipped = false;
    parse_window_env();

    auto skip_access_env = []() noexcept -> bool {
        char buf[8]{};
        const DWORD n = GetEnvironmentVariableA("V3PERF_SKIP_ACCESS_HOOKS", buf, sizeof(buf));
        return n == 1u && buf[0] == '1';
    };
    auto access_claimed = [](const void* target) noexcept -> bool {
        V3MF_HookInfo info{};
        info.struct_size = sizeof(info);
        return v3_hook_query(target, &info) == V3MF_OK;
    };
    auto try_hook_access = [&]<size_t N, class Fn>(size_t rva, const char (&sig)[N],
                                                   Fn detour, Fn& orig) noexcept -> bool {
        if (skip_access_env()) {
            lock_hook_skipped = true;
            char detail[96]{};
            std::snprintf(detail, sizeof(detail), "rva=0x%zx cause=env_skip", rva);
            v3::diag::mirror_to_host_log(v3::diag::kHostLogWarn, "wall_profile",
                                         "access_hook_skipped", 0, detail);
            return true;
        }
        if (access_claimed(base + rva)) {
            lock_hook_skipped = true;
            char detail[96]{};
            std::snprintf(detail, sizeof(detail), "rva=0x%zx cause=already_claimed", rva);
            v3::diag::mirror_to_host_log(v3::diag::kHostLogWarn, "wall_profile",
                                         "access_hook_skipped", 0, detail);
            return true;
        }
        if (!matches(base, rva, sig)) return false;
        const MH_STATUS st = MH_CreateHook(base + rva, reinterpret_cast<void*>(detour),
                                           reinterpret_cast<void**>(&orig));
        if (st == MH_OK) return true;
        if (st == MH_ERROR_ALREADY_CREATED) {
            lock_hook_skipped = true;
            char detail[96]{};
            std::snprintf(detail, sizeof(detail), "rva=0x%zx cause=already_created", rva);
            v3::diag::mirror_to_host_log(v3::diag::kHostLogWarn, "wall_profile",
                                         "access_hook_skipped", 0, detail);
            return true;
        }
        return false;
    };

    const bool core_sigs =
        matches(base, 0x239d620, "\x48\x8b\xc4\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x18\xff") &&
        matches(base, 0x293f1b0, "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec") &&
        matches(base, 0x2522b70, "\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x98\xef\xff") &&
        profiling::tick_signature(base) &&
        matches(base, 0x147bcd0, "\x48\x83\xec\x28\x80\x39\x00\x48\x89\x5c\x24\x38\x48\x8b\xd9\x0f\x84\xdb\x00\x00\x00\x48\x8b\x41") &&
        matches(base, 0x23dc8fd, "\xe8\x3e\x2f\x2d\x01") &&
        matches(base, 0x23dc943, "\xe8\x08\x30\x2d\x01") &&
        matches(base, 0x23dc934, "\xff\x50\x10") &&
        matches(base, 0x282ae7a, "\xe8\x31\x43\x11\x00") &&
        matches(base, 0x239e89f, "\xe8\xcc\x42\x18\x00") &&
        profiling::task_signature(base);
    if (!core_sigs) return false;

    const bool core_hooks =
        try_hook_access(0x36af840, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\xc6\x01\x00\x48\x8d\x05\x74\x60\xdb\x01\x48\x89\x41\x08",
                        hook_lock_acq, orig_lock_acq) &&
        try_hook_access(0x36af950, "\x40\x53\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\x0d\x10\x14\x5c\x02\x48\x8b\x01\x80\x7b\x20\x00\x74",
                        hook_lock_rel, orig_lock_rel) &&
        hook_fn(0x239d620, hook_update_ui, orig_update_ui) &&
        hook_fn(0x293f1b0, hook_cities, orig_cities) &&
        hook_fn(0x2522b70, hook_markers, orig_markers) &&
        profiling::install_tick(base, hook_on_execute, orig_on_execute) &&
        profiling::install_task(base, hook_task_exec, orig_task_exec) &&
        hook_fn(0x147bcd0, hook_yield_dtor, orig_yield_dtor);
    if (!core_hooks) return false;
    if (!install_ui_hooks(base, active_mode)) return false;
    if (!install_w4_hooks(base, active_mode)) return false;
    if (!install_w5_hooks(base, active_mode)) return false;
    if (!install_w6_hooks(base, active_mode)) return false;

    wchar_t inner[2]{};
    score_profile = GetEnvironmentVariableW(L"V3PERF_INNER_HOOKS", inner, 2) == 1 && inner[0] == L'1';
    if ((hook_inner_stages || score_profile) && !install_score_hooks(base)) return false;
    if (hook_inner_stages) {
        if (!install_inner_hooks(base)) return false;
        inner_hooked = true;
    }
    active.store(true, std::memory_order_release);
    return true;
}

void flush(const wchar_t* path) {
    if (!active.load(std::memory_order_acquire) || !path || !path[0] || qpf <= 0) return;
    std::wstring tmp = std::wstring(path) + L".tmp";

    FILE* f = _wfopen(tmp.c_str(), L"w");
    if (!f) return;

    std::fprintf(f, "# wall_profile qpf=%lld inner_hooks=%d inner_skip_167fca0=%d ui_skip_38cfe00=%d w4_skip_0cc14c0=%d w5_skip_0918e00=%d w6_skip_qev2=%d lock_hook_skipped=%d win=%llu,%llu task_ovf=%llu gap_ovf=%llu cmd_ovf=%llu cnpm_country_ovf=%llu cnpm_type_ovf=%llu\n",
                 qpf, (inner_hooked || score_profile) ? 1 : 0, inner_skip_167fca0 ? 1 : 0, ui_skip_38cfe00 ? 1 : 0, w4_skip_0cc14c0 ? 1 : 0, w5_skip_0918e00 ? 1 : 0, w6_skip_qev2 ? 1 : 0, lock_hook_skipped ? 1 : 0, win_start, win_end,
                 task_overflow.load(std::memory_order_relaxed),
                 gap_overflow.load(std::memory_order_relaxed),
                 cmd_overflow.load(std::memory_order_relaxed),
                 cnpm_country_overflow.load(std::memory_order_relaxed),
                 cnpm_type_overflow.load(std::memory_order_relaxed));

    if (score_profile) std::fprintf(f, "# w8_score=1 full_inner=%d\n", inner_hooked ? 1 : 0);
    write_bucket(f, 0, "all");
    if (win_start > 0 || win_end < 999999) {
        write_bucket(f, 1, "window");
    }

    const unsigned n_first = first_nontick_count.load(std::memory_order_relaxed);
    const unsigned lim = n_first < kMaxFirstCmds ? n_first : static_cast<unsigned>(kMaxFirstCmds);
    std::fprintf(f, "\n[first_nontick_cmds]\n");
    std::fprintf(f, "idx,cmd_id,nested,first_start_pending,tick_date,ticks_seen,dt_ms,t_rel_ms\n");
    for (unsigned i = 0; i < lim; ++i) {
        const auto& e = first_nontick_cmds[i];
        if (!e.ready.load(std::memory_order_acquire)) continue;
        const double rel_ms = prepare_qpc > 0 ? to_ms(pos_dt(prepare_qpc, e.t0_qpc)) : 0.0;
        std::fprintf(f, "%u,0x%x,%d,%u,%d,%llu,%.3f,%.3f\n",
                     i, e.id, e.nested, static_cast<unsigned>(e.first_start_pending),
                     e.tick_date, e.ticks_seen_snap, to_ms(e.dt_ticks), rel_ms);
    }

    v3::queue_eval_fast::dump_profile(f);

    std::fclose(f);
    MoveFileExW(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING);
}

} // namespace v3::wall_profile
#endif
