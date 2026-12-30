#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace v3::frame_telemetry {

#ifdef V3_PROFILE

inline constexpr std::size_t kHistBuckets = 81u;
inline constexpr std::size_t kPreRingSize = 16u;
inline constexpr std::size_t kSelClearSlots = 16u;

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
inline constexpr std::uintptr_t kRvaLockWait = 0x36af840u;
inline constexpr std::uintptr_t kRvaMapVis = 0x28b88d0u;
inline constexpr std::uintptr_t kRvaCityGfx = 0x2944840u;
inline constexpr std::uintptr_t kRvaTexEnq = 0x3c88bf0u;
inline constexpr std::uintptr_t kRvaTexUp = 0x3c89120u;
inline constexpr std::uintptr_t kRvaMapMove = 0x28afb20u;

// Bucket layout (microseconds -> index 0..80):
//   0..49 : [0, 50 ms)    step 1 ms
//  50..69 : [50, 150 ms)  step 5 ms
//  70..79 : [150, 650 ms) step 50 ms
//      80 : >= 650 ms
inline std::size_t bucket_index(std::uint64_t us) noexcept {
    if (us < 50000ULL) return static_cast<std::size_t>(us / 1000ULL);
    if (us < 150000ULL) return 50u + static_cast<std::size_t>((us - 50000ULL) / 5000ULL);
    if (us < 650000ULL) return 70u + static_cast<std::size_t>((us - 150000ULL) / 50000ULL);
    return 80u;
}

inline std::uint64_t bucket_midpoint_us(std::size_t idx) noexcept {
    if (idx < 50u) return idx * 1000ULL + 500ULL;
    if (idx < 70u) return 50000ULL + (idx - 50u) * 5000ULL + 2500ULL;
    if (idx < 80u) return 150000ULL + (idx - 70u) * 50000ULL + 25000ULL;
    return 750000ULL;
}

inline std::uint64_t bucket_upper_us(std::size_t idx) noexcept {
    if (idx < 50u) return (idx + 1u) * 1000ULL;
    if (idx < 70u) return 50000ULL + (idx - 49u) * 5000ULL;
    if (idx < 80u) return 150000ULL + (idx - 69u) * 50000ULL;
    return 1000000ULL;
}

struct HistSummary {
    std::uint64_t count = 0;
    std::uint64_t sum_us = 0;
    std::uint64_t max_us = 0;
    std::uint64_t p50_us = 0;
    std::uint64_t p95_us = 0;
    std::uint64_t p99_us = 0;
    double avg_ms = 0.0;
    double low1_fps = 0.0;
    double low01_fps = 0.0;
    std::uint64_t gt33 = 0;
    std::uint64_t gt50 = 0;
    std::uint64_t gt100 = 0;
};

struct Histogram {
    std::array<std::atomic<std::uint64_t>, kHistBuckets> bins{};
    std::atomic<std::uint64_t> count{0};
    std::atomic<std::uint64_t> sum_us{0};
    std::atomic<std::uint64_t> max_us{0};
    std::atomic<std::uint64_t> gt33{0};
    std::atomic<std::uint64_t> gt50{0};
    std::atomic<std::uint64_t> gt100{0};

    void record(std::uint64_t us) noexcept {
        bins[bucket_index(us)].fetch_add(1u, std::memory_order_relaxed);
        count.fetch_add(1u, std::memory_order_relaxed);
        sum_us.fetch_add(us, std::memory_order_relaxed);
        std::uint64_t cur = max_us.load(std::memory_order_relaxed);
        while (us > cur && !max_us.compare_exchange_weak(
                               cur, us, std::memory_order_relaxed, std::memory_order_relaxed)) {
        }
        if (us > 33000ULL) gt33.fetch_add(1u, std::memory_order_relaxed);
        if (us > 50000ULL) gt50.fetch_add(1u, std::memory_order_relaxed);
        if (us > 100000ULL) gt100.fetch_add(1u, std::memory_order_relaxed);
    }

    void reset() noexcept {
        for (auto& b : bins) b.store(0u, std::memory_order_relaxed);
        count.store(0u, std::memory_order_relaxed);
        sum_us.store(0u, std::memory_order_relaxed);
        max_us.store(0u, std::memory_order_relaxed);
        gt33.store(0u, std::memory_order_relaxed);
        gt50.store(0u, std::memory_order_relaxed);
        gt100.store(0u, std::memory_order_relaxed);
    }

