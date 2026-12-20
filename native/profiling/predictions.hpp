#pragma once
#include <bit>
#include <cstdint>
#include <cstring>
#include <immintrin.h>

namespace v3::prediction {
using Byte = unsigned char;

template<class T> inline T load(const Byte* p) {
    T x;
    std::memcpy(&x, p, sizeof(x));
    return x;
}

// The two supply heuristics use floor(sqrt(n)). Preserve the game's FP state
// and correct a possible single-unit roundoff on either side of a square.
inline bool distance(int64_t n, int64_t& out) {
    if (n <= 1) return false;
    const auto csr = _mm_getcsr();
    if (!(csr & _MM_MASK_INEXACT)) return false;
    auto d = _mm_cvtsi64_sd(_mm_setzero_pd(), n);
    uint64_t r = _mm_cvttsd_si64(_mm_sqrt_sd(d, d));
    asm volatile("" : "+r"(r) : : "memory");
    if (!(csr & _MM_EXCEPT_INEXACT)) _mm_setcsr(csr);
    const auto squared = static_cast<uint64_t>(n);
    r -= r * r > squared;
    r += (r + 1) * (r + 1) <= squared;
    out = static_cast<int64_t>(r);
    return true;
}

// Only the numeric mortality-rate leaf at E7BBFB. A whole level has no
// fractional part, so both arms of native fixed-point multiplication agree.
inline bool rate(const Byte* p, int level, int64_t& result) {
    if (!p || level < -30370 || level > 30370) return false;
    auto line = [&](int slope, int bias) {
        return std::bit_cast<int64_t>(load<uint64_t>(p + bias) +
                                     uint64_t(level) * load<uint64_t>(p + slope));
    };
    if (level < load<int>(p + 0x218)) result = line(0x28, 0x128);
    else if (level < load<int>(p + 0x1bc)) result = line(0xd0, 0x1c0);
    else if (level < load<int>(p + 0x208)) result = line(0x1a0, 0x78);
    else result = load<int64_t>(p + 0xa8);
    return true;
}

// Only the CCharacter pulse loop at BCD7EF. Even an inactive pulse must
// keep the original copy/destructor when its context owns any objects.
inline bool inactive(const Byte* calendar, const Byte* ctx, const Byte* person) {
    if (!calendar || !ctx || !person) return false;
    auto offset = person[0x6c];
    if (offset >= 128) {
        const int hours = std::bit_cast<int>(load<uint32_t>(person + 0x68) - 43800000u);
        const int index = hours / 24 % 365;
        offset = calendar[index < 0 ? index + 365 : index];
    }
    const uint32_t key = load<uint32_t>(ctx + 0x18) + offset + load<uint32_t>(person + 8);
    // 1825 and 3650 are multiples of 365.
    if (key % 30 == 0 || key % 182 == 0 || key % 365 == 0) return false;
    const auto source = load<const Byte*>(ctx + 8);
    return source && !load<uint32_t>(source + 0x24) && !load<uint32_t>(source + 0x10c) &&
           !load<uintptr_t>(source + 0x120) && !load<uintptr_t>(source + 0x128) &&
           !load<uintptr_t>(source + 0x130);
}
} // namespace v3::prediction
