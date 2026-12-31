#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include "employment_soa_fast.hpp"

extern "C" {
void* g_v3_emp_bbf269_orig = nullptr;
void* g_v3_emp_bbf300_exit = nullptr;
void* g_v3_emp_bbf5fd_orig = nullptr;
void* g_v3_emp_bbf754_exit = nullptr;
unsigned char v3_emp_bbf269_entry(unsigned char* rbp,
                                  unsigned char* pop_r13,
                                  std::int64_t delta_r14) noexcept;
unsigned char v3_emp_bbf5fd_entry(unsigned char* rbp,
                                  unsigned char* orig_rsp,
                                  v3::employment_soa_fast::Bbf5fdOut* out) noexcept;
}

namespace v3::employment_soa_fast {
namespace {

using AdjustFn = void (WINAPI*)(const void*, const void*);
using HireFireFn = void (WINAPI*)(const void*, const void*, void*, void*);

AdjustFn orig_bbd2d0 = nullptr;
HireFireFn orig_bbe860 = nullptr;
unsigned char* g_image = nullptr;
DWORD g_fls_slot = FLS_OUT_OF_INDEXES;
bool g_enabled = false;
bool g_bbe_enabled = false;
bool g_shadow = false;
std::atomic<std::uint8_t> g_shadow_tripped{0};
std::atomic<unsigned long long> g_fast_hits{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
std::atomic<unsigned long long> g_p2a_hits{0};
std::atomic<unsigned long long> g_p2b_hits{0};

struct PopPair {
    std::int64_t f18 = 0;
    std::int64_t f20 = 0;
};

struct WorkerState {
    // Phase 1 (0xbbd2d0) state.
    FlatPopCsr csr;
    PopPair* shadow_orig = nullptr;
    PopPair* shadow_fast = nullptr;
    std::uint32_t shadow_cap = 0u;
    bool busy = false;

    // Phase 2 (0xbbe860) isolated state (never shared with Phase 1 csr).
    FlatPopCsr bbe_csr;
    FlatJobIndex job_idx;
    FlatJobIndex alt_job_idx;
    unsigned char** match_scratch = nullptr;
    std::uint32_t match_cap = 0u;
    unsigned char** shadow_match_ref = nullptr;
    std::uint32_t shadow_match_cap = 0u;
    bool in_bbe860 = false;
    const void* bbe_jobs_raw = nullptr;
    const void* bbe_pops_raw = nullptr;
    ArrayView<unsigned char> bbe_jobs{};
    ArrayView<unsigned char> bbe_pops{};
    bool job_idx_ready = false;
    bool pop_csr_ready = false;

    ~WorkerState() noexcept {
        std::free(shadow_orig);
        std::free(shadow_fast);
        std::free(match_scratch);
        std::free(shadow_match_ref);
    }

    bool ensure_shadow(std::uint32_t count) noexcept {
        if (count <= shadow_cap) return true;
        std::uint32_t c1 = shadow_cap, c2 = shadow_cap;
        const bool ok =
            ensure_malloc_cap(shadow_orig, c1, count) &&
            ensure_malloc_cap(shadow_fast, c2, count);
        if (ok) shadow_cap = count;
        return ok;
    }
};

VOID WINAPI worker_dtor(PVOID ptr) noexcept {
    delete static_cast<WorkerState*>(ptr);
}

WorkerState* get_worker() noexcept {
    if (g_fls_slot == FLS_OUT_OF_INDEXES) return nullptr;
    auto* w = static_cast<WorkerState*>(FlsGetValue(g_fls_slot));
    if (!w) {
        w = new (std::nothrow) WorkerState();
        if (!w) return nullptr;
        if (!FlsSetValue(g_fls_slot, w)) {
            delete w;
            return nullptr;
        }
    }
    return w;
}

bool read_env(const char* name, char* out, DWORD cap) noexcept {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const DWORD n = GetEnvironmentVariableA(name, out, cap);
    if (n == 0u || n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool verify_signatures(const unsigned char* base) noexcept {
    constexpr char entry[] =
        "\x48\x89\x4c\x24\x08\x41\x54\x41\x57\x48\x83\xec\x28\x4c\x8b\x02\x4c\x8b\xf9\x48\x63\x42\x0c\x4d";
    constexpr char gate[] =
        "\x49\x8b\x30\x48\x8b\x5e\x10\x48\x85\xdb\x0f\x84\xdb\x02\x00\x00\x48\x8b\x46\x18\x48\x3b\xd8\x0f\x8e\xce\x02\x00\x00";
    constexpr char key[] =
        "\x48\x8b\x39\x4c\x8b\x4e\x30\x48\x8b\x57\x28\x41\x8b\x41\x10\x39\x42\x44\x0f\x85\xc2\x01\x00\x00";
    constexpr char def_prof[] = "\x48\x8b\x05\x0b\xd8\x0e\x05";
    constexpr char cap_chk[] = "\x4c\x8b\x5e\x58\x49\x81\xfb\xa0\x86\x01\x00\x0f\x8d\xc1\x00\x00\x00";
    return std::memcmp(base + kRvaAdjustEmployment, entry, sizeof(entry) - 1) == 0 &&
           std::memcmp(base + kRvaGateSig, gate, sizeof(gate) - 1) == 0 &&
           std::memcmp(base + kRvaKeySig, key, sizeof(key) - 1) == 0 &&
           std::memcmp(base + kRvaDefProfSig, def_prof, sizeof(def_prof) - 1) == 0 &&
           std::memcmp(base + kRvaCapSig, cap_chk, sizeof(cap_chk) - 1) == 0;
}

bool verify_phase2_signatures(const unsigned char* base) noexcept {
    constexpr char main_sig[] =
        "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57";
    constexpr char loop269_entry[] =
        "\x45\x8b\xdc\x4d\x8b\xd4\x4c\x8b\xa5\x00\x11\x00\x00\x49\x63\x4c\x24\x0c\x85\xc9\x0f\x8e\x82\x00\x00\x00";
    constexpr char loop269_exit[] =
        "\x4c\x8b\x7c\x24\x58\x4d\x01\x77\x10\x49\x8b\x47\x18\x49\x2b\x47\x10\x48\x85\xc0\x7e\x18\x4c\x8b";
    constexpr char loop5fd_entry[] =
        "\x48\x8b\x85\x08\x11\x00\x00\x48\x8b\x18\x48\x63\x40\x0c\x4c\x8d\x0c\xc3\x4c\x89\x4c\x24\x68\x49\x3b\xd9";
    constexpr char loop5fd_exit[] =
        "\x48\x85\xff\x48\x8b\xbd\x00\x11\x00\x00\x0f\xb6\xb5\x00\x11\x00\x00\x0f\x8e\x74\x03\x00\x00\x49\x63\xc6";
    static_assert(sizeof(main_sig) - 1 == 24);
    static_assert(sizeof(loop269_entry) - 1 == 26);
    static_assert(sizeof(loop269_exit) - 1 == 24);
    static_assert(sizeof(loop5fd_entry) - 1 == 26);
    static_assert(sizeof(loop5fd_exit) - 1 == 26);
    return std::memcmp(base + kRvaHireFireMain, main_sig, sizeof(main_sig) - 1) == 0 &&
           std::memcmp(base + kRvaLoop269Entry, loop269_entry, sizeof(loop269_entry) - 1) == 0 &&
           std::memcmp(base + kRvaLoop269Exit, loop269_exit, sizeof(loop269_exit) - 1) == 0 &&
           std::memcmp(base + kRvaLoop5fdEntry, loop5fd_entry, sizeof(loop5fd_entry) - 1) == 0 &&
           std::memcmp(base + kRvaLoop5fdExit, loop5fd_exit, sizeof(loop5fd_exit) - 1) == 0;
}

inline unsigned role() noexcept {
    return __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_ACQUIRE);
}

inline const void* load_default_prof() noexcept {
    return load_u<const void*>(g_image + kRvaDefaultProf);
}

bool quick_eligible(const ArrayView<unsigned char>& people,
                    const ArrayView<unsigned char>& jobs,
                    bool shadow) noexcept {
    if (people.count < 0 || people.count > people.capacity ||
        jobs.count < 0 || jobs.count > jobs.capacity) {
        return false;
    }
    if (people.count == 0 || jobs.count == 0 || !people.data || !jobs.data) return false;
    if (static_cast<std::uint32_t>(people.count) > kMaxPopCap ||
        static_cast<std::uint32_t>(jobs.count) > kMaxJobCap) {
        return false;
    }
    if (shadow) return true;
    return people.count >= kMinPeopleFast &&
           static_cast<std::uint32_t>(jobs.count) >= kMinActiveJobsFast;
}

void WINAPI on_bbd2d0(const void* people_raw, const void* jobs_raw) {
    if (!g_enabled || !g_image || !people_raw || !jobs_raw ||
        g_shadow_tripped.load(std::memory_order_relaxed) != 0u ||
        role() > 2u) {
        return orig_bbd2d0(people_raw, jobs_raw);
    }

    ArrayView<unsigned char> people{};
    ArrayView<unsigned char> jobs{};
    std::memcpy(&people, people_raw, sizeof(people));
    std::memcpy(&jobs, jobs_raw, sizeof(jobs));
    if (!quick_eligible(people, jobs, g_shadow)) {
        return orig_bbd2d0(people_raw, jobs_raw);
    }

    WorkerState* const w = get_worker();
    if (!w || w->busy) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_bbd2d0(people_raw, jobs_raw);
    }
    w->busy = true;
    struct BusyReset {
        bool& b;
        ~BusyReset() noexcept { b = false; }
    } busy_guard{w->busy};

    // Fast count active jobs on non-shadow calls to skip CSR build on tiny active sets.
    if (!g_shadow) {
        std::uint32_t active = 0u;
        for (std::int32_t j = 0; j < jobs.count && active < kMinActiveJobsFast; ++j) {
            const unsigned char* const job = jobs.data[j];
            if (!job) {
                g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
                return orig_bbd2d0(people_raw, jobs_raw);
            }
            const std::int64_t cur = load_u<std::int64_t>(job + kJobCurrentOff);
            if (cur != 0 && cur > load_u<std::int64_t>(job + kJobTargetOff)) ++active;
        }
        if (active < kMinActiveJobsFast) {
            return orig_bbd2d0(people_raw, jobs_raw);
        }
    }

    const void* const def_prof = load_default_prof();

    if (g_shadow) {
        const auto n = static_cast<std::uint32_t>(people.count);
        // Validate non-null pop pointers before snapshotting.
        for (std::uint32_t i = 0u; i < n; ++i) {
            if (!people.data[i]) {
                g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
                return orig_bbd2d0(people_raw, jobs_raw);
            }
        }
        if (!w->ensure_shadow(n)) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return orig_bbd2d0(people_raw, jobs_raw);
        }
        for (std::uint32_t i = 0u; i < n; ++i) {
            unsigned char* const pop = people.data[i];
            w->shadow_orig[i] = {
                load_u<std::int64_t>(pop + kPopOut18Off),
                load_u<std::int64_t>(pop + kPopOut20Off),
            };
        }
        const bool ok = adjust_employment_soa(people, jobs, w->csr, def_prof);
        if (ok) {
            for (std::uint32_t i = 0u; i < n; ++i) {
                unsigned char* const pop = people.data[i];
                w->shadow_fast[i] = {
                    load_u<std::int64_t>(pop + kPopOut18Off),
                    load_u<std::int64_t>(pop + kPopOut20Off),
                };
            }
        }
        // Always restore original pop values before calling authoritative vanilla 0xbbd2d0.
        for (std::uint32_t i = 0u; i < n; ++i) {
            unsigned char* const pop = people.data[i];
            store_u<std::int64_t>(pop + kPopOut18Off, w->shadow_orig[i].f18);
            store_u<std::int64_t>(pop + kPopOut20Off, w->shadow_orig[i].f20);
        }
        orig_bbd2d0(people_raw, jobs_raw);
        if (!ok) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return;
        }
        g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
        for (std::uint32_t i = 0u; i < n; ++i) {
            unsigned char* const pop = people.data[i];
            if (load_u<std::int64_t>(pop + kPopOut18Off) != w->shadow_fast[i].f18 ||
                load_u<std::int64_t>(pop + kPopOut20Off) != w->shadow_fast[i].f20) {
                g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
                g_shadow_tripped.store(1u, std::memory_order_release);
                return;
            }
        }
        g_fast_hits.fetch_add(1u, std::memory_order_relaxed);
        return;
    }

