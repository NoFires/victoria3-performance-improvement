#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::mi_worker_collect {

// Clean-Room Victoria 3 1.15.3 (embedded mimalloc v2.0.x) constants.
// All RVAs and signatures independently verified on release/1.15.3.
inline constexpr std::uintptr_t kRvaMiCollect = 0x440b430u;
inline constexpr std::uintptr_t kRvaMiHeapCollectEx = 0x440b110u;
inline constexpr std::uintptr_t kRvaMiStatsMain = 0x5beb480u;
inline constexpr std::uintptr_t kRvaCookieKey = 0x5438628u;
inline constexpr std::uintptr_t kRvaOptionsTable = 0x5436bb0u;
inline constexpr std::uintptr_t kRvaParkWorker = 0x3e1f490u;

// Unique RIP-relative anchor instructions inside mimalloc 2.0.x (.text cnt=1).
inline constexpr std::uintptr_t kRvaStatsPrintAnchor = 0x4408322u; // lea rdi, [_mi_stats_main]
inline constexpr std::uintptr_t kRvaCookieAnchor = 0x4401f96u;     // mov rax,rbx; xor rax,[cookie_key]

// Option table indices and verified name RVAs (0x5436bb0 + index * 0x20).
inline constexpr int kOptDecommitDelay = 15;
inline constexpr int kOptSegmentDecommitDelay = 23;
inline constexpr int kOptDecommitExtendDelay = 24;
inline constexpr std::uintptr_t kRvaNameDecommitDelay = 0x4666948u;
inline constexpr std::uintptr_t kRvaNameSegmentDecommitDelay = 0x46669d8u;
inline constexpr std::uintptr_t kRvaNameDecommitExtendDelay = 0x46669f0u;

// Verified 24-byte unique prologues (1.15.3).
inline constexpr unsigned char kSigMiCollect[24] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xEC, 0x20, 0x0F, 0xB6, 0xF9, 0x8B, 0x15, 0xBD,
    0x17, 0x83, 0x01, 0x65, 0x48, 0x8B, 0x04, 0x25,
};
inline constexpr unsigned char kSigMiHeapCollectEx[24] = {
    0x48, 0x85, 0xC9, 0x0F, 0x84, 0xC1, 0x01, 0x00,
    0x00, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC,
    0x28, 0x48, 0x8D, 0x05, 0xD8, 0xBD, 0x02, 0x01,
};
inline constexpr unsigned char kSigParkWorker[24] = {
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B,
    0xD9, 0xE8, 0x86, 0x23, 0x5F, 0x00, 0x85, 0xC0,
    0x75, 0x5E, 0x81, 0x7B, 0x4C, 0xFF, 0xFF, 0xFF,
};

// Verified segment / slice / page layout offsets (mimalloc v2.0.x in 1.15.3).
inline constexpr std::uint64_t kSegmentSize = 32ULL << 20;
inline constexpr std::uint64_t kSliceSize = 64ULL << 10;
inline constexpr std::uint32_t kSlicesPerSegment = 512u;
inline constexpr std::size_t kSliceStride = 0x50u;
inline constexpr std::size_t kOffAllowDecommit = 0x20u;
inline constexpr std::size_t kOffDecommitExpire = 0x28u;
inline constexpr std::size_t kOffDecommitMask = 0x30u; // 64 bytes = 512 bits
inline constexpr std::size_t kOffCommitMask = 0x70u;   // 64 bytes = 512 bits
inline constexpr std::size_t kOffCookie = 0xd8u;
inline constexpr std::size_t kOffSegSlices = 0xe0u;
inline constexpr std::size_t kOffInfoSlices = 0xe8u;
inline constexpr std::size_t kOffKind = 0xf0u;
inline constexpr std::size_t kOffSliceEntries = 0xf8u;
inline constexpr std::size_t kOffThreadId = 0x100u;
inline constexpr std::size_t kOffSlices = 0x108u;
inline constexpr std::size_t kHeaderBytes =
    kOffSlices + static_cast<std::size_t>(kSlicesPerSegment + 1u) * kSliceStride;

