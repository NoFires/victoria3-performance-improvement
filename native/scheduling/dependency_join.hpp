#pragma once

#include <cstdint>
#include <cstring>
#include "../wait/policy.hpp"

namespace v3::dependency_join {
using Byte = unsigned char;

template<class T>
inline T read(const Byte* p) noexcept {
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

struct Group {
    const Byte* items{};
    int count{};

    Byte* handle(int i) const noexcept {
        return read<Byte*>(items + i * sizeof(void*));
    }

    // The native list holds references until its original cleanup call.
    bool bind(Byte* group, const Byte* methods) noexcept {
        if (!group) return false;
        count = read<int>(group + 0x14);
        if (count <= 0 || count > 65 || count > read<int>(group + 0x10)) return false;
        items = read<const Byte*>(group + 8);
        if (!items) return false;
        for (int i = 0; i < count; ++i) {
            const auto h = handle(i);
            if (!h || read<const Byte*>(h) != methods) return false;
        }
        return true;
    }

    static unsigned state(Byte* h) noexcept {
        const auto task = read<Byte*>(h + 0x18);
        return task ? __atomic_load_n(reinterpret_cast<const unsigned*>(task + 0x60),
                                      __ATOMIC_ACQUIRE) : 2;
    }

    int pending(int first = 0) const noexcept {
        while (first < count && wait::complete(state(handle(first)))) ++first;
        return first;
    }
};

// Both lists have been submitted. Claim A in native order. Only while A still
// runs, help the already runnable B. The owner still drains A, then B.
template<class Claim, class Valid>
unsigned assist(const Group& a, const Group& b, Claim claim, Valid valid) {
    for (int i = a.count; i > 0; --i) {
        auto* h = a.handle(i - 1);
        if (Group::state(h) == 0) {
            if (!valid()) return 0;
            claim(h);
        }
    }
    unsigned helped = 0;
    int first = 0;
    for (int i = b.count; i > 0; --i) {
        auto* h = b.handle(i - 1);
        if (Group::state(h) != 0) continue;
        first = a.pending(first);
        if (first == a.count || !valid()) break;
        if (claim(h)) ++helped;
    }
    return helped;
}
} // namespace v3::dependency_join