    if (!adjust_employment_soa(people, jobs, w->csr, def_prof)) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_bbd2d0(people_raw, jobs_raw);
    }
    g_fast_hits.fetch_add(1u, std::memory_order_relaxed);
}

void WINAPI on_bbe860(const void* jobs_raw, const void* pops_raw, void* out_changes, void* ctx) {
    if (!g_bbe_enabled || !g_image || !jobs_raw || !pops_raw ||
        g_shadow_tripped.load(std::memory_order_relaxed) != 0u ||
        role() > 2u) {
        return orig_bbe860(jobs_raw, pops_raw, out_changes, ctx);
    }

    WorkerState* const w = get_worker();
    if (!w) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_bbe860(jobs_raw, pops_raw, out_changes, ctx);
    }

    // Re-entrancy bypass: temporarily suspend outer scope and run vanilla cleanly.
    if (w->in_bbe860) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        struct ReentryGuard {
            WorkerState* state;
            bool old_flag;
            ~ReentryGuard() noexcept { state->in_bbe860 = old_flag; }
        } guard{w, w->in_bbe860};
        w->in_bbe860 = false;
        return orig_bbe860(jobs_raw, pops_raw, out_changes, ctx);
    }

    ArrayView<unsigned char> jobs_view{};
    ArrayView<unsigned char> pops_view{};
    std::memcpy(&jobs_view, jobs_raw, sizeof(jobs_view));
    std::memcpy(&pops_view, pops_raw, sizeof(pops_view));
    if (jobs_view.count < 0 || jobs_view.count > jobs_view.capacity ||
        pops_view.count < 0 || pops_view.count > pops_view.capacity ||
        (jobs_view.count > 0 && !jobs_view.data) ||
        (pops_view.count > 0 && !pops_view.data)) {
        return orig_bbe860(jobs_raw, pops_raw, out_changes, ctx);
    }

    struct ScopeGuard {
        WorkerState* state;
        ~ScopeGuard() noexcept {
            state->in_bbe860 = false;
            state->bbe_jobs_raw = nullptr;
            state->bbe_pops_raw = nullptr;
            state->bbe_jobs = {};
            state->bbe_pops = {};
            state->job_idx_ready = false;
            state->pop_csr_ready = false;
        }
    } scope{w};

    w->in_bbe860 = true;
    w->bbe_jobs_raw = jobs_raw;
    w->bbe_pops_raw = pops_raw;
    w->bbe_jobs = jobs_view;
    w->bbe_pops = pops_view;
    w->job_idx_ready = false;
    w->pop_csr_ready = false;

    orig_bbe860(jobs_raw, pops_raw, out_changes, ctx);
}

