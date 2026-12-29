#include "../src/frozen_memo.hpp"
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

using v3mac::FrozenMemo;
using v3mac::Freeze;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

// The "game state" is the generation number: it changes only between periods.
std::atomic<std::uint64_t> generation{0};
std::uint64_t truth(std::uint64_t a, std::uint64_t b, std::uint64_t g) { return a * 31 + b * 7 + g * 1000003; }

void test_freeze() {
    Freeze f;
    CHECK(f.period() == 0);
    f.enter();
    const auto first = f.period();
    CHECK(first != 0);
    f.enter();
    CHECK(f.period() == 0);
    f.leave();
    CHECK(f.period() == 0);  // the survivor of an overlap stays disabled
    f.enter();
    f.leave();
    CHECK(f.period() == 0);
    f.leave();
    CHECK(f.period() == 0);
    f.enter();
    CHECK(f.period() == first + 1);
    f.leave();
}

int main() {
    test_freeze();
    constexpr int kWorkers = 6, kPeriods = 3000;
    static Freeze freeze;
    static FrozenMemo<6> memo;  // tiny: constant collisions and slot reuse
    std::atomic<std::uint64_t> hits{0}, wrong{0}, total{0};
    std::atomic<bool> stop{false};
    std::barrier gate(kWorkers + 1);
    std::vector<std::thread> threads;
    for (int t = 0; t < kWorkers; ++t)
        threads.emplace_back([&, t] {
            std::minstd_rand random(t + 1);
            for (int p = 0; p < kPeriods; ++p) {
                gate.arrive_and_wait();
                const auto period = freeze.period();
                const auto g = generation.load();
                for (int i = 0; i < 400; ++i) {
                    const std::uint64_t a = random() % 12, b = random() % 5;
                    bool hit;
                    const auto value = memo.get(period, a, b, hit, [&] { return truth(a, b, g); });
                    hits += hit;
                    wrong += value != truth(a, b, g);
                    ++total;
                }
                gate.arrive_and_wait();
            }
        });
    // A thread outside the pool that may stall in the middle of a store while periods change. Its
    // own answers may be one period old; it must never corrupt what the workers see.
    std::thread straggler([&] {
        std::minstd_rand random(99);
        while (!stop) {
            const auto g = generation.load();
            const auto period = freeze.period();
            if (!period || g != generation.load()) continue;
            const std::uint64_t a = random() % 12, b = random() % 5;
            bool hit;
            memo.get(period, a, b, hit, [&] { if (random() % 8 == 0) std::this_thread::yield(); return truth(a, b, g); });
        }
    });
    for (int p = 0; p < kPeriods; ++p) {
        generation.fetch_add(1);
        freeze.enter();
        gate.arrive_and_wait();
        gate.arrive_and_wait();
        freeze.leave();
    }
    stop = true;
    for (auto& t : threads) t.join();
    straggler.join();
    CHECK(wrong == 0);
    CHECK(hits > total / 4);
    std::printf("frozen_memo_test: %llu lookups, %llu hits, 0 wrong\n", total.load(), hits.load());
}
