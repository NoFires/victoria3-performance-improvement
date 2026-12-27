#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace v3::market_delta_fast {

constexpr std::uintptr_t kRet10434d0Site = 0x1043e02u; // call at 0x1043dfd (5 bytes)
constexpr std::uintptr_t kRetC89450Site = 0xc8c298u;   // call at 0xc8c293 (5 bytes)

constexpr std::int64_t kFixedScale = 100000LL;
constexpr std::uint64_t kMulSafeBias = 0xb504f333ULL;
constexpr std::uint64_t kMulSafeSpan = 0x16a09e666ULL;
constexpr std::uint64_t kDivSafeBias = 0x53e2d6238da3ULL;
constexpr std::uint64_t kDivSafeSpan = 0xa7c5ac471b46ULL;
constexpr std::int64_t kDivLargeDen = 0x2540be400LL; // 10,000,000,000 = 100k * 100k
constexpr std::int64_t kDivByZeroSentinel = 0xffffffffLL;
constexpr std::int32_t kMaxGoodsBitsetBits = 128;
constexpr std::size_t kStackScratchCap = 64;
constexpr std::size_t kTlsScratchCap = 1024;

template <typename T>
inline T load_pod(const void* p) noexcept {
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

template <typename T>
inline void store_pod(void* p, T value) noexcept {
    std::memcpy(p, &value, sizeof(value));
}

inline bool gate_10434d0(std::uint8_t mp_flag, std::uintptr_t ret_rva,
                         const void* out, const void* good, const void* need,
                         const void* delta, const void* orig, const void* state_s) noexcept {
    return mp_flag == 0 && ret_rva == kRet10434d0Site &&
           out != nullptr && good != nullptr && need != nullptr &&
           delta != nullptr && orig != nullptr && state_s != nullptr;
}

inline bool gate_c89450(std::uint8_t mp_flag, std::uintptr_t ret_rva,
                        const void* out, const void* good,
                        const void* state_or_tc, const void* maps) noexcept {
    return mp_flag == 0 && ret_rva == kRetC89450Site &&
           out != nullptr && good != nullptr &&
           state_or_tc != nullptr && maps != nullptr;
}

// Exact bit-for-bit replica of Paradox CFixedPoint multiply-by-100k-scaled
// verified at 0x104341b..0x10434a1, 0x1043743..0x1043b55, and 0xc8994b..0xc899e4.
inline std::int64_t fixed_mul_100k(std::int64_t a, std::int64_t b) noexcept {
    const std::uint64_t ua = static_cast<std::uint64_t>(a);
    const std::uint64_t ub = static_cast<std::uint64_t>(b);
    if (ua + kMulSafeBias <= kMulSafeSpan && ub + kMulSafeBias <= kMulSafeSpan) {
        return static_cast<std::int64_t>(ua * ub) / kFixedScale;
    }
    const std::int64_t hi = (a < b) ? b : a;
    const std::int64_t lo = (a > b) ? b : a;
    const std::int64_t q = hi / kFixedScale;
    const std::uint64_t uq = static_cast<std::uint64_t>(q);
    const std::uint64_t rem = static_cast<std::uint64_t>(hi) -
                              uq * static_cast<std::uint64_t>(kFixedScale);
    const std::uint64_t ulo = static_cast<std::uint64_t>(lo);
    const std::int64_t rem_prod = static_cast<std::int64_t>(rem * ulo);
    return static_cast<std::int64_t>(
        static_cast<std::uint64_t>(rem_prod / kFixedScale) + uq * ulo);
}

inline std::int64_t price_product(std::int64_t diff, std::int16_t base_price) noexcept {
#ifdef V3_PROFILE
    // 0x1043404..0x10434a1 scales an integer price by 100000. In the split path
    // either its remainder is zero or the remainder product is <= 99999*32767*100000.
    const auto price = static_cast<std::uint64_t>(base_price > 0 ? base_price : 1);
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(diff) * price);
#else
    const std::int64_t price_scale =
        (base_price > 0) ? (static_cast<std::int64_t>(base_price) * kFixedScale) : kFixedScale;
    return (diff == 0) ? 0LL : fixed_mul_100k(diff, price_scale);
#endif
}

