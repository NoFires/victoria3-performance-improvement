#ifdef NDEBUG
#undef NDEBUG
#endif
#include "mi_worker_collect.hpp"
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

namespace mwc = v3::mi_worker_collect;

namespace {

void wr64(unsigned char* p, std::uint64_t v) noexcept { std::memcpy(p, &v, sizeof(v)); }
void wr32(unsigned char* p, std::uint32_t v) noexcept { std::memcpy(p, &v, sizeof(v)); }
void wri32(unsigned char* p, std::int32_t v) noexcept { std::memcpy(p, &v, sizeof(v)); }

void set_bit(unsigned char* mask64, std::uint32_t bit) noexcept {
    mask64[bit >> 3] |= static_cast<unsigned char>(1u << (bit & 7u));
}

void test_env_and_popcount() {
    assert(mwc::parse_enabled_env(nullptr));
    assert(mwc::parse_enabled_env(""));
    assert(mwc::parse_enabled_env("auto"));
    assert(mwc::parse_enabled_env("AUTO"));
    assert(mwc::parse_enabled_env("1"));
    assert(mwc::parse_enabled_env("on"));
    assert(mwc::parse_enabled_env("TRUE"));
    assert(!mwc::parse_enabled_env("0"));
    assert(!mwc::parse_enabled_env("off"));
    assert(!mwc::parse_enabled_env("False"));

    assert(mwc::popcount64(0ULL) == 0u);
    assert(mwc::popcount64(~0ULL) == 64u);
    assert(mwc::popcount64(0x0123456789abcdefULL) == 32u);
    assert(mwc::popcount64(1ULL << 63) == 1u);
}

void test_options_guard() {
    std::vector<unsigned char> table(26u * 32u, 0);
    constexpr std::uintptr_t kBase = 0x140000000ULL;
    auto write_opt = [&](int idx, int val, int init, std::uintptr_t name_rva) {
        unsigned char* e = table.data() + static_cast<std::size_t>(idx) * 32u;
        wri32(e + 0, val);
        wri32(e + 4, init);
        wri32(e + 8, idx);
        wr64(e + 16, static_cast<std::uint64_t>(kBase + name_rva));
    };

    write_opt(mwc::kOptDecommitDelay, 10, 2, mwc::kRvaNameDecommitDelay);
    write_opt(mwc::kOptSegmentDecommitDelay, 100, 2, mwc::kRvaNameSegmentDecommitDelay);
    write_opt(mwc::kOptDecommitExtendDelay, 1, 0, mwc::kRvaNameDecommitExtendDelay); // lazy init=0 ok
    assert(mwc::options_allow_worker_collect(table.data(), kBase));

    // Reject (10, 0) zero segment delay (known 4.14x soft-fault thrash).
    write_opt(mwc::kOptSegmentDecommitDelay, 0, 2, mwc::kRvaNameSegmentDecommitDelay);
    assert(!mwc::options_allow_worker_collect(table.data(), kBase));

    // Reject (0, 100) zero page delay.
    write_opt(mwc::kOptSegmentDecommitDelay, 100, 2, mwc::kRvaNameSegmentDecommitDelay);
    write_opt(mwc::kOptDecommitDelay, 0, 2, mwc::kRvaNameDecommitDelay);
    assert(!mwc::options_allow_worker_collect(table.data(), kBase));

    // Reject uninitialized entry or mismatched name pointer.
    write_opt(mwc::kOptDecommitDelay, 10, 0, mwc::kRvaNameDecommitDelay);
    assert(!mwc::options_allow_worker_collect(table.data(), kBase));
    write_opt(mwc::kOptDecommitDelay, 10, 2, mwc::kRvaNameDecommitDelay + 1u);
    assert(!mwc::options_allow_worker_collect(table.data(), kBase));
}

void build_normal_segment(std::vector<unsigned char>& hdr,
                          std::uint64_t va,
                          std::uint64_t key,
                          std::uint64_t tid) {
    hdr.assign(mwc::kHeaderBytes, 0);
    wr64(hdr.data() + mwc::kOffCookie, va ^ key);
    wr64(hdr.data() + mwc::kOffSegSlices, mwc::kSlicesPerSegment);
    wr64(hdr.data() + mwc::kOffInfoSlices, 1u);
    wr64(hdr.data() + mwc::kOffSliceEntries, mwc::kSlicesPerSegment);
    wr32(hdr.data() + mwc::kOffKind, 0u);
    wr64(hdr.data() + mwc::kOffThreadId, tid);

    unsigned char* cm = hdr.data() + mwc::kOffCommitMask;
    unsigned char* dm = hdr.data() + mwc::kOffDecommitMask;
    // Slice 0: meta (committed).
    set_bit(cm, 0);
    // Slice 1: active page (bsize=64, used=10 => 640 B used, rest slack, xthread_free non-empty).
    set_bit(cm, 1);
    // Slice 2: empty page (bsize=128, used=0 => 64 KiB empty).
    set_bit(cm, 2);
    // Slices 3..4: free committed span (slice 4 marked pending decommit).
    set_bit(cm, 3);
    set_bit(cm, 4);
    set_bit(dm, 4);

    auto slice_ptr = [&](std::uint32_t i) -> unsigned char* {
        return hdr.data() + mwc::kOffSlices + static_cast<std::size_t>(i) * mwc::kSliceStride;
    };
    wr32(slice_ptr(0) + mwc::kPageSliceCountOff, 1u);
    wr32(slice_ptr(1) + mwc::kPageSliceCountOff, 1u);
    wr32(slice_ptr(1) + mwc::kPageUsedOff, 10u);
    wr32(slice_ptr(1) + mwc::kPageBlockSizeOff, 64u);
    wr64(slice_ptr(1) + mwc::kPageXThreadFreeOff, 0x12340000ULL);
    wr32(slice_ptr(2) + mwc::kPageSliceCountOff, 1u);
    wr32(slice_ptr(2) + mwc::kPageUsedOff, 0u);
    wr32(slice_ptr(2) + mwc::kPageBlockSizeOff, 128u);
    wr32(slice_ptr(3) + mwc::kPageSliceCountOff, mwc::kSlicesPerSegment - 3u);
    wr32(slice_ptr(3) + mwc::kPageBlockSizeOff, 0u);
}

void test_segment_parser() {
    constexpr std::uint64_t kKey = 0xfeedfacecafebeefULL;
    constexpr std::uint64_t kSegVa = 0x200000000ULL; // 32 MiB aligned
    std::vector<unsigned char> hdr;
    build_normal_segment(hdr, kSegVa, kKey, 0x1111ULL);

    mwc::MiSegmentSummary sum{};
    assert(mwc::parse_segment_header(sum, hdr.data(), hdr.size(), kSegVa, kKey, 5u * mwc::kSliceSize) == 0);
    assert(sum.segs == 1u && sum.bad == 0u && sum.mismatch == 0u);
    assert(sum.meta == mwc::kSliceSize);
    assert(sum.used == 640u);
    assert(sum.slack == mwc::kSliceSize - 640u);
    assert(sum.empty == mwc::kSliceSize);
    assert(sum.free_committed == 2u * mwc::kSliceSize);
    assert(sum.pending == mwc::kSliceSize);
    assert(sum.reclaimable() == 3u * mwc::kSliceSize);
    assert(sum.pages == 2u && sum.pages_empty == 1u && sum.pages_xthread_pending == 1u);
    assert(sum.abandoned_segs == 0u);
    assert(sum.thread_count == 1u && sum.threads[0].tid == 0x1111ULL);
    assert(sum.threads[0].reclaimable == 3u * mwc::kSliceSize);
    assert(sum.threads[0].xthread_pages == 1u);

    // Abandoned segment (tid == 0).
    build_normal_segment(hdr, kSegVa, kKey, 0u);
    assert(mwc::parse_segment_header(sum, hdr.data(), hdr.size(), kSegVa, kKey, 5u * mwc::kSliceSize) == 0);
    assert(sum.abandoned_segs == 1u && sum.abandoned_committed == 5u * mwc::kSliceSize);

    // Huge segment (kind == 1).
    hdr.assign(mwc::kHeaderBytes, 0);
    wr64(hdr.data() + mwc::kOffCookie, kSegVa ^ kKey);
    wr64(hdr.data() + mwc::kOffSegSlices, 600u);
    wr64(hdr.data() + mwc::kOffInfoSlices, 1u);
    wr64(hdr.data() + mwc::kOffSliceEntries, mwc::kSlicesPerSegment);
    wr32(hdr.data() + mwc::kOffKind, 1u);
    assert(mwc::parse_segment_header(sum, hdr.data(), hdr.size(), kSegVa, kKey, 38ULL << 20) == 1);
    assert(sum.huge == 1u && sum.huge_committed == (38ULL << 20));

    // Reject bad cookie, unaligned va, zero slice count, used overflow (leave totals intact).
    const std::uint64_t prev_used = sum.used;
    const std::uint64_t prev_empty = sum.empty;
    build_normal_segment(hdr, kSegVa, kKey ^ 1u, 0x2222ULL);
    assert(mwc::parse_segment_header(sum, hdr.data(), hdr.size(), kSegVa, kKey, 64u) == -1);
    build_normal_segment(hdr, kSegVa, kKey, 0x2222ULL);
    assert(mwc::parse_segment_header(sum, hdr.data(), hdr.size(), kSegVa + 0x10000ULL, kKey, 64u) == -1);
    wr32(hdr.data() + mwc::kOffSlices + mwc::kPageSliceCountOff, 0u);
    assert(mwc::parse_segment_header(sum, hdr.data(), hdr.size(), kSegVa, kKey, 64u) == -1);
    build_normal_segment(hdr, kSegVa, kKey, 0x2222ULL);
    wr32(hdr.data() + mwc::kOffSlices + mwc::kSliceStride + mwc::kPageUsedOff, 2000u);
    assert(mwc::parse_segment_header(sum, hdr.data(), hdr.size(), kSegVa, kKey, 64u) == -1);
    assert(sum.used == prev_used && sum.empty == prev_empty && sum.bad == 4u);
}

void test_pressure_hysteresis_and_growth() {
    mwc::WorkerCollectController c{};
    c.reset(true);

    const std::uint64_t GiB = 1ULL << 30;
    const std::uint64_t MiB = 1ULL << 20;

    // Baseline sample (healthy).
    assert(!c.on_sample({1000, 10 * GiB, 12 * GiB, 4000 * MiB, 1000}));
    assert(!c.on_sample({6000, 10 * GiB, 12 * GiB, 4100 * MiB, 2000}));
    assert(c.snapshot().generation == 0u);
    // A delayed worker may arrive with a timestamp older than the winning sample.
    assert(!c.try_begin_sample(5999));
    assert(!c.try_begin_sample(10999));

    // Single transient commit dip must NOT arm.
    assert(c.try_begin_sample(11000));
    assert(!c.on_sample({11000, 2800 * MiB, 12 * GiB, 4100 * MiB, 3000}));
    c.finish_sample();
    assert(!c.try_begin_sample(11000));
    assert(c.snapshot().generation == 0u);
    // Recovers immediately -> resets sustained counter.
    assert(!c.on_sample({16000, 6 * GiB, 12 * GiB, 4100 * MiB, 4000}));
    assert(c.snapshot().generation == 0u);

    // Sustained commit pressure (2 consecutive samples) arms wave 1.
    assert(!c.on_sample({21000, 2900 * MiB, 12 * GiB, 4100 * MiB, 5000}));
    assert(c.on_sample({26000, 2800 * MiB, 12 * GiB, 4100 * MiB, 6000}));
    assert(c.snapshot().generation == 1u && c.snapshot().pressure_latched);

    // Inside 1 GiB hysteresis band (3.5 GiB) -> remains latched.
    assert(!c.on_sample({31000, 3584 * MiB, 12 * GiB, 4100 * MiB, 7000}));
    assert(c.snapshot().pressure_latched);

    // Releases only at >= 4.0 GiB (and phys >= 2.5 GiB).
    assert(!c.on_sample({36000, 4 * GiB, 12 * GiB, 4100 * MiB, 8000}));
    assert(!c.snapshot().pressure_latched);
    std::uint64_t fresh = 0, claimed = 0;
    assert(!c.try_claim_worker_collect(36000, fresh, claimed));

    // Growth +512 MiB above last_wave_private_ (4100 MiB) triggers only after 120 s cooldown;
    // steady 4620 MiB afterwards must NOT spam.
    assert(!c.on_sample({41000, 10 * GiB, 12 * GiB, 4620 * MiB, 9000}));
    assert(!c.on_sample({46000, 10 * GiB, 12 * GiB, 4620 * MiB, 10000}));
    assert(!c.on_sample({140000, 10 * GiB, 12 * GiB, 4620 * MiB, 10500}));
    assert(c.snapshot().generation == 1u); // cooldown active (< 26000 + 120000)
    assert(c.on_sample({150000, 10 * GiB, 12 * GiB, 4620 * MiB, 11000}));
    assert(c.snapshot().generation == 2u);
    // Steady at 4620 MiB after wave 2 -> growth anchor moved to 4620 MiB, so NO wave 3.
    assert(!c.on_sample({285000, 10 * GiB, 12 * GiB, 4620 * MiB, 13000}));
    assert(!c.on_sample({290000, 10 * GiB, 12 * GiB, 4620 * MiB, 14000}));
    assert(c.snapshot().generation == 2u);

    // Sustained phys pressure <= 1.5 GiB arms wave 3, hysteresis holds at 2.0 GiB.
    assert(!c.on_sample({295000, 10 * GiB, 1500 * MiB, 4100 * MiB, 15000}));
    assert(c.on_sample({300000, 10 * GiB, 1400 * MiB, 4100 * MiB, 16000}));
    assert(c.snapshot().generation == 3u && c.snapshot().pressure_latched);
    assert(!c.on_sample({305000, 10 * GiB, 2048 * MiB, 4100 * MiB, 17000}));
    assert(c.snapshot().pressure_latched);
    assert(!c.on_sample({310000, 10 * GiB, 2560 * MiB, 4100 * MiB, 18000}));
    assert(!c.snapshot().pressure_latched);
}

void test_stagger_single_token_and_race() {
    mwc::WorkerCollectController c{};
    c.reset(true);
    const std::uint64_t GiB = 1ULL << 30;
    c.on_sample({1000, 2 * GiB, 8 * GiB, 4 * GiB, 0});
    c.on_sample({6000, 2 * GiB, 8 * GiB, 4 * GiB, 0});
    assert(c.on_sample({11000, 2 * GiB, 8 * GiB, 4 * GiB, 0}));

    // 8 workers arrive simultaneously -> strictly 1 claims; losers remain eligible.
    std::uint64_t wgen[8]{};
    int winners = 0;
    std::uint64_t claimed = 0;
    for (int i = 0; i < 8; ++i) {
        if (c.try_claim_worker_collect(11000, wgen[i], claimed)) ++winners;
    }
    assert(winners == 1);

    // At +200 ms (< 350 ms stagger) nobody else claims.
    winners = 0;
    for (int i = 0; i < 8; ++i) {
        if (c.try_claim_worker_collect(11200, wgen[i], claimed)) ++winners;
    }
    assert(winners == 0);

    // Step 350 ms slots until all 8 workers collect exactly once.
    std::uint64_t t = 11350;
    for (int step = 0; step < 7; ++step, t += mwc::kStaggerSpacingMs) {
        winners = 0;
        for (int i = 0; i < 8; ++i) {
            if (c.try_claim_worker_collect(t, wgen[i], claimed)) ++winners;
        }
        assert(winners == 1);
    }
    assert(c.snapshot().claims == 8u);

    // Healthy session reset must NOT unconditionally arm a wave.
    const std::uint64_t gen_before_reset = c.snapshot().generation;
    c.on_session_reset();
    std::uint64_t fresh = 0;
    assert(!c.try_claim_worker_collect(134000, fresh, claimed));
    assert(!c.on_sample({135000, 10 * GiB, 12 * GiB, 4 * GiB, 0}));
    assert(!c.on_sample({140000, 10 * GiB, 12 * GiB, 4 * GiB, 0}));
    assert(!c.try_claim_worker_collect(140000, fresh, claimed));
    assert(fresh == 0u && c.snapshot().claims == 8u);
    assert(c.snapshot().generation == gen_before_reset);

    // Real 8-thread race for wave 2 armed by sustained pressure after cooldown:
    // exactly 1 winner inside a single stagger slot.
    assert(!c.on_sample({145000, 2 * GiB, 8 * GiB, 4 * GiB, 0}));
    assert(c.on_sample({150000, 2 * GiB, 8 * GiB, 4 * GiB, 0}));
    assert(c.snapshot().generation == gen_before_reset + 1u);
    std::atomic<int> race_winners{0};
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&]() {
            std::uint64_t lg = 0;
            std::uint64_t cg = 0;
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {
            }
            if (c.try_claim_worker_collect(150000, lg, cg)) {
                race_winners.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    while (ready.load(std::memory_order_acquire) < 8) {
    }
    go.store(true, std::memory_order_release);
    for (auto& th : threads) th.join();
    assert(race_winners.load() == 1);
}

void test_dual_circuit_breakers() {
    const std::uint64_t GiB = 1ULL << 30;

    // 1. Slow-call breaker (> 25 ms).
    {
        mwc::WorkerCollectController c{};
        c.reset(true);
        c.record_collect_result(mwc::kMaxCollectUs - 1u, 1000);
        assert(c.is_enabled());
        c.record_collect_result(mwc::kMaxCollectUs + 1u, 2000);
        assert(!c.is_enabled());
        assert(c.snapshot().trip == mwc::TripReason::slow_call);
        // Session reset must NOT override a permanent trip.
        c.on_session_reset();
        assert(!c.is_enabled());
    }

    // 2. Fault-rate breaker: 1st trip backs off 5 min, 2nd trip disables permanently.
    {
        mwc::WorkerCollectController c{};
        c.reset(true);
        // Calm baseline ~200 faults/s (also verifies zero div-by-zero when baseline == 0).
        c.on_sample({1000, 10 * GiB, 12 * GiB, 4 * GiB, 0});
        c.on_sample({6000, 10 * GiB, 12 * GiB, 4 * GiB, 0});
        // Spike far away from any collect must NOT trip.
        c.on_sample({11000, 10 * GiB, 12 * GiB, 4 * GiB, 100000});
        assert(c.is_enabled() && c.snapshot().fault_trips == 0u);

        // Arm wave and claim at t=21000.
        c.on_sample({16000, 2 * GiB, 12 * GiB, 4 * GiB, 100000});
        assert(c.on_sample({21000, 2 * GiB, 12 * GiB, 4 * GiB, 100000}));
        std::uint64_t lg = 0;
        std::uint64_t cg = 0;
        assert(c.try_claim_worker_collect(21000, lg, cg));

        // 2 consecutive samples at 12,000 faults/s inside 10s window -> 1st trip (backoff).
        c.on_sample({26000, 2 * GiB, 12 * GiB, 4 * GiB, 160000});
        assert(c.snapshot().fault_trips == 0u);
        c.on_sample({31000, 2 * GiB, 12 * GiB, 4 * GiB, 220000});
        assert(c.is_enabled() && c.snapshot().fault_trips == 1u);

        // Blocked during backoff; session reset does NOT clear backoff or arm a wave.
        c.on_session_reset();
        assert(!c.try_claim_worker_collect(40000, lg, cg));
        assert(!c.on_sample({40000, 2 * GiB, 12 * GiB, 4 * GiB, 220000}));
        assert(!c.on_sample({45000, 2 * GiB, 12 * GiB, 4 * GiB, 220000}));
        assert(!c.on_sample({50000, 2 * GiB, 12 * GiB, 4 * GiB, 220000}));
        assert(c.snapshot().generation == 1u);

        // After 5-min backoff (>= 331000), sustained pressure arms wave 2; extreme spike trips.
        assert(!c.on_sample({335000, 2 * GiB, 12 * GiB, 4 * GiB, 220000}));
        assert(c.on_sample({340000, 2 * GiB, 12 * GiB, 4 * GiB, 220000}));
        std::uint64_t lg2 = 0;
        assert(c.try_claim_worker_collect(340000, lg2, cg));
        c.on_sample({345000, 2 * GiB, 12 * GiB, 4 * GiB, 370000}); // 30,000 faults/s
        assert(!c.is_enabled());
        assert(c.snapshot().trip == mwc::TripReason::fault_storm);
        assert(c.snapshot().fault_trips == 2u);

        // reset(true) must clear last_sample_ms_atomic_ and backoff_until_ms_.
        c.reset(true);
        assert(c.is_enabled() && c.try_begin_sample(1000));
        c.finish_sample();
        assert(!c.on_sample({1000, 2 * GiB, 12 * GiB, 4 * GiB, 0}));
        assert(!c.on_sample({6000, 2 * GiB, 12 * GiB, 4 * GiB, 0}));
        assert(c.on_sample({11000, 2 * GiB, 12 * GiB, 4 * GiB, 0}));
        std::uint64_t lg3 = 0;
        assert(c.try_claim_worker_collect(11000, lg3, cg));
    }
}

void test_summary_and_optional_pe(const char* exe_path) {
    char buf[512]{};
    const std::size_t n = mwc::summary(buf, sizeof(buf));
    assert(n > 0 && buf[n - 1] == '\n' && std::strstr(buf, "[mi_worker_collect]") != nullptr);
    char tiny[16]{};
    assert(mwc::summary(tiny, sizeof(tiny)) == 0u && tiny[0] == '\0');

    if (!exe_path) return;
    std::ifstream ifs(exe_path, std::ios::binary | std::ios::ate);
    assert(ifs.is_open());
    const std::streamsize sz = ifs.tellg();
    assert(sz > 0);
    std::vector<unsigned char> raw(static_cast<std::size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(raw.data()), sz);

    // Minimal PE section map to verify real 1.15.3 RVAs + 24B signatures read-only.
    const std::uint32_t pe_off = mwc::rd32(raw.data() + 0x3c);
    const std::uint16_t nsec = static_cast<std::uint16_t>(raw[pe_off + 6] | (raw[pe_off + 7] << 8));
    const std::uint16_t opt_sz = static_cast<std::uint16_t>(raw[pe_off + 20] | (raw[pe_off + 21] << 8));
    const std::size_t sh_off = static_cast<std::size_t>(pe_off) + 24u + opt_sz;
    auto rva_to_off = [&](std::uintptr_t rva) -> std::size_t {
        for (std::uint16_t i = 0; i < nsec; ++i) {
            const unsigned char* s = raw.data() + sh_off + static_cast<std::size_t>(i) * 40u;
            const std::uint32_t va = mwc::rd32(s + 12);
            const std::uint32_t rsz = mwc::rd32(s + 16);
            const std::uint32_t ptr = mwc::rd32(s + 20);
            if (rva >= va && rva < static_cast<std::uintptr_t>(va) + rsz) {
                return static_cast<std::size_t>(ptr) + (rva - va);
            }
        }
        return static_cast<std::size_t>(-1);
    };

    const std::size_t off_col = rva_to_off(mwc::kRvaMiCollect);
    const std::size_t off_hce = rva_to_off(mwc::kRvaMiHeapCollectEx);
    const std::size_t off_prk = rva_to_off(mwc::kRvaParkWorker);
    const std::size_t off_sta = rva_to_off(mwc::kRvaStatsPrintAnchor);
    const std::size_t off_ck = rva_to_off(mwc::kRvaCookieAnchor);
    assert(off_col != static_cast<std::size_t>(-1));
    assert(off_hce != static_cast<std::size_t>(-1));
    assert(off_prk != static_cast<std::size_t>(-1));
    assert(std::memcmp(raw.data() + off_col, mwc::kSigMiCollect, sizeof(mwc::kSigMiCollect)) == 0);
    assert(std::memcmp(raw.data() + off_hce, mwc::kSigMiHeapCollectEx, sizeof(mwc::kSigMiHeapCollectEx)) == 0);
    assert(std::memcmp(raw.data() + off_prk, mwc::kSigParkWorker, sizeof(mwc::kSigParkWorker)) == 0);

    std::int32_t disp = 0;
    std::memcpy(&disp, raw.data() + off_sta + 3, 4);
    assert(static_cast<std::int64_t>(mwc::kRvaStatsPrintAnchor + 7) + disp ==
           static_cast<std::int64_t>(mwc::kRvaMiStatsMain));
    std::memcpy(&disp, raw.data() + off_ck + 6, 4);
    assert(static_cast<std::int64_t>(mwc::kRvaCookieAnchor + 10) + disp ==
           static_cast<std::int64_t>(mwc::kRvaCookieKey));
}

} // namespace

int main(int argc, char** argv) {
    test_env_and_popcount();
    test_options_guard();
    test_segment_parser();
    test_pressure_hysteresis_and_growth();
    test_stagger_single_token_and_race();
    test_dual_circuit_breakers();
    test_summary_and_optional_pe(argc > 1 ? argv[1] : nullptr);
    std::puts("mi_worker_collect_test: ok");
    return 0;
}
