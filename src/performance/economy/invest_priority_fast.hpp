#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "market_delta_fast.hpp"
#include "../scheduling/mp_state.hpp"

namespace v3::invest_priority_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaSetPriorities = 0x166b2d0u;
constexpr std::uintptr_t kRvaCallerA = 0x166b205u;
constexpr std::uintptr_t kRvaRetA = 0x166b20au;
constexpr std::uintptr_t kRvaCallerB = 0x166b23fu;
constexpr std::uintptr_t kRvaRetB = 0x166b244u;

// Precompute callees (18 + 2 helpers)
constexpr std::uintptr_t kRvaResolveState = 0x0735760u;
constexpr std::uintptr_t kRvaBuildingEval = 0x1868f70u;
constexpr std::uintptr_t kRvaMapLookup = 0x0850830u;
constexpr std::uintptr_t kRvaCountryCanBuild = 0x0929a10u;
constexpr std::uintptr_t kRvaStateAllow = 0x0ddad80u;
constexpr std::uintptr_t kRvaStateAllowAuto = 0x0dd0820u;
constexpr std::uintptr_t kRvaCandCheck = 0x166acd0u;
constexpr std::uintptr_t kRvaScopeQuery = 0x08c9120u;
constexpr std::uintptr_t kRvaGetBuilding = 0x0ddae80u;
constexpr std::uintptr_t kRvaPrepA = 0x166c8c0u;
constexpr std::uintptr_t kRvaPrepB = 0x166ca70u;
constexpr std::uintptr_t kRvaGetOwnerMode = 0x166e220u;
constexpr std::uintptr_t kRvaBuildingCheck = 0x0a3f540u;
constexpr std::uintptr_t kRvaModeCheck = 0x166d010u;
constexpr std::uintptr_t kRvaSpanInitA = 0x0c90920u;
constexpr std::uintptr_t kRvaSpanInitB = 0x0c862b0u;
constexpr std::uintptr_t kRvaCalcEval = 0x164d390u;
constexpr std::uintptr_t kRvaDestroySpan = 0x0864520u;
constexpr std::uintptr_t kRvaArrayInit = 0x067c340u;
constexpr std::uintptr_t kRvaArrayClear = 0x07a6150u;

// Commit callees (5)
constexpr std::uintptr_t kRvaResolveSub = 0x16685c0u;
constexpr std::uintptr_t kRvaCommitGate = 0x1761840u;
constexpr std::uintptr_t kRvaResolveCountry = 0x0735ba0u;
constexpr std::uintptr_t kRvaCountryRelCheck = 0x09411a0u;
constexpr std::uintptr_t kRvaResolveMarket = 0x09895b0u;

// Data / vtable RVAs
constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;
constexpr std::uintptr_t kRvaScopeVtblA = 0x46e0d80u;
constexpr std::uintptr_t kRvaScopeVtblB = 0x46de1a0u;
constexpr std::uintptr_t kRvaEvalVtbl = 0x479cfb0u;
constexpr std::uintptr_t kRvaDefaultBuilding = 0x5ca7cb8u;
constexpr std::uintptr_t kRvaDefaultAlloc = 0x5c3fa80u;
constexpr std::uintptr_t kRvaEmptyFallback = 0x5caa590u;
constexpr std::uintptr_t kRvaDefaultKey16 = 0x5439fecu;
constexpr std::uintptr_t kRvaHomeThreshold = 0x5c43728u;
constexpr std::uintptr_t kRvaMultMode0False = 0x5c45338u;
constexpr std::uintptr_t kRvaMultMode0True = 0x5c45330u;
constexpr std::uintptr_t kRvaMultMode1False = 0x5c453c0u;
constexpr std::uintptr_t kRvaMultMode1True = 0x5c45320u;
constexpr std::uintptr_t kRvaMultGateFalse = 0x5c42ae8u;
constexpr std::uintptr_t kRvaMultStateFlagFalse = 0x5c43ba0u;
constexpr std::uintptr_t kRvaMultStateFlagTrue = 0x5c42f68u;
constexpr std::uintptr_t kRvaMode1ClampMax = 0x5c440e8u;
constexpr std::uintptr_t kRvaMode1ClampCoeff = 0x5c42c40u;
constexpr std::uintptr_t kRvaModePrngCoeff = 0x5c440d8u;
constexpr std::uintptr_t kRvaMode0SameCountry = 0x5c43860u;
constexpr std::uintptr_t kRvaMode0RelCountry = 0x5c429f8u;
constexpr std::uintptr_t kRvaModePrngSigA = 0x166d0a9u;
constexpr std::uintptr_t kRvaModePrngSigB = 0x166d1c0u;

