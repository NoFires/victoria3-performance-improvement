#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>
#include "cnpm_fast.hpp"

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

// Read main exe TLS block (slot 0, verified against [base + rva_tls_index] == 0).
inline unsigned char* game_tls_block() noexcept {
    void** slots = nullptr;
    asm volatile("movq %%gs:0x58, %0" : "=r"(slots));
    return (slots && slots[0]) ? static_cast<unsigned char*>(slots[0]) : nullptr;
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
            native_calc_support(om.type_def, &tmp, pop_v, om.type_ptr,
                                om.id_190, &om_ctrl_local, om.chars_vec, nullptr);
            sup_other = wrap_add_i64(sup_other, tmp);
        }
    }

    accumulate_pop_exact(acc, can_pol, pop_sz, wealth, pol_str, sup_self, sup_other,
                         hc.support_cap_mul);
}

// Lightweight persistent Win32 worker pool using kernel32 SRWLOCK + CONDITION_VARIABLE.
// Allocated as a process-lifetime heap singleton so no destructor runs under Loader Lock.
struct WorkItem {
    void* const* pops = nullptr;
    std::size_t count = 0;
    const HoistedEvalCtx* hc = nullptr;
    TlsContext tls_snap{};
    unsigned workers = 0;
    Accum6 partials[max_workers]{};
    std::atomic<unsigned> remaining{0};
    unsigned generation = 0;
};

class WorkerPool {
public:
    WorkerPool() noexcept {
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
        if (started_.load(std::memory_order_acquire)) return num_helpers_ > 0;
        if (InterlockedCompareExchange(&init_lock_, 1, 0) != 0) {
            while (!started_.load(std::memory_order_acquire)) YieldProcessor();
            return num_helpers_ > 0;
        }
        const unsigned helpers = (desired_total > 1) ? (desired_total - 1) : 0;
        unsigned created = 0;
        for (unsigned i = 0; i < helpers && i < max_workers - 1; ++i) {
            worker_args_[i].pool = this;
            // run() waits for helpers 1..created, even if an earlier CreateThread failed.
            worker_args_[i].tid = created + 1;
            HANDLE h = CreateThread(nullptr, 0, worker_entry, &worker_args_[i], 0, nullptr);
            if (h) {
                handles_[created++] = h;
            }
        }
        num_helpers_ = created;
        started_.store(true, std::memory_order_release);
        return num_helpers_ > 0;
    }

    Accum6 run(void* const* pops, std::size_t n, const HoistedEvalCtx& hc,
               const TlsContext& tls_snap, unsigned total_workers) {
        Accum6 out{};
        if (total_workers <= 1 || num_helpers_ == 0) return out;
        const unsigned w = (total_workers <= num_helpers_ + 1) ? total_workers : (num_helpers_ + 1);
        for (unsigned i = 0; i < w; ++i) job_.partials[i] = Accum6{};

        AcquireSRWLockExclusive(&lock_);
        job_.pops = pops;
        job_.count = n;
        job_.hc = &hc;
        job_.tls_snap = tls_snap;
        job_.workers = w;
        job_.remaining.store(w - 1, std::memory_order_relaxed);
        ++job_.generation;
        WakeAllConditionVariable(&work_cv_);
        ReleaseSRWLockExclusive(&lock_);

        // Execute chunk 0 on calling simulation thread (already has caller's native TLS).
        exec_chunk(0, false);

        AcquireSRWLockExclusive(&lock_);
        while (job_.remaining.load(std::memory_order_acquire) != 0) {
            SleepConditionVariableSRW(&done_cv_, &lock_, INFINITE, 0);
        }
        ReleaseSRWLockExclusive(&lock_);

        for (unsigned i = 0; i < w; ++i) out.add(job_.partials[i]);
        return out;
    }

private:
    struct WorkerArg {
        WorkerPool* pool = nullptr;
        unsigned tid = 0;
    };

    void exec_chunk(unsigned tid, bool bind_tls) {
        const unsigned w = job_.workers;
        if (tid >= w) return;
        const std::size_t n = job_.count;
        const std::size_t base_chunk = n / w;
        const std::size_t rem = n % w;
        const std::size_t begin = tid * base_chunk + (tid < rem ? tid : rem);
        const std::size_t end = begin + base_chunk + (tid < rem ? 1u : 0u);
        Accum6& acc = job_.partials[tid];
        const HoistedEvalCtx& hc = *job_.hc;
        void* const* pops = job_.pops;

        TlsBindGuard tls_guard(bind_tls ? game_tls_block() : nullptr, job_.tls_snap);
        for (std::size_t i = begin; i < end; ++i) {
            eval_pop_hoisted(acc, pops[i], hc);
        }
    }

