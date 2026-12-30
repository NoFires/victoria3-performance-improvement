#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "pop_batch.hpp"
#include "population/offset_snapshot.hpp"

#include <bit>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <string_view>
#include <windows.h>
#include <wincrypt.h>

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

void allocation_test() {
    struct Resource final : std::pmr::memory_resource {
        bool fail = false;
        void* do_allocate(size_t n, size_t a) override {
            if (fail) throw std::bad_alloc();
            return std::pmr::new_delete_resource()->allocate(n, a);
        }
        void do_deallocate(void* p, size_t n, size_t a) override {
            std::pmr::new_delete_resource()->deallocate(p, n, a);
        }
        bool do_is_equal(const std::pmr::memory_resource& r) const noexcept override { return this == &r; }
    } resource;
    auto* old = std::pmr::set_default_resource(&resource);
    PopBatch batch(4);
    std::pmr::set_default_resource(old);
    Rows rows(8 * PopBatch::grain, {1, 2, 3, 4});
    resource.fail = true;
    try {
        batch.update(rows);
        check(false, "expected a scratch allocation failure");
    } catch (const std::bad_alloc&) {}
    resource.fail = false;
    check(batch.update(rows) == reference(rows), "failed batch leaked partial results");
}

void snapshot_test() {
    // Two groups share a high-generation state. The state with ID zero has no population.
    std::vector<uint32_t> data(20);
    std::memcpy(data.data(), "V3C2", 4);
    data[1] = 2; data[2] = 1; data[3] = 2;
    data.insert(data.end(), {112, UINT32_MAX, 1, 4, 112, 1, 2, 1, 0x1000000, 0,
                             3, 112, 7, 4, 1u << 16, 5, 0});
    const auto run = [&] {
        return snapshot_totals({reinterpret_cast<const uint8_t*>(data.data()), data.size() * 4});
    };
    check(run() == Output{{0, 0, 0, 0}, {0x1000000, 1ull << 32, (1ull << 32) + 3, 5}},
          "wrong offset totals");
    for (auto [pos, value] : {std::pair{20, 113u}, {20, 120u}, {31, 116u}, {34, 2u << 16}, {27, 2u}}) {
        auto original = data[pos];
        data[pos] = value;
        try {
            run();
            throw std::runtime_error("accepted invalid offset snapshot");
        } catch (const std::invalid_argument&) {}
        data[pos] = original;
    }
}