// Exact bit-for-bit replica of Paradox CFixedPoint divide-by-100k-scaled
// verified at 0x104333a..0x1043401, 0x1043852..0x1043926, and 0x10439eb..0x1043ab7.
inline std::int64_t fixed_div_100k(std::int64_t num, std::int64_t den) noexcept {
    if (den == 0) {
        return kDivByZeroSentinel;
    }
    const std::uint64_t unum = static_cast<std::uint64_t>(num);
    if (unum + kDivSafeBias <= kDivSafeSpan) {
        return (num * kFixedScale) / den;
    }
    // Mirrors: mov rcx, den; neg rcx; cmovs rcx, den; cmp rcx, 0x2540be400; jl branch3.
    // For den == INT64_MIN, -den wraps to INT64_MIN (SF=1), so cmovs keeps INT64_MIN (< kDivLargeDen).
    const std::int64_t abs_den = (den == std::numeric_limits<std::int64_t>::min())
        ? den
        : (den < 0 ? -den : den);
    if (abs_den >= kDivLargeDen) {
        return num / (den / kFixedScale);
    }
    const std::int64_t q100k = num / kFixedScale;
    const std::int64_t hi_part = q100k * kFixedScale;
    const std::int64_t lo_part = static_cast<std::int64_t>(
        unum - static_cast<std::uint64_t>(hi_part));
    const std::int64_t q_hi = hi_part / den;
    const std::int64_t r_hi = hi_part % den;
    const std::int64_t term_lo = (lo_part * kFixedScale) / den;
    const std::int64_t term_rem = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(r_hi) * static_cast<std::uint64_t>(kFixedScale)) / den;
    const std::uint64_t term_hi =
        static_cast<std::uint64_t>(q_hi) * static_cast<std::uint64_t>(kFixedScale);
    return static_cast<std::int64_t>(
        static_cast<std::uint64_t>(term_rem) +
        static_cast<std::uint64_t>(term_lo) +
        term_hi);
}

