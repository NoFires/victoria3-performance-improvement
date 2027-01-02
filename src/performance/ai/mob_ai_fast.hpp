#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "ai_a39_fast.hpp"

namespace v3::mob_ai_fast {

// Verified Victoria 3 1.15.3 RVAs & call sites (base 0x140000000).
inline constexpr std::uintptr_t kRvaEvalMarketGoods = 0x15f5be0u;
inline constexpr std::uintptr_t kRvaGetMarketGood = 0xc8d1d0u;
inline constexpr std::uintptr_t kRvaCalcMarketPrice = 0xc8da50u;
inline constexpr std::uintptr_t kRvaExpandMap = 0x149e2b0u;
inline constexpr std::uintptr_t kRvaGetGoodsMgr = 0x7d0400u;

inline constexpr std::uintptr_t kRvaBuildMobGoods = 0x1541030u;
inline constexpr std::uintptr_t kRvaBuildMobGoodsBody = 0x1541048u;
inline constexpr std::uintptr_t kRvaAddUnitMobGoods = 0x1541310u;
inline constexpr std::uintptr_t kRvaCalcUnitMod = 0xa9c990u;
inline constexpr std::uintptr_t kRvaBreakdownCollapse = 0xcc9dc0u;
inline constexpr std::uintptr_t kRvaBuildOptGoods = 0x148c5c0u;
inline constexpr std::uintptr_t kRvaCalcUnitSupplyRatio = 0x148a380u;
inline constexpr std::uintptr_t kRvaGetUnitGoodsDef = 0x1546080u;
inline constexpr std::uintptr_t kRvaGetGoodsObj = 0xa9fe00u;
inline constexpr std::uintptr_t kRvaGetGlobalGame = 0x192b810u;
inline constexpr std::uintptr_t kRvaGetCountryById = 0x735ba0u;
inline constexpr std::uintptr_t kRvaGetStateById = 0x98bb30u;
inline constexpr std::uintptr_t kRvaGetUnitById = 0x9c6ad0u;
inline constexpr std::uintptr_t kRvaGetFormById = 0x80f450u;
inline constexpr std::uintptr_t kRvaGetFormModObj = 0x989b40u;
inline constexpr std::uintptr_t kRvaGetFormModRef = 0x153eac0u;
inline constexpr std::uintptr_t kRvaIsFormMob = 0x153d7d0u;
inline constexpr std::uintptr_t kRvaGetFormScaleFallback = 0x1532490u;
inline constexpr std::uintptr_t kRvaModTableLookup = 0x850830u;
inline constexpr std::uintptr_t kRvaTlsAccumActive = 0x158e1f0u;
inline constexpr std::uintptr_t kRvaInitAlloc = 0x67c340u;
inline constexpr std::uintptr_t kRvaMapVtbl = 0x46adbb8u;
inline constexpr std::uintptr_t kRvaWordModType = 0x543a0f8u;

inline constexpr std::uintptr_t kSiteCallExpand = 0x15f5ce4u;
inline constexpr std::uintptr_t kSiteCallGetMg = 0x15f5d2bu;
inline constexpr std::uintptr_t kSiteCallCalcPrice = 0x15f5d4cu;

// 0x1541030 caller return addresses that discard bd[]. 0x15425fb keeps bd[].
inline constexpr std::uintptr_t kRetBmg5e90 = 0x15f5faeu;
inline constexpr std::uintptr_t kRetBmg7010_1 = 0x15f707bu;
inline constexpr std::uintptr_t kRetBmg7010_2 = 0x15f713eu;
inline constexpr std::uintptr_t kRetBmg7010_3 = 0x15f7edau;

inline constexpr char kSigEvalMarketGoods32[] =
    "\x48\x89\x5c\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55"
    "\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x90\xf7";
inline constexpr char kSigBuildMobGoodsBody24[] =
    "\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec\x00\x01\x00\x00\x41\x8b"
    "\xd9\x4d\x8b\xe0\x4c\x8b\xfa\x4c";
inline constexpr char kSigAddUnitMobGoods48[] =
    "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48"
    "\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57"
    "\x48\x8d\xac\x24\xe8\xed\xff\xff\xb8\x18\x13\x00\x00\xe8\x2e\x46";
inline constexpr char kSigCalcUnitMod32[] =
    "\x48\x8b\xc4\x48\x89\x58\x18\x48\x89\x50\x10\x48\x89\x48\x08\x55"
    "\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\xd8\xfe\xff";
inline constexpr char kSigBreakdownCollapse24[] =
    "\x40\x56\x57\x48\x83\xec\x18\x4c\x8b\x59\x10\x48\x8b\xfa\x48\x89"
    "\x5c\x24\x30\x49\x81\xc3\xa0\x86";
inline constexpr char kSigBuildOptGoods32[] =
    "\x48\x89\x5c\x24\x10\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41"
    "\x55\x41\x56\x41\x57\x48\x83\xec\x60\x48\x8b\xfa\x4c\x8b\xe1\x33";
inline constexpr char kSigCalcUnitSupplyRatio32[] =
    "\x4c\x8b\xdc\x45\x88\x43\x18\x53\x56\x57\x48\x83\xec\x40\x49\x8d"
    "\x43\x18\x49\xc7\x43\x08\x00\x00\x00\x00\x49\x89\x43\xc8\x48\x8d";
inline constexpr char kSigGetUnitGoodsDef24[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x40\x48\x8b\xf9\xe8\x6e\xc7"
    "\x28\xff\x48\x8b\x18\x48\x85\xdb";
inline constexpr char kSigGetGoodsObj24[] =
    "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x30\x48"
    "\x8b\xd9\x48\x83\xc1\x08\x48\x8b";
inline constexpr char kSigGetGlobalGame24[] =
    "\x48\x83\xec\x48\x48\x8b\x05\xfd\x73\x37\x04\x48\x85\xc0\x75\x37"
    "\x48\x8d\x05\x31\xcd\xea\x02\x48";
inline constexpr char kSigGetCountryById24[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0"
    "\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigGetStateById24[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x7d\x0a\x32\x05\x8b\x11\x48\x85\xc0"
    "\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigGetUnitById24[] =
    "\x48\x83\xec\x58\x48\x8b\x05\xc5\x55\x2e\x05\x8b\x11\x48\x85\xc0"
    "\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigGetFormById24[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x1d\xae\x49\x05\x8b\x11\x48\x85\xc0"
    "\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigGetFormModObj24[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x45\x22\x32\x05\x8b\x11\x48\x85\xc0"
    "\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigModTableLookup24[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\x59\x08\x4c\x8b"
    "\xd1\x48\x63\x59\x14\x48\x8b\xfa";
inline constexpr char kSigGetFormScaleFallback24[] =
    "\x48\x89\x5c\x24\x18\x55\x56\x41\x54\x41\x56\x41\x57\x48\x83\xec"
    "\x20\x48\x8b\x59\x50\x33\xed\x48";
inline constexpr char kSigWordModType7[] =
    "\x0f\xb7\x05\x82\x8c\xef\x03";

inline constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;
inline constexpr std::size_t kMgBufSize = 0x80u;
inline constexpr std::size_t kMgGoodPtrOff = 0x08u;
inline constexpr std::size_t kMgDemandOff = 0x28u;
inline constexpr std::size_t kMgSupplyOff = 0x30u;
inline constexpr std::size_t kMgExtraOff = 0x58u;
inline constexpr std::size_t kGoodsDbModWordsOff = 0x1048u;
inline constexpr std::size_t kUnitEntryStride = 0x28u;

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

// SP + MP (role 0..2); per-thread FLS price cache is scoped to UpdateAI epoch.
inline bool gate_15f5be0(bool enabled,
                         bool tripped,
                         std::uint8_t role,
                         const std::int64_t* out,
                         const unsigned char* market,
                         const v3::ai_a39_fast::GoodsMap50* map) noexcept {
    return enabled && !tripped && role <= 2u &&
           out != nullptr && market != nullptr && map != nullptr;
}

inline bool is_bmg_values_only_ret(std::uintptr_t ret_rva) noexcept {
    return ret_rva == kRetBmg5e90 ||
           ret_rva == kRetBmg7010_1 ||
           ret_rva == kRetBmg7010_2 ||
           ret_rva == kRetBmg7010_3;
}

// Exact replica of 0x15413b5..0x154146c signed fixed-point division (a * 100000 / b).
inline std::int64_t div_100k(std::int64_t a, std::int64_t b) noexcept {
    if (b == 0) return -1;
    if (static_cast<std::uint64_t>(a) + 0x53e2d6238da3ULL <= 0xa7c5ac471b46ULL) {
        return static_cast<std::int64_t>(
                   static_cast<std::uint64_t>(a) * 100000ULL) / b;
    }
    const std::int64_t abs_b = (b < 0)
        ? static_cast<std::int64_t>(0ULL - static_cast<std::uint64_t>(b))
        : b;
    if (abs_b >= 0x2540be400LL) {
        return a / v3::ai_a39_fast::dot_trunc_div_100k(b);
    }
    const std::int64_t q = v3::ai_a39_fast::dot_trunc_div_100k(a);
    const std::int64_t t = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(q) * 100000ULL);
    const std::int64_t rem_a = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(a) - static_cast<std::uint64_t>(t));
    const std::int64_t p1 = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(rem_a) * 100000ULL) / b;
    const std::int64_t p2 = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(t % b) * 100000ULL) / b;
    const std::int64_t p3 = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(t / b) * 100000ULL);
    return static_cast<std::int64_t>(
        static_cast<std::uint64_t>(p1) +
        static_cast<std::uint64_t>(p2) +
        static_cast<std::uint64_t>(p3));
}