    static DWORD WINAPI worker_entry(LPVOID param) {
        auto* arg = static_cast<WorkerArg*>(param);
        WorkerPool* self = arg->pool;
        unsigned seen_gen = 0;
        for (;;) {
            AcquireSRWLockExclusive(&self->lock_);
            while (self->job_.generation == seen_gen) {
                SleepConditionVariableSRW(&self->work_cv_, &self->lock_, INFINITE, 0);
            }
            seen_gen = self->job_.generation;
            const unsigned w = self->job_.workers;
            ReleaseSRWLockExclusive(&self->lock_);

            if (arg->tid < w) {
                self->exec_chunk(arg->tid, true);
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
    WorkerArg worker_args_[max_workers - 1]{};
    HANDLE handles_[max_workers - 1]{};
    unsigned num_helpers_ = 0;
    LONG init_lock_ = 0;
    std::atomic<bool> started_{false};
    std::atomic<bool> busy_{false};
};

// Process-lifetime heap singleton: intentionally never destroyed under DLL_PROCESS_DETACH.
WorkerPool* pool() {
    static WorkerPool* const instance = new WorkerPool();
    return instance;
}

unsigned hw_thread_count() noexcept {
    static const unsigned cached = []() {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        return si.dwNumberOfProcessors > 0 ? static_cast<unsigned>(si.dwNumberOfProcessors) : 1u;
    }();
    return cached;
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

struct ThreadScratch {
    std::vector<void*> filtered_pops;
    std::vector<OtherMovSlot> other_slots;
};

std::int64_t* WINAPI on_cnpm_eval(unsigned char* mov_type, std::int64_t* out,
                                  unsigned char* country, std::int32_t flag) {
    if (!image || !mov_type || !out || !country ||
        __atomic_load_n(image + rva_mp_flag, __ATOMIC_ACQUIRE) != 0 ||
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - image_base != rva_cnpm_ret ||
        load_u<std::int32_t>(image + rva_db_init_flag) == 0) {
        return orig_cnpm_eval(mov_type, out, country, flag);
    }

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
    const unsigned char* vec_hdr = vec_base + (vec_idx << 5);
    if (!vec_hdr || vec_hdr[0x18] == 0) {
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

    thread_local ThreadScratch scratch;
    void* const* eval_pops = pops;
    std::size_t eval_count = static_cast<std::size_t>(pop_count);

    if (flag != 0) {
        if (!p_cult && !p_rel) {
            *out = 0;
            calls_fast.fetch_add(1, std::memory_order_relaxed);
            pops_fast.fetch_add(static_cast<unsigned long long>(pop_count), std::memory_order_relaxed);
            return out;
        }
        const void* want_cult = load_u<void*>(mov_type + 0x08);
        const void* want_rel = load_u<void*>(mov_type + 0x10);
        filter_pops_by_flag(
            pops, static_cast<std::size_t>(pop_count), p_cult, p_rel, want_rel,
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
            scratch.filtered_pops);

        if (scratch.filtered_pops.empty()) {
            *out = 0;
            calls_fast.fetch_add(1, std::memory_order_relaxed);
            pops_fast.fetch_add(static_cast<unsigned long long>(pop_count), std::memory_order_relaxed);
            return out;
        }
        eval_pops = scratch.filtered_pops.data();
        eval_count = scratch.filtered_pops.size();
    }

    // Hoist & resolve all existing movements in country+0x430 once, pinning their ctrl refcounts
    // via RAII guard so parallel workers execute zero 0x9c6d50 lookups and zero lock inc/xadd ops.
    scratch.other_slots.clear();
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
            om + 0x178,
            load_u<std::int32_t>(om + 0x190),
            load_u<void*>(om + 0x2f8),
            om + 0x148,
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
    const unsigned workers = choose_workers(eval_count, hw_thread_count());
    bool ran_parallel = false;
    if (workers > 1) {
        WorkerPool* wp = pool();
        if (wp->try_acquire()) {
            struct PoolBusyGuard {
                WorkerPool* p;
                ~PoolBusyGuard() noexcept { p->release(); }
            } busy_guard{wp};
            if (wp->ensure_started(workers)) {
                sum = wp->run(eval_pops, eval_count, hc, tls_snap, workers);
                ran_parallel = true;
            }
        }
    }
    if (!ran_parallel) {
        for (std::size_t i = 0; i < eval_count; ++i) {
            eval_pop_hoisted(sum, eval_pops[i], hc);
        }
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

void stats(unsigned long long* out) {
    if (!out) return;
    out[0] = calls_fast.load(std::memory_order_relaxed);
    out[1] = pops_fast.load(std::memory_order_relaxed);
}

} // namespace v3::cnpm_fast
