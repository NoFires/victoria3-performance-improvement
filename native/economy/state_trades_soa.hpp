#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace v3::state_trades_soa {

// Victoria 3 1.15.3 RVAs & verified offsets (base 0x140000000).
constexpr std::uintptr_t kRvaUpdateCapAndUsed = 0xdd7670u;
constexpr std::uintptr_t kRvaCalcTradeUsed = 0xdd5b80u;
constexpr std::uintptr_t kRvaBatch1CapCall = 0xdd70d1u;
constexpr std::uintptr_t kRvaSerialCapCall = 0xda600bu;
constexpr std::uintptr_t kRetSerialCapSite = 0xda6010u;
constexpr std::uintptr_t kRvaMpFlag = 0x5c9d578u;

constexpr std::size_t kStateTradeCapOff = 0x1dd0u;
constexpr std::size_t kStateTradeUsedOff = 0x1dd4u;
constexpr std::size_t kStateTradeValsOff = 0x1e08u;
constexpr std::size_t kStateTradeBitsOff = 0x1e20u;

// Verified 24-byte signatures and exact call sites for Victoria 3 1.15.3.
inline constexpr char kSigDd7670[] =
    "\x40\x53\x48\x83\xec\x20\x45\x33\xc0\x33\xd2\x48\x8b\xd9\xe8\x9d\xdc\xff\xff\x33\xd2\x89\x83\xd0";
inline constexpr char kSigDd5b80[] =
    "\x48\x8b\xc4\x48\x89\x50\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\xf8\xfe";
inline constexpr char kSigBatch1CapCall[] =
    "\xe8\x4a\xe2\xff\xff\x89\x86\xd0\x1d\x00\x00";
inline constexpr char kSigSerialCapCall[] =
    "\xe8\x60\x16\x03\x00";

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline bool gate_dd7670(bool enabled,
                        bool tripped,
                        std::uint8_t mp_flag,
                        std::uintptr_t ret_rva,
                        const unsigned char* state) noexcept {
    return enabled && !tripped && mp_flag <= 2u &&
           ret_rva == kRetSerialCapSite && state != nullptr;
}

// Exact replica of 0xdd5b80(state, 0) return value (0xdd5bc0..0xdd5c95, 0xdd617b).
// Reads uint64_t bits[2] at state+0x1e20 and const int64_t* vals at state+0x1e08.
// Uses wrapping two's-complement abs and signed 64x64->128 multiply by 0x29f16b11c6d1e109
// to match x64 `imul r8; sar rdx, 14; add r12, (rdx >> 63)` for every 64-bit bit pattern.
inline bool compute_dd5b80_zero_rdx(const unsigned char* state, std::int32_t& out_used) noexcept {
    out_used = 0;
    if (!state) return false;
    std::uint64_t bits[2]{};
    std::memcpy(bits, state + kStateTradeBitsOff, sizeof(bits));
    if ((bits[0] | bits[1]) == 0ULL) {
        out_used = 0;
        return true;
    }
    const std::int64_t* vals = nullptr;
    std::memcpy(&vals, state + kStateTradeValsOff, sizeof(vals));
    if (!vals) return false;

    std::uint64_t sum = 0ULL;
    for (std::size_t w = 0; w < 2u; ++w) {
        std::uint64_t word = bits[w];
        while (word != 0ULL) {
            const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
            word &= (word - 1ULL);
            const std::size_t idx = w * 64u + bit;
            std::uint64_t raw = static_cast<std::uint64_t>(vals[idx]);
            if ((raw >> 63) != 0ULL) raw = 0ULL - raw;
            sum += raw;
        }
    }

    constexpr std::int64_t kMagic = 0x29f16b11c6d1e109LL;
    const __int128 prod = static_cast<__int128>(static_cast<std::int64_t>(sum)) *
                          static_cast<__int128>(kMagic);
    std::int64_t q = static_cast<std::int64_t>(static_cast<unsigned __int128>(prod) >> 64) >> 14;
    q += static_cast<std::int64_t>(static_cast<std::uint64_t>(q) >> 63);
    out_used = static_cast<std::int32_t>(static_cast<std::uint32_t>(q));
    return true;
}

inline constexpr std::uint32_t kDiffCap = 1u << 0;
inline constexpr std::uint32_t kDiffUsed = 1u << 1;

inline std::uint32_t compare_cap_used(std::int32_t fast_cap, std::int32_t fast_used,
                                      std::int32_t ref_cap, std::int32_t ref_used) noexcept {
    std::uint32_t mask = 0u;
    if (fast_cap != ref_cap) mask |= kDiffCap;
    if (fast_used != ref_used) mask |= kDiffUsed;
    return mask;
}