inline constexpr std::size_t kPageSliceCountOff = 0x00u;
inline constexpr std::size_t kPageFlagsOff = 0x0eu;
inline constexpr std::size_t kPageUsedOff = 0x18u;
inline constexpr std::size_t kPageBlockSizeOff = 0x1cu;
inline constexpr std::size_t kPageXThreadFreeOff = 0x28u;
inline constexpr std::uint32_t kHugeBlockSizeThreshold = 0x80000000u;

// Verified _mi_stats_main offsets (reserved +0x40, committed +0x60; 0x20B per count).
inline constexpr std::size_t kStatsReservedPeakOff = 0x50u;
inline constexpr std::size_t kStatsReservedCurOff = 0x58u;
inline constexpr std::size_t kStatsCommittedPeakOff = 0x70u;
inline constexpr std::size_t kStatsCommittedCurOff = 0x78u;

inline constexpr std::size_t kMaxTrackedThreads = 48u;

// Pressure-aware + hysteresis + staggered batch parameters.
inline constexpr std::uint64_t kCommitTriggerBytes = 3ULL << 30;      // <= 3.0 GiB
inline constexpr std::uint64_t kCommitRearmBytes = 4ULL << 30;        // >= 4.0 GiB (+1 GiB hysteresis)
inline constexpr std::uint64_t kPhysTriggerBytes = 1536ULL << 20;     // <= 1.5 GiB
inline constexpr std::uint64_t kPhysRearmBytes = 2560ULL << 20;       // >= 2.5 GiB (+1 GiB hysteresis)
inline constexpr std::uint64_t kPrivGrowthTriggerBytes = 512ULL << 20;// +512 MiB above baseline
inline constexpr std::uint64_t kPrivGrowthRearmBytes = 256ULL << 20;  // hysteresis release delta
inline constexpr std::uint64_t kSampleIntervalMs = 5000ULL;           // OS sample cadence
inline constexpr std::uint32_t kSustainSamples = 2u;                  // avoid single-spike triggers
inline constexpr std::uint64_t kWaveCooldownMs = 120000ULL;           // >= 120 s between waves
inline constexpr std::uint64_t kStaggerSpacingMs = 350ULL;            // 1 idle worker per 350 ms
inline constexpr std::uint64_t kMaxCollectUs = 25000ULL;              // >25 ms hard stop
inline constexpr std::uint64_t kFaultWindowMs = 10000ULL;             // attribute spikes within 10 s
inline constexpr std::uint64_t kFaultMinRatePerSec = 10000ULL;        // >= 10k faults/s
inline constexpr std::uint64_t kFaultSpikeImmediatePerSec = 25000ULL; // instant backoff threshold
inline constexpr std::uint64_t kFaultBaselineFloorPerSec = 1000ULL;   // avoid div-by-zero on idle
inline constexpr std::uint64_t kFaultBackoffMs = 300000ULL;           // 5 min backoff on 1st trip

