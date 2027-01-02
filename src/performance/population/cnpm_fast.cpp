#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>
#include "cnpm_fast.hpp"
#ifdef V3_PROFILE
#include "../ai/mp_unlock.hpp"
#include "../scheduling/session_reset.hpp"
#include "../scheduling/topology.hpp"
#endif

namespace v3::cnpm_fast {
namespace {

using CnpmEvalFn = std::int64_t* (WINAPI*)(unsigned char* mov_type, std::int64_t* out,
                                           unsigned char* country, std::int32_t flag);
using LookupMovFn = unsigned char* (WINAPI*)(unsigned char* country, unsigned char* mov_type);
using LookupByIdFn = unsigned char* (WINAPI*)(const std::int32_t* id_ptr);
using PopCanPolFn = std::uint8_t (WINAPI*)(void* pop);
using PopSizeFn = std::int64_t (WINAPI*)(void* pop);
using PopPairFn = const std::int64_t* (WINAPI*)(void* pop);
using CalcSupportFn = std::int64_t* (WINAPI*)(void* type_def, std::int64_t* out,
                                              void* pop, void* mov_type_ptr,
                                              std::int32_t mov_id, void** ctrl_pp,
                                              void* chars_vec, void* expl);
using TlsCtxInitFn = std::uint64_t* (WINAPI*)(std::uint64_t* out);
using BoolVfn = bool (WINAPI*)(void* obj);
using ReleaseCtrlFn = void (WINAPI*)(void* ctrl, std::int32_t flag);
using RtBlockBaseFn = void* (WINAPI*)(void* ctrl);
using MemFreeFn = void (WINAPI*)(void* mgr, void* ptr);

CnpmEvalFn orig_cnpm_eval = nullptr;
LookupMovFn native_lookup_mov = nullptr;
LookupByIdFn native_lookup_cult = nullptr;
LookupByIdFn native_lookup_mov_id = nullptr;
PopCanPolFn native_pop_can_pol = nullptr;
PopSizeFn native_pop_size = nullptr;
PopPairFn native_pop_wealth = nullptr;
PopPairFn native_pop_pol_str = nullptr;
CalcSupportFn native_calc_support = nullptr;
TlsCtxInitFn native_tls_ctx_init = nullptr;
ReleaseCtrlFn native_release_ctrl = nullptr;
RtBlockBaseFn native_rt_block_base = nullptr;

unsigned char* image = nullptr;
std::uintptr_t image_base = 0;

std::atomic<unsigned long long> calls_fast{};
std::atomic<unsigned long long> pops_fast{};

#ifndef V3_PROFILE
constexpr unsigned pool_capacity = max_workers;
#else
// 0: original pool, 1: grow only, 2: shared ranges, 3: steal within this batch.
constexpr unsigned pool_capacity = sizeof(KAFFINITY) * 8;
constexpr unsigned blocks_per_worker = 4;
constexpr unsigned max_blocks = blocks_per_worker * pool_capacity;
constexpr unsigned max_slices = 4;
struct alignas(64) Cursor {
    std::atomic<unsigned> next{};
    LARGE_INTEGER finished{};
};
struct alignas(64) Partial {
    Accum6 sum{};
    std::atomic<bool> ready{};
};
static_assert(sizeof(Partial) == 64);
using feature::schedule_mode;
std::atomic<bool> trace_pool{};
struct PoolStats {
    std::atomic<unsigned> last_budget{};
    std::atomic<unsigned long long> batches{}, rows{}, requested{}, assigned{}, blocks{},
        helper_blocks{}, small_helper_blocks{}, stolen{}, skipped{}, wait_ticks{},
        weighted{}, split{}, assisted{}, caller_assisted{},
        feedback_samples{}, feedback_splits{}, feedback_rejected{}, batch_ticks{}, tail_ticks{},
        early_batches{}, early_partials{}, join_skips{};
} pool_stats;
std::atomic<unsigned long long> filter_calls{}, borrowed_rows{}, copied_rows{}, alloc_fallbacks{};
#endif
struct ThreadScratch {
    FilterScratch filtered_pops;
    std::vector<OtherMovSlot> other_slots;

    void reserve_movements(std::size_t n, bool single_player) {
        // Allow growth without exceeding the byte budget of the old 40-byte slots.
        if (single_player && other_slots.capacity() && n > other_slots.capacity())
            n = std::min(n + n / 4, std::bit_ceil(n));
        other_slots.reserve(n);
    }