// Exact FNV-1a-32 Robin-Hood ModTable lookup (0x850830; stride 0x18).
inline std::int64_t mod_lookup(const unsigned char* tbl, std::uint16_t key) noexcept {
    if (!tbl) return 0;
    const unsigned char* base = nullptr;
    std::int32_t mask = 0;
    std::memcpy(&base, tbl + 0x08u, sizeof(base));
    std::memcpy(&mask, tbl + 0x14u, sizeof(mask));
    if (!base || mask < 0) return 0;
    std::uint32_t h = (static_cast<std::uint32_t>(key & 0xffu) ^ 0x811c9dc5u) * 0x1000193u;
    h = (h ^ static_cast<std::uint32_t>((key >> 8) & 0xffu)) * 0x1000193u;
    const std::size_t slot = static_cast<std::size_t>(static_cast<std::int32_t>(h) & mask);
    const unsigned char* p = base + slot * 0x18u;
    for (std::uint32_t psl = 1u; p[4] >= psl; ++psl, p += 0x18u) {
        std::uint16_t cur_key = 0u;
        std::memcpy(&cur_key, p + 0x08u, sizeof(cur_key));
        if (cur_key == key) {
            std::int64_t val = 0;
            std::memcpy(&val, p + 0x10u, sizeof(val));
            return val;
        }
    }
    return 0;
}

