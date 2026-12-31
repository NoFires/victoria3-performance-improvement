#pragma once
#include "migration.hpp"

namespace v3::migration {
using Find = const void** (*)(const void*, const void**, const void*);
constexpr uintptr_t outer_find = 0x14ee5e6, inner_find = 0x14eeae6;

inline uintptr_t end_slot(const Fields& f) {
    return f.slots + (uintptr_t(f.mask) + f.probe + 1) * 12;
}

// Only the two synchronous copy -> lookup pairs in the 1.15.3 migration loop.
// A source which is itself a local copy is destroyed before the lookup.
struct Lookup {
    const void* table{};
    const void* source{};
    uintptr_t site{}, end{};

    bool bind(uintptr_t base, uintptr_t ret, void* dst, const void* src) {
        if (ret != 0x14ee575 && ret != 0x14eea73) return false;
        if (table) {
            if (table == dst) *this = {};
            return false;
        }
        const auto d = reinterpret_cast<uintptr_t>(dst);
        const auto s = reinterpret_cast<uintptr_t>(src);
        if (s == d + 0xb0 || s == d + 0xd8 || s + 0x38 == d) return false;
        Fields f;
        if (!read_fields(base, dst, src, f) || !layout_bits(f)) return false;
        *this = {dst, src, ret == 0x14ee575 ? outer_find : inner_find, end_slot(f)};
        return true;
    }

    bool take(uintptr_t ret, const void* dst, Lookup& out) {
        if (!table || ret != site || table != dst) return false;
        out = *this;
        *this = {};
        return true;
    }

    const void** read(Find find, uintptr_t base, const void** out, const void* key) const {
        const auto result = find(source, out, key);
        if (reinterpret_cast<uintptr_t>(*out) == end)
            *out = reinterpret_cast<const void*>(base + 0x5cac454);
        return result;
    }
};
} // namespace v3::migration