    void finish() noexcept {
        // Keep consecutive large batches warm. Drop an outlier once a later
        // batch uses less than a quarter of a buffer larger than 64 KiB.
        auto& indices = filtered_pops.indices;
        if (indices.capacity() > 16384 && indices.size() < indices.capacity() / 4)
            std::vector<std::uint32_t>{}.swap(indices);
        filtered_pops.clear();
        other_slots.clear();
    }
};
thread_local bool in_eval = false;
struct EvalGuard {
    ThreadScratch* scratch;
    explicit EvalGuard(ThreadScratch* s = nullptr) : scratch(s) { in_eval = true; }
    ~EvalGuard() {
        if (scratch) scratch->finish();
        in_eval = false;
    }
};

// Read main exe TLS block (slot 0, verified against [base + rva_tls_index] == 0).
inline unsigned char* game_tls_block() noexcept {
#ifdef V3_CNPM_POOL_TEST
    return test_tls_block();
#else
    void** slots = nullptr;
    asm volatile("movq %%gs:0x58, %0" : "=r"(slots));
    return (slots && slots[0]) ? static_cast<unsigned char*>(slots[0]) : nullptr;
#endif
}

inline void pin_ctrl(void* ctrl) noexcept {
    if (ctrl) {
        __atomic_add_fetch(reinterpret_cast<std::uint32_t*>(static_cast<unsigned char*>(ctrl) + 8),
                           1u, __ATOMIC_SEQ_CST);
    }
}

inline void unpin_ctrl(void* ctrl) noexcept {
    if (!ctrl) return;
    const std::uint32_t prev = __atomic_fetch_sub(
        reinterpret_cast<std::uint32_t*>(static_cast<unsigned char*>(ctrl) + 8),
        1u, __ATOMIC_SEQ_CST);
    if (prev == 1u) {
        native_release_ctrl(ctrl, 0);
        auto* mgr = image + rva_mem_mgr;
        auto* vtbl = load_u<void* const*>(mgr);
        auto free_fn = reinterpret_cast<MemFreeFn>(vtbl[2]);
        free_fn(mgr, native_rt_block_base(ctrl));
    }
}

struct HoistedEvalCtx {
    void* self_type_def = nullptr;
    void* self_type_ptr = nullptr;
    std::int32_t self_id_190 = 0;
    void* self_ctrl = nullptr;
    void* self_chars_vec = nullptr;
    const OtherMovSlot* others = nullptr;
    std::size_t other_count = 0;
    std::int64_t support_cap_mul = 0;
};

// Exact hoisted replica of 0xe5f4a2..0xe5f8b4:
// - Pre-filtered pops (no flag/culture/religion branch in inner loop).
// - Hoisted other-movement pointers + pinned ctrl refcounts (zero 0x9c6d50 lookups and
//   zero per-pop lock inc/xadd cache-line bouncing across worker threads).
inline void eval_pop_hoisted(Accum6& acc, void* pop_v, const HoistedEvalCtx& hc) noexcept {
    const auto* pop = static_cast<const unsigned char*>(pop_v);
    const bool can_pol = native_pop_can_pol(pop_v) != 0u;
    const std::int64_t pop_sz = native_pop_size(pop_v);

    const auto* pop_type = load_u<const unsigned char*>(pop + 0x10);
    const bool enslaved = ((pop_type[0x40] >> 1) & 1u) != 0u;

    std::int64_t wealth = 0;
    std::int64_t pol_str = 0;
    if (!enslaved) {
        const std::int64_t* wpair = native_pop_wealth(pop_v);
        wealth = wrap_mul_i64(wrap_add_i64(wpair[1], wpair[0]),
                              static_cast<std::int64_t>(load_u<std::int32_t>(pop + 0x50)));
        pol_str = *native_pop_pol_str(pop_v);
    }

    if (pop_sz <= 0) {
        acc.d_pop = wrap_add_i64(acc.d_pop, pop_sz);
        acc.d_wealth = wrap_add_i64(acc.d_wealth, wealth);
        if (can_pol) acc.d_pol = wrap_add_i64(acc.d_pol, pol_str);
        return;
    }

    std::int64_t sup_self = 0;
    void* self_ctrl_local = hc.self_ctrl;
    native_calc_support(hc.self_type_def, &sup_self, pop_v, hc.self_type_ptr,
                        hc.self_id_190, &self_ctrl_local, hc.self_chars_vec, nullptr);

    std::int64_t sup_other = 0;
    if (sup_self > 0) {
        for (std::size_t j = 0; j < hc.other_count; ++j) {
            const OtherMovSlot& om = hc.others[j];
            std::int64_t tmp = 0;
            void* om_ctrl_local = om.ctrl;
            native_calc_support(om.type_def, &tmp, pop_v, om.movement + 0x178,
                                om.id_190, &om_ctrl_local, om.movement + 0x148, nullptr);
            sup_other = wrap_add_i64(sup_other, tmp);
        }
    }

    accumulate_pop_exact(acc, can_pol, pop_sz, wealth, pol_str, sup_self, sup_other,
                         hc.support_cap_mul);
}

// Lightweight persistent Win32 worker pool using kernel32 SRWLOCK + CONDITION_VARIABLE.
// Allocated as a process-lifetime heap singleton so no destructor runs under Loader Lock.
struct WorkItem {
    FilteredRows rows{};
    const HoistedEvalCtx* hc = nullptr;
    TlsContext tls_snap{};
    unsigned workers = 0;
#ifdef V3_PROFILE
    unsigned queues = 0, admitted = 0, slices = 1;
    bool open = false;
    bool retry[pool_capacity]{};
    Cursor queues_at[pool_capacity]{}, children[max_blocks]{};
    Partial partials[max_blocks * max_slices]{};
#else
    Accum6 partials[max_workers]{};
#endif
    std::atomic<unsigned> remaining{0};
    unsigned generation = 0;
};

class WorkerPool {
public:
    WorkerPool() noexcept {
#ifdef V3_CNPM_POOL_TEST
        job_.generation = UINT32_MAX - 1; // Force generation wrap on the second dispatch.
#endif
        InitializeSRWLock(&lock_);
        InitializeConditionVariable(&work_cv_);
        InitializeConditionVariable(&done_cv_);
    }

    bool try_acquire() noexcept {
        return !busy_.exchange(true, std::memory_order_acq_rel);
    }

    void release() noexcept {
        busy_.store(false, std::memory_order_release);
    }

    bool ensure_started(unsigned desired_total) {
        // Only the holder of busy_ can grow the pool, between completed batches.
#ifdef V3_PROFILE
        if (started_ && !schedule_mode.load(std::memory_order_relaxed)) return num_helpers_ > 0;
#else
        if (started_) return num_helpers_ > 0;
#endif
        for (unsigned i = num_helpers_ + 1; i < desired_total && i < pool_capacity; ++i) {
            auto& arg = worker_args_[num_helpers_];
            arg = {this, num_helpers_ + 1, job_.generation};
            HANDLE h = CreateThread(nullptr, 0, worker_entry, &arg, 0, nullptr);
            if (h) handles_[num_helpers_++] = h;
        }
        started_ = true;
        return num_helpers_ > 0;
    }

