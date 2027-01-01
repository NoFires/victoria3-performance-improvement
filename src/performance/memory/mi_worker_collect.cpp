#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mi_worker_collect.hpp"
#include <windows.h>
#include <psapi.h>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace v3::mi_worker_collect {
namespace {

using MiCollectFn = void (*)(bool force);

unsigned char* g_image = nullptr;
MiCollectFn g_mi_collect = nullptr;
std::atomic<bool> g_ready{false};
std::atomic<DWORD> g_tls_idx{TLS_OUT_OF_INDEXES};
std::atomic<std::uint64_t> g_qpf{0};
WorkerCollectController g_ctrl{};

#ifdef V3_PROFILE
SRWLOCK g_walk_lock = SRWLOCK_INIT;
unsigned char* g_walk_buf = nullptr;
std::atomic<std::uint64_t> g_last_walk_reclaim_mb{0};
std::atomic<std::uint64_t> g_last_walk_segs{0};
std::atomic<std::uint64_t> g_last_walk_xthread_pages{0};
std::atomic<bool> g_have_walk{false};
#endif

bool matches_bytes(const unsigned char* base,
                   std::uintptr_t rva,
                   const unsigned char* want,
                   std::size_t n) noexcept {
    return std::memcmp(base + rva, want, n) == 0;
}

bool verify_rip_target(const unsigned char* base,
                       std::uintptr_t insn_rva,
                       std::size_t disp_off,
                       std::size_t insn_len,
                       std::uintptr_t expected_rva) noexcept {
    std::int32_t disp = 0;
    std::memcpy(&disp, base + insn_rva + disp_off, sizeof(disp));
    const std::int64_t target =
        static_cast<std::int64_t>(insn_rva + insn_len) + static_cast<std::int64_t>(disp);
    return target == static_cast<std::int64_t>(expected_rva);
}

bool query_os_sample(std::uint64_t now_ms, SampleInput& out) noexcept {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return false;

    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
                              reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
                              sizeof(pmc))) {
        return false;
    }

    out.now_ms = now_ms;
    out.avail_commit = static_cast<std::uint64_t>(ms.ullAvailPageFile);
    out.avail_phys = static_cast<std::uint64_t>(ms.ullAvailPhys);
    out.private_commit = static_cast<std::uint64_t>(pmc.PrivateUsage);
    out.page_faults = static_cast<std::uint64_t>(pmc.PageFaultCount);
    return true;
}

const char* trip_name(TripReason r) noexcept {
    switch (r) {
    case TripReason::slow_call: return "slow_call";
    case TripReason::fault_storm: return "fault_storm";
    default: return "none";
    }
}

bool read_env_flag(const char* name, char* buf, DWORD cap) noexcept {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    const DWORD n = GetEnvironmentVariableA(name, buf, cap);
    return n > 0 && n < cap;
}

} // namespace

