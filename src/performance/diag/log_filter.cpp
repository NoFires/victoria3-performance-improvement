#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include "log_counts.hpp"

namespace v3::log_filter {
namespace {

using SinkItFn = void (WINAPI*)(void*, const LogMsg*);

SinkItFn orig_sink_it = nullptr;
unsigned char* g_image = nullptr;
Config g_cfg{};
bool g_active = false;
SRWLOCK g_lock = SRWLOCK_INIT;
FilterState g_state{};
ErrorCounts g_errors{};
std::atomic<bool> g_reporting{false};
std::atomic<std::uint64_t> g_err_exempt{0}, g_critical{0};

int read_counts(const V3PerfLogKey* key, V3PerfLogCounts* out) noexcept {
    if (!out || out->struct_size < sizeof(*out)) return V3MF_EARG;
    if (!g_reporting.load(std::memory_order_acquire)) return V3MF_ENOTFOUND;
    if (!TryAcquireSRWLockShared(&g_lock)) return V3MF_EBUSY;
    const auto value = g_errors.read(key, g_err_exempt.load(std::memory_order_relaxed),
                                    g_critical.load(std::memory_order_relaxed));
    ReleaseSRWLockShared(&g_lock);
    *out = value;
    return V3MF_OK;
}

// Relaxed diagnostic mirrors so summary() stays non-blocking on exit.
// Fast-path exempt calls never touch g_lock; combine both counters in summary().
std::atomic<std::uint64_t> g_exempt_fast{0};
std::atomic<std::uint64_t> g_seen{0};
std::atomic<std::uint64_t> g_kept{0};
std::atomic<std::uint64_t> g_suppressed{0};
std::atomic<std::uint64_t> g_summaries{0};
std::atomic<std::uint64_t> g_exempt{0};
std::atomic<std::uint64_t> g_evictions{0};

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

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

void WINAPI on_sink_it(void* logger, const LogMsg* msg) {
    if (!g_active || !logger || !msg) {
        orig_sink_it(logger, msg);
        return;
    }

    // Fast path outside lock for exempt messages (errors, criticals, sync/OOS, Processing Tick).
    if (is_exempt(*msg)) {
        if (msg->level == 4) g_err_exempt.fetch_add(1, std::memory_order_relaxed);
        if (msg->level == kLevelCritical) g_critical.fetch_add(1, std::memory_order_relaxed);
        g_exempt_fast.fetch_add(1u, std::memory_order_relaxed);
        orig_sink_it(logger, msg);
        return;
    }

    const std::uint64_t now_ms = GetTickCount64();
    Decision dec{};
    AcquireSRWLockExclusive(&g_lock);
    dec = g_state.record(*msg, now_ms, g_cfg);
    g_errors.record(*msg, dec);
    // Publish counters while holding g_lock so snapshots stay strictly monotonic.
    g_seen.store(g_state.stats.seen, std::memory_order_relaxed);
    g_kept.store(g_state.stats.kept, std::memory_order_relaxed);
    g_suppressed.store(g_state.stats.suppressed, std::memory_order_relaxed);
    g_summaries.store(g_state.stats.summaries, std::memory_order_relaxed);
    g_exempt.store(g_state.stats.exempt, std::memory_order_relaxed);
    g_evictions.store(g_state.stats.evictions, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_lock);

    if (dec.action == Action::Suppress) {
        return;
    }
    if (dec.action == Action::EmitSummary) {
        char buf[kMaxSummaryPayload]{};
        const std::size_t len = format_summary_payload(buf, sizeof(buf),
                                                       dec.suppressed_count, msg->payload);
        if (len > 0u) {
            LogMsg summary_msg = *msg;
            summary_msg.payload.data = buf;
            summary_msg.payload.size = len;
            orig_sink_it(logger, &summary_msg);
            return;
        }
    }
    orig_sink_it(logger, msg);
}

} // namespace

const V3PerfLogFilterV1 counts_service{sizeof(V3PerfLogFilterV1), 1, read_counts};

void enable_counts() noexcept {
    g_reporting.store(g_active, std::memory_order_release);
}

bool prepare(unsigned char* base, bool enable) {
    g_reporting.store(false, std::memory_order_release);
    g_image = base;
    g_active = false;
    g_cfg = Config{};
    if (!enable || !base) return true;

    char env_buf[32]{};
    if (read_env("V3PERF_LOG_FILTER", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    if (read_env("V3PERF_LOG_FILTER_KEEP", env_buf, sizeof(env_buf))) {
        g_cfg.keep_count = parse_clamped_u32(env_buf, kDefaultKeepCount, 1u, kMaxKeepCount);
    }
    if (read_env("V3PERF_LOG_FILTER_SUMMARY", env_buf, sizeof(env_buf))) {
        g_cfg.summary_interval = parse_clamped_u32(env_buf, kDefaultSummaryInterval,
                                                   0u, kMaxSummaryInterval);
    }

    if (!matches(base, kRvaLoggerSinkIt, kSigLoggerSinkIt)) {
        return true;
    }

    AcquireSRWLockExclusive(&g_lock);
    g_state.reset();
    ReleaseSRWLockExclusive(&g_lock);
    g_exempt_fast.store(0u, std::memory_order_relaxed);
    g_seen.store(0u, std::memory_order_relaxed);
    g_kept.store(0u, std::memory_order_relaxed);
    g_suppressed.store(0u, std::memory_order_relaxed);
    g_summaries.store(0u, std::memory_order_relaxed);
    g_exempt.store(0u, std::memory_order_relaxed);
    g_evictions.store(0u, std::memory_order_relaxed);

    void* orig = nullptr;
    if (MH_CreateHook(base + kRvaLoggerSinkIt,
                      reinterpret_cast<void*>(&on_sink_it), &orig) != MH_OK) {
        return true;
    }
    orig_sink_it = reinterpret_cast<SinkItFn>(orig);
    g_active = true;
    return true;
}

std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0u;
    const std::uint64_t fast = g_exempt_fast.load(std::memory_order_relaxed);
    Stats st{};
    st.seen = g_seen.load(std::memory_order_relaxed) + fast;
    st.kept = g_kept.load(std::memory_order_relaxed);
    st.suppressed = g_suppressed.load(std::memory_order_relaxed);
    st.summaries = g_summaries.load(std::memory_order_relaxed);
    st.exempt = g_exempt.load(std::memory_order_relaxed) + fast;
    st.evictions = g_evictions.load(std::memory_order_relaxed);
    return format_diag(buf, cap, g_active ? 1u : 0u, g_cfg, st);
}

} // namespace v3::log_filter