// Naked x64 stub at 0x0bbf269 -> 0x0bbf300 (Phase 2 Point A).
// Entry rsp is 16B-aligned (8 pushes + sub rsp, 0x11b8).
// 7 volatile GPR pushes (0x38) + sub rsp, 0x28 = 0x60 keeps rsp 16B-aligned.
// Executes vzeroupper before call to avoid AVX-SSE transition penalty after 0xbbf215..0xbbf22d.
__attribute__((naked)) void hook_bbf269() {
    __asm__ __volatile__(
        "pushq %%rax\n\t"
        "pushq %%rcx\n\t"
        "pushq %%rdx\n\t"
        "pushq %%r8\n\t"
        "pushq %%r9\n\t"
        "pushq %%r10\n\t"
        "pushq %%r11\n\t"
        "subq  $0x28, %%rsp\n\t"
        "vzeroupper\n\t"
        "movq  %%rbp, %%rcx\n\t"
        "movq  %%r13, %%rdx\n\t"
        "movq  %%r14, %%r8\n\t"
        "call  v3_emp_bbf269_entry\n\t"
        "testb %%al, %%al\n\t"
        "jz    1f\n\t"
        "addq  $0x28, %%rsp\n\t"
        "popq  %%r11\n\t"
        "popq  %%r10\n\t"
        "popq  %%r9\n\t"
        "popq  %%r8\n\t"
        "popq  %%rdx\n\t"
        "popq  %%rcx\n\t"
        "popq  %%rax\n\t"
        "jmp   *g_v3_emp_bbf300_exit(%%rip)\n\t"
        "1:\n\t"
        "addq  $0x28, %%rsp\n\t"
        "popq  %%r11\n\t"
        "popq  %%r10\n\t"
        "popq  %%r9\n\t"
        "popq  %%r8\n\t"
        "popq  %%rdx\n\t"
        "popq  %%rcx\n\t"
        "popq  %%rax\n\t"
        "jmp   *g_v3_emp_bbf269_orig(%%rip)\n\t"
        :
        :
        : "memory");
}

