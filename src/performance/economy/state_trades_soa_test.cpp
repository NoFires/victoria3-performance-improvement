#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
#include <vector>
#include "state_trades_soa.hpp"

namespace {

using namespace v3::state_trades_soa;

std::int32_t ref_dd5b80_zero_rdx(const std::int64_t* vals, std::uint64_t lo, std::uint64_t hi) noexcept {
    std::uint64_t sum = 0ULL;
    for (int i = 0; i < 128; ++i) {
        const std::uint64_t w = (i < 64) ? lo : hi;
        if (((w >> (i & 63)) & 1ULL) == 0ULL) continue;
        std::uint64_t raw = static_cast<std::uint64_t>(vals[i]);
        if ((raw >> 63) != 0ULL) raw = 0ULL - raw;
        sum += raw;
    }
    constexpr std::int64_t kMagic = 0x29f16b11c6d1e109LL;
    const __int128 prod = static_cast<__int128>(static_cast<std::int64_t>(sum)) *
                          static_cast<__int128>(kMagic);
    std::int64_t q = static_cast<std::int64_t>(static_cast<unsigned __int128>(prod) >> 64) >> 14;
    q += static_cast<std::int64_t>(static_cast<std::uint64_t>(q) >> 63);
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(q));
}

void test_env_gating_and_summary() {
    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env(""));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));

    assert(!parse_shadow_env(nullptr));
    assert(!parse_shadow_env("0"));
    assert(!parse_shadow_env("10"));
    assert(parse_shadow_env("1"));

    unsigned char dummy_state[0x1e40]{};
    assert(gate_dd7670(true, false, 0u, kRetSerialCapSite, dummy_state));
    assert(gate_dd7670(true, false, 1u, kRetSerialCapSite, dummy_state));
    assert(gate_dd7670(true, false, 2u, kRetSerialCapSite, dummy_state));
    assert(!gate_dd7670(true, false, 3u, kRetSerialCapSite, dummy_state));
    assert(!gate_dd7670(false, false, 0u, kRetSerialCapSite, dummy_state));
    assert(!gate_dd7670(true, true, 0u, kRetSerialCapSite, dummy_state));
    assert(!gate_dd7670(true, false, 0u, kRetSerialCapSite + 1u, dummy_state));
    assert(!gate_dd7670(true, false, 0u, kRetSerialCapSite, nullptr));

    assert(compare_cap_used(10, 20, 10, 20) == 0u);
    assert(compare_cap_used(11, 20, 10, 20) == kDiffCap);
    assert(compare_cap_used(10, 21, 10, 20) == kDiffUsed);
    assert(compare_cap_used(11, 21, 10, 20) == (kDiffCap | kDiffUsed));

    char buf[320]{};
    const std::size_t n = format_summary(
        buf, sizeof(buf), 1u, 1u, 1u, 100ULL, 3ULL, 50ULL, 1ULL, kDiffCap, 42ULL, 7ULL,
        1u, 80ULL, 20ULL, 5ULL, 14ULL);
    assert(n > 0);
    assert(std::strcmp(
        buf,
        "[state_trades_soa] enabled=1 shadow=1 tripped=1 calls=100 fallbacks=3 "
        "shadow_checked=50 shadow_mismatches=1 diff_mask=0x1 "
        "pack_hits=42 pack_fb=7 "
        "dirty=1 d_hits=80 d_miss=20 d_cold=5 d_inv=14\n") == 0);
    assert(format_summary(buf, 8, 1u, 0u, 0u, 0ULL, 0ULL, 0ULL, 0ULL, 0u) == 0);
    assert(buf[0] == '\0');

    // gate_da5940 validation (both serial 0xda5b50 and parallel 0xde1ad0 sites)
    assert(is_pack_ret_site(kRetPackMapsSite));
    assert(is_pack_ret_site(kRetParallelPackMapsSite));
    assert(!is_pack_ret_site(kRetPackMapsSite + 1u));
    assert(!is_pack_ret_site(kRetParallelPackMapsSite + 1u));

    unsigned char dummy_map[kPackedMapsSize]{};
    assert(gate_da5940(true, false, 0u, kRetPackMapsSite, dummy_map, dummy_map,
                       dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(gate_da5940(true, false, 2u, kRetPackMapsSite, dummy_map, dummy_map,
                       dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(gate_da5940(true, false, 0u, kRetParallelPackMapsSite, dummy_map, dummy_map,
                       dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(gate_da5940(true, false, 1u, kRetParallelPackMapsSite, dummy_map, dummy_map,
                       dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(gate_da5940(true, false, 2u, kRetParallelPackMapsSite, dummy_map, dummy_map,
                       dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(!gate_da5940(true, false, 3u, kRetPackMapsSite, dummy_map, dummy_map,
                        dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(!gate_da5940(true, false, 3u, kRetParallelPackMapsSite, dummy_map, dummy_map,
                        dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(!gate_da5940(false, false, 0u, kRetPackMapsSite, dummy_map, dummy_map,
                        dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(!gate_da5940(true, true, 0u, kRetPackMapsSite, dummy_map, dummy_map,
                        dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(!gate_da5940(true, false, 0u, kRetPackMapsSite + 1u, dummy_map, dummy_map,
                        dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(!gate_da5940(true, false, 0u, kRetParallelPackMapsSite + 1u, dummy_map, dummy_map,
                        dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, dummy_map));
    assert(!gate_da5940(true, false, 0u, kRetPackMapsSite, dummy_map, dummy_map,
                        dummy_map, dummy_map, dummy_map, dummy_map, dummy_map, nullptr));
}

void test_dd5b80_edge_cases() {
    alignas(16) unsigned char state[0x1e40]{};
    std::int64_t vals[128]{};
    const std::int64_t* ptr = vals;
    std::int32_t out = -1;

    // Null state rejected.
    assert(!compute_dd5b80_zero_rdx(nullptr, out));

    // Empty bitmap returns 0 even with null vals pointer.
    assert(compute_dd5b80_zero_rdx(state, out) && out == 0);

    // Non-empty bitmap with null vals pointer falls back safely.
    std::uint64_t lo = 1ULL;
    std::memcpy(state + kStateTradeBitsOff, &lo, sizeof(lo));
    assert(!compute_dd5b80_zero_rdx(state, out));

    // Attach vals array.
    std::memcpy(state + kStateTradeValsOff, &ptr, sizeof(ptr));

    // Case 1: mixed positive and negative values across both 64-bit bitmap words.
    vals[0] = 250000LL;       // |2.5|
    vals[63] = -350000LL;     // |3.5|
    vals[64] = -100000LL;     // |1.0|
    vals[127] = 99999LL;      // |0.99999| -> sum = 7.99999 -> trunc toward 0 = 7
    lo = (1ULL << 0) | (1ULL << 63);
    std::uint64_t hi = (1ULL << 0) | (1ULL << 63);
    std::memcpy(state + kStateTradeBitsOff + 0u, &lo, sizeof(lo));
    std::memcpy(state + kStateTradeBitsOff + 8u, &hi, sizeof(hi));
    assert(compute_dd5b80_zero_rdx(state, out));
    assert(out == 7);
    assert(out == ref_dd5b80_zero_rdx(vals, lo, hi));

    // Case 2: unset bits containing huge garbage must be ignored.
    vals[5] = std::numeric_limits<std::int64_t>::max();
    assert(compute_dd5b80_zero_rdx(state, out) && out == 7);

    // Case 3: INT64_MIN two's-complement wrap matches x64 neg + imul exact truncation.
    std::memset(vals, 0, sizeof(vals));
    vals[12] = std::numeric_limits<std::int64_t>::min();
    lo = 1ULL << 12;
    hi = 0ULL;
    std::memcpy(state + kStateTradeBitsOff + 0u, &lo, sizeof(lo));
    std::memcpy(state + kStateTradeBitsOff + 8u, &hi, sizeof(hi));
    assert(compute_dd5b80_zero_rdx(state, out));
    assert(out == ref_dd5b80_zero_rdx(vals, lo, hi));

    // Case 4: sum wrapping past INT64_MAX matches signed x64 imul bit-for-bit.
    vals[1] = std::numeric_limits<std::int64_t>::max();
    vals[2] = 1000000LL;
    lo = (1ULL << 1) | (1ULL << 2);
    std::memcpy(state + kStateTradeBitsOff + 0u, &lo, sizeof(lo));
    assert(compute_dd5b80_zero_rdx(state, out));
    assert(out == ref_dd5b80_zero_rdx(vals, lo, hi));
}

void test_soa_cache_and_dirty_versions() {
    StateTradesSoaCache cache(64u);
    assert(cache.capacity() == 64u);
    assert(!cache.active());

    // Over-limit market/state dimensions rejected cleanly.
    assert(!cache.reset(StateTradesSoaCache::kMaxMarkets + 1u, 10u));
    assert(!cache.active());
    assert(cache.reset(4u, 8u));
    assert(cache.active());

    // Flat 128-good market allowed mask (both lo and hi words).
    assert(!cache.is_market_allowed(0u, 3u));
    assert(!cache.is_market_allowed(0u, 127u));
    cache.set_market_allowed(0u, 3u, true);
    cache.set_market_allowed(0u, 127u, true);
    cache.set_market_allowed(0u, 128u, true);  // Out-of-range ignored.
    assert(cache.is_market_allowed(0u, 3u));
    assert(cache.is_market_allowed(0u, 127u));
    assert(!cache.is_market_allowed(0u, 128u));
    assert(!cache.is_market_allowed(1u, 3u));
    cache.set_market_allowed(0u, 3u, false);
    assert(!cache.is_market_allowed(0u, 3u));

    // Store & hit with ALL 6 output qwords (+0x10/+0x18/+0x20/+0x30/+0x38/+0x40).
    const CachedEval6 e1{101000LL, 181000LL, 201000LL, 301000LL, 381000LL, 420000LL};
    const CachedEval6 e2{102000LL, 182000LL, 202000LL, 302000LL, 382000LL, 990000LL};
    const CachedEval6 e3{103000LL, 183000LL, 203000LL, 303000LL, 383000LL, 770000LL};
    CachedEval6 out{};
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, out));
    assert(cache.store(1u, 101u, 0u, 5u, 0u, e1));
    assert(cache.lookup(1u, 101u, 0u, 5u, 0u, out) && eval6_equal(out, e1));
    // Direction, state_id, mkt_idx, and mode_flag isolation.
    assert(!cache.lookup(1u, 101u, 0u, 5u, 1u, out));
    assert(!cache.lookup(1u, 102u, 0u, 5u, 0u, out));
    assert(!cache.lookup(1u, 101u, 1u, 5u, 0u, out));
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, out, 0u));
    // Cold volume <= 0 MUST be rejected (preserves 0xda443d lazy-init branch).
    CachedEval6 cold = e1;
    cold.f40 = 0;
    assert(!cache.store(1u, 101u, 0u, 7u, 0u, cold));
    cold.f40 = -5;
    assert(!cache.store(1u, 101u, 0u, 7u, 0u, cold));
    assert(cache.cold_skips() == 2ULL);
    // Out-of-range good_id (>= 128) and is_import (> 1) fall back cleanly.
    assert(!cache.store(1u, 101u, 0u, 128u, 0u, e1));
    assert(!cache.store(1u, 101u, 0u, 5u, 2u, e1));
    // Another entry on same state & different good stays valid when good 5 dirtied.
    assert(cache.store(1u, 101u, 0u, 6u, 0u, e2));
    assert(cache.store(2u, 202u, 1u, 5u, 0u, e3));

    // 1) World good dirty invalidates good 5 across all markets/states, leaves good 6 intact.
    cache.mark_world_good_dirty(5u);
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, out));
    assert(!cache.lookup(2u, 202u, 1u, 5u, 0u, out));
    assert(cache.lookup(1u, 101u, 0u, 6u, 0u, out) && eval6_equal(out, e2));

    // 2) Market-good dirty invalidates only (mkt 0, good 5), leaves (mkt 1, good 5) intact.
    CachedEval6 e4 = e1; e4.f40 = 510000LL;
    CachedEval6 e5 = e3; e5.f40 = 520000LL;
    assert(cache.store(1u, 101u, 0u, 5u, 0u, e4));
    assert(cache.store(2u, 202u, 1u, 5u, 0u, e5));
    cache.mark_market_good_dirty(0u, 5u);
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, out));
    assert(cache.lookup(2u, 202u, 1u, 5u, 0u, out) && eval6_equal(out, e5));

    // 3) Per-state dirty invalidates ALL goods on state 1 (PopNeed cross-good substitution),
    //    while keeping state 2's cached goods completely valid!
    CachedEval6 e6 = e1; e6.f40 = 610000LL;
    assert(cache.store(1u, 101u, 0u, 5u, 0u, e6));
    assert(cache.lookup(1u, 101u, 0u, 6u, 0u, out) && eval6_equal(out, e2));
    cache.mark_state_dirty(1u);
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, out));
    assert(!cache.lookup(1u, 101u, 0u, 6u, 0u, out));
    assert(cache.lookup(2u, 202u, 1u, 5u, 0u, out) && eval6_equal(out, e5));

    // 4) Per-round reset bumps epoch and clears masks/entries cleanly.
    const std::uint64_t prev_epoch = cache.epoch();
    assert(cache.reset(4u, 8u));
    assert(cache.epoch() == prev_epoch + 1ULL);
    assert(!cache.is_market_allowed(0u, 127u));
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, out));
    assert(cache.hits() > 0ULL && cache.misses() > 0ULL &&
           cache.stores() > 0ULL && cache.invalidations() == 3ULL);
}

void test_da4370_gate_blocked_mask_and_dirty_pool() {
    // Gate checks for 0xda4370 (4 UpdateStateTrades return sites allowed, 3 external rejected).
    alignas(16) unsigned char good_ok[0x20]{};
    const std::int32_t gid42 = 42;
    std::memcpy(good_ok + kGoodIdOff, &gid42, sizeof(gid42));
    alignas(16) unsigned char good_128[0x20]{};
    const std::int32_t gid128 = 128;
    std::memcpy(good_128 + kGoodIdOff, &gid128, sizeof(gid128));
    alignas(16) unsigned char good_neg[0x20]{};
    const std::int32_t gid_neg = -1;
    std::memcpy(good_neg + kGoodIdOff, &gid_neg, sizeof(gid_neg));

    alignas(16) unsigned char cand[0x48]{};
    unsigned char maps[8]{};
    const unsigned char* gptr = good_ok;
    std::memcpy(cand + kCandGoodOff, &gptr, sizeof(gptr));
    cand[kCandIsImportOff] = 1u;
    const std::uint32_t sid = 77u;
    const std::uint32_t mflag = 1u;
    std::memcpy(cand + kCandStateIdOff, &sid, sizeof(sid));
    std::memcpy(cand + kCandModeFlagOff, &mflag, sizeof(mflag));

    std::int32_t out_gid = -1;
    std::uint8_t out_imp = 9u;
    std::uint32_t out_sid = 0u;
    std::uint32_t out_mf = 9u;
    for (std::uintptr_t ret : {kRetEvalDa5b72, kRetEvalDa5b8b, kRetEvalDd65d0, kRetEvalDd6c51}) {
        assert(gate_da4370(true, false, true, 0u, ret, cand, maps, out_gid, out_imp, out_sid, out_mf));
        assert(out_gid == 42 && out_imp == 1u && out_sid == 77u && out_mf == 1u);
        for (std::uint8_t mp : {1u, 2u, 3u, 255u}) {
            assert(!gate_da4370(true, false, true, mp, ret, cand, maps, out_gid, out_imp, out_sid, out_mf));
        }
    }
    // External 0xda4370 callers strictly rejected.
    for (std::uintptr_t ext : {std::uintptr_t{0x8a285du}, std::uintptr_t{0xdaaa40u}, std::uintptr_t{0xdaaaa1u}}) {
        assert(!gate_da4370(true, false, true, 0u, ext, cand, maps, out_gid, out_imp, out_sid, out_mf));
    }
    // Disabled / tripped / inactive phase rejected.
    assert(!gate_da4370(false, false, true, 0u, kRetEvalDd6c51, cand, maps, out_gid, out_imp, out_sid, out_mf));
    assert(!gate_da4370(true, true, true, 0u, kRetEvalDd6c51, cand, maps, out_gid, out_imp, out_sid, out_mf));
    assert(!gate_da4370(true, false, false, 0u, kRetEvalDd6c51, cand, maps, out_gid, out_imp, out_sid, out_mf));
    assert(!gate_da4370(true, false, true, 3u, kRetEvalDd6c51, cand, maps, out_gid, out_imp, out_sid, out_mf));
    // is_import > 1 rejected.
    cand[kCandIsImportOff] = 2u;
    assert(!gate_da4370(true, false, true, 0u, kRetEvalDd6c51, cand, maps, out_gid, out_imp, out_sid, out_mf));
    cand[kCandIsImportOff] = 1u;
    // good_id >= 128 or < 0 rejected.
    gptr = good_128;
    std::memcpy(cand + kCandGoodOff, &gptr, sizeof(gptr));
    assert(!gate_da4370(true, false, true, 0u, kRetEvalDd6c51, cand, maps, out_gid, out_imp, out_sid, out_mf));
    gptr = good_neg;
    std::memcpy(cand + kCandGoodOff, &gptr, sizeof(gptr));
    assert(!gate_da4370(true, false, true, 0u, kRetEvalDd6c51, cand, maps, out_gid, out_imp, out_sid, out_mf));

    // read_cand_eval6 / write_cand_eval6 round-trip across all 6 qwords.
    const CachedEval6 src{11LL, 22LL, 33LL, -44LL, 55LL, 66LL};
    write_cand_eval6(cand, src);
    const CachedEval6 dst = read_cand_eval6(cand);
    assert(eval6_equal(src, dst));
    CachedEval6 diff_f18 = src;
    diff_f18.f18 = 23LL;
    assert(!eval6_equal(src, diff_f18));

    // 128-bit blocked mask helper (market+0x2550).
    MktAllowedMask allowed{};
    const unsigned char* blocked[2]{good_ok, good_ok};
    assert(build_market_blocked_mask(nullptr, 0, allowed));
    assert(allowed.test(0u) && allowed.test(42u) && allowed.test(127u));
    assert(build_market_blocked_mask(blocked, 1, allowed));
    assert(allowed.test(0u) && !allowed.test(42u) && allowed.test(127u));
    const unsigned char* bad_blocked[1]{good_128};
    assert(!build_market_blocked_mask(bad_blocked, 1, allowed));

    // Repeated batch 2 dispatches must not revive a cache after a role switch.
    DirtyPhase phase;
    phase.enter(0u);
    assert(!phase.active(0u));
    for (std::uint8_t mp : {1u, 2u, 3u, 255u}) {
        phase.begin(mp);
        phase.enter(0u);
        assert(!phase.active(0u));
        phase.begin(0u);
        assert(!phase.active(0u));
        phase.enter(0u);
        assert(phase.active(0u));
        assert(!phase.active(mp));
        phase.enter(0u);
        assert(!phase.active(0u));
        phase.begin(0u);
        phase.enter(mp);
        phase.enter(0u);
        assert(!phase.active(0u));
    }
    phase.begin(0u);
    phase.enter(0u);
    assert(phase.active(0u));
    phase.end();
    assert(!phase.active(0u));

    auto pool = std::make_unique<DirtyEvalPool>();
    assert(reinterpret_cast<std::uintptr_t>(pool->slots) % 64u == 0u);
    pool->reset_epoch();
    const std::uint32_t ep = pool->epoch.load(std::memory_order_relaxed);
    assert(ep == 1u);
    const std::uint32_t s1 = pool->map_id_rw(
        pool->state_id_map, DirtyEvalPool::kStateMapMask,
        pool->next_state_idx, DirtyEvalPool::kMaxStates, ep, 1001u);
    const std::uint32_t s2 = pool->map_id_rw(
        pool->state_id_map, DirtyEvalPool::kStateMapMask,
        pool->next_state_idx, DirtyEvalPool::kMaxStates, ep, 1002u);
    assert(s1 != DirtyEvalPool::kInvalidIdx && s2 != DirtyEvalPool::kInvalidIdx && s1 != s2);

    const CachedEval6 v_g1{1, 2, 3, 4, 5, 100000};
    const CachedEval6 v_g2{6, 7, 8, 9, 10, 200000};
    const CachedEval6 v_cold{1, 2, 3, 4, 5, 0};
    assert(!pool->store(ep, 1001u, s1, 0u, 5u, 0u, 1u, v_cold));
    assert(pool->store(ep, 1001u, s1, 0u, 5u, 0u, 1u, v_g1));
    assert(pool->store(ep, 1001u, s1, 0u, 9u, 1u, 1u, v_g2));
    assert(pool->store(ep, 1002u, s2, 0u, 9u, 1u, 1u, v_g2));

    CachedEval6 got{};
    assert(pool->lookup(ep, 1001u, s1, 0u, 5u, 0u, 1u, got) && eval6_equal(got, v_g1));
    assert(pool->lookup(ep, 1001u, s1, 0u, 9u, 1u, 1u, got) && eval6_equal(got, v_g2));

    // Commit on state 1001 touching good 5 only:
    // - good 5 is invalidated across all states (world_good_ver)
    // - state 1001's OTHER good 9 is ALSO invalidated (state_ver covers PopNeed substitution)
    // - state 1002's OTHER good 9 STAYS VALID!
    pool->mark_commit_dirty(1001u, 55u, 5, -1);
    const std::uint32_t s1_mkt = pool->get_state_mkt(ep, s1);
    assert(s1_mkt >= 1u);
    assert(!pool->lookup(ep, 1001u, s1, s1_mkt, 5u, 0u, 1u, got));
    assert(!pool->lookup(ep, 1001u, s1, 0u, 5u, 0u, 1u, got));
    assert(!pool->lookup(ep, 1001u, s1, s1_mkt, 9u, 1u, 1u, got));
    assert(!pool->lookup(ep, 1001u, s1, 0u, 9u, 1u, 1u, got));
    assert(pool->lookup(ep, 1002u, s2, 0u, 9u, 1u, 1u, got) && eval6_equal(got, v_g2));
    // Re-store good 9 on state 1001 with resolved market idx, then commit good 5 again ->
    // state 1001 good 9 invalidated, state 1002 good 9 still hits!
    assert(pool->store(ep, 1001u, s1, s1_mkt, 9u, 1u, 1u, v_g2));
    pool->mark_commit_dirty(1001u, 55u, 5, 5);
    assert(!pool->lookup(ep, 1001u, s1, s1_mkt, 9u, 1u, 1u, got));
    assert(pool->lookup(ep, 1002u, s2, 0u, 9u, 1u, 1u, got) && eval6_equal(got, v_g2));
    // Commit with out-of-range goods (-1, -1) still invalidates state 1001 unconditionally.
    assert(pool->store(ep, 1001u, s1, s1_mkt, 9u, 1u, 1u, v_g2));
    pool->mark_commit_dirty(1001u, 55u, -1, -1);
    assert(!pool->lookup(ep, 1001u, s1, s1_mkt, 9u, 1u, 1u, got));
    assert(pool->lookup(ep, 1002u, s2, 0u, 9u, 1u, 1u, got) && eval6_equal(got, v_g2));
    // state_ver UINT32_MAX rollover cleanly bumps epoch and resets state_ver to 1.
    assert(pool->store(ep, 1002u, s2, 0u, 9u, 1u, 1u, v_g2));
    pool->state_ver[s1].store(UINT32_MAX, std::memory_order_relaxed);
    pool->mark_commit_dirty(1001u, 55u, 5, -1);
    assert(pool->state_ver[s1].load(std::memory_order_relaxed) == 1u);
    assert(pool->epoch.load(std::memory_order_relaxed) == ep + 1u);
    assert(!pool->lookup(pool->epoch.load(std::memory_order_relaxed), 1002u, s2, 0u, 9u, 1u, 1u, got));
    pool->reset_epoch();
    const std::uint32_t ep_stress = pool->epoch.load(std::memory_order_relaxed);

    // hash_eval uses only mode bit 0, but lookup must check the complete mode.
    constexpr std::uint32_t sid_t = 2000u;
    const auto idx_t = pool->map_id_rw(
        pool->state_id_map, DirtyEvalPool::kStateMapMask,
        pool->next_state_idx, DirtyEvalPool::kMaxStates, ep_stress, sid_t);
    assert(idx_t != DirtyEvalPool::kInvalidIdx);
    const auto slot = DirtyEvalPool::hash_eval(sid_t, 12u, 0u, 1u) & DirtyEvalPool::kEvalMask;
    assert(pool->store(ep_stress, sid_t, idx_t, 0u, 12u, 0u, 1u, v_g1));
    assert(!pool->lookup(ep_stress, sid_t, idx_t, 0u, 12u, 0u, 3u, got));
    assert(pool->store(ep_stress, sid_t, idx_t, 0u, 12u, 0u, 3u, v_g2));
    assert(!pool->lookup(ep_stress, sid_t, idx_t, 0u, 12u, 0u, 1u, got));
    std::atomic<unsigned> ready{0}, hits{0};
    std::atomic<bool> failed{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t]() {
            const auto mode = 1u + 2u * static_cast<std::uint32_t>(t);
            assert((DirtyEvalPool::hash_eval(sid_t, 12u, 0u, mode) & DirtyEvalPool::kEvalMask) == slot);
            ++ready;
            while (ready.load() != 4u) std::this_thread::yield();
            for (int i = 0; i < 2000; ++i) {
                const int v = 4 * i + t;
                const CachedEval6 expected{v, v + 10, v + 20, v + 30, v + 40, v + 50};
                if (!pool->store(ep_stress, sid_t, idx_t, 0u, 12u, 0u, mode, expected)) continue;
                CachedEval6 rd{};
                if (pool->lookup(ep_stress, sid_t, idx_t, 0u, 12u, 0u, mode, rd)) {
                    if (!eval6_equal(rd, expected)) { failed = true; return; }
                    ++hits;
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    assert(!failed.load() && hits.load() != 0u);

    // Epoch wraparound cleanly clears tables and resets epoch to 1.
    pool->epoch.store(DirtyEvalPool::kMaxEpoch, std::memory_order_relaxed);
    pool->reset_epoch();
    assert(pool->epoch.load(std::memory_order_relaxed) == 1u);
    assert(!pool->lookup(1u, 1001u, s1, s1_mkt, 9u, 1u, 1u, got));
}

// ---------------------------------------------------------------------------
// Phase 2: Simulated GoodsMap allocator & FLS pool unit tests
// ---------------------------------------------------------------------------

struct MockAllocCounters {
    std::atomic<std::uint64_t> alloc_calls{0ULL};
    std::atomic<std::uint64_t> free_calls{0ULL};
};

struct MockVtbl {
    void* unused;
    void* (*alloc)(void*, std::size_t, std::size_t);
    void (*dealloc)(void*, void*);
};

struct MockAllocator {
    const MockVtbl* vtbl = nullptr;
    MockAllocCounters* counters = nullptr;
};

void* mock_alloc(void* self, std::size_t bytes, std::size_t) {
    auto* a = static_cast<MockAllocator*>(self);
    ++a->counters->alloc_calls;
    return std::malloc(bytes);
}

void mock_dealloc(void* self, void* ptr) {
    auto* a = static_cast<MockAllocator*>(self);
    if (!ptr) return;
    ++a->counters->free_calls;
    std::free(ptr);
}

const MockVtbl g_mock_vtbl{nullptr, &mock_alloc, &mock_dealloc};
const std::uintptr_t kMockMapVptr = 0x123456789abcdef0ULL;

MockAllocCounters g_counters{};
MockAllocator g_sub1_alloc{&g_mock_vtbl, &g_counters};
MockAllocator g_arr_alloc{&g_mock_vtbl, &g_counters};

void mock_init_8maps(unsigned char* buf) {
    std::memset(buf, 0, kPackedMapsSize);
    for (std::size_t i = 0; i < kPackedMapCount; ++i) {
        unsigned char* s = buf + i * kGoodsMapSize;
        std::uintptr_t vptr = kMockMapVptr;
        void* sa = &g_sub1_alloc;
        void* aa = &g_arr_alloc;
        std::memcpy(s + 0x00u, &vptr, sizeof(vptr));
        std::memcpy(s + kSub1AllocOff, &sa, sizeof(sa));
        std::memcpy(s + kArrAllocOff, &aa, sizeof(aa));
    }
}

void mock_destroy_8maps(unsigned char* buf) {
    for (std::size_t i = 0; i < kPackedMapCount; ++i) {
        unsigned char* s = buf + i * kGoodsMapSize;
        void* p1 = nullptr;
        void* p2 = nullptr;
        MockAllocator* a1 = nullptr;
        MockAllocator* a2 = nullptr;
        std::memcpy(&p1, s + kSub1DataOff, sizeof(p1));
        std::memcpy(&a1, s + kSub1AllocOff, sizeof(a1));
        std::memcpy(&p2, s + kArrDataOff, sizeof(p2));
        std::memcpy(&a2, s + kArrAllocOff, sizeof(a2));
        if (p1 && a1) a1->vtbl->dealloc(a1, p1);
        if (p2 && a2) a2->vtbl->dealloc(a2, p2);
        std::memset(s + kSub1DataOff, 0, 16u);
        std::memset(s + kArrDataOff, 0, 16u);
    }
}

void mock_copy_seg(unsigned char* dst, const unsigned char* src,
                   std::size_t data_off, std::size_t cap_off,
                   std::size_t len_off, std::size_t alloc_off,
                   std::size_t elem_size) {
    std::int32_t src_len = 0;
    std::int32_t dst_cap = 0;
    const void* src_ptr = nullptr;
    void* dst_ptr = nullptr;
    MockAllocator* alloc = nullptr;
    std::memcpy(&src_len, src + len_off, sizeof(src_len));
    std::memcpy(&src_ptr, src + data_off, sizeof(src_ptr));
    std::memcpy(&dst_cap, dst + cap_off, sizeof(dst_cap));
    std::memcpy(&dst_ptr, dst + data_off, sizeof(dst_ptr));
    std::memcpy(&alloc, dst + alloc_off, sizeof(alloc));

    std::int32_t zero = 0;
    std::memcpy(dst + len_off, &zero, sizeof(zero));
    if (src_len > 0 && src_len > dst_cap) {
        void* new_ptr = alloc->vtbl->alloc(alloc, static_cast<std::size_t>(src_len) * elem_size, 8u);
        if (dst_ptr) alloc->vtbl->dealloc(alloc, dst_ptr);
        dst_ptr = new_ptr;
        dst_cap = src_len;
        std::memcpy(dst + data_off, &dst_ptr, sizeof(dst_ptr));
        std::memcpy(dst + cap_off, &dst_cap, sizeof(dst_cap));
    }
    std::memcpy(dst + len_off, &src_len, sizeof(src_len));
    if (src_len > 0 && src_ptr && dst_ptr) {
        std::memcpy(dst_ptr, src_ptr, static_cast<std::size_t>(src_len) * elem_size);
    }
}

void mock_copy_map(unsigned char* dst, const void* src_v) {
    const auto* src = static_cast<const unsigned char*>(src_v);
    mock_copy_seg(dst, src, kSub1DataOff, kSub1CapOff, kSub1LenOff, kSub1AllocOff, kSub1ElemSize);
    std::memcpy(dst + kBitmapOff, src + kBitmapOff, kBitmapSize);
    mock_copy_seg(dst, src, kArrDataOff, kArrCapOff, kArrLenOff, kArrAllocOff, kArrElemSize);
    std::memcpy(dst + kScalarU32Off, src + kScalarU32Off, sizeof(std::uint32_t));
}

void mock_sub_assign(unsigned char* dst, const void* src_v) {
    const auto* src = static_cast<const unsigned char*>(src_v);
    std::uint32_t d = 0, s = 0;
    std::memcpy(&d, dst + kScalarU32Off, sizeof(d));
    std::memcpy(&s, src + kScalarU32Off, sizeof(s));
    d -= s;
    std::memcpy(dst + kScalarU32Off, &d, sizeof(d));
}

void populate_mock_map(unsigned char* m, std::int32_t sub1_len, std::int32_t arr_len,
                       std::uint64_t seed, std::uint32_t scalar) {
    std::uint64_t bm[2]{seed, ~seed};
    std::memcpy(m + kBitmapOff, bm, sizeof(bm));
    std::memcpy(m + kScalarU32Off, &scalar, sizeof(scalar));
    if (sub1_len > 0) {
        void* p = std::malloc(static_cast<std::size_t>(sub1_len) * kSub1ElemSize);
        auto* q = static_cast<std::uint64_t*>(p);
        for (std::int32_t i = 0; i < sub1_len; ++i) q[i] = seed + static_cast<std::uint64_t>(i);
        std::memcpy(m + kSub1DataOff, &p, sizeof(p));
        std::memcpy(m + kSub1CapOff, &sub1_len, sizeof(sub1_len));
        std::memcpy(m + kSub1LenOff, &sub1_len, sizeof(sub1_len));
    }
    if (arr_len > 0) {
        void* p = std::malloc(static_cast<std::size_t>(arr_len) * kArrElemSize);
        auto* b = static_cast<unsigned char*>(p);
        for (std::size_t i = 0; i < static_cast<std::size_t>(arr_len) * kArrElemSize; ++i) {
            b[i] = static_cast<unsigned char>((seed + i) & 0xffu);
        }
        std::memcpy(m + kArrDataOff, &p, sizeof(p));
        std::memcpy(m + kArrCapOff, &arr_len, sizeof(arr_len));
        std::memcpy(m + kArrLenOff, &arr_len, sizeof(arr_len));
    }
}

void free_mock_map_raw(unsigned char* m) {
    void* p1 = nullptr;
    void* p2 = nullptr;
    std::memcpy(&p1, m + kSub1DataOff, sizeof(p1));
    std::memcpy(&p2, m + kArrDataOff, sizeof(p2));
    std::free(p1);
    std::free(p2);
}

void assert_vptr_and_allocs_preserved(const unsigned char* maps) {
    for (std::size_t i = 0; i < kPackedMapCount; ++i) {
        const unsigned char* s = maps + i * kGoodsMapSize;
        std::uintptr_t vptr = 0;
        void* sa = nullptr;
        void* aa = nullptr;
        std::memcpy(&vptr, s + 0x00u, sizeof(vptr));
        std::memcpy(&sa, s + kSub1AllocOff, sizeof(sa));
        std::memcpy(&aa, s + kArrAllocOff, sizeof(aa));
        assert(vptr == kMockMapVptr);
        assert(sa == &g_sub1_alloc);
        assert(aa == &g_arr_alloc);
        void* d1 = nullptr;
        std::int32_t c1 = -1, l1 = -1;
        void* d2 = nullptr;
        std::int32_t c2 = -1, l2 = -1;
        std::memcpy(&d1, s + kSub1DataOff, sizeof(d1));
        std::memcpy(&c1, s + kSub1CapOff, sizeof(c1));
        std::memcpy(&l1, s + kSub1LenOff, sizeof(l1));
        std::memcpy(&d2, s + kArrDataOff, sizeof(d2));
        std::memcpy(&c2, s + kArrCapOff, sizeof(c2));
        std::memcpy(&l2, s + kArrLenOff, sizeof(l2));
        assert(d1 == nullptr && c1 == 0 && l1 == 0);
        assert(d2 == nullptr && c2 == 0 && l2 == 0);
    }
}

void mock_orig_da5940(const unsigned char* self, unsigned char* out,
                      const void* a3, const void* a4,
                      const void* a5, const void* a6,
                      const void* a7, const void* a8) {
    mock_init_8maps(out);
    mock_copy_map(out + 0x000u, self + 0x60u);
    mock_copy_map(out + 0x050u, self + 0x10u);
    mock_copy_map(out + 0x0a0u, a4);
    mock_copy_map(out + 0x0f0u, a3);
    mock_copy_map(out + 0x140u, a5);
    mock_copy_map(out + 0x190u, a6);
    mock_copy_map(out + 0x1e0u, a8);
    mock_copy_map(out + 0x230u, a7);
    mock_sub_assign(out + 0x0a0u, self + 0x10u);
    mock_sub_assign(out + 0x0f0u, self + 0x60u);
}

__attribute__((noinline))
void simulate_unwound_frame(PackFramePool& pool,
                            const unsigned char* self,
                            const unsigned char* srcs) {
    alignas(16) unsigned char leaked_out[kPackedMapsSize]{};
    volatile std::uintptr_t sp_anchor = 0u;
    PackFrame* f = pool.acquire_free(reinterpret_cast<std::uintptr_t>(&sp_anchor), leaked_out);
    assert(f != nullptr);
    pool.fill_frame(*f, self,
                    srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                    srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                    srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize,
                    mock_init_8maps, mock_copy_map, mock_sub_assign);
    f->publish();
    // Simulate C++ exception unwind skipping try_release().
    (void)leaked_out[0];
}

void test_pack_reservation() {
    PackFramePool pool{};
    alignas(16) unsigned char out[kPackedMapsSize]{};
    alignas(16) unsigned char self[0x100]{};
    alignas(16) unsigned char nested[kPackedMapsSize]{};
    PackFrame* outer = pool.acquire_free(0, out);
    assert(outer);
    auto copy = [&](unsigned char* dst, const void* src) {
        assert(!pool.try_release(out));
        PackFrame* inner = pool.acquire_free(0, nested);
        assert(inner && inner != outer);
        inner->publish();
        assert(pool.try_release(nested));
        mock_copy_map(dst, src);
    };
    pool.fill_frame(*outer, self, self, self, self, self, self, self,
                    mock_init_8maps, copy, mock_sub_assign);
    outer->publish();
    // An unwind skipped destruction, then the same call site reused the stack slot.
    PackFrame* next = pool.acquire_free(0, out);
    assert(next && !next->inited && !next->published);
    next->publish();
    assert(pool.try_release(out));
    assert(!pool.try_release(out));
    // The next call can also fall back to native at the very same address.
    pool.acquire_free(0, out)->publish();
    pool.reap_stale(0, out);
    assert(!pool.try_release(out));
}

void test_pack_frame_pool_and_shadow() {
    g_counters.alloc_calls.store(0ULL, std::memory_order_relaxed);
    g_counters.free_calls.store(0ULL, std::memory_order_relaxed);
    alignas(16) unsigned char self[0x100]{};
    alignas(16) unsigned char srcs[6 * kGoodsMapSize]{};
    populate_mock_map(self + 0x10u, 3, 2, 100ULL, 11u);
    populate_mock_map(self + 0x60u, 4, 3, 200ULL, 22u);
    for (int i = 0; i < 6; ++i) {
        populate_mock_map(srcs + i * kGoodsMapSize, 2 + i, 1 + i, 300ULL + i * 17ULL, 100u + i);
    }

    PackFramePool pool{};
    alignas(16) unsigned char out[kPackedMapsSize]{};
    alignas(16) unsigned char ref[kPackedMapsSize]{};

    // 1) Warm-up round 0 + expansion round 10 + 100 steady-state rounds with 0 alloc/free!
    for (int r = 0; r < 116; ++r) {
        volatile std::uintptr_t sp_anchor = 0u;
        PackFrame* f = pool.acquire_free(reinterpret_cast<std::uintptr_t>(&sp_anchor), out);
        assert(f != nullptr);
        // Trigger capacity expansion once at r == 10.
        if (r == 10) {
            free_mock_map_raw(srcs + 0 * kGoodsMapSize);
            populate_mock_map(srcs + 0 * kGoodsMapSize, 12, 9, 999ULL, 555u);
        }
        pool.fill_frame(*f, self,
                        srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                        srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                        srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize,
                        mock_init_8maps, mock_copy_map, mock_sub_assign);

        if (r == 0 || r == 10) {
            mock_orig_da5940(self, ref,
                             srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                             srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                             srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize);
            assert(compare_packed_8maps(f->buf, ref));
            mock_destroy_8maps(ref);
        }

        // Verify slot 6 got arg8 (srcs[5]) and slot 7 got arg7 (srcs[4]).
        std::uint32_t s6 = 0, s7 = 0;
        std::memcpy(&s6, f->buf + 0x1e0u + kScalarU32Off, sizeof(s6));
        std::memcpy(&s7, f->buf + 0x230u + kScalarU32Off, sizeof(s7));
        assert(s6 == 105u && s7 == 104u);

        f->publish();
        assert(pool.try_release(out));
        assert_vptr_and_allocs_preserved(out);

        if (r == 15) {
            // Reset counters after warm-up and expansion; next 100 rounds must be 0/0!
            g_counters.alloc_calls.store(0ULL, std::memory_order_relaxed);
            g_counters.free_calls.store(0ULL, std::memory_order_relaxed);
        }
    }
    assert(g_counters.alloc_calls.load(std::memory_order_relaxed) == 0ULL &&
           g_counters.free_calls.load(std::memory_order_relaxed) == 0ULL);

    // 1b) Empty-len shadow parity: reused buffer keeps cap/data while fresh ref has null data.
    {
        alignas(16) unsigned char empty_src[kGoodsMapSize]{};
        volatile std::uintptr_t sp_anchor = 0u;
        PackFrame* f = pool.acquire_free(reinterpret_cast<std::uintptr_t>(&sp_anchor), out);
        assert(f != nullptr);
        pool.fill_frame(*f, self,
                        empty_src, srcs + 1 * kGoodsMapSize,
                        srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                        srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize,
                        mock_init_8maps, mock_copy_map, mock_sub_assign);
        mock_orig_da5940(self, ref,
                         empty_src, srcs + 1 * kGoodsMapSize,
                         srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                         srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize);
        assert(compare_packed_8maps(f->buf, ref));
        mock_destroy_8maps(ref);
        // Restore non-empty slot 3 content for subsequent tests.
        pool.fill_frame(*f, self,
                        srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                        srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                        srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize,
                        mock_init_8maps, mock_copy_map, mock_sub_assign);
        f->publish();
        assert(pool.try_release(out));
    }

    // 2) Reentrancy: 4 active layers succeed, 5th returns nullptr (fallback).
    alignas(16) unsigned char nested[5][kPackedMapsSize]{};
    PackFrame* acquired[4]{};
    for (int i = 0; i < 4; ++i) {
        volatile std::uintptr_t sp_anchor = 0u;
        acquired[i] = pool.acquire_free(reinterpret_cast<std::uintptr_t>(&sp_anchor), nested[i]);
        assert(acquired[i] != nullptr);
        pool.fill_frame(*acquired[i], self,
                        srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                        srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                        srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize,
                        mock_init_8maps, mock_copy_map, mock_sub_assign);
        acquired[i]->publish();
    }
    {
        volatile std::uintptr_t sp_anchor = 0u;
        assert(pool.acquire_free(reinterpret_cast<std::uintptr_t>(&sp_anchor), nested[4]) == nullptr);
    }
    for (int i = 3; i >= 0; --i) {
        assert(pool.try_release(nested[i]));
        assert_vptr_and_allocs_preserved(nested[i]);
    }

    // 3) Shadow single-byte mismatch detection (bitmap, scalar, sub1, arr).
    mock_orig_da5940(self, ref,
                     srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                     srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                     srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize);
    assert(compare_packed_8maps(pool.frames[0].buf, ref));
    // Inject single-byte flip in slot 7 arr payload.
    unsigned char* arr_ptr = nullptr;
    std::memcpy(&arr_ptr, ref + 0x230u + kArrDataOff, sizeof(arr_ptr));
    arr_ptr[0] ^= 0x01u;
    assert(!compare_packed_8maps(pool.frames[0].buf, ref));
    arr_ptr[0] ^= 0x01u;
    // Inject single-byte flip in slot 0 sub1 payload.
    unsigned char* sub1_ptr = nullptr;
    std::memcpy(&sub1_ptr, ref + 0x000u + kSub1DataOff, sizeof(sub1_ptr));
    sub1_ptr[0] ^= 0x80u;
    assert(!compare_packed_8maps(pool.frames[0].buf, ref));
    sub1_ptr[0] ^= 0x80u;
    // Inject single-byte flip in slot 3 bitmap.
    ref[0x0f0u + kBitmapOff] ^= 0x04u;
    assert(!compare_packed_8maps(pool.frames[0].buf, ref));
    ref[0x0f0u + kBitmapOff] ^= 0x04u;
    // Inject single-byte flip in slot 2 scalar.
    ref[0x0a0u + kScalarU32Off] ^= 0x01u;
    assert(!compare_packed_8maps(pool.frames[0].buf, ref));
    mock_destroy_8maps(ref);

    // 4) Stale exception-unwound frame cleanup via stack watermark (no double-free).
    // Clean up existing frames first to keep heap leak-free before simulating unwind.
    for (auto& f : pool.frames) {
        if (f.inited && f.active_out == nullptr) {
            mock_destroy_8maps(f.buf);
            f.inited = false;
        }
    }
    const std::uint64_t frees_before_stale = g_counters.free_calls.load(std::memory_order_relaxed);
    simulate_unwound_frame(pool, self, srcs);
    // Keep track of heap blocks allocated inside the simulated stale frame? Reap simply abandons them.
    // Re-capture pointers ONLY to verify reap clears slot without calling dealloc.
    void* stale_p1 = nullptr;
    void* stale_p2 = nullptr;
    std::memcpy(&stale_p1, pool.frames[0].buf + kSub1DataOff, sizeof(stale_p1));
    std::memcpy(&stale_p2, pool.frames[0].buf + kArrDataOff, sizeof(stale_p2));
    {
        volatile std::uintptr_t sp_anchor = 0u;
        const std::uintptr_t cur_sp = reinterpret_cast<std::uintptr_t>(&sp_anchor);
        assert(reinterpret_cast<std::uintptr_t>(pool.frames[0].active_out) < cur_sp);
        // Save all 16 raw blocks so ASan/heap stays tidy after verifying zero free calls.
        void* raw_ptrs[16]{};
        for (std::size_t i = 0; i < kPackedMapCount; ++i) {
            std::memcpy(&raw_ptrs[i * 2], pool.frames[0].buf + i * kGoodsMapSize + kSub1DataOff, sizeof(void*));
            std::memcpy(&raw_ptrs[i * 2 + 1], pool.frames[0].buf + i * kGoodsMapSize + kArrDataOff, sizeof(void*));
        }
        pool.reap_stale(cur_sp, nullptr);
        assert(g_counters.free_calls.load(std::memory_order_relaxed) == frees_before_stale);
        assert(pool.frames[0].active_out == nullptr && !pool.frames[0].inited);
        assert(stale_p1 != nullptr && stale_p2 != nullptr);
        for (void* p : raw_ptrs) std::free(p);
    }

    free_mock_map_raw(self + 0x10u);
    free_mock_map_raw(self + 0x60u);
    for (int i = 0; i < 6; ++i) {
        free_mock_map_raw(srcs + i * kGoodsMapSize);
    }
}

void test_multithreaded_parallel_pack_pool() {
    alignas(16) unsigned char self[0x100]{};
    alignas(16) unsigned char srcs[6 * kGoodsMapSize]{};
    populate_mock_map(self + 0x10u, 5, 4, 700ULL, 33u);
    populate_mock_map(self + 0x60u, 6, 5, 800ULL, 44u);
    for (int i = 0; i < 6; ++i) {
        populate_mock_map(srcs + i * kGoodsMapSize, 3 + i, 2 + i, 900ULL + i * 29ULL, 200u + i);
    }

    alignas(16) unsigned char expected[kPackedMapsSize]{};
    mock_orig_da5940(self, expected,
                     srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                     srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                     srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize);

    std::atomic<int> warmed_threads{0};
    std::atomic<bool> go_steady{false};
    constexpr int kWorkers = 4;
    std::vector<std::thread> workers;
    workers.reserve(kWorkers);

    for (int t = 0; t < kWorkers; ++t) {
        workers.emplace_back([&, t]() {
            (void)t;
            PackFramePool tls_pool{};
            alignas(16) unsigned char stack_out[kPackedMapsSize]{};

            // Warm-up pass (mirrors first 0xde1acb -> 0xde1b8a iteration on worker thread).
            {
                volatile std::uintptr_t sp_anchor = 0u;
                PackFrame* f = tls_pool.acquire_free(reinterpret_cast<std::uintptr_t>(&sp_anchor), stack_out);
                assert(f != nullptr);
                tls_pool.fill_frame(*f, self,
                                    srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                                    srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                                    srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize,
                                    mock_init_8maps, mock_copy_map, mock_sub_assign);
                f->publish();
                assert(compare_packed_8maps(stack_out, expected));
                assert(tls_pool.try_release(stack_out));
            }

            warmed_threads.fetch_add(1, std::memory_order_acq_rel);
            while (!go_steady.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }

            for (int r = 0; r < 200; ++r) {
                volatile std::uintptr_t sp_anchor = 0u;
                PackFrame* f = tls_pool.acquire_free(reinterpret_cast<std::uintptr_t>(&sp_anchor), stack_out);
                assert(f != nullptr);
                tls_pool.fill_frame(*f, self,
                                    srcs + 0 * kGoodsMapSize, srcs + 1 * kGoodsMapSize,
                                    srcs + 2 * kGoodsMapSize, srcs + 3 * kGoodsMapSize,
                                    srcs + 4 * kGoodsMapSize, srcs + 5 * kGoodsMapSize,
                                    mock_init_8maps, mock_copy_map, mock_sub_assign);
                f->publish();
                assert(compare_packed_8maps(stack_out, expected));
                assert(tls_pool.try_release(stack_out));
            }

            // Simulate FLS worker_dtor cleanup on thread exit.
            for (auto& f : tls_pool.frames) {
                if (f.inited && f.active_out == nullptr) {
                    mock_destroy_8maps(f.buf);
                    f.inited = false;
                }
            }
        });
    }

    while (warmed_threads.load(std::memory_order_acquire) < kWorkers) {
        std::this_thread::yield();
    }
    const std::uint64_t allocs_after_warm = g_counters.alloc_calls.load(std::memory_order_relaxed);
    const std::uint64_t frees_after_warm = g_counters.free_calls.load(std::memory_order_relaxed);
    go_steady.store(true, std::memory_order_release);

    for (auto& th : workers) th.join();

    // Steady-state 4x200 parallel rounds did 0 allocations, and thread exit freed exactly 4*16 blocks!
    assert(g_counters.alloc_calls.load(std::memory_order_relaxed) == allocs_after_warm);
    assert(g_counters.free_calls.load(std::memory_order_relaxed) == frees_after_warm + kWorkers * 16ULL);

    mock_destroy_8maps(expected);
    free_mock_map_raw(self + 0x10u);
    free_mock_map_raw(self + 0x60u);
    for (int i = 0; i < 6; ++i) {
        free_mock_map_raw(srcs + i * kGoodsMapSize);
    }
}

} // namespace

int main() {
    test_env_gating_and_summary();
    test_dd5b80_edge_cases();
    test_soa_cache_and_dirty_versions();
    test_da4370_gate_blocked_mask_and_dirty_pool();
    test_pack_reservation();
    test_pack_frame_pool_and_shadow();
    test_multithreaded_parallel_pack_pool();
    std::puts("state_trades_soa_test PASS");
    return 0;
}