constexpr std::int32_t kDefaultMinStates = 64;
constexpr std::int32_t kMinAllowedStates = 8;
constexpr std::int32_t kMaxStates = 512;
constexpr unsigned kMaxHelpers = 6;
constexpr std::int32_t kChunkStates = 4;
constexpr std::size_t kCandCloneSize = 0xa0u;
constexpr std::size_t kEvalResultSize = 0x4au;
constexpr std::size_t kScopeBytes = 24u;
constexpr std::int64_t kFixedOne = 100000LL;

// Split the last four states per worker so one late claim cannot hold the whole batch.
struct StateChunk { int begin, end; };
constexpr StateChunk state_chunk(int ticket, int count, unsigned workers) noexcept {
    const int wide = count / kChunkStates - static_cast<int>(workers);
    if (ticket < wide) return {ticket * kChunkStates, (ticket + 1) * kChunkStates};
    const int first = ticket + (wide > 0 ? wide * (kChunkStates - 1) : 0);
    return {first, first + 1};
}

// Under the dispatch lock, each eligible helper can enter once per generation.
struct HelperAdmission {
    unsigned pending{};
    bool enter() noexcept {
        if (!pending) return false;
        --pending;
        return true;
    }
    unsigned close() noexcept {
        const auto skipped = pending;
        pending = 0;
        return skipped;
    }
};

constexpr std::size_t kCountryIdOff = 0x18u;
constexpr std::size_t kCountryMarketIdOff = 0x20u;
constexpr std::size_t kCountryStateIdsOff = 0xd90u;
constexpr std::size_t kCountryStateCountOff = 0xd9cu;
constexpr std::size_t kCountryMapContainerOff = 0xa28u;
constexpr std::size_t kStateIdOff = 0x08u;
constexpr std::size_t kStateOwnerIdOff = 0xeb0u;
constexpr std::size_t kStateFlag1230Off = 0x1230u;
constexpr std::size_t kBuildingLevelOff = 0xe8u;
constexpr std::size_t kBuildingSpanPtrOff = 0x1e8u;
constexpr std::size_t kBuildingSpanCountOff = 0x1f4u;
constexpr std::size_t kCandStateIdOff = 0x08u;
constexpr std::size_t kCandBuildingTypeOff = 0x10u;
constexpr std::size_t kCandScopeOff = 0x18u;
constexpr std::size_t kCandScoreOff = 0x38u;
constexpr std::size_t kCandField50Off = 0x50u;
constexpr std::size_t kCandField58Off = 0x58u;
constexpr std::size_t kCandField60Off = 0x60u;
constexpr std::size_t kCandField75Off = 0x75u;
constexpr std::size_t kCandField76Off = 0x76u;
constexpr std::size_t kCandFlag81Off = 0x81u;
constexpr std::size_t kCandModeOff = 0x84u;

struct PriorityCtx {
    unsigned char* cand = nullptr;          // +0x00
    unsigned char* owner_country = nullptr; // +0x08
    std::uint32_t* rng_p10 = nullptr;       // +0x10
    void* p18 = nullptr;                    // +0x18
    void* p20 = nullptr;                    // +0x20
    std::uint8_t* has_any_out = nullptr;    // +0x28
    std::int64_t* threshold_out = nullptr;  // +0x30
};
static_assert(sizeof(PriorityCtx) == 0x38);

constexpr std::int64_t kModePrngMaxScaled = 99999LL * 100LL; // 9,999,900 (max value of (r % 100000) * 100)