    Accum6 run(FilteredRows rows, const HoistedEvalCtx& hc,
               const TlsContext& tls_snap, unsigned total_workers) {
        Accum6 out{};
        if (total_workers <= 1 || num_helpers_ == 0) return out;
        const unsigned w = (total_workers <= num_helpers_ + 1) ? total_workers : (num_helpers_ + 1);
        unsigned blocks = w;
#ifdef V3_PROFILE
        const auto n = rows.count;
        const auto mode = schedule_mode.load(std::memory_order_relaxed);
        const auto session = mode == 3 ? session_reset::generation() : 0;
        LARGE_INTEGER begin{};
        if (mode == 3 && (!image || __atomic_load_n(image + rva_mp_flag, __ATOMIC_ACQUIRE) <= 2))
            QueryPerformanceCounter(&begin);
        BatchFeedback* history = nullptr;
        bool probing = false;
#endif
        AcquireSRWLockExclusive(&lock_);
#ifdef V3_PROFILE
        job_.queues = mode == 3 ? w : mode == 2 ? 1u : 0u;
        job_.admitted = 0;
        job_.open = true;
        job_.slices = 1;
        for (unsigned i = 0; i < w; ++i) job_.retry[i] = false;
        if (job_.queues) {
            blocks = blocks_per_worker * w;
            for (unsigned i = 0; i < job_.queues; ++i)
                job_.queues_at[i].next.store(i * blocks / job_.queues, std::memory_order_relaxed);
            if (mode == 3) {
                // Other movements can add many support calls. Cap the estimate since
                // a row with no self support will skip all of them.
                const auto grain = min_chunk_pops / blocks_per_worker / (hc.other_count ? 2 : 1);
                while (job_.slices < max_slices && n / blocks >= 2 * job_.slices * grain)
                    job_.slices *= 2;
                for (unsigned i = 0; i < w; ++i) job_.queues_at[i].finished.QuadPart = 0;
                history = &feedback_[BatchFeedback::bucket(n, hc.other_count)];
                probing = history->probe(session, w, job_.slices) && begin.QuadPart > 0 &&
                          w == total_workers && job_.slices < max_slices && n / blocks >= 4 * job_.slices;
                if (probing) job_.slices *= 2;
                if (job_.slices > 1) {
                    for (unsigned i = 0; i < blocks; ++i)
                        job_.children[i].next.store(1, std::memory_order_relaxed);
                }
            }
        }
        const bool trace = trace_pool.load(std::memory_order_relaxed);
        LARGE_INTEGER start{}, end{};
#endif
        job_.rows = rows;
        job_.hc = &hc;
        job_.tls_snap = tls_snap;
        job_.workers = w;
        job_.remaining.store(w - 1, std::memory_order_relaxed);
        ++job_.generation;
#ifdef V3_PROFILE
        // A large batch may have grown the pool well beyond the next batch's budget.
        if (mode == 3 && w - 1 < num_helpers_) {
            for (unsigned i = 1; i < w; ++i) WakeConditionVariable(&work_cv_);
        } else {
            WakeAllConditionVariable(&work_cv_);
        }
#else
        WakeAllConditionVariable(&work_cv_);
#endif
        ReleaseSRWLockExclusive(&lock_);

        // The caller participates with its own TLS.
        exec_chunk(0, false);

#ifdef V3_PROFILE
        const unsigned count = blocks * job_.slices;
        unsigned merged = 0;
        auto merge = [&](Partial& part) {
            out.add(part.sum);
            if (mode == 3) part.ready.store(false, std::memory_order_relaxed);
        };
        // Consume the published prefix once. The first gap still requires the lifetime join.
        if (mode == 3 && job_.remaining.load(std::memory_order_acquire) && begin.QuadPart > 0 &&
            session == session_reset::generation() &&
            (!image || __atomic_load_n(image + rva_mp_flag, __ATOMIC_ACQUIRE) <= 2)) {
            while (merged < count && job_.partials[merged].ready.load(std::memory_order_acquire))
                merge(job_.partials[merged++]);
            if (merged && merged < count) {
                pool_stats.early_batches.fetch_add(1, std::memory_order_relaxed);
                pool_stats.early_partials.fetch_add(merged, std::memory_order_relaxed);
            }
        }
        // Before closing admission, zero means all w-1 slots completed. Any late entrant
        // would receive tid == w, so leave open untouched until the next locked dispatch.
        const bool joined = mode == 3 && job_.remaining.load(std::memory_order_acquire) == 0;
        if (trace) QueryPerformanceCounter(&start);
#else
        constexpr bool joined = false;
#endif
        if (!joined) {
            AcquireSRWLockExclusive(&lock_);
#ifdef V3_PROFILE
            if (job_.queues) {
                job_.open = false;
                const auto skipped = w - 1 - job_.admitted;
                if (skipped) job_.remaining.fetch_sub(skipped, std::memory_order_acq_rel);
            }
#endif
            while (job_.remaining.load(std::memory_order_acquire) != 0) {
                SleepConditionVariableSRW(&done_cv_, &lock_, INFINITE, 0);
            }
            ReleaseSRWLockExclusive(&lock_);
        }

#ifdef V3_PROFILE
        if (trace) {
            QueryPerformanceCounter(&end);
            if (joined) pool_stats.join_skips.fetch_add(1, std::memory_order_relaxed);
            pool_stats.batches.fetch_add(1, std::memory_order_relaxed);
            pool_stats.rows.fetch_add(n, std::memory_order_relaxed);
            pool_stats.requested.fetch_add(total_workers, std::memory_order_relaxed);
            pool_stats.assigned.fetch_add(w, std::memory_order_relaxed);
            pool_stats.blocks.fetch_add(blocks, std::memory_order_relaxed);
            if (mode == 3 && hc.other_count) pool_stats.weighted.fetch_add(1, std::memory_order_relaxed);
            if (job_.slices > 1) pool_stats.split.fetch_add(blocks, std::memory_order_relaxed);
            pool_stats.skipped.fetch_add(w - 1 - job_.admitted, std::memory_order_relaxed);
            pool_stats.wait_ticks.fetch_add(end.QuadPart - start.QuadPart, std::memory_order_relaxed);
        }
        if (mode == 1) {
            for (unsigned i = 1; i < w; ++i)
                if (job_.retry[i]) exec_chunk(i, false);
        }
        for (; merged < count; ++merged) merge(job_.partials[merged]);
        if (history) {
            LARGE_INTEGER finish{};
            bool valid = QueryPerformanceCounter(&finish) && begin.QuadPart > 0 &&
                         finish.QuadPart > begin.QuadPart && w == total_workers &&
                         session == session_reset::generation() &&
                         (!image || __atomic_load_n(image + rva_mp_flag, __ATOMIC_ACQUIRE) <= 2);
            LONGLONG last = 0, second = 0;
            for (unsigned i = 0; i <= job_.admitted; ++i) {
                const auto t = job_.queues_at[i].finished.QuadPart;
                if (job_.retry[i] || (t && (t < begin.QuadPart || t > finish.QuadPart))) valid = false;
                if (t > last) { second = last; last = t; }
                else if (t > second) second = t;
            }
            if (probing) pool_stats.feedback_splits.fetch_add(1, std::memory_order_relaxed);
            if (valid && second) {
                const auto total = finish.QuadPart - begin.QuadPart;
                const auto tail = last - second;
                if (!probing) history->observe(total, tail);
                pool_stats.feedback_samples.fetch_add(1, std::memory_order_relaxed);
                pool_stats.batch_ticks.fetch_add(total, std::memory_order_relaxed);
                pool_stats.tail_ticks.fetch_add(tail, std::memory_order_relaxed);
            } else {
                history->observe(0, 0);
                pool_stats.feedback_rejected.fetch_add(1, std::memory_order_relaxed);
            }
        }
#else
        for (unsigned i = 0; i < blocks; ++i) out.add(job_.partials[i]);
#endif
        return out;
    }

private:
    struct WorkerArg {
        WorkerPool* pool = nullptr;
        unsigned tid = 0;
        unsigned generation = 0;
    };

