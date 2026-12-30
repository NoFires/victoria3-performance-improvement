// Synthetic test of first-child reuse using the same experimental chain
// in both arms. A nested AND is either entered
// through its callback (fresh validation) or identified for inline reuse.
#include "scope_operators.hpp"
#include "scope_type.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

namespace {
using namespace v3::scope_type;

// Marginal counts per 10,000 visited children. No script order or game data
// is replayed. See docs/RESULTS.md for the two source distributions.
#ifdef V3_SCOPE_BENCH_1920
constexpr unsigned visits = 10000, groups = 7901, empty = 3646, fallback = 94;
constexpr unsigned mixed = 1127, repeats = 256;
#else
constexpr unsigned visits = 10000, groups = 7739, empty = 3332, fallback = 15;
constexpr unsigned mixed = 1482, repeats = 256;
#endif
constexpr auto ref = contract::references[0];
static_assert(ref.kind == 5 && mixed < empty && 2 * groups >= visits + empty);

template<class T>
void put(Byte* data, size_t offset, T value) {
    std::memcpy(data + offset, &value, sizeof value);
}

void require(bool ok) {
    if (!ok) {
        std::fputs("Scope benchmark input or comparison failed\n", stderr);
        std::exit(1);
    }
}

struct Node {
    Byte data[64]{};
    Byte* list[2]{};
};

struct Fixture {
    Catalogue rules;
    std::unique_ptr<Byte[]> image = std::make_unique_for_overwrite<Byte[]>(0x6000000);
    Byte* base = image.get();
    Byte context[16]{}, scope[16]{}, tls[80]{}, registry[129 * 80]{};
    Byte pool[64]{}, rows[32]{}, object[48]{}, methods[16]{};
    std::atomic<Hit> hit{Hit::armed};
    bool reuse{};
    unsigned checks{}, hits{}, slow{};

    Fixture() {
        require(rules.init(base));
        constexpr uint32_t id = 0x7e000001;
        put(context, 0, scope);
        put(scope, 0, uint16_t{ref.kind});
        put(scope, 8, id);
        put(base, 0x5d2e028, registry);
        put(base, 0x5d2d450, int32_t{-1});
        put(registry, ref.kind * 80 + 16, base + ref.validator);
        put(base, ref.database, pool);
        put(pool, 0x20, rows);
        put(pool, 0x2c, uint32_t{2});
        put(rows, 20, id & 0xff000000u);
        put(rows, 24, object);
        put(object + ref.adjustment, 0, methods);
        put(methods, 8, base + 0x728600);
        base[0x5467a20] = 1;
        base[0x5c9d578] = base[0x5cac120] = base[0x5cac0c8] = 0;
    }

    Byte* table(unsigned slot, unsigned getter, Invoke callback) {
        Byte* m = base + 0x46ba990 + 256 * slot;
        put(m, 0x48, base + getter);
        put(m, 0x50, base + 0x693ef0);
        put(m, 0x80, base + 0x693f50);
        put(m, 0xc0, callback);
        return m;
    }
} f;

Byte leaf(Byte* node, Byte*) { return node[8]; }

template<bool audit>
[[gnu::noinline]] Byte evaluate(Byte* node, Byte* context) {
    auto tls = [] {
        if constexpr (audit) ++f.checks;
        return f.tls;
    };
    auto record = [] {
        if constexpr (audit) ++f.hits;
        capture(f.hit);
    };
    auto slow = [](Byte* child, Byte* ctx, Byte) {
        if constexpr (audit) ++f.slow;
        return leaf(child, ctx);
    };
    auto identify = [](const Byte*, Invoke fn) {
        return fn == evaluate<audit> && f.reuse ? Logic::all : Logic::other;
    };
    auto invalid = [](Byte*, Byte*) -> Byte { std::abort(); };
    return run_chain<Logic::all>(f.rules, f.base, node, context, tls, record, slow, invalid, identify);
}

struct Input {
    std::vector<Node> nodes{groups + visits};
    std::vector<Byte> expected;
    Byte* nested = f.table(0, Catalogue::any_type, evaluate<true>);

    explicit Input(unsigned count) {
        // Keep all three declaration counts fixed. Each nested AND has a
        // single typed leaf. Roots have one or two children, all reached.
        enum Kind { branch, plain, typed, unknown };
        std::vector<Kind> kinds(count, branch);
        kinds.insert(kinds.end(), empty - count, plain);
        kinds.insert(kinds.end(), visits - empty - fallback - count, typed);
        kinds.insert(kinds.end(), fallback, unknown);
        Byte* tables[]{nested, f.table(1, Catalogue::any_type, leaf),
                       f.table(2, 0x17c0b00, leaf), f.table(3, 0, leaf)};
        std::mt19937 rng(13);
        std::shuffle(kinds.begin(), kinds.end(), rng);
        size_t pos = 0, slot = groups - count;
        for (unsigned i = 0; i < groups - count; ++i) {
            auto& root = nodes[i];
            int32_t n = i < visits - groups ? 2 : 1;
            put(root.data, 0x28, root.list);
            put(root.data, 0x34, n);
            expected.push_back(rng() & 1u);
            for (int32_t j = 0; j < n; ++j) {
                auto& child = nodes[slot++];
                root.list[j] = child.data;
                auto kind = kinds[pos++];
                put(child.data, 0, tables[kind]);
                Byte* last = child.data;
                if (kind == branch) {
                    last = nodes[slot++].data;
                    put(last, 0, tables[typed]);
                    child.list[0] = last;
                    put(child.data, 0x28, child.list);
                    put(child.data, 0x34, int32_t{1});
                }
                last[8] = j + 1 < n || expected.back() ? 0x93 : 0;
            }
        }
        require(pos == kinds.size() && slot == groups - count + visits);
        for (bool reuse : {false, true}) {
            f.reuse = reuse;
            f.checks = f.hits = f.slow = 0;
            for (size_t i = 0; i < expected.size(); ++i)
                require(evaluate<true>(nodes[i].data, f.context) == expected[i]);
            require(f.slow == fallback && f.hits == (reuse ? count : 0) &&
                    f.checks + f.hits + f.slow == visits);
        }
        put(nested, 0xc0, evaluate<false>);
    }

    double time(bool reuse, unsigned passes) {
        using Clock = std::chrono::steady_clock;
        f.reuse = reuse;
        f.hit.store(Hit::armed);
        uint64_t digest = 0, reference = 0;
        for (unsigned r = 0; r < passes; ++r)
            for (auto bit : expected) reference = 31 * reference + bit;
        auto start = Clock::now();
        for (unsigned r = 0; r < passes; ++r)
            for (size_t i = 0; i < expected.size(); ++i)
                digest = 31 * digest + evaluate<false>(nodes[i].data, f.context);
        auto duration = Clock::now() - start;
        require(digest == reference && (f.hit.load() == Hit::seen) == (expected.size() < groups && reuse));
        return std::chrono::duration<double, std::nano>(duration).count() / passes / visits;
    }
};
} // namespace

int main() {
    std::puts("hits_per_10000,pair,first,full_ns_per_visit,reuse_ns_per_visit");
    for (unsigned count : {0u, mixed, empty}) {
        Input input(count);
        input.time(false, 32);
        input.time(true, 32);
        for (unsigned i = 0; i < 12; ++i) {
            const bool first = i % 2;
            const auto a = input.time(first, repeats);
            const auto b = input.time(!first, repeats);
            std::printf("%u,%u,%s,%.6f,%.6f\n", count, i + 1, first ? "reuse" : "full",
                        first ? b : a, first ? a : b);
        }
    }
}
