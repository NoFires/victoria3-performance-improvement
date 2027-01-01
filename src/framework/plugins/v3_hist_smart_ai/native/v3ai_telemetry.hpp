/*
 * Victoria 3 Historical & Smart AI (v3_hist_smart_ai)
 * Lock-Free Fixed-Size Ring Buffer & Atomic Telemetry Counters
 *
 * SPDX-License-Identifier: MIT
 *
 * Hot-path guarantees:
 * - Zero heap allocation, zero mutexes/SRWLOCKs, zero file I/O in hot callbacks.
 * - Sequence-stamped fixed ring slots (`kRingCapacity = 4096`) prevent torn reads on `v3ai.dump`.
 */
#ifndef V3AI_TELEMETRY_HPP
#define V3AI_TELEMETRY_HPP

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "v3ai_types.h"
#include "v3mf_safe.h"

namespace v3ai {

constexpr uint32_t kRingCapacity = 4096u; /* Power of 2 */
constexpr uint32_t kRingMask     = kRingCapacity - 1u;

struct alignas(64) TelemetryRingEntry {
    uint64_t seq;               /* Odd while writing, even (== ticket*2 + 2) when committed */
    double   vanilla_score;
    double   evaluated_score;
    float    multiplier;
    uint32_t elapsed_ns;
    uint16_t building_category;
    uint8_t  mode;
    uint8_t  reason_code;
    uint8_t  econ_law_code;
    uint8_t  land_law_code;
    uint16_t gov_ig_mask;
    uint32_t reserved_pad[4];
};

V3MF_STATIC_ASSERT(sizeof(TelemetryRingEntry) == 64, "TelemetryRingEntry must fit a 64-byte cache line");

struct alignas(64) TelemetryHub {
    int64_t  qpc_freq;

    alignas(64) volatile LONG64 total_calls;
    volatile LONG64 mp_bypass_calls;
    volatile LONG64 human_exempt_calls;
    volatile LONG64 fail_closed_fallbacks;
    volatile LONG64 shadow_evals;
    volatile LONG64 planner_interventions;
    volatile LONG64 neural_inferences;
    volatile LONG64 empty_factory_vetoes;
    volatile LONG64 bottleneck_boosts;
    volatile LONG64 infra_emergency_boosts;
    volatile LONG64 debt_valve_damps;
    volatile LONG64 hist_plausibility_mods;
    volatile LONG64 total_qpc_ticks;
    volatile LONG64 score_delta_hist[V3AI_HISTOGRAM_BUCKETS];