// Naked x64 stub at 0x0bbf5fd -> 0x0bbf754 (Phase 2 Point B, Blocker C1).
// Entry rsp is 16B-aligned. 7 volatile GPR pushes (0x38) + sub rsp, 0x48 = 0x80 keeps
// rsp 16B-aligned, puts Bbf5fdOut at [rsp+0x20..rsp+0x37], and orig_rsp = rsp + 0x80.
// On fallback (al == 0), rdi/r12/r13/r14 are left completely untouched.
__attribute__((naked)) void hook_bbf5fd() {
    __asm__ __volatile__(
        "pushq %%rax\n\t"
        "pushq %%rcx\n\t"
        "pushq %%rdx\n\t"
        "pushq %%r8\n\t"
        "pushq %%r9\n\t"
        "pushq %%r10\n\t"
        "pushq %%r11\n\t"
        "subq  $0x48, %%rsp\n\t"
        "vzeroupper\n\t"
        "movq  %%rbp, %%rcx\n\t"
        "leaq  0x80(%%rsp), %%rdx\n\t"
        "leaq  0x20(%%rsp), %%r8\n\t"
        "call  v3_emp_bbf5fd_entry\n\t"
        "testb %%al, %%al\n\t"
        "jz    1f\n\t"
        "movq  0x20(%%rsp), %%rdi\n\t"
        "movq  0x28(%%rsp), %%r12\n\t"
        "movl  0x30(%%rsp), %%r13d\n\t"
        "movl  0x34(%%rsp), %%r14d\n\t"
        "addq  $0x48, %%rsp\n\t"
        "popq  %%r11\n\t"
        "popq  %%r10\n\t"
        "popq  %%r9\n\t"
        "popq  %%r8\n\t"
        "popq  %%rdx\n\t"
        "popq  %%rcx\n\t"
        "popq  %%rax\n\t"
        "jmp   *g_v3_emp_bbf754_exit(%%rip)\n\t"
        "1:\n\t"
        "addq  $0x48, %%rsp\n\t"
        "popq  %%r11\n\t"
        "popq  %%r10\n\t"
        "popq  %%r9\n\t"
        "popq  %%r8\n\t"
        "popq  %%rdx\n\t"
        "popq  %%rcx\n\t"
        "popq  %%rax\n\t"
        "jmp   *g_v3_emp_bbf5fd_orig(%%rip)\n\t"
        :
        :
        : "memory");
}

} // namespace