bool prepare(unsigned char* image, bool enabled) noexcept {
    g_ready.store(false, std::memory_order_release);
    g_mi_collect = nullptr;
    g_image = nullptr;
    g_ctrl.reset(false);

    if (!image || !enabled) return false;

    char env[32]{};
    if (read_env_flag("V3PERF_MI_WORKER_COLLECT", env, sizeof(env)) && !parse_enabled_env(env)) {
        return false;
    }

    // Fail-closed signature and RIP-anchor checks on Victoria 3 1.15.3.
    if (!matches_bytes(image, kRvaMiCollect, kSigMiCollect, sizeof(kSigMiCollect)) ||
        !matches_bytes(image, kRvaMiHeapCollectEx, kSigMiHeapCollectEx, sizeof(kSigMiHeapCollectEx)) ||
        !matches_bytes(image, kRvaParkWorker, kSigParkWorker, sizeof(kSigParkWorker))) {
        return false;
    }
    // lea rdi, [_mi_stats_main] (48 8D 3D disp32)
    if (image[kRvaStatsPrintAnchor] != 0x48 || image[kRvaStatsPrintAnchor + 1] != 0x8D ||
        image[kRvaStatsPrintAnchor + 2] != 0x3D ||
        !verify_rip_target(image, kRvaStatsPrintAnchor, 3, 7, kRvaMiStatsMain)) {
        return false;
    }
    // mov rax, rbx (48 8B C3? no: 48 89 D8); xor rax, [cookie_key] (48 33 05 disp32)
    if (image[kRvaCookieAnchor + 3] != 0x48 || image[kRvaCookieAnchor + 4] != 0x33 ||
        image[kRvaCookieAnchor + 5] != 0x05 ||
        !verify_rip_target(image, kRvaCookieAnchor + 3, 3, 7, kRvaCookieKey)) {
        return false;
    }

    // Guard against zero-delay configs ((10,0) soft-fault thrash lesson).
    const unsigned char* opt_table = image + kRvaOptionsTable;
    if (!options_allow_worker_collect(opt_table, reinterpret_cast<std::uintptr_t>(image))) {
        return false;
    }

    LARGE_INTEGER freq{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;

    DWORD idx = g_tls_idx.load(std::memory_order_acquire);
    if (idx == TLS_OUT_OF_INDEXES) {
        idx = TlsAlloc();
        if (idx == TLS_OUT_OF_INDEXES) return false;
        DWORD expected = TLS_OUT_OF_INDEXES;
        if (!g_tls_idx.compare_exchange_strong(expected, idx, std::memory_order_acq_rel)) {
            TlsFree(idx);
            idx = expected;
        }
    }

    g_qpf.store(static_cast<std::uint64_t>(freq.QuadPart), std::memory_order_relaxed);
    g_image = image;
    g_mi_collect = reinterpret_cast<MiCollectFn>(image + kRvaMiCollect);
    g_ctrl.reset(true);
    g_ready.store(true, std::memory_order_release);
    return true;
}

bool active() noexcept {
    return g_ready.load(std::memory_order_acquire) && g_ctrl.is_enabled();
}

void maybe_sample_pressure(std::uint64_t now_ms) noexcept {
    if (!g_ready.load(std::memory_order_acquire) || !g_ctrl.try_begin_sample(now_ms)) return;
    SampleInput in{};
    if (query_os_sample(now_ms, in)) {
        g_ctrl.on_sample(in);
    }
    g_ctrl.finish_sample();
}

void on_session_reset() noexcept {
    if (!g_ready.load(std::memory_order_acquire)) return;
    g_ctrl.on_session_reset();
}

// Invoked by multicore_boost's single 0x3e1f490 park hook ONLY when the worker
// is idle with no in-flight task. Strictly calls mi_collect(false) — NEVER true.
void on_worker_park() noexcept {
    if (!g_ready.load(std::memory_order_acquire) || !g_ctrl.is_enabled() || !g_mi_collect) {
        return;
    }
    const DWORD le = GetLastError();
    const DWORD tls = g_tls_idx.load(std::memory_order_acquire);
    if (tls == TLS_OUT_OF_INDEXES) {
        SetLastError(le);
        return;
    }

    const std::uint64_t now_ms = GetTickCount64();
    maybe_sample_pressure(now_ms);

    std::uint64_t worker_gen =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(TlsGetValue(tls)));
    std::uint64_t claimed_gen = 0;
    if (!g_ctrl.try_claim_worker_collect(now_ms, worker_gen, claimed_gen)) {
        SetLastError(le);
        return;
    }

    TlsSetValue(tls, reinterpret_cast<void*>(static_cast<std::uintptr_t>(worker_gen)));
    const std::uint64_t qpf = g_qpf.load(std::memory_order_relaxed);
    LARGE_INTEGER t0{};
    LARGE_INTEGER t1{};
    QueryPerformanceCounter(&t0);
    g_mi_collect(false);
    QueryPerformanceCounter(&t1);

    std::uint64_t dur_us = 0;
    if (qpf > 0 && t1.QuadPart >= t0.QuadPart) {
        const std::uint64_t dt = static_cast<std::uint64_t>(t1.QuadPart - t0.QuadPart);
        dur_us = (dt <= (UINT64_MAX / 1000000ULL)) ? (dt * 1000000ULL / qpf)
                                                   : (dt / qpf) * 1000000ULL;
    }
    g_ctrl.record_collect_result(dur_us, GetTickCount64());
    SetLastError(le);
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!buf || cap == 0) return 0;
    const ControllerSnapshot s = g_ctrl.snapshot();
    const std::uint64_t total_ms = s.total_us / 1000u;
    const std::uint64_t max_ms = s.max_us / 1000u;
#ifdef V3_PROFILE
    const int n = std::snprintf(
        buf, cap,
        "[mi_worker_collect] ready=%d enabled=%d trip=%s fault_trips=%u gen=%llu waves=%llu "
        "claims=%llu runs=%llu total_ms=%llu max_ms=%llu fps=%llu walk=%d walk_segs=%llu "
        "walk_reclaim_mb=%llu walk_xtf_pages=%llu\n",
        g_ready.load(std::memory_order_acquire) ? 1 : 0,
        s.enabled ? 1 : 0,
        trip_name(s.trip),
        s.fault_trips,
        static_cast<unsigned long long>(s.generation),
        static_cast<unsigned long long>(s.waves_armed),
        static_cast<unsigned long long>(s.claims),
        static_cast<unsigned long long>(s.runs),
        static_cast<unsigned long long>(total_ms),
        static_cast<unsigned long long>(max_ms),
        static_cast<unsigned long long>(s.last_fault_rate),
        g_have_walk.load(std::memory_order_acquire) ? 1 : 0,
        static_cast<unsigned long long>(g_last_walk_segs.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_last_walk_reclaim_mb.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_last_walk_xthread_pages.load(std::memory_order_relaxed)));
