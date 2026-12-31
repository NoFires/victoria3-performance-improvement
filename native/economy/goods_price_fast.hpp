#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#if defined(__x86_64__) || defined(_M_X64)
#include <cpuid.h>
#include <emmintrin.h>
#include <immintrin.h>
#endif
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
constexpr int kDenseSimdPopcntThreshold = 24;

struct BreakdownEntry {
    std::int16_t good_id;
    std::int16_t pad0;
    std::int32_t pad1;
    std::int64_t v0;
    std::int64_t v1;
    std::int64_t v2;
};
static_assert(sizeof(BreakdownEntry) == kBreakdownStride);

enum class DenseOpStatus : std::uint8_t {
    Ok = 0,
    FallbackNative = 1,
    FallbackScalar = 2,
};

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

// Lock-free, constructor-free CPUID + XGETBV probe for AVX2 (zero emutls / zero global -mavx2).
inline bool detect_avx2_uncached() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx) || eax < 7u) return false;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx)) return false;
    constexpr unsigned int kOsxsave = 1u << 27;
    constexpr unsigned int kAvx = 1u << 28;
    if ((ecx & (kOsxsave | kAvx)) != (kOsxsave | kAvx)) return false;
    unsigned int xcr0_lo = 0, xcr0_hi = 0;
    __asm__ volatile("xgetbv" : "=a"(xcr0_lo), "=d"(xcr0_hi) : "c"(0));
    if ((xcr0_lo & 0x6u) != 0x6u) return false;
    if (!__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx)) return false;
    return (ebx & (1u << 5)) != 0u;
#else
    return false;
#endif
}

inline std::atomic<int> g_has_avx2_cache{-1};

