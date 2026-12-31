#pragma once

#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::tex_upload_pace {

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
// Paces ONLY upgrades (delta_bytes > 0) on the single background streamer worker
// (ret == 0x3c88ef0), outside [streamer+0x50]. Evictions (delta_bytes <= 0),
// ResetAndPause (0x3c881d9), and FullyLoadAndPause (0x3c88866) pass through immediately.
inline constexpr std::uintptr_t kRvaStreamApply = 0x3c89120u;
inline constexpr std::uintptr_t kRvaStreamCall = 0x3c88ee4u;
inline constexpr std::uintptr_t kRetStreamCall = 0x3c88ef0u;
inline constexpr std::uintptr_t kRvaStreamPause = 0x3c88ec0u;
inline constexpr std::uintptr_t kRvaStreamAcct = 0x3c891e5u;

inline constexpr std::size_t kOffStopFlag = 0x18u;
inline constexpr std::size_t kOffPauseFlag = 0x1b2u;

inline constexpr unsigned kDefaultBudgetMb = 24u;
inline constexpr unsigned kMaxBudgetMb = 256u;
inline constexpr unsigned kDefaultMaxCount = 6u;
inline constexpr std::uint64_t kWindowMs = 16ULL;
inline constexpr std::uint64_t kMaxWaitMs = 25ULL;

struct StreamReq {
    unsigned target_mip;        // +0x00
    unsigned pad;               // +0x04
    void* name_obj;             // +0x08
    std::int64_t delta_bytes;   // +0x10 (>0 upgrade, <=0 eviction)
};
static_assert(sizeof(StreamReq) == 24);
static_assert(offsetof(StreamReq, delta_bytes) == 0x10);

struct Bucket {
    std::uint64_t start_ms = 0;
    std::uint32_t bytes = 0;
    std::uint32_t count = 0;
};
static_assert(sizeof(Bucket) == 16);

using ApplyFn = void (WINAPI*)(unsigned char*, const StreamReq*);

inline unsigned char* g_image = nullptr;
inline ApplyFn g_orig = nullptr;
inline bool g_hooked = false;
inline unsigned g_budget_mb = kDefaultBudgetMb;
inline Bucket g_bucket{};  // Owned exclusively by the single worker thread (0x3c88e20).

inline std::atomic<unsigned long long> g_uploads_seen{0};
inline std::atomic<unsigned long long> g_waits{0};
inline std::atomic<unsigned long long> g_wait_ms{0};
inline std::atomic<unsigned long long> g_aborts{0};

#ifdef V3_PROFILE
using ApplyObserverFn = void (*)(long long dt_qpc) noexcept;
inline std::atomic<ApplyObserverFn> g_observer{nullptr};

inline void set_observer(ApplyObserverFn fn) noexcept {
    g_observer.store(fn, std::memory_order_release);
}
#endif

inline bool is_hooked() noexcept { return g_hooked; }

struct Stats {
    bool hooked = false;
    unsigned budget_mb = 0;
    unsigned long long uploads_seen = 0;
    unsigned long long waits = 0;
    unsigned long long wait_ms = 0;
    unsigned long long aborts = 0;
};

inline Stats snapshot_stats() noexcept {
    return Stats{
        g_hooked,
        g_budget_mb,
        g_uploads_seen.load(std::memory_order_relaxed),
        g_waits.load(std::memory_order_relaxed),
        g_wait_ms.load(std::memory_order_relaxed),
        g_aborts.load(std::memory_order_relaxed),
    };
}

inline unsigned parse_budget_mb(const char* value) noexcept {
    if (!value || value[0] == '\0') return kDefaultBudgetMb;
    std::uint64_t acc = 0;
    for (std::size_t i = 0; value[i] != '\0'; ++i) {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        if (ch < '0' || ch > '9') return kDefaultBudgetMb;
        acc = acc * 10u + static_cast<std::uint64_t>(ch - '0');
        if (acc > kMaxBudgetMb) return kMaxBudgetMb;
    }
    return static_cast<unsigned>(acc);
}

inline bool streamer_stopping(const unsigned char* streamer) noexcept {
    if (!streamer) return true;
    return __atomic_load_n(streamer + kOffStopFlag, __ATOMIC_ACQUIRE) != 0u ||
           __atomic_load_n(streamer + kOffPauseFlag, __ATOMIC_ACQUIRE) != 0u;
}

