#include "save_capacity.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <random>

using namespace v3::save;
static void test_workers() {
    constexpr int mib = 1 << 20;
    Buffer dst{0,0,0,1};
    for (int k : {256, 512, 1024})
        assert(worker_capacity(dst, worker_default, k, 0, 0, 85) == k * 1024);
    for (int k : {-1, 0, 1025, INT32_MAX})
        assert(worker_capacity(dst, worker_default, k, 0, 0, 85) == worker_default);
    for (int i : {0, 35, 84})
        assert(worker_capacity(dst, worker_default, 1024, i, i, 85) == mib);
    for (int n : {-1, 0, 2, 7, 16385, INT32_MAX})
        assert(worker_capacity(dst, worker_default, 1024, 0, 0, n) == worker_default);
    for (int n : {-1, 0, 1, mib, 3*mib, INT32_MAX})
        assert(worker_capacity(dst, n, 1024, 0, 0, 85) == n);
    assert(worker_capacity(dst, worker_default, 1024, 84, 85, 85) == worker_default);
    assert(worker_capacity(dst, worker_default, 1024, 85, 85, 85) == worker_default);
    assert(worker_capacity({1,0,0,1}, worker_default, 1024, 0, 0, 85) == worker_default);
    assert(worker_capacity({0,1,0,1}, worker_default, 1024, 0, 0, 85) == worker_default);
    // Larger modded chunks must still be able to grow through ordinary appends.
    for (int k : {256,512,1024}) for (int n : {0, 847572, mib, mib + 1, 2 * mib, 3 * mib}) {
        int now = worker_capacity(dst, worker_default, k, 0, 0, 85), old = worker_default;
        while (now < n) now *= 2;
        while (old < n) old *= 2;
        assert(now >= n && now <= old);
    }
}

static void test_first_hint() {
    constexpr int mib = 1 << 20;
    for (int n : {-1, 0, 2*mib, 32*mib+1, INT32_MAX})
        assert(first_capacity(first_hint(n, 1), 1) == worker_default);
    for (int n : {2*mib+1, 5727173, 7712968, 20343482, 32*mib}) {
        const auto hint = first_hint(n, 7);
        int cap = first_capacity(hint, 7);
        assert(cap >= n && cap / 2 < n && cap <= 32*mib);
        assert(first_capacity(hint, 8) == worker_default);
        assert(first_capacity(hint, 7 + (1ULL<<32)) == worker_default);
        assert(!first_hint(n, 7 + (1ULL<<32)));
    }
}

static void test_database_prefix() {
    const Buffer dst{1, 16, 12, 1};
    for (int first : {1048576, 5727185, 7712980, 18197076, INT32_MAX / 4}) {
        const int cap = database_capacity(dst, first, first - 12);
        assert(cap == 2 * first);
        // A closing token, a partial second database block, or a larger block.
        for (int bytes : {2, first / 8, first, first + 1, 2 * first}) {
            const int need = first + bytes;
            const int native = std::max(2 * first, need);
            const int grown = need <= cap ? cap : std::max(2 * first, need);
            assert(grown == native);
        }
        assert(database_capacity(dst, first, first - 11) == first);
        assert(database_capacity({1, cap, first, 1}, cap, 2) == cap);
    }
    assert(database_capacity(dst, 1048575, 1048563) == 1048575);
    assert(database_capacity(dst, INT32_MAX, INT32_MAX - 12) == INT32_MAX);
    assert(database_capacity({1,32,12,1}, 1048576, 1048564) == 1048576);
}