// ---------------------------------------------------------------------------
// Submodule B: Project Alice-style task-local Shadow SoA + 3D dirty cache
// for deterministic (state_id, good_id, is_import) -> profit reuse (<=128 goods).
// Zero static BSS; caller allocates and calls reset() per UpdateStateTrades round.
// ---------------------------------------------------------------------------

struct MktAllowedMask {
    std::uint64_t lo = 0ULL;
    std::uint64_t hi = 0ULL;

    void clear() noexcept { lo = hi = 0ULL; }
    void set(std::uint16_t good_id, bool allowed) noexcept {
        if (good_id >= 128u) return;
        std::uint64_t& w = (good_id < 64u) ? lo : hi;
        const std::uint64_t bit = 1ULL << (good_id & 63u);
        if (allowed) w |= bit;
        else w &= ~bit;
    }
    bool test(std::uint16_t good_id) const noexcept {
        if (good_id >= 128u) return false;
        const std::uint64_t w = (good_id < 64u) ? lo : hi;
        return (w & (1ULL << (good_id & 63u))) != 0ULL;
    }
};

class StateTradesSoaCache {
public:
    static constexpr std::size_t kMaxGoods = 128u;
    static constexpr std::size_t kDefaultProfitSlots = 4096u;
    static constexpr std::size_t kMaxProfitSlots = 65536u;
    static constexpr std::size_t kMaxMarkets = 1024u;
    static constexpr std::size_t kMaxStates = 16384u;

    struct Entry {
        std::uint64_t epoch = 0;
        std::uint32_t state_id = 0;
        std::uint32_t mkt_idx = 0;
        std::uint32_t world_ver = 0;
        std::uint32_t mkt_ver = 0;
        std::uint32_t state_ver = 0;
        std::uint16_t good_id = 0;
        std::uint8_t is_import = 0;
        std::uint8_t valid = 0;
        std::int64_t profit = 0;
    };

    explicit StateTradesSoaCache(std::size_t slot_count = kDefaultProfitSlots) {
        if (slot_count < 16u || slot_count > kMaxProfitSlots || (slot_count & (slot_count - 1u)) != 0u) {
            slot_count = kDefaultProfitSlots;
        }
        slot_mask_ = slot_count - 1u;
        entries_.resize(slot_count);
    }

    bool reset(std::size_t market_count, std::size_t state_count) noexcept {
        if (market_count > kMaxMarkets || state_count > kMaxStates) {
            active_ = false;
            return false;
        }
        try {
            market_count_ = market_count;
            state_count_ = state_count;
            world_good_ver_.fill(1u);
            mkt_allowed_.resize(market_count);
            for (auto& m : mkt_allowed_) m.clear();
            mkt_good_ver_.assign(market_count * kMaxGoods, 1u);
            state_ver_.assign(state_count, 1u);
            if (++epoch_ == 0ULL) {
                epoch_ = 1ULL;
                for (auto& e : entries_) e.valid = 0u;
            }
            active_ = true;
            return true;
        } catch (...) {
            active_ = false;
            return false;
        }
    }

    void set_market_allowed(std::size_t mkt_idx, std::uint16_t good_id, bool allowed) noexcept {
        if (!active_ || mkt_idx >= market_count_ || good_id >= kMaxGoods) return;
        mkt_allowed_[mkt_idx].set(good_id, allowed);
    }

    bool is_market_allowed(std::size_t mkt_idx, std::uint16_t good_id) const noexcept {
        if (!active_ || mkt_idx >= market_count_ || good_id >= kMaxGoods) return false;
        return mkt_allowed_[mkt_idx].test(good_id);
    }

    void mark_world_good_dirty(std::uint16_t good_id) noexcept {
        if (!active_ || good_id >= kMaxGoods) return;
        bump_version(world_good_ver_[good_id]);
        ++invalidations_;
    }

    void mark_market_good_dirty(std::size_t mkt_idx, std::uint16_t good_id) noexcept {
        if (!active_ || mkt_idx >= market_count_ || good_id >= kMaxGoods) return;
        bump_version(mkt_good_ver_[mkt_idx * kMaxGoods + good_id]);
        ++invalidations_;
    }

    void mark_state_dirty(std::size_t state_idx) noexcept {
        if (!active_ || state_idx >= state_count_) return;
        bump_version(state_ver_[state_idx]);
        ++invalidations_;
    }

