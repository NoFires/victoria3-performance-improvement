#pragma once

#include <cstdint>
#include <cstring>
#include <immintrin.h>

namespace v3::ai {

using u32 = std::uint32_t;

struct Result {
    u32 priority;
    u32 reason;
};

struct Scope {
    const void* a;
    const void* b;
    const void* manager;
};

struct Pair {
    const void* a;
    const void* b;
};

struct Native {
    bool (*group1)(const Scope*);       // 17D7A20
    bool (*group2)(const Scope*);       // 17D7AC0
    bool (*leader)(const void* const*); // CA18A0
    bool (*same_bloc)(const Pair*);     // CA1900
    const void* (*resolve)(const u32*); // 733CE0
    bool (*member)(const Pair*);        // CA1740
};

static_assert(sizeof(Result) == 8 && sizeof(Pair) == 16 && sizeof(Scope) == 24);

// false => untouched, forward once to original 0x17B3E40. true => completed.
inline bool evaluate_diplomacy(u32 return_rva, const void* action, const void* actor,
                               const void* target, Result* out, const void* text,
                               const void* manager, const Native& native) noexcept {
    if (return_rva != 0x15ebc00u || text || !action || !actor || !target || !out ||
        out->priority || out->reason) return false;
    std::uint64_t bits = 0;
    std::memcpy(&bits, static_cast<const unsigned char*>(action) + 0x70, sizeof(bits));
    if (bits > 31u) return false;
    if (!bits || (bits & 1u)) return true;
    if (!manager) return false;
    if (((bits & 2u) && !native.group1) || ((bits & 4u) && !native.group2) ||
        ((bits & 8u) && (!native.leader || !native.same_bloc)) ||
        ((bits & 16u) && (!native.resolve || !native.member))) return false;
    const Scope countries{actor, target, manager};
    if ((bits & 2u) && native.group1(&countries)) return true;
    if ((bits & 4u) && native.group2(&countries)) return true;
    if (bits & 8u) {
        const Pair pair{target, actor};
        if (native.leader(&actor) && native.same_bloc(&pair)) return true;
    }
    if (bits & 16u) {
        u32 id = 0;
        std::memcpy(&id, static_cast<const unsigned char*>(target) + 0x118, sizeof(id));
        const Pair pair{native.resolve(&id), actor};
        if (native.member(&pair)) return true;
    }
    *out = (bits & 14u) ? Result{3000u, 2u} : Result{2000u, 5u};
    return true;
}

// MXCSR-exact SSE2 integer square root for 0x3E5F330.
inline bool fast_isqrt(int64_t n, int64_t& out) noexcept {
    if (n <= 1) {
        out = n;
        return true;
    }
    const unsigned csr = _mm_getcsr();
    if (!(csr & _MM_MASK_INEXACT)) return false;
    const __m128d d = _mm_cvtsi64_sd(_mm_setzero_pd(), n);
    uint64_t r = static_cast<uint64_t>(_mm_cvttsd_si64(_mm_sqrt_sd(d, d)));
    asm volatile("" : "+r"(r) : : "memory");
    if (!(csr & _MM_EXCEPT_INEXACT)) _mm_setcsr(csr);
    const uint64_t un = static_cast<uint64_t>(n);
    r -= (r * r > un);
    r += ((r + 1ULL) * (r + 1ULL) <= un);
    out = static_cast<int64_t>(r);
    return true;
}

} // namespace v3::ai
