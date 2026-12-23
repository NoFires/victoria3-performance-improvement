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
struct Result { Q left[limit], right[limit]; };
struct View { const void* data; int capacity, count; };
static_assert(sizeof(View) == 16);

template<class T> inline T get(const void* p, int pos) noexcept {
    T v;
    std::memcpy(&v, static_cast<const unsigned char*>(p) + pos, sizeof v);
    return v;
}

inline bool predict(Result& out, View a, View b, View types,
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
    const Q rate = moved * scale / source;
    const Q send = moved * scale;
    const Q left = (source - moved) * scale;
    const Q right = (target + moved) * scale;
    for (int i = 0; i < a.count; ++i) {
        const auto type = get<const void*>(types.data, i * 8);
        const Q x = get<Q>(a.data, i * 8);
        const Q y = get<Q>(b.data, i * 8);
        if (!type || x < 0 || x > maximum * scale || y < 0 || y > maximum * scale) return false;
        const Q delta = (type == to) ? std::min(send, x)
                      : (type == from) ? std::max<Q>(0, x - left)
                                       : (x * rate / scale);
        out.left[i] = std::clamp<Q>(x - delta, 0, left);
        out.right[i] = std::clamp<Q>(y + delta, 0, right);
    }
    return true;
}
} // namespace qualifications

} // namespace v3::pop_fast