// Exact branch classification for 0x166d1a4..0x166d1c7 (`scaled <= mode_threshold`):
// - `mode_threshold < 0`: `scaled >= 0 > mode_threshold`, always picks eval_mode 1 (prune mode 2).
// - `mode_threshold >= 9,999,900`: `scaled <= 9,999,900 <= mode_threshold`, always picks eval_mode 2 (prune mode 1).
// - `0 <= mode_threshold <= 9,999,899`: both outcomes are reachable (including `== 0`, since `0 <= 0`).
// Note: Stage 2 must still consume one PRNG step via `pick_mode_from_prng` in all three cases.
enum class ModePrngBranch : std::uint8_t {
    both = 0,
    only_mode1 = 1,
    only_mode2 = 2,
};

inline constexpr ModePrngBranch classify_mode_prng_branch(std::int64_t mode_threshold) noexcept {
    if (mode_threshold < 0LL) return ModePrngBranch::only_mode1;
    if (mode_threshold >= kModePrngMaxScaled) return ModePrngBranch::only_mode2;
    return ModePrngBranch::both;
}

struct EvalSlot {
    std::uint8_t ready = 0;
    std::uint8_t computed = 0;
    std::uint8_t pass_if_b81 = 0;
    std::uint8_t needs_mode_prng = 0;
    std::uint8_t mode_branch = 0; // ModePrngBranch when needs_mode_prng != 0
    std::int32_t eval_mode = 0;
    std::int64_t mode_threshold = 0;
    unsigned char* state = nullptr;
    unsigned char* building = nullptr;
    std::uint32_t cand_state_id = 0;
    std::uint8_t cand_scope[kScopeBytes]{};
    std::uint8_t eval_result[kEvalResultSize]{};
    std::uint8_t eval_result_alt[kEvalResultSize]{}; // eval_mode == 2 when needs_mode_prng == 1
};

inline bool slots_equal(const EvalSlot& a, const EvalSlot& b) noexcept {
    if (a.ready != b.ready) return false;
    if (a.ready == 0) return true;
    if (a.pass_if_b81 != b.pass_if_b81 ||
        a.needs_mode_prng != b.needs_mode_prng ||
        a.mode_branch != b.mode_branch ||
        a.eval_mode != b.eval_mode ||
        a.mode_threshold != b.mode_threshold ||
        a.state != b.state ||
        a.building != b.building ||
        a.cand_state_id != b.cand_state_id ||
        std::memcmp(a.cand_scope, b.cand_scope, kScopeBytes) != 0) {
        return false;
    }
    if (a.needs_mode_prng == 0) {
        return std::memcmp(a.eval_result, b.eval_result, kEvalResultSize) == 0;
    }
    const auto branch = static_cast<ModePrngBranch>(a.mode_branch);
    if (branch == ModePrngBranch::only_mode1) {
        return std::memcmp(a.eval_result, b.eval_result, kEvalResultSize) == 0;
    }
    if (branch == ModePrngBranch::only_mode2) {
        return std::memcmp(a.eval_result_alt, b.eval_result_alt, kEvalResultSize) == 0;
    }
    return std::memcmp(a.eval_result, b.eval_result, kEvalResultSize) == 0 &&
           std::memcmp(a.eval_result_alt, b.eval_result_alt, kEvalResultSize) == 0;
}

// Compares all defined bytes of cand[0x00..0x8f], skipping only the 11 uninitialized stack
// padding bytes copied by vanilla 0x166b443..0x166b469 (0x24..0x27 and 0x29..0x2f).
inline bool cand_outputs_equal(const unsigned char* a, const unsigned char* b) noexcept {
    if (a == nullptr || b == nullptr) return false;
    return std::memcmp(a + 0x00, b + 0x00, 0x24u) == 0 &&
           a[0x28] == b[0x28] &&
           std::memcmp(a + 0x30, b + 0x30, 0x60u) == 0;
}

inline bool slot_passes_flag81(std::uint8_t cur_flag_81, std::uint8_t pass_if_b81) noexcept {
    return cur_flag_81 == 0u || pass_if_b81 != 0u;
}

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline std::int32_t parse_min_states_env(const char* value) noexcept {
    if (value == nullptr || value[0] == '\0') return kDefaultMinStates;
    std::int64_t acc = 0;
    for (std::size_t i = 0; value[i] != '\0'; ++i) {
        const char ch = value[i];
        if (ch < '0' || ch > '9') return kDefaultMinStates;
        acc = acc * 10 + (ch - '0');
        if (acc > kMaxStates) return kDefaultMinStates;
    }
    if (acc < kMinAllowedStates || acc > kMaxStates) return kDefaultMinStates;
    return static_cast<std::int32_t>(acc);
}

