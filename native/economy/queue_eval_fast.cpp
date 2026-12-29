#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include "queue_eval_fast.hpp"
#ifdef V3_PROFILE
#include "../profiling/weekly_cost.hpp"
#include "../profiling/wall_profile.hpp"
#endif

namespace v3::queue_eval_fast {
namespace {

using Fn0918e00 = void (WINAPI*)(void*);
using Fn08f78f0 = std::uint16_t (WINAPI*)(unsigned char*, std::uint32_t, std::int32_t, void*);
using Fn0dda1c0 = DdaOut16* (WINAPI*)(const unsigned char*, DdaOut16*, const unsigned char*,
                                      std::uint64_t, const void*);
using Fn1867ba0 = void (WINAPI*)(const void*, const void*, const void*,
                                 std::uint32_t, std::uint32_t, std::uint64_t*, const void*);
using Fn08c60a0 = std::uint32_t (WINAPI*)(const unsigned char*, const unsigned char*,
                                          const unsigned char*);
using Fn09649b0 = std::uint32_t (WINAPI*)(const unsigned char*, const unsigned char*,
                                          const unsigned char*);
using Fn08f72b0 = void (WINAPI*)(const unsigned char*, const unsigned char*, std::int32_t,
                                 std::uint32_t, std::uint64_t*, void*);

constexpr std::uintptr_t kRvaFn0918e00 = 0x0918e00u;
constexpr std::uintptr_t kRvaFn08f78f0 = 0x08f78f0u;
constexpr std::uintptr_t kRvaFn0dda1c0 = 0x0dda1c0u;
constexpr std::uintptr_t kRvaFn1867ba0 = 0x1867ba0u;
constexpr std::uintptr_t kRvaFn08c60a0 = 0x08c60a0u;
constexpr std::uintptr_t kRvaFn09649b0 = 0x09649b0u;
constexpr std::uintptr_t kRvaFn08f72b0 = 0x08f72b0u;
constexpr std::uintptr_t kRvaFn0ddad80 = 0x0ddad80u;
constexpr std::uintptr_t kRvaFn1867a70 = 0x1867a70u;
constexpr std::uintptr_t kRvaFn1867b40 = 0x1867b40u;
constexpr std::uintptr_t kRvaFn0864020 = 0x0864020u;
constexpr std::uintptr_t kRvaFn0735ba0 = 0x0735ba0u;
constexpr std::uintptr_t kRvaFn0ddae80 = 0x0ddae80u;
constexpr std::uintptr_t kRvaSite08f731b = 0x08f731bu;
constexpr std::uintptr_t kRvaSite08f7a43 = 0x08f7a43u;
constexpr std::uintptr_t kRvaSite096e8b5 = 0x096e8b5u;
constexpr std::uintptr_t kRvaSite096ea88 = 0x096ea88u;
constexpr std::uintptr_t kRvaMpFlag = 0x5c9d578u;
constexpr std::uint64_t kHitFlushMask = 63u;

Fn0918e00 orig_0918e00 = nullptr;
Fn08f78f0 orig_08f78f0 = nullptr;
Fn0dda1c0 orig_0dda1c0 = nullptr;
Fn1867ba0 orig_1867ba0 = nullptr;
Fn08c60a0 orig_08c60a0 = nullptr;
Fn09649b0 orig_09649b0 = nullptr;
Fn08f72b0 orig_08f72b0 = nullptr;
unsigned char* image = nullptr;
NativeDda628 g_native{};

alignas(64) std::atomic<unsigned long long> g_dda628_o1_hits{0};
alignas(64) std::atomic<unsigned long long> g_owner_scans{0};
alignas(64) std::atomic<unsigned long long> g_dda_memo_hits{0};
alignas(64) std::atomic<unsigned long long> g_f1867ba0_hits{0};
alignas(64) std::atomic<unsigned long long> g_valid_flips{0};

alignas(64) std::atomic<std::uint64_t> g_diag_0918_calls{0};
alignas(64) std::atomic<std::uint64_t> g_diag_0918_qpc_total{0};
alignas(64) std::atomic<std::uint64_t> g_diag_0918_qpc_max{0};
alignas(64) std::atomic<std::uint64_t> g_diag_mp_bypass{0};
alignas(64) std::atomic<std::uint64_t> g_diag_tooltip_bypass{0};
alignas(64) std::atomic<std::uint64_t> g_diag_ungated_08c60a0{0};
alignas(64) std::atomic<std::uint64_t> g_diag_ungated_09649b0{0};
alignas(64) std::atomic<std::uint64_t> g_diag_ungated_0dda1c0{0};

template <typename T>
__attribute__((noinline)) T* alloc_tls_once() noexcept {
    struct Holder {
        T* p = nullptr;
        ~Holder() noexcept { delete p; }
    };
    thread_local Holder h{};
    if (!h.p) h.p = new (std::nothrow) T();
    return h.p;
}

// Keep the frequently paired scope, counters, and lazy heap cache pointers in one trivially
// destructible MinGW TLS lookup so hot hooks incur zero __tls_guard/__cxa_thread_atexit overhead.
struct RuntimeScope : InvScopeState {
    std::uint64_t pending_mp_bypass = 0;
    std::uint64_t pending_tooltip_bypass = 0;
    std::uint64_t pending_ungated_08c60a0 = 0;
    std::uint64_t pending_ungated_09649b0 = 0;
    std::uint64_t pending_ungated_0dda1c0 = 0;
    MultiOwnerCountIndex* owner = nullptr;
    QueueCountIndex* queue = nullptr;
    ForeignBucketIndex* foreign = nullptr;
    Dda1c0Cache<kDdaMemoSlots>* dda = nullptr;
    F1867ba0Cache<kF1867ba0MemoSlots>* f1867 = nullptr;