// 0x0a9d11e: cmp [unit+0x28], 100000; jne skip_both_unit_and_form_mod.
inline std::int64_t select_form_mod_for_unit(std::int64_t u28,
                                             std::int64_t cached_f_mod) noexcept {
    return (u28 == 100000LL) ? cached_f_mod : 0;
}

// Exact 0xa9c990 + 0xcc9dc0 collapse: all 5 modifiers add into mult_sum (bd.mult_10),
// while add stays constant at 100000 (verified at 0xa9cbcd and all 4 edx=2 calls).
inline std::int64_t collapse_unit_mod(std::int64_t c_mod_val,
                                      std::int64_t s_mod_val,
                                      std::int64_t supply_term,
                                      std::int64_t unit_mod_val,
                                      std::int64_t form_mod_val) noexcept {
    std::int64_t mult_sum = static_cast<std::int64_t>(
        100000ULL +
        static_cast<std::uint64_t>(c_mod_val) +
        static_cast<std::uint64_t>(s_mod_val) +
        static_cast<std::uint64_t>(supply_term) +
        static_cast<std::uint64_t>(unit_mod_val) +
        static_cast<std::uint64_t>(form_mod_val));
    if (mult_sum < 0) mult_sum = 0;
    std::int64_t lhs = 100000LL;
    if (mult_sum != 0 && v3::ai_a39_fast::dot_mul_100k(100000LL, mult_sum) == 0) {
        lhs = 1LL;
        mult_sum = 100000LL;
    }
    return v3::ai_a39_fast::dot_mul_100k(
        v3::ai_a39_fast::dot_mul_100k(lhs, mult_sum), 100000LL);
}

