// Tests ship_queue.hpp and fixed.hpp against references transcribed from the 1.15.3 arm64 code.
#include "../src/ship_queue.hpp"
#include <algorithm>
#include <cinttypes>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <random>
#include <utility>

using namespace v3mac::ship_queue;
namespace fixed = v3mac::fixed;

namespace {

using I = std::int64_t;
using U = std::uint64_t;

long checks = 0, failures = 0;
bool expect(bool ok, const char* what, int line, I a = 0, I b = 0) {
    ++checks;
    if (ok) return true;
    if (++failures <= 20) std::fprintf(stderr, "FAIL line %d: %s (%" PRId64 ", %" PRId64 ")\n", line, what, a, b);
    return false;
}
#define CHECK(c) expect((c), #c, __LINE__)

// ---- arm64 operations, registers held as U ----
U smulh(U a, U b) { return static_cast<U>((static_cast<__int128>(static_cast<I>(a)) * static_cast<I>(b)) >> 64); }
U umulh(U a, U b) { return static_cast<U>((static_cast<unsigned __int128>(a) * b) >> 64); }
U sdiv(U a, U b) {
    if (!b) return 0;
    if (static_cast<I>(a) == INT64_MIN && static_cast<I>(b) == -1) return a;
    return static_cast<U>(static_cast<I>(a) / static_cast<I>(b));
}
U asr(U a, int n) { return static_cast<U>(static_cast<I>(a) >> n); }
U movk(U x, U imm, int shift) { return (x & ~(U{0xffff} << shift)) | imm << shift; }
U neg(U x) { return U{0} - x; }
bool gt(U a, U b) { return static_cast<I>(a) > static_cast<I>(b); }
bool lt(U a, U b) { return static_cast<I>(a) < static_cast<I>(b); }

const U magic = movk(movk(movk(0xe109, 0xc6d1, 16), 0x6b11, 32), 0x29f1, 48);   // signed /100000
const U magic_u = movk(movk(movk(0x7843, 0x71b4, 16), 0x5ac4, 32), 0x0a7c, 48); // unsigned /100000
const U k100000 = movk(0x86a0, 0x1, 16);

// The recurring "smulh; asr #14; add lsr #63" signed division by 100000.
U by_one(U x) {
    const U t = smulh(x, magic);
    return asr(t, 14) + (t >> 63);
}

// CConstructionQueue::PredictConstructionSpeedData, 10041bc6c..10041bd34 (x8 / x3).
I div_10041bc58(I a, I b) {
    U x8 = static_cast<U>(a), x3 = static_cast<U>(b), x10, x11, x12, x13;
    if (x3 == 0) return INT64_MAX;                                      // cbz -> 10041bcd0
    x10 = movk(movk(neg(0x8da4), 0x29dc, 16), 0xac1d, 32);              // bc6c
    x11 = movk(movk(neg(0x1b48), 0x53b8, 16), 0x583a, 32);              // bc78
    x10 = x8 + x10;                                                     // bc84
    if (x10 > x11) {                                                    // bc8c b.hi bcd8
        x10 = k100000;
        x10 = x8 * x10;                                                 // bce0
        return static_cast<I>(sdiv(x10, x3));                           // bce4
    }
    x10 = static_cast<I>(x3) < 0 ? neg(x3) : x3;                        // bc94 cneg
    x11 = movk(movk(0xe400, 0x540b, 16), 0x2, 32);                      // bc98
    if (x10 >= x11) {                                                   // bca8 b.lo not taken
        x10 = by_one(x3);                                               // bcbc..bcc4
        return static_cast<I>(sdiv(x8, x10));                           // bcc8
    }
    x10 = by_one(x8);                                                   // bcfc..bd04
    x11 = k100000;
    x10 = x10 * x11;                                                    // bd10
    x12 = x8 - x10;                                                     // bd14
    x13 = sdiv(x10, x3);                                                // bd18
    x10 = x10 - x13 * x3;                                               // bd1c msub
    x10 = x10 * x11;                                                    // bd20
    x10 = sdiv(x10, x3);                                                // bd24
    x12 = x12 * x11;                                                    // bd28
    x12 = sdiv(x12, x3);                                                // bd2c
    x10 = x13 * x11 + x10;                                              // bd30 madd
    x10 = x10 + x12;                                                    // bd34
    return static_cast<I>(x10);
}

// Same function, 10041bd40..10041bdd8 (x11 * x3).
I mul_10041bc58(I a, I b) {
    U x11 = static_cast<U>(a), x3 = static_cast<U>(b), x12, x13, x14, x15, x16;
    x12 = movk(0xf333, 0xb504, 16);                                     // bd40
    x13 = movk(movk(0xe667, 0x6a09, 16), 0x1, 32);                      // bd48
    x14 = x3 + x12;                                                     // bd54
    if (!(x14 >= x13)) {                                                // bd5c b.hs
        x12 = x11 + x12;                                                // bd60
        if (!(x12 >= x13)) {                                            // bd68 b.hs
            x12 = x11 * x3;                                             // bd6c
            return static_cast<I>(by_one(x12));                         // bd80..bd88
        }
    }
    x12 = gt(x3, x11) ? x3 : x11;                                       // bd94
    x13 = lt(x11, x3) ? x11 : x3;                                       // bd9c
    x15 = by_one(x12);                                                  // bdb0..bdb8
    x16 = k100000;
    x12 = x12 - x15 * x16;                                              // bdc4 msub
    x12 = x12 * x13;                                                    // bdc8
    x12 = by_one(x12);                                                  // bdcc..bdd4
    x12 = x15 * x13 + x12;                                              // bdd8 madd
    return static_cast<I>(x12);
}

// CalcConstructionConsumptionGoods, 1008ff4c4..1008ff59c: share = own (x8) / whole (x9).
// 1008ff698..1008ff744 (used / cost) is the same sequence with the registers renamed.
I div_1008ff360(I a, I b) {
    U x8 = static_cast<U>(a), x9 = static_cast<U>(b), x10, x11, x15, x16, x14;
    x15 = movk(movk(neg(0x8da4), 0x29dc, 16), 0xac1d, 32);              // f4c4
    x16 = movk(movk(neg(0x1b47), 0x53b8, 16), 0x583a, 32);              // f4d0
    x14 = k100000;
    x10 = x8 + x15;                                                     // f500
    if (x10 >= x16) {                                                   // f508 b.hs f540
        x8 = x8 * x14;                                                  // f540
        return static_cast<I>(sdiv(x8, x9));                            // f544
    }
    x10 = movk(movk(0xe3ff, 0x540b, 16), 0x2, 32);                      // f50c
    if (!(x9 <= x10)) {                                                 // f51c b.ls
        x9 = x9 >> 5;                                                   // f520
        x10 = magic_u;
        x9 = umulh(x9, x10);                                            // f534
        x9 = x9 >> 7;                                                   // f538
        return static_cast<I>(sdiv(x8, x9));                            // f544
    }
    x10 = by_one(x8);                                                   // f564..f56c
    x11 = k100000;
    x10 = x10 * x11;                                                    // f578
    x8 = x8 - x10;                                                      // f57c
    x11 = sdiv(x10, x9);                                                // f580
    x10 = x10 - x11 * x9;                                               // f584 msub
    x10 = x10 * x14;                                                    // f588
    x10 = sdiv(x10, x9);                                                // f58c
    x8 = x8 * x14;                                                      // f590
    x8 = sdiv(x8, x9);                                                  // f594
    x9 = x11 * x14 + x10;                                               // f598 madd
    return static_cast<I>(x9 + x8);                                     // f59c
}

const U bias = movk(0xf333, 0xb504, 16);                                // x28
const U range = movk(movk(0xe667, 0x6a09, 16), 0x1, 32);                // x19

// 1008ff784..1008ff7dc: ratio (x22) * amount (x8).
I mul_ratio(I ratio, I amount) {
    U x22 = static_cast<U>(ratio), x8 = static_cast<U>(amount), x9, x10, x11, x21;
    x21 = x22 + bias;                                                   // f784
    x9 = gt(x22, x8) ? x22 : x8;                                        // f790
    x10 = lt(x8, x22) ? x8 : x22;                                       // f798
    x11 = by_one(x9);                                                   // f79c..f7a4
    x9 = x9 - x11 * k100000;                                            // f7a8 msub
    x9 = x9 * x10;                                                      // f7ac
    x9 = by_one(x9);                                                    // f7b0..f7b8
    x9 = x11 * x10 + x9;                                                // f7bc madd
    x10 = x8 * x22;                                                     // f7c0
    x10 = by_one(x10);                                                  // f7c4..f7cc
    x8 = x8 + bias;                                                     // f7d0
    const bool slow = (x8 < range) ? x21 >= range : true;               // f7d4 cmp; ccmp #2, lo; csel hs
    return static_cast<I>(slow ? x9 : x10);
}

// 1008ff7e0..1008ff848: unit (x8) * share (x24). Native only gets here with share >= 1.
I mul_share(I unit, I share) {
    U x8 = static_cast<U>(unit), x24 = static_cast<U>(share), x9, x10, x11;
    const U x20 = bias + 1;                                             // f628
    if (!(x24 >= x20)) {                                                // f7e4 b.hs
        x9 = x8 + bias;
        if (!(x9 >= range)) {                                           // f7f0 b.hs
            x8 = x8 * x24;                                              // f7f4
            return static_cast<I>(by_one(x8));                          // f7f8..f800
        }
    }
    x9 = gt(x24, x8) ? x24 : x8;                                        // f80c
    x8 = lt(x8, x24) ? x8 : x24;                                        // f814
    x10 = x9 >> 5;                                                      // f818
    x11 = magic_u;
    x10 = umulh(x10, x11);                                              // f82c
    x10 = x10 >> 7;                                                     // f830
    x9 = x9 - x10 * k100000;                                            // f834 msub
    x9 = x9 * x8;                                                       // f838
    x9 = by_one(x9);                                                    // f83c..f844
    return static_cast<I>(x10 * x8 + x9);                               // f848 madd
}

// ---- fixed.hpp ----
std::vector<I> boundaries() {
    std::vector<I> out = {0, INT64_MAX, INT64_MAX - 1, INT64_MIN, INT64_MIN + 1};
    for (const I v : {I{1}, I{2}, I{99999}, I{100000}, I{100001}, I{9999999999}, I{92233720368547}, I{2 * 92233720368547},
                      I{0xb504f333}, I{0x16a09e667}, I{0x16a09e667 - 0xb504f333}, I{1} << 31, I{1} << 32, I{10000000000},
                      I{1000000000000000}, I{1000000000000000000}})
        for (const I d : {-2, -1, 0, 1, 2}) {
            out.push_back(v + d);
            out.push_back(-(v + d));
        }
    return out;
}

void check_fixed(I a, I b) {
    const I product = fixed::mul(a, b);
    expect(product == mul_10041bc58(a, b), "fixed::mul vs 10041bd40", __LINE__, a, b);
    expect(product == mul_ratio(a, b), "fixed::mul vs 1008ff784", __LINE__, a, b);
    if (b >= 1) {
        expect(product == mul_share(a, b), "fixed::mul vs 1008ff7e0", __LINE__, a, b);
        const I quotient = fixed::div(a, b);  // positive divisors only, per fixed.hpp
        expect(quotient == div_10041bc58(a, b), "fixed::div vs 10041bc6c", __LINE__, a, b);
        expect(quotient == div_1008ff360(a, b), "fixed::div vs 1008ff4c4", __LINE__, a, b);
    }
}

void test_fixed(std::mt19937_64& random) {
    const auto edges = boundaries();
    for (const I a : edges)
        for (const I b : edges) check_fixed(a, b);
    // Uniform bit widths reach every branch far more often than uniform values would.
    const auto draw = [&] {
        const U r = random();
        if ((r & 15) == 0) return static_cast<I>(static_cast<U>(edges[(r >> 8) % edges.size()]) + (r >> 40) % 7 - 3);
        const U v = random() >> (r >> 4 & 63);
        return static_cast<I>(r & 16 ? neg(v) : v);
    };
    for (int i = 0; i < 3'000'000; ++i) {
        const I a = draw();
        I b = draw();
        if ((i & 1) && b < 0) b = static_cast<I>(neg(static_cast<U>(b)));  // more divisor cases
        check_fixed(a, b);
    }
}

// ---- progress() ----
struct Item {
    U table;
    std::uint32_t id, pad;
    std::uint8_t unused[0x38];
    I remaining;  // +0x48
    I cap, efficiency;
    Pair forced;
};
static_assert(offsetof(Item, id) == 8 && offsetof(Item, remaining) == 0x48);

struct Call {
    const void* item;
    I budget;
    bool operator==(const Call&) const = default;
};

// Either the engine's prediction (10041bc58..10041bdfc) or an arbitrary pair stored in the item.
struct Predict {
    std::vector<Call>& calls;
    bool engine;
    Pair operator()(const void* item, I budget) {
        calls.push_back({item, budget});
        const auto& it = *static_cast<const Item*>(item);
        if (!engine) return it.forced;
        const I x9 = std::min(it.cap, budget), x8 = std::min(it.cap, it.remaining);
        const I x10 = it.efficiency ? div_10041bc58(x8, it.efficiency) : INT64_MAX;
        const I x11 = std::min(x10, x9);
        const I x12 = mul_10041bc58(x11, it.efficiency);
        const I x13 = static_cast<I>(static_cast<U>(x8) - static_cast<U>(x12));
        const bool capped = x8 > x12 && x10 < x9;
        return {static_cast<I>(static_cast<U>(capped ? x13 : 0) + static_cast<U>(x11)), capped ? x8 : x12};
    }
};

// The loop at 1008feeb4..1008ff100: stop once budget < 1, linear scan over the ids seen so far,
// a repeat appends a zero pair, anything else is predicted and its .used leaves the budget.
std::vector<Pair> naive(const std::vector<const void*>& entries, I budget, Predict predict) {
    std::vector<Pair> out;
    std::vector<std::uint32_t> ids;
    for (std::size_t i = 0; i < entries.size() && budget >= 1; ++i) {
        const auto& item = *static_cast<const Item*>(entries[i]);
        if (std::find(ids.begin(), ids.end(), item.id) != ids.end()) {
            out.push_back({0, 0});
            continue;
        }
        ids.push_back(item.id);
        const Pair pair = predict(&item, budget);
        out.push_back(pair);
        budget = static_cast<I>(static_cast<U>(budget) - static_cast<U>(pair.used));
    }
    return out;
}

struct Queue {
    std::vector<Item> items;
    std::vector<const void*> entries;
    // Several entries may point at one item, as well as different items sharing an id.
    void link(std::mt19937_64& random, bool repeat_pointers) {
        entries.clear();
        for (std::size_t i = 0; i < items.size(); ++i)
            entries.push_back(&items[repeat_pointers && random() % 8 == 0 ? random() % items.size() : i]);
    }
};

Item make_item(std::mt19937_64& random, std::uint32_t id) {
    Item item{};
    item.id = id;
    item.remaining = static_cast<I>(random() % 20'000'000) - 100'000;
    item.cap = random() % 8 ? static_cast<I>(random() % 3'000'000) : static_cast<I>(random() % 3) - 1;
    item.efficiency = random() % 10 ? static_cast<I>(random() % 300'000) + 1 : 0;
    switch (random() % 8) {
        case 0: item.forced = {0, 0}; break;
        case 1: item.forced = {-static_cast<I>(random() % 100'000), -5}; break;  // budget grows
        case 2: item.forced = {static_cast<I>(random()), static_cast<I>(random())}; break;  // wraps
        default: item.forced = {static_cast<I>(random() % 500'000), static_cast<I>(random() % 500'000)};
    }
    return item;
}

void compare(Seen& seen, const Queue& queue, I budget, bool engine) {
    std::vector<Call> expected_calls, calls;
    const auto expected = naive(queue.entries, budget, Predict{expected_calls, engine});
    std::vector<Pair> out = {{123, 456}};  // must be cleared
    const auto count = static_cast<std::int32_t>(queue.entries.size());
    CHECK(progress(seen, queue.entries.data(), count, budget, out, Predict{calls, engine}));
    expect(out == expected, "pairs differ", __LINE__, static_cast<I>(out.size()), static_cast<I>(expected.size()));
    expect(calls == expected_calls, "predict calls differ", __LINE__, static_cast<I>(calls.size()),
           static_cast<I>(expected_calls.size()));
}

Queue random_queue(std::mt19937_64& random, std::size_t count) {
    Queue queue;
    const auto pool = random() % 3 == 0 ? 0 : 1 + random() % (count + 1);
    const std::uint32_t base = static_cast<std::uint32_t>(random());
    for (std::size_t i = 0; i < count; ++i) {
        std::uint32_t id;
        if (!pool) id = static_cast<std::uint32_t>(random());                              // nearly unique
        else if (random() % 2) id = base + static_cast<std::uint32_t>(random() % pool);    // dense
        else id = static_cast<std::uint32_t>(random() % pool) << 24 | (base & 0xffffff);   // same first slot
        queue.items.push_back(make_item(random, id));
    }
    queue.link(random, true);
    return queue;
}

void test_progress(std::mt19937_64& random) {
    const auto seen = std::make_unique<Seen>();
    for (int round = 0; round < 3000; ++round) {
        const auto queue = random_queue(random, random() % (round % 100 ? 60 : 2000));
        for (const I budget : {I{-1}, I{0}, I{1}, static_cast<I>(random() % 200'000),
                               static_cast<I>(random() % 100'000'000), INT64_MAX, INT64_MIN})
            compare(*seen, queue, budget, round % 2);
    }

    // Exhausted budget: exactly one prediction uses everything, the rest (even repeats) are dropped.
    Queue two;
    for (const std::uint32_t id : {7u, 7u, 8u, 7u}) {
        auto item = make_item(random, id);
        item.forced = {50, 60};
        two.items.push_back(item);
    }
    two.link(random, false);
    std::vector<Call> calls;
    std::vector<Pair> out;
    CHECK(progress(*seen, two.entries.data(), 4, 50, out, Predict{calls, false}));
    CHECK(out.size() == 1 && out[0] == (Pair{50, 60}) && calls.size() == 1);
    calls.clear();
    CHECK(progress(*seen, two.entries.data(), 4, 51, out, Predict{calls, false}));
    CHECK((out == std::vector<Pair>{{50, 60}, {0, 0}, {50, 60}}) && calls.size() == 2 && calls[1].budget == 1);

    // Empty queue (no entry pointer is read) and unusable counts.
    calls.clear();
    out = {{1, 2}};
    CHECK(progress(*seen, nullptr, 0, 1000, out, Predict{calls, false}) && out.empty() && calls.empty());
    CHECK(!progress(*seen, nullptr, -1, 1000, out, Predict{calls, false}) && out.empty() && calls.empty());

    // Capacity: 16384 entries work, distinct or not; 16385 are refused.
    for (const bool distinct : {true, false}) {
        Queue big;
        for (std::size_t i = 0; i < kMaxQueue + 1; ++i) {
            const auto n = static_cast<std::uint32_t>(i);
            // distinct: 256 ids per first slot, all different; otherwise heavy repetition
            auto item = make_item(random, distinct ? (n % 256) << 24 | n / 256 : n % 97);
            item.forced = {1, 2};
            big.items.push_back(item);
        }
        big.link(random, false);
        calls.clear();
        out = {{1, 2}};
        CHECK(!progress(*seen, big.entries.data(), kMaxQueue + 1, INT64_MAX, out, Predict{calls, false}));
        CHECK(out.empty() && calls.empty());
        big.entries.pop_back();
        compare(*seen, big, INT64_MAX, false);
        compare(*seen, big, static_cast<I>(kMaxQueue) / 2, false);
        CHECK(progress(*seen, big.entries.data(), kMaxQueue, INT64_MAX, out, Predict{calls = {}, false}));
        CHECK(out.size() == kMaxQueue && calls.size() == (distinct ? kMaxQueue : 97));
    }

    // The 16-bit pass counter wraps: tags left by the first pass must not count as seen again.
    const auto fresh = std::make_unique<Seen>();
    const auto queue = random_queue(random, 500);
    compare(*fresh, queue, INT64_MAX, false);                       // pass 1
    for (int pass = 2; pass <= 65535; ++pass) CHECK(fresh->reset(0));
    compare(*fresh, queue, INT64_MAX, false);                       // wraps back to pass 1
    for (int i = 0; i < 70000; ++i) {                               // and again, with real use
        CHECK(fresh->reset(2));
        CHECK(fresh->first(42) && !fresh->first(42));
    }
    compare(*fresh, queue, INT64_MAX, false);

    Memo memo;
    CHECK(!memo.matches(nullptr, nullptr, 0, 0));
    memo.queue = &queue;
    memo.entries = &two;
    memo.count = 3;
    memo.budget = 4;
    memo.valid = true;
    CHECK(memo.matches(&queue, &two, 3, 4));
    CHECK(!memo.matches(&two, &two, 3, 4) && !memo.matches(&queue, &queue, 3, 4));
    CHECK(!memo.matches(&queue, &two, 2, 4) && !memo.matches(&queue, &two, 3, 5));
}

// ---- Needs ----
struct List {
    std::vector<std::pair<const void*, I>> rows;
};

void test_needs(std::mt19937_64& random) {
    static const char goods[64] = {};
    Needs needs;  // reused, as the thread local one is
    for (int round = 0; round < 600; ++round) {
        const bool large = round % 50 == 0;  // thousands of (list, ratio) pairs: the table regrows
        const auto kinds = 1 + random() % (large ? 500 : 8);
        std::vector<List> lists(kinds);
        for (auto& list : lists)
            for (auto rows = random() % 6; rows; --rows) {
                const I amount = random() % 8 ? static_cast<I>(random() % 5'000'000)
                    : random() % 2 ? static_cast<I>(random()) : -static_cast<I>(random() % 1000);
                list.rows.emplace_back(&goods[random() % (large ? 64 : 5)], amount);
            }
        std::vector<I> ratios = {0, 1, -1, 50'000, 100'000, 0x16a09e667, INT64_MAX};
        for (auto extra = random() % (large ? 4000 : 4); extra; --extra)
            ratios.push_back(static_cast<I>(random() % 200'000));
        std::vector<std::pair<const List*, I>> entries;
        for (auto n = random() % (large ? 6000 : 80); n; --n) {
            auto entry = std::pair<const List*, I>{&lists[random() % kinds], ratios[random() % ratios.size()]};
            for (auto run = random() % 4 ? 1 : 1 + random() % 20; run; --run) entries.push_back(entry);
        }

        needs.clear();
        for (const auto& [list, ratio] : entries) needs.add(list, ratio);
        needs.finish([](const void* list, auto visit) {
            for (const auto& [item, amount] : static_cast<const List*>(list)->rows) visit(item, amount);
        });
        I counted = 0, rows = 0;
        for (const auto& item : needs.items) counted += item.count;
        for (const auto& [list, ratio] : entries) rows += static_cast<I>(list->rows.size());
        expect(counted == rows, "row count", __LINE__, counted, rows);

        // One finish() serves every building, each with its own share.
        for (const I share : {I{1}, I{99'999}, I{100'000}, static_cast<I>(1 + random() % 1'000'000),
                              I{0xb504f333}, I{0xb504f334}, I{INT64_MAX}}) {
            // per good: {smallest unit amount of any entry, wrapping sum of the per entry amounts}
            std::map<const void*, std::pair<I, I>> wanted, got;
            for (const auto& [list, ratio] : entries)
                for (const auto& [item, amount] : list->rows) {
                    const I unit = mul_ratio(ratio, amount);
                    auto& [least, total] = wanted.try_emplace(item, unit, 0).first->second;
                    least = std::min(least, unit);
                    total = static_cast<I>(static_cast<U>(total) + static_cast<U>(mul_share(unit, share)));
                }
            needs.scale(share, [&](const void* item, I least, I total) {
                expect(got.try_emplace(item, least, total).second, "goods visited twice", __LINE__);
            });
            expect(got == wanted, "grouped totals differ", __LINE__, round, share);
        }
    }
}

} // namespace

int main() {
    std::mt19937_64 random(0x5eed1836);
    test_fixed(random);
    test_progress(random);
    test_needs(random);
    std::printf("ship_queue_test: %ld checks, %ld failures\n", checks, failures);
    return failures != 0;
}