    MultiOwnerCountIndex* counts() noexcept {
        if (!owner) owner = alloc_tls_once<MultiOwnerCountIndex>();
        return owner;
    }
    QueueCountIndex* queues() noexcept {
        if (!queue) queue = alloc_tls_once<QueueCountIndex>();
        return queue;
    }
    ForeignBucketIndex* foreigns() noexcept {
        if (!foreign) foreign = alloc_tls_once<ForeignBucketIndex>();
        return foreign;
    }
    Dda1c0Cache<kDdaMemoSlots>* dda_memo() noexcept {
        if (!dda) dda = alloc_tls_once<Dda1c0Cache<kDdaMemoSlots>>();
        return dda;
    }
    F1867ba0Cache<kF1867ba0MemoSlots>* f1867ba0_memo() noexcept {
        if (!f1867) f1867 = alloc_tls_once<F1867ba0Cache<kF1867ba0MemoSlots>>();
        return f1867;
    }
#ifdef V3_PROFILE
    std::uint64_t evictions() const noexcept { return owner ? owner->evict_resets : 0; }
#endif
};
static_assert(std::is_trivially_destructible_v<RuntimeScope>);
thread_local RuntimeScope tl_scope{};
thread_local std::uint64_t tl_pending_dda628 = 0;
thread_local std::uint64_t tl_pending_dda_memo = 0;
thread_local std::uint64_t tl_pending_1867ba0 = 0;

std::uint64_t qpc_now() noexcept {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return static_cast<std::uint64_t>(li.QuadPart);
}

#ifdef V3_PROFILE
struct ProfTimer {
    std::atomic<unsigned long long> calls{0};
    std::atomic<unsigned long long> ticks{0};
    std::atomic<unsigned long long> max_ticks{0};