// Add delta into vals[idx], maintaining bm[0..1] (treats unset bits as 0 and clears bit on 0).
inline void add_goods_val(std::int64_t (&vals)[128],
                          std::uint64_t (&bm)[2],
                          std::uint32_t idx,
                          std::int64_t delta) noexcept {
    if (delta == 0) return;
    const std::size_t word_idx = idx >> 6u;
    const std::uint64_t bit = 1ULL << (idx & 63u);
    const std::int64_t cur = ((bm[word_idx] & bit) != 0ULL) ? vals[idx] : 0;
    const std::uint64_t next_u =
        static_cast<std::uint64_t>(cur) + static_cast<std::uint64_t>(delta);
    const std::int64_t next = static_cast<std::int64_t>(next_u);
    vals[idx] = next;
    if (next == 0) {
        bm[word_idx] &= ~bit;
    } else {
        bm[word_idx] |= bit;
    }
}

inline bool mod_table_nonempty_hdr(const unsigned char* tbl) noexcept {
    if (!tbl) return false;
    const unsigned char* base = nullptr;
    std::int32_t mask = 0;
    std::memcpy(&base, tbl + 0x08u, sizeof(base));
    std::memcpy(&mask, tbl + 0x14u, sizeof(mask));
    return base != nullptr && mask >= 0;
}

inline bool has_any_override_table(const unsigned char* const* opts_arr,
                                   std::int32_t opts_cnt) noexcept {
    if (!opts_arr || opts_cnt <= 0) return false;
    for (std::int32_t k = 0; k < opts_cnt; ++k) {
        const unsigned char* opt = opts_arr[k];
        if (!opt) continue;
        const unsigned char* tbl = nullptr;
        std::memcpy(&tbl, opt + 0x370u, sizeof(tbl));
        if (mod_table_nonempty_hdr(tbl)) return true;
    }
    return false;
}

// Exact 0x148c5c0 + 0x149ec00 value-only step for one option.
// Returns false if any good hits an out-of-range index or missing metadata.
inline bool accumulate_option_goods_vals(const unsigned char* opt,
                                         const unsigned char* const* goods_arr,
                                         std::int32_t ng,
                                         const std::uint16_t* mod_words,
                                         std::int64_t scale,
                                         std::int64_t (&opt_vals)[128],
                                         std::uint64_t (&opt_bm)[2]) noexcept {
    if (!opt || !goods_arr || !mod_words || ng < 0 ||
        static_cast<std::size_t>(ng) > v3::ai_a39_fast::kMaxFastGoods) {
        return false;
    }
    const unsigned char* tbl = nullptr;
    std::memcpy(&tbl, opt + 0x368u, sizeof(tbl));
    if (!tbl) return false;
    if (ng == 0 || !mod_table_nonempty_hdr(tbl)) return true;
    for (std::int32_t i = 0; i < ng; ++i) {
        const unsigned char* good = goods_arr[i];
        if (!good) return false;
        std::int32_t idx = -1;
        std::memcpy(&idx, good + 0x10u, sizeof(idx));
        if (idx < 0 || static_cast<std::size_t>(idx) >= v3::ai_a39_fast::kMaxFastGoods) {
            return false;
        }
        const std::size_t base_off = static_cast<std::size_t>(idx) * 14u;
        const std::uint16_t w0 = mod_words[base_off];
        const std::uint16_t w1 = mod_words[base_off + 1u];
        // Verified at 0x148c683/0x148c6d9/0x148c92b: w0 == 0xffff yields rbx = 0, so v = 0.
        if (w0 == 0xffffu) continue;
        const std::int64_t base = mod_lookup(tbl, w0);
        // Verified at 0x148c7c5 -> 0x148c927: when w1 == 0xffff, v remains base (no mult).
        const std::int64_t v = (w1 == 0xffffu)
            ? base
            : v3::ai_a39_fast::dot_mul_100k(base, 100000LL + mod_lookup(tbl, w1));
        if (v != 0) {
            add_goods_val(opt_vals, opt_bm, static_cast<std::uint32_t>(idx),
                          v3::ai_a39_fast::dot_mul_100k(v, scale));
        }
    }
    return true;
}