    HistSummary summarize() const noexcept {
        HistSummary s{};
        std::array<std::uint64_t, kHistBuckets> snap{};
        std::uint64_t total = 0u;
        for (std::size_t i = 0u; i < kHistBuckets; ++i) {
            snap[i] = bins[i].load(std::memory_order_relaxed);
            total += snap[i];
        }
        s.count = total;
        s.sum_us = sum_us.load(std::memory_order_relaxed);
        s.max_us = max_us.load(std::memory_order_relaxed);
        s.gt33 = gt33.load(std::memory_order_relaxed);
        s.gt50 = gt50.load(std::memory_order_relaxed);
        s.gt100 = gt100.load(std::memory_order_relaxed);
        if (total == 0u) return s;

        s.avg_ms = static_cast<double>(s.sum_us) / (static_cast<double>(total) * 1000.0);

        auto pct = [&](std::uint64_t num, std::uint64_t den) noexcept -> std::uint64_t {
            const std::uint64_t target = (total * num + den - 1u) / den;
            std::uint64_t acc = 0u;
            for (std::size_t i = 0u; i < kHistBuckets; ++i) {
                acc += snap[i];
                if (acc >= target) {
                    const std::uint64_t hi = bucket_upper_us(i);
                    return (i + 1u == kHistBuckets || hi > s.max_us) ? s.max_us : hi;
                }
            }
            return s.max_us;
        };
        s.p50_us = pct(50u, 100u);
        s.p95_us = pct(95u, 100u);
        s.p99_us = pct(99u, 100u);

        auto tail_low_fps = [&](std::uint64_t worst_count) noexcept -> double {
            if (worst_count == 0u) worst_count = 1u;
            std::uint64_t rem = worst_count;
            double weighted_us = 0.0;
            for (std::size_t idx = kHistBuckets; idx-- > 0u && rem > 0u;) {
                if (snap[idx] == 0u) continue;
                const std::uint64_t take = std::min(rem, snap[idx]);
                const double rep = (idx + 1u == kHistBuckets)
                    ? static_cast<double>(s.max_us)
                    : static_cast<double>(std::min<std::uint64_t>(bucket_midpoint_us(idx), s.max_us));
                weighted_us += static_cast<double>(take) * rep;
                rem -= take;
            }
            const double avg_us = weighted_us / static_cast<double>(worst_count);
            return avg_us > 0.0 ? (1000000.0 / avg_us) : 0.0;
        };
        s.low1_fps = tail_low_fps((total + 99u) / 100u);
        s.low01_fps = tail_low_fps((total + 999u) / 1000u);
        return s;
    }
};

struct FrameSnap {
    std::uint32_t dt_us = 0;
    std::uint32_t gfx_us = 0;
    std::uint32_t lock_us = 0;
    std::uint32_t map430_us = 0;
    std::uint32_t map_vis_us = 0;
    std::uint32_t naval_us = 0;
    std::uint32_t city_gfx_us = 0;
    std::uint32_t tex_enq_us = 0;
    std::uint32_t tex_up_us = 0;
    std::uint32_t tex_up_cnt = 0;
    std::uint32_t map_move_us = 0;
};

struct CrossingStats {
    std::uint64_t crossings = 0;
    std::uint32_t peak_dt_us = 0;
    std::uint32_t peak_map430_us = 0;
    std::uint32_t peak_map_vis_us = 0;
    std::uint32_t peak_naval_us = 0;
    std::uint32_t peak_city_gfx_us = 0;
    std::uint32_t peak_tex_enq_us = 0;
    std::uint32_t peak_tex_up_us = 0;
    std::uint32_t peak_tex_up_cnt = 0;
    std::uint32_t peak_map_move_us = 0;
};