    void record(std::uint64_t dt) noexcept {
        calls.fetch_add(1, std::memory_order_relaxed);
        ticks.fetch_add(dt, std::memory_order_relaxed);
        unsigned long long prev = max_ticks.load(std::memory_order_relaxed);
        while (dt > prev && !max_ticks.compare_exchange_weak(
                   prev, dt, std::memory_order_relaxed, std::memory_order_relaxed)) {
        }
    }
};

alignas(64) ProfTimer g_prof_0918e00{};
alignas(64) ProfTimer g_prof_dda628_o1{};
alignas(64) ProfTimer g_prof_ensure_owner{};
alignas(64) ProfTimer g_prof_orig_dda1c0{};
alignas(64) ProfTimer g_prof_1867ba0_gated{};
alignas(64) ProfTimer g_prof_1867ba0_ungated{};

alignas(64) std::atomic<unsigned long long> g_miss_flags_hi0{0};
alignas(64) std::atomic<unsigned long long> g_miss_btype_x10{0};
alignas(64) std::atomic<unsigned long long> g_miss_group_null_or_x40{0};
alignas(64) std::atomic<unsigned long long> g_miss_can_expand0{0};
alignas(64) std::atomic<unsigned long long> g_miss_special_a{0};
alignas(64) std::atomic<unsigned long long> g_miss_special_b{0};
alignas(64) std::atomic<unsigned long long> g_miss_group_ok0{0};
alignas(64) std::atomic<unsigned long long> g_miss_ensure_fail{0};
alignas(64) std::atomic<unsigned long long> g_miss_tooltip_nonnull{0};
alignas(64) std::atomic<unsigned long long> g_miss_other{0};

alignas(64) std::atomic<unsigned long long> g_flip_1to0{0};
alignas(64) std::atomic<unsigned long long> g_flip_0to1{0};
alignas(64) std::atomic<unsigned long long> g_flip_ret_a{0};
alignas(64) std::atomic<unsigned long long> g_flip_ret_b{0};
alignas(64) std::atomic<unsigned long long> g_flip_other_ret{0};
alignas(64) std::atomic<unsigned long long> g_count_index_resets{0};
alignas(64) std::atomic<unsigned long long> g_dda_epoch_wipes{0};
alignas(64) std::atomic<unsigned long long> g_q_hits{0};
alignas(64) std::atomic<unsigned long long> g_q_scans{0};
alignas(64) std::atomic<unsigned long long> g_f_hits{0};
alignas(64) std::atomic<unsigned long long> g_f_scans{0};
alignas(64) std::atomic<unsigned long long> g_f8f72b0_hits{0};
thread_local std::uint64_t tl_pending_q_hits = 0;
thread_local std::uint64_t tl_pending_f_hits = 0;
thread_local std::uint64_t tl_pending_8f72b0_hits = 0;

void record_dda628_miss_reason(Dda628MissReason r) noexcept {
    switch (r) {
        case Dda628MissReason::flags_hi0: g_miss_flags_hi0.fetch_add(1, std::memory_order_relaxed); break;
        case Dda628MissReason::btype_x10: g_miss_btype_x10.fetch_add(1, std::memory_order_relaxed); break;
        case Dda628MissReason::group_null_or_x40: g_miss_group_null_or_x40.fetch_add(1, std::memory_order_relaxed); break;
        case Dda628MissReason::can_expand0: g_miss_can_expand0.fetch_add(1, std::memory_order_relaxed); break;
        case Dda628MissReason::special_a: g_miss_special_a.fetch_add(1, std::memory_order_relaxed); break;
        case Dda628MissReason::special_b: g_miss_special_b.fetch_add(1, std::memory_order_relaxed); break;
        case Dda628MissReason::group_ok0: g_miss_group_ok0.fetch_add(1, std::memory_order_relaxed); break;
        case Dda628MissReason::ensure_fail: g_miss_ensure_fail.fetch_add(1, std::memory_order_relaxed); break;
        case Dda628MissReason::none: g_miss_other.fetch_add(1, std::memory_order_relaxed); break;
    }
}
#endif

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

template <typename T>
inline void record_hit(std::atomic<T>& global, std::uint64_t& pending) noexcept {
    if ((++pending & kHitFlushMask) == 0) {
        global.fetch_add(static_cast<T>(kHitFlushMask + 1), std::memory_order_relaxed);
        pending = 0;
    }
}

inline void flush_pending(std::atomic<std::uint64_t>& global, std::uint64_t& pending) noexcept {
    if (pending != 0) {
        global.fetch_add(pending, std::memory_order_relaxed);
        pending = 0;
    }
}

void WINAPI on_0918e00(void* country) {
    thread_local std::uint64_t tl_session = 1;
    if (session_reset::changed(tl_session)) {
        if (++tl_scope.inv_epoch == 0) tl_scope.inv_epoch = 1;
        tl_scope.bump_count_epoch();
        tl_scope.bump_dda_epoch();
        tl_scope.bump_queue_epoch();
        tl_scope.bump_foreign_epoch();
    }
#ifdef V3_PROFILE
    v3::weekly::Child cost;
#endif
    const std::uint64_t t0 = qpc_now();
#ifdef V3_PROFILE
    const std::uint64_t evicts_before = tl_scope.evictions();
#endif
    {
        InvScopeGuard guard(tl_scope);
        orig_0918e00(country);
    }
    const std::uint64_t t1 = qpc_now();
    const std::uint64_t dt = (t1 >= t0) ? (t1 - t0) : 0ULL;
    g_diag_0918_calls.fetch_add(1, std::memory_order_relaxed);
    g_diag_0918_qpc_total.fetch_add(dt, std::memory_order_relaxed);
    std::uint64_t prev_max = g_diag_0918_qpc_max.load(std::memory_order_relaxed);
    while (dt > prev_max && !g_diag_0918_qpc_max.compare_exchange_weak(
               prev_max, dt, std::memory_order_relaxed, std::memory_order_relaxed)) {
    }
    if (!tl_scope.active()) {
#ifdef V3_PROFILE
        cost.queue(dt);
#endif
        flush_pending(g_diag_mp_bypass, tl_scope.pending_mp_bypass);
        flush_pending(g_diag_tooltip_bypass, tl_scope.pending_tooltip_bypass);
    }
#ifdef V3_PROFILE
    g_prof_0918e00.record(dt);
    const std::uint64_t evicts_delta = tl_scope.evictions() - evicts_before;
    if (evicts_delta > 0) {
        g_count_index_resets.fetch_add(evicts_delta, std::memory_order_relaxed);
    }
#endif
}

std::uint16_t WINAPI on_08f78f0(unsigned char* entry, std::uint32_t edx_queued,
                                std::int32_t r8d_rem_slots, void* r9_tooltip) {
    if (tl_scope.active()) {
        const std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
        if (mp_flag > 2) {
            record_hit(g_diag_mp_bypass, tl_scope.pending_mp_bypass);
        } else if (entry != nullptr) {
            const auto ret_rva = static_cast<std::uintptr_t>(
                reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
                reinterpret_cast<std::uintptr_t>(image));
            const bool old_active = (load_pod<std::uint8_t>(entry + 0x40u) != 0u);
            const std::uint16_t ret = orig_08f78f0(entry, edx_queued, r8d_rem_slots, r9_tooltip);
            const bool new_active = ((ret & 0xffu) != 0u);
            if (old_active != new_active) {
                g_valid_flips.fetch_add(1, std::memory_order_relaxed);
                tl_scope.bump_dda_epoch();
#ifdef V3_PROFILE
                g_dda_epoch_wipes.fetch_add(1, std::memory_order_relaxed);
                if (old_active) g_flip_1to0.fetch_add(1, std::memory_order_relaxed);
                else g_flip_0to1.fetch_add(1, std::memory_order_relaxed);
                if (ret_rva == kRet8f78f0SiteA) g_flip_ret_a.fetch_add(1, std::memory_order_relaxed);
                else if (ret_rva == kRet8f78f0SiteB) g_flip_ret_b.fetch_add(1, std::memory_order_relaxed);
                else g_flip_other_ret.fetch_add(1, std::memory_order_relaxed);
#endif
                if (!is_known_queue_loop_ret(ret_rva)) {
                    tl_scope.bump_count_epoch();
                    tl_scope.bump_queue_epoch();
                    tl_scope.bump_foreign_epoch();
#ifdef V3_PROFILE
                    g_count_index_resets.fetch_add(1, std::memory_order_relaxed);
#endif
                } else {
                    if (tl_scope.owner &&
                        !tl_scope.owner->apply_entry_flip(tl_scope.inv_epoch, tl_scope.count_epoch,
                                                          entry, new_active)) {
                        tl_scope.bump_count_epoch();
#ifdef V3_PROFILE
                        g_count_index_resets.fetch_add(1, std::memory_order_relaxed);
#endif
                    }
                    if (tl_scope.queue &&
                        !tl_scope.queue->apply_entry_flip(tl_scope.inv_epoch, tl_scope.queue_epoch,
                                                          entry, new_active)) {
                        tl_scope.bump_queue_epoch();
                    }
                    if (ret_rva == kRet8f78f0SiteB) {
                        tl_scope.bump_foreign_epoch();
                    }
                }
            }
            return ret;
        }
    }
    return orig_08f78f0(entry, edx_queued, r8d_rem_slots, r9_tooltip);
}

DdaOut16* eval_dda1c0_core(const unsigned char* state_rcx, DdaOut16* out_rdx,
                           const unsigned char* btype_r8, std::uint64_t flags_r9) {
    bool scanned = false;
    MultiOwnerCountIndex* const counts = tl_scope.counts();
#ifdef V3_PROFILE
    Dda628MissReason miss_reason = Dda628MissReason::none;
    std::uint64_t ensure_dt = 0;
    const std::uint64_t t_o1 = qpc_now();
    const bool hit_o1 = counts != nullptr && try_eval_dda628_o1(
        state_rcx, out_rdx, btype_r8, flags_r9,
        tl_scope.inv_epoch, tl_scope.count_epoch,
        *counts, g_native, scanned,
        &miss_reason, &qpc_now, &ensure_dt);
    if (scanned) {
        g_prof_ensure_owner.record(ensure_dt);
    }
    if (hit_o1) {
        g_prof_dda628_o1.record(qpc_now() - t_o1);
#else
    if (counts != nullptr &&
        try_eval_dda628_o1(state_rcx, out_rdx, btype_r8, flags_r9,
                           tl_scope.inv_epoch, tl_scope.count_epoch,
                           *counts, g_native, scanned)) {
#endif
        if (scanned) {
            g_owner_scans.fetch_add(1, std::memory_order_relaxed);
        }
        record_hit(g_dda628_o1_hits, tl_pending_dda628);
        return out_rdx;
    }

    const std::uint64_t dda_ep = tl_scope.dda_epoch;
    Dda1c0Cache<kDdaMemoSlots>* const dda_memo = tl_scope.dda_memo();
    DdaOut16 cached{};
    if (dda_memo && dda_memo->lookup(dda_ep, state_rcx, btype_r8, flags_r9, cached)) {
        *out_rdx = cached;
        record_hit(g_dda_memo_hits, tl_pending_dda_memo);
        return out_rdx;
    }
#ifdef V3_PROFILE
    record_dda628_miss_reason(miss_reason);
    const std::uint64_t t_orig = qpc_now();
#endif
    DdaOut16* const res = orig_0dda1c0(state_rcx, out_rdx, btype_r8, flags_r9, nullptr);
#ifdef V3_PROFILE
    g_prof_orig_dda1c0.record(qpc_now() - t_orig);
#endif
    if (dda_memo && res != nullptr && dda_ep != 0 && tl_scope.dda_epoch == dda_ep) {
        dda_memo->store(dda_ep, state_rcx, btype_r8, flags_r9, *res);
    }
    return res;
}

DdaOut16* WINAPI on_0dda1c0(const unsigned char* state_rcx, DdaOut16* out_rdx,
                            const unsigned char* btype_r8, std::uint64_t flags_r9,
                            const void* tooltip_arg5) {
    if (tl_scope.active()) {
        const std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
        if (gate_dda1c0(true, mp_flag, state_rcx, out_rdx, btype_r8, tooltip_arg5)) {
            return eval_dda1c0_core(state_rcx, out_rdx, btype_r8, flags_r9);
        }
        if (mp_flag > 2) {
            record_hit(g_diag_mp_bypass, tl_scope.pending_mp_bypass);
#ifdef V3_PROFILE
            if (!wall_profile::active.load(std::memory_order_relaxed))
                return orig_0dda1c0(state_rcx, out_rdx, btype_r8, flags_r9, tooltip_arg5);
#endif
        } else if (tooltip_arg5 != nullptr) {
            record_hit(g_diag_tooltip_bypass, tl_scope.pending_tooltip_bypass);
        }
#ifdef V3_PROFILE
        if (mp_flag <= 2 && tooltip_arg5 != nullptr) {
            g_miss_tooltip_nonnull.fetch_add(1, std::memory_order_relaxed);
        } else {
            g_miss_other.fetch_add(1, std::memory_order_relaxed);
        }
        const std::uint64_t t_orig = qpc_now();
        DdaOut16* const res = orig_0dda1c0(state_rcx, out_rdx, btype_r8, flags_r9, tooltip_arg5);
        g_prof_orig_dda1c0.record(qpc_now() - t_orig);
        return res;
#endif
    } else {
        record_hit(g_diag_ungated_0dda1c0, tl_scope.pending_ungated_0dda1c0);
    }
    return orig_0dda1c0(state_rcx, out_rdx, btype_r8, flags_r9, tooltip_arg5);
}

std::uint32_t WINAPI on_08c60a0(const unsigned char* queue_rcx,
                                const unsigned char* btype_rdx,
                                const unsigned char* state_r8) {
    if (tl_scope.active()) {
        const std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
        if (mp_flag > 2) {
            record_hit(g_diag_mp_bypass, tl_scope.pending_mp_bypass);
        } else if (queue_rcx != nullptr && btype_rdx != nullptr && state_r8 != nullptr) {
            std::uint32_t out_count = 0u;
            bool scanned = false;
            QueueCountIndex* const q = tl_scope.queues();
            if (q && try_eval_08c60a0(queue_rcx, btype_rdx, state_r8,
                                      tl_scope.inv_epoch, tl_scope.queue_epoch,
                                      *q, out_count, scanned)) {
#ifdef V3_PROFILE
                if (scanned) g_q_scans.fetch_add(1, std::memory_order_relaxed);
                record_hit(g_q_hits, tl_pending_q_hits);
#endif
                return out_count;
            }
        }
    } else {
        record_hit(g_diag_ungated_08c60a0, tl_scope.pending_ungated_08c60a0);
#ifdef V3_PROFILE
        if (wall_profile::score_profile) {
            wall_profile::ScoreTimer timer(wall_profile::ScoreBatch::queue);
            return orig_08c60a0(queue_rcx, btype_rdx, state_r8);
        }
#endif
    }
    return orig_08c60a0(queue_rcx, btype_rdx, state_r8);
}

std::uint32_t WINAPI on_09649b0(const unsigned char* investor_rcx,
                                const unsigned char* btype_rdx,
                                const unsigned char* state_r8) {
    if (tl_scope.active()) {
        const std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
        if (mp_flag > 2) {
            record_hit(g_diag_mp_bypass, tl_scope.pending_mp_bypass);
        } else if (investor_rcx != nullptr && btype_rdx != nullptr && state_r8 != nullptr) {
            std::uint32_t out_count = 0u;
            std::uint32_t q_scans = 0u;
            bool f_scanned = false;
            QueueCountIndex* const q = tl_scope.queues();
            ForeignBucketIndex* const f = tl_scope.foreigns();
            if (q && f && try_eval_09649b0(investor_rcx, btype_rdx, state_r8,
                                           tl_scope.inv_epoch, tl_scope.queue_epoch,
                                           tl_scope.foreign_epoch,
                                           *q, *f, g_native.get_country,
                                           out_count, q_scans, f_scanned)) {
#ifdef V3_PROFILE
                if (q_scans > 0u) g_q_scans.fetch_add(q_scans, std::memory_order_relaxed);
                if (f_scanned) g_f_scans.fetch_add(1, std::memory_order_relaxed);
                record_hit(g_f_hits, tl_pending_f_hits);
#endif
                return out_count;
            }
        }
    } else {
        record_hit(g_diag_ungated_09649b0, tl_scope.pending_ungated_09649b0);
#ifdef V3_PROFILE
        if (wall_profile::score_profile) {
            wall_profile::ScoreTimer timer(wall_profile::ScoreBatch::investor);
            return orig_09649b0(investor_rcx, btype_rdx, state_r8);
        }
#endif
    }
    return orig_09649b0(investor_rcx, btype_rdx, state_r8);
}

void WINAPI on_08f72b0(const unsigned char* state_rcx,
                       const unsigned char* btype_rdx,
                       std::int32_t r8d_total_levels,
                       std::uint32_t r9d_rem_slots,
                       std::uint64_t* err_arg5,
                       void* tooltip_arg6) {
    if (tl_scope.active()) {
        const std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
        if (gate_8f72b0(true, mp_flag, state_rcx, btype_rdx, err_arg5, tooltip_arg6)) {
            const std::uint64_t flags40 =
                static_cast<std::uint64_t>(r9d_rem_slots) | (1ULL << 32u);
            DdaOut16 out{};
            DdaOut16* const res = eval_dda1c0_core(state_rcx, &out, btype_rdx, flags40);
            if (res != nullptr) {
                std::uint64_t err_val = *err_arg5;
                if (apply_8f72b0_result(*res, r8d_total_levels, err_val)) {
                    *err_arg5 = err_val;
#ifdef V3_PROFILE
                    record_hit(g_f8f72b0_hits, tl_pending_8f72b0_hits);
#endif
                    return;
                }
            }
        } else if (mp_flag > 2) {
            record_hit(g_diag_mp_bypass, tl_scope.pending_mp_bypass);
        } else if (tooltip_arg6 != nullptr) {
            record_hit(g_diag_tooltip_bypass, tl_scope.pending_tooltip_bypass);
        }
    }
    orig_08f72b0(state_rcx, btype_rdx, r8d_total_levels, r9d_rem_slots, err_arg5, tooltip_arg6);
}

void WINAPI on_1867ba0(const void* btype_rcx, const void* rdx_unused, const void* state_r8,
                       std::uint32_t r9d, std::uint32_t arg5, std::uint64_t* err_arg6,
                       const void* tooltip_arg7) {
    if (tl_scope.active()) {
        const std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
        const auto ret_rva = static_cast<std::uintptr_t>(
            reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
            reinterpret_cast<std::uintptr_t>(image));
        if (gate_1867ba0(true, mp_flag, ret_rva, btype_rcx, state_r8,
                         r9d, arg5, err_arg6, tooltip_arg7)) {
            const std::uint64_t dda_ep = tl_scope.dda_epoch;
            const std::uint64_t in_err = *err_arg6;
            F1867ba0Cache<kF1867ba0MemoSlots>* const memo_1867 = tl_scope.f1867ba0_memo();
            std::uint64_t cached_out = 0;
            if (memo_1867 && memo_1867->lookup(dda_ep, btype_rcx, state_r8, in_err, cached_out)) {
                *err_arg6 = cached_out;
                record_hit(g_f1867ba0_hits, tl_pending_1867ba0);
                return;
            }
#ifdef V3_PROFILE
            const std::uint64_t t0 = qpc_now();
#endif
            orig_1867ba0(btype_rcx, rdx_unused, state_r8, r9d, arg5, err_arg6, tooltip_arg7);
#ifdef V3_PROFILE
            g_prof_1867ba0_gated.record(qpc_now() - t0);
#endif
            if (memo_1867 && dda_ep != 0 && tl_scope.dda_epoch == dda_ep) {
                memo_1867->store(dda_ep, btype_rcx, state_r8, in_err, *err_arg6);
            }
            return;
        }
        if (mp_flag > 2) {
            record_hit(g_diag_mp_bypass, tl_scope.pending_mp_bypass);
#ifdef V3_PROFILE
            if (!wall_profile::active.load(std::memory_order_relaxed))
                return orig_1867ba0(btype_rcx, rdx_unused, state_r8, r9d, arg5, err_arg6, tooltip_arg7);
#endif
        } else if (tooltip_arg7 != nullptr) {
            record_hit(g_diag_tooltip_bypass, tl_scope.pending_tooltip_bypass);
        }
#ifdef V3_PROFILE
        const std::uint64_t t0 = qpc_now();
        orig_1867ba0(btype_rcx, rdx_unused, state_r8, r9d, arg5, err_arg6, tooltip_arg7);
        g_prof_1867ba0_ungated.record(qpc_now() - t0);
        return;
#endif
    }
    orig_1867ba0(btype_rcx, rdx_unused, state_r8, r9d, arg5, err_arg6, tooltip_arg7);
}

} // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;
    image = base;