// Per-formation lazy cache of dot_mul_100k(sum, scale) across units in Loop 2.
struct OverrideScaleCache {
    std::uint64_t checked[2];
    std::uint64_t active[2];
    std::int64_t scaled[128];
};

// Exact 0x15415f5..0x1541873 override loop with cross-unit lazy caching of (sum * scale).
inline void apply_unit_overrides_cached(std::int64_t (&u_vals)[128],
                                        std::uint64_t (&u_bm)[2],
                                        const std::uint16_t* mod_words,
                                        const unsigned char* const* opts_arr,
                                        std::int32_t opts_cnt,
                                        std::int64_t scale,
                                        std::int64_t r14,
                                        OverrideScaleCache& cache) noexcept {
    if (scale <= 0 || !opts_arr || opts_cnt <= 0) return;
    for (std::size_t w = 0; w < 2u; ++w) {
        std::uint64_t word = u_bm[w] & (~cache.checked[w] | cache.active[w]);
        while (word != 0ULL) {
            const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
            word &= (word - 1ULL);
            const std::uint64_t bit_mask = 1ULL << bit;
            const std::uint32_t idx = static_cast<std::uint32_t>(w * 64u + bit);
            if ((cache.checked[w] & bit_mask) == 0ULL) {
                cache.checked[w] |= bit_mask;
                const std::uint16_t w1 = mod_words[static_cast<std::size_t>(idx) * 14u + 1u];
                if (w1 == 0xffffu) continue;
                std::int64_t sum = 0;
                for (std::int32_t k = 0; k < opts_cnt; ++k) {
                    const unsigned char* opt = opts_arr[k];
                    if (!opt) continue;
                    const unsigned char* tbl = nullptr;
                    std::memcpy(&tbl, opt + 0x370u, sizeof(tbl));
                    sum = static_cast<std::int64_t>(
                        static_cast<std::uint64_t>(sum) +
                        static_cast<std::uint64_t>(mod_lookup(tbl, w1)));
                }
                if (sum == 0) continue;
                cache.scaled[idx] = v3::ai_a39_fast::dot_mul_100k(sum, scale);
                cache.active[w] |= bit_mask;
            }
            const std::int64_t factor =
                100000LL + v3::ai_a39_fast::dot_mul_100k(cache.scaled[idx], r14);
            std::int64_t nv = v3::ai_a39_fast::dot_mul_100k(u_vals[idx], factor);
            if (nv < 0) nv = 0;
            u_vals[idx] = nv;
            if (nv == 0) {
                u_bm[w] &= ~bit_mask;
            }
        }
    }
}

// Exact 0x15415f5..0x1541873 override loop for one unit.
inline void apply_unit_overrides(std::int64_t (&u_vals)[128],
                                 std::uint64_t (&u_bm)[2],
                                 const std::uint16_t* mod_words,
                                 const unsigned char* const* opts_arr,
                                 std::int32_t opts_cnt,
                                 std::int64_t scale,
                                 std::int64_t r14) noexcept {
    OverrideScaleCache cache;
    cache.checked[0] = 0ULL;
    cache.checked[1] = 0ULL;
    cache.active[0] = 0ULL;
    cache.active[1] = 0ULL;
    apply_unit_overrides_cached(u_vals, u_bm, mod_words, opts_arr, opts_cnt, scale, r14, cache);
}

