// Tests unit_number.hpp against the native search (100655878): sort, unique, then the first
// sorted value above its index + 1.
#include "../src/unit_number.hpp"
#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>

using v3mac::unit_number::Search;

namespace {
long allocations = 0;
}
void* operator new(std::size_t n) {
    ++allocations;
    return std::malloc(n);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

std::int32_t native(std::vector<std::int32_t> used) {
    std::stable_sort(used.begin(), used.end());
    used.erase(std::unique(used.begin(), used.end()), used.end());
    for (std::size_t i = 0; i < used.size(); ++i)
        if (used[i] > static_cast<std::int32_t>(i + 1)) return static_cast<std::int32_t>(i + 1);
    return static_cast<std::int32_t>(used.size() + 1);
}

long checks = 0, failures = 0;

// spare: the country list is longer than the numbers added, as when it holds the new unit.
void compare(const std::vector<std::int32_t>& used, std::size_t spare = 0) {
    const auto expected = native(used);
    const bool heapless = used.size() + spare <= 8190 && std::all_of(used.begin(), used.end(), [](auto v) { return v >= 0; });
    const long before = allocations;
    Search search(used.size() + spare);
    for (auto v : used) search.add(v);
    const auto ours = search.result();
    const bool allocated = allocations != before;
    ++checks;
    if (ours != expected || (heapless && allocated))
        if (++failures <= 20)
            std::fprintf(stderr, "FAIL size=%zu native=%d ours=%d allocated=%d\n", used.size(), expected, ours, allocated);
}

} // namespace

int main() {
    compare({});
    compare({}, 1);
    for (auto v : {INT32_MIN, -1, 0, 1, 2, 3, INT32_MAX}) {
        compare({v});
        compare({v, v});
        compare({1, v});
    }
    compare({-5, 0, 1, 2, 4});
    compare({0, 0, 0, 2});
    compare({-1, -2, -3, 1, 2, 3});
    compare({INT32_MIN, INT32_MIN, 0, INT32_MAX, 1});

    std::mt19937 random(3);
    const auto below = [&](std::uint32_t n) { return static_cast<std::int32_t>(random() % n); };
    for (int i = 0; i < 100000; ++i) {
        std::vector<std::int32_t> used(static_cast<std::size_t>(below(40)));
        const int low = i % 2 ? -6 : 0;
        for (auto& v : used) v = below(50) ? low + below(static_cast<std::uint32_t>(used.size() + 8)) : static_cast<std::int32_t>(random());
        compare(used, static_cast<std::size_t>(below(3)));
    }
    // Dense numbering with a few holes, around the inline bitmap limit and far beyond it.
    for (int size : {63, 64, 65, 127, 128, 1000, 8188, 8189, 8190, 8191, 8192, 8193, 20000}) {
        std::vector<std::int32_t> full(static_cast<std::size_t>(size));
        for (int i = 0; i < size; ++i) full[static_cast<std::size_t>(i)] = i + 1;
        std::shuffle(full.begin(), full.end(), random);
        compare(full);
        compare(full, 1);
        for (int round = 0; round < 40; ++round) {
            auto used = full;
            for (int holes = 1 + below(3); holes > 0; --holes)
                used[static_cast<std::size_t>(below(static_cast<std::uint32_t>(size)))] =
                    round % 4 == 0 ? 0 : round % 4 == 1 ? -below(3) : round % 4 == 2 ? size + below(5) : 1 + below(static_cast<std::uint32_t>(size));
            compare(used, static_cast<std::size_t>(below(2)));
        }
    }
    std::printf("unit_number_test: %ld checks, %ld failures\n", checks, failures);
    return failures != 0;
}