    void exec_chunk(unsigned tid, bool bind_tls) {
        const unsigned w = job_.workers;
        if (tid >= w) return;
        const auto& rows = job_.rows;
        const std::size_t n = rows.count;
        const HoistedEvalCtx& hc = *job_.hc;
        auto* tls = bind_tls ? game_tls_block() : nullptr;
#ifdef V3_PROFILE
        if (bind_tls && schedule_mode.load(std::memory_order_relaxed)) {
            job_.retry[tid] = !tls || !tls[tls_off_dyn_init];
            if (job_.retry[tid]) return;
        }
#endif
        TlsBindGuard tls_guard(tls, job_.tls_snap);
        auto compute = [&](unsigned block, unsigned count) {
            const std::size_t size = n / count, rem = n % count;
            const std::size_t begin = block * size + (block < rem ? block : rem);
            const std::size_t end = begin + size + (block < rem);
            Accum6 acc{};
            rows.each(begin, end, [&](void* pop) { eval_pop_hoisted(acc, pop, hc); });
#ifdef V3_PROFILE
            job_.partials[block].sum = acc;
            if (job_.queues > 1) job_.partials[block].ready.store(true, std::memory_order_release);
#else
            job_.partials[block] = acc;
#endif
        };
#ifdef V3_PROFILE
        unsigned done = 0, stolen = 0, assisted = 0;
        const auto queues = job_.queues;
        const auto blocks = blocks_per_worker * w;
        const auto slices = job_.slices;
        // The owner has slice zero. Contenders may only take unstarted whole rows.
        auto take_children = [&](unsigned block) {
            auto& next = job_.children[block].next;
            unsigned count = 0;
            while (next.load(std::memory_order_relaxed) < slices) {
                const auto slice = next.fetch_add(1, std::memory_order_relaxed);
                if (slice >= slices) break;
                compute(block * slices + slice, blocks * slices);
                ++count;
            }
            return count;
        };
        for (unsigned p = 0; p < queues; ++p) {
            const unsigned owner = (tid + p) % queues;
            const unsigned stop = (owner + 1) * blocks / queues;
            for (;;) {
                const auto block = job_.queues_at[owner].next.fetch_add(1, std::memory_order_relaxed);
                if (block >= stop) break;
                compute(block * slices, blocks * slices);
                if (slices > 1) take_children(block);
                ++done;
                if (p) ++stolen;
            }
        }
        // All parents are claimed. Help finish their tails before leaving this TLS scope.
        if (slices > 1) {
            for (unsigned block = 0; block < blocks; ++block)
                assisted += take_children(block);
        }
        // Each admitted participant owns one timestamp until the batch joins.
        if (queues > 1 && (done || assisted) && !QueryPerformanceCounter(&job_.queues_at[tid].finished))
            job_.queues_at[tid].finished.QuadPart = -1;
        if (trace_pool.load(std::memory_order_relaxed)) {
            if (assisted) {
                pool_stats.assisted.fetch_add(assisted, std::memory_order_relaxed);
                if (!bind_tls) pool_stats.caller_assisted.fetch_add(assisted, std::memory_order_relaxed);
            }
            if (bind_tls) pool_stats.helper_blocks.fetch_add(queues ? done : 1, std::memory_order_relaxed);
            if (bind_tls && n < min_parallel_pops)
                pool_stats.small_helper_blocks.fetch_add(done, std::memory_order_relaxed);
            if (stolen) pool_stats.stolen.fetch_add(stolen, std::memory_order_relaxed);
        }
        if (queues) return;
#endif
        compute(tid, w);
    }