extern "C" unsigned char v3_emp_bbf269_entry(unsigned char* rbp,
                                             unsigned char* pop_r13,
                                             std::int64_t delta_r14) noexcept {
    if (!g_bbe_enabled || !g_image || !rbp ||
        g_shadow_tripped.load(std::memory_order_relaxed) != 0u ||
        role() > 2u) {
        return 0u;
    }

    WorkerState* const w = get_worker();
    if (!w || !w->in_bbe860) return 0u;
    if (load_u<const void*>(rbp + 0x1100) != w->bbe_jobs_raw) return 0u;

    ArrayView<unsigned char> cur_jobs{};
    std::memcpy(&cur_jobs, w->bbe_jobs_raw, sizeof(cur_jobs));
    if (cur_jobs.data != w->bbe_jobs.data ||
        cur_jobs.count != w->bbe_jobs.count ||
        cur_jobs.count < 0 || cur_jobs.count > cur_jobs.capacity ||
        static_cast<std::uint32_t>(cur_jobs.count) > kMaxJobCap) {
        return 0u;
    }

    if (!g_shadow && cur_jobs.count < kMinJobsBbf269Fast) return 0u;
    if (cur_jobs.count == 0) {
        g_p2a_hits.fetch_add(1u, std::memory_order_relaxed);
        return 1u;
    }
    if (!cur_jobs.data || !pop_r13) return 0u;

    const void* const def_prof = load_default_prof();
    if (!w->job_idx_ready) {
        if (!build_job_indices(cur_jobs, w->job_idx, w->alt_job_idx, def_prof)) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
        w->job_idx_ready = true;
    }

    std::uint32_t best = kInvalidIndex;
    if (!find_first_job_for_pop(pop_r13, w->job_idx, w->alt_job_idx, best)) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    if (g_shadow) {
        std::uint32_t ref_idx = kInvalidIndex;
        if (!find_first_job_for_pop_linear(pop_r13, cur_jobs, def_prof, ref_idx)) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
        g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
        if (best != ref_idx) {
            g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
            g_shadow_tripped.store(1u, std::memory_order_release);
            return 0u;
        }
    }

    if (best != kInvalidIndex) {
        unsigned char* const job2 = w->bbe_jobs.data[best];
        if (!job2) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
        store_u<std::int64_t>(job2 + kJobCurrentOff,
                              sub_wrap_i64(load_u<std::int64_t>(job2 + kJobCurrentOff), delta_r14));
    }
    g_p2a_hits.fetch_add(1u, std::memory_order_relaxed);
    return 1u;
}