static void test_pop_growth() {
    // Two successive native growth points reconstructed from the binary section.
    constexpr int first = 21627213, second = 42739759, final = 55681571;
    Buffer dst{1, 21681074, first, 1};
    const int cap = pop_capacity(dst, 2 * first, 700110, 30, 80);
    // The earlier 25% margin missed when the unseen suffix grew by 40%.
    constexpr int prefix = first + 700110;
    constexpr int grown = prefix + int((final - prefix) * 14LL / 10);
    assert(grown == 69023270 && cap >= grown && cap < 2 * second);
    assert(cap + dst.capacity < 2 * first + 2 * second);
    assert(cap == 76779520 && cap % 4096 == 0);
    assert(cap <= 2 * (2 * first - (first + 29) / 30));
    // One growth earlier in the same save. Compare to the later forecast above.
    constexpr int earlier = 10840537, chunk = 773643;
    Buffer prev{1, 11302252, earlier, 1};
    const int proposed = pop_capacity(prev, 2 * earlier, chunk, 15, 80);
    constexpr int early_tail = final - earlier - chunk;
    assert(proposed == 76607488 && proposed < cap);
    assert(proposed >= earlier + chunk + early_tail * 14LL / 10);
    assert(proposed >= earlier + chunk + 64 * ((722703 * 7 + 4) / 5) + 65536);
    assert(proposed + prev.capacity < cap + dst.capacity);
    assert(pop_capacity(prev, 2 * earlier, chunk, 15, 90) == 2 * earlier);
    assert(pop_capacity(prev, 2 * earlier, chunk, 15, 60) == 2 * earlier);
    assert(pop_capacity(prev, 2 * earlier, 900000, 15, 80) == 2 * earlier);
    assert(pop_capacity({1, 100000001, 100000000, 1}, 200000000, 6500000, 15, 80) == 200000000);
    assert(pop_capacity({1, proposed, proposed, 1}, 2 * proposed, proposed / 30, 30, 80) == 2 * proposed);
    // Exceeding the estimate must still take the ordinary append and growth path.
    Buffer full{1, cap, cap, 1};
    assert(pop_capacity(full, 2 * cap, cap / 34, 34, 80) == 2 * cap);
    assert(pop_capacity(full, 2 * cap, 1, 75, 80) == 2 * cap);
    assert(pop_capacity(dst, 2 * first, 700110, 30, 90) == 2 * first);
    Buffer large{1, 400000001, 400000000, 1};
    assert(pop_capacity(large, 800000000, 12500000, 32, 80) == 800000000);
    for (int n : {-1, 0, 1, 53861, 930000, INT32_MAX})
        assert(pop_capacity(dst, 2 * first, n, 30, 80) == 2 * first);
    for (int i : {INT32_MIN, -1, 0, 5, 26, 40, 60, 80, INT32_MAX})
        assert(pop_capacity(dst, 2 * first, 700110, i, 80) == 2 * first);
    assert(pop_capacity(dst, 2 * first - 1, 700110, 30, 80) == 2 * first - 1);
    assert(pop_capacity(dst, 2 * first, 700110, 30, INT32_MAX) == 2 * first);
    dst = {1, 2 * first, second, 1};
    assert(pop_capacity(dst, 2 * second, 702090, 60, 80) == 2 * second);
}

static void test_country_tail() {
    // Binary countries: the first database write fills the section exactly.
    constexpr int body = 20343482;
    constexpr int request = 12 + body;
    constexpr int final = 20377865;
    Buffer dst{1, 16, 12, 1};
    const int cap = country_capacity(dst, request, body);
    assert(cap >= final && cap < 2 * request);
    assert(cap - request == 65536);
    assert(country_capacity(dst, request, body - 1) == request);
    assert(country_capacity(dst, request, INT32_MAX) == request);
    assert(country_capacity(dst, 1024, 1012) == 1024);
    assert(country_capacity(dst, INT32_MAX, INT32_MAX - 12) == INT32_MAX);
    dst.capacity = 32;
    assert(country_capacity(dst, request, body) == request);
    dst = {1, cap, cap, 1};
    assert(country_capacity(dst, 2 * cap, 2) == 2 * cap);
}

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
    test_workers();
    test_first_hint();
    test_database_prefix();
    test_pop_growth();
    test_country_tail();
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