template <class NowFn, class SleepFn>
inline unsigned pace_upgrade(Bucket& b, const unsigned char* streamer,
                             std::int64_t delta_bytes, std::uint32_t budget_bytes,
                             std::uint32_t max_count, NowFn now_ms_fn, SleepFn sleep1_fn,
                             bool& out_aborted) noexcept {
    out_aborted = false;
    if (delta_bytes <= 0 || budget_bytes == 0 || max_count == 0) return 0u;

    std::uint64_t now = now_ms_fn();
    if (b.start_ms == 0 || now < b.start_ms || (now - b.start_ms) >= kWindowMs) {
        b.start_ms = now;
        b.bytes = 0;
        b.count = 0;
    }

    const std::uint64_t req = static_cast<std::uint64_t>(delta_bytes);
    const bool over_bytes = (b.count > 0) && (req > budget_bytes || b.bytes > budget_bytes - static_cast<std::uint32_t>(req));
    const bool over_count = (b.count >= max_count);

    unsigned waited_slices = 0u;
    if (over_bytes || over_count) {
        const std::uint64_t wait_start = now;
        while (waited_slices < kMaxWaitMs) {
            if (streamer_stopping(streamer)) {
                out_aborted = true;
                break;
            }
            sleep1_fn();
            ++waited_slices;
            now = now_ms_fn();
            if (now < b.start_ms || (now - b.start_ms) >= kWindowMs) {
                b.start_ms = now;
                b.bytes = 0;
                b.count = 0;
                break;
            }
            if (now >= wait_start && (now - wait_start) >= kMaxWaitMs) break;
        }
        // Always start a fresh accounting window if the slice cap elapsed before refill.
        if (!out_aborted && (b.bytes > 0 || b.count > 0) &&
            (now < b.start_ms || (now - b.start_ms) >= kWindowMs || waited_slices >= kMaxWaitMs)) {
            b.start_ms = now;
            b.bytes = 0;
            b.count = 0;
        }
    }

    const std::uint64_t capped_add = req > UINT32_MAX ? UINT32_MAX : req;
    const std::uint64_t next_bytes = static_cast<std::uint64_t>(b.bytes) + capped_add;
    b.bytes = next_bytes > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(next_bytes);
    if (b.count < UINT32_MAX) ++b.count;
    return waited_slices;
}

template <std::size_t N>
inline bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline void WINAPI hook_stream_apply(unsigned char* streamer, const StreamReq* req) {
    if (__builtin_return_address(0) == g_image + kRetStreamCall &&
        streamer && req && req->delta_bytes > 0) {
        g_uploads_seen.fetch_add(1, std::memory_order_relaxed);
        bool aborted = false;
        const unsigned waited = pace_upgrade(
            g_bucket, streamer, req->delta_bytes, g_budget_mb << 20, kDefaultMaxCount,
            []() noexcept -> std::uint64_t { return GetTickCount64(); },
            []() noexcept { Sleep(1); },
            aborted);
        if (waited > 0) {
            g_waits.fetch_add(1, std::memory_order_relaxed);
            g_wait_ms.fetch_add(waited, std::memory_order_relaxed);
        }
        if (aborted) g_aborts.fetch_add(1, std::memory_order_relaxed);
    }
#ifdef V3_PROFILE
    const ApplyObserverFn obs = g_observer.load(std::memory_order_acquire);
    if (obs) {
        LARGE_INTEGER t0{}, t1{};
        QueryPerformanceCounter(&t0);
        g_orig(streamer, req);
        QueryPerformanceCounter(&t1);
        obs(t1.QuadPart >= t0.QuadPart ? (t1.QuadPart - t0.QuadPart) : 0LL);
        return;
    }
#endif
    g_orig(streamer, req);
}

inline bool prepare(unsigned char* base, bool default_enabled) noexcept {
    g_image = base;
    g_hooked = false;
    g_orig = nullptr;
    g_bucket = {};
    if (!base) return true;

    char opt[32]{};
    const DWORD n = GetEnvironmentVariableA("V3PERF_TEX_UPLOAD_BUDGET_MB", opt, sizeof(opt));
    const bool has_env = (n > 0 && n < sizeof(opt));
    g_budget_mb = has_env ? parse_budget_mb(opt) : kDefaultBudgetMb;
    if (g_budget_mb == 0u) return true;
    if (!default_enabled && !has_env) return true;

    if (!matches(base, kRvaStreamApply,
                 "\x48\x89\x5c\x24\x08\x55\x56\x57\x48\x83\xec\x20\x48\x8b\xf2\x48\x8b\xe9\x4c\x8b\x42\x08\x49\x83") ||
        !matches(base, kRvaStreamCall,
                 "\x8d\x54\x24\x30\x48\x8b\xcf\xe8\x30\x02\x00\x00\x48\x8b\xce\xff") ||
        !matches(base, kRvaStreamPause,
                 "\x80\xbf\xb2\x01\x00\x00\x00\x75\x3b\x48\x8d\x44\x24\x30\x48\x89") ||
        !matches(base, kRvaStreamAcct,
                 "\x48\x8b\x46\x10\xf0\x48\x01\x85\xa8\x01\x00\x00\x48\x8b\x5c\x24")) {
        return true;
    }

    if (MH_CreateHook(base + kRvaStreamApply, reinterpret_cast<void*>(&hook_stream_apply),
                      reinterpret_cast<void**>(&g_orig)) == MH_OK) {
        g_hooked = true;
    } else {
        g_orig = nullptr;
    }
    return true;
}

} // namespace v3::tex_upload_pace
