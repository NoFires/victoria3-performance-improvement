#pragma once

#include "predictions.hpp"

namespace v3::formation {
using P = const unsigned char*;
using prediction::load;
struct Tables { P gfx, formation, province, null_province; };
enum class Result { unchanged, unknown, timer, remove, relocate, add, layout, epoch };

// Predict the two passes at 28B2500 under the original map lock.
// A set bit means the exact live ID was seen, including its generation.
inline Result check(P manager, P game, P ids, P invalid, Tables vt) {
    if (!manager || !game || !ids || !invalid || load<P>(invalid) != vt.null_province)
        return Result::layout;
    const auto db = load<P>(game + 0x120);
    if (!db) return Result::unknown;
    const auto old = load<P>(manager + 0x80), all = load<P>(db + 0x4508);
    const auto slots = load<P>(ids + 0x20), provinces = load<P>(game + 0xb0);
    const int n = load<int>(manager + 0x8c), m = load<int>(db + 0x4514);
    const int count = load<int>(ids + 0x2c), limit = load<int>(game + 0xbc);
    constexpr unsigned max_ids = 8192;
    if (n < 0 || m < 0 || unsigned(n) > max_ids || unsigned(m) > max_ids ||
        count < 0 || limit < 0 || limit > 65536 || (n && !old) || (m && !all) ||
        (count && !slots) || (limit && !provinces)) return Result::unknown;
    auto resolve = [&](unsigned id) -> P {
        const unsigned index = id & 0xffffff;
        if (index >= max_ids || index >= unsigned(count)) return nullptr;
        const auto p = slots + 16 * index;
        if (load<unsigned>(p + 4) != (id & 0xff000000)) return nullptr;
        return load<P>(p + 8);
    };
    auto province = [&](P f) -> P {
        if (load<uint16_t>(f + 0x130) != 0x44) return invalid;
        const int i = load<int>(f + 0x138);
        return i < 0 || i >= limit ? nullptr : load<P>(provinces + 8 * i);
    };
    uint64_t seen[max_ids / 64]{};
    for (int i = 0; i < n; ++i) {
        const auto g = load<P>(old + 8 * i);
        if (!g || load<P>(g) != vt.gfx) return Result::layout;
        const auto id = load<unsigned>(g + 0x18);
        const auto f = resolve(id);
        if (!f || load<P>(f) != vt.formation || load<unsigned>(f + 8) != id) return Result::unknown;
        if (load<unsigned>(g + 0x6c)) return Result::timer;
        const auto p = province(f);
        if (!p || (f[0x461] & 0x20) || p == invalid) return Result::remove;
        if (load<P>(p) != vt.province) return Result::unknown;
        if (load<unsigned>(p + 0x10) != load<uint16_t>(g + 0x64)) return Result::relocate;
        seen[(id & 0xffffff) >> 6] |= uint64_t{1} << (id & 63);
    }
    for (int i = 0; i < m; ++i) {
        const auto f = load<P>(all + 8 * i);
        if (!f || load<P>(f) != vt.formation) return Result::unknown;
        const auto id = load<unsigned>(f + 8);
        if (resolve(id) != f) return Result::unknown;
        // The native insertion path checks only the position, not the removal flag.
        if (!(seen[(id & 0xffffff) >> 6] & (uint64_t{1} << (id & 63))) &&
            province(f) != invalid) return Result::add;
    }
    return Result::unchanged;
}
} // namespace v3::formation