    if (!matches(base, kRvaFn0918e00,
                 "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55"
                 "\x48\x8b\xec\x48\x83\xec\x60\x48") ||
        !matches(base, kRvaFn08f78f0,
                 "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57"
                 "\x48\x8b\xec\x48\x81\xec\x80\x00") ||
        !matches(base, kRvaFn0dda1c0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c"
                 "\x89\x4c\x24\x20\x55\x41\x54\x41") ||
        !matches(base, kRvaFn1867ba0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x55\x57\x41\x55\x41\x56"
                 "\x41\x57\x48\x8d\x6c\x24\x80\x48") ||
        !matches(base, kRvaFn08c60a0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48"
                 "\x8b\x02\x48\x8b\xf1\x48\x8b\xca") ||
        !matches(base, kRvaFn09649b0,
                 "\x4c\x89\x4c\x24\x20\x55\x56\x57\x48\x83\xec\x20\x49\x8b\x00\x48"
                 "\x8b\xe9\x49\x8b\xc8\x49\x8b\xf0") ||
        !matches(base, kRvaFn08f72b0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x55\x57\x41\x54\x41\x56"
                 "\x41\x57\x48\x8d\x6c\x24\xd9\x48") ||
        !matches(base, kRvaFn0ddad80,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48"
                 "\x8b\xb2\x68\x01\x00\x00\x48\x8b") ||
        !matches(base, kRvaFn1867a70,
                 "\x40\x57\x48\x83\xec\x40\x48\x8b\xf9\xe8\x92\xff\xff\xff\x84\xc0"
                 "\x75\x52\x48\x89\x5c\x24\x50\xe8") ||
        !matches(base, kRvaFn1867b40,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x40\x48\x8b\xf9\xe8\xae\xac"
                 "\xf6\xfe\x48\x8b\x18\x48\x85\xdb") ||
        !matches(base, kRvaFn0864020,
                 "\x40\x53\x48\x83\xec\x20\x48\x8b\x01\x48\x8b\xd9\xff\x10\x84\xc0"
                 "\x74\x25\x80\xbb\x80\x01\x00\x00") ||
        !matches(base, kRvaFn0735ba0,
                 "\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0"
                 "\x75\x67\x83\xfa\xff\x0f\x84\x8b") ||
        !matches(base, kRvaFn0ddae80,
                 "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x30\x83\x3d\x37\xaa\x68\x04"
                 "\x00\x48\x8b\xda\x48\x8b\xf9\x75") ||
        !matches(base, kRvaSite08f731b, "\xe8\xa0\x2e\x4e\x00") ||
        !matches(base, kRvaSite08f7a43, "\xe8\x58\x01\xf7\x00") ||
        !matches(base, kRvaSite096e8b5, "\xe8\x36\x90\xf8\xff") ||
        !matches(base, kRvaSite096ea88, "\xe8\x63\x8e\xf8\xff")) {
        return false;
    }