inline std::size_t hash_price_key(const unsigned char* market,
                                  std::uint32_t good_idx) noexcept {
    std::uint64_t h = v3::ai_a39_fast::mix64(reinterpret_cast<std::uintptr_t>(market));
    h = v3::ai_a39_fast::mix64(h ^ static_cast<std::uint64_t>(good_idx));
    return static_cast<std::size_t>(h);
}

// Per-worker 512-set 2-way FLS cache (O(1) UpdateAI epoch invalidation, zero heap realloc).
struct MarketPriceCache {
    static constexpr std::size_t kSets = 512u;
    static constexpr std::size_t kMask = kSets - 1u;

    struct Slot {
        std::uint64_t epoch;
        const unsigned char* market;
        std::int64_t price;
        std::uint32_t good_idx;
        std::uint8_t valid;
        std::uint8_t pad[3];
    };
    static_assert(sizeof(Slot) == 32u);

    Slot ways[kSets][2];
    std::uint8_t next_victim[kSets];

    bool lookup(std::uint64_t ep,
                const unsigned char* market,
                std::uint32_t good_idx,
                std::int64_t& out_price) const noexcept {
        if (ep == 0ULL || !market) return false;
        const std::size_t set = hash_price_key(market, good_idx) & kMask;
        for (std::size_t w = 0; w < 2u; ++w) {
            const Slot& s = ways[set][w];
            if (s.valid && s.epoch == ep && s.market == market && s.good_idx == good_idx) {
                out_price = s.price;
                return true;
            }
        }
        return false;
    }

    void store(std::uint64_t ep,
               const unsigned char* market,
               std::uint32_t good_idx,
               std::int64_t price) noexcept {
        if (ep == 0ULL || !market) return;
        const std::size_t set = hash_price_key(market, good_idx) & kMask;
        std::size_t target = 2u;
        for (std::size_t w = 0; w < 2u; ++w) {
            const Slot& s = ways[set][w];
            if (s.valid && s.epoch == ep && s.market == market && s.good_idx == good_idx) {
                target = w;
                break;
            }
            if (target == 2u && (!s.valid || s.epoch != ep)) {
                target = w;
            }
        }
        if (target == 2u) {
            target = next_victim[set] & 1u;
            next_victim[set] ^= 1u;
        }
        Slot& dst = ways[set][target];
        dst.epoch = ep;
        dst.market = market;
        dst.price = price;
        dst.good_idx = good_idx;
        dst.valid = 1u;
    }
};

struct WorkerState {
    MarketPriceCache prices;
};

// Intentionally omits noexcept so engine exceptions invoked by get_price unwind cleanly.
template <typename PriceFn>
inline bool compute_market_dot_fast(const v3::ai_a39_fast::GoodsMap50& map,
                                    const unsigned char* market,
                                    const unsigned char* goods_mgr,
                                    std::int64_t& out_sum,
                                    PriceFn&& get_price) {
    out_sum = 0;
    if ((map.bitmap[0] | map.bitmap[1]) == 0ULL) return true;
    if (!market || !goods_mgr || !map.values.ptr || map.values.len <= 0) return false;

    std::int32_t flag = 0;
    std::int32_t goods_count = 0;
    const unsigned char* const* goods_arr = nullptr;
    std::memcpy(&flag, goods_mgr + v3::ai_a39_fast::kGoodsMgrFlagOff, sizeof(flag));
    std::memcpy(&goods_count, goods_mgr + v3::ai_a39_fast::kGoodsMgrCountOff, sizeof(goods_count));
    std::memcpy(&goods_arr, goods_mgr + v3::ai_a39_fast::kGoodsMgrArrOff, sizeof(goods_arr));
    if (flag != 0 || !goods_arr || goods_count <= 0 ||
        static_cast<std::size_t>(goods_count) > v3::ai_a39_fast::kMaxFastGoods) {
        return false;
    }

    const auto* vals = static_cast<const std::int64_t*>(map.values.ptr);
    std::uint64_t acc = 0ULL;
    for (std::size_t w = 0; w < 2u; ++w) {
        std::uint64_t word = map.bitmap[w];
        while (word != 0ULL) {
            const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
            word &= (word - 1ULL);
            const std::size_t idx = w * 64u + bit;
            if (idx >= static_cast<std::size_t>(goods_count) ||
                idx >= static_cast<std::size_t>(map.values.len)) {
                return false;
            }
            const unsigned char* good = goods_arr[idx];
            if (!good) return false;
            std::int64_t price = 0;
            if (!get_price(static_cast<std::uint32_t>(idx), good, price)) {
                return false;
            }
            const std::int64_t prod = v3::ai_a39_fast::dot_mul_100k(vals[idx], price);
            acc += static_cast<std::uint64_t>(prod);
        }
    }
    out_sum = static_cast<std::int64_t>(acc);
    return true;
}

