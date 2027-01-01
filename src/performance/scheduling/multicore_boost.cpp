#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <immintrin.h>
#include "multicore_boost.hpp"

namespace v3::multicore_boost {
namespace {

using TradeBatchFn = void (WINAPI*)(const TradeRangeDesc*, const void*,
                                    std::uintptr_t, std::uintptr_t, const void*);
using SplitFn = std::uint8_t (WINAPI*)(void*, void*, const unsigned char*,
                                       std::uintptr_t, void*);
using SubmitOutliersFn = void (WINAPI*)(unsigned char*, std::int32_t, void*, void*);
using PoolCtorFn = std::uint8_t (WINAPI*)(int);
using SpawnWorkersFn = int (WINAPI*)(unsigned char*, int, int);
using ParkFn = std::uintptr_t (WINAPI*)(unsigned char*);

unsigned char* g_image = nullptr;
TradeBatchFn g_orig_trade[3]{};
SplitFn g_orig_split = nullptr;
SubmitOutliersFn g_orig_outliers = nullptr;
PoolCtorFn g_orig_pool_ctor = nullptr;
SpawnWorkersFn g_orig_spawn = nullptr;
ParkFn g_orig_park = nullptr;

// Static enable flags and coarse per-batch counters (zero thread_local / zero hot-loop locks).
bool g_trade_hooked[3]{};
bool g_trade_grain_enabled = false;
int g_trade_inline_max = kDefaultStateTradesInlineMax;
bool g_lpt_hooked = false;
bool g_pool_hooked = false;
bool g_pool_late = false;
bool g_park_hooked = false;
std::atomic<unsigned long long> g_trade_refined{0};
std::atomic<unsigned long long> g_trade_inline_hits{0};
std::atomic<unsigned long long> g_lpt_sorted{0};
std::atomic<ParkIdleFn> g_park_idle_hook{nullptr};
std::atomic<TradeScopeFn> g_on_batch1_enter{nullptr};
std::atomic<TradeScopeFn> g_on_batch2_enter{nullptr};
std::atomic<TradeScopeFn> g_on_batch3_exit{nullptr};
#ifdef V3_PROFILE
long long g_qpc_freq = 0;
std::atomic<unsigned long long> g_b2_iters[static_cast<std::size_t>(TradeBatch2Bucket::count)]{};
std::atomic<unsigned long long> g_b2_recs[static_cast<std::size_t>(TradeBatch2Bucket::count)]{};
std::atomic<unsigned long long> g_b2_inline_qpc[static_cast<std::size_t>(TradeBatch2Bucket::count)]{};
std::atomic<unsigned long long> g_b2_dispatch_qpc[static_cast<std::size_t>(TradeBatch2Bucket::count)]{};
#endif

// Non-reentrant split-task tracking (0x147f100 uses static globals 0x5d0b7b8/0x5d0b7c4).
std::atomic<DWORD> g_split_tid{0};
std::atomic<const unsigned char*> g_split_task{nullptr};

// Startup-only pool rebalance state (single-threaded inside 0x3e1f7d0).
int g_opt_task_n = 0;
int g_opt_task_bn = 0;
unsigned g_hw_threads = 4;
bool g_ctor_active = false;
int g_ctor_arg = -1;
bool g_planned_bn_valid = false;
int g_planned_orig_bn = 0;
int g_planned_new_bn = 0;
unsigned g_pool_orig_n = 0;
unsigned g_pool_orig_bn = 0;
unsigned g_pool_new_n = 0;
unsigned g_pool_new_bn = 0;

// Spin-before-park state (zero shared writes on the park/spin hot path).
unsigned g_spin_park_us = 0;
long long g_spin_park_ticks = 0;

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline std::uint8_t current_role() noexcept {
    return __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_ACQUIRE);
}

inline long long qpc_now() noexcept {
    LARGE_INTEGER v{};
    QueryPerformanceCounter(&v);
    return v.QuadPart;
}

bool read_env(const char* name, char* buf, DWORD cap) noexcept {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    const DWORD n = GetEnvironmentVariableA(name, buf, cap);
    return n > 0 && n < cap;
}

// Scheme 1: UpdateStateTrades fine-grained lock-xadd chunks (0xe12500 / 0xe12690 / 0xe12840)
// + P0-1 native inline loop (mode = 3) for small batch2 (end - begin <= K, single-player only).
template <std::size_t Index, std::uintptr_t RetRva>
void WINAPI hook_trade_batch(const TradeRangeDesc* d, const void* arg2,
                             std::uintptr_t arg3, std::uintptr_t arg4,
                             const void* arg5) {
    const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    if (ret != reinterpret_cast<std::uintptr_t>(g_image) + RetRva || !d) {
        g_orig_trade[Index](d, arg2, arg3, arg4, arg5);
        return;
    }

    const std::uint8_t r = current_role();
    if constexpr (Index == 0) {
        if (const TradeScopeFn fn = g_on_batch1_enter.load(std::memory_order_acquire))
            fn();
        if (g_trade_grain_enabled && is_sp_role(r)) {
            const int refined = refine_trade_grain(*d);
            if (refined != d->grain) {
                TradeRangeDesc copy = *d;
                copy.grain = refined;
                g_trade_refined.fetch_add(1, std::memory_order_relaxed);
                g_orig_trade[0](&copy, arg2, arg3, arg4, arg5);
                return;
            }
        }
        g_orig_trade[0](d, arg2, arg3, arg4, arg5);
        return;
    } else if constexpr (Index == 1) {
        if (trade_scope_hooks_complete(g_trade_hooked[0], g_trade_hooked[1], g_trade_hooked[2])) {
            if (const TradeScopeFn fn = g_on_batch2_enter.load(std::memory_order_acquire))
                fn();
        }
        const bool do_inline = should_inline_trade_batch2(*d, g_trade_inline_max, r);
        const int refined = (!do_inline && g_trade_grain_enabled && is_sp_role(r))
            ? refine_trade_grain(*d)
            : d->grain;
        const bool do_refine = (!do_inline && refined != d->grain);

#ifdef V3_PROFILE
        const bool prof = (r <= 2u && g_qpc_freq > 0);
        const std::int64_t count =
            static_cast<std::int64_t>(d->end) - static_cast<std::int64_t>(d->begin);
        const std::size_t bucket =
            static_cast<std::size_t>(classify_trade_batch2_bucket(count));
        const long long t0 = prof ? qpc_now() : 0;
#endif
        if (do_inline) {
            TradeRangeDesc copy = *d;
            copy.mode = 3;
            g_trade_inline_hits.fetch_add(1, std::memory_order_relaxed);
            g_orig_trade[1](&copy, arg2, arg3, arg4, arg5);
        } else if (do_refine) {
            TradeRangeDesc copy = *d;
            copy.grain = refined;
            g_trade_refined.fetch_add(1, std::memory_order_relaxed);
            g_orig_trade[1](&copy, arg2, arg3, arg4, arg5);
        } else {
            g_orig_trade[1](d, arg2, arg3, arg4, arg5);
        }
#ifdef V3_PROFILE
        if (prof) {
            const long long dt = qpc_now() - t0;
            g_b2_iters[bucket].fetch_add(1, std::memory_order_relaxed);
            if (count > 0) {
                g_b2_recs[bucket].fetch_add(static_cast<unsigned long long>(count),
                                            std::memory_order_relaxed);
            }
            if (dt > 0) {
                auto& dst = (do_inline || d->mode == 3)
                    ? g_b2_inline_qpc[bucket]
                    : g_b2_dispatch_qpc[bucket];
                dst.fetch_add(static_cast<unsigned long long>(dt), std::memory_order_relaxed);
            }
        }
#endif
        return;
    } else {
        if (g_trade_grain_enabled && is_sp_role(r)) {
            const int refined = refine_trade_grain(*d);
            if (refined != d->grain) {
                TradeRangeDesc copy = *d;
                copy.grain = refined;
                g_trade_refined.fetch_add(1, std::memory_order_relaxed);
                g_orig_trade[2](&copy, arg2, arg3, arg4, arg5);
                if (const TradeScopeFn fn = g_on_batch3_exit.load(std::memory_order_acquire))
                    fn();
                return;
            }
        }
        g_orig_trade[2](d, arg2, arg3, arg4, arg5);
        if (const TradeScopeFn fn = g_on_batch3_exit.load(std::memory_order_acquire))
            fn();
        return;
    }
}

// Scheme 2: TickTask_split Group A LPT descending dispatch (UpdateAI whitelist only).
std::uint8_t WINAPI hook_split(void* a1, void* a2, const unsigned char* task,
                               std::uintptr_t a4, void* work_delegate) {
    notify_split_enter(task);
    const std::uint8_t ok = g_orig_split(a1, a2, task, a4, work_delegate);
    notify_split_exit();
    return ok;
}

void WINAPI hook_submit_outliers(unsigned char* job, std::int32_t job_tasks,
                                 void* a3, void* a4) {
    const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    if (ret == reinterpret_cast<std::uintptr_t>(g_image) + kRetSubmitOutliers &&
        job && job_tasks >= 1 && is_sp_role(current_role()) &&
        g_split_tid.load(std::memory_order_acquire) == GetCurrentThreadId()) {
        const unsigned char* const task = g_split_task.load(std::memory_order_acquire);
        const auto* const cb = task
            ? *reinterpret_cast<const unsigned char* const*>(task + 0x88u)
            : nullptr;
        if (cb) {
            const std::uintptr_t vtbl = reinterpret_cast<std::uintptr_t>(
                *reinterpret_cast<const void* const*>(cb));
            if (is_lpt_whitelisted_vtbl(vtbl, reinterpret_cast<std::uintptr_t>(g_image))) {
                const std::int32_t global_count =
                    *reinterpret_cast<const std::int32_t*>(g_image + kRvaOutliersCount);
                const std::int32_t job_count =
                    *reinterpret_cast<const std::int32_t*>(job + 0x148u);
                std::int32_t* const outliers =
                    *reinterpret_cast<std::int32_t* const*>(g_image + kRvaOutliersPtr);
                const auto* const costs_begin =
                    *reinterpret_cast<const std::int32_t* const*>(task + 0xa0u);
                const auto* const costs_end =
                    *reinterpret_cast<const std::int32_t* const*>(task + 0xa8u);
                if (outliers && global_count >= 2 && job_count == global_count &&
                    job_tasks <= global_count && costs_begin && costs_end > costs_begin &&
                    (reinterpret_cast<std::uintptr_t>(costs_begin) % 4u) == 0u &&
                    ((reinterpret_cast<std::uintptr_t>(costs_end) -
                      reinterpret_cast<std::uintptr_t>(costs_begin)) % 4u) == 0u) {
                    const std::size_t cost_len = static_cast<std::size_t>(costs_end - costs_begin);
                    if (sort_outliers_lpt(outliers, global_count, costs_begin, cost_len)) {
                        g_lpt_sorted.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        }
    }
    g_orig_outliers(job, job_tasks, a3, a4);
}

// Scheme 4B: N/BN pool rebalance via 0x3e1f7d0 + 0x3e20b40 (runs once at startup).
std::uint8_t WINAPI hook_pool_ctor(int arg) {
    g_ctor_arg = arg;
    g_planned_bn_valid = false;
    g_ctor_active = true;
    const std::uint8_t ok = g_orig_pool_ctor(arg);
    g_ctor_active = false;
    g_planned_bn_valid = false;
    return ok;
}

int WINAPI hook_spawn_workers(unsigned char* pool, int extra_count, int tier) {
    const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    const auto base = reinterpret_cast<std::uintptr_t>(g_image);
    if (g_ctor_active && ret == base + kRetSpawnNormal && tier == 1 && extra_count >= 0) {
        const int orig_n = extra_count + 2;
        const PoolCounts vanilla = compute_vanilla_pool_counts(g_ctor_arg, g_hw_threads);
        if (vanilla.n == orig_n) {
            const PoolCounts plan = compute_pool_rebalance(
                vanilla.n, vanilla.bn, g_hw_threads, g_opt_task_n, g_opt_task_bn);
            g_planned_orig_bn = vanilla.bn;
            g_planned_new_bn = plan.bn;
            g_planned_bn_valid = true;
            g_pool_orig_n = static_cast<unsigned>(vanilla.n);
            g_pool_orig_bn = static_cast<unsigned>(vanilla.bn);
            g_pool_new_n = static_cast<unsigned>(plan.n);
            g_pool_new_bn = static_cast<unsigned>(plan.bn);
            return g_orig_spawn(pool, plan.n - 2, tier);
        }
    } else if (g_ctor_active && ret == base + kRetSpawnBelowNormal && tier == 0 &&
               g_planned_bn_valid && extra_count >= 0) {
        const int orig_bn = extra_count + 2;
        g_planned_bn_valid = false;
        if (orig_bn == g_planned_orig_bn) {
            return g_orig_spawn(pool, g_planned_new_bn - 2, tier);
        }
    }
    return g_orig_spawn(pool, extra_count, tier);
}

// Scheme 5: N-pool short adaptive spin-before-park + shared idle callback on 0x3e1f490.
std::uintptr_t WINAPI hook_park(unsigned char* slot) {
    const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    if (ret == reinterpret_cast<std::uintptr_t>(g_image) + kRetParkWorker) {
        if (g_spin_park_ticks > 0) {
            const unsigned char* const pool = __atomic_load_n(
                reinterpret_cast<const unsigned char* const*>(g_image + kRvaSchedulerPtr),
                __ATOMIC_ACQUIRE);
            const unsigned char* n_queue = nullptr;
            const unsigned char* worker = nullptr;
            if (resolve_normal_pool_worker(pool, slot, n_queue, worker)) {
                const ParkSpinResult res = spin_before_park_loop(
                    slot, worker, n_queue, g_spin_park_ticks, qpc_now,
                    []() noexcept { _mm_pause(); });
                if (res == ParkSpinResult::wake_early) return 0u;
            }
        }
        if (const ParkIdleFn idle = g_park_idle_hook.load(std::memory_order_acquire)) {
            idle();
        }
    }
    return g_orig_park(slot);
}

void prepare_trade_grain(unsigned char* base) noexcept {
    char opt[16]{};
    g_trade_grain_enabled =
        !(read_env("V3PERF_TRADE_GRAIN", opt, sizeof(opt)) && !env_enabled(opt));
    g_trade_inline_max = read_env("V3PERF_STATE_TRADES_INLINE_MAX", opt, sizeof(opt))
        ? parse_state_trades_inline_max(opt)
        : kDefaultStateTradesInlineMax;
    const bool want[3] = {
        g_trade_grain_enabled || g_on_batch1_enter.load(std::memory_order_acquire) != nullptr,
        g_trade_grain_enabled || g_trade_inline_max > 0 ||
            g_on_batch2_enter.load(std::memory_order_acquire) != nullptr,
        g_trade_grain_enabled || g_on_batch3_exit.load(std::memory_order_acquire) != nullptr,
    };
    if (!want[0] && !want[1] && !want[2]) return;
#ifdef V3_PROFILE
    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) g_qpc_freq = freq.QuadPart;
#endif
    static constexpr const char kTradeSig[] =
        "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x81";
    const struct {
        std::uintptr_t rva;
        std::uintptr_t call_rva;
        char call_bytes[6];
        void* detour;
    } kBatches[3] = {
        {kRvaTradeBatch1, 0xde0a21u, "\xe8\xda\x1a\x03\x00",
         reinterpret_cast<void*>(&hook_trade_batch<0, kRetTradeBatch1>)},
        {kRvaTradeBatch2, kRvaTradeBatch2CallSite, "\xe8\x9d\x10\x03\x00",
         reinterpret_cast<void*>(&hook_trade_batch<1, kRetTradeBatch2>)},
        {kRvaTradeBatch3, 0xde17a0u, "\xe8\x9b\x10\x03\x00",
         reinterpret_cast<void*>(&hook_trade_batch<2, kRetTradeBatch3>)},
    };
    for (std::size_t i = 0; i < 3; ++i) {
        if (!want[i]) continue;
        if (!matches(base, kBatches[i].rva, kTradeSig) ||
            !matches(base, kBatches[i].call_rva, kBatches[i].call_bytes)) {
            continue;
        }
        if (i == 1u &&
            !matches(base, kRvaTradeBatch2ModeCmp, "\x83\x79\x1c\x03\x0f\x84\x35\x01")) {
            continue;
        }
        if (MH_CreateHook(base + kBatches[i].rva, kBatches[i].detour,
                          reinterpret_cast<void**>(&g_orig_trade[i])) == MH_OK) {
            g_trade_hooked[i] = true;
        } else {
            g_orig_trade[i] = nullptr;
        }
    }
    if (!trade_scope_hooks_complete(g_trade_hooked[0], g_trade_hooked[1], g_trade_hooked[2])) {
        g_on_batch1_enter.store(nullptr, std::memory_order_release);
        g_on_batch2_enter.store(nullptr, std::memory_order_release);
        g_on_batch3_exit.store(nullptr, std::memory_order_release);
    }
}

void prepare_ai_lpt(unsigned char* base, bool allow_split_hook) noexcept {
    char opt[8]{};
    if (read_env("V3PERF_AI_LPT", opt, sizeof(opt)) && !env_enabled(opt)) return;
    if (!matches(base, kRvaSubmitOutliers,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x20\x4c\x89\x44\x24\x18\x55\x41\x56\x41") ||
        !matches(base, 0x147f75eu, "\xe8\x8d\x08\x03\x00")) {
        return;
    }
    const std::uintptr_t ai_worker_abs =
        *reinterpret_cast<const std::uintptr_t*>(base + kRvaUpdateAiCbVtbl + 16u);
    if (ai_worker_abs != reinterpret_cast<std::uintptr_t>(base + kRvaUpdateAiWorkerFn))
        return;
    if (allow_split_hook) {
        if (!matches(base, kRvaTickTaskSplit,
                     "\x48\x8b\xc4\x48\x89\x58\x10\x4c\x89\x48\x20\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56")) {
            return;
        }
        if (MH_CreateHook(base + kRvaTickTaskSplit, reinterpret_cast<void*>(&hook_split),
                          reinterpret_cast<void**>(&g_orig_split)) != MH_OK) {
            g_orig_split = nullptr;
            return;
        }
    }
    if (MH_CreateHook(base + kRvaSubmitOutliers, reinterpret_cast<void*>(&hook_submit_outliers),
                      reinterpret_cast<void**>(&g_orig_outliers)) != MH_OK) {
        if (allow_split_hook) {
            MH_RemoveHook(base + kRvaTickTaskSplit);
            g_orig_split = nullptr;
        }
        g_orig_outliers = nullptr;
        return;
    }
    g_lpt_hooked = true;
}

void prepare_pool_rebalance(unsigned char* base) noexcept {
    char rebal_opt[16]{};
    const bool has_rebal = read_env("V3PERF_POOL_REBALANCE", rebal_opt, sizeof(rebal_opt));
    char opt[16]{};
    if (read_env("V3PERF_TASK_N", opt, sizeof(opt))) {
        const int v = parse_bounded_int(opt, kMinPoolWorkers, static_cast<int>(kMaxPoolWorkers));
        if (v > 0) g_opt_task_n = v;
    }
    if (read_env("V3PERF_TASK_BN", opt, sizeof(opt))) {
        const int v = parse_bounded_int(opt, kMinPoolWorkers, static_cast<int>(kMaxPoolWorkers));
        if (v > 0) g_opt_task_bn = v;
    }
    if (!pool_rebalance_enabled(has_rebal ? rebal_opt : nullptr,
                                g_opt_task_n > 0, g_opt_task_bn > 0)) {
        return;
    }
    if (!matches(base, kRvaPoolCtor,
                 "\x40\x55\x53\x56\x57\x41\x56\x41\x57\x48\x8d\x6c\x24\xd1\x48\x81\xec\xa8\x00\x00\x00\x8b\xd9\x45") ||
        !matches(base, kRvaSpawnWorkers,
                 "\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xf8\x48\x81\xec\x08\x01\x00") ||
        !matches(base, 0x3e1fac3u, "\xe8\x78\x10\x00\x00") ||
        !matches(base, 0x3e1fadbu, "\xe8\x60\x10\x00\x00")) {
        return;
    }
    if (__atomic_load_n(reinterpret_cast<const unsigned char* const*>(base + kRvaSchedulerPtr),
                        __ATOMIC_ACQUIRE) != nullptr) {
        g_pool_late = true;
        return;
    }
    const DWORD hw = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    g_hw_threads = hw >= 4u ? static_cast<unsigned>(hw) : 4u;
    if (MH_CreateHook(base + kRvaPoolCtor, reinterpret_cast<void*>(&hook_pool_ctor),
                      reinterpret_cast<void**>(&g_orig_pool_ctor)) != MH_OK) {
        g_orig_pool_ctor = nullptr;
        return;
    }
    if (MH_CreateHook(base + kRvaSpawnWorkers, reinterpret_cast<void*>(&hook_spawn_workers),
                      reinterpret_cast<void**>(&g_orig_spawn)) != MH_OK) {
        MH_RemoveHook(base + kRvaPoolCtor);
        g_orig_pool_ctor = nullptr;
        g_orig_spawn = nullptr;
        return;
    }
    g_pool_hooked = true;
}

void prepare_spin_park(unsigned char* base, bool allow_park_hook) noexcept {
    if (!allow_park_hook) return;
    char opt[16]{};
    const bool has_env = read_env("V3PERF_SPIN_PARK_US", opt, sizeof(opt));
    g_spin_park_us = has_env ? parse_spin_park_us(opt) : kDefaultSpinParkUs;
    const bool has_idle = g_park_idle_hook.load(std::memory_order_acquire) != nullptr;
    if (g_spin_park_us == 0 && !has_idle) return;
    g_spin_park_ticks = 0;
    if (g_spin_park_us > 0) {
        LARGE_INTEGER freq{};
        if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) {
            if (!has_idle) return;
        } else {
            g_spin_park_ticks =
                (freq.QuadPart * static_cast<long long>(g_spin_park_us) + 999999LL) / 1000000LL;
        }
    }
    if (!matches(base, kRvaParkWorker,
                 "\x40\x53\x48\x83\xec\x20\x48\x8b\xd9\xe8\x86\x23\x5f\x00\x85\xc0\x75\x5e\x81\x7b\x4c\xff\xff\xff") ||
        !matches(base, 0x3e21125u, "\xe8\x66\xe3\xff\xff")) {
        g_spin_park_ticks = 0;
        return;
    }
    if (MH_CreateHook(base + kRvaParkWorker, reinterpret_cast<void*>(&hook_park),
                      reinterpret_cast<void**>(&g_orig_park)) != MH_OK) {
        g_orig_park = nullptr;
        g_spin_park_ticks = 0;
        return;
    }
    g_park_hooked = true;
}

} // namespace

void set_park_idle_hook(ParkIdleFn fn) noexcept {
    g_park_idle_hook.store(fn, std::memory_order_release);
}

void set_trade_scope_hooks(TradeScopeFn on_batch1_enter,
                           TradeScopeFn on_batch2_enter,
                           TradeScopeFn on_batch3_exit) noexcept {
    g_on_batch1_enter.store(on_batch1_enter, std::memory_order_release);
    g_on_batch2_enter.store(on_batch2_enter, std::memory_order_release);
    g_on_batch3_exit.store(on_batch3_exit, std::memory_order_release);
}

void notify_split_enter(const unsigned char* task) noexcept {
    const DWORD tid = GetCurrentThreadId();
    DWORD expected = 0;
    if (g_split_tid.compare_exchange_strong(expected, tid, std::memory_order_acq_rel)) {
        g_split_task.store(task, std::memory_order_release);
    }
}

void notify_split_exit() noexcept {
    if (g_split_tid.load(std::memory_order_acquire) == GetCurrentThreadId()) {
        g_split_task.store(nullptr, std::memory_order_release);
        g_split_tid.store(0, std::memory_order_release);
    }
}

bool prepare(unsigned char* base, bool enabled,
             bool allow_split_hook, bool allow_park_hook) noexcept {
    if (!enabled || !base) return true;
    g_image = base;
    prepare_trade_grain(base);
    prepare_ai_lpt(base, allow_split_hook);
    prepare_pool_rebalance(base);
    prepare_spin_park(base, allow_park_hook);
    return true;
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[multicore_boost] trade_hook=%u%u%u trade_refined=%llu "
        "inline_max=%d inline_hits=%llu "
        "lpt_hook=%u lpt_sorted=%llu pool_hook=%u pool_late=%u pool_cfg=%u,%u->%u,%u "
        "park_hook=%u spin_us=%u park_idle=%u\n",
        g_trade_hooked[0] ? 1u : 0u,
        g_trade_hooked[1] ? 1u : 0u,
        g_trade_hooked[2] ? 1u : 0u,
        g_trade_refined.load(std::memory_order_relaxed),
        g_trade_inline_max,
        g_trade_inline_hits.load(std::memory_order_relaxed),
        g_lpt_hooked ? 1u : 0u,
        g_lpt_sorted.load(std::memory_order_relaxed),
        g_pool_hooked ? 1u : 0u,
        g_pool_late ? 1u : 0u,
        g_pool_orig_n, g_pool_orig_bn, g_pool_new_n, g_pool_new_bn,
        g_park_hooked ? 1u : 0u,
        g_spin_park_us,
        g_park_idle_hook.load(std::memory_order_relaxed) != nullptr ? 1u : 0u);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    std::size_t used = static_cast<std::size_t>(n);
#ifdef V3_PROFILE
    if (g_qpc_freq > 0) {
        const auto to_ms = [](unsigned long long q) noexcept -> double {
            return static_cast<double>(q) * 1000.0 / static_cast<double>(g_qpc_freq);
        };
        static constexpr const char* kNames[4] = {"n1", "n2", "n3_4", "n5+"};
        for (std::size_t i = 0; i < 4; ++i) {
            const unsigned long long iters = g_b2_iters[i].load(std::memory_order_relaxed);
            if (iters == 0ULL) continue;
            const int m = std::snprintf(
                buf + used, cap - used,
                "[multicore_boost_b2] bucket=%s iters=%llu recs=%llu inline_ms=%.3f disp_ms=%.3f\n",
                kNames[i], iters,
                g_b2_recs[i].load(std::memory_order_relaxed),
                to_ms(g_b2_inline_qpc[i].load(std::memory_order_relaxed)),
                to_ms(g_b2_dispatch_qpc[i].load(std::memory_order_relaxed)));
            if (m < 0 || static_cast<std::size_t>(m) >= cap - used) {
                buf[used] = '\0';
                return used;
            }
            used += static_cast<std::size_t>(m);
        }
    }
#endif
    return used;
}

} // namespace v3::multicore_boost
