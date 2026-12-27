#include "growth.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace v3::growth;

static void test_grains() {
    int scheduler = 0;
    for (int w : {1, 2, 3, 4, 8, 13, 16, 32}) {
        for (int n : {0, 1, 31, 32, 35, 36, 63, 64, 107, 108, 128, 191, 192, 193, 623, 624, 1024, 1025, 1279, 4096, 10001, 100000}) {
            const int old = std::max(1, n / (3 * w));
            const Desc d{&scheduler, 1, 0, n, w, old, 1};
            const int grain = new_grain(d);
            assert(grain == (w == 1 || old < 32 ? old : std::max(16, n / (8 * w))));
            assert(std::min(w, (n + old - 1) / old) == std::min(w, (n + grain - 1) / grain));
            const int countries = country_grain(d);
            assert(countries == (w > 1 && old >= 4 ? old / 3 : old));
            assert(std::min(w, (n + old - 1) / old) == std::min(w, (n + countries - 1) / countries));
            const int markets = country_grain(d, true);
            assert(markets == (w > 1 && old >= 2 ? 1 : old));
            assert(std::min(w, (n + old - 1) / old) == std::min(w, (n + markets - 1) / markets));
            const int nodes = modifier_grain(d);
            assert(nodes == (w > 1 && n <= 1024 && old >= 16 ? old / 2 : old));
            assert(std::min(w, (n + old - 1) / old) == std::min(w, (n + nodes - 1) / nodes));
            const int ranges = refined_grain(d, countries, 1);
            const int dirty = refined_grain(d, nodes, 8);
            assert(ranges == (countries == old ? old : n / w / 12));
            assert(dirty == (nodes == old ? old : std::max(8, n / w / 12)));
            assert(refined_grain(d, markets, 1) == markets);
            for (int size : {ranges, dirty})
                assert(std::min(w, (n + size - 1) / size) == std::min(w, (n + old - 1) / old));
            int next = 0;
            for (int start = 0; start < n; start += grain) {
                for (int i = start; i < std::min(n, start + grain); ++i) {
                    assert(i == next);
                    ++next;
                }
            }
            assert(next == n);
        }
    }
    for (const Desc& d : {Desc{nullptr, 1, 0, 9600, 4, 800, 1},
                          Desc{&scheduler, 0, 0, 9600, 4, 800, 1},
                          Desc{&scheduler, 1, 1, 9600, 4, 800, 1},
                          Desc{&scheduler, 1, 0, -1, 4, 800, 1},
                          Desc{&scheduler, 1, 0, 9600, 0, 800, 1},
                          Desc{&scheduler, 1, 0, 9600, 4, 780, 1},
                          Desc{&scheduler, 1, 0, 9600, 4, 800, 3}}) {
        assert(new_grain(d) == d.grain);
        assert(modifier_grain(d) == d.grain);
        assert(country_grain(d) == d.grain);
        assert(country_grain(d, true) == d.grain);
        assert(refined_grain(d, country_grain(d), 1) == d.grain);
        assert(refined_grain(d, modifier_grain(d), 8) == d.grain);
    }
}

static void test_price_job() {
    constexpr uintptr_t image = 0x140000000;
    constexpr uintptr_t ret = image + 0x1489581;
    alignas(16) unsigned char frame[0x100]{};
    const auto d = reinterpret_cast<Desc*>(frame + 0x20);
    auto job = frame + 0x40;
    auto source = frame + 8;
    const auto slot = reinterpret_cast<uintptr_t>(job + 0x78);
    const auto callback = image + 0xdacc60;
    std::memcpy(job + 0x50, &slot, 8);
    std::memcpy(job + 0x78, &callback, 8);
    assert(price_job(image, ret, d, job, source));
    assert(!price_job(image, ret + 1, d, job, source));
    assert(!price_job(image, ret, nullptr, job, source));
    assert(!price_job(image, ret, d, nullptr, source));
    assert(!price_job(image, ret, d, job, source + 1));
    constexpr uintptr_t market = image + 0x14896c1;
    assert(!price_job(image, market, d, job, source, true));
    const auto aggregate = image + 0x104ad50;
    std::memcpy(job + 0x78, &aggregate, 8);
    assert(price_job(image, market, d, job, source, true));
    assert(!price_job(image, market, d, job, source));
    assert(!price_job(image, ret, d, job, source, true));
    assert(!price_job(image, ret, d, job, source));
    std::memcpy(job + 0x78, &callback, 8);
    for (auto offset : {0x48, 0x50, 0x78}) {
        job[offset] ^= 1;
        assert(!price_job(image, ret, d, job, source));
        job[offset] ^= 1;
    }
}

static void test_init() {
    for (int n : {-1, 0, 1, 2, 3, 15, 16, 17, 63, 64, 1024, 32768}) {
        const int size = 96 * std::max(0, n);
        for (int offset = 0; offset < 64; ++offset) {
            std::vector<unsigned char> actual(size + 192, 0xa5);
            auto expected = actual;
            auto* p = actual.data() + 64 + offset;
            auto* ref = expected.data() + 64 + offset;
            std::memset(ref, 0, size);
            for (int i = 0; i < n; ++i) {
                ref[96 * i + 72] = 0xa0;
                ref[96 * i + 73] = 0x86;
                ref[96 * i + 74] = 0x01;
            }
            assert(init96(p, n) == p + size);
            assert(actual == expected);
        }
    }
}

int main() {
    test_grains();
    test_price_job();
    if (!__builtin_cpu_supports("avx2")) {
        std::puts("Growth grain checks passed, skipping init96 without AVX2");
        return 0;
    }
    test_init();
    std::puts("Growth grain and 96-byte initialization checks passed");
}
