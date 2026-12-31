#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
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

    char buf[256]{};
    const std::size_t n = format_summary(buf, sizeof(buf), 1u, 1u, 1u, 100ULL, 3ULL, 50ULL, 1ULL, kDiffCap);
    assert(n > 0);
    assert(std::strcmp(
        buf,
        "[state_trades_soa] enabled=1 shadow=1 tripped=1 calls=100 fallbacks=3 "
        "shadow_checked=50 shadow_mismatches=1 diff_mask=0x1\n") == 0);
    assert(format_summary(buf, 8, 1u, 0u, 0u, 0ULL, 0ULL, 0ULL, 0ULL, 0u) == 0);
    assert(buf[0] == '\0');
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

    // Store & hit.
    std::int64_t p = 0;
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, p));
    assert(cache.store(1u, 101u, 0u, 5u, 0u, 420000LL));
    assert(cache.lookup(1u, 101u, 0u, 5u, 0u, p) && p == 420000LL);
    // Direction and state_id/mkt_idx isolation.
    assert(!cache.lookup(1u, 101u, 0u, 5u, 1u, p));
    assert(!cache.lookup(1u, 102u, 0u, 5u, 0u, p));
    assert(!cache.lookup(1u, 101u, 1u, 5u, 0u, p));
    // Another entry on same state & different good stays valid when good 5 dirtied.
    assert(cache.store(1u, 101u, 0u, 6u, 0u, 990000LL));
    assert(cache.store(2u, 202u, 1u, 5u, 0u, 770000LL));

    // 1) World good dirty invalidates good 5 across all markets/states, leaves good 6 intact.
    cache.mark_world_good_dirty(5u);
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, p));
    assert(!cache.lookup(2u, 202u, 1u, 5u, 0u, p));
    assert(cache.lookup(1u, 101u, 0u, 6u, 0u, p) && p == 990000LL);

    // 2) Market-good dirty invalidates only (mkt 0, good 5), leaves (mkt 1, good 5) intact.
    assert(cache.store(1u, 101u, 0u, 5u, 0u, 510000LL));
    assert(cache.store(2u, 202u, 1u, 5u, 0u, 520000LL));
    cache.mark_market_good_dirty(0u, 5u);
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, p));
    assert(cache.lookup(2u, 202u, 1u, 5u, 0u, p) && p == 520000LL);

    // 3) State dirty invalidates only state 2, leaves state 1 intact.
    assert(cache.store(1u, 101u, 0u, 5u, 0u, 610000LL));
    cache.mark_state_dirty(2u);
    assert(!cache.lookup(2u, 202u, 1u, 5u, 0u, p));
    assert(cache.lookup(1u, 101u, 0u, 5u, 0u, p) && p == 610000LL);

    // 4) Per-round reset bumps epoch and clears masks/entries cleanly.
    const std::uint64_t prev_epoch = cache.epoch();
    assert(cache.reset(4u, 8u));
    assert(cache.epoch() == prev_epoch + 1ULL);
    assert(!cache.is_market_allowed(0u, 127u));
    assert(!cache.lookup(1u, 101u, 0u, 5u, 0u, p));
    assert(cache.hits() > 0ULL && cache.misses() > 0ULL &&
           cache.stores() > 0ULL && cache.invalidations() == 3ULL);
}

} // namespace

int main() {
    test_env_gating_and_summary();
    test_dd5b80_edge_cases();
    test_soa_cache_and_dirty_versions();
    std::puts("state_trades_soa_test PASS");
    return 0;
}