    alignas(64) volatile LONG64 ring_write_cursor;
    TelemetryRingEntry          ring[kRingCapacity];
};

inline void telemetry_init(TelemetryHub &hub) noexcept {
    LARGE_INTEGER freq{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) {
        freq.QuadPart = 10000000LL;
    }
    std::memset(&hub, 0, sizeof(hub));
    hub.qpc_freq = freq.QuadPart;
}

inline uint64_t telemetry_qpc_now() noexcept {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<uint64_t>(now.QuadPart);
}

inline uint64_t telemetry_ticks_to_ns(int64_t freq, uint64_t ticks) noexcept {
    if (freq <= 0) return 0u;
    const uint64_t f = static_cast<uint64_t>(freq);
    const uint64_t sec = ticks / f;
    const uint64_t rem = ticks % f;
    return sec * 1000000000ULL + (rem * 1000000000ULL) / f;
}

inline uint32_t classify_delta_bucket(float mult) noexcept {
    /* Relative multiplier buckets:
     * 0: < 0.50 (-50%)
     * 1: [0.50, 0.80)
     * 2: [0.80, 0.95)
     * 3: [0.95, 1.05] (near neutral)
     * 4: (1.05, 1.20]
     * 5: (1.20, 1.50]
     * 6: (1.50, 2.00]
     * 7: > 2.00 (+100%+)
     */
    if (mult < 0.50f)  return 0u;
    if (mult < 0.80f)  return 1u;
    if (mult < 0.95f)  return 2u;
    if (mult <= 1.05f) return 3u;
    if (mult <= 1.20f) return 4u;
    if (mult <= 1.50f) return 5u;
    if (mult <= 2.00f) return 6u;
    return 7u;
}

inline void telemetry_record_decision(
    TelemetryHub &hub,
    const V3AiCandidateInput &in,
    double evaluated_score,
    float mult,
    uint8_t mode,
    V3AiReasonCode reason,
    uint64_t qpc_elapsed,
    uint32_t sample_stride
) noexcept {
    if (qpc_elapsed != 0ULL) {
        InterlockedAdd64(&hub.total_qpc_ticks, static_cast<LONG64>(qpc_elapsed));
    }

    const uint32_t bucket = classify_delta_bucket(mult);
    InterlockedIncrement64(&hub.score_delta_hist[bucket]);

    switch (reason) {
        case V3AI_REASON_BOTTLENECK_RELIEF:
            InterlockedIncrement64(&hub.bottleneck_boosts);
            break;
        case V3AI_REASON_EMPTY_FACTORY_VETO:
            InterlockedIncrement64(&hub.empty_factory_vetoes);
            break;
        case V3AI_REASON_INFRA_EMERGENCY:
            InterlockedIncrement64(&hub.infra_emergency_boosts);
            break;
        case V3AI_REASON_DEBT_SAFETY_VALVE:
            InterlockedIncrement64(&hub.debt_valve_damps);
            break;
        case V3AI_REASON_HIST_PLAUSIBILITY:
            InterlockedIncrement64(&hub.hist_plausibility_mods);
            break;
        default:
            break;
    }

    const uint64_t call_idx = static_cast<uint64_t>(InterlockedIncrement64(&hub.total_calls));
    const uint32_t stride = (sample_stride == 0u) ? 1u : sample_stride;
    if ((call_idx % stride) != 0u) {
        return;
    }

    const uint64_t ticket = static_cast<uint64_t>(InterlockedIncrement64(&hub.ring_write_cursor)) - 1ULL;
    TelemetryRingEntry &slot = hub.ring[ticket & kRingMask];

    __atomic_store_n(&slot.seq, ticket * 2ULL + 1ULL, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);

    slot.vanilla_score     = in.vanilla_score;
    slot.evaluated_score   = evaluated_score;
    slot.multiplier        = mult;
    slot.elapsed_ns        = static_cast<uint32_t>(telemetry_ticks_to_ns(hub.qpc_freq, qpc_elapsed));
    slot.building_category = in.building_category;
    slot.mode              = mode;
    slot.reason_code       = static_cast<uint8_t>(reason);
    slot.econ_law_code     = in.econ_law_code;
    slot.land_law_code     = in.land_law_code;
    slot.gov_ig_mask       = in.gov_ig_mask;

    __atomic_store_n(&slot.seq, ticket * 2ULL + 2ULL, __ATOMIC_RELEASE);
}

inline void telemetry_snapshot(
    TelemetryHub &hub,
    int32_t active_mode,
    int32_t effective_mode,
    bool weights_loaded,
    uint32_t weights_type,
    uint32_t weights_crc,
    V3AiTelemetrySummary *out
) noexcept {
    if (!out) return;
    std::memset(out, 0, sizeof(*out));
    out->abi_version            = V3AI_ABI_VERSION;
    out->active_mode            = active_mode;
    out->effective_mode         = effective_mode;
    out->weights_loaded         = weights_loaded ? 1 : 0;
    out->weights_model_type     = weights_type;
    out->weights_crc32          = weights_crc;
    out->total_calls            = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.total_calls, 0, 0));
    out->mp_bypass_calls        = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.mp_bypass_calls, 0, 0));
    out->human_exempt_calls     = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.human_exempt_calls, 0, 0));
    out->fail_closed_fallbacks  = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.fail_closed_fallbacks, 0, 0));
    out->shadow_evals           = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.shadow_evals, 0, 0));
    out->planner_interventions  = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.planner_interventions, 0, 0));
    out->neural_inferences      = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.neural_inferences, 0, 0));
    out->empty_factory_vetoes   = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.empty_factory_vetoes, 0, 0));
    out->bottleneck_boosts      = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.bottleneck_boosts, 0, 0));
    out->infra_emergency_boosts = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.infra_emergency_boosts, 0, 0));
    out->debt_valve_damps       = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.debt_valve_damps, 0, 0));
    out->hist_plausibility_mods = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.hist_plausibility_mods, 0, 0));

    const uint64_t ticks = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.total_qpc_ticks, 0, 0));
    out->total_elapsed_ns = telemetry_ticks_to_ns(hub.qpc_freq, ticks);
    out->avg_call_ns      = (out->total_calls > 0u) ? (out->total_elapsed_ns / out->total_calls) : 0u;

    for (uint32_t i = 0; i < V3AI_HISTOGRAM_BUCKETS; ++i) {
        out->score_delta_hist[i] = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.score_delta_hist[i], 0, 0));
    }
}

/* Read up to `max_out` most recent consistent ring entries (cold path only) */
inline size_t telemetry_read_recent_ring(
    TelemetryHub &hub,
    TelemetryRingEntry *out_entries,
    size_t max_out
) noexcept {
    if (!out_entries || max_out == 0) return 0;
    const uint64_t head = static_cast<uint64_t>(InterlockedCompareExchange64(&hub.ring_write_cursor, 0, 0));
    if (head == 0) return 0;

    const uint64_t avail = (head < kRingCapacity) ? head : kRingCapacity;
    const size_t want = (avail < max_out) ? static_cast<size_t>(avail) : max_out;
    size_t got = 0;

    for (size_t i = 0; i < want; ++i) {
        const uint64_t ticket = head - 1ULL - i;
        const TelemetryRingEntry &slot = hub.ring[ticket & kRingMask];
        const uint64_t s1 = __atomic_load_n(&slot.seq, __ATOMIC_ACQUIRE);
        if ((s1 & 1ULL) != 0ULL || s1 != ticket * 2ULL + 2ULL) {
            continue;
        }
        TelemetryRingEntry copy{};
        std::memcpy(&copy, &slot, sizeof(copy));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        const uint64_t s2 = __atomic_load_n(&slot.seq, __ATOMIC_RELAXED);
        if (s1 == s2) {
            out_entries[got++] = copy;
        }
    }
    return got;
}

} // namespace v3ai

#endif /* V3AI_TELEMETRY_HPP */