inline bool has_avx2() noexcept {
    int state = g_has_avx2_cache.load(std::memory_order_relaxed);
    if (state < 0) {
        state = detect_avx2_uncached() ? 1 : 0;
        g_has_avx2_cache.store(state, std::memory_order_relaxed);
    }
    return state == 1;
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

inline bool is_breakdown_strictly_sorted(const unsigned char* bd_arr,
                                         std::int32_t bd_len) noexcept {
    if (bd_len <= 0) return true;
    if (!bd_arr) return false;
    std::int16_t prev = load_pod<std::int16_t>(bd_arr);
    for (std::int32_t i = 1; i < bd_len; ++i) {
        const std::int16_t cur =
            load_pod<std::int16_t>(bd_arr + static_cast<std::size_t>(i) * kBreakdownStride);
        if (cur <= prev) return false;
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

inline bool bitmap_has(std::uint64_t b0, std::uint64_t b1, std::int32_t g) noexcept {
    if (g < 0 || g >= kMaxGoodsBitsetBits) return false;
    const std::uint64_t word = (g < 64) ? b0 : b1;
    return ((word >> (g & 63)) & 1ULL) != 0ULL;
}

// Computes exact merged breakdown entries for 0x148b030 (+100000) / 0x148b170 (-100000),
// matching 0x1489e00 without engine allocator calls. Falls back on unsorted/duplicate keys,
// INT64_MIN negation, out-of-range good IDs, or capacity growth required.
template <bool Subtract>
inline bool plan_breakdown_merge_fast(unsigned char* dst,
                                      const unsigned char* src,
                                      std::int32_t goods_count,
                                      std::uint64_t dst_b0_after,
                                      std::uint64_t dst_b1_after,
                                      BreakdownEntry (&out_buf)[kMaxGoodsBitsetBits],
                                      std::int32_t& out_len) noexcept {
    const std::int32_t src_len = load_pod<std::int32_t>(src + 0x3cu);
    const std::int32_t dst_len = load_pod<std::int32_t>(dst + 0x3cu);
    const std::int32_t dst_cap = load_pod<std::int32_t>(dst + 0x38u);
    if (src_len <= 0 || dst_len < 0 || dst_cap < dst_len ||
        src_len > kMaxGoodsBitsetBits || dst_len > kMaxGoodsBitsetBits) {
        return false;
    }
    const unsigned char* const src_arr = load_pod<const unsigned char*>(src + 0x30u);
    const unsigned char* const dst_arr = load_pod<const unsigned char*>(dst + 0x30u);
    if (!src_arr || (dst_len > 0 && !dst_arr)) return false;
    if (!is_breakdown_strictly_sorted(src_arr, src_len) ||
        !is_breakdown_strictly_sorted(dst_arr, dst_len)) {
        return false;
    }

    auto read_entry = [](const unsigned char* base, std::int32_t idx) noexcept -> BreakdownEntry {
        BreakdownEntry e{};
        std::memcpy(&e, base + static_cast<std::size_t>(idx) * kBreakdownStride, kBreakdownStride);
        return e;
    };
    auto apply_delta = [](std::int64_t dv, std::int64_t sv, std::int64_t& out) noexcept -> bool {
        if constexpr (Subtract) {
            if (sv == (-9223372036854775807LL - 1LL)) return false;
            out = static_cast<std::int64_t>(
                static_cast<std::uint64_t>(dv) - static_cast<std::uint64_t>(sv));
        } else {
            out = static_cast<std::int64_t>(
                static_cast<std::uint64_t>(dv) + static_cast<std::uint64_t>(sv));
        }
        return true;
    };

    std::int32_t i = 0;
    std::int32_t j = 0;
    std::int32_t n = 0;
    const std::int32_t max_out = (dst_cap < kMaxGoodsBitsetBits) ? dst_cap : kMaxGoodsBitsetBits;
    while (i < dst_len || j < src_len) {
        const bool have_d = (i < dst_len);
        const bool have_s = (j < src_len);
        const std::int16_t dk = have_d ? load_pod<std::int16_t>(dst_arr + static_cast<std::size_t>(i) * kBreakdownStride) : 0;
        const std::int16_t sk = have_s ? load_pod<std::int16_t>(src_arr + static_cast<std::size_t>(j) * kBreakdownStride) : 0;
        if (have_d && (dk < 0 || dk >= goods_count)) return false;
        if (have_s && (sk < 0 || sk >= goods_count)) return false;

        if (!have_s || (have_d && dk < sk)) {
            if (n >= max_out) return false;
            out_buf[n++] = read_entry(dst_arr, i++);
        } else if (have_d && dk == sk) {
            const BreakdownEntry de = read_entry(dst_arr, i++);
            const BreakdownEntry se = read_entry(src_arr, j++);
            if (!bitmap_has(dst_b0_after, dst_b1_after, dk)) {
                continue;  // 0x1489e00 erases entry when dst bitmap bit is clear.
            }
            BreakdownEntry me = de;
            if (!apply_delta(de.v0, se.v0, me.v0) ||
                !apply_delta(de.v1, se.v1, me.v1) ||
                !apply_delta(de.v2, se.v2, me.v2)) {
                return false;
            }
            if ((me.v0 | me.v1 | me.v2) == 0LL) continue;
            if (n >= max_out) return false;
            out_buf[n++] = me;
        } else {
            const BreakdownEntry se = read_entry(src_arr, j++);
            if (!bitmap_has(dst_b0_after, dst_b1_after, sk)) {
                continue;
            }
            if ((se.v0 | se.v1 | se.v2) == 0LL) {
                if (dst_len >= dst_cap) return false;
                continue;
            }
            BreakdownEntry me{};
            me.good_id = sk;
            if (!apply_delta(0LL, se.v0, me.v0) ||
                !apply_delta(0LL, se.v1, me.v1) ||
                !apply_delta(0LL, se.v2, me.v2)) {
                return false;
            }
            if ((me.v0 | me.v1 | me.v2) == 0LL) continue;
            if (n >= max_out) return false;
            out_buf[n++] = me;
        }
    }
    if (n > 0 && !dst_arr) return false;
    out_len = n;
    return true;
}

template <bool Subtract>
inline bool apply_goods_map_scalar(std::int64_t* dst_arr,
                                   const std::int64_t* src_arr,
                                   std::uint64_t b0,
                                   std::uint64_t b1,
                                   std::uint64_t& d0,
                                   std::uint64_t& d1,
                                   bool keep_zero) noexcept {
    if (!keep_zero) {
        const std::uint64_t ov[2] = {b0 & d0, b1 & d1};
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
    d0 = dst_words[0];
    d1 = dst_words[1];
    return true;
}

#if defined(__x86_64__) || defined(_M_X64)
template <bool Subtract>
inline DenseOpStatus apply_goods_map_dense_sse2(std::int64_t* dst_arr,
                                                const std::int64_t* src_arr,
                                                std::int32_t goods_count,
                                                std::uint64_t b0,
                                                std::uint64_t b1,
                                                std::uint64_t& d0,
                                                std::uint64_t& d1,
                                                bool keep_zero) noexcept {
    std::int64_t staged[kMaxGoodsBitsetBits];
    std::uint64_t out_d[2] = {d0, d1};
    const std::uint64_t src_words[2] = {b0, b1};
    const __m128i zero = _mm_setzero_si128();
    const std::int32_t vec_end = goods_count & ~1;

    for (std::int32_t i = 0; i < vec_end; i += 2) {
        const int w = i >> 6;
        const int sh = i & 63;
        const std::uint64_t sm = (src_words[w] >> sh) & 3ULL;
        if (sm == 0ULL) continue;

        const std::uint64_t dm = (out_d[w] >> sh) & 3ULL;
        const __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src_arr + i));
        const __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst_arr + i));
        const __m128i smask = _mm_set_epi64x((sm & 2ULL) ? -1LL : 0LL, (sm & 1ULL) ? -1LL : 0LL);
        const __m128i dmask = _mm_set_epi64x((dm & 2ULL) ? -1LL : 0LL, (dm & 1ULL) ? -1LL : 0LL);
        const __m128i snz = _mm_xor_si128(_mm_cmpeq_epi32(s, zero), _mm_set1_epi32(-1));
        const __m128i snz_hi = _mm_shuffle_epi32(snz, _MM_SHUFFLE(2, 3, 0, 1));
        const __m128i active = _mm_and_si128(smask, _mm_or_si128(snz, snz_hi));
        const __m128i delta = _mm_and_si128(s, active);
        const __m128i old_v = _mm_and_si128(d, dmask);
        const __m128i next_v = Subtract ? _mm_sub_epi64(old_v, delta) : _mm_add_epi64(old_v, delta);

        // Signed int64 overflow check on active lanes -> fall back to scalar for exact parity.
        const __m128i sign_diff = _mm_xor_si128(old_v, delta);
        const __m128i sign_res = _mm_xor_si128(old_v, next_v);
        const __m128i ov = _mm_and_si128(active, Subtract ? _mm_and_si128(sign_diff, sign_res)
                                                          : _mm_andnot_si128(sign_diff, sign_res));
        if (_mm_movemask_pd(_mm_castsi128_pd(ov)) != 0) {
            return DenseOpStatus::FallbackScalar;
        }

        const __m128i is_zero32 = _mm_cmpeq_epi32(next_v, zero);
        const __m128i is_zero64 = _mm_and_si128(is_zero32, _mm_shuffle_epi32(is_zero32, _MM_SHUFFLE(2, 3, 0, 1)));
        if (!keep_zero) {
            const __m128i clr = _mm_and_si128(_mm_and_si128(active, dmask), is_zero64);
            if (_mm_movemask_pd(_mm_castsi128_pd(clr)) != 0) {
                return DenseOpStatus::FallbackNative;
            }
        }

        const __m128i blended = _mm_or_si128(_mm_and_si128(active, next_v),
                                             _mm_andnot_si128(active, d));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(staged + i), blended);
        const int active_bits = _mm_movemask_pd(_mm_castsi128_pd(active));
        out_d[w] |= (static_cast<std::uint64_t>(active_bits) << sh);
    }

    // Handle odd tail lane (goods_count & 1).
    for (std::int32_t i = vec_end; i < goods_count; ++i) {
        const int w = i >> 6;
        const std::uint64_t bit_mask = 1ULL << (i & 63);
        if ((src_words[w] & bit_mask) == 0ULL) continue;
        const std::int64_t delta = src_arr[i];
        if (delta == 0LL) continue;
        const bool was_set = (out_d[w] & bit_mask) != 0ULL;
        const std::int64_t old_v = was_set ? dst_arr[i] : 0LL;
        std::int64_t next_v = 0;
        const bool ov = Subtract ? __builtin_sub_overflow(old_v, delta, &next_v)
                                 : __builtin_add_overflow(old_v, delta, &next_v);
        if (ov) return DenseOpStatus::FallbackScalar;
        if (!keep_zero && was_set && next_v == 0LL) return DenseOpStatus::FallbackNative;
        staged[i] = next_v;
        out_d[w] |= bit_mask;
    }

    // Commit staged chunks only after all overflow/zero-clear checks pass.
    for (std::int32_t i = 0; i < vec_end; i += 2) {
        const int w = i >> 6;
        const int sh = i & 63;
        if (((src_words[w] >> sh) & 3ULL) == 0ULL) continue;
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst_arr + i),
                         _mm_loadu_si128(reinterpret_cast<const __m128i*>(staged + i)));
    }
    for (std::int32_t i = vec_end; i < goods_count; ++i) {
        const int w = i >> 6;
        const std::uint64_t bit_mask = 1ULL << (i & 63);
        if ((src_words[w] & bit_mask) != 0ULL && src_arr[i] != 0LL) {
            dst_arr[i] = staged[i];
        }
    }
    d0 = out_d[0];
    d1 = out_d[1];
    return DenseOpStatus::Ok;
}

