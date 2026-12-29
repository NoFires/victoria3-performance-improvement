#include "save_capacity.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <random>

using namespace v3::save;
// Model repeated native growth independently for the first large ZIP write.
static void test_merge() {
    std::mt19937 rng(178);
    int lengths[count]{};
    Buffer dst{1, 65536, 51200, 1};
    lengths[0] = 2000000;
    lengths[1] = 4000000;
    lengths[2] = 6100000;
    lengths[3] = 1000000;
    Projection p{};
    const int old = dst.size + lengths[0];
    const int result = capacity(dst, old, 0, lengths, false, &p);
    assert(result == ((13151200 + 8191) & ~4095) && result > old);
    assert(p.skipped == 3 && p.final == 24302400 && p.previous == 12151200);
    assert(p.copied == 2051200 + 6051200 + 12151200);
    Projection reusable{};
    const int reserved = capacity(dst, old, 0, lengths, true, &reusable);
    assert(reserved == ((13151200 + (4 << 20) + 4095) & ~4095));
    assert(reusable.skipped == 3 && reusable.final == p.final);
    assert(capacity(dst, old, 0, lengths, true) == old);
    assert(capacity(dst, old, 0, lengths, false) == old);
    assert(capacity(dst, old - 1, 0, lengths, false, &p) == old - 1);
    lengths[77] = INT32_MAX;
    assert(capacity(dst, old, 0, lengths, false, &p) == old);
    lengths[77] = -1;
    assert(capacity(dst, old, 0, lengths, false, &p) == old);
    lengths[77] = 0;
    dst.capacity = 1 << 20;
    assert(capacity(dst, old, 0, lengths, false, &p) == old);
    assert(capacity(dst, old, 0, lengths, true, &reusable) == reserved);
    // Reuse across saves. A later growth must cover all sections, not double the old buffer.
    constexpr int mib = 1 << 20;
    Buffer previous{1, 151 * mib, 150 * mib, 1};
    int next[count]{2 * mib, 3 * mib};
    assert(capacity(previous, 300 * mib, 0, next, true, &reusable) == 159 * mib);
    assert(capacity(previous, 300 * mib - 1, 0, next, true, &reusable) == 300 * mib - 1);
    next[0] = mib;
    assert(capacity(previous, 300 * mib, 0, next, true, &reusable) == 300 * mib);
    unsigned hits = 0;
    for (int j = 0; j < 10000; ++j) {
        dst.capacity = 1 + rng() % 1048575;
        dst.size = rng() % dst.capacity;
        const int first = rng() % count;
        int64_t size = dst.size, cap = dst.capacity, prior = 0;
        int64_t copied = 0;
        int request = 0, grows = 0;
        for (int i = first; i < count; ++i) {
            lengths[i] = rng() % 7000000 + 1;
            if (i == first) lengths[i] += 1048576;
            if (size + lengths[i] > cap) {
                prior = cap;
                cap = std::max(2 * size, size + lengths[i]);
                if (!grows++) request = static_cast<int>(cap);
                else copied += size;
            }
            size += lengths[i];
        }
        const bool reused = j % 2;
        const int ask = capacity(dst, request, first, lengths, reused, &p);
        if (ask <= request) continue;
        ++hits;
        assert(ask < cap && ask >= size + (reused ? 4 << 20 : 4096) && !(ask & 4095));
        assert(p.final == cap && p.previous == prior && p.skipped == grows - 1);
        assert(p.copied == copied && dst.capacity + int64_t(ask) < prior + cap);
    }
    assert(hits > 9000);
    std::printf("PASS save merge: %u/10000 smaller peaks and bounded copies\n", hits);
}

int main() {
    test_merge();
    int len[count]{};
    Buffer dst{1, 117459182, 116007706, 1};
    const int request = dst.size * 2;
    len[56] = 30000000;
    len[77] = 156336528 - dst.size - len[56];
    const int proposed = capacity(dst, request, 56, len, false);
    assert(proposed == ((156336528 + 8191) & ~4095) && proposed < request);
    assert(capacity(dst, request, 56, len, true) == 160534528);
    assert(capacity(dst, request, -1, len, false) == request);
    assert(capacity(dst, request, count, len, false) == request);
    assert(capacity(dst, request, 56, nullptr, false) == request);
    assert(capacity(dst, request - 1, 56, len, false) == request - 1);
    len[76] = -1;
    assert(capacity(dst, request, 56, len, false) == request);
    len[76] = INT32_MAX;
    assert(capacity(dst, request, 56, len, false) == request);
    std::mt19937 rng(1153);
    unsigned reduced = 0;
    for (unsigned n = 0; n < 50000; ++n) {
        const int start = rng() % count;
        dst.size = 1 + rng() % 1000000000;
        dst.capacity = dst.size + rng() % 500000;
        int64_t total = dst.size;
        for (int i = start; i < count; ++i) total += len[i] = rng() % 18000000;
        const int old = std::max(dst.size * 2, dst.size + len[start]);
        const int adjusted = capacity(dst, old, start, len, n % 2);
        if (adjusted == old) continue;
        ++reduced;
        assert(adjusted < old && adjusted >= total + 4096 && !(adjusted & 4095));
        assert(adjusted > dst.capacity && dst.size + len[start] > dst.capacity);
    }
    assert(reduced && reduced < 50000);
    std::printf("PASS save capacity: %u/50000 bounded reductions, example %d -> %d bytes\n",
                reduced, request, proposed);
}
