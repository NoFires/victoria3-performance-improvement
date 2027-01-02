#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "market_delta_fast.hpp"
#include "../scheduling/mp_state.hpp"

namespace v3::invest_eval_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaParentFn = 0x0c86710u;
constexpr std::uintptr_t kRvaLoopEntry = 0x0c87400u;
constexpr std::uintptr_t kRvaLoopExit = 0x0c885a3u;

constexpr std::uintptr_t kRvaGetGoodsDb = 0x07d0400u;
constexpr std::uintptr_t kRvaIsValidGoodId = 0x1489980u;
constexpr std::uintptr_t kRvaQueryMin = 0x0dbbba0u;
constexpr std::uintptr_t kRvaQueryMinBody = 0x0dbbc70u;
constexpr std::uintptr_t kRvaQueryMinSell = 0x0db8350u;
constexpr std::uintptr_t kRvaQueryMinBuy = 0x0db8090u;
constexpr std::uintptr_t kRvaCalcDemandDiff = 0x1043ce0u;
constexpr std::uintptr_t kRvaInitPriceCtx = 0x0c8d450u;
constexpr std::uintptr_t kRvaInitMarketCtx = 0x0c8d1d0u;
constexpr std::uintptr_t kRvaApplyOrders = 0x0c8d8a0u;
constexpr std::uintptr_t kRvaFinalizePrice = 0x0c8cfa0u;
constexpr std::uintptr_t kRvaPriceHelperA = 0x0c8ced0u;
constexpr std::uintptr_t kRvaPriceHelperB = 0x0c8da50u;
constexpr std::uintptr_t kRvaPriceHelperMin = 0x0c8df00u;
constexpr std::uintptr_t kRvaShortageHelper = 0x0c8e020u;
constexpr std::uintptr_t kRvaMaxPrice = 0x1809ec0u;
constexpr std::uintptr_t kRvaMinPrice = 0x1809fa0u;
constexpr std::uintptr_t kRvaResolveStateMarket = 0x0d2f040u;
constexpr std::uintptr_t kRvaResolveCountry = 0x0735ba0u;
constexpr std::uintptr_t kRvaResolveMarket = 0x098aa40u;
constexpr std::uintptr_t kRvaMarketExtraVal = 0x10498e0u;
constexpr std::uintptr_t kRvaMarketExtraBody = 0x1049918u;
constexpr std::uintptr_t kRvaStateExtraVal = 0x0dac620u;
constexpr std::uintptr_t kRvaStateExtraBody = 0x0dac658u;

// Verified call-site rel32 sites guarding colliding prologues (0xdbbba0 / 0x10498e0 / 0xdac620).
constexpr std::uintptr_t kSiteCallQueryMin0 = 0x0c8774au;
constexpr std::uintptr_t kSiteCallQueryMin1 = 0x0c87791u;
constexpr std::uintptr_t kSiteCallStateExtra = 0x0c8d5a4u;
constexpr std::uintptr_t kSiteCallMarketExtra = 0x0c8d3ceu;
constexpr std::uintptr_t kSiteCallQueryMinSell = 0x0dbbbc9u;
constexpr std::uintptr_t kSiteCallQueryMinBuy = 0x0dbbc35u;
constexpr std::uintptr_t kSiteCallPriceHelperB0 = 0x0c8cfc8u;
constexpr std::uintptr_t kSiteCallPriceHelperA = 0x0c8cfd5u;
constexpr std::uintptr_t kSiteCallPriceHelperB1 = 0x0c8d013u;
constexpr std::uintptr_t kSiteCallPriceHelperMin = 0x0c8dbcau;
constexpr std::uintptr_t kSiteCallShortageHelper = 0x0c8df29u;

constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;
constexpr std::uintptr_t kRvaSeedCount = 0x5c70d8cu;
constexpr std::uintptr_t kRvaEmptyMapPtr = 0x5ca8288u;
constexpr std::uintptr_t kRvaPriceCtxVtbl = 0x46fd1e0u;
constexpr std::uintptr_t kRvaEmptyGoodPtr = 0x5caa440u;
constexpr std::uintptr_t kRvaGlobalDiv = 0x5c40408u;
constexpr std::uintptr_t kRvaShortageMult = 0x5c40410u;
constexpr std::uintptr_t kRvaPriceRange = 0x5c40418u;

// Verified 24-byte entry signatures for Victoria 3 1.15.3.
inline constexpr char kSigParentFn[] =
    "\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56";
inline constexpr char kSigLoopEntry[] =
    "\x4c\x8b\x21\x4c\x89\x64\x24\x70\x49\x63\x5c\x24\x10\x8b\xcb\xe8\x6c\x25\x80\x00\x4d\x8b\xce\x84";
inline constexpr char kSigLoopExit[] =
    "\xbb\xa0\x86\x01\x00\x45\x33\xe4\x48\x8d\x3d\x5e\x6a\xa3\x03\x48\x8b\x05\x6f\x85\xfb\x04\x49\x39";