#else
    const int n = std::snprintf(
        buf, cap,
        "[mi_worker_collect] ready=%d enabled=%d trip=%s fault_trips=%u gen=%llu waves=%llu "
        "claims=%llu runs=%llu total_ms=%llu max_ms=%llu fps=%llu\n",
        g_ready.load(std::memory_order_acquire) ? 1 : 0,
        s.enabled ? 1 : 0,
        trip_name(s.trip),
        s.fault_trips,
        static_cast<unsigned long long>(s.generation),
        static_cast<unsigned long long>(s.waves_armed),
        static_cast<unsigned long long>(s.claims),
        static_cast<unsigned long long>(s.runs),
        static_cast<unsigned long long>(total_ms),
        static_cast<unsigned long long>(max_ms),
        static_cast<unsigned long long>(s.last_fault_rate));
#endif
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

#ifdef V3_PROFILE
bool run_segment_walk(MiSegmentSummary& out, OsStatsSnapshot* os_out) noexcept {
    out = MiSegmentSummary{};
    if (os_out) *os_out = OsStatsSnapshot{};
    if (!g_image) return false;

    AcquireSRWLockExclusive(&g_walk_lock);
    if (!g_walk_buf) {
        g_walk_buf = static_cast<unsigned char*>(
            VirtualAlloc(nullptr, kHeaderBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!g_walk_buf) {
            ReleaseSRWLockExclusive(&g_walk_lock);
            return false;
        }
    }

    const HANDLE self = GetCurrentProcess();
    if (os_out) {
        unsigned char stats[0x80]{};
        SIZE_T got = 0;
        if (ReadProcessMemory(self, g_image + kRvaMiStatsMain, stats, sizeof(stats), &got) &&
            got == sizeof(stats)) {
            const std::uint64_t rcur = rd64(stats + kStatsReservedCurOff);
            const std::uint64_t rpeak = rd64(stats + kStatsReservedPeakOff);
            const std::uint64_t ccur = rd64(stats + kStatsCommittedCurOff);
            const std::uint64_t cpeak = rd64(stats + kStatsCommittedPeakOff);
            if (rcur >= ccur && ccur <= (1ULL << 40)) {
                os_out->reserved_cur = rcur;
                os_out->reserved_peak = rpeak;
                os_out->committed_cur = ccur;
                os_out->committed_peak = cpeak;
                os_out->valid = true;
            }
        }
    }

    std::uint64_t cookie_key = 0;
    SIZE_T got_key = 0;
    if (!ReadProcessMemory(self, g_image + kRvaCookieKey, &cookie_key, sizeof(cookie_key), &got_key) ||
        got_key != sizeof(cookie_key)) {
        cookie_key = 0;
    }

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    auto* p = static_cast<unsigned char*>(si.lpMinimumApplicationAddress);
    auto* const end = static_cast<unsigned char*>(si.lpMaximumApplicationAddress);

    std::uint64_t cur = 0;
    std::uint64_t vq = 0;
    bool cur_ok = false;
    for (;;) {
        MEMORY_BASIC_INFORMATION mbi{};
        const bool more = p < end && VirtualQuery(p, &mbi, sizeof(mbi)) == sizeof(mbi);
        const std::uint64_t ab =
            more ? static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(mbi.AllocationBase))
                 : 0ULL;
        if (!more || mbi.State == MEM_FREE || ab != cur) {
            if (cur_ok) {
                SIZE_T got = 0;
                if (ReadProcessMemory(self, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(cur)),
                                      g_walk_buf, kHeaderBytes, &got) &&
                    got == kHeaderBytes) {
                    parse_segment_header(out, g_walk_buf, kHeaderBytes, cur, cookie_key, vq);
                } else {
                    ++out.bad;
                    out.bad_committed += vq;
                }
            }
            cur = 0;
            vq = 0;
            cur_ok = false;
            if (more && mbi.State != MEM_FREE) {
                cur = ab;
                cur_ok = mbi.Type == MEM_PRIVATE && (ab & (kSegmentSize - 1u)) == 0u &&
                         mbi.BaseAddress == mbi.AllocationBase && mbi.State == MEM_COMMIT;
            }
        }
        if (!more) break;
        if (cur_ok && mbi.State == MEM_COMMIT) vq += static_cast<std::uint64_t>(mbi.RegionSize);
        auto* const next = static_cast<unsigned char*>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= p) break;
        p = next;
    }

    g_last_walk_segs.store(out.segs, std::memory_order_relaxed);
    g_last_walk_reclaim_mb.store(out.reclaimable() >> 20, std::memory_order_relaxed);
    g_last_walk_xthread_pages.store(out.pages_xthread_pending, std::memory_order_relaxed);
    g_have_walk.store(true, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_walk_lock);
    return true;
}
#endif

} // namespace v3::mi_worker_collect
