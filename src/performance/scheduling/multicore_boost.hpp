#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "mp_state.hpp"

namespace v3::multicore_boost {

// Matches the 32-byte parallel range descriptor used by 0xe12500 / 0xe12690 / 0xe12840.
struct TradeRangeDesc {
    std::uintptr_t reserved0;
    std::int32_t reserved8;
    std::int32_t begin;   // +0x0c (matches 0xe12523: mov ebx, [rcx+0x0c])
    std::int32_t end;     // +0x10 (matches 0xe12526: mov esi, [rcx+0x10])
    std::int32_t workers; // +0x14
    std::int32_t grain;   // +0x18
    std::int32_t mode;    // +0x1c
};
static_assert(sizeof(TradeRangeDesc) == 0x20, "TradeRangeDesc must be 32 bytes");
static_assert(offsetof(TradeRangeDesc, begin) == 0x0c);
static_assert(offsetof(TradeRangeDesc, end) == 0x10);
static_assert(offsetof(TradeRangeDesc, workers) == 0x14);
static_assert(offsetof(TradeRangeDesc, grain) == 0x18);
static_assert(offsetof(TradeRangeDesc, mode) == 0x1c);

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
inline constexpr std::uintptr_t kRvaTradeBatch1 = 0xe12500u;
inline constexpr std::uintptr_t kRvaTradeBatch2 = 0xe12690u;
inline constexpr std::uintptr_t kRvaTradeBatch2CallSite = 0xde15eeu;
inline constexpr std::uintptr_t kRvaTradeBatch2ModeCmp = 0xe126c1u;
inline constexpr std::uintptr_t kRvaTradeBatch3 = 0xe12840u;
inline constexpr std::uintptr_t kRetTradeBatch1 = 0xde0a26u;
inline constexpr std::uintptr_t kRetTradeBatch2 = 0xde15f3u;
inline constexpr std::uintptr_t kRetTradeBatch3 = 0xde17a5u;

inline constexpr std::uintptr_t kRvaTickTaskSplit = 0x147f100u;
inline constexpr std::uintptr_t kRvaSubmitOutliers = 0x14afff0u;
inline constexpr std::uintptr_t kRetSubmitOutliers = 0x147f763u;
inline constexpr std::uintptr_t kRvaOutliersPtr = 0x5d0b7b8u;
inline constexpr std::uintptr_t kRvaOutliersCount = 0x5d0b7c4u;
inline constexpr std::uintptr_t kRvaUpdateAiCbVtbl = 0x479c568u;
inline constexpr std::uintptr_t kRvaUpdateAiWorkerFn = 0x16e1e40u;
inline constexpr std::uintptr_t kRvaUpdateEmpCbVtbl = 0x470b618u;

inline constexpr std::uintptr_t kRvaPoolCtor = 0x3e1f7d0u;
inline constexpr std::uintptr_t kRvaSpawnWorkers = 0x3e20b40u;
inline constexpr std::uintptr_t kRetSpawnNormal = 0x3e1fac8u;
inline constexpr std::uintptr_t kRetSpawnBelowNormal = 0x3e1fae0u;
inline constexpr std::uintptr_t kRvaSchedulerPtr = 0x5ca4530u;
inline constexpr std::uintptr_t kRvaParkWorker = 0x3e1f490u;
inline constexpr std::uintptr_t kRetParkWorker = 0x3e2112au;

inline constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;

inline constexpr std::size_t kPoolNormalOffset = 0x3c0u;
inline constexpr std::size_t kSlotStride = 0xa0u;
inline constexpr std::uint32_t kMaxPoolWorkers = 64u;
inline constexpr int kMinTradeGrain = 4;
inline constexpr int kDefaultStateTradesInlineMax = 4;
inline constexpr int kMaxStateTradesInlineMax = 64;
inline constexpr int kMinPoolWorkers = 4;
inline constexpr unsigned kDefaultSpinParkUs = 0u;
inline constexpr unsigned kMaxSpinParkUs = 200u;

inline bool env_enabled(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

// pool_rebalance alters worker pool counts at startup (before mp_role is known)
// and widened 12,6->14,4 triggered earlier tick=3288 OOS in V3DEFVER1. Keep OFF
// by default; enable only on explicit V3PERF_POOL_REBALANCE=1, or explicit
// V3PERF_TASK_N / V3PERF_TASK_BN without V3PERF_POOL_REBALANCE=0.
inline bool pool_rebalance_enabled(const char* env_rebal,
                                   bool has_task_n,
                                   bool has_task_bn) noexcept {
    if (env_rebal != nullptr && env_rebal[0] == '0' && env_rebal[1] == '\0') return false;
    if (env_rebal != nullptr && env_rebal[0] == '1' && env_rebal[1] == '\0') return true;
    return has_task_n || has_task_bn;
}

// Trade-grain refinement and AI outlier LPT reordering alter parallel execution order
// (and ai_lpt depends on local machine EMA timings), so restrict strictly to single-player.
inline bool is_sp_role(std::uint8_t role) noexcept {
    return role == 0u;
}

inline int parse_bounded_int(const char* value, int lo, int hi) noexcept {
    if (!value || value[0] == '\0') return -1;
    std::uint64_t acc = 0;
    for (std::size_t i = 0; value[i] != '\0'; ++i) {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        if (ch < '0' || ch > '9') return -1;
        acc = acc * 10u + static_cast<std::uint64_t>(ch - '0');
        if (acc > static_cast<std::uint64_t>(hi)) return -1;
    }
    const int parsed = static_cast<int>(acc);
    return parsed >= lo ? parsed : -1;
}

inline unsigned parse_spin_park_us(const char* value) noexcept {
    if (!value || value[0] == '\0') return kDefaultSpinParkUs;
    const int parsed = parse_bounded_int(value, 0, static_cast<int>(kMaxSpinParkUs));
    return parsed >= 0 ? static_cast<unsigned>(parsed) : kDefaultSpinParkUs;
}

inline int parse_state_trades_inline_max(const char* value) noexcept {
    if (!value || value[0] == '\0') return kDefaultStateTradesInlineMax;
    const int parsed = parse_bounded_int(value, 0, kMaxStateTradesInlineMax);
    return parsed >= 0 ? parsed : kDefaultStateTradesInlineMax;
}

// Triggers UpdateStateTrades batch2's native inline loop (0xe126c1 -> 0xe12800..0xe1281e)
// when end - begin <= inline_max. Keep the native dispatch in multiplayer.
inline bool should_inline_trade_batch2(const TradeRangeDesc& d,
                                       int inline_max,
                                       std::uint8_t role) noexcept {
    if (inline_max <= 0 || !is_sp_role(role) || d.mode == 3 || d.begin >= d.end) return false;
    const std::int64_t n = static_cast<std::int64_t>(d.end) - static_cast<std::int64_t>(d.begin);
    return n <= static_cast<std::int64_t>(inline_max);
}

enum class TradeBatch2Bucket : std::size_t {
    n1 = 0,
    n2 = 1,
    n3_4 = 2,
    n5_plus = 3,
    count = 4,
};

inline bool trade_scope_hooks_complete(bool h0, bool h1, bool h2) noexcept {
    return h0 && h1 && h2;
}

inline TradeBatch2Bucket classify_trade_batch2_bucket(std::int64_t n) noexcept {
    if (n <= 1) return TradeBatch2Bucket::n1;
    if (n == 2) return TradeBatch2Bucket::n2;
    if (n <= 4) return TradeBatch2Bucket::n3_4;
    return TradeBatch2Bucket::n5_plus;
}

// Refines dynamic lock-xadd chunk size to ~1/4 (floor kMinTradeGrain = 4, never 1)
// while leaving worker count and job count untouched.
inline int refine_trade_grain(const TradeRangeDesc& d) noexcept {
    if (d.begin >= d.end || d.mode == 3 || d.workers <= 1 || d.grain <= kMinTradeGrain)
        return d.grain;
    const int refined = d.grain / 4;
    return refined > kMinTradeGrain ? refined : kMinTradeGrain;
}

// Strictly whitelists UpdateAI callback vtable; rejects UpdateEmployment and all others.
inline bool is_lpt_whitelisted_vtbl(std::uintptr_t vtbl_abs, std::uintptr_t image_base) noexcept {
    return vtbl_abs == image_base + kRvaUpdateAiCbVtbl &&
           vtbl_abs != image_base + kRvaUpdateEmpCbVtbl;
}

// Sorts outlier indices in-place by descending historical cost, ascending orig_idx on ties.
// Returns false without mutating outliers if any index is out of bounds.
inline bool sort_outliers_lpt(std::int32_t* outliers, int count,
                              const std::int32_t* costs, std::size_t cost_len) noexcept {
    if (!outliers || !costs || count < 2 || cost_len == 0) return false;
    for (int i = 0; i < count; ++i) {
        if (outliers[i] < 0 || static_cast<std::size_t>(outliers[i]) >= cost_len)
            return false;
    }
    std::sort(outliers, outliers + count, [costs](std::int32_t a, std::int32_t b) noexcept {
        if (costs[a] != costs[b]) return costs[a] > costs[b];
        return a < b;
    });
    return true;
}

struct PoolCounts {
    int n = 4;
    int bn = 4;
};

// Mirrors 0x3e1f7d0's exact float formula (0x4b32008 = 0.8f, 0x4b31fc4 = 0.4f).
inline PoolCounts compute_vanilla_pool_counts(int ctor_arg, unsigned hw_threads) noexcept {
    const int hw = static_cast<int>(hw_threads ? (hw_threads < 4u ? 4u : hw_threads) : 4u);
    int b = (ctor_arg == -1) ? (hw - 1) : ctor_arg;
    if (b < 4) b = 4;
    if (b > hw) b = hw;
    const float fb = static_cast<float>(b);

    const float fn = fb * 0.8f;
    int tn = static_cast<int>(fn);
    int n = tn + (fn > static_cast<float>(tn) ? 1 : 0);

    const float fbn = fb * 0.4f;
    int tbn = static_cast<int>(fbn);
    int bn = tbn - (static_cast<float>(tbn) > fbn ? 1 : 0);

    const int cap = hw < static_cast<int>(kMaxPoolWorkers) ? hw : static_cast<int>(kMaxPoolWorkers);
    n = std::clamp(n, kMinPoolWorkers, cap);
    bn = std::clamp(bn, kMinPoolWorkers, cap);
    return {n, bn};
}

// Rebalances excess BN (> 4) quota into the critical-path N pool without oversubscribing.
// Explicit env overrides (opt_n / opt_bn > 0) are clamped to [4, min(64, max(4, hw))].
inline PoolCounts compute_pool_rebalance(int orig_n, int orig_bn, unsigned hw_threads,
                                         int opt_n = 0, int opt_bn = 0) noexcept {
    const int hw = static_cast<int>(hw_threads ? (hw_threads < 4u ? 4u : hw_threads) : 4u);
    const int cap = hw < static_cast<int>(kMaxPoolWorkers) ? hw : static_cast<int>(kMaxPoolWorkers);
    const int safe_n = std::clamp(orig_n, kMinPoolWorkers, cap);
    const int safe_bn = std::clamp(orig_bn, kMinPoolWorkers, cap);

    if (opt_n <= 0 && opt_bn <= 0) {
        const int shift = safe_bn > kMinPoolWorkers ? (safe_bn - kMinPoolWorkers) : 0;
        const int new_n = std::min(safe_n + shift, cap);
        const int leftover = (safe_n + shift) - new_n;
        const int new_bn = std::clamp(kMinPoolWorkers + leftover, kMinPoolWorkers, safe_bn);
        return {new_n, new_bn};
    }

    const int new_n = opt_n > 0 ? std::clamp(opt_n, kMinPoolWorkers, cap) : safe_n;
    int new_bn = opt_bn > 0 ? std::clamp(opt_bn, kMinPoolWorkers, cap) : safe_bn;
    if (opt_n > 0 && opt_bn <= 0 && new_n + new_bn > cap) {
        new_bn = std::max(kMinPoolWorkers, cap - new_n);
    }
    return {new_n, new_bn};
}

inline bool ring_non_empty(const unsigned char* head_ptr,
                           const unsigned char* tail_ptr) noexcept {
    const std::uint32_t head = __atomic_load_n(
        reinterpret_cast<const std::uint32_t*>(head_ptr), __ATOMIC_ACQUIRE);
    const std::uint32_t tail = __atomic_load_n(
        reinterpret_cast<const std::uint32_t*>(tail_ptr), __ATOMIC_ACQUIRE);
    return static_cast<std::int32_t>(head - tail) > 0;
}

inline bool normal_queue_has_work(const unsigned char* worker,
                                  const unsigned char* n_queue) noexcept {
    // Only inspect private and shared work rings. n_queue+0x40 is the active
    // worker count (>= 1 while any sibling runs a task), NOT pending work.
    if (ring_non_empty(worker + 0x100u, worker + 0x140u)) return true;
    const auto* shared = __atomic_load_n(
        reinterpret_cast<const unsigned char* const*>(n_queue + 0x298u), __ATOMIC_ACQUIRE);
    return shared && ring_non_empty(shared + 0x80u, shared + 0xc0u);
}

enum class ParkSpinResult : std::uint8_t {
    call_orig_park = 0, // timer expired or slot state==2 must be cleared under mutex
    wake_early = 1,     // incoming work or shutdown flag observed while slot state!=2
};

// Validates slot belongs to the N pool (+0x3c0) and performs a bounded QPC spin.
// Returns call_orig_park whenever state==2 or the timeout expires.
template <typename NowFn, typename PauseFn>
inline ParkSpinResult spin_before_park_loop(const unsigned char* slot,
                                            const unsigned char* worker,
                                            const unsigned char* n_queue,
                                            long long spin_ticks,
                                            NowFn&& now_fn,
                                            PauseFn&& pause_fn) noexcept {
    if (__atomic_load_n(slot + 0x98u, __ATOMIC_ACQUIRE) == 2u)
        return ParkSpinResult::call_orig_park;
    if (__atomic_load_n(worker + 0x13u, __ATOMIC_ACQUIRE) == 2u)
        return ParkSpinResult::wake_early;
    if (normal_queue_has_work(worker, n_queue))
        return ParkSpinResult::wake_early;
    if (spin_ticks <= 0)
        return ParkSpinResult::call_orig_park;

    const long long deadline = now_fn() + spin_ticks;
    for (;;) {
        for (int i = 0; i < 8; ++i) {
            pause_fn();
            if (__atomic_load_n(slot + 0x98u, __ATOMIC_ACQUIRE) == 2u)
                return ParkSpinResult::call_orig_park;
            if (__atomic_load_n(worker + 0x13u, __ATOMIC_ACQUIRE) == 2u)
                return ParkSpinResult::wake_early;
            if (normal_queue_has_work(worker, n_queue))
                return ParkSpinResult::wake_early;
        }
        if (now_fn() >= deadline)
            return ParkSpinResult::call_orig_park;
    }
}

// Resolves (n_queue, worker) iff slot belongs to the scheduler's N pool (+0x3c0).
inline bool resolve_normal_pool_worker(const unsigned char* pool,
                                       const unsigned char* slot,
                                       const unsigned char*& out_queue,
                                       const unsigned char*& out_worker) noexcept {
    if (!pool || !slot) return false;
    const unsigned char* const n_queue = pool + kPoolNormalOffset;
    const unsigned char* const n_slots = __atomic_load_n(
        reinterpret_cast<const unsigned char* const*>(n_queue), __ATOMIC_ACQUIRE);
    const std::uint32_t n_count = __atomic_load_n(
        reinterpret_cast<const std::uint32_t*>(n_queue + 0x18u), __ATOMIC_ACQUIRE);
    if (!n_slots || n_count == 0 || n_count > kMaxPoolWorkers) return false;
    const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(slot);
    const std::uintptr_t base_s = reinterpret_cast<std::uintptr_t>(n_slots);
    if (s < base_s) return false;
    const std::uintptr_t diff = s - base_s;
    if ((diff % kSlotStride) != 0) return false;
    const std::size_t idx = diff / kSlotStride;
    if (idx >= n_count) return false;
    const unsigned char* const worker = __atomic_load_n(
        reinterpret_cast<const unsigned char* const*>(n_queue + 0x88u + idx * 8u),
        __ATOMIC_ACQUIRE);
    if (!worker) return false;
    if (__atomic_load_n(reinterpret_cast<const std::uint32_t*>(worker + 0x3cu),
                        __ATOMIC_ACQUIRE) != 1u)
        return false;
    if (__atomic_load_n(reinterpret_cast<const std::uint32_t*>(worker + 0x38u),
                        __ATOMIC_ACQUIRE) != static_cast<std::uint32_t>(idx))
        return false;
    out_queue = n_queue;
    out_worker = worker;
    return true;
}

// Installs independent, collision-free scheduling hooks.
// Pass allow_split_hook=false when dependency_join already hooks 0x147f100
// (and call notify_split_enter/exit from that wrapper instead).
// Pass allow_park_hook=false when profiling/search.cpp already hooks 0x3e1f490.
// Call set_park_idle_hook() / set_trade_scope_hooks() before prepare() so the
// shared 0x3e1f490 / 0xe12500 / 0xe12690 / 0xe12840 hooks are guaranteed installed
// without creating duplicate MinHooks.
using ParkIdleFn = void (*)() noexcept;
using TradeScopeFn = void (*)() noexcept;

void set_park_idle_hook(ParkIdleFn fn) noexcept;
void set_trade_scope_hooks(TradeScopeFn on_batch1_enter,
                           TradeScopeFn on_batch2_enter,
                           TradeScopeFn on_batch3_exit) noexcept;
bool prepare(unsigned char* base, bool enabled,
             bool allow_split_hook = true,
             bool allow_park_hook = true) noexcept;
void notify_split_enter(const unsigned char* task) noexcept;
void notify_split_exit() noexcept;
std::size_t format_summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::multicore_boost