inline bool eligible(std::uint8_t mp_role, const unsigned char* cand,
                     std::int32_t state_count, const void* state_ids,
                     std::int32_t min_states) noexcept {
    // Keep the engine's RNG-consuming evaluation in multiplayer until both peers pass a full run.
    if (mp_role != 0 || cand == nullptr || state_ids == nullptr) return false;
    if (state_count < min_states || state_count > kMaxStates) return false;
    const auto mode = market_delta_fast::load_pod<std::int32_t>(cand + kCandModeOff);
    const auto flag_81 = cand[kCandFlag81Off];
    return mode == 1 && flag_81 == 0;
}

struct BusyGuard {
    std::atomic<std::uint8_t>& flag;
    bool owned = false;

    explicit BusyGuard(std::atomic<std::uint8_t>& f) noexcept
        : flag(f), owned(f.exchange(1u, std::memory_order_acquire) == 0u) {}

    ~BusyGuard() noexcept {
        if (owned) flag.store(0u, std::memory_order_release);
    }

    bool acquired() const noexcept { return owned; }

    BusyGuard(const BusyGuard&) = delete;
    BusyGuard& operator=(const BusyGuard&) = delete;
};

// Exact replica of PRNG step at 0x166bfcb..0x166c00d, 0x166c244..0x166c286, 0x166c4c1..0x166c507.
inline std::uint32_t prng_next_u32(std::uint32_t* rng) noexcept {
    const std::uint32_t idx = rng[0];
    const std::uint32_t base_seed = rng[1];
    std::uint32_t x = base_seed - idx * 0x4ad685b3u;
    x ^= x >> 8;
    x += 0x68e31da4u;
    x ^= x << 8;
    x *= 0x1b56c4e9u;
    x ^= x >> 8;
    const std::uint32_t y = x * 0x92d68ca2u;
    rng[0] = idx + 1u;
    return y ^ (y >> 8);
}

// Exact replica of 0x166c00f..0x166c1b4 and 0x166c288..0x166c313:
// 100000 + fixed_mul_100k(threshold, (prng_next_u32(rng) & 0x7fffffff) % 100000).
inline std::int64_t prng_jitter_factor(std::uint32_t* rng, std::int64_t threshold) noexcept {
    const auto r = static_cast<std::int64_t>((prng_next_u32(rng) & 0x7fffffffu) % 100000u);
    const std::int64_t prod = market_delta_fast::fixed_mul_100k(threshold, r);
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(prod) + static_cast<std::uint64_t>(kFixedOne));
}

// Exact replica of 0x166d0a9..0x166d156: fixed_mul_100k(100000 - eval_val, coeff).
inline std::int64_t calc_mode_prng_threshold(std::int64_t eval_val, std::int64_t coeff) noexcept {
    const std::int64_t rem = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(kFixedOne) - static_cast<std::uint64_t>(eval_val));
    return market_delta_fast::fixed_mul_100k(rem, coeff);
}

// Exact replica of 0x166d156..0x166d1c7: returns true for eval_mode == 2, false for eval_mode == 1.
inline bool pick_mode_from_prng(std::uint32_t* rng, std::int64_t mode_threshold) noexcept {
    const auto r = static_cast<std::int64_t>((prng_next_u32(rng) & 0x7fffffffu) % 100000u);
    const auto scaled = static_cast<std::int64_t>(static_cast<std::uint64_t>(r) * 100ULL);
    return scaled <= mode_threshold;
}