extern "C" unsigned char v3_emp_bbf5fd_entry(unsigned char* rbp,
                                             unsigned char* orig_rsp,
                                             Bbf5fdOut* out) noexcept {
    if (!g_bbe_enabled || !g_image || !rbp || !orig_rsp || !out ||
        g_shadow_tripped.load(std::memory_order_relaxed) != 0u ||
        role() > 2u) {
        return 0u;
    }

    WorkerState* const w = get_worker();
    if (!w || !w->in_bbe860) return 0u;
    // Major C3: check [rbp + 0x1108] (pops_raw); [rbp + 0x1100] has been overwritten at 0xbbf3a5.
    if (load_u<const void*>(rbp + 0x1108) != w->bbe_pops_raw) return 0u;
    if (load_u<std::int32_t>(rbp - 0x74) != 0 ||
        load_u<std::int64_t>(rbp) != 0LL ||
        load_u<std::int32_t>(rbp - 0x78) < 0) {
        return 0u;
    }

    ArrayView<unsigned char> cur_pops{};
    std::memcpy(&cur_pops, w->bbe_pops_raw, sizeof(cur_pops));
    if (cur_pops.data != w->bbe_pops.data ||
        cur_pops.count != w->bbe_pops.count ||
        cur_pops.count < 0 || cur_pops.count > cur_pops.capacity ||
        static_cast<std::uint32_t>(cur_pops.count) > kMaxPopCap) {
        return 0u;
    }

    if (!g_shadow && cur_pops.count < kMinPopsBbf5fdFast) return 0u;
    if (cur_pops.count == 0 || !cur_pops.data) return 0u;

    const auto pop_n = static_cast<std::uint32_t>(cur_pops.count);
    if (!w->pop_csr_ready) {
        if (!w->bbe_csr.build(cur_pops.data, pop_n)) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
        w->pop_csr_ready = true;
    }
    if (!ensure_malloc_cap(w->match_scratch, w->match_cap, pop_n)) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    const auto* const job = load_u<const unsigned char*>(orig_rsp + 0x78);
    if (!job) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    const void* const def_prof = load_default_prof();
    std::uint32_t m_count = 0u;
    std::int64_t sum_size = 0LL;
    if (!collect_matching_pops_csr(job, w->bbe_csr, def_prof,
                                   w->match_scratch, w->match_cap,
                                   m_count, sum_size)) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    if (g_shadow) {
        if (!ensure_malloc_cap(w->shadow_match_ref, w->shadow_match_cap, pop_n)) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
        std::uint32_t ref_count = 0u;
        std::int64_t ref_sum = 0LL;
        if (!collect_matching_pops_linear(job, cur_pops, def_prof,
                                          w->shadow_match_ref, w->shadow_match_cap,
                                          ref_count, ref_sum)) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
        g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
        const bool match =
            (m_count == ref_count) &&
            (sum_size == ref_sum) &&
            (m_count == 0u ||
             std::memcmp(w->match_scratch, w->shadow_match_ref,
                         static_cast<std::size_t>(m_count) * sizeof(unsigned char*)) == 0);
        if (!match) {
            g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
            g_shadow_tripped.store(1u, std::memory_order_release);
            return 0u;
        }
    }

    // Blocker C2: SBO-preserving commit. Allocator is only touched when m_count > cur_cap.
    void* cur_data = load_u<void*>(rbp - 0x80);
    std::int32_t cur_cap = load_u<std::int32_t>(rbp - 0x78);
    std::int32_t cur_len = 0;
    const bool need_grow = static_cast<std::int64_t>(m_count) > static_cast<std::int64_t>(cur_cap);
    void* alloc = nullptr;
    float growth = 0.0f;
    EmpAllocFn alloc_fn = nullptr;
    EmpFreeFn free_fn = nullptr;

    if (need_grow) {
        alloc = load_u<void*>(rbp - 0x70);
        if (!alloc) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
        void* const* const vt = load_u<void* const*>(alloc);
        if (!vt || !vt[1] || !vt[2]) {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return 0u;
        }
        growth = load_u<float>(g_image + kRvaGrowthFactorF32);
        alloc_fn = reinterpret_cast<EmpAllocFn>(vt[1]);
        free_fn = reinterpret_cast<EmpFreeFn>(vt[2]);
    }

    auto clear_len = [rbp]() noexcept { store_u<std::int32_t>(rbp - 0x74, 0); };
    if (!commit_pop_matches(cur_data, cur_cap, cur_len, alloc,
                            w->match_scratch, m_count, growth,
                            alloc_fn, free_fn, clear_len)) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return 0u;
    }

    if (need_grow) {
        store_u<void*>(rbp - 0x80, cur_data);
        store_u<std::int32_t>(rbp - 0x78, cur_cap);
    }
    store_u<std::int32_t>(rbp - 0x74, cur_len);
    store_u<const void*>(orig_rsp + 0x68, w->bbe_pops.data + w->bbe_pops.count);

    out->rdi_sum = sum_size;
    out->r12_data = cur_data;
    out->r13_cap = static_cast<std::uint32_t>(cur_cap);
    out->r14_len = m_count;
    g_p2b_hits.fetch_add(1u, std::memory_order_relaxed);
    return 1u;
}