inline bool record_shadow_check(std::int64_t candidate,
                                std::int64_t reference,
                                std::atomic<unsigned long long>& chk,
                                std::atomic<unsigned long long>& diff,
                                std::atomic<std::uint8_t>& tripped) noexcept {
    chk.fetch_add(1ULL, std::memory_order_relaxed);
    if (candidate != reference) {
        diff.fetch_add(1ULL, std::memory_order_relaxed);
        tripped.store(1u, std::memory_order_release);
        return false;
    }
    return true;
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned hooked, unsigned enabled,
                                  unsigned shadow, unsigned tripped,
                                  unsigned long long calls,
                                  unsigned long long zero,
                                  unsigned long long price_hit,
                                  unsigned long long price_miss,
                                  unsigned long long fb,
                                  unsigned long long shadow_chk,
                                  unsigned long long shadow_diff,
                                  unsigned long long bmg = 0ULL,
                                  unsigned long long bmg_fb = 0ULL,
                                  unsigned long long bmg_shk = 0ULL,
                                  unsigned long long bmg_sdiff = 0ULL
#ifdef V3_PROFILE
                                  , double eval_ms = 0.0
                                  , double bmg_ms = 0.0
#endif
                                  ) noexcept {
    if (!buf || !cap) return 0;
#ifdef V3_PROFILE
    const int n = std::snprintf(
        buf, cap,
        "[mob_ai_fast] hooked=%u enabled=%u shadow=%u tripped=%u "
        "calls=%llu zero=%llu price_hit=%llu price_miss=%llu "
        "fb=%llu shadow_chk=%llu shadow_diff=%llu "
        "bmg=%llu bmg_fb=%llu bmg_shk=%llu bmg_sdiff=%llu "
        "eval_ms=%.3f bmg_ms=%.3f\n",
        hooked, enabled, shadow, tripped,
        calls, zero, price_hit, price_miss,
        fb, shadow_chk, shadow_diff,
        bmg, bmg_fb, bmg_shk, bmg_sdiff,
        eval_ms, bmg_ms);
#else
    const int n = std::snprintf(
        buf, cap,
        "[mob_ai_fast] hooked=%u enabled=%u shadow=%u tripped=%u "
        "calls=%llu zero=%llu price_hit=%llu price_miss=%llu "
        "fb=%llu shadow_chk=%llu shadow_diff=%llu "
        "bmg=%llu bmg_fb=%llu bmg_shk=%llu bmg_sdiff=%llu\n",
        hooked, enabled, shadow, tripped,
        calls, zero, price_hit, price_miss,
        fb, shadow_chk, shadow_diff,
        bmg, bmg_fb, bmg_shk, bmg_sdiff);
#endif
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

// Values-only army goods builder (zero bd[], zero heap allocations).
// Contract: only entries whose bit is set in out_bm[0..1] are guaranteed initialized.
// Intentionally omits noexcept because it calls read-only engine lookup helpers.
bool eval_army_goods_values_only(const unsigned char* form,
                                 const unsigned char* opts_arr,
                                 std::uint32_t flag,
                                 std::int64_t (&out_vals)[128],
                                 std::uint64_t (&out_bm)[2]);

// Always returns true (fail-closed graceful degradation).
bool prepare(unsigned char* base, bool enable) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::mob_ai_fast