template <bool Subtract>
__attribute__((target("avx2")))
inline DenseOpStatus apply_goods_map_dense_avx2(std::int64_t* dst_arr,
                                                const std::int64_t* src_arr,
                                                std::int32_t goods_count,
                                                std::uint64_t b0,
                                                std::uint64_t b1,
                                                std::uint64_t& d0,
                                                std::uint64_t& d1,
                                                bool keep_zero) noexcept {
    std::int64_t staged[kMaxGoodsBitsetBits];
    std::uint64_t out_d[2] = {d0, d1};
    const std::uint64_t src_words[2] = {b0, b1};
    const __m256i zero = _mm256_setzero_si256();
    const std::int32_t vec_end = goods_count & ~3;

    for (std::int32_t i = 0; i < vec_end; i += 4) {
        const int w = i >> 6;
        const int sh = i & 63;
        const std::uint64_t sm = (src_words[w] >> sh) & 0xFULL;
        if (sm == 0ULL) continue;

        const std::uint64_t dm = (out_d[w] >> sh) & 0xFULL;
        const __m256i s = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src_arr + i));
        const __m256i d = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst_arr + i));
        const __m256i smask = _mm256_set_epi64x((sm & 8ULL) ? -1LL : 0LL, (sm & 4ULL) ? -1LL : 0LL,
                                                (sm & 2ULL) ? -1LL : 0LL, (sm & 1ULL) ? -1LL : 0LL);
        const __m256i dmask = _mm256_set_epi64x((dm & 8ULL) ? -1LL : 0LL, (dm & 4ULL) ? -1LL : 0LL,
                                                (dm & 2ULL) ? -1LL : 0LL, (dm & 1ULL) ? -1LL : 0LL);
        const __m256i is_s_zero = _mm256_cmpeq_epi64(s, zero);
        const __m256i active = _mm256_andnot_si256(is_s_zero, smask);
        const __m256i delta = _mm256_and_si256(s, active);
        const __m256i old_v = _mm256_and_si256(d, dmask);
        const __m256i next_v = Subtract ? _mm256_sub_epi64(old_v, delta)
                                        : _mm256_add_epi64(old_v, delta);

        const __m256i sign_diff = _mm256_xor_si256(old_v, delta);
        const __m256i sign_res = _mm256_xor_si256(old_v, next_v);
        const __m256i ov = _mm256_and_si256(active, Subtract ? _mm256_and_si256(sign_diff, sign_res)
                                                             : _mm256_andnot_si256(sign_diff, sign_res));
        if (_mm256_movemask_pd(_mm256_castsi256_pd(ov)) != 0) {
            return DenseOpStatus::FallbackScalar;
        }

        if (!keep_zero) {
            const __m256i clr = _mm256_and_si256(_mm256_and_si256(active, dmask),
                                                 _mm256_cmpeq_epi64(next_v, zero));
            if (_mm256_movemask_pd(_mm256_castsi256_pd(clr)) != 0) {
                return DenseOpStatus::FallbackNative;
            }
        }

        const __m256i blended = _mm256_blendv_epi8(d, next_v, active);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(staged + i), blended);
        const int active_bits = _mm256_movemask_pd(_mm256_castsi256_pd(active));
        out_d[w] |= (static_cast<std::uint64_t>(active_bits) << sh);
    }

    for (std::int32_t i = vec_end; i < goods_count; ++i) {
        const int w = i >> 6;
        const std::uint64_t bit_mask = 1ULL << (i & 63);
        if ((src_words[w] & bit_mask) == 0ULL) continue;
        const std::int64_t delta = src_arr[i];
        if (delta == 0LL) continue;
        const bool was_set = (out_d[w] & bit_mask) != 0ULL;
        const std::int64_t old_v = was_set ? dst_arr[i] : 0LL;
        std::int64_t next_v = 0;
        const bool ov = Subtract ? __builtin_sub_overflow(old_v, delta, &next_v)
                                 : __builtin_add_overflow(old_v, delta, &next_v);
        if (ov) return DenseOpStatus::FallbackScalar;
        if (!keep_zero && was_set && next_v == 0LL) return DenseOpStatus::FallbackNative;
        staged[i] = next_v;
        out_d[w] |= bit_mask;
    }

    for (std::int32_t i = 0; i < vec_end; i += 4) {
        const int w = i >> 6;
        const int sh = i & 63;
        if (((src_words[w] >> sh) & 0xFULL) == 0ULL) continue;
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst_arr + i),
                            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(staged + i)));
    }
    for (std::int32_t i = vec_end; i < goods_count; ++i) {
        const int w = i >> 6;
        const std::uint64_t bit_mask = 1ULL << (i & 63);
        if ((src_words[w] & bit_mask) != 0ULL && src_arr[i] != 0LL) {
            dst_arr[i] = staged[i];
        }
    }
    d0 = out_d[0];
    d1 = out_d[1];
    return DenseOpStatus::Ok;
}
#endif