    static DWORD WINAPI worker_entry(LPVOID param) {
        auto* arg = static_cast<WorkerArg*>(param);
        WorkerPool* self = arg->pool;
        unsigned seen_gen = arg->generation;
        for (;;) {
            AcquireSRWLockExclusive(&self->lock_);
            while (self->job_.generation == seen_gen) {
                SleepConditionVariableSRW(&self->work_cv_, &self->lock_, INFINITE, 0);
            }
            seen_gen = self->job_.generation;
            unsigned tid = arg->tid;
#ifdef V3_PROFILE
            // A targeted wake can return any helper. Give entrants dense, unique slots.
            if (self->job_.queues > 1) tid = self->job_.admitted + 1;
#endif
            bool assigned = tid < self->job_.workers;
#ifdef V3_PROFILE
            assigned = assigned && self->job_.open;
            if (assigned) ++self->job_.admitted;
#endif
            ReleaseSRWLockExclusive(&self->lock_);

            if (assigned) {
#ifdef V3_PROFILE
                EvalGuard guard;
#endif
                self->exec_chunk(tid, true);
                if (self->job_.remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    AcquireSRWLockExclusive(&self->lock_);
                    WakeAllConditionVariable(&self->done_cv_);
                    ReleaseSRWLockExclusive(&self->lock_);
                }
            }
        }
    }

    SRWLOCK lock_{};
    CONDITION_VARIABLE work_cv_{};
    CONDITION_VARIABLE done_cv_{};
    WorkItem job_{};
#ifdef V3_PROFILE
    BatchFeedback feedback_[64]{};
#endif
    WorkerArg worker_args_[pool_capacity - 1]{};
    HANDLE handles_[pool_capacity - 1]{};
    unsigned num_helpers_ = 0;
    bool started_ = false;
    std::atomic<bool> busy_{false};
};

// Process-lifetime heap singleton: intentionally never destroyed under DLL_PROCESS_DETACH.
WorkerPool* pool() {
    static WorkerPool* const instance = new (std::nothrow) WorkerPool();
    return instance;
}

unsigned hw_thread_count([[maybe_unused]] std::size_t rows) noexcept {
#ifdef V3_PROFILE
    if (feature::combined_schedule()) {
        if (rows < min_chunk_pops) return 1;
        // Refresh independently of ideal-processor hints, which may be disabled.
        thread_local ULONGLONG refresh_at = 0;
        thread_local unsigned available = 1;
        const auto now = GetTickCount64();
        if (now >= refresh_at) {
            available = v3::caller_cpu_budget();
            refresh_at = now + 1000;
            pool_stats.last_budget.store(available, std::memory_order_relaxed);
        }
        return available;
    }
#endif
    static const unsigned cached = []() {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        return si.dwNumberOfProcessors > 0 ? static_cast<unsigned>(si.dwNumberOfProcessors) : 1u;
    }();
    return cached;
}

unsigned batch_workers(std::size_t rows, unsigned hw, [[maybe_unused]] std::size_t others) noexcept {
#ifdef V3_PROFILE
    if (feature::combined_schedule()) {
        if (hw <= 1 || rows < min_chunk_pops) return 1;
        const auto rows_per_worker = min_chunk_pops / (others ? 2 : 1);
        const auto demand = std::max<std::size_t>(2, rows / rows_per_worker);
        return static_cast<unsigned>(std::min<std::size_t>(demand, std::min(hw, pool_capacity)));
    }
#endif
    return choose_workers(rows, hw);
}

// Snapshot the calling simulation thread's read-only game TLS context.
// Verified from 1.15.3 PE: TLS[0x44] is MSVC __dyn_tls_init (== 1 on every started thread);
// 0x7d2800 reads TLS[0x86b0/0x86f8/0x6178], 0x35bb480 reads TLS[0x6190/0x596c].
inline bool snapshot_caller_tls(TlsContext& out) noexcept {
    if (load_u<std::uint32_t>(image + rva_tls_index) != 0u) return false;
    const unsigned char* tls = game_tls_block();
    if (!tls || tls[tls_off_dyn_init] == 0u) return false;

    std::uint64_t ctx_id = 0;
    if ((load_u<std::uint32_t>(tls + tls_off_ctx_bits) & 1u) != 0u) {
        ctx_id = load_u<std::uint64_t>(tls + tls_off_ctx_id);
    } else {
        native_tls_ctx_init(&ctx_id);
    }
    const std::int32_t ctx_i32 = static_cast<std::int32_t>(ctx_id);
    if (ctx_i32 < 0 || ctx_i32 >= 0x10) return false;

    out.ctx_id = ctx_id;
    out.prev_ctx = load_u<std::uint64_t>(tls + tls_off_prev_ctx);
    out.f6190 = load_u<std::uint16_t>(tls + tls_off_flag_6190);
    out.f596c = tls[tls_off_flag_596c];
    return true;
}

template<std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

bool call_bool_vfn0(void* obj) {
    auto* vtbl = load_u<void* const*>(obj);
    return reinterpret_cast<BoolVfn>(vtbl[0])(obj);
}

bool call_bool_vfn1(void* obj) {
    auto* vtbl = load_u<void* const*>(obj);
    return reinterpret_cast<BoolVfn>(vtbl[1])(obj);
}

std::int64_t* WINAPI on_cnpm_eval(unsigned char* mov_type, std::int64_t* out,
                                  unsigned char* country, std::int32_t flag) {
    const auto role = image ? __atomic_load_n(image + rva_mp_flag, __ATOMIC_ACQUIRE) : 3;
    if (role > 2 || !mov_type || !out || !country || in_eval ||
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - image_base != rva_cnpm_ret ||
        load_u<std::int32_t>(image + rva_db_init_flag) == 0) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }
    // Re-entry must never overwrite a list still borrowed by this call's helpers.
    thread_local ThreadScratch scratch;
    EvalGuard guard{&scratch};

