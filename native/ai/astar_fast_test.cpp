#include "astar_fast.hpp"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

namespace {
using v3::astar_fast::Node40;
using v3::astar_fast::StatePassCache;
using v3::astar_fast::heap_pop;
using v3::astar_fast::heap_push;
using v3::astar_fast::heuristic_exact;
using v3::astar_fast::isqrt_exact;
using v3::astar_fast::mul_div_100000_exact;
using v3::astar_fast::node_worse;

void ref_push(std::vector<Node40>& h, const Node40& v) {
    h.push_back(v);
    std::push_heap(h.begin(), h.end(), [](const Node40& a, const Node40& b) {
        return node_worse(a, b);
    });
}

Node40 ref_pop(std::vector<Node40>& h) {
    const Node40 top = h.front();
    // Exact MSVC _Pop_heap_hole_by_index tie-break: right child wins ties.
    Node40 val = h.back();
    h.pop_back();
    if (!h.empty()) {
        size_t hole = 0;
        const size_t bottom = h.size();
        const size_t top_idx = 0;
        while (2 * hole + 2 < bottom) {
            size_t child = 2 * hole + 2;
            if (node_worse(h[child], h[child - 1])) --child;
            h[hole] = h[child];
            hole = child;
        }
        if (2 * hole + 2 == bottom) {
            h[hole] = h[bottom - 1];
            hole = bottom - 1;
        }
        while (hole > top_idx) {
            const size_t parent = (hole - 1) / 2;
            if (!node_worse(h[parent], val)) break;
            h[hole] = h[parent];
            hole = parent;
        }
        h[hole] = val;
    }
    return top;
}

int64_t ref_isqrt(int64_t n) {
    if (n <= 1) return n;
    uint64_t u = static_cast<uint64_t>(n);
    uint64_t x = 1ULL << ((64 - std::countl_zero(u) + 1) >> 1);
    for (;;) {
        uint64_t nx = (x + u / x) >> 1;
        if (nx >= x) return static_cast<int64_t>(x);
        x = nx;
    }
}
} // namespace

int main() {
    // 1. Heap tie-break & ordering tests.
    {
        std::mt19937 rng(0xC0FFEEu);
        std::vector<Node40> fast_h, ref_h;
        for (int step = 0; step < 5000; ++step) {
            if (fast_h.empty() || (rng() & 3u) != 0) {
                Node40 n{};
                n.id = static_cast<int32_t>(rng() % 5);
                n.f = static_cast<int64_t>(rng() % 4) * 10;
                n.flag = static_cast<uint8_t>(rng() & 1u);
                n.g = step;
                heap_push(fast_h, n);
                ref_push(ref_h, n);
            } else {
                const Node40 a = heap_pop(fast_h);
                const Node40 b = ref_pop(ref_h);
                assert(a.id == b.id && a.f == b.f && a.flag == b.flag && a.g == b.g);
            }
        }
        while (!fast_h.empty()) {
            const Node40 a = heap_pop(fast_h);
            const Node40 b = ref_pop(ref_h);
            assert(a.id == b.id && a.f == b.f && a.flag == b.flag && a.g == b.g);
        }
    }

    // 2. mul_div_100000_exact tests (normal + overflow-split + negative).
    {
        const int64_t vals[] = {
            0, 1, -1, 99999, -99999, 100000, -100000,
            0xB504F333LL, -0xB504F333LL, 0xB504F334LL, -0xB504F334LL,
            10000000000LL, -10000000000LL
        };
        for (int64_t a : vals) {
            for (int64_t b : vals) {
                const __int128 prod = static_cast<__int128>(a) * static_cast<__int128>(b);
                const __int128 expected = prod / 100000;
                if (expected >= std::numeric_limits<int64_t>::min() &&
                    expected <= std::numeric_limits<int64_t>::max()) {
                    const int64_t got = mul_div_100000_exact(a, b);
                    assert(got == static_cast<int64_t>(expected));
                }
            }
        }
    }

    // 3. isqrt_exact tests.
    {
        for (int64_t i = -2; i <= 10000; ++i) {
            assert(isqrt_exact(i) == (i <= 1 ? i : ref_isqrt(i)));
        }
        for (int bit = 10; bit < 63; ++bit) {
            const int64_t p = 1LL << bit;
            for (int64_t d : {-2LL, -1LL, 0LL, 1LL, 2LL}) {
                const int64_t v = p + d;
                assert(isqrt_exact(v) == ref_isqrt(v));
            }
        }
        assert(isqrt_exact(std::numeric_limits<int64_t>::max()) ==
               ref_isqrt(std::numeric_limits<int64_t>::max()));
        assert(isqrt_exact(std::numeric_limits<int64_t>::max() - 1) ==
               ref_isqrt(std::numeric_limits<int64_t>::max() - 1));
    }

    // 4. heuristic_exact wrap-around tests.
    {
        constexpr int64_t half_w = 4096LL * 100000LL;
        constexpr int64_t full_w = 8192LL * 100000LL;
        assert(heuristic_exact(0, 0, 300000, 400000, false, half_w, -half_w, full_w) == 500000);
        // Wrapped across seam: dx = 8000*100000 -> full_w - dx = 192*100000.
        assert(heuristic_exact(8000LL * 100000LL, 0, 0, 0, true, half_w, -half_w, full_w) ==
               192LL * 100000LL);
        assert(heuristic_exact(0, 0, 8000LL * 100000LL, 0, true, half_w, -half_w, full_w) ==
               192LL * 100000LL);
        assert(heuristic_exact(0, 0, 0, 0, true, half_w, -half_w, full_w) == 0);
        assert(heuristic_exact(1, 0, 0, 0, true, half_w, -half_w, full_w) == 1);
    }

    // 5. StatePassCache tests including O(1) reset & uint32 wrap-around.
    {
        StatePassCache cache;
        bool out = false;
        cache.reset();
        assert(!cache.lookup(42, 0, out));
        cache.insert(42, 0, true);
        cache.insert(42, 1, false);
        assert(cache.lookup(42, 0, out) && out == true);
        assert(cache.lookup(42, 1, out) && out == false);
        cache.reset();
        assert(!cache.lookup(42, 0, out));
        assert(!cache.lookup(42, 1, out));
        // Force uint32 wrap-around.
        cache.gen = std::numeric_limits<uint32_t>::max();
        cache.reset();
        assert(cache.gen == 1);
        assert(!cache.lookup(42, 0, out));
    }

    std::puts("PASS astar_fast heap tie-break, mul_div, isqrt, heuristic, state pass cache");
    return 0;
}
