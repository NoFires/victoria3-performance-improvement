#include "frame_telemetry.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

int main() {
#ifdef V3_PROFILE
    using namespace v3::frame_telemetry;

    // 1. Histogram buckets, percentiles, gt33/gt50/gt100, and 1% / 0.1% Low FPS.
    assert(bucket_index(0) == 0u);
    assert(bucket_index(999) == 0u);
    assert(bucket_index(1000) == 1u);
    assert(bucket_index(49999) == 49u);
    assert(bucket_index(50000) == 50u);
    assert(bucket_index(149999) == 69u);
    assert(bucket_index(150000) == 70u);
    assert(bucket_index(649999) == 79u);
    assert(bucket_index(650000) == 80u);
    assert(bucket_index(5000000) == 80u);

    Histogram h{};
    for (int i = 0; i < 990; ++i) h.record(16500ULL);  // 16.5 ms (~60 FPS)
    for (int i = 0; i < 9; ++i) h.record(52000ULL);     // 52 ms (>33, >50)
    h.record(120000ULL);                                // 120 ms (>33, >50, >100)
    const HistSummary s = h.summarize();
    assert(s.count == 1000u);
    assert(s.max_us == 120000ULL);
    assert(s.gt33 == 10u && s.gt50 == 10u && s.gt100 == 1u);
    assert(s.p50_us == 17000ULL);
    assert(s.p95_us == 17000ULL);
    assert(s.p99_us == 17000ULL);
    assert(s.low1_fps > 14.0 && s.low1_fps < 20.0);
    assert(s.low01_fps > 7.5 && s.low01_fps < 9.0);

    // 2. Camera height crossing detector (300 and 600, both directions + multi-threshold jump).
    assert(detect_threshold_crossing(false, 400.0f, 200.0f, 300.0f, 600.0f) == 0u);
    assert(detect_threshold_crossing(true, 310.0f, 290.0f, 300.0f, 600.0f) == kCrossIn300);
    assert(detect_threshold_crossing(true, 290.0f, 310.0f, 300.0f, 600.0f) == kCrossOut300);
    assert(detect_threshold_crossing(true, 610.0f, 590.0f, 300.0f, 600.0f) == kCrossIn600);
    assert(detect_threshold_crossing(true, 590.0f, 610.0f, 300.0f, 600.0f) == kCrossOut600);
    assert(detect_threshold_crossing(true, 700.0f, 200.0f, 300.0f, 600.0f) == (kCrossIn300 | kCrossIn600));
    assert(detect_threshold_crossing(true, 200.0f, 700.0f, 300.0f, 600.0f) == (kCrossOut300 | kCrossOut600));
    assert(detect_threshold_crossing(true, 450.0f, 400.0f, 300.0f, 600.0f) == 0u);

    // 3. SelClear top-RVA table sorting and overflow bucket.
    SelClearTable st{};
    for (int i = 0; i < 5; ++i) st.record(0x100u);
    for (int i = 0; i < 12; ++i) st.record(0x200u);
    for (int i = 0; i < 16; ++i) st.record(0x1000u + static_cast<std::uintptr_t>(i));
    std::array<SelClearTable::Slot, kSelClearSlots> top{};
    std::uint64_t other = 0u;
    const std::size_t n = st.top_sorted(top, other);
    assert(n == kSelClearSlots && other == 2u);
    assert(top[0].rva == 0x200u && top[0].count == 12u);
    assert(top[1].rva == 0x100u && top[1].count == 5u);

    // 4. map_move RVA constant and crossing peak tracking.
    assert(kRvaMapMove == 0x28afb20u);
    CrossingStats cs{};
    FrameSnap f1{};
    f1.map_move_us = 4200u;
    merge_peak(cs, f1);
    FrameSnap f2{};
    f2.map_move_us = 1800u;
    merge_peak(cs, f2);
    assert(cs.peak_map_move_us == 4200u);

    std::puts("frame_telemetry_test: histogram, low1/0.1 fps, crossings, sel_clear top-RVA, map_move OK");
#else
    std::puts("frame_telemetry_test: Release stub OK (zero code)");
#endif
    return 0;
}