    g_native = NativeDda628{
        reinterpret_cast<std::uint8_t (*)(const unsigned char*, const unsigned char*)>(base + kRvaFn0ddad80),
        reinterpret_cast<std::uint8_t (*)(const unsigned char*)>(base + kRvaFn1867a70),
        reinterpret_cast<std::uint8_t (*)(const unsigned char*)>(base + kRvaFn1867b40),
        reinterpret_cast<std::uint8_t (*)(const unsigned char*)>(base + kRvaFn0864020),
        reinterpret_cast<const unsigned char* (*)(const std::uint32_t*)>(base + kRvaFn0735ba0),
        reinterpret_cast<unsigned char* (*)(const unsigned char*, const unsigned char*)>(base + kRvaFn0ddae80),
    };

    const std::uintptr_t hooks[7] = {
        kRvaFn0918e00, kRvaFn08f78f0, kRvaFn0dda1c0, kRvaFn1867ba0,
        kRvaFn08c60a0, kRvaFn09649b0, kRvaFn08f72b0
    };
    void* const detours[7] = {
        reinterpret_cast<void*>(on_0918e00),
        reinterpret_cast<void*>(on_08f78f0),
        reinterpret_cast<void*>(on_0dda1c0),
        reinterpret_cast<void*>(on_1867ba0),
        reinterpret_cast<void*>(on_08c60a0),
        reinterpret_cast<void*>(on_09649b0),
        reinterpret_cast<void*>(on_08f72b0),
    };
    void** const origs[7] = {
        reinterpret_cast<void**>(&orig_0918e00),
        reinterpret_cast<void**>(&orig_08f78f0),
        reinterpret_cast<void**>(&orig_0dda1c0),
        reinterpret_cast<void**>(&orig_1867ba0),
        reinterpret_cast<void**>(&orig_08c60a0),
        reinterpret_cast<void**>(&orig_09649b0),
        reinterpret_cast<void**>(&orig_08f72b0),
    };

