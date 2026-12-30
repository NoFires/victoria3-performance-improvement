#pragma once

#include <cstdint>
#include <cstring>

namespace v3::marker_diff {

struct List {
    const void* data;
    int capacity;
    int count;
};
static_assert(sizeof(List) == 16);

// Only for 1.15.3 flat marker keys (4-byte u32 or 8-byte u64), after exact
// entry prologue, caller return address, and width validation.
template<unsigned Width>
bool unchanged(const void* before, const void* fresh) noexcept {
    static_assert(Width == 4 || Width == 8);
    if (!before || !fresh || before == fresh) return false;
    List a{}, b{};
    std::memcpy(&a, before, sizeof(a));
    std::memcpy(&b, fresh, sizeof(b));
    if (a.count < 0 || a.count != b.count || a.capacity < a.count || b.capacity < b.count) {
        return false;
    }
    if (a.count == 0) return true;
    if (!a.data || !b.data) return false;
    const auto bytes = static_cast<std::uintptr_t>(a.count) * Width;
    const auto x = reinterpret_cast<std::uintptr_t>(a.data);
    const auto y = reinterpret_cast<std::uintptr_t>(b.data);
    if ((x < y ? y - x : x - y) < bytes) return false;
    return std::memcmp(a.data, b.data, bytes) == 0;
}

bool prepare(unsigned char* base, uint64_t mode);
void stats(unsigned long long* out);

} // namespace v3::marker_diff