inline constexpr char kSigGetGoodsDb[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57";
inline constexpr char kSigIsValidGoodId[] =
    "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x40\x8b\xf9\x85\xc9\x0f\x88\x96\x00\x00";
inline constexpr char kSigQueryMin[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x20\x57\x41\x56\x41\x57\x48\x83\xec\x20\x48\x8b\xf2\x4d\x8b\xf1\x48\x8d";
inline constexpr char kSigQueryMinBody[] =
    "\x8b\x0f\x48\xb8\xa3\x8d\x23\xd6\xe2\x53\x00\x00\x4c\x03\xcb\x48\xb9\x46\x1b\x47\xac\xc5\xa7\x00";
inline constexpr char kSigQueryMinSell[] =
    "\x44\x89\x4c\x24\x20\x55\x41\x55\x41\x56\x48\x83\xec\x40\x41\xf6\x40\x40\x01\x4c\x8d\xa9\x80\x00";
inline constexpr char kSigQueryMinBuy[] =
    "\x44\x89\x4c\x24\x20\x55\x41\x55\x41\x56\x48\x83\xec\x40\x41\xf6\x40\x40\x01\x4c\x8d\xa9\xd0\x00";
inline constexpr char kSigCalcDemandDiff[] =
    "\x4c\x8b\xdc\x4d\x89\x4b\x20\x49\x89\x4b\x08\x53\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48";
inline constexpr char kSigInitPriceCtx[] =
    "\x48\x89\x5c\x24\x20\x56\x57\x41\x56\x48\x81\xec\x90\x00\x00\x00\x48\x8b\x02\x48\x8b\xf9\x48\x8b";
inline constexpr char kSigInitMarketCtx[] =
    "\x40\x53\x55\x57\x41\x56\x41\x57\x48\x83\xec\x40\x48\x8b\x02\x48\x8b\xf9\x33\xed\x48\x8b\xca\x4d";
inline constexpr char kSigApplyOrders[] =
    "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x56\x33\xf6\x4c\x89\x7c\x24";
inline constexpr char kSigFinalizePrice[] =
    "\x40\x53\x56\x57\x48\x83\xec\x40\x48\x8d\x41\x20\x48\x8b\xfa\x48\x8b\x51\x08\x4c\x8d\x49\x10\x48";
inline constexpr char kSigPriceHelperA[] =
    "\x48\x8b\x41\x08\x4c\x8b\xca\xf6\x40\x40\x01\x74\x0b\x48\xc7\x02\x00\x00\x00\x00\x48\x8b\xc2\xc3";
inline constexpr char kSigPriceHelperB[] =
    "\x48\x89\x5c\x24\x20\x55\x56\x41\x55\x41\x56\x41\x57\x48\x83\xec\x50\x4d\x8b\x38\x4d\x8b\xe9\x49";
inline constexpr char kSigPriceHelperMin[] =
    "\x40\x53\x56\x41\x56\x48\x83\xec\x20\x48\x8b\xf2\x49\x8b\xd8\x48\x8b\x11\x4c\x8b\xf1\x48\x83\x3a";
inline constexpr char kSigShortageHelper[] =
    "\x4c\x8b\x0a\x4c\x8b\xd1\x48\x8b\x15\xe3\x23\xfb\x04\xb9\x33\xf3\x04\xb5\x49\xb8\x66\xe6\x09\x6a";
inline constexpr char kSigMaxPrice[] =
    "\x48\x0f\xbf\x41\x44\x4c\x8b\xd2\x4c\x8b\x0d\x49\x65\x43\x04\x41\xb8\x33\xf3\x04\xb5\x66\x85\xc0";
inline constexpr char kSigMinPrice[] =
    "\x48\x0f\xbf\x41\x44\x4c\x8b\xd2\x41\xb8\x33\xf3\x04\xb5\x66\x85\xc0\x7f\x11\xb9\xa0\x86\x01\x00";
inline constexpr char kSigResolveStateMarket[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x5d\xed\xf7\x04\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigResolveCountry[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigResolveMarket[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x6d\x1d\x32\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigMarketExtraVal[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x49\x63\x58\x10"
    "\x48\x8b\xe9\x8b\xcb\x49\x8b\xf0\x48\x8b\xfa\xe8\x78\x00\x44\x00\x84\xc0\x0f\x84\x51\x01\x00\x00";
inline constexpr char kSigMarketExtraBody[] =
    "\x48\x8b\xc3\x48\xc1\xe8\x06\x48\x8b\x84\xc5\x30\x02\x00\x00\x48\x0f\xa3\xc8\x0f\x83\x30\x01\x00";
inline constexpr char kSigStateExtraVal[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x49\x63\x58\x10"
    "\x48\x8b\xe9\x8b\xcb\x49\x8b\xf0\x48\x8b\xfa\xe8\x38\xd3\x6d\x00\x84\xc0\x0f\x84\x51\x01\x00\x00";
inline constexpr char kSigStateExtraBody[] =
    "\x48\x8b\xc3\x48\xc1\xe8\x06\x48\x8b\x84\xc5\x28\x01\x00\x00\x48\x0f\xa3\xc8\x0f\x83\x30\x01\x00";

// Frame & struct offsets verified against 0x0c86710 / 0x0c87400..0x0c885a3 / 0x0c8d450 / 0x0c8d1d0.
constexpr std::ptrdiff_t kRbpItOff = -0x38;
constexpr std::ptrdiff_t kRbpEndOff = -0x30;
constexpr std::ptrdiff_t kRbpArgStateD88Off = 0x58;
constexpr std::ptrdiff_t kRbpArgStateCe8Off = 0x90;
constexpr std::ptrdiff_t kRbpOutMapBOff = 0x0f0;
constexpr std::ptrdiff_t kRbpOutMapAOff = 0x140;
constexpr std::ptrdiff_t kRbpMapAOff = 0x1a0;
constexpr std::ptrdiff_t kRbpMapBOff = 0x1f0;
constexpr std::ptrdiff_t kRbpPriceCtxOff = 0x260;
constexpr std::ptrdiff_t kRbpAcc288Off = 0x288; // Overlaps PriceCtx + 0x28.
constexpr std::ptrdiff_t kRbpAcc290Off = 0x290; // Overlaps PriceCtx + 0x30.
constexpr std::ptrdiff_t kRbpInputPtrOff = 0x448;
constexpr std::ptrdiff_t kRbpTooltipPtrOff = 0x450;

constexpr std::size_t kPriceCtxSize = 0x70u;

constexpr std::size_t kGoodsMapValsOff = 0x08u;
constexpr std::size_t kGoodsMapBitsOff = 0x20u;

constexpr std::size_t kR13Map1Off = 0x080u;
constexpr std::size_t kR13Map2Off = 0x0d0u;
constexpr std::size_t kR13Map3Off = 0x120u;
constexpr std::size_t kR13Map4Off = 0x170u;
constexpr std::size_t kR13Min0Off = 0x60u;
constexpr std::size_t kR13Min1Off = 0x68u;

constexpr std::size_t kGoodIdOff = 0x10u;
constexpr std::size_t kGoodFlagsOff = 0x40u;
constexpr std::uint8_t kGoodFlagLocalOnly = 0x01u;
constexpr std::uint8_t kGoodFlagFixedPrice = 0x04u;
constexpr std::size_t kGoodBasePriceOff = 0x44u;

constexpr std::size_t kGoodsDbCountOff = 0x8cu;
constexpr std::size_t kGoodsDbLockFlagOff = 0xf08u;

constexpr std::size_t kStateExtraBaseOff = 0x18u;
constexpr std::size_t kStateVal60Off = 0x58u;
constexpr std::size_t kStateVal68Off = 0x60u;
constexpr std::size_t kStateMap10Off = 0x80u;
constexpr std::size_t kStateMap18Off = 0xd0u;
constexpr std::size_t kStateExtraDenMapOff = 0x120u; // 0x18 + 0x110 (vals) / 0x18 + 0x128 (bits)
constexpr std::size_t kStateExtraNumMapOff = 0x310u; // 0x18 + 0x300 (vals) / 0x18 + 0x318 (bits)
constexpr std::size_t kStateAltMarketIdOff = 0xb50u;
constexpr std::size_t kStateOwnerIdOff = 0xeb0u;
constexpr std::size_t kStateFlag1230Off = 0x1230u;

constexpr std::size_t kCountryMarketIdOff = 0xb1cu;
constexpr std::size_t kAltMarketIdOff = 0x10u;

constexpr std::size_t kMarketExtraBaseOff = 0x18u;
constexpr std::size_t kMarketMap50Off = 0x048u;
constexpr std::size_t kMarketExtraNumMapOff = 0x098u; // 0x18 + 0x088 (vals) / 0x18 + 0x0a0 (bits)
constexpr std::size_t kMarketMap48Off = 0x0e8u;
constexpr std::size_t kMarketMap28Off = 0x1d8u;
constexpr std::size_t kMarketMap30Off = 0x228u; // Also market_extra_val den: 0x18 + 0x218 / 0x230
constexpr std::size_t kMarketMap38Off = 0x468u;
constexpr std::size_t kMarketMap40Off = 0x4b8u;

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline std::int64_t wrap_add(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
}

inline std::int64_t wrap_sub(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) - static_cast<std::uint64_t>(b));
}

inline std::int64_t clamp_nonneg(std::int64_t v) noexcept {
    return (v > 0LL) ? v : 0LL;
}

inline std::int64_t good_base_price_scaled(const unsigned char* good) noexcept {
    const std::int16_t raw = market_delta_fast::load_pod<std::int16_t>(good + kGoodBasePriceOff);
    return (raw > 0)
        ? (static_cast<std::int64_t>(raw) * market_delta_fast::kFixedScale)
        : market_delta_fast::kFixedScale;
}

struct PriceParams {
    std::int64_t global_div = 0;    // base + 0x5c40408
    std::int64_t shortage_mult = 0; // base + 0x5c40410
    std::int64_t price_range = 0;   // base + 0x5c40418
};

// Exact verification helper for direct x64 E8 rel32 calls.
inline bool call_rel32_matches(const unsigned char* base,
                               std::uintptr_t site_rva,
                               std::uintptr_t target_rva) noexcept {
    if (!base || base[site_rva] != 0xe8u) return false;
    const std::int32_t rel = market_delta_fast::load_pod<std::int32_t>(base + site_rva + 1u);
    const std::intptr_t computed =
        static_cast<std::intptr_t>(site_rva + 5u) + static_cast<std::intptr_t>(rel);
    return computed == static_cast<std::intptr_t>(target_rva);
}

struct GoodKey {
    std::int32_t id = -1;
    std::size_t word_idx = 0;
    std::uint64_t mask = 0;
    bool valid = false;
};

// Exact hoisted replica of 0x1489980(id) once goods_db is validated (db != nullptr && db[0xf08] == 0).
inline GoodKey make_good_key(std::int32_t id, std::int32_t goods_count) noexcept {
    GoodKey k{};
    k.id = id;
    if (id >= 0 && id < goods_count && id < market_delta_fast::kMaxGoodsBitsetBits) {
        k.valid = true;
        k.word_idx = static_cast<std::size_t>(id) >> 6;
        k.mask = 1ULL << (static_cast<unsigned>(id) & 63u);
    }
    return k;
}

// Reads a CGoodsMap entry using a pre-validated GoodKey (matches vanilla bt + array index).
inline std::int64_t read_goods_map_val(const unsigned char* map_base, const GoodKey& k) noexcept {
    if (!k.valid) return 0LL;
    const std::uint64_t word = market_delta_fast::load_pod<std::uint64_t>(
        map_base + kGoodsMapBitsOff + k.word_idx * 8u);
    if ((word & k.mask) == 0ULL) return 0LL;
    const auto* const vals = market_delta_fast::load_pod<const std::int64_t*>(
        map_base + kGoodsMapValsOff);
    return vals[k.id];
}

// Exact inline replica of 0x10498e0(market+0x18, good) reusing pre-read den (market+0x228).
inline std::int64_t eval_market_extra_inlined(const unsigned char* market,
                                              const GoodKey& key,
                                              std::int64_t den_m30) noexcept {
    if (!key.valid || den_m30 <= 0LL) return 0LL;
    const std::int64_t num = read_goods_map_val(market + kMarketExtraNumMapOff, key);
    return market_delta_fast::fixed_div_100k(num, den_m30);
}

// Exact inline replica of 0x0dac620(state+0x18, good).
inline std::int64_t eval_state_extra_inlined(const unsigned char* state,
                                             const GoodKey& key) noexcept {
    if (!key.valid) return 0LL;
    const std::int64_t den = read_goods_map_val(state + kStateExtraDenMapOff, key);
    if (den <= 0LL) return 0LL;
    const std::int64_t num = read_goods_map_val(state + kStateExtraNumMapOff, key);
    return market_delta_fast::fixed_div_100k(num, den);
}

// Exact inline replica of 0x0db8350 (state_map_off=0x80, mkt_map_off=0x1d8) and
// 0x0db8090 (state_map_off=0xd0, mkt_map_off=0x228) using hoisted market, s58, inv_s58.
// Disasm verified: market value is multiplied by s58; state value is multiplied by (100000 - s58).
inline std::int64_t eval_query_min_base(const unsigned char* state,
                                        const unsigned char* market,
                                        std::uint8_t good_flags,
                                        const GoodKey& key,
                                        std::int64_t s58,
                                        std::int64_t inv_s58,
                                        std::size_t state_map_off,
                                        std::size_t market_map_off) noexcept {
    const std::int64_t s_val = read_goods_map_val(state + state_map_off, key);
    if ((good_flags & kGoodFlagLocalOnly) != 0u) {
        return s_val;
    }
    const std::int64_t m_val = read_goods_map_val(market + market_map_off, key);
    const std::int64_t term_m = market_delta_fast::fixed_mul_100k(s58, m_val);
    const std::int64_t term_s = market_delta_fast::fixed_mul_100k(inv_s58, s_val);
    return wrap_add(term_s, term_m);
}

// Exact inline replica of 0x0dbbba0(state, out, good, map_b_arg [r9], map_a_arg [rsp+0x28]):
// sell side reads map_a_arg (5th arg at [rsp+0x60]); buy side reads map_b_arg (4th arg in r14/r9).
inline std::int64_t eval_query_min_from_base(std::int64_t base_sell,
                                             std::int64_t base_buy,
                                             const void* map_b_arg,
                                             const void* map_a_arg,
                                             const GoodKey& key) noexcept {
    const std::int64_t sell_add = read_goods_map_val(
        static_cast<const unsigned char*>(map_a_arg), key);
    const std::int64_t sell_total = wrap_add(base_sell, sell_add);
    if (sell_total <= 0LL) {
        return market_delta_fast::kFixedScale;
    }
    const std::int64_t buy_add = read_goods_map_val(
        static_cast<const unsigned char*>(map_b_arg), key);
    const std::int64_t buy_total = wrap_add(base_buy, buy_add);
    return market_delta_fast::fixed_div_100k(buy_total, sell_total);
}

// Exact inline replica of 0x0c8da50 + 0x1809ec0 + 0x1809fa0 + 0x0c8df00 + 0x0c8e020.
// Returns false if sell < 0, buy < 0, or c_minus1 == 0 so caller falls back to native 0x0c8cfa0.
inline bool eval_c8da50_inlined(const unsigned char* good,
                                std::int64_t sell,
                                std::int64_t buy,
                                std::int64_t extra,
                                const PriceParams& p,
                                std::int64_t& out) noexcept {
    using market_delta_fast::fixed_div_100k;
    using market_delta_fast::fixed_mul_100k;
    using market_delta_fast::kFixedScale;

    if (sell < 0LL || buy < 0LL) return false;

    const std::int64_t base_price = good_base_price_scaled(good);
    const std::uint8_t flags = good[kGoodFlagsOff];
    if ((flags & kGoodFlagFixedPrice) != 0u || (sell == 0LL && buy == 0LL)) {
        out = base_price;
        return true;
    }

    const std::int64_t max_price = fixed_mul_100k(base_price, wrap_add(kFixedScale, p.price_range));
    if (sell == 0LL) {
        out = max_price;
        return true;
    }

    std::int64_t raw_price = 0LL;
    if (buy == 0LL) {
        raw_price = fixed_mul_100k(base_price, wrap_sub(kFixedScale, p.price_range));
    } else {
        const std::int64_t range_span = fixed_mul_100k(base_price, p.price_range);
        const std::int64_t c_minus1 = wrap_add(p.global_div, -kFixedScale);
        if (c_minus1 == 0LL) {
            return false; // Native 0xc8dd1e returns 0xffffffff sentinel; let vanilla handle it.
        }
        const std::int64_t hi = (buy < sell) ? sell : buy;
        const std::int64_t lo = (buy < sell) ? buy : sell;

        std::int64_t num_term = 0LL;
        if (hi == 0LL) {
            num_term = 0LL;
        } else if (lo == 0LL) {
            num_term = c_minus1;
        } else {
            const std::int64_t tmp = wrap_add(fixed_div_100k(hi, lo), -kFixedScale);
            num_term = (tmp < c_minus1) ? tmp : c_minus1;
        }

        // Verified at 0xc8dd1e..0xc8dd3f: divisor is c_minus1 ([0x5c40408] - 100000), not c_global.
        const std::int64_t ratio = fixed_div_100k(num_term, c_minus1);
        const std::int64_t delta = fixed_mul_100k(range_span, ratio);
        raw_price = (buy > sell) ? wrap_add(base_price, delta) : wrap_sub(base_price, delta);
    }

    // Verified at 0xc8dbc2 / 0xc8de64 / 0xc8de6f: both buy==0 and buy>0&&sell>0 run 0xc8df00.
    if (extra <= 0LL) {
        out = raw_price;
        return true;
    }
    const std::int64_t scale = wrap_add(fixed_mul_100k(extra, p.shortage_mult), kFixedScale);
    const std::int64_t cand = fixed_mul_100k(raw_price, scale);
    out = (cand >= max_price) ? max_price : cand;
    return true;
}

// Exact inline replica of 0x0c8cfa0(price_ctx, out) using hoisted blend_raw = fixed_mul_100k(s58, s60).
// Returns false if either 0xc8da50 rejects negative inputs or final price == 0 (vanilla assert/log).
inline bool eval_c8cfa0_inlined(const unsigned char* price_ctx,
                                std::int64_t blend_raw,
                                const PriceParams& p,
                                std::int64_t& out) noexcept {
    using market_delta_fast::fixed_mul_100k;
    using market_delta_fast::kFixedScale;
    using market_delta_fast::load_pod;

    const auto* const good = load_pod<const unsigned char*>(price_ctx + 0x08u);
    std::int64_t p_state = 0LL;
    if (!eval_c8da50_inlined(good,
                             load_pod<std::int64_t>(price_ctx + 0x18u),
                             load_pod<std::int64_t>(price_ctx + 0x10u),
                             load_pod<std::int64_t>(price_ctx + 0x20u),
                             p, p_state)) {
        return false;
    }

    const std::int64_t s58 = load_pod<std::int64_t>(price_ctx + 0x60u);
    std::int64_t res = p_state;
    if (s58 > 0LL) {
        std::int64_t p_market = 0LL;
        if (!eval_c8da50_inlined(good,
                                 load_pod<std::int64_t>(price_ctx + 0x30u),
                                 load_pod<std::int64_t>(price_ctx + 0x28u),
                                 load_pod<std::int64_t>(price_ctx + 0x58u),
                                 p, p_market)) {
            return false;
        }
        // Matches 0x0c8ced0: local-only goods force blend = 0.
        const std::int64_t blend =
            ((good[kGoodFlagsOff] & kGoodFlagLocalOnly) != 0u) ? 0LL : blend_raw;
        // Matches 0x0c8d028..0x0c8d03f: signed clamp only against upper bound 100000.
        const std::int64_t clamped_hi = (blend > kFixedScale) ? kFixedScale : blend;
        const std::int64_t inv_blend = wrap_sub(kFixedScale, clamped_hi);
        res = wrap_add(fixed_mul_100k(p_state, inv_blend), fixed_mul_100k(p_market, blend));
    }

    if (res == 0LL) {
        return false;
    }
    out = res;
    return true;
}

// Exact replica of 0x0c8d8a0(ctx, sell_delta [rdx], buy_delta [r8]).
inline void inline_c8d8a0(unsigned char* ctx, std::int64_t sell_rdx, std::int64_t buy_r8) noexcept {
    using market_delta_fast::fixed_mul_100k;
    using market_delta_fast::load_pod;
    using market_delta_fast::store_pod;

    const std::int64_t c10 = clamp_nonneg(wrap_add(load_pod<std::int64_t>(ctx + 0x10u), buy_r8));
    store_pod<std::int64_t>(ctx + 0x10u, c10);

    const std::int64_t c18 = clamp_nonneg(wrap_add(load_pod<std::int64_t>(ctx + 0x18u), sell_rdx));
    store_pod<std::int64_t>(ctx + 0x18u, c18);

    const std::int64_t c60 = load_pod<std::int64_t>(ctx + 0x60u);
    const std::int64_t c28 = clamp_nonneg(
        wrap_add(load_pod<std::int64_t>(ctx + 0x28u), fixed_mul_100k(buy_r8, c60)));
    store_pod<std::int64_t>(ctx + 0x28u, c28);

    const std::int64_t c30 = clamp_nonneg(
        wrap_add(load_pod<std::int64_t>(ctx + 0x30u), fixed_mul_100k(sell_rdx, c60)));
    store_pod<std::int64_t>(ctx + 0x30u, c30);
}

struct StepADeltas {
    std::int64_t b_val = 0;
    std::int64_t old_a = 0;
    std::int64_t old_b = 0;
    std::int64_t new_a = 0;
    std::int64_t new_b = 0;
    std::int64_t delta_a = 0;
    std::int64_t delta_b = 0;
};

// Exact replica of 0x0c87400..0x0c87725 (no algebraic combining of new_scale - old_scale).
inline StepADeltas step_a_deltas(const unsigned char* map_a,
                                 const unsigned char* map_b,
                                 const GoodKey& key,
                                 std::int64_t old_scale_r14,
                                 std::int64_t new_scale_rsi) noexcept {
    using market_delta_fast::fixed_mul_100k;
    const std::int64_t a = read_goods_map_val(map_a, key);
    const std::int64_t b = read_goods_map_val(map_b, key);
    StepADeltas d{};
    d.b_val = b;
    d.old_a = fixed_mul_100k(old_scale_r14, a);
    d.old_b = fixed_mul_100k(old_scale_r14, b);
    d.new_a = fixed_mul_100k(new_scale_rsi, a);
    d.new_b = fixed_mul_100k(new_scale_rsi, b);
    d.delta_a = wrap_sub(d.new_a, d.old_a);
    d.delta_b = wrap_sub(d.new_b, d.old_b);
    return d;
}

// Exact replica of 0x0c87af4..0x0c88401 (C1: r13+0x30 uses r15; C2: 64-bit delta_b != 0).
inline void step_d_accumulate(unsigned char* r13,
                              const StepADeltas& d,
                              std::int64_t p_old,
                              std::int64_t p_new,
                              std::int64_t base_p_scaled,
                              std::int64_t scale_r15) noexcept {
    using market_delta_fast::fixed_mul_100k;
    using market_delta_fast::load_pod;
    using market_delta_fast::store_pod;

    auto add_field = [r13](std::size_t off, std::int64_t v) noexcept {
        store_pod<std::int64_t>(r13 + off, wrap_add(load_pod<std::int64_t>(r13 + off), v));
    };

    if (d.delta_a != 0LL) {
        add_field(0x40u, fixed_mul_100k(d.delta_a, p_new));
        add_field(0x18u, fixed_mul_100k(d.new_a, p_new));
        add_field(0x08u, fixed_mul_100k(d.old_a, p_old));
    }

    if (d.delta_b != 0LL) {
        add_field(0x38u, fixed_mul_100k(d.delta_b, p_new));
        add_field(0x10u, fixed_mul_100k(d.new_b, p_new));
        add_field(0x00u, fixed_mul_100k(d.old_b, p_old));
        add_field(0x28u, fixed_mul_100k(d.new_b, base_p_scaled));
        add_field(0x20u, fixed_mul_100k(d.old_b, base_p_scaled));
        const std::int64_t r15_b = fixed_mul_100k(scale_r15, d.b_val);
        add_field(0x30u, fixed_mul_100k(r15_b, base_p_scaled));
    }
}

// Exact inline replica of 0x0c8d450 + 0x0c8d1d0 with pre-hoisted state/market invariants.
template <typename MarketExtraFn, typename StateExtraFn>
inline void build_price_ctx_hoisted(unsigned char* out_ctx,
                                    unsigned char* state,
                                    bool state_valid,
                                    unsigned char* market,
                                    bool market_valid,
                                    std::int64_t state_val60,
                                    std::int64_t state_val68,
                                    const unsigned char* good,
                                    const GoodKey& key,
                                    void* vtbl_ptr,
                                    void* empty_good_ptr,
                                    MarketExtraFn&& query_market_extra,
                                    StateExtraFn&& query_state_extra) noexcept {
    using market_delta_fast::store_pod;

    if (!state_valid) {
        store_pod<void*>(out_ctx + 0x00u, vtbl_ptr);
        store_pod<void*>(out_ctx + 0x08u, empty_good_ptr);
        std::memset(out_ctx + 0x10u, 0, kPriceCtxSize - 0x10u);
        return;
    }

    const void* ctx_good = empty_good_ptr;
    std::int64_t m28 = 0, m30 = 0, m38 = 0, m40 = 0, m48 = 0, m50 = 0, m58 = 0;

    if (market_valid) {
        ctx_good = good;
        m28 = read_goods_map_val(market + kMarketMap28Off, key);
        m30 = read_goods_map_val(market + kMarketMap30Off, key);
        m38 = read_goods_map_val(market + kMarketMap38Off, key);
        m40 = read_goods_map_val(market + kMarketMap40Off, key);
        m48 = read_goods_map_val(market + kMarketMap48Off, key);
        m50 = read_goods_map_val(market + kMarketMap50Off, key);
        if (m50 > 0LL) {
            m58 = query_market_extra(market, good, key, m30);
        }
    }

    const std::int64_t s10 = read_goods_map_val(state + kStateMap10Off, key);
    const std::int64_t s18 = read_goods_map_val(state + kStateMap18Off, key);
    std::int64_t s20 = 0;
    if (s18 > 0LL) {
        s20 = query_state_extra(state, good, key);
    }

    store_pod<void*>(out_ctx + 0x00u, vtbl_ptr);
    store_pod<const void*>(out_ctx + 0x08u, ctx_good);
    store_pod<std::int64_t>(out_ctx + 0x10u, s10);
    store_pod<std::int64_t>(out_ctx + 0x18u, s18);
    store_pod<std::int64_t>(out_ctx + 0x20u, s20);
    store_pod<std::int64_t>(out_ctx + 0x28u, m28);
    store_pod<std::int64_t>(out_ctx + 0x30u, m30);
    store_pod<std::int64_t>(out_ctx + 0x38u, m38);
    store_pod<std::int64_t>(out_ctx + 0x40u, m40);
    store_pod<std::int64_t>(out_ctx + 0x48u, m48);
    store_pod<std::int64_t>(out_ctx + 0x50u, m50);
    store_pod<std::int64_t>(out_ctx + 0x58u, m58);
    store_pod<std::int64_t>(out_ctx + 0x60u, state_val60);
    store_pod<std::int64_t>(out_ctx + 0x68u, state_val68);
}

// Legacy unhoisted wrapper kept for direct unit tests.
template <typename IsValidFn, typename ResolveMarketFn, typename ExtraValFn>
inline void build_price_ctx_inlined(unsigned char* out_ctx,
                                    unsigned char* state,
                                    const unsigned char* good,
                                    const GoodKey& key,
                                    void* vtbl_ptr,
                                    void* empty_good_ptr,
                                    IsValidFn&& is_obj_valid,
                                    ResolveMarketFn&& resolve_market,
                                    ExtraValFn&& query_market_extra,
                                    ExtraValFn&& query_state_extra) noexcept {
    using market_delta_fast::load_pod;
    const bool state_valid = is_obj_valid(state);
    unsigned char* const market = state_valid ? resolve_market(state) : nullptr;
    const bool market_valid = market && is_obj_valid(market);
    const std::int64_t s60 = state_valid ? load_pod<std::int64_t>(state + kStateVal60Off) : 0LL;
    const std::int64_t s68 = state_valid ? load_pod<std::int64_t>(state + kStateVal68Off) : 0LL;
    build_price_ctx_hoisted(
        out_ctx, state, state_valid, market, market_valid, s60, s68, good, key,
        vtbl_ptr, empty_good_ptr,
        [&](unsigned char* m, const unsigned char* g, const GoodKey&, std::int64_t) noexcept {
            return query_market_extra(m + kMarketExtraBaseOff, g);
        },
        [&](unsigned char* s, const unsigned char* g, const GoodKey&) noexcept {
            return query_state_extra(s + kStateExtraBaseOff, g);
        });
}

// Updates rbp+0x288 (map1) and rbp+0x290 (map2), matching C3 (0x0c879d2..0x0c87a01).
inline void apply_r13_acc_maps(unsigned char* rbp,
                               const unsigned char* r13,
                               const GoodKey& key) noexcept {
    using market_delta_fast::load_pod;
    using market_delta_fast::store_pod;

    const std::int64_t m1 = read_goods_map_val(r13 + kR13Map1Off, key);
    const std::int64_t m2 = read_goods_map_val(r13 + kR13Map2Off, key);
    store_pod<std::int64_t>(
        rbp + kRbpAcc288Off,
        clamp_nonneg(wrap_add(load_pod<std::int64_t>(rbp + kRbpAcc288Off), m1)));
    store_pod<std::int64_t>(
        rbp + kRbpAcc290Off,
        clamp_nonneg(wrap_add(load_pod<std::int64_t>(rbp + kRbpAcc290Off), m2)));
}

struct LoopCallbacks {
    void* empty_map = nullptr;
    void* price_ctx_vtbl = nullptr;
    void* empty_good_ptr = nullptr;
    std::int64_t (*query_min)(unsigned char* state, const unsigned char* good,
                              const void* map_b, const void* map_a) = nullptr;
    std::int64_t (*calc_demand_diff)(const unsigned char* good, unsigned char* state,
                                     const void* out_map_b, const void* state_ce8,
                                     const void* state_d88) = nullptr;
    bool (*is_obj_valid)(void* obj) = nullptr;
    unsigned char* (*resolve_market)(unsigned char* state) = nullptr;
    std::int64_t (*query_market_extra)(unsigned char* market_plus_18,
                                       const unsigned char* good) = nullptr;
    std::int64_t (*query_state_extra)(unsigned char* state_plus_18,
                                      const unsigned char* good) = nullptr;
    std::int64_t (*finalize_price)(unsigned char* price_ctx) = nullptr;
};

// Complete fused r8==0 hot loop body (0x0c87400..0x0c8859d) with hoisted loop invariants
// and (when price_params != nullptr) deep-inlined query_min / extra_val / finalize_price.
inline unsigned long long eval_loop_fast(unsigned char* rbp,
                                         unsigned char* r13,
                                         std::int64_t old_scale_r14,
                                         std::int64_t new_scale_rsi,
                                         std::int64_t scale_r15,
                                         std::int32_t goods_count,
                                         const LoopCallbacks& cb,
                                         const PriceParams* price_params = nullptr) noexcept {
    using market_delta_fast::fixed_mul_100k;
    using market_delta_fast::kFixedScale;
    using market_delta_fast::load_pod;
    using market_delta_fast::store_pod;

    const auto* const* const it_begin = load_pod<const unsigned char* const*>(rbp + kRbpItOff);
    const auto* const* const it_end = load_pod<const unsigned char* const*>(rbp + kRbpEndOff);
    unsigned char* const input = load_pod<unsigned char*>(rbp + kRbpInputPtrOff);
    unsigned char* const state = load_pod<unsigned char*>(input + 0x00u);
    const bool need_demand_diff = (load_pod<std::int32_t>(input + 0x18u) == 0);
    const void* const state_ce8 = load_pod<const void*>(rbp + kRbpArgStateCe8Off);
    const void* const state_d88 = load_pod<const void*>(rbp + kRbpArgStateD88Off);
    const unsigned char* const out_map_b = rbp + kRbpOutMapBOff;
    const unsigned char* const out_map_a = rbp + kRbpOutMapAOff;
    const unsigned char* const map_a = rbp + kRbpMapAOff;
    const unsigned char* const map_b = rbp + kRbpMapBOff;
    unsigned char* const price_ctx = rbp + kRbpPriceCtxOff;

    // Hoist state/market invariants once per call instead of per active good.
    const bool state_valid = cb.is_obj_valid(state);
    unsigned char* const market = state_valid ? cb.resolve_market(state) : nullptr;
    const bool market_valid = market && cb.is_obj_valid(market);
    if (!market_valid) price_params = nullptr;
    const std::int64_t state_val60 = state_valid ? load_pod<std::int64_t>(state + kStateVal60Off) : 0LL;
    const std::int64_t state_val68 = state_valid ? load_pod<std::int64_t>(state + kStateVal68Off) : 0LL;
    const std::int64_t inv_state_val60 = wrap_sub(kFixedScale, state_val60);
    const std::int64_t blend_raw =
        (price_params && state_valid && state_val60 > 0LL) ? fixed_mul_100k(state_val60, state_val68) : 0LL;

    unsigned long long goods_visited = 0;
    for (const auto* const* it = it_begin; it != it_end; ++it) {
        ++goods_visited;
        const unsigned char* const good = *it;
        const std::int32_t good_id = load_pod<std::int32_t>(good + kGoodIdOff);
        const GoodKey key = make_good_key(good_id, goods_count);

        const StepADeltas d = step_a_deltas(map_a, map_b, key, old_scale_r14, new_scale_rsi);
        if (d.delta_a == 0LL && d.delta_b == 0LL) {
            continue;
        }

        std::int64_t qmin0 = 0LL;
        std::int64_t qmin1 = 0LL;
        if (price_params) {
            const std::uint8_t flags = good[kGoodFlagsOff];
            const std::int64_t base_sell = eval_query_min_base(
                state, market, flags, key, state_val60, inv_state_val60,
                kStateMap10Off, kMarketMap28Off);
            const std::int64_t sell0 = wrap_add(
                base_sell, read_goods_map_val(static_cast<const unsigned char*>(cb.empty_map), key));
            const std::int64_t sell1 = wrap_add(base_sell, read_goods_map_val(out_map_a, key));
            std::int64_t base_buy = 0LL;
            if (sell0 > 0LL || sell1 > 0LL) {
                base_buy = eval_query_min_base(
                    state, market, flags, key, state_val60, inv_state_val60,
                    kStateMap18Off, kMarketMap30Off);
            }
            qmin0 = (sell0 <= 0LL)
                ? kFixedScale
                : eval_query_min_from_base(base_sell, base_buy, cb.empty_map, cb.empty_map, key);
            qmin1 = (sell1 <= 0LL)
                ? kFixedScale
                : eval_query_min_from_base(base_sell, base_buy, out_map_b, out_map_a, key);
        } else {
            qmin0 = cb.query_min(state, good, cb.empty_map, cb.empty_map);
            qmin1 = cb.query_min(state, good, out_map_b, out_map_a);
        }

        if (qmin0 < load_pod<std::int64_t>(r13 + kR13Min0Off)) {
            store_pod<std::int64_t>(r13 + kR13Min0Off, qmin0);
        }
        if (qmin1 < load_pod<std::int64_t>(r13 + kR13Min1Off)) {
            store_pod<std::int64_t>(r13 + kR13Min1Off, qmin1);
        }

        const std::int64_t demand_diff = need_demand_diff
            ? cb.calc_demand_diff(good, state, out_map_b, state_ce8, state_d88)
            : 0LL;

        if (price_params) {
            build_price_ctx_hoisted(
                price_ctx, state, state_valid, market, market_valid, state_val60, state_val68,
                good, key, cb.price_ctx_vtbl, cb.empty_good_ptr,
                [](unsigned char* m, const unsigned char*, const GoodKey& k, std::int64_t m30) noexcept {
                    return eval_market_extra_inlined(m, k, m30);
                },
                [](unsigned char* s, const unsigned char*, const GoodKey& k) noexcept {
                    return eval_state_extra_inlined(s, k);
                });
        } else {
            build_price_ctx_hoisted(
                price_ctx, state, state_valid, market, market_valid, state_val60, state_val68,
                good, key, cb.price_ctx_vtbl, cb.empty_good_ptr,
                [&cb](unsigned char* m, const unsigned char* g, const GoodKey&, std::int64_t) noexcept {
                    return cb.query_market_extra(m + kMarketExtraBaseOff, g);
                },
                [&cb](unsigned char* s, const unsigned char* g, const GoodKey&) noexcept {
                    return cb.query_state_extra(s + kStateExtraBaseOff, g);
                });
        }

        // C3: rbp+0x288 adds map1, rbp+0x290 adds map2; 0xc8d8a0 gets (rdx=map4, r8=map3).
        apply_r13_acc_maps(rbp, r13, key);
        const std::int64_t m3 = read_goods_map_val(r13 + kR13Map3Off, key);
        const std::int64_t m4 = read_goods_map_val(r13 + kR13Map4Off, key);
        inline_c8d8a0(price_ctx, m4, m3);

        std::int64_t p_old = 0LL;
        if (!price_params || !eval_c8cfa0_inlined(price_ctx, blend_raw, *price_params, p_old)) {
            p_old = cb.finalize_price(price_ctx);
        }

        inline_c8d8a0(price_ctx, d.delta_b, wrap_add(demand_diff, d.delta_a));
        std::int64_t p_new = 0LL;
        if (!price_params || !eval_c8cfa0_inlined(price_ctx, blend_raw, *price_params, p_new)) {
            p_new = cb.finalize_price(price_ctx);
        }

        step_d_accumulate(r13, d, p_old, p_new, good_base_price_scaled(good), scale_r15);
    }

    store_pod<const unsigned char* const*>(rbp + kRbpItOff, it_end);
    return goods_visited;
}

struct PrologueGuard {
    std::uint64_t init_price_ctx = 0;
    std::uint64_t init_market_ctx = 0;
    std::uint64_t apply_orders = 0;
    std::uint64_t finalize_price = 0;
    std::uint64_t price_helper_a = 0;
    std::uint64_t price_helper_b = 0;
    std::uint64_t price_helper_min = 0;
    std::uint64_t shortage_helper = 0;
    std::uint64_t max_price = 0;
    std::uint64_t min_price = 0;
    std::uint64_t query_min = 0;
    std::uint64_t query_min_body = 0;
    std::uint64_t query_min_sell = 0;
    std::uint64_t query_min_buy = 0;
    std::uint64_t market_extra = 0;
    std::uint64_t market_extra_body = 0;
    std::uint64_t state_extra = 0;
    std::uint64_t state_extra_body = 0;
    std::uint64_t resolve_state_market = 0;
    std::uint64_t resolve_country = 0;
    std::uint64_t resolve_market = 0;
    bool valid = false;
};

// Captures entry bytes (plus unique body bytes for 3-4x colliding prologues) of every
// inlined native helper so delayed third-party hooks are detected before entering the fast loop.
inline PrologueGuard capture_prologue_guard(const unsigned char* base) noexcept {
    using market_delta_fast::load_pod;
    PrologueGuard g{};
    if (!base) return g;
    g.init_price_ctx = load_pod<std::uint64_t>(base + kRvaInitPriceCtx);
    g.init_market_ctx = load_pod<std::uint64_t>(base + kRvaInitMarketCtx);
    g.apply_orders = load_pod<std::uint64_t>(base + kRvaApplyOrders);
    g.finalize_price = load_pod<std::uint64_t>(base + kRvaFinalizePrice);
    g.price_helper_a = load_pod<std::uint64_t>(base + kRvaPriceHelperA);
    g.price_helper_b = load_pod<std::uint64_t>(base + kRvaPriceHelperB);
    g.price_helper_min = load_pod<std::uint64_t>(base + kRvaPriceHelperMin);
    g.shortage_helper = load_pod<std::uint64_t>(base + kRvaShortageHelper);
    g.max_price = load_pod<std::uint64_t>(base + kRvaMaxPrice);
    g.min_price = load_pod<std::uint64_t>(base + kRvaMinPrice);
    g.query_min = load_pod<std::uint64_t>(base + kRvaQueryMin);
    g.query_min_body = load_pod<std::uint64_t>(base + kRvaQueryMinBody);
    g.query_min_sell = load_pod<std::uint64_t>(base + kRvaQueryMinSell);
    g.query_min_buy = load_pod<std::uint64_t>(base + kRvaQueryMinBuy);
    g.market_extra = load_pod<std::uint64_t>(base + kRvaMarketExtraVal);
    g.market_extra_body = load_pod<std::uint64_t>(base + kRvaMarketExtraBody);
    g.state_extra = load_pod<std::uint64_t>(base + kRvaStateExtraVal);
    g.state_extra_body = load_pod<std::uint64_t>(base + kRvaStateExtraBody);
    g.resolve_state_market = load_pod<std::uint64_t>(base + kRvaResolveStateMarket);
    g.resolve_country = load_pod<std::uint64_t>(base + kRvaResolveCountry);
    g.resolve_market = load_pod<std::uint64_t>(base + kRvaResolveMarket);
    g.valid = true;
    return g;
}

inline bool prologue_guard_intact(const unsigned char* base, const PrologueGuard& g) noexcept {
    using market_delta_fast::load_pod;
    if (!base || !g.valid) return false;
    return load_pod<std::uint64_t>(base + kRvaInitPriceCtx) == g.init_price_ctx &&
           load_pod<std::uint64_t>(base + kRvaInitMarketCtx) == g.init_market_ctx &&
           load_pod<std::uint64_t>(base + kRvaApplyOrders) == g.apply_orders &&
           load_pod<std::uint64_t>(base + kRvaFinalizePrice) == g.finalize_price &&
           load_pod<std::uint64_t>(base + kRvaPriceHelperA) == g.price_helper_a &&
           load_pod<std::uint64_t>(base + kRvaPriceHelperB) == g.price_helper_b &&
           load_pod<std::uint64_t>(base + kRvaPriceHelperMin) == g.price_helper_min &&
           load_pod<std::uint64_t>(base + kRvaShortageHelper) == g.shortage_helper &&
           load_pod<std::uint64_t>(base + kRvaMaxPrice) == g.max_price &&
           load_pod<std::uint64_t>(base + kRvaMinPrice) == g.min_price &&
           load_pod<std::uint64_t>(base + kRvaQueryMin) == g.query_min &&
           load_pod<std::uint64_t>(base + kRvaQueryMinBody) == g.query_min_body &&
           load_pod<std::uint64_t>(base + kRvaQueryMinSell) == g.query_min_sell &&
           load_pod<std::uint64_t>(base + kRvaQueryMinBuy) == g.query_min_buy &&
           load_pod<std::uint64_t>(base + kRvaMarketExtraVal) == g.market_extra &&
           load_pod<std::uint64_t>(base + kRvaMarketExtraBody) == g.market_extra_body &&
           load_pod<std::uint64_t>(base + kRvaStateExtraVal) == g.state_extra &&
           load_pod<std::uint64_t>(base + kRvaStateExtraBody) == g.state_extra_body &&
           load_pod<std::uint64_t>(base + kRvaResolveStateMarket) == g.resolve_state_market &&
           load_pod<std::uint64_t>(base + kRvaResolveCountry) == g.resolve_country &&
           load_pod<std::uint64_t>(base + kRvaResolveMarket) == g.resolve_market;
}

inline constexpr std::uint32_t kDiffR13Acc = 1u << 0;
inline constexpr std::uint32_t kDiffR13Min = 1u << 1;
inline constexpr std::uint32_t kDiffPriceCtx = 1u << 2;
inline constexpr std::uint32_t kDiffIt = 1u << 3;
inline constexpr std::uint32_t kDiffSeed = 1u << 4;
inline constexpr std::uint32_t kDiffSeedMoved = 1u << 5;

struct ShadowSnapshot {
    unsigned char r13_acc[0x48u]{};
    unsigned char r13_min[0x10u]{};
    unsigned char price_ctx[kPriceCtxSize]{}; // Includes rbp+0x288 and rbp+0x290.
    const unsigned char* const* it = nullptr;
    std::uint32_t seed_count = 0;
};

inline void capture_shadow(ShadowSnapshot& out,
                           const unsigned char* rbp,
                           const unsigned char* r13,
                           const std::uint32_t* seed_ptr = nullptr) noexcept {
    std::memcpy(out.r13_acc, r13 + 0x00u, sizeof(out.r13_acc));
    std::memcpy(out.r13_min, r13 + kR13Min0Off, sizeof(out.r13_min));
    std::memcpy(out.price_ctx, rbp + kRbpPriceCtxOff, sizeof(out.price_ctx));
    out.it = market_delta_fast::load_pod<const unsigned char* const*>(rbp + kRbpItOff);
    out.seed_count = seed_ptr ? market_delta_fast::load_pod<std::uint32_t>(seed_ptr) : 0u;
}

inline void restore_shadow(const ShadowSnapshot& in,
                           unsigned char* rbp,
                           unsigned char* r13) noexcept {
    std::memcpy(r13 + 0x00u, in.r13_acc, sizeof(in.r13_acc));
    std::memcpy(r13 + kR13Min0Off, in.r13_min, sizeof(in.r13_min));
    std::memcpy(rbp + kRbpPriceCtxOff, in.price_ctx, sizeof(in.price_ctx));
    market_delta_fast::store_pod<const unsigned char* const*>(rbp + kRbpItOff, in.it);
}

inline std::uint32_t shadow_diff_mask(const ShadowSnapshot& a, const ShadowSnapshot& b) noexcept {
    std::uint32_t mask = 0u;
    if (std::memcmp(a.r13_acc, b.r13_acc, sizeof(a.r13_acc)) != 0) mask |= kDiffR13Acc;
    if (std::memcmp(a.r13_min, b.r13_min, sizeof(a.r13_min)) != 0) mask |= kDiffR13Min;
    if (std::memcmp(a.price_ctx, b.price_ctx, sizeof(a.price_ctx)) != 0) mask |= kDiffPriceCtx;
    if (a.it != b.it) mask |= kDiffIt;
    if (a.seed_count != b.seed_count) mask |= kDiffSeed;
    return mask;
}

inline bool shadow_equal(const ShadowSnapshot& a, const ShadowSnapshot& b) noexcept {
    return shadow_diff_mask(a, b) == 0u;
}

// Runs fast then authoritative ref after restore; returns mismatch bitmask (0 = exact match).
// Sets kDiffSeedMoved if either pass changed the RNG cursor relative to pre.
template <typename FastFn, typename RefFn>
inline std::uint32_t run_shadow_compare(unsigned char* rbp,
                                        unsigned char* r13,
                                        const std::uint32_t* seed_ptr,
                                        FastFn&& run_fast,
                                        RefFn&& run_ref) noexcept {
    ShadowSnapshot pre{};
    ShadowSnapshot fast_out{};
    ShadowSnapshot ref_out{};
    capture_shadow(pre, rbp, r13, seed_ptr);
    run_fast();
    capture_shadow(fast_out, rbp, r13, seed_ptr);
    restore_shadow(pre, rbp, r13);
    run_ref();
    capture_shadow(ref_out, rbp, r13, seed_ptr);
    std::uint32_t diff = shadow_diff_mask(fast_out, ref_out);
    if (seed_ptr && (fast_out.seed_count != pre.seed_count || ref_out.seed_count != pre.seed_count)) {
        diff |= kDiffSeedMoved;
    }
    return diff;
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow,
                                  unsigned long long calls,
                                  unsigned long long goods,
                                  unsigned long long fallbacks,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[diag_invest_eval] enabled=%u shadow=%u calls=%llu goods=%llu fallbacks=%llu "
        "shadow_checked=%llu shadow_mismatches=%llu\n",
        enabled, shadow, calls, goods, fallbacks, shadow_checked, shadow_mismatches);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

inline std::size_t format_summary_compact(char* buf, std::size_t cap,
                                          unsigned enabled, unsigned shadow,
                                          unsigned ext_hook, unsigned tripped,
                                          unsigned long long shadow_checked,
                                          unsigned long long shadow_mismatches,
                                          std::uint32_t first_diff_mask) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[diag_invest_eval] enabled=%u shadow=%u ext_hook=%u tripped=%u "
        "shadow_checked=%llu shadow_mismatches=%llu diff_mask=0x%x\n",
        enabled, shadow, ext_hook, tripped, shadow_checked, shadow_mismatches, first_diff_mask);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable);
std::size_t summary_compact(char* buf, std::size_t cap);
#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap);
#endif

} // namespace v3::invest_eval_fast
