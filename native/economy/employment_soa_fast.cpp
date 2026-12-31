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

namespace v3::employment_soa_fast {
namespace {

using AdjustFn = void (WINAPI*)(const void*, const void*);

AdjustFn orig_bbd2d0 = nullptr;
unsigned char* g_image = nullptr;
DWORD g_fls_slot = FLS_OUT_OF_INDEXES;
bool g_enabled = false;
bool g_shadow = false;
std::atomic<std::uint8_t> g_shadow_tripped{0};
std::atomic<unsigned long long> g_fast_hits{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};

struct PopPair {
    std::int64_t f18 = 0;
    std::int64_t f20 = 0;
};

struct WorkerState {
    FlatPopCsr csr;
    PopPair* shadow_orig = nullptr;
    PopPair* shadow_fast = nullptr;
    std::uint32_t shadow_cap = 0u;
    bool busy = false;

    ~WorkerState() noexcept {
        std::free(shadow_orig);
        std::free(shadow_fast);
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

} // namespace

bool prepare(unsigned char* base, bool enable) noexcept {
    g_image = base;
    g_enabled = false;
    g_shadow = false;
    g_shadow_tripped.store(0u, std::memory_order_relaxed);
    g_fast_hits.store(0u, std::memory_order_relaxed);
    g_fallbacks.store(0u, std::memory_order_relaxed);
    g_shadow_checked.store(0u, std::memory_order_relaxed);
    g_shadow_mismatches.store(0u, std::memory_order_relaxed);
    orig_bbd2d0 = nullptr;

    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_EMPLOYMENT_SOA", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    if (read_env("V3PERF_EMPLOYMENT_SOA_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }

    if (!verify_signatures(base)) return true;

    if (g_fls_slot == FLS_OUT_OF_INDEXES) {
        g_fls_slot = FlsAlloc(worker_dtor);
        if (g_fls_slot == FLS_OUT_OF_INDEXES) return true;
    }

    if (MH_CreateHook(base + kRvaAdjustEmployment,
                      reinterpret_cast<void*>(&on_bbd2d0),
                      reinterpret_cast<void**>(&orig_bbd2d0)) != MH_OK) {
        orig_bbd2d0 = nullptr;
        return true;
    }
    g_enabled = true;
    return true;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_shadow_tripped.load(std::memory_order_relaxed),
        g_fast_hits.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed));
}

} // namespace v3::employment_soa_fast
