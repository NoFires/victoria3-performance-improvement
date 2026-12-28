#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include "market_delta_fast.hpp"

// Clean C++ reimplementation of the 1.15.3 goods-map add/sub and value-ratio
// fast paths (inspired by MIT-licensed ideas in public Victoria 3 perf patches:
// direct 128-good bitset updates, eliminating integer-price *100000/100000
// round trips, and monotonic cursor lookup over sorted breakdown vectors).
namespace v3::goods_price_fast {

using market_delta_fast::fixed_div_100k;
using market_delta_fast::highest_bit_128;
using market_delta_fast::kMaxGoodsBitsetBits;
using market_delta_fast::load_pod;
using market_delta_fast::store_pod;

constexpr std::size_t kBreakdownStride = 0x20u;

struct PriceAccumCtx {
    const std::uint8_t* filter_type;  // +0x00 (4 = all types; else match good+0x41)
    std::int64_t* sum_value;          // +0x08
    const unsigned char* map;         // +0x10
    std::int64_t* sum_breakdown;      // +0x18
};
static_assert(sizeof(PriceAccumCtx) == 0x20);

inline std::uint64_t mask_bits_lt(std::uint64_t bits, int limit) noexcept {
    if (limit <= 0) return 0ULL;
    if (limit >= 64) return bits;
    return bits & ((1ULL << limit) - 1ULL);
}

// Exact replica of MSVC lower_bound at 0x1489b80 over sorted breakdown entries.
inline std::int32_t find_breakdown_lower_bound(const unsigned char* bd_arr,
                                               std::int32_t bd_len,
                                               std::int32_t good_idx) noexcept {
    if (!bd_arr || bd_len <= 0) return -1;
    std::size_t first = 0;
    std::size_t count = static_cast<std::size_t>(bd_len);
    while (count > 0) {
        const std::size_t half = count >> 1;
        const std::size_t mid = first + half;
        const std::int32_t key =
            load_pod<std::int16_t>(bd_arr + mid * kBreakdownStride);
        if (key < good_idx) {
            first = mid + 1;
            count -= half + 1;
        } else {
            count = half;
        }
    }
    if (first >= static_cast<std::size_t>(bd_len)) return -1;
    const std::int32_t found_key =
        load_pod<std::int16_t>(bd_arr + first * kBreakdownStride);
    return (found_key == good_idx) ? static_cast<std::int32_t>(first) : -1;
}

inline bool is_breakdown_sorted(const unsigned char* bd_arr, std::int32_t bd_len) noexcept {
    if (bd_len <= 1) return true;
    if (!bd_arr) return false;
    std::int16_t prev = load_pod<std::int16_t>(bd_arr);
    for (std::int32_t i = 1; i < bd_len; ++i) {
        const std::int16_t cur =
            load_pod<std::int16_t>(bd_arr + static_cast<std::size_t>(i) * kBreakdownStride);
        if (cur < prev) return false;
        prev = cur;
    }
    return true;
}

inline bool sum_breakdown_entry_checked(const unsigned char* entry, std::int64_t& out) noexcept {
    const std::int64_t v0 = load_pod<std::int64_t>(entry + 0x08u);
    const std::int64_t v1 = load_pod<std::int64_t>(entry + 0x10u);
    const std::int64_t v2 = load_pod<std::int64_t>(entry + 0x18u);
    std::int64_t s = 0;
    if (__builtin_add_overflow(v0, v1, &s) || __builtin_add_overflow(s, v2, &s)) {
        return false;
    }
    out = s;
    return true;
}

// Fast bit-exact replica of 0x148b030 (Subtract=false) and 0x148b170 (Subtract=true).
// Returns false with dst untouched on any fallback condition (including zero-clear when
// dst->keep_zero == 0, non-empty src breakdown, unallocated dst, aliasing, or >128 goods).
template <bool Subtract>
inline bool apply_goods_map_fast(unsigned char* dst,
                                 const unsigned char* src,
                                 const unsigned char* goods_mgr) noexcept {
    if (!dst || !src || dst == src || !goods_mgr) return false;
    if (load_pod<std::int32_t>(goods_mgr + 0xf08u) != 0) return false;
    if (load_pod<std::int32_t>(src + 0x3cu) != 0) return false;

    const std::uint64_t raw_b0 = load_pod<std::uint64_t>(src + 0x20u);
    const std::uint64_t raw_b1 = load_pod<std::uint64_t>(src + 0x28u);
    if ((raw_b0 | raw_b1) == 0ULL) return true;

    const std::int32_t goods_count = load_pod<std::int32_t>(goods_mgr + 0x8cu);
    if (goods_count < 0 || goods_count > kMaxGoodsBitsetBits) return false;

    const auto* const src_arr = load_pod<const std::int64_t*>(src + 0x08u);
    const std::int32_t src_len = load_pod<std::int32_t>(src + 0x14u);
    const int hi = highest_bit_128(raw_b0, raw_b1);
    if (!src_arr || hi >= src_len) return false;

    const std::uint64_t b0 = mask_bits_lt(raw_b0, goods_count);
    const std::uint64_t b1 = mask_bits_lt(raw_b1, goods_count - 64);
    if ((b0 | b1) == 0ULL) return true;

    auto* const dst_arr = load_pod<std::int64_t*>(dst + 0x08u);
    const std::int32_t dst_len = load_pod<std::int32_t>(dst + 0x14u);
    if (!dst_arr || dst_len < goods_count) return false;

    std::uint64_t d0 = load_pod<std::uint64_t>(dst + 0x20u);
    std::uint64_t d1 = load_pod<std::uint64_t>(dst + 0x28u);
    const bool keep_zero = load_pod<std::int32_t>(dst + 0x48u) != 0;

    // Pre-scan overlapping bits before mutating dst so any zero-clear falls back cleanly.
    if (!keep_zero) {
        std::uint64_t ov[2] = {b0 & d0, b1 & d1};
        for (int w = 0; w < 2; ++w) {
            std::uint64_t mask = ov[w];
            while (mask != 0ULL) {
                const int bit = __builtin_ctzll(mask);
                mask &= mask - 1ULL;
                const int g = (w << 6) + bit;
                const std::uint64_t delta = static_cast<std::uint64_t>(src_arr[g]);
                if (delta == 0ULL) continue;
                const std::uint64_t old_v = static_cast<std::uint64_t>(dst_arr[g]);
                const std::uint64_t next_v = Subtract ? (old_v - delta) : (old_v + delta);
                if (next_v == 0ULL) return false;
            }
        }
    }

    const std::uint64_t src_words[2] = {b0, b1};
    std::uint64_t dst_words[2] = {d0, d1};
    for (int w = 0; w < 2; ++w) {
        std::uint64_t mask = src_words[w];
        while (mask != 0ULL) {
            const int bit = __builtin_ctzll(mask);
            const std::uint64_t bit_mask = 1ULL << bit;
            mask &= mask - 1ULL;
            const int g = (w << 6) + bit;
            const std::uint64_t delta = static_cast<std::uint64_t>(src_arr[g]);
            if (delta == 0ULL) continue;
            const std::uint64_t old_v = (dst_words[w] & bit_mask)
                ? static_cast<std::uint64_t>(dst_arr[g])
                : 0ULL;
            const std::uint64_t next_v = Subtract ? (old_v - delta) : (old_v + delta);
            dst_arr[g] = static_cast<std::int64_t>(next_v);
            dst_words[w] |= bit_mask;
        }
    }
    store_pod<std::uint64_t>(dst + 0x20u, dst_words[0]);
    store_pod<std::uint64_t>(dst + 0x28u, dst_words[1]);
    return true;
}

// Fast exact replica of 0x148a380(map, out, filter_type).
// Eliminates integer-price *100000/100000 round trips and replaces per-good binary
// search with a monotonic cursor over sorted breakdown entries.
// Falls back (returns false, *out untouched) on unsorted breakdown or int64 overflow.
inline bool eval_148a380_fast(const unsigned char* map,
                              std::int64_t* out,
                              std::uint8_t filter_type,
                              const unsigned char* goods_mgr) noexcept {
    if (!map || !out) return false;
    const std::uint64_t b0 = load_pod<std::uint64_t>(map + 0x20u);
    const std::uint64_t b1 = load_pod<std::uint64_t>(map + 0x28u);
    if ((b0 | b1) == 0ULL) {
        *out = 0;
        return true;
    }
    if (!goods_mgr || load_pod<std::int32_t>(goods_mgr + 0xf08u) != 0) return false;
    const std::int32_t goods_count = load_pod<std::int32_t>(goods_mgr + 0x8cu);
    if (goods_count < 0 || goods_count > kMaxGoodsBitsetBits) return false;
    const auto* const goods_arr = load_pod<const unsigned char* const*>(goods_mgr + 0x80u);
    const auto* const map_arr = load_pod<const std::int64_t*>(map + 0x08u);
    const std::int32_t arr_len = load_pod<std::int32_t>(map + 0x14u);
    const int hi = highest_bit_128(b0, b1);
    if (!goods_arr || !map_arr || hi >= goods_count || hi >= arr_len) return false;

    const std::int32_t bd_len = load_pod<std::int32_t>(map + 0x3cu);
    if (bd_len < 0) return false;
    const auto* const bd_arr = (bd_len > 0)
        ? load_pod<const unsigned char*>(map + 0x30u)
        : nullptr;
    if (bd_len > 0 && !is_breakdown_sorted(bd_arr, bd_len)) return false;

    std::int64_t sum_val = 0;
    std::int64_t sum_bd = 0;
    std::int32_t bd_cursor = 0;
    const std::uint64_t words[2] = {b0, b1};

    for (int w = 0; w < 2; ++w) {
        std::uint64_t mask = words[w];
        while (mask != 0ULL) {
            const int bit = __builtin_ctzll(mask);
            mask &= mask - 1ULL;
            const std::int32_t g = (w << 6) + bit;
            const unsigned char* const good = goods_arr[g];
            if (!good) return false;
            if (filter_type != 4u && load_pod<std::uint8_t>(good + 0x41u) != filter_type) {
                continue;
            }
            const std::int16_t bp = load_pod<std::int16_t>(good + 0x44u);
            const std::int64_t price = (bp > 0) ? static_cast<std::int64_t>(bp) : 1LL;
            std::int64_t term = 0;
            if (__builtin_mul_overflow(map_arr[g], price, &term) ||
                __builtin_add_overflow(sum_val, term, &sum_val)) {
                return false;
            }
            if (bd_cursor < bd_len) {
                while (bd_cursor < bd_len &&
                       load_pod<std::int16_t>(bd_arr + static_cast<std::size_t>(bd_cursor) *
                                                           kBreakdownStride) < g) {
                    ++bd_cursor;
                }
                if (bd_cursor < bd_len &&
                    load_pod<std::int16_t>(bd_arr + static_cast<std::size_t>(bd_cursor) *
                                                        kBreakdownStride) == g) {
                    std::int64_t bd_sum = 0;
                    std::int64_t bd_term = 0;
                    if (!sum_breakdown_entry_checked(
                            bd_arr + static_cast<std::size_t>(bd_cursor) * kBreakdownStride,
                            bd_sum) ||
                        __builtin_mul_overflow(bd_sum, price, &bd_term) ||
                        __builtin_add_overflow(sum_bd, bd_term, &sum_bd)) {
                        return false;
                    }
                }
            }
        }
    }

    if (sum_val <= 0 || sum_bd <= 0) {
        *out = 0;
        return true;
    }
    *out = fixed_div_100k(sum_bd, sum_val);
    return true;
}

// Fast exact replica of 0x148a570(ctx, good_idx).
// Falls back (returns false with ctx outputs untouched) on any guard failure or int64 overflow.
inline bool eval_148a570_fast(const PriceAccumCtx* ctx,
                              std::int32_t good_idx,
                              const unsigned char* goods_mgr) noexcept {
    if (!ctx || !ctx->filter_type || !ctx->sum_value || !ctx->map || !ctx->sum_breakdown ||
        !goods_mgr) {
        return false;
    }
    if (load_pod<std::int32_t>(goods_mgr + 0xf08u) != 0) return false;
    const std::int32_t goods_count = load_pod<std::int32_t>(goods_mgr + 0x8cu);
    if (goods_count < 0 || goods_count > kMaxGoodsBitsetBits ||
        good_idx < 0 || good_idx >= goods_count) {
        return false;
    }
    const auto* const goods_arr = load_pod<const unsigned char* const*>(goods_mgr + 0x80u);
    if (!goods_arr) return false;
    const unsigned char* const good = goods_arr[good_idx];
    if (!good) return false;

    const std::uint8_t filter = *ctx->filter_type;
    if (filter != 4u && load_pod<std::uint8_t>(good + 0x41u) != filter) {
        return true;
    }

    const auto* const map_arr = load_pod<const std::int64_t*>(ctx->map + 0x08u);
    const std::int32_t arr_len = load_pod<std::int32_t>(ctx->map + 0x14u);
    if (!map_arr || good_idx >= arr_len) return false;

    const std::int16_t bp = load_pod<std::int16_t>(good + 0x44u);
    const std::int64_t price = (bp > 0) ? static_cast<std::int64_t>(bp) : 1LL;
    std::int64_t val_term = 0;
    std::int64_t new_sum_val = 0;
    if (__builtin_mul_overflow(map_arr[good_idx], price, &val_term) ||
        __builtin_add_overflow(*ctx->sum_value, val_term, &new_sum_val)) {
        return false;
    }

    const std::int32_t bd_len = load_pod<std::int32_t>(ctx->map + 0x3cu);
    if (bd_len < 0) return false;
    std::int64_t new_sum_bd = *ctx->sum_breakdown;
    bool has_bd = false;
    if (bd_len > 0) {
        const auto* const bd_arr = load_pod<const unsigned char*>(ctx->map + 0x30u);
        if (!bd_arr) return false;
        const std::int32_t pos = find_breakdown_lower_bound(bd_arr, bd_len, good_idx);
        if (pos >= 0) {
            std::int64_t bd_sum = 0;
            std::int64_t bd_term = 0;
            if (!sum_breakdown_entry_checked(
                    bd_arr + static_cast<std::size_t>(pos) * kBreakdownStride, bd_sum) ||
                __builtin_mul_overflow(bd_sum, price, &bd_term) ||
                __builtin_add_overflow(new_sum_bd, bd_term, &new_sum_bd)) {
                return false;
            }
            has_bd = true;
        }
    }

    *ctx->sum_value = new_sum_val;
    if (has_bd) *ctx->sum_breakdown = new_sum_bd;
    return true;
}

bool prepare(unsigned char* base, bool enabled);
// out[0] = fast_goods_add, out[1] = fast_goods_sub,
// out[2] = fast_148a380,   out[3] = fast_148a570
void stats(unsigned long long* out) noexcept;

} // namespace v3::goods_price_fast