inline void merge_peak(CrossingStats& cs, const FrameSnap& f) noexcept {
    if (f.dt_us > cs.peak_dt_us) cs.peak_dt_us = f.dt_us;
    if (f.map430_us > cs.peak_map430_us) cs.peak_map430_us = f.map430_us;
    if (f.map_vis_us > cs.peak_map_vis_us) cs.peak_map_vis_us = f.map_vis_us;
    if (f.naval_us > cs.peak_naval_us) cs.peak_naval_us = f.naval_us;
    if (f.city_gfx_us > cs.peak_city_gfx_us) cs.peak_city_gfx_us = f.city_gfx_us;
    if (f.tex_enq_us > cs.peak_tex_enq_us) cs.peak_tex_enq_us = f.tex_enq_us;
    if (f.tex_up_us > cs.peak_tex_up_us) cs.peak_tex_up_us = f.tex_up_us;
    if (f.tex_up_cnt > cs.peak_tex_up_cnt) cs.peak_tex_up_cnt = f.tex_up_cnt;
    if (f.map_move_us > cs.peak_map_move_us) cs.peak_map_move_us = f.map_move_us;
}

inline constexpr unsigned kCrossIn300 = 1u << 0;
inline constexpr unsigned kCrossOut300 = 1u << 1;
inline constexpr unsigned kCrossIn600 = 1u << 2;
inline constexpr unsigned kCrossOut600 = 1u << 3;

// Pure testable zoom-threshold detector returning a 4-bit mask:
// bit0=in_300, bit1=out_300, bit2=in_600, bit3=out_600.
inline unsigned detect_threshold_crossing(bool has_prev, float prev_h, float cur_h,
                                          float cut300, float cut600) noexcept {
    if (!has_prev) return 0u;
    unsigned mask = 0u;
    if (cut300 > 0.0f) {
        if (prev_h >= cut300 && cur_h < cut300) mask |= kCrossIn300;
        if (prev_h < cut300 && cur_h >= cut300) mask |= kCrossOut300;
    }
    if (cut600 > 0.0f) {
        if (prev_h > cut600 && cur_h <= cut600) mask |= kCrossIn600;
        if (prev_h <= cut600 && cur_h > cut600) mask |= kCrossOut600;
    }
    return mask;
}

struct SelClearTable {
    struct Slot {
        std::uintptr_t rva = 0;
        std::uint64_t count = 0;
    };
    std::atomic_flag lock = ATOMIC_FLAG_INIT;
    std::array<Slot, kSelClearSlots> slots{};
    std::atomic<std::uint64_t> other{0};

    void record(std::uintptr_t rva) noexcept {
        if (lock.test_and_set(std::memory_order_acquire)) {
            other.fetch_add(1u, std::memory_order_relaxed);
            return;
        }
        bool placed = false;
        for (Slot& s : slots) {
            if (s.rva == rva) {
                ++s.count;
                placed = true;
                break;
            }
            if (s.rva == 0u) {
                s.rva = rva;
                s.count = 1u;
                placed = true;
                break;
            }
        }
        lock.clear(std::memory_order_release);
        if (!placed) other.fetch_add(1u, std::memory_order_relaxed);
    }

    std::size_t top_sorted(std::array<Slot, kSelClearSlots>& out, std::uint64_t& out_other) noexcept {
        out_other = other.load(std::memory_order_relaxed);
        out = {};
        if (lock.test_and_set(std::memory_order_acquire)) return 0u;
        std::size_t n = 0u;
        for (const Slot& s : slots) {
            if (s.rva != 0u && s.count > 0u) out[n++] = s;
        }
        lock.clear(std::memory_order_release);
        std::sort(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n),
                  [](const Slot& a, const Slot& b) noexcept {
                      if (a.count != b.count) return a.count > b.count;
                      return a.rva < b.rva;
                  });
        return n;
    }
};

// Runtime API (only compiled when V3_PROFILE is defined).
bool trace_requested() noexcept;
bool prepare(unsigned char* base, std::uint64_t mode) noexcept;
bool enabled() noexcept;
long long qpc_now() noexcept;
void on_graphics_enter(long long t0_qpc) noexcept;
void on_graphics_exit(long long t1_qpc, long long hz) noexcept;
void on_command(unsigned id, int nested, long long t0_qpc) noexcept;
void on_cam_height(float cam_h, float cut300, float cut600) noexcept;
void on_map430_done(long long dt_qpc, long long hz) noexcept;
void on_naval_side_done(long long dt_qpc, long long hz) noexcept;
void on_sel_clear_rva(std::uintptr_t rva) noexcept;
std::size_t format_summary(char* buf, std::size_t cap,
                           unsigned long long mc_hits,
                           unsigned long long mc_misses,
                           unsigned long long mc_inv) noexcept;

#endif  // V3_PROFILE

}  // namespace v3::frame_telemetry