    bool lookup(std::size_t state_idx,
                std::uint32_t state_id,
                std::size_t mkt_idx,
                std::uint16_t good_id,
                std::uint8_t is_import,
                std::int64_t& out_profit) noexcept {
        if (!active_ || state_idx >= state_count_ || mkt_idx >= market_count_ ||
            good_id >= kMaxGoods || is_import > 1u) {
            ++misses_;
            return false;
        }
        const Entry& e = entries_[hash_key(state_id, good_id, is_import) & slot_mask_];
        if (e.valid &&
            e.epoch == epoch_ &&
            e.state_id == state_id &&
            e.mkt_idx == static_cast<std::uint32_t>(mkt_idx) &&
            e.good_id == good_id &&
            e.is_import == is_import &&
            e.world_ver == world_good_ver_[good_id] &&
            e.mkt_ver == mkt_good_ver_[mkt_idx * kMaxGoods + good_id] &&
            e.state_ver == state_ver_[state_idx]) {
            out_profit = e.profit;
            ++hits_;
            return true;
        }
        ++misses_;
        return false;
    }

    bool store(std::size_t state_idx,
               std::uint32_t state_id,
               std::size_t mkt_idx,
               std::uint16_t good_id,
               std::uint8_t is_import,
               std::int64_t profit) noexcept {
        if (!active_ || state_idx >= state_count_ || mkt_idx >= market_count_ ||
            good_id >= kMaxGoods || is_import > 1u) {
            return false;
        }
        Entry& e = entries_[hash_key(state_id, good_id, is_import) & slot_mask_];
        e.epoch = epoch_;
        e.state_id = state_id;
        e.mkt_idx = static_cast<std::uint32_t>(mkt_idx);
        e.world_ver = world_good_ver_[good_id];
        e.mkt_ver = mkt_good_ver_[mkt_idx * kMaxGoods + good_id];
        e.state_ver = state_ver_[state_idx];
        e.good_id = good_id;
        e.is_import = is_import;
        e.valid = 1u;
        e.profit = profit;
        ++stores_;
        return true;
    }

    void reset_counters() noexcept {
        hits_ = misses_ = stores_ = invalidations_ = 0ULL;
    }

    std::size_t capacity() const noexcept { return entries_.size(); }
    std::uint64_t epoch() const noexcept { return epoch_; }
    bool active() const noexcept { return active_; }
    unsigned long long hits() const noexcept { return hits_; }
    unsigned long long misses() const noexcept { return misses_; }
    unsigned long long stores() const noexcept { return stores_; }
    unsigned long long invalidations() const noexcept { return invalidations_; }

private:
    static std::size_t hash_key(std::uint32_t state_id,
                                std::uint16_t good_id,
                                std::uint8_t is_import) noexcept {
        std::uint64_t h = (static_cast<std::uint64_t>(state_id) << 16) ^
                          (static_cast<std::uint64_t>(good_id) << 1) ^
                          static_cast<std::uint64_t>(is_import);
        h ^= h >> 30;
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27;
        h *= 0x94d049bb133111ebULL;
        h ^= h >> 31;
        return static_cast<std::size_t>(h);
    }

    void bump_version(std::uint32_t& v) noexcept {
        if (v == UINT32_MAX) {
            if (++epoch_ == 0ULL) {
                epoch_ = 1ULL;
                for (auto& e : entries_) e.valid = 0u;
            }
            v = 1u;
        } else {
            ++v;
        }
    }

    std::vector<Entry> entries_;
    std::size_t slot_mask_ = 0u;
    std::array<std::uint32_t, kMaxGoods> world_good_ver_{};
    std::vector<MktAllowedMask> mkt_allowed_;
    std::vector<std::uint32_t> mkt_good_ver_;
    std::vector<std::uint32_t> state_ver_;
    std::size_t market_count_ = 0u;
    std::size_t state_count_ = 0u;
    std::uint64_t epoch_ = 0ULL;
    bool active_ = false;
    unsigned long long hits_ = 0ULL;
    unsigned long long misses_ = 0ULL;
    unsigned long long stores_ = 0ULL;
    unsigned long long invalidations_ = 0ULL;
};

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow, unsigned tripped,
                                  unsigned long long calls,
                                  unsigned long long fallbacks,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches,
                                  std::uint32_t first_diff_mask) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[state_trades_soa] enabled=%u shadow=%u tripped=%u calls=%llu fallbacks=%llu "
        "shadow_checked=%llu shadow_mismatches=%llu diff_mask=0x%x\n",
        enabled, shadow, tripped, calls, fallbacks,
        shadow_checked, shadow_mismatches, first_diff_mask);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable);
std::size_t summary(char* buf, std::size_t cap);

} // namespace v3::state_trades_soa