    for (std::size_t i = 0; i < 7; ++i) {
        if (MH_CreateHook(base + hooks[i], detours[i], origs[i]) != MH_OK) {
            for (std::size_t j = 0; j < i; ++j) {
                MH_RemoveHook(base + hooks[j]);
                *origs[j] = nullptr;
            }
            return false;
        }
    }
    return true;
}

void stats(unsigned long long* out) {
    if (!out) return;
    if (!image) { out[0] = out[1] = out[2] = out[3] = out[4] = 0; return; }
    out[0] = g_dda628_o1_hits.load(std::memory_order_relaxed) + tl_pending_dda628;
    out[1] = g_owner_scans.load(std::memory_order_relaxed);
    out[2] = g_dda_memo_hits.load(std::memory_order_relaxed) + tl_pending_dda_memo;
    out[3] = g_f1867ba0_hits.load(std::memory_order_relaxed) + tl_pending_1867ba0;
    out[4] = g_valid_flips.load(std::memory_order_relaxed);
}

void diag_snapshot(QevDiagSnapshot& out) noexcept {
    if (!image) { out = {}; return; }
    out.on_0918e00_calls = g_diag_0918_calls.load(std::memory_order_relaxed);
    out.on_0918e00_qpc_total = g_diag_0918_qpc_total.load(std::memory_order_relaxed);
    out.on_0918e00_qpc_max = g_diag_0918_qpc_max.load(std::memory_order_relaxed);
    out.mp_bypass_calls = g_diag_mp_bypass.load(std::memory_order_relaxed) + tl_scope.pending_mp_bypass;
    out.tooltip_bypass_calls =
        g_diag_tooltip_bypass.load(std::memory_order_relaxed) + tl_scope.pending_tooltip_bypass;
    out.ungated_08c60a0_calls =
        g_diag_ungated_08c60a0.load(std::memory_order_relaxed) + tl_scope.pending_ungated_08c60a0;
    out.ungated_09649b0_calls =
        g_diag_ungated_09649b0.load(std::memory_order_relaxed) + tl_scope.pending_ungated_09649b0;
    out.ungated_0dda1c0_calls =
        g_diag_ungated_0dda1c0.load(std::memory_order_relaxed) + tl_scope.pending_ungated_0dda1c0;
}

std::uint64_t qev_0918_qpc_total() noexcept {
    return g_diag_0918_qpc_total.load(std::memory_order_relaxed);
}

#ifdef V3_PROFILE
void dump_profile(std::FILE* f) noexcept {
    if (!f) return;
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    const double to_ms = (freq.QuadPart > 0) ? (1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;

    auto print_timer = [&](const char* name, const ProfTimer& t) {
        const unsigned long long c = t.calls.load(std::memory_order_relaxed);
        const double tot = static_cast<double>(t.ticks.load(std::memory_order_relaxed)) * to_ms;
        const double mx = static_cast<double>(t.max_ticks.load(std::memory_order_relaxed)) * to_ms;
        std::fprintf(f, "[w7_qev_profile] %s calls=%llu total_ms=%.3f max_ms=%.3f\n",
                     name, c, tot, mx);
    };

    print_timer("on_0918e00_total", g_prof_0918e00);
    print_timer("dda628_o1", g_prof_dda628_o1);
    print_timer("ensure_owner", g_prof_ensure_owner);
    print_timer("orig_0dda1c0", g_prof_orig_dda1c0);
    print_timer("orig_1867ba0_gated", g_prof_1867ba0_gated);
    print_timer("orig_1867ba0_ungated", g_prof_1867ba0_ungated);

    std::fprintf(
        f,
        "[w7_qev_profile] dda_misses flags_hi0=%llu btype_x10=%llu group_null_or_x40=%llu "
        "can_expand0=%llu special_a=%llu special_b=%llu group_ok0=%llu ensure_fail=%llu "
        "tooltip_nonnull=%llu dda_memo_miss_other=%llu\n",
        g_miss_flags_hi0.load(std::memory_order_relaxed),
        g_miss_btype_x10.load(std::memory_order_relaxed),
        g_miss_group_null_or_x40.load(std::memory_order_relaxed),
        g_miss_can_expand0.load(std::memory_order_relaxed),
        g_miss_special_a.load(std::memory_order_relaxed),
        g_miss_special_b.load(std::memory_order_relaxed),
        g_miss_group_ok0.load(std::memory_order_relaxed),
        g_miss_ensure_fail.load(std::memory_order_relaxed),
        g_miss_tooltip_nonnull.load(std::memory_order_relaxed),
        g_miss_other.load(std::memory_order_relaxed));

    std::fprintf(
        f,
        "[w7_qev_profile] flips flip_1to0=%llu flip_0to1=%llu flip_ret_a=%llu flip_ret_b=%llu "
        "flip_other_ret=%llu count_index_resets=%llu dda_epoch_wipes=%llu\n",
        g_flip_1to0.load(std::memory_order_relaxed),
        g_flip_0to1.load(std::memory_order_relaxed),
        g_flip_ret_a.load(std::memory_order_relaxed),
        g_flip_ret_b.load(std::memory_order_relaxed),
        g_flip_other_ret.load(std::memory_order_relaxed),
        g_count_index_resets.load(std::memory_order_relaxed),
        g_dda_epoch_wipes.load(std::memory_order_relaxed));

    unsigned long long s[5]{};
    stats(s);
    std::fprintf(
        f,
        "[w7_qev_profile] totals dda628_o1_hits=%llu owner_scans=%llu dda_memo_hits=%llu "
        "f1867ba0_hits=%llu valid_flips=%llu\n",
        s[0], s[1], s[2], s[3], s[4]);
    std::fprintf(
        f,
        "[w7_qev_profile] qev2 q_hits=%llu q_scans=%llu f_hits=%llu f_scans=%llu f8f72b0_hits=%llu\n",
        g_q_hits.load(std::memory_order_relaxed) + tl_pending_q_hits,
        g_q_scans.load(std::memory_order_relaxed),
        g_f_hits.load(std::memory_order_relaxed) + tl_pending_f_hits,
        g_f_scans.load(std::memory_order_relaxed),
        g_f8f72b0_hits.load(std::memory_order_relaxed) + tl_pending_8f72b0_hits);
}
#endif

} // namespace v3::queue_eval_fast