    const unsigned char* g_ptr = load_u<const unsigned char*>(image + rva_ctx_global);
    if (!g_ptr) return orig_cnpm_eval(mov_type, out, country, flag);
    const unsigned char* r12 = load_u<const unsigned char*>(g_ptr + 0x608);
    if (!r12) return orig_cnpm_eval(mov_type, out, country, flag);
    const unsigned char* r11 = load_u<const unsigned char*>(r12 + 0x120);
    if (!r11) return orig_cnpm_eval(mov_type, out, country, flag);

    // Lookup pop vector for country (exact 0xe5ef41..0xe5ef88).
    const std::uint32_t ctry_id = load_u<std::uint32_t>(country + 0x18);
    const std::uint32_t idx = ctry_id & 0x00ffffffu;
    if (idx >= load_u<std::uint32_t>(r11 + 0x16ac)) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }
    const unsigned char* id_map = load_u<const unsigned char*>(r11 + 0x16a0);
    if (!id_map || load_u<std::uint32_t>(id_map + static_cast<std::size_t>(idx) * 8u) != ctry_id) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }
    const std::int64_t vec_idx = load_u<std::int32_t>(id_map + static_cast<std::size_t>(idx) * 8u + 4);
    const unsigned char* vec_base = load_u<const unsigned char*>(r11 + 0x16b8);
    if (!vec_base || vec_idx < 0) return orig_cnpm_eval(mov_type, out, country, flag);
    const unsigned char* vec_hdr = vec_base + (vec_idx << 5);
    if (vec_hdr[0x18] == 0) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }
    void* const* pops = load_u<void* const*>(vec_hdr);
    const std::int32_t pop_count = load_u<std::int32_t>(vec_hdr + 0x0c);
    if (!pops || pop_count <= 0) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }

    const auto* other_ids = load_u<const std::int32_t*>(country + 0x430);
    const std::int32_t other_count = load_u<std::int32_t>(country + 0x43c);
    if (other_count < 0 || (other_count > 0 && !other_ids)) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }

    TlsContext tls_snap{};
    if (!snapshot_caller_tls(tls_snap)) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }

    void* self_type_def = load_u<void*>(mov_type);
    if (!self_type_def) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }

    unsigned char* mov = native_lookup_mov(country, mov_type);
    if (!mov) return orig_cnpm_eval(mov_type, out, country, flag);

    const std::int32_t mov_id = call_bool_vfn1(mov) ? load_u<std::int32_t>(mov + 0x190) : 0;
    const bool p_cult = call_bool_vfn0(load_u<void*>(mov_type + 0x08));
    const bool p_rel = call_bool_vfn0(load_u<void*>(mov_type + 0x10));

    FilteredRows rows{pops, static_cast<std::size_t>(pop_count)};
    try {
        if (flag != 0) {
            const void* want_cult = load_u<void*>(mov_type + 0x08);
            const void* want_rel = load_u<void*>(mov_type + 0x10);
            rows = filter_pops_by_flag(
                pops, rows.count, p_cult, p_rel, want_rel,
                [](void* p) noexcept {
                    return load_u<std::int32_t>(static_cast<const unsigned char*>(p) + 0x48);
                },
                [want_cult](std::int32_t cid) noexcept {
                    const unsigned char* cult = native_lookup_cult(&cid);
                    return cult && load_u<void*>(cult + 0x38) == want_cult;
                },
                [](void* p) noexcept {
                    return load_u<const void*>(static_cast<const unsigned char*>(p) + 0x18);
                },
                scratch.filtered_pops, role == 0);
#ifdef V3_PROFILE
            filter_calls.fetch_add(1, std::memory_order_relaxed);
            const auto copied = scratch.filtered_pops.indices.size() + scratch.filtered_pops.copied.size();
            borrowed_rows.fetch_add(rows.count - copied, std::memory_order_relaxed);
            copied_rows.fetch_add(copied, std::memory_order_relaxed);
#endif
            if (!rows.count) {
                *out = 0;
                calls_fast.fetch_add(1, std::memory_order_relaxed);
                pops_fast.fetch_add(static_cast<unsigned long long>(pop_count), std::memory_order_relaxed);
                return out;
            }
        }
        scratch.reserve_movements(other_count, role == 0);
    } catch (const std::bad_alloc&) {
#ifdef V3_PROFILE
        alloc_fallbacks.fetch_add(1, std::memory_order_relaxed);
#endif
        return orig_cnpm_eval(mov_type, out, country, flag);
    }

    // Hoist & resolve all existing movements in country+0x430 once, pinning their ctrl refcounts
    // via RAII guard so parallel workers execute zero 0x9c6d50 lookups and zero lock inc/xadd ops.
    const std::int32_t self_id8 = load_u<std::int32_t>(mov + 8);
    for (std::int32_t j = 0; j < other_count; ++j) {
        const std::int32_t oid = other_ids[j];
        unsigned char* om = native_lookup_mov_id(&oid);
        if (!om) {
            return orig_cnpm_eval(mov_type, out, country, flag);
        }
        if (load_u<std::int32_t>(om + 8) == self_id8) continue;
        void* om_type_def = load_u<void*>(om + 0x178);
        if (!om_type_def) {
            return orig_cnpm_eval(mov_type, out, country, flag);
        }
        scratch.other_slots.push_back(OtherMovSlot{
            om_type_def,
            om,
            load_u<std::int32_t>(om + 0x190),
            load_u<void*>(om + 0x2f8),
        });
    }

    void* self_ctrl = load_u<void*>(mov + 0x2f8);
    pin_ctrl(self_ctrl);
    for (const auto& om : scratch.other_slots) {
        pin_ctrl(om.ctrl);
    }
    struct CtrlPinGuard {
        void* self_c;
        const std::vector<OtherMovSlot>& others;
        ~CtrlPinGuard() noexcept {
            for (const auto& om : others) unpin_ctrl(om.ctrl);
            unpin_ctrl(self_c);
        }
    } pin_guard{self_ctrl, scratch.other_slots};

    HoistedEvalCtx hc{};
    hc.self_type_def = self_type_def;
    hc.self_type_ptr = mov_type;
    hc.self_id_190 = mov_id;
    hc.self_ctrl = self_ctrl;
    hc.self_chars_vec = mov + 0x148;
    hc.others = scratch.other_slots.data();
    hc.other_count = scratch.other_slots.size();
    hc.support_cap_mul = load_u<std::int64_t>(image + rva_support_cap_mul);

    Accum6 sum{};
    const unsigned workers = batch_workers(rows.count, hw_thread_count(rows.count), hc.other_count);
    bool ran_parallel = false;
    if (workers > 1) {
        WorkerPool* wp = pool();
        if (wp && wp->try_acquire()) {
            struct PoolBusyGuard {
                WorkerPool* p;
                ~PoolBusyGuard() noexcept { p->release(); }
            } busy_guard{wp};
            if (wp->ensure_started(workers)) {
                sum = wp->run(rows, hc, tls_snap, workers);
                ran_parallel = true;
            }
        }
    }
    if (!ran_parallel) {
        rows.each(0, rows.count, [&](void* pop) { eval_pop_hoisted(sum, pop, hc); });
    }

    *out = compute_final_support(
        sum,
        load_u<std::int64_t>(image + rva_weight_pop),
        load_u<std::int64_t>(image + rva_weight_wealth),
        load_u<std::int64_t>(image + rva_weight_pol));

    calls_fast.fetch_add(1, std::memory_order_relaxed);
    pops_fast.fetch_add(static_cast<unsigned long long>(pop_count), std::memory_order_relaxed);
    return out;
}

} // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;

    // Verify Victoria 3 1.15.3 PE signatures (all 18 verified against 1.15.3 binary).
    if (!matches(base, rva_cnpm_eval,
                 "\x48\x89\x5c\x24\x10\x44\x89\x4c\x24\x20\x55\x56\x57\x41\x54\x41"
                 "\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec\x00\x01\x00") ||
        !matches(base, rva_cnpm_site,
                 "\x4d\x8b\xc6\x48\x8d\x55\xef\x48\x8b\xcf\xe8\xac\x2a\x00\x00") ||
        !matches(base, rva_cnpm_loop_site,
                 "\x48\x8b\x13\x48\x8d\x4d\xbf\xe8\xa3\x04\x00\x00\x48\x83\xc3\x08") ||
        !matches(base, rva_cnpm_pop_iter,
                 "\x4c\x8b\xdc\x53\x55\x56\x57\x48\x83\xec\x68\x48\x8b\x39\x48\x8b"
                 "\xea\x48\x8b\xf1\x48\x8b\x07\x83\x38\x00\x74\x46\x48\x8b\x47\x08") ||
        !matches(base, rva_cnpm_other_mov,
                 "\x48\x89\x5c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x83\xec\x40\x4d"
                 "\x8b\xd1\x48\x8b\xfa\x4c\x8d\x89\x78\x01\x00\x00\x4d\x8b\x19\x48") ||
        !matches(base, rva_cnpm_support,
                 "\x48\x8b\xc4\x48\x89\x58\x20\x48\x89\x50\x10\x48\x89\x48\x08\x55"
                 "\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x58\xfa\xff") ||
        !matches(base, rva_lookup_mov,
                 "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48") ||
        !matches(base, rva_release_ctrl,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57") ||
        !matches(base, rva_lookup_cult,
                 "\x48\x83\xec\x58\x48\x8b\x05\x75\x27\x32\x05\x8b\x11\x48\x85\xc0") ||
        !matches(base, rva_lookup_mov_id,
                 "\x48\x83\xec\x58\x48\x8b\x05\xbd\x55\x2e\x05\x8b\x11\x48\x85\xc0") ||
        !matches(base, rva_pop_can_pol,
                 "\x40\x53\x48\x83\xec\x20\x48\x8b\x41\x10\x0f\xb6\x50\x40\xc0\xea") ||
        !matches(base, rva_pop_size,
                 "\x40\x53\x48\x83\xec\x20\x48\x8b\x01\x48\x8b\xd9\xff\x50\x08\x84") ||
        !matches(base, rva_pop_wealth,
                 "\x40\x53\x48\x83\xec\x30\x48\x8b\x01\x48\x8b\xd9\xff\x50\x08\x84") ||
        !matches(base, rva_pop_pol_str,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x8b\x59\x08\x48\x8b\x3d") ||
        !matches(base, rva_tls_ctx_init,
                 "\x40\x53\x48\x83\xec\x20\x48\x8b\xd9\xb9\x40\x00\x00\x00\x65\x48") ||
        !matches(base, rva_tls_cb0,
                 "\x83\xfa\x02\x75\x60\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x8b") ||
        !matches(base, rva_ctx_default_site,
                 "\x48\x8b\x05\xac\x80\x65\x01") ||
        !matches(base, rva_support_cap_site,
                 "\x4c\x8b\x15\x2e\x51\xde\x04")) {
        return false;
    }

    image = base;
    image_base = reinterpret_cast<std::uintptr_t>(base);
    native_lookup_mov = reinterpret_cast<LookupMovFn>(base + rva_lookup_mov);
    native_lookup_cult = reinterpret_cast<LookupByIdFn>(base + rva_lookup_cult);
    native_lookup_mov_id = reinterpret_cast<LookupByIdFn>(base + rva_lookup_mov_id);
    native_pop_can_pol = reinterpret_cast<PopCanPolFn>(base + rva_pop_can_pol);
    native_pop_size = reinterpret_cast<PopSizeFn>(base + rva_pop_size);
    native_pop_wealth = reinterpret_cast<PopPairFn>(base + rva_pop_wealth);
    native_pop_pol_str = reinterpret_cast<PopPairFn>(base + rva_pop_pol_str);
    native_calc_support = reinterpret_cast<CalcSupportFn>(base + rva_cnpm_support);
    native_tls_ctx_init = reinterpret_cast<TlsCtxInitFn>(base + rva_tls_ctx_init);
    native_release_ctrl = reinterpret_cast<ReleaseCtrlFn>(base + rva_release_ctrl);
    native_rt_block_base = reinterpret_cast<RtBlockBaseFn>(base + rva_rt_get_size);

    return MH_CreateHook(base + rva_cnpm_eval, reinterpret_cast<void*>(on_cnpm_eval),
                         reinterpret_cast<void**>(&orig_cnpm_eval)) == MH_OK;
}

#ifdef V3_PROFILE
bool schedule_tracing() noexcept {
    return trace_pool.load(std::memory_order_acquire);
}

void init_schedule(std::uint64_t mode, bool record, std::uint64_t requested_mode) {
    trace_pool.store(false, std::memory_order_relaxed);
    schedule_mode.store(0, std::memory_order_relaxed);
    if (!record || requested_mode != feature::player || (mode & feature::cnpm_fast) == 0) return;
    wchar_t mask[22]{}, option[2]{};
    std::uint64_t selected = 0;
    const auto n = GetEnvironmentVariableW(L"V3PERF_TASK_TEST", mask, 22);
    if (!n || n >= 22 || !mp_unlock::parse_unlock_env_digits(mask, selected, 21) ||
        selected != requested_mode || GetEnvironmentVariableW(L"V3PERF_SCHEDULE", option, 2) != 1 ||
        option[0] < L'0' || option[0] > L'3') return;
    schedule_mode.store(option[0] - L'0', std::memory_order_relaxed);
    trace_pool.store(true, std::memory_order_release);
}

void init_schedule(std::uint64_t mode, bool record) {
    init_schedule(mode, record, mode);
}

std::size_t pool_summary(char* buf, std::size_t cap) {
    if (!buf || !cap || !schedule_tracing()) return 0;
    const auto& s = pool_stats;
    LARGE_INTEGER hz{};
    QueryPerformanceFrequency(&hz);
    const auto n = std::snprintf(buf, cap,
        "[diag_cnpm_pool] mode=%u batches=%llu rows=%llu requested=%llu assigned=%llu blocks=%llu "
        "helper_blocks=%llu small_helper_blocks=%llu stolen=%llu skipped=%llu wait_ms=%.3f "
        "weighted=%llu split=%llu assisted=%llu caller_assisted=%llu last_budget=%u "
        "feedback_samples=%llu feedback_splits=%llu feedback_rejected=%llu batch_ms=%.3f tail_ms=%.3f "
        "early_batches=%llu early_partials=%llu join_skips=%llu\n",
        schedule_mode.load(), s.batches.load(), s.rows.load(), s.requested.load(), s.assigned.load(),
        s.blocks.load(), s.helper_blocks.load(), s.small_helper_blocks.load(), s.stolen.load(), s.skipped.load(),
        hz.QuadPart ? 1000.0 * s.wait_ticks.load() / hz.QuadPart : 0.0,
        s.weighted.load(), s.split.load(), s.assisted.load(), s.caller_assisted.load(), s.last_budget.load(),
        s.feedback_samples.load(), s.feedback_splits.load(), s.feedback_rejected.load(),
        hz.QuadPart ? 1000.0 * s.batch_ticks.load() / hz.QuadPart : 0.0,
        hz.QuadPart ? 1000.0 * s.tail_ticks.load() / hz.QuadPart : 0.0,
        s.early_batches.load(), s.early_partials.load(), s.join_skips.load());
    if (n >= 0 && static_cast<std::size_t>(n) < cap) return static_cast<std::size_t>(n);
    buf[0] = '\0';
    return 0;
}
void filter_stats(unsigned long long* out) noexcept {
    out[0] = filter_calls.load(std::memory_order_relaxed);
    out[1] = borrowed_rows.load(std::memory_order_relaxed);
    out[2] = copied_rows.load(std::memory_order_relaxed);
    out[3] = alloc_fallbacks.load(std::memory_order_relaxed);
}
#endif

void stats(unsigned long long* out) {
    if (!out) return;
    out[0] = calls_fast.load(std::memory_order_relaxed);
    out[1] = pops_fast.load(std::memory_order_relaxed);
}

} // namespace v3::cnpm_fast