// Exact replica of 0x166bd5d..0x166befb (mode == 1, same-country market multiplier).
inline std::int64_t calc_score_clamp_mult(std::int64_t cur, std::int64_t prev,
                                          std::int64_t coeff, std::int64_t max_mult) noexcept {
    const std::int64_t c = (cur > 0) ? cur : 0LL;
    const std::int64_t p = (prev > 0) ? prev : 0LL;
    if (c <= p) return kFixedOne;
    if (p <= 0) return max_mult;
    const std::int64_t ratio = market_delta_fast::fixed_div_100k(c, p);
    const std::int64_t diff = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(ratio) - static_cast<std::uint64_t>(kFixedOne));
    const std::int64_t scaled = market_delta_fast::fixed_mul_100k(diff, coeff);
    std::int64_t mult = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(scaled) + static_cast<std::uint64_t>(kFixedOne));
    if (mult < kFixedOne) mult = kFixedOne;
    else if (mult > max_mult) mult = max_mult;
    return mult;
}

enum class CommitOutcome : std::uint8_t {
    win = 0,
    reject_restore,
    reject_keep, // Exact match for 0x166c4a3: jumps to 0x166c5c3 without restoring cand+0x08/+0x18..+0x2f.
};

struct CommitInputs {
    std::int32_t eval_mode = 0;
    std::int64_t score = 0;
    std::int64_t er_i50 = 0;    // er + 0x20 -> cand + 0x50
    std::int64_t er_i58 = 0;    // er + 0x28 -> cand + 0x58
    std::int64_t er_i60 = 0;    // er + 0x30 -> cand + 0x60
    std::uint8_t er_b45 = 0;    // er + 0x45 -> cand + 0x75
    std::uint8_t er_b46 = 0;    // er + 0x46 -> cand + 0x76
    std::uint8_t bad_home = 0;  // r10b (0x166b814..0x166b841)
    std::uint8_t has_any = 0;   // *ctx->has_any_out
    std::uint8_t bt_bit7 = 0;   // (bt[0x40] >> 7) & 1
    std::int64_t cand_score = 0;
    std::int64_t cand_i50 = 0;
    std::int64_t cand_i58 = 0;
    std::int64_t cand_i60 = 0;
    std::uint8_t cand_b75 = 0;
    std::uint8_t cand_b76 = 0;
    std::uint8_t cand_b81 = 0;
};

// Exact replica of 0x166c3f1..0x166c534.
inline CommitOutcome evaluate_commit_accept(const CommitInputs& in, std::uint32_t* rng) noexcept {
    if (in.er_b45 != 0 && in.cand_b75 == 0) {
        return CommitOutcome::win;
    }
    if (in.bad_home != 0 && in.has_any == 0 && in.bt_bit7 == 0 && in.er_i58 > 0) {
        return CommitOutcome::win;
    }

    bool compare_score = false;
    if (in.er_i58 > 0 && in.er_i60 < 0) {
        compare_score = true;
    } else if (in.er_b46 != 0 && (in.er_i50 <= 0 || in.er_i60 >= 0)) {
        compare_score = true;
    } else if (in.cand_i58 > 0 && in.cand_i60 < 0) {
        compare_score = true;
    } else if (in.cand_b76 != 0 && (in.cand_i50 <= 0 || in.cand_i60 >= 0)) {
        compare_score = true;
    } else if (in.cand_b81 != 0) {
        if (in.eval_mode == 2) compare_score = true;
        else return CommitOutcome::reject_keep;
    } else {
        if (in.eval_mode == 2) return CommitOutcome::win;
        compare_score = true;
    }

    (void)compare_score;
    if (in.score > in.cand_score) return CommitOutcome::win;
    if (in.score < in.cand_score) return CommitOutcome::reject_restore;
    return ((prng_next_u32(rng) & 1u) != 0u) ? CommitOutcome::win : CommitOutcome::reject_restore;
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow,
                                  unsigned long long calls, unsigned long long par_calls,
                                  unsigned long long par_states, unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches,
                                  unsigned long long pruned_mode1 = 0,
                                  unsigned long long pruned_mode2 = 0,
                                  unsigned long long both_evals = 0) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[diag_wave3] enabled=%u shadow=%u calls=%llu par_calls=%llu par_states=%llu "
        "shadow_checked=%llu shadow_mismatches=%llu "
        "pruned_mode1=%llu pruned_mode2=%llu both_evals=%llu\n",
        enabled, shadow, calls, par_calls, par_states, shadow_checked, shadow_mismatches,
        pruned_mode1, pruned_mode2, both_evals);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable);
#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap);
#endif

} // namespace v3::invest_priority_fast