// Fast bit-exact replica of 0x148b030 (Subtract=false) and 0x148b170 (Subtract=true).
// Supports dense CPUID-dispatched AVX2/SSE2 (popcnt >= 24) with signed-overflow fallback
// to scalar and two-pointer ordered breakdown merge (no engine allocator calls).
// Returns false with dst untouched on any fallback condition.
template <bool Subtract>
inline bool apply_goods_map_fast(unsigned char* dst,
                                 const unsigned char* src,
                                 const unsigned char* goods_mgr) noexcept {
    if (!dst || !src || dst == src || !goods_mgr) return false;
    if (load_pod<std::int32_t>(goods_mgr + 0xf08u) != 0) return false;

    const std::int32_t src_bd_len = load_pod<std::int32_t>(src + 0x3cu);
    if (src_bd_len < 0) return false;

    const std::uint64_t raw_b0 = load_pod<std::uint64_t>(src + 0x20u);
    const std::uint64_t raw_b1 = load_pod<std::uint64_t>(src + 0x28u);
    if ((raw_b0 | raw_b1) == 0ULL && src_bd_len == 0) return true;

    const std::int32_t goods_count = load_pod<std::int32_t>(goods_mgr + 0x8cu);
    if (goods_count < 0 || goods_count > kMaxGoodsBitsetBits) return false;

    const auto* const src_arr = load_pod<const std::int64_t*>(src + 0x08u);
    const std::int32_t src_len = load_pod<std::int32_t>(src + 0x14u);
    const int hi = highest_bit_128(raw_b0, raw_b1);
    if ((raw_b0 | raw_b1) != 0ULL && (!src_arr || hi >= src_len)) return false;

    const std::uint64_t b0 = mask_bits_lt(raw_b0, goods_count);
    const std::uint64_t b1 = mask_bits_lt(raw_b1, goods_count - 64);
    if ((b0 | b1) == 0ULL && src_bd_len == 0) return true;

    auto* const dst_arr = load_pod<std::int64_t*>(dst + 0x08u);
    const std::int32_t dst_len = load_pod<std::int32_t>(dst + 0x14u);
    if ((b0 | b1) != 0ULL && (!dst_arr || dst_len < goods_count || dst_arr == src_arr)) {
        return false;
    }

    std::uint64_t d0 = load_pod<std::uint64_t>(dst + 0x20u);
    std::uint64_t d1 = load_pod<std::uint64_t>(dst + 0x28u);
    const bool keep_zero = load_pod<std::int32_t>(dst + 0x48u) != 0;

    // If src has breakdown entries, validate & plan the merged breakdown BEFORE mutating dst.
    BreakdownEntry merged_bd[kMaxGoodsBitsetBits];
    std::int32_t merged_bd_len = 0;
    if (src_bd_len > 0) {
        std::uint64_t after_words[2] = {d0, d1};
        const std::uint64_t src_words[2] = {b0, b1};
        for (int w = 0; w < 2; ++w) {
            std::uint64_t mask = src_words[w];
            while (mask != 0ULL) {
                const int bit = __builtin_ctzll(mask);
                const std::uint64_t bit_mask = 1ULL << bit;
                mask &= mask - 1ULL;
                const int g = (w << 6) + bit;
                const std::uint64_t delta = static_cast<std::uint64_t>(src_arr[g]);
                if (delta == 0ULL) continue;
                if (!keep_zero && (d0 & bit_mask) != 0ULL && w == 0) {
                    if ((static_cast<std::uint64_t>(dst_arr[g]) + (Subtract ? -delta : delta)) == 0ULL) {
                        return false;
                    }
                } else if (!keep_zero && (d1 & bit_mask) != 0ULL && w == 1) {
                    if ((static_cast<std::uint64_t>(dst_arr[g]) + (Subtract ? -delta : delta)) == 0ULL) {
                        return false;
                    }
                }
                after_words[w] |= bit_mask;
            }
        }
        if (!plan_breakdown_merge_fast<Subtract>(
                dst, src, goods_count, after_words[0], after_words[1],
                merged_bd, merged_bd_len)) {
            return false;
        }
    }

    if ((b0 | b1) != 0ULL) {
#if defined(__x86_64__) || defined(_M_X64)
        const int active_bits = __builtin_popcountll(b0) + __builtin_popcountll(b1);
        if (active_bits >= kDenseSimdPopcntThreshold && src_len >= goods_count) {
            const DenseOpStatus st = has_avx2()
                ? apply_goods_map_dense_avx2<Subtract>(
                      dst_arr, src_arr, goods_count, b0, b1, d0, d1, keep_zero)
                : apply_goods_map_dense_sse2<Subtract>(
                      dst_arr, src_arr, goods_count, b0, b1, d0, d1, keep_zero);
            if (st == DenseOpStatus::FallbackNative) return false;
            if (st == DenseOpStatus::FallbackScalar &&
                !apply_goods_map_scalar<Subtract>(dst_arr, src_arr, b0, b1, d0, d1, keep_zero)) {
                return false;
            }
        } else
#endif
        if (!apply_goods_map_scalar<Subtract>(dst_arr, src_arr, b0, b1, d0, d1, keep_zero)) {
            return false;
        }
        store_pod<std::uint64_t>(dst + 0x20u, d0);
        store_pod<std::uint64_t>(dst + 0x28u, d1);
    }

    if (src_bd_len > 0) {
        auto* const dst_bd_arr = load_pod<unsigned char*>(dst + 0x30u);
        if (merged_bd_len > 0) {
            std::memcpy(dst_bd_arr, merged_bd,
                        static_cast<std::size_t>(merged_bd_len) * kBreakdownStride);
        }
        store_pod<std::int32_t>(dst + 0x3cu, merged_bd_len);
    }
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