inline bool ascii_eq_ci(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

// V3PERF_MI_WORKER_COLLECT: "0"/"off"/"false" disables; empty/"auto"/"1"/"on"/"true" enables.
inline bool parse_enabled_env(const char* value) noexcept {
    if (!value || value[0] == '\0' || ascii_eq_ci(value, "auto")) return true;
    if (ascii_eq_ci(value, "0") || ascii_eq_ci(value, "off") || ascii_eq_ci(value, "false"))
        return false;
    if (ascii_eq_ci(value, "1") || ascii_eq_ci(value, "on") || ascii_eq_ci(value, "true"))
        return true;
    return true;
}

inline std::uint64_t rd64(const unsigned char* p) noexcept {
    std::uint64_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline std::uint32_t rd32(const unsigned char* p) noexcept {
    std::uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline std::int32_t rdi32(const unsigned char* p) noexcept {
    std::int32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

// Portable branchless SWAR popcount64 (avoids emitting POPCNT on baseline targets).
inline unsigned popcount64(std::uint64_t x) noexcept {
    x -= (x >> 1) & 0x5555555555555555ULL;
    x = (x & 0x3333333333333333ULL) + ((x >> 2) & 0x3333333333333333ULL);
    x = (x + (x >> 4)) & 0x0f0f0f0f0f0f0f0fULL;
    return static_cast<unsigned>((x * 0x0101010101010101ULL) >> 56);
}

inline std::uint64_t mask_committed_bytes(const unsigned char* mask64,
                                          std::uint32_t begin_slice,
                                          std::uint32_t end_slice) noexcept {
    std::uint64_t slices = 0;
    if (end_slice > kSlicesPerSegment) end_slice = kSlicesPerSegment;
    for (std::uint32_t i = begin_slice; i < end_slice; ++i) {
        slices += (mask64[i >> 3] >> (i & 7u)) & 1u;
    }
    return slices * kSliceSize;
}

// Require non-zero page/segment decommit delays (refuse (10,0)-class boundary thrash configs).
inline bool options_allow_worker_collect(const unsigned char* table,
                                         std::uintptr_t image_base) noexcept {
    if (!table) return false;
    struct Check {
        int index;
        std::uintptr_t name_rva;
    };
    static constexpr Check kChecks[3] = {
        {kOptDecommitDelay, kRvaNameDecommitDelay},
        {kOptSegmentDecommitDelay, kRvaNameSegmentDecommitDelay},
        {kOptDecommitExtendDelay, kRvaNameDecommitExtendDelay},
    };
    int vals[3]{};
    for (std::size_t i = 0; i < 3; ++i) {
        const unsigned char* e = table + static_cast<std::size_t>(kChecks[i].index) * 32u;
        const int val = rdi32(e + 0);
        const int init = rdi32(e + 4);
        const int idx = rdi32(e + 8);
        const std::uint64_t name = rd64(e + 16);
        if (idx != kChecks[i].index || name != static_cast<std::uint64_t>(image_base) + kChecks[i].name_rva)
            return false;
        if (i < 2u && init == 0) return false;
        vals[i] = val;
    }
    return vals[0] > 0 && vals[1] > 0 && vals[2] >= 0;
}

struct MiThreadRetention {
    std::uint64_t tid = 0;
    std::uint64_t committed = 0;
    std::uint64_t used = 0;
    std::uint64_t reclaimable = 0; // empty pages + committed free spans
    std::uint32_t segs = 0;
    std::uint32_t xthread_pages = 0;
};

struct MiSegmentSummary {
    std::uint64_t segs = 0;
    std::uint64_t huge = 0;
    std::uint64_t bad = 0;
    std::uint64_t mismatch = 0;
    std::uint64_t committed = 0;
    std::uint64_t vq_committed = 0;
    std::uint64_t huge_committed = 0;
    std::uint64_t bad_committed = 0;
    std::uint64_t meta = 0;
    std::uint64_t used = 0;
    std::uint64_t slack = 0;
    std::uint64_t empty = 0;
    std::uint64_t free_committed = 0;
    std::uint64_t pending = 0;
    std::uint64_t pages = 0;
    std::uint64_t pages_empty = 0;
    std::uint64_t pages_xthread_pending = 0;
    std::uint64_t abandoned_segs = 0;
    std::uint64_t abandoned_committed = 0;
    std::uint64_t thr_other_committed = 0;
    std::size_t thread_count = 0;
    MiThreadRetention threads[kMaxTrackedThreads]{};

    std::uint64_t reclaimable() const noexcept { return empty + free_committed; }
};

inline MiThreadRetention* find_or_add_thread(MiSegmentSummary& s,
                                             std::uint64_t tid) noexcept {
    for (std::size_t i = 0; i < s.thread_count; ++i) {
        if (s.threads[i].tid == tid) return &s.threads[i];
    }
    if (s.thread_count >= kMaxTrackedThreads) return nullptr;
    MiThreadRetention* slot = &s.threads[s.thread_count++];
    *slot = MiThreadRetention{};
    slot->tid = tid;
    return slot;
}

// Pure segment-header parser (no OS calls). Stages into locals so any torn or
// invalid snapshot leaves summary totals untouched. Returns: 0 normal, 1 huge, -1 bad.
inline int parse_segment_header(MiSegmentSummary& out,
                                const unsigned char* hdr,
                                std::size_t hdr_len,
                                std::uint64_t va,
                                std::uint64_t cookie_key,
                                std::uint64_t vq_committed) noexcept {
    if (!hdr || hdr_len < kHeaderBytes || (va & (kSegmentSize - 1u)) != 0) {
        ++out.bad;
        out.bad_committed += vq_committed;
        return -1;
    }
    if (cookie_key != 0 && (rd64(hdr + kOffCookie) ^ va) != cookie_key) {
        ++out.bad;
        out.bad_committed += vq_committed;
        return -1;
    }

    const std::uint64_t seg_slices = rd64(hdr + kOffSegSlices);
    const std::uint64_t info_slices = rd64(hdr + kOffInfoSlices);
    const std::uint64_t entries = rd64(hdr + kOffSliceEntries);
    const std::uint32_t kind = rd32(hdr + kOffKind);
    const std::uint64_t tid = rd64(hdr + kOffThreadId);

    if (kind == 1u) {
        const std::uint64_t want_ent =
            seg_slices < kSlicesPerSegment ? seg_slices : kSlicesPerSegment;
        if (seg_slices < 1u || info_slices < 1u || info_slices > 64u || entries != want_ent) {
            ++out.bad;
            out.bad_committed += vq_committed;
            return -1;
        }
        ++out.huge;
        out.huge_committed += vq_committed;
        return 1;
    }

    if (kind != 0u || seg_slices != kSlicesPerSegment || entries != kSlicesPerSegment ||
        info_slices < 1u || info_slices > 64u) {
        ++out.bad;
        out.bad_committed += vq_committed;
        return -1;
    }

    const unsigned char* cm = hdr + kOffCommitMask;
    const unsigned char* dm = hdr + kOffDecommitMask;
    std::uint64_t committed = 0;
    std::uint64_t pending = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        const std::uint64_t c = rd64(cm + i * 8u);
        const std::uint64_t d = rd64(dm + i * 8u);
        committed += static_cast<std::uint64_t>(popcount64(c)) * kSliceSize;
        pending += static_cast<std::uint64_t>(popcount64(c & d)) * kSliceSize;
    }

    std::uint64_t meta = 0;
    std::uint64_t used = 0;
    std::uint64_t slack = 0;
    std::uint64_t empty = 0;
    std::uint64_t freec = 0;
    std::uint64_t pages = 0;
    std::uint64_t pages_empty = 0;
    std::uint32_t xthread_pages = 0;

    std::uint32_t idx = 0;
    while (idx < kSlicesPerSegment) {
        const unsigned char* sl = hdr + kOffSlices + static_cast<std::size_t>(idx) * kSliceStride;
        const std::uint32_t cnt = rd32(sl + kPageSliceCountOff);
        const std::uint32_t bsize = rd32(sl + kPageBlockSizeOff);
        const std::uint32_t pused = rd32(sl + kPageUsedOff);
        const std::uint64_t xtf = rd64(sl + kPageXThreadFreeOff);
        if (cnt == 0u || idx + cnt > kSlicesPerSegment) {
            ++out.bad;
            out.bad_committed += vq_committed;
            return -1;
        }
        const std::uint64_t span_committed = mask_committed_bytes(cm, idx, idx + cnt);
        if (idx < info_slices) {
            meta += span_committed;
        } else if (bsize == 0u) {
            freec += span_committed;
        } else {
            ++pages;
            if ((xtf & ~3ULL) != 0u) ++xthread_pages;
            const std::uint64_t max_bytes = static_cast<std::uint64_t>(cnt) * kSliceSize;
            std::uint64_t used_bytes = bsize >= kHugeBlockSizeThreshold
                                           ? span_committed
                                           : static_cast<std::uint64_t>(pused) * bsize;
            if (used_bytes > max_bytes) {
                ++out.bad;
                out.bad_committed += vq_committed;
                return -1;
            }
            if (used_bytes > span_committed) used_bytes = span_committed;
            if (pused == 0u) {
                empty += span_committed;
                ++pages_empty;
            } else {
                used += used_bytes;
                slack += span_committed - used_bytes;
            }
        }
        idx += cnt;
    }

    ++out.segs;
    out.committed += committed;
    out.vq_committed += vq_committed;
    out.pending += pending;
    const std::uint64_t diff =
        committed > vq_committed ? (committed - vq_committed) : (vq_committed - committed);
    if (diff > (1ULL << 20)) ++out.mismatch;
    out.meta += meta;
    out.used += used;
    out.slack += slack;
    out.empty += empty;
    out.free_committed += freec;
    out.pages += pages;
    out.pages_empty += pages_empty;
    out.pages_xthread_pending += xthread_pages;
    if (tid == 0u) {
        ++out.abandoned_segs;
        out.abandoned_committed += committed;
    }
    if (MiThreadRetention* t = find_or_add_thread(out, tid)) {
        ++t->segs;
        t->committed += committed;
        t->used += used;
        t->reclaimable += empty + freec;
        t->xthread_pages += xthread_pages;
    } else {
        out.thr_other_committed += committed;
    }
    return 0;
}

enum class TripReason : std::uint8_t {
    none = 0,
    slow_call = 1,
    fault_storm = 2,
};

struct SampleInput {
    std::uint64_t now_ms = 0;
    std::uint64_t avail_commit = 0;
    std::uint64_t avail_phys = 0;
    std::uint64_t private_commit = 0;
    std::uint64_t page_faults = 0;
};

struct ControllerSnapshot {
    bool enabled = false;
    bool pressure_latched = false;
    TripReason trip = TripReason::none;
    std::uint32_t fault_trips = 0;
    std::uint64_t generation = 0;
    std::uint64_t claims = 0;
    std::uint64_t runs = 0;
    std::uint64_t total_us = 0;
    std::uint64_t max_us = 0;
    std::uint64_t waves_armed = 0;
    std::uint64_t last_fault_rate = 0;
};

// Lock-free pressure-aware + hysteresis + staggered single-token controller.
// All hot-path worker reads are relaxed atomics; OS sampling is serialized by
// an atomic try-lock (never blocks any worker).
class WorkerCollectController {
public:
    void reset(bool enable) noexcept {
        enabled_.store(enable, std::memory_order_release);
        trip_.store(static_cast<std::uint8_t>(TripReason::none), std::memory_order_release);
        generation_.store(0, std::memory_order_release);
        next_slot_ms_.store(0, std::memory_order_release);
        last_collect_ms_.store(0, std::memory_order_release);
        last_sample_ms_atomic_.store(0, std::memory_order_relaxed);
        backoff_until_ms_ = 0;
        reset_pending_.store(false, std::memory_order_relaxed);
        claims_.store(0, std::memory_order_relaxed);
        runs_.store(0, std::memory_order_relaxed);
        total_us_.store(0, std::memory_order_relaxed);
        max_us_.store(0, std::memory_order_relaxed);
        waves_armed_.store(0, std::memory_order_relaxed);
        fault_trips_.store(0, std::memory_order_relaxed);
        last_fault_rate_.store(0, std::memory_order_relaxed);
        sampling_busy_.store(false, std::memory_order_relaxed);
        pressure_latched_.store(false, std::memory_order_relaxed);
        sample_inited_ = false;
        sustained_pressure_ = 0;
        sustained_fault_ = 0;
        baseline_private_ = 0;
        last_wave_private_ = 0;
        last_wave_ms_ = 0;
        backoff_until_ms_ = 0;
        last_sample_ms_ = 0;
        last_faults_ = 0;
        baseline_fps_ = 0;
        have_baseline_fps_ = false;
    }

    bool is_enabled() const noexcept {
        return enabled_.load(std::memory_order_acquire);
    }

    bool try_begin_sample(std::uint64_t now_ms) noexcept {
        const auto due = [this, now_ms]() noexcept {
            const auto last = last_sample_ms_atomic_.load(std::memory_order_relaxed);
            return last == 0 || (now_ms >= last && now_ms - last >= kSampleIntervalMs);
        };
        if (!is_enabled() || !due()) return false;
        bool expected = false;
        if (!sampling_busy_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            return false;
        }
        // Another worker may have completed a sample between the fast check and the CAS.
        if (!due()) {
            finish_sample();
            return false;
        }
        return true;
    }

    void finish_sample() noexcept {
        sampling_busy_.store(false, std::memory_order_release);
    }

    // Call exclusively under try_begin_sample() (or single-threaded in unit tests).
    // Returns true if a new staggered worker-collection generation was armed.
    bool on_sample(const SampleInput& in) noexcept {
        if (!is_enabled()) return false;

        last_sample_ms_atomic_.store(in.now_ms, std::memory_order_relaxed);

        if (reset_pending_.exchange(false, std::memory_order_acq_rel)) {
            sample_inited_ = false;
            baseline_private_ = 0;
            last_wave_private_ = 0;
            sustained_pressure_ = 0;
            sustained_fault_ = 0;
            pressure_latched_.store(false, std::memory_order_relaxed);
            last_collect_ms_.store(0, std::memory_order_release);
        }

        if (!sample_inited_) {
            sample_inited_ = true;
            baseline_private_ = in.private_commit;
            last_sample_ms_ = in.now_ms;
            last_faults_ = in.page_faults;
            return false;
        }

        if (in.private_commit > 0 && in.private_commit < baseline_private_) {
            baseline_private_ = in.private_commit;
        }

        const std::uint64_t dt_ms =
            in.now_ms >= last_sample_ms_ ? (in.now_ms - last_sample_ms_) : 0;
        const std::uint64_t df =
            in.page_faults >= last_faults_ ? (in.page_faults - last_faults_) : 0;
        last_sample_ms_ = in.now_ms;
        last_faults_ = in.page_faults;

        std::uint64_t fps = 0;
        if (dt_ms >= 250u) {
            fps = (df <= (UINT64_MAX / 1000u)) ? (df * 1000u / dt_ms) : UINT64_MAX;
            last_fault_rate_.store(fps, std::memory_order_relaxed);
            const std::uint64_t last_col = last_collect_ms_.load(std::memory_order_relaxed);
            const bool recent_collect =
                last_col != 0 && in.now_ms >= last_col && (in.now_ms - last_col) <= kFaultWindowMs;

            if (recent_collect) {
                const std::uint64_t ref =
                    baseline_fps_ > kFaultBaselineFloorPerSec ? baseline_fps_
                                                              : kFaultBaselineFloorPerSec;
                const bool spike = fps >= kFaultMinRatePerSec && fps >= ref * 2u;
                const bool extreme = fps >= kFaultSpikeImmediatePerSec && fps >= ref * 2u;
                if (spike) {
                    ++sustained_fault_;
                    if (extreme || sustained_fault_ >= 2u) {
                        sustained_fault_ = 0;
                        sustained_pressure_ = 0;
                        pressure_latched_.store(false, std::memory_order_relaxed);
                        const std::uint32_t trips =
                            fault_trips_.fetch_add(1u, std::memory_order_relaxed) + 1u;
                        // Bump past any pending unclaimed slots by advancing backoff & zeroing
                        // eligibility window; generation stays unchanged.
                        if (trips >= 2u) {
                            trip_.store(static_cast<std::uint8_t>(TripReason::fault_storm),
                                        std::memory_order_release);
                            enabled_.store(false, std::memory_order_release);
                        } else {
                            backoff_until_ms_ = in.now_ms + kFaultBackoffMs;
                        }
                        return false;
                    }
                } else {
                    sustained_fault_ = 0;
                }
            } else {
                sustained_fault_ = 0;
                // Track calm-period baseline with integer EWMA (7/8 old + 1/8 new).
                if (!have_baseline_fps_) {
                    baseline_fps_ = fps;
                    have_baseline_fps_ = true;
                } else if (fps < kFaultMinRatePerSec) {
                    baseline_fps_ = (baseline_fps_ * 7u + fps) / 8u;
                }
            }
        }

        if (in.now_ms < backoff_until_ms_) {
            sustained_pressure_ = 0;
            return false;
        }

        const bool low_commit = in.avail_commit <= kCommitTriggerBytes;
        const bool low_phys = in.avail_phys <= kPhysTriggerBytes;
        const std::uint64_t growth_anchor =
            last_wave_private_ > baseline_private_ ? last_wave_private_ : baseline_private_;
        const bool high_growth = in.private_commit >= growth_anchor + kPrivGrowthTriggerBytes;
        const bool pressure_now = low_commit || low_phys || high_growth;

        const bool commit_ok = in.avail_commit >= kCommitRearmBytes;
        const bool phys_ok = in.avail_phys >= kPhysRearmBytes;
        const bool growth_ok = in.private_commit < baseline_private_ + kPrivGrowthRearmBytes;

        if (pressure_latched_.load(std::memory_order_relaxed)) {
            if (commit_ok && phys_ok && growth_ok) {
                pressure_latched_.store(false, std::memory_order_release);
                sustained_pressure_ = 0;
            } else {
                // Allow a follow-up wave only if cooldown elapsed AND real new pressure persists.
                const bool cooled =
                    last_wave_ms_ == 0 ||
                    (in.now_ms >= last_wave_ms_ && (in.now_ms - last_wave_ms_) >= kWaveCooldownMs);
                if (cooled && (low_commit || low_phys || high_growth)) {
                    if (sustained_pressure_ < kSustainSamples) ++sustained_pressure_;
                    if (sustained_pressure_ >= kSustainSamples) {
                        sustained_pressure_ = 0;
                        last_wave_ms_ = in.now_ms;
                        last_wave_private_ = in.private_commit;
                        generation_.fetch_add(1u, std::memory_order_release);
                        waves_armed_.fetch_add(1u, std::memory_order_relaxed);
                        return true;
                    }
                }
            }
            return false;
        }

        if (!pressure_now) {
            sustained_pressure_ = 0;
            return false;
        }

        if (sustained_pressure_ < kSustainSamples) ++sustained_pressure_;
        if (sustained_pressure_ < kSustainSamples) return false;

        const bool cooled =
            last_wave_ms_ == 0 ||
            (in.now_ms >= last_wave_ms_ && (in.now_ms - last_wave_ms_) >= kWaveCooldownMs);
        if (!cooled) return false;

        sustained_pressure_ = 0;
        last_wave_ms_ = in.now_ms;
        last_wave_private_ = in.private_commit;
        generation_.fetch_add(1u, std::memory_order_release);
        pressure_latched_.store(true, std::memory_order_release);
        waves_armed_.fetch_add(1u, std::memory_order_relaxed);
        return true;
    }

    // Race-free session/load reset: only clears baseline, pressure, and fault-window
    // tracking without arming an unconditional wave on healthy hosts.
    // Non-atomic sample state is consumed exclusively under sampling_busy_ in on_sample().
    void on_session_reset() noexcept {
        if (!is_enabled()) return;
        reset_pending_.store(true, std::memory_order_release);
        pressure_latched_.store(false, std::memory_order_release);
        last_collect_ms_.store(0, std::memory_order_release);
        last_sample_ms_atomic_.store(0, std::memory_order_release);
    }

    // Hot-path idle-worker admission: strictly 1 worker per kStaggerSpacingMs.
    // Losers keep their old worker_last_gen so they stay eligible next slot.
    bool try_claim_worker_collect(std::uint64_t now_ms,
                                  std::uint64_t& worker_last_gen,
                                  std::uint64_t& claimed_gen) noexcept {
        if (!is_enabled()) return false;
        const std::uint64_t gen = generation_.load(std::memory_order_acquire);
        if (gen == 0u || worker_last_gen == gen || !pressure_latched_.load(std::memory_order_acquire))
            return false;
        if (now_ms < backoff_until_ms_.load_relaxed_proxy()) return false;

        std::uint64_t slot = next_slot_ms_.load(std::memory_order_relaxed);
        if (now_ms < slot) return false;
        if (!next_slot_ms_.compare_exchange_strong(slot, now_ms + kStaggerSpacingMs,
                                                   std::memory_order_acq_rel)) {
            return false;
        }
        // A session reset or a newer sample can revoke a wave while we claim the slot.
        if (!is_enabled() || reset_pending_.load(std::memory_order_acquire) ||
            sampling_busy_.load(std::memory_order_acquire) ||
            !pressure_latched_.load(std::memory_order_acquire) ||
            generation_.load(std::memory_order_acquire) != gen) return false;
        worker_last_gen = gen;
        claimed_gen = gen;
        last_collect_ms_.store(now_ms, std::memory_order_release);
        claims_.fetch_add(1u, std::memory_order_relaxed);
        return true;
    }

    void record_collect_result(std::uint64_t duration_us, std::uint64_t now_ms) noexcept {
        last_collect_ms_.store(now_ms, std::memory_order_release);
        runs_.fetch_add(1u, std::memory_order_relaxed);
        total_us_.fetch_add(duration_us, std::memory_order_relaxed);
        std::uint64_t prev = max_us_.load(std::memory_order_relaxed);
        while (duration_us > prev &&
               !max_us_.compare_exchange_weak(prev, duration_us, std::memory_order_relaxed)) {
        }
        if (duration_us > kMaxCollectUs) {
            trip_.store(static_cast<std::uint8_t>(TripReason::slow_call),
                        std::memory_order_release);
            enabled_.store(false, std::memory_order_release);
        }
    }

    ControllerSnapshot snapshot() const noexcept {
        ControllerSnapshot s{};
        s.enabled = enabled_.load(std::memory_order_acquire);
        s.pressure_latched = pressure_latched_.load(std::memory_order_relaxed);
        s.trip = static_cast<TripReason>(trip_.load(std::memory_order_acquire));
        s.fault_trips = fault_trips_.load(std::memory_order_relaxed);
        s.generation = generation_.load(std::memory_order_acquire);
        s.claims = claims_.load(std::memory_order_relaxed);
        s.runs = runs_.load(std::memory_order_relaxed);
        s.total_us = total_us_.load(std::memory_order_relaxed);
        s.max_us = max_us_.load(std::memory_order_relaxed);
        s.waves_armed = waves_armed_.load(std::memory_order_relaxed);
        s.last_fault_rate = last_fault_rate_.load(std::memory_order_relaxed);
        return s;
    }

private:
    struct RelaxedMs {
        std::atomic<std::uint64_t> v{0};
        RelaxedMs& operator=(std::uint64_t x) noexcept {
            v.store(x, std::memory_order_release);
            return *this;
        }
        operator std::uint64_t() const noexcept { return v.load(std::memory_order_acquire); }
        std::uint64_t load_relaxed_proxy() const noexcept {
            return v.load(std::memory_order_acquire);
        }
    };

    std::atomic<bool> enabled_{false};
    std::atomic<std::uint8_t> trip_{0};
    std::atomic<std::uint64_t> generation_{0};
    std::atomic<std::uint64_t> next_slot_ms_{0};
    std::atomic<std::uint64_t> last_collect_ms_{0};
    std::atomic<std::uint64_t> last_sample_ms_atomic_{0};
    std::atomic<std::uint64_t> claims_{0};
    std::atomic<std::uint64_t> runs_{0};
    std::atomic<std::uint64_t> total_us_{0};
    std::atomic<std::uint64_t> max_us_{0};
    std::atomic<std::uint64_t> waves_armed_{0};
    std::atomic<std::uint32_t> fault_trips_{0};
    std::atomic<std::uint64_t> last_fault_rate_{0};
    std::atomic<bool> sampling_busy_{false};
    std::atomic<bool> pressure_latched_{false};
    std::atomic<bool> reset_pending_{false};
    RelaxedMs backoff_until_ms_{};

    // Guarded by sampling_busy_ in runtime (single-writer).
    bool sample_inited_ = false;
    std::uint32_t sustained_pressure_ = 0;
    std::uint32_t sustained_fault_ = 0;
    std::uint64_t baseline_private_ = 0;
    std::uint64_t last_wave_private_ = 0;
    std::uint64_t last_wave_ms_ = 0;
    std::uint64_t last_sample_ms_ = 0;
    std::uint64_t last_faults_ = 0;
    std::uint64_t baseline_fps_ = 0;
    bool have_baseline_fps_ = false;
};

// Runtime API (0 new MinHooks; Wave 3 hooks on_worker_park() into multicore_boost 0x3e1f490).
bool prepare(unsigned char* image, bool enabled) noexcept;
bool active() noexcept;
void on_worker_park() noexcept;
void on_session_reset() noexcept;
void maybe_sample_pressure(std::uint64_t now_ms) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

#ifdef V3_PROFILE
struct OsStatsSnapshot {
    std::uint64_t reserved_cur = 0;
    std::uint64_t reserved_peak = 0;
    std::uint64_t committed_cur = 0;
    std::uint64_t committed_peak = 0;
    bool valid = false;
};

// Explicitly invoked read-only segment walk (NEVER run inside on_worker_park / main frame loop).
bool run_segment_walk(MiSegmentSummary& out, OsStatsSnapshot* os_out) noexcept;
#endif

} // namespace v3::mi_worker_collect