void self_test() {
    snapshot_test();
    allocation_test();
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
        // The input may move even when only one row changes in each block.
        Rows copy = rows;
        for (size_t i = 0; i < copy.size(); i += PopBatch::grain)
            copy[i].workforce ^= UINT32_MAX;
        rows.swap(copy);
        verify();
        check(!batch.recomputed_blocks() && batch.patched_rows() == 20 && !batch.parallel_dispatch(),
              "sparse edits dispatched whole blocks");
        verify();
        check(!batch.patched_rows() && !batch.recomputed_blocks(), "edits replayed on unchanged rows");
        // Reassign one row within each block, keeping the old and new keys live.
        for (size_t i = 0; i + 1032 < rows.size(); i += PopBatch::grain) {
            rows[i + 2].state = rows[i + 3].state;
            rows[i + 2].literate = UINT32_MAX;
        }
        verify();
        check(!batch.recomputed_blocks() && batch.patched_rows() == 20, "retained state keys remapped");
        batch.set_threads(threads == 1 ? 4 : 1);
        verify();
        check(!batch.recomputed_blocks() && !batch.patched_rows(), "pool resize invalidated snapshots");
        batch.set_threads(threads);
        for (size_t edits : {16, 17}) {
            for (size_t i = 0; i < edits; ++i)
                rows[PopBatch::grain - i * 239 - 1].literate ^= UINT32_MAX;
            verify();
            check(batch.patched_rows() == (edits == 16 ? edits : 0) &&
                  batch.recomputed_blocks() == (edits == 17), "sparse cutoff mismatch");
        }
        // The old block prefix must not be counted twice on a late key change.
        rows[2 * PopBatch::grain - 1].state = UINT32_MAX - 1;
        verify();
        check(batch.recomputed_blocks() == 1, "new key bypassed remapping");
        for (size_t dirty : {2 * threads - 1, 2 * threads}) {
            for (size_t i = 0; i < dirty; ++i)
                for (size_t j = 0; j < 256; ++j) rows[i * PopBatch::grain + j].dependents ^= 1;
            verify();
            check(batch.recomputed_blocks() == dirty && !batch.patched_rows() &&
                  batch.parallel_dispatch() == (threads > 1 && dirty >= 4),
                  "wrong dirty-block dispatch threshold");
        }
        // Sparse patches must also survive a global index rebuild in this update.
        ++rows.back().literate;
        rows.front().state = 1;
        verify();
        check(batch.recomputed_blocks() == 1 && batch.patched_rows() == 1, "migration dirtied unrelated blocks");
        ++rows.back().workforce;
        verify();
        check(!batch.recomputed_blocks() && batch.patched_rows() == 1 && !batch.parallel_dispatch(),
              "small growth change should patch one row");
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
    std::cout << "PASS allocation recovery, empty, sparse IDs and edits, 64-bit totals, uniform, unchanged, "
                 "migration, growth, skew, repeated updates, resize (1/2/4 threads)\n";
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
        check(bool(batch.recomputed_blocks() || batch.patched_rows()) == changed, "unexpected cache status");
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
    const bool last = rounds % 2;
    const auto& base = last ? b : a;
    Rows sparse = base;
    for (size_t i = 0; i < sparse.size(); i += PopBatch::grain) sparse[i].workforce ^= 1;
    const auto sparse_expected = reference(sparse);
    std::vector<double> few;
    for (size_t i = 0; i < rounds; ++i) {
        using namespace std::chrono;
        const auto start = steady_clock::now();
        const auto& got = parallel.update(i % 2 ? base : sparse);
        few.push_back(duration<double, std::micro>(steady_clock::now() - start).count());
        check(got == (i % 2 ? expected[last] : sparse_expected), "sparse benchmark mismatch");
        check(!parallel.recomputed_blocks() && !parallel.parallel_dispatch(), "sparse benchmark dispatched");
    }
    std::cout << "PASS median_us serial=" << s << " candidate=" << p
              << " unchanged=" << median(cached) << " sparse=" << median(few)
              << " patched_rows=" << parallel.patched_rows();
    if (p > 0) std::cout << " speedup=" << s / p;
    std::cout << '\n';
}

void read_snapshot(const char* path, std::string_view expected) {
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    check(file != INVALID_HANDLE_VALUE, "cannot open snapshot");
    LARGE_INTEGER size{};
    HANDLE mapping = GetFileSizeEx(file, &size) && size.QuadPart >= 80 && size.QuadPart <= UINT32_MAX
        ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
    CloseHandle(file);
    check(mapping, "cannot map snapshot");
    const auto data = static_cast<const BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    CloseHandle(mapping);
    check(data, "cannot read snapshot");
    struct View { const BYTE* p; ~View() { UnmapViewOfFile(p); } } view{data};
    BYTE digest[32];
    DWORD length = sizeof digest;
    check(CryptHashCertificate2(L"SHA256", 0, nullptr, data, size.LowPart, digest, &length)
          && length == sizeof digest, "cannot hash snapshot");
    char hex[65]{};
    for (size_t i = 0; i < length; ++i) std::snprintf(hex + i * 2, 3, "%02x", unsigned(digest[i]));
    check(expected == hex, "unexpected snapshot hash");
    for (const auto& t : snapshot_totals({data, size.LowPart}))
        std::cout << t.state << ' ' << t.workforce << ' ' << t.population << ' ' << t.literate << '\n';
}

int main(int argc, char** argv) try {
    if (argc == 1) self_test();
    else if (std::string_view(argv[1]) == "--snapshot") {
        check(argc == 4, "usage: pop_test --snapshot file.v3c sha256");
        read_snapshot(argv[2], argv[3]);
    }
    else {
        check(argc <= 4, "usage: pop_test [pops.bin [threads [rounds]]]");
        benchmark(read_rows(argv[1]), argc > 2 ? number(argv[2], 64) : 4,
                  argc > 3 ? number(argv[3], 100000) : 101);
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
