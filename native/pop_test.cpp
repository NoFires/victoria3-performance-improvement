#include "pop_batch.hpp"

#include <bit>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string_view>

using namespace v3;
using Rows = std::vector<Pop>;
using Output = std::vector<Totals>;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Independent correctness oracle, never used for timing.
Output reference(const Rows& rows) {
    std::map<uint32_t, Totals> states;
    for (const auto& p : rows) {
        auto& s = states[p.state];
        s.state = p.state;
        s.workforce += p.workforce;
        s.population += p.workforce;
        s.population += p.dependents;
        s.literate += p.literate;
    }
    Output result;
    for (const auto& entry : states) result.push_back(entry.second);
    return result;
}

void self_test() {
    for (size_t threads : {1, 2, 4}) {
        PopBatch batch(threads);
        Rows rows;
        auto verify = [&] { check(batch.update(rows) == reference(rows), "totals mismatch"); };
        verify();
        rows = {{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX}, {0, 0, 0, 0}};
        verify();
        for (uint32_t i = 0; i < 80000; ++i)
            rows.push_back({i % 1031, 100 + i, i * 2, i / 2});
        verify();
        check(batch.parallel_dispatch() == (threads > 1), "wrong dispatch policy");
        verify();
        check(!batch.recomputed_blocks(), "identical input recomputed");
        for (size_t dirty : {2 * threads - 1, 2 * threads}) {
            for (size_t i = 0; i < dirty; ++i) rows[i * PopBatch::grain].dependents ^= 1;
            verify();
            check(batch.recomputed_blocks() == dirty &&
                  batch.parallel_dispatch() == (threads > 1 && dirty == 2 * threads),
                  "wrong dirty-block dispatch threshold");
        }
        rows.front().state = 1;
        verify();
        check(batch.recomputed_blocks() == 1, "migration dirtied unrelated blocks");
        ++rows.back().workforce;
        verify();
        check(batch.recomputed_blocks() == 1 && !batch.parallel_dispatch(),
              "small growth change should use one serial block");
        for (size_t i = 1; i < rows.size(); ++i) rows[i].state = i % 100 ? 0 : UINT32_MAX;
        verify();
        for (int i = 0; i < 8; ++i) {
            for (auto& p : rows) p.dependents ^= 1;
            verify();
        }
        rows.resize(4096);
        verify();
        rows.clear();
        verify();
    }
    std::cout << "PASS empty, sparse IDs, 64-bit totals, uniform, unchanged, migration, "
                 "growth, skew, repeated updates, shrink (1/2/4 threads)\n";
}

Rows read_rows(const char* path) {
    static_assert(std::endian::native == std::endian::little);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    check(bool(file), "cannot open input file");
    const std::streamoff bytes = file.tellg();
    check(bytes > 0 && bytes % sizeof(Pop) == 0, "expected nonempty 16-byte records");
    Rows rows(bytes / sizeof(Pop));
    file.seekg(0);
    check(bool(file.read(reinterpret_cast<char*>(rows.data()), bytes)), "short read");
    return rows;
}

size_t number(std::string_view arg, size_t maximum) {
    size_t value = 0;
    const auto end = arg.data() + arg.size();
    auto [p, ec] = std::from_chars(arg.data(), end, value);
    check(ec == std::errc{} && p == end && value && value <= maximum, "invalid count");
    return value;
}

void benchmark(const Rows& a, size_t threads, size_t rounds) {
    Rows b = a;
    for (auto& p : b) p.dependents ^= 1;
    const Output expected[] = {reference(a), reference(b)};
    Totals total{};
    for (const auto& s : expected[0]) {
        total.population += s.population;
        total.workforce += s.workforce;
        total.literate += s.literate;
    }
    std::cout << "rows=" << a.size() << " states=" << expected[0].size()
              << " population=" << total.population << " workforce=" << total.workforce
              << " literate=" << total.literate << " threads=" << threads
              << " rounds=" << rounds << '\n';

    // Same algorithm and allocation reuse. Only worker count differs between runs.
    PopBatch serial(1), parallel(threads);
    for (auto* batch : {&serial, &parallel}) {
        check(batch->update(b) == expected[1], "warmup mismatch");
        check(batch->update(a) == expected[0], "warmup mismatch");
    }
    std::cout << "changed_blocks=" << parallel.recomputed_blocks()
              << " parallel_dispatch=" << parallel.parallel_dispatch() << '\n';
    auto measure = [&](PopBatch& batch, bool toggle, bool changed) {
        using namespace std::chrono;
        const auto start = steady_clock::now();
        const auto& got = batch.update(toggle ? b : a);
        const auto elapsed = duration<double, std::micro>(steady_clock::now() - start);
        check(got == expected[toggle], "benchmark mismatch");
        check((batch.recomputed_blocks() != 0) == changed, "unexpected cache status");
        return elapsed.count();
    };
    std::vector<double> one, many, cached;
    for (size_t i = 1; i <= rounds; ++i) {
        const bool odd = i % 2;
        if (odd) one.push_back(measure(serial, odd, true));
        many.push_back(measure(parallel, odd, true));
        if (!odd) one.push_back(measure(serial, odd, true));
        cached.push_back(measure(parallel, odd, false));
    }
    auto median = [](auto& samples) {
        std::sort(samples.begin(), samples.end());
        return (samples[(samples.size()-1)/2] + samples[samples.size()/2]) / 2;
    };
    const double s = median(one), p = median(many);
    std::cout << "PASS median_us serial=" << s << " candidate=" << p
              << " unchanged=" << median(cached);
    if (p > 0) std::cout << " speedup=" << s / p;
    std::cout << '\n';
}

int main(int argc, char** argv) try {
    if (argc == 1) self_test();
    else {
        check(argc <= 4, "usage: pop_test [pops.bin [threads [rounds]]]");
        benchmark(read_rows(argv[1]), argc > 2 ? number(argv[2], 64) : 4,
                  argc > 3 ? number(argv[3], 100000) : 101);
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