bool prepare(unsigned char* base, bool enable) noexcept {
    g_image = base;
    g_enabled = false;
    g_bbe_enabled = false;
    g_shadow = false;
    g_shadow_tripped.store(0u, std::memory_order_relaxed);
    g_fast_hits.store(0u, std::memory_order_relaxed);
    g_fallbacks.store(0u, std::memory_order_relaxed);
    g_shadow_checked.store(0u, std::memory_order_relaxed);
    g_shadow_mismatches.store(0u, std::memory_order_relaxed);
    g_p2a_hits.store(0u, std::memory_order_relaxed);
    g_p2b_hits.store(0u, std::memory_order_relaxed);
    orig_bbd2d0 = nullptr;
    orig_bbe860 = nullptr;
    g_v3_emp_bbf269_orig = nullptr;
    g_v3_emp_bbf300_exit = nullptr;
    g_v3_emp_bbf5fd_orig = nullptr;
    g_v3_emp_bbf754_exit = nullptr;

    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_EMPLOYMENT_SOA", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    if (read_env("V3PERF_EMPLOYMENT_SOA_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }

    const bool p1_sig_ok = verify_signatures(base);
    const bool bbe_env_on =
        !(read_env("V3PERF_EMPLOYMENT_BBE860", env_buf, sizeof(env_buf)) &&
          !parse_enabled_env(env_buf));
    const bool p2_sig_ok = bbe_env_on && verify_phase2_signatures(base);

    if (!p1_sig_ok && !p2_sig_ok) return true;

    if (g_fls_slot == FLS_OUT_OF_INDEXES) {
        g_fls_slot = FlsAlloc(worker_dtor);
        if (g_fls_slot == FLS_OUT_OF_INDEXES) return true;
    }

    if (p1_sig_ok) {
        if (MH_CreateHook(base + kRvaAdjustEmployment,
                          reinterpret_cast<void*>(&on_bbd2d0),
                          reinterpret_cast<void**>(&orig_bbd2d0)) == MH_OK) {
            g_enabled = true;
        } else {
            orig_bbd2d0 = nullptr;
        }
    }

    // Transactional Phase 2 install: all 3 hooks must succeed or roll back cleanly.
    if (p2_sig_ok) {
        const bool ok_main = MH_CreateHook(base + kRvaHireFireMain,
                                           reinterpret_cast<void*>(&on_bbe860),
                                           reinterpret_cast<void**>(&orig_bbe860)) == MH_OK;
        bool ok_269 = false;
        bool ok_5fd = false;
        if (ok_main) {
            ok_269 = MH_CreateHook(base + kRvaLoop269Entry,
                                   reinterpret_cast<void*>(&hook_bbf269),
                                   &g_v3_emp_bbf269_orig) == MH_OK;
        }
        if (ok_269) {
            ok_5fd = MH_CreateHook(base + kRvaLoop5fdEntry,
                                   reinterpret_cast<void*>(&hook_bbf5fd),
                                   &g_v3_emp_bbf5fd_orig) == MH_OK;
        }
        if (ok_main && ok_269 && ok_5fd) {
            g_v3_emp_bbf300_exit = base + kRvaLoop269Exit;
            g_v3_emp_bbf754_exit = base + kRvaLoop5fdExit;
            g_bbe_enabled = true;
        } else {
            if (ok_5fd) MH_RemoveHook(base + kRvaLoop5fdEntry);
            if (ok_269) MH_RemoveHook(base + kRvaLoop269Entry);
            if (ok_main) MH_RemoveHook(base + kRvaHireFireMain);
            orig_bbe860 = nullptr;
            g_v3_emp_bbf269_orig = nullptr;
            g_v3_emp_bbf300_exit = nullptr;
            g_v3_emp_bbf5fd_orig = nullptr;
            g_v3_emp_bbf754_exit = nullptr;
        }
    }
    return true;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        (g_enabled || g_bbe_enabled) ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_shadow_tripped.load(std::memory_order_relaxed),
        g_fast_hits.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed),
        g_p2a_hits.load(std::memory_order_relaxed),
        g_p2b_hits.load(std::memory_order_relaxed));
}

} // namespace v3::employment_soa_fast
