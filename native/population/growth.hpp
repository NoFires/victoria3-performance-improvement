#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <immintrin.h>

namespace v3::growth {

// Victoria 3 1.15.3, RVA 0xeb4260. The operator carries the seed separately from this descriptor.
struct Desc {
    void* scheduler;
    int tag, begin, end, workers, grain, mode;
};
static_assert(sizeof(Desc) == 32 && offsetof(Desc, grain) == 24);

constexpr int new_grain(const Desc& d) noexcept {
    if (!d.scheduler || d.tag != 1 || d.begin != 0 || d.end <= 0 ||
        d.workers <= 1 || d.grain < 32 || d.mode != 1) return d.grain;
    const int rows = d.end / d.workers;
    if (d.grain != rows / 3) return d.grain;
    // Aim for eight contiguous batches per worker without increasing the number of jobs.
    const int grain = rows / 8;
    return grain < 16 ? 16 : grain;
}

// ModifierNodeManager limits this dispatch to 1,024 dirty nodes per parent
// batch. Keep the original job count and let workers claim smaller ranges.
constexpr int modifier_grain(const Desc& d) noexcept {
    if (!d.scheduler || d.tag != 1 || d.begin != 0 || d.end <= 0 || d.end > 1024 ||
        d.workers <= 1 || d.mode != 1 || d.grain < 16 ||
        d.grain != d.end / d.workers / 3) return d.grain;
    return d.grain / 2;
}

// Construction has six independent range dispatches separated by native waits.
// More ranges per worker spread countries with long build queues across the pool.
// Markets have uneven state counts. Keep each market's reduction on one worker.
constexpr int country_grain(const Desc& d, bool market = false) noexcept {
    if (!d.scheduler || d.tag != 1 || d.begin || d.workers <= 1 || d.mode != 1 ||
        d.grain < (market ? 2 : 4) || d.grain != d.end / d.workers / 3) return d.grain;
    return market ? 1 : d.grain / 3;
}

// Only refine an accepted dispatch. Its original grain is rows per worker / 3.
constexpr int refined_grain(const Desc& d, int current, int minimum) noexcept {
    const int grain = d.grain / 4;
    if (current == d.grain || current <= minimum || grain >= current) return current;
    return grain < minimum ? minimum : grain;
}

// Both price wrappers store their callback in the caller's home space. Check the
// exact stack layout before reading that slot. Exclude forced rebuilds.
inline bool price_job(uintptr_t image, uintptr_t ret, const Desc* d,
                      const void* job, const void* source, bool market = false) noexcept {
    const auto p = reinterpret_cast<uintptr_t>(job);
    if (!image || ret != image + (market ? 0x14896c1 : 0x1489581) || !job || !d || !source ||
        reinterpret_cast<uintptr_t>(d) + 0x20 != p ||
        reinterpret_cast<uintptr_t>(source) + 0x38 != p) return false;
    const auto* data = static_cast<const unsigned char*>(job);
    uintptr_t slot, callback;
    std::memcpy(&slot, data + 0x50, sizeof(slot));
    if (slot != p + 0x78 || data[0x48]) return false;
    std::memcpy(&callback, data + 0x78, sizeof(callback));
    return callback == image + (market ? 0x104ad50 : 0xdacc60);
}

// RVA 0xeb8310. Each 96-byte row is zero except for int64 100000 at +72.
inline unsigned char* init96_baseline(unsigned char* p, int n) noexcept {
    constexpr std::int64_t value = 100000;
    for (int i = 0; i < n; ++i, p += 96) {
        std::memset(p, 0, 96);
        std::memcpy(p + 72, &value, sizeof(value));
    }
    return p;
}

__attribute__((target("avx2")))
inline unsigned char* init96(unsigned char* p, int n) noexcept {
    const auto zero = _mm256_setzero_si256();
    const auto last = _mm256_set_epi64x(0, 0, 100000, 0);
    for (int i = 0; i < n; ++i, p += 96) {
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), zero);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(p + 32), zero);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(p + 64), last);
    }
    return p;
}

} // namespace v3::growth
