#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace v3::pop_fast {

// Qualifications fast math (ported from .local/employment-study/qualifications.hpp).
namespace qualifications {
using Q = std::int64_t;
constexpr Q scale = 100000, maximum = 922337203;
constexpr int limit = 96;
struct View { void* data; int capacity, count; };
static_assert(sizeof(View) == 16);

template<class T> inline T get(const void* p, int pos) noexcept {
    T v;
    std::memcpy(&v, static_cast<const unsigned char*>(p) + pos, sizeof v);
    return v;
}

template<bool InPlace = true>
inline bool transfer(View a, View b, View types,
                     const void* from, const void* to,
                     Q source, Q target, Q moved) noexcept {
    if (!a.data || !b.data || !types.data || !from || !to ||
        a.count < 1 || a.count > limit || a.count != b.count || a.count != types.count ||
        a.capacity < a.count || b.capacity < b.count || types.capacity < types.count ||
        source <= 0 || source > maximum || target < 0 || target > maximum || moved < 0 || moved > source)
        return false;
    const auto span = static_cast<std::uintptr_t>(a.count) * sizeof(Q);
    const auto disjoint = [span](const void* x, const void* y) noexcept {
        const auto i = reinterpret_cast<std::uintptr_t>(x);
        const auto j = reinterpret_cast<std::uintptr_t>(y);
        return (i < j ? j - i : i - j) >= span;
    };
    if (!disjoint(a.data, b.data) || !disjoint(a.data, types.data) || !disjoint(b.data, types.data))
        return false;
    // Validate the whole transfer before any write. Disjoint rows can then
    // be committed in place without a temporary copy or further fallbacks.
    const auto valid = [](const void* type, Q x, Q y) {
        return type && x >= 0 && x <= maximum * scale && y >= 0 && y <= maximum * scale;
    };
    if constexpr (InPlace) {
        for (int i = 0; i < a.count; ++i)
            if (!valid(get<const void*>(types.data, i * 8), get<Q>(a.data, i * 8), get<Q>(b.data, i * 8)))
                return false;
    }
    Q staged[2][limit];
    const Q rate = moved * scale / source;
    const Q send = moved * scale;
    const Q left = (source - moved) * scale;
    const Q right = (target + moved) * scale;
    for (int i = 0; i < a.count; ++i) {
        const auto type = get<const void*>(types.data, i * 8);
        const Q x = get<Q>(a.data, i * 8);
        const Q y = get<Q>(b.data, i * 8);
        if constexpr (!InPlace) {
            if (!valid(type, x, y)) return false;
        }
        const Q delta = (type == to) ? std::min(send, x)
                      : (type == from) ? std::max<Q>(0, x - left)
                                       : (x * rate / scale);
        const Q l = std::clamp<Q>(x - delta, 0, left);
        const Q r = std::clamp<Q>(y + delta, 0, right);
        if constexpr (InPlace) {
            std::memcpy(static_cast<unsigned char*>(a.data) + i * 8, &l, sizeof l);
            std::memcpy(static_cast<unsigned char*>(b.data) + i * 8, &r, sizeof r);
        } else {
            staged[0][i] = l;
            staged[1][i] = r;
        }
    }
    if constexpr (!InPlace) {
        std::memcpy(a.data, staged[0], span);
        std::memcpy(b.data, staged[1], span);
    }
    return true;
}
} // namespace qualifications

} // namespace v3::pop_fast
