// Tests profession_cap.hpp: cached values must equal a direct evaluation of the native function
// (1005f6ea4) across define changes, uncovered arguments and concurrent use.
#include "../src/profession_cap.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <thread>
#include <vector>

using namespace v3mac::profession_cap;

namespace {

// ceil(log(people) / log(base)) in fixed point, at least the minimum. logx is approximated here:
// the cache does not depend on how the native value comes about.
std::int32_t native(std::int64_t people, Defines d) {
    const auto lg = [](std::int64_t x) { return x < 1 ? 0 : std::llround(std::log(static_cast<double>(x)) * 1e5); };
    const std::int64_t a = lg(people), b = lg(d.log_base);
    std::int64_t q = 0xffffffff;  // log(base) == 0 takes a path of its own
    if (b) q = a * 100000 / b;
    std::int64_t whole = q / 100000;
    if (!b || q % 100000) whole += q > 0;
    return std::max(d.minimum, static_cast<std::int32_t>(whole));
}

// The flow of the replacement.
std::int32_t cached(Cache& cache, std::int64_t people, Defines d, long& hits) {
    const bool covered = cache.covers(people, d);
    std::int32_t value;
    if (covered && cache.find(people, value)) {
        ++hits;
        return value;
    }
    value = native(people, d);
    if (covered) cache.store(people, value);
    return value;
}

} // namespace

int main() {
    long checks = 0, failures = 0, hits = 0;
    const auto check = [&](bool ok) {
        ++checks;
        failures += !ok;
    };
    auto cache = std::make_unique<Cache>();

    const Defines game{10, 3};
    check(cache->covers(0, game) && cache->covers(UINT32_MAX, game));
    check(!cache->covers(-1, game) && !cache->covers(std::int64_t{UINT32_MAX} + 1, game) && !cache->covers(INT64_MIN, game));
    check(!cache->covers(1, {10, 4}) && !cache->covers(1, {11, 3}) && cache->covers(1, game));  // the first defines stay
    std::int32_t value = 0;
    check(!cache->find(0, value) && !cache->find(7, value));
    cache->store(7, INT32_MAX);
    check(cache->find(7, value) && value == INT32_MAX && !cache->find(8, value));
    cache->store(8, -5);
    check(!cache->find(8, value));
    cache = std::make_unique<Cache>();

    const std::vector<Defines> defines{game, {10, 0}, {2, 3}, {1, 3}, {0, 0}, {32767, 65535}, {-4, 3}, {10, -2}, {40000, 3}};
    for (const auto& d : defines)
        for (int pass = 0; pass < 2; ++pass)
            for (std::int64_t people = -3; people <= 4100; ++people) check(cached(*cache, people, d, hits) == native(people, d));
    check(hits > 0);

    std::mt19937_64 random(2);
    for (int i = 0; i < 300000; ++i) {
        const auto d = defines[random() % (i % 1000 < 900 ? 1 : defines.size())];  // mostly stable
        const auto people = random() % 50 ? static_cast<std::int64_t>(random() % 300000) : static_cast<std::int64_t>(random());
        check(cached(*cache, people, d, hits) == native(people, d));
    }

    // Colliding keys from several threads: a value must never be paired with another key.
    std::vector<std::thread> threads;
    std::atomic<long> wrong{0};
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&, t] {
            std::mt19937 local_random(t);
            long local = 0;
            for (int i = 0; i < 200000; ++i) {
                const std::int64_t people = local_random() % 200000;
                wrong += cached(*cache, people, game, local) != native(people, game);
            }
        });
    for (auto& t : threads) t.join();
    checks += 8 * 200000;
    failures += wrong;

    std::printf("profession_cap_test: %ld checks, %ld failures\n", checks, failures);
    return failures != 0;
}
