#include "predictions.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <random>

using namespace v3::prediction;
template<class T> void put(Byte* p, T value) {
    std::memcpy(p, &value, sizeof(value));
}

int main() {
    Byte cal[365]{}, ctx[0x20]{}, person[0x70]{}, source[0x138]{};
    int n = 0;
    for (int m : {31,28,31,30,31,30,31,31,30,31,30,31})
        for (int d = 0; d < m; ++d) cal[n++] = static_cast<Byte>(d);
    assert(n == 365);
    auto skip = [&] { return inactive(cal, ctx, person); };
    put(person + 8, 1u);
    assert(!skip());
    put(ctx + 8, source);
    assert(skip());
    for (int field : {0x24, 0x10c, 0x120, 0x127, 0x128, 0x12f, 0x130, 0x137}) {
        source[field] = 1;
        assert(!skip());
        source[field] = 0;
    }
    for (uint32_t i = 0; i < 996450; ++i) {
        put(person + 8, i);
        assert(skip() == (i % 30 && i % 182 && i % 365 && i % 1825 && i % 3650));
    }
    person[0x6c] = 255;
    put(ctx + 0x18, UINT32_MAX);
    put(person + 8, 1u);
    for (int d = -365; d <= 365; ++d) {
        put(person + 0x68, 43800000 + 24 * d);
        const auto day = cal[(d + 365) % 365];
        assert(skip() == (day != 0 && day != 30));
    }

    Byte data[0x220]{};
    put(data + 0x218, 5);
    put(data + 0x1bc, 10);
    put(data + 0x208, 30);
    put(data + 0xa8, int64_t(47));
    int64_t result = 1;
    for (int level : {INT32_MIN, -30371, 30371, INT32_MAX})
        assert(!rate(data, level, result) && result == 1);
    assert(!rate(nullptr, 0, result));
    std::mt19937_64 rng(229);
    for (int i = -30370; i <= 30370; ++i) {
        auto slope = int64_t(rng() % 1000001) - 500000;
        put(data + 0x28, slope);
        put(data + 0x128, int64_t(-11));
        put(data + 0xd0, -slope);
        put(data + 0x1c0, int64_t(17));
        put(data + 0x1a0, slope + 1);
        put(data + 0x78, int64_t(-19));
        auto expected = i < 5 ? i * slope - 11 : i < 10 ? 17 - i * slope :
                        i < 30 ? i * (slope + 1) - 19 : 47;
        assert(rate(data, i, result) && result == expected);
    }
    const unsigned saved = _mm_getcsr();
    for (auto rounding : {_MM_ROUND_NEAREST, _MM_ROUND_UP, _MM_ROUND_DOWN, _MM_ROUND_TOWARD_ZERO}) {
        const auto mode = ((saved | _MM_MASK_MASK) & ~(_MM_ROUND_MASK | _MM_EXCEPT_MASK)) | rounding;
        _mm_setcsr(mode & ~_MM_MASK_INEXACT);
        assert(!distance(INT64_MAX, result));
        _mm_setcsr(mode);
        assert(!distance(INT64_MIN, result) && !distance(1, result));
        for (int i = 0; i < 20000; ++i) {
            const int64_t root = i == 0 ? 3037000499LL : 2 + rng() % 3037000498ULL;
            for (auto n : {root * root - 1, root * root, root * root + 1, int64_t(INT64_MAX)}) {
                assert(distance(n, result) && _mm_getcsr() == mode);
                const auto r = static_cast<uint64_t>(result);
                assert(r * r <= uint64_t(n) && (r + 1) * (r + 1) > uint64_t(n));
            }
        }
    }
    _mm_setcsr(saved);
    std::puts("Pulse, ownership, 60741 rates and exact route distances OK");
}
