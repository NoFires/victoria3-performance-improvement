#pragma once
// Bit-exact CFixedPoint (int64, scale 100000) multiply and divide as compiled in 1.15.3 arm64.
#include <algorithm>
#include <cstdint>

namespace v3mac::fixed {

using I = std::int64_t;
using U = std::uint64_t;
inline constexpr I kOne = 100000;

inline I wrap_mul(I a, I b) { return static_cast<I>(static_cast<U>(a) * static_cast<U>(b)); }
inline I wrap_add(I a, I b) { return static_cast<I>(static_cast<U>(a) + static_cast<U>(b)); }

inline I mul(I a, I b) {
    constexpr U bias = 0xb504f333, range = 0x16a09e667;  // both magnitudes below sqrt(2^63)
    if (static_cast<U>(a) + bias < range && static_cast<U>(b) + bias < range) return a * b / kOne;
    const I high = std::max(a, b), low = std::min(a, b);
    const I whole = high / kOne, rest = high % kOne;
    return wrap_add(wrap_mul(whole, low), wrap_mul(rest, low) / kOne);
}

// Divisor must be positive, as at every call site we replace.
inline I div(I a, I b) {
    constexpr I limit = 92233720368547;  // INT64_MAX / 100000
    if (a >= -limit && a <= limit) return a * kOne / b;
    if (b > 9999999999) return a / (b / kOne);
    const I base = a / kOne * kOne, rest = a - base;
    const I whole = base / b, left = base - whole * b;
    return wrap_add(wrap_add(wrap_mul(whole, kOne), left * kOne / b), rest * kOne / b);
}

} // namespace v3mac::fixed