inline std::int64_t clamp_exact(std::int64_t v, std::int64_t lo, std::int64_t hi) noexcept {
    // Matches 0x10439c7..0x10439d4 and 0x1043b5c..0x1043b6b:
    // if (v < lo) return lo; else if (v > hi) return hi; else return v;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

inline int highest_bit_128(std::uint64_t b0, std::uint64_t b1) noexcept {
    if (b1 != 0ULL) {
        return 64 + (63 - __builtin_clzll(b1));
    }
    if (b0 != 0ULL) {
        return 63 - __builtin_clzll(b0);
    }
    return -1;
}

struct MapView {
    const std::int64_t* arr = nullptr;
    std::uint64_t bits0 = 0;
    std::uint64_t bits1 = 0;

    bool has_bit(std::int32_t g) const noexcept {
        const std::uint64_t word = (g < 64) ? bits0 : bits1;
        return ((word >> (g & 63)) & 1ULL) != 0ULL;
    }

    std::int64_t get_checked(std::int32_t g) const noexcept {
        return has_bit(g) ? arr[g] : 0LL;
    }
};

inline bool load_map_view(const unsigned char* map, MapView& out) noexcept {
    if (!map) return false;
    const std::uint64_t b0 = load_pod<std::uint64_t>(map + 0x20);
    const std::uint64_t b1 = load_pod<std::uint64_t>(map + 0x28);
    out.bits0 = b0;
    out.bits1 = b1;
    const int hi = highest_bit_128(b0, b1);
    if (hi < 0) {
        out.arr = nullptr;
        return true;
    }
    const auto* const arr = load_pod<const std::int64_t*>(map + 0x08);
    const std::int32_t arr_len = load_pod<std::int32_t>(map + 0x14);
    if (!arr || hi >= arr_len) {
        return false;
    }
    out.arr = arr;
    return true;
}

inline bool map_lookup_checked(const unsigned char* map, std::int32_t g,
                               std::int32_t goods_count, std::int64_t& out) noexcept {
    if (g < 0 || g >= goods_count) {
        out = 0;
        return true;
    }
    const std::size_t word_off = 0x20u + static_cast<std::size_t>(g >> 6) * 8u;
    const std::uint64_t word = load_pod<std::uint64_t>(map + word_off);
    if (((word >> (g & 63)) & 1ULL) == 0ULL) {
        out = 0;
        return true;
    }
    const auto* const arr = load_pod<const std::int64_t*>(map + 0x08);
    const std::int32_t arr_len = load_pod<std::int32_t>(map + 0x14);
    if (!arr || g >= arr_len) {
        return false;
    }
    out = arr[g];
    return true;
}

struct NeedDeltaOut {
    std::int64_t target_orig_clamped; // +0x00
    std::int64_t target_new_clamped;  // +0x08
    std::int64_t sum_orig_clamped;    // +0x10
    std::int64_t sum_new_clamped;     // +0x18
    std::int64_t sum_orig_raw;        // +0x20
    std::int64_t sum_new_raw;         // +0x28
};

struct ScratchBuf {
    std::int64_t orig_w[kTlsScratchCap];
    std::int64_t new_w[kTlsScratchCap];
#ifdef V3_PROFILE
    std::uint64_t sparse[4]{}; // Unchanged, one change, multiple changes, fixed-clamp rows.
#endif
};

// Pure zero-alloc exact replica of 0x10434d0(out, good, need, delta, orig, state_s).
// Eliminates CGoodsMap copy + 0x148b030 merge + 2 heap arrays + 4*N 0x1489980 calls
// + redundant 0x1043290 evals on untouched substitute goods.
// Returns false on any guard failure so the caller falls back cleanly to orig_10434d0.
template<bool Sparse = false>
inline bool eval_10434d0_fast(NeedDeltaOut* out,
                              const unsigned char* good,
                              const unsigned char* need,
                              const unsigned char* delta,
                              const unsigned char* orig,
                              const unsigned char* state_s,
                              const unsigned char* goods_mgr,
                              std::int64_t global_div,
                              ScratchBuf* tls_scratch) noexcept {
#ifndef V3_PROFILE
    static_assert(!Sparse);
#endif
    if (!out || !good || !need || !delta || !orig || !state_s || !goods_mgr) {
        return false;
    }
    // Verify CGoodsManager lock/debug flag == 0 (0x14899d0) and goods count fits 128-bit bitset.
    if (load_pod<std::int32_t>(goods_mgr + 0xf08) != 0) {
        return false;
    }
    const std::int32_t goods_count = load_pod<std::int32_t>(goods_mgr + 0x8c);
    if (goods_count < 0 || goods_count > kMaxGoodsBitsetBits) {
        return false;
    }
    // Require empty breakdown vector on delta_map (0x148b106..0x148b138).
    if (load_pod<std::int32_t>(delta + 0x3c) != 0) {
        return false;
    }

    const std::int32_t count = load_pod<std::int32_t>(need + 0x4c);
    if (count < 0 || static_cast<std::size_t>(count) > kTlsScratchCap) {
        return false;
    }
    if (count == 0) {
        *out = NeedDeltaOut{};
        return true;
    }

    const auto* const need_arr = load_pod<const unsigned char*>(need + 0x40);
    if (!need_arr) {
        return false;
    }

    MapView orig_view{};
    MapView state_view{};
    MapView delta_view{};
    if (!load_map_view(orig, orig_view) ||
        !load_map_view(state_s, state_view) ||
        !load_map_view(delta, delta_view)) {
        return false;
    }

    std::int64_t stack_orig[kStackScratchCap];
    std::int64_t stack_new[kStackScratchCap];
    std::int64_t* orig_buf = stack_orig;
    std::int64_t* new_buf = stack_new;
    if (static_cast<std::size_t>(count) > kStackScratchCap) {
        if (!tls_scratch) return false;
        orig_buf = tls_scratch->orig_w;
        new_buf = tls_scratch->new_w;
    }

    const bool delta_nonempty = (delta_view.bits0 | delta_view.bits1) != 0ULL;
    std::uint64_t sum_orig_raw = 0;
    std::uint64_t sum_new_raw = 0;
    bool any_changed = false;
    std::int32_t first_change = -1;
    std::int64_t first_weight = 0;
    std::int32_t dense_start = Sparse ? count : 0;

    for (std::int32_t j = 0; j < count; ++j) {
        const unsigned char* const entry = need_arr + static_cast<std::size_t>(j) * 0x28u;
        const auto* const sub_good = load_pod<const unsigned char*>(entry + 0x20);
        if (!sub_good) {
            return false;
        }
        const std::int32_t g = load_pod<std::int32_t>(sub_good + 0x10);
        const std::int16_t base_price = load_pod<std::int16_t>(sub_good + 0x44);

        std::int64_t orig_w = 0;
        std::int64_t new_w = 0;
        if (g >= 0 && g < goods_count) {
            const std::int64_t orig_v = orig_view.get_checked(g);
            const std::int64_t state_v = state_view.get_checked(g);
            const std::int64_t state_term =
                (state_v == 0 && global_div != 0) ? 0LL : fixed_div_100k(state_v, global_div);
            const std::int64_t diff_orig = static_cast<std::int64_t>(
                static_cast<std::uint64_t>(orig_v) - static_cast<std::uint64_t>(state_term));
            const std::int64_t prod_orig = price_product(diff_orig, base_price);
            orig_w = (prod_orig > 0) ? prod_orig : 0LL;

            if (delta_nonempty && delta_view.has_bit(g)) {
                const std::int64_t dv = delta_view.arr[g];
                if (dv != 0) {
                    const std::int64_t new_v = static_cast<std::int64_t>(
                        static_cast<std::uint64_t>(orig_v) + static_cast<std::uint64_t>(dv));
                    const std::int64_t diff_new = static_cast<std::int64_t>(
                        static_cast<std::uint64_t>(new_v) - static_cast<std::uint64_t>(state_term));
                    const std::int64_t prod_new = price_product(diff_new, base_price);
                    new_w = (prod_new > 0) ? prod_new : 0LL;
                    if (new_w != orig_w) {
                        if constexpr (Sparse) {
                            sum_new_raw += static_cast<std::uint64_t>(new_w) - static_cast<std::uint64_t>(orig_w);
                            // Keep one changed row inline. Only materialize the suffix from the second change.
                            if (!any_changed) {
                                first_change = j;
                                first_weight = new_w;
                            } else if (dense_start == count) {
                                dense_start = j;
                            }
                        }
                        any_changed = true;
                    }
                } else {
                    new_w = orig_w;
                }
            } else {
                new_w = orig_w;
            }
        } else {
            const std::int64_t state_term =
                (global_div != 0) ? 0LL : fixed_div_100k(0LL, global_div);
            const std::int64_t diff = static_cast<std::int64_t>(
                0ULL - static_cast<std::uint64_t>(state_term));
            const std::int64_t prod = price_product(diff, base_price);
            orig_w = (prod > 0) ? prod : 0LL;
            new_w = orig_w;
        }

        orig_buf[j] = orig_w;
        if (j >= dense_start) new_buf[j] = new_w;
        sum_orig_raw += static_cast<std::uint64_t>(orig_w);
        if constexpr (!Sparse) sum_new_raw += static_cast<std::uint64_t>(new_w);
    }

    if constexpr (Sparse) {
        sum_new_raw += sum_orig_raw;
#ifdef V3_PROFILE
        if (tls_scratch) ++tls_scratch->sparse[!any_changed ? 0 : (dense_start == count ? 1 : 2)];
#endif
    }
    const std::int64_t s_orig = static_cast<std::int64_t>(sum_orig_raw);
    const std::int64_t s_new = static_cast<std::int64_t>(sum_new_raw);
    out->target_orig_clamped = 0;
    out->target_new_clamped = 0;
    out->sum_orig_clamped = 0;
    out->sum_new_clamped = 0;
    out->sum_orig_raw = s_orig;
    out->sum_new_raw = s_new;

    if (s_orig <= 0 || s_new <= 0) {
        return true;
    }

    std::uint64_t target_orig_acc = 0;
    std::uint64_t target_new_acc = 0;
    std::uint64_t sum_orig_acc = 0;
    std::uint64_t sum_new_acc = 0;
    const auto fixed_clamp = [tls_scratch](std::int64_t lo, std::int64_t hi) {
        if (!Sparse || lo != hi) return false;
#ifdef V3_PROFILE
        if (tls_scratch) ++tls_scratch->sparse[3];
#endif
        return true;
    };

    if (!any_changed) {
        for (std::int32_t j = 0; j < count; ++j) {
            const unsigned char* const entry = need_arr + static_cast<std::size_t>(j) * 0x28u;
            const std::int64_t entry_max_frac = load_pod<std::int64_t>(entry + 0x08);
            const std::int64_t entry_min_frac = load_pod<std::int64_t>(entry + 0x10);
            const std::int64_t entry_weight = load_pod<std::int64_t>(entry + 0x18);
            const auto* const entry_good = load_pod<const unsigned char*>(entry + 0x20);

            const std::int64_t lo_clamp = fixed_mul_100k(entry_weight, entry_min_frac);
            const std::int64_t hi_clamp = fixed_mul_100k(entry_weight, entry_max_frac);
            const std::int64_t ow = orig_buf[j];
            const std::int64_t orig_scaled = (fixed_clamp(lo_clamp, hi_clamp) || ow == 0)
                ? 0LL
                : fixed_mul_100k(fixed_div_100k(ow, s_orig), entry_weight);
            const std::int64_t orig_clamped = clamp_exact(orig_scaled, lo_clamp, hi_clamp);

            sum_orig_acc += static_cast<std::uint64_t>(orig_clamped);
            if (entry_good == good) {
                target_orig_acc += static_cast<std::uint64_t>(orig_clamped);
            }
        }
        out->target_orig_clamped = static_cast<std::int64_t>(target_orig_acc);
        out->target_new_clamped = static_cast<std::int64_t>(target_orig_acc);
        out->sum_orig_clamped = static_cast<std::int64_t>(sum_orig_acc);
        out->sum_new_clamped = static_cast<std::int64_t>(sum_orig_acc);
        return true;
    }

    const bool same_sum = (s_orig == s_new);
    for (std::int32_t j = 0; j < count; ++j) {
        const unsigned char* const entry = need_arr + static_cast<std::size_t>(j) * 0x28u;
        const std::int64_t entry_max_frac = load_pod<std::int64_t>(entry + 0x08);
        const std::int64_t entry_min_frac = load_pod<std::int64_t>(entry + 0x10);
        const std::int64_t entry_weight = load_pod<std::int64_t>(entry + 0x18);
        const auto* const entry_good = load_pod<const unsigned char*>(entry + 0x20);

        const std::int64_t lo_clamp = fixed_mul_100k(entry_weight, entry_min_frac);
        const std::int64_t hi_clamp = fixed_mul_100k(entry_weight, entry_max_frac);

        const std::int64_t ow = orig_buf[j];
        const bool fixed = fixed_clamp(lo_clamp, hi_clamp);
        const std::int64_t orig_scaled = (fixed || ow == 0)
            ? 0LL
            : fixed_mul_100k(fixed_div_100k(ow, s_orig), entry_weight);
        const std::int64_t orig_clamped = clamp_exact(orig_scaled, lo_clamp, hi_clamp);

        const std::int64_t nw = j >= dense_start ? new_buf[j] : (j == first_change ? first_weight : ow);
        std::int64_t new_clamped = orig_clamped;
        if (!fixed && (!same_sum || nw != ow)) {
            const std::int64_t new_scaled = (nw == 0)
                ? 0LL
                : fixed_mul_100k(fixed_div_100k(nw, s_new), entry_weight);
            new_clamped = clamp_exact(new_scaled, lo_clamp, hi_clamp);
        }

        sum_orig_acc += static_cast<std::uint64_t>(orig_clamped);
        sum_new_acc += static_cast<std::uint64_t>(new_clamped);
        if (entry_good == good) {
            target_orig_acc += static_cast<std::uint64_t>(orig_clamped);
            target_new_acc += static_cast<std::uint64_t>(new_clamped);
        }
    }

    out->target_orig_clamped = static_cast<std::int64_t>(target_orig_acc);
    out->target_new_clamped = static_cast<std::int64_t>(target_new_acc);
    out->sum_orig_clamped = static_cast<std::int64_t>(sum_orig_acc);
    out->sum_new_clamped = static_cast<std::int64_t>(sum_new_acc);
    return true;
}

struct NativeC89450 {
    void (*calc_need_delta)(std::int64_t* out, const unsigned char* good,
                            unsigned char* state_or_tc, const unsigned char* maps,
                            const unsigned char* orig_map,
                            const unsigned char* state_s) = nullptr; // 0x1043ce0
    void* (*init_price_calc)(unsigned char* buf, unsigned char* state_or_tc,
                             const unsigned char* good) = nullptr;   // 0xc8d450
    void (*apply_orders)(unsigned char* buf, std::int64_t sell_delta,
                         std::int64_t buy_delta) = nullptr;          // 0xc8d8a0
    std::int64_t* (*finalize_price)(unsigned char* buf,
                                    std::int64_t* out_price) = nullptr; // 0xc8cfa0
    const void* dummy_vt0_addr = nullptr;                            // base + 0x67bfd0
};

// Pure zero-alloc exact replica of 0xc89450 -> 0xc89670 for the 1-good (+100000) call site 0xc8c293.
// Eliminates temporary CGoodsMap heap alloc/free in 0xc89450, temporary 0x28-vec heap alloc/free
// + 0x149e2b0 in 0xc89670, and 5 redundant 0x1489980/0x1489920 singleton lookups.
inline bool eval_c89450_fast(std::int64_t* out,
                             const unsigned char* good,
                             unsigned char* state_or_tc,
                             const unsigned char* maps,
                             const unsigned char* goods_mgr,
                             void* breakdown_out,
                             const NativeC89450& native,
                             [[maybe_unused]] bool* skipped_unit_scale = nullptr) noexcept {
    if (!out || !good || !state_or_tc || !maps || !goods_mgr || !breakdown_out ||
        !native.calc_need_delta || !native.init_price_calc ||
        !native.apply_orders || !native.finalize_price) {
        return false;
    }

    // Verify breakdown_out->vt[0](breakdown_out) == 0 (CDummyGoodsMap returns false).
    const auto* const vtbl = load_pod<const void* const*>(breakdown_out);
    if (!vtbl || !vtbl[0]) {
        return false;
    }
    if (vtbl[0] != native.dummy_vt0_addr) {
        using IsValidFn = std::uint8_t (*)(void*);
        if (reinterpret_cast<IsValidFn>(const_cast<void*>(vtbl[0]))(breakdown_out) != 0) {
            return false;
        }
    }

    if (load_pod<std::int32_t>(goods_mgr + 0xf08) != 0) {
        return false;
    }
    const std::int32_t goods_count = load_pod<std::int32_t>(goods_mgr + 0x8c);
    if (goods_count < 0 || goods_count > kMaxGoodsBitsetBits) {
        return false;
    }

    const std::int32_t good_idx = load_pod<std::int32_t>(good + 0x10);
    if (good_idx < 0 || good_idx >= goods_count) {
        // 0x1489980(good_idx) == 0 -> tmp_map empty -> 0xc89670 sets *out = 0 and returns out.
        *out = 0;
        return true;
    }

    const auto* const goods_arr = load_pod<const unsigned char* const*>(goods_mgr + 0x80);
    if (!goods_arr) {
        return false;
    }
    const unsigned char* const canonical_good = goods_arr[good_idx];
    if (!canonical_good) {
        return false;
    }

    const std::int32_t canon_idx = load_pod<std::int32_t>(canonical_good + 0x10);
    std::int64_t v_sell = 0;
    std::int64_t v_buy = 0;
    std::int64_t v_c0 = 0;
    std::int64_t v_f0 = 0;
    if (!map_lookup_checked(maps + 0x00u, canon_idx, goods_count, v_sell) ||
        !map_lookup_checked(maps + 0x50u, canon_idx, goods_count, v_buy) ||
        !map_lookup_checked(maps + 0xa0u, canon_idx, goods_count, v_c0) ||
        !map_lookup_checked(maps + 0xf0u, canon_idx, goods_count, v_f0)) {
        return false;
    }

    std::int64_t val_8b0 = 0;
    native.calc_need_delta(&val_8b0, canonical_good, state_or_tc, maps,
                           state_or_tc + 0xce8u, state_or_tc + 0xd88u);

    alignas(16) unsigned char price_calc_buf[0x70];
    native.init_price_calc(price_calc_buf, state_or_tc, canonical_good);

    const std::int64_t total_buy = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(val_8b0) + static_cast<std::uint64_t>(v_buy));
    native.apply_orders(price_calc_buf, v_sell, total_buy);

    const std::int64_t f28 = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(load_pod<std::int64_t>(price_calc_buf + 0x28u)) +
        static_cast<std::uint64_t>(v_c0));
    store_pod<std::int64_t>(price_calc_buf + 0x28u, f28 > 0 ? f28 : 0LL);

    const std::int64_t f30 = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(load_pod<std::int64_t>(price_calc_buf + 0x30u)) +
        static_cast<std::uint64_t>(v_f0));
    store_pod<std::int64_t>(price_calc_buf + 0x30u, f30 > 0 ? f30 : 0LL);

    std::int64_t tmp_price = 0;
    std::int64_t* const price_ptr = native.finalize_price(price_calc_buf, &tmp_price);
    const std::int64_t price_val = price_ptr ? *price_ptr : tmp_price;
#ifdef V3_PROFILE
    // Multiplication by fixed-point one is exact even in the split path: the remainder
    // is zero or its product with 100000 is at most 99999 * 100000.
    if (skipped_unit_scale) {
        *skipped_unit_scale = true;
        *out = price_val;
        return true;
    }
#endif
    *out = fixed_mul_100k(price_val, kFixedScale);
    return true;
}

bool prepare(unsigned char* base, bool enabled);
// out[0] = fast_10434d0, out[1] = fallback_10434d0,
// out[2] = fast_c89450,  out[3] = fallback_c89450
void stats(unsigned long long* out);

} // namespace v3::market_delta_fast
