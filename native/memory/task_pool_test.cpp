#ifdef NDEBUG
#undef NDEBUG
#endif
#include "task_pool.hpp"

#include <barrier>
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

static v3::TaskPool pool;
static constexpr uintptr_t base = 0x140000000;
static uintptr_t shared[] = {base + 0x4b30790, 0, 0, 0, 0x280000};
static uintptr_t worker[] = {base + 0x4b30790, 0, 0, 0, 0x140000};

int main() {
    uintptr_t other[] = {0, 0, 0, 0, 0x280000};
    int foreign = 0;
    assert(!pool.try_alloc(shared, 64, 64) && !pool.try_free(shared, &foreign));
    assert(!pool.init(0) && pool.init(base) && !pool.init(base));
    assert(!pool.try_alloc(nullptr, 64, 64));
    assert(!pool.try_alloc(other, 64, 64));
    other[0] = shared[0];
    other[4] = 0x1000;
    assert(!pool.try_alloc(other, 64, 64));
    assert(!pool.try_alloc(shared, 32, 64) && !pool.try_alloc(shared, 128, 16));
    assert(!pool.try_free(shared, nullptr) && !pool.try_free(shared, &foreign));
    assert(pool.committed_bytes() == 0);
    for (size_t size : {64, 128}) {
        auto* p = static_cast<unsigned char*>(pool.try_alloc(shared, size, 64));
        assert(p && !(uintptr_t(p) % 64));
        assert(*reinterpret_cast<uint64_t*>(p - 16) == size + 64);
        assert(*reinterpret_cast<uint16_t*>(p - 8) == 64);
        assert(*reinterpret_cast<uint16_t*>(p - 6) == 64);
        assert(pool.try_free(worker, p) && pool.try_free(shared, p + 1));
        auto* q = pool.try_alloc(shared, size, 64);
        assert(q && p != q);
        assert(pool.try_free(shared, q) && pool.try_free(shared, p));
        assert(pool.try_free(shared, p));
        assert(pool.try_alloc(worker, size, 64) == p);
        assert(pool.try_free(worker, p));
    }
    const auto first = pool.committed_bytes();
    std::vector<void*> items;
    for (size_t i = 0; i < 2048; ++i) {
        auto* p = static_cast<uint64_t*>(pool.try_alloc(shared, i % 2 ? 64 : 128, 64));
        assert(p);
        p[0] = i;
        items.push_back(p);
    }
    std::vector<std::jthread> consumers;
    for (size_t lane = 0; lane < 4; ++lane) {
        consumers.emplace_back([&, lane] {
            for (size_t i = lane; i < items.size(); i += 4) {
                assert(*static_cast<uint64_t*>(items[i]) == i);
                assert(pool.try_free(shared, items[i]));
            }
        });
    }
    consumers.clear();
    const auto peak = pool.committed_bytes();
    assert(peak > first);
    for (size_t i = 0; i < items.size(); ++i) {
        items[i] = pool.try_alloc(worker, i % 2 ? 64 : 128, 64);
        assert(items[i]);
    }
    assert(pool.committed_bytes() == peak);
    for (auto* p : items) assert(pool.try_free(worker, p));

    // Writers and final releasers live on different threads. Each round reuses
    // slots from the previous one, including partially filled local batches.
    constexpr size_t lanes = 8, width = 127, rounds = 120;
    std::barrier sync(lanes);
    for (size_t lane = 0; lane < lanes; ++lane) {
        consumers.emplace_back([&, lane] {
            for (size_t pass = 0; pass < rounds; ++pass) {
                for (size_t j = 0; j < width; ++j) {
                    size_t i = lane * width + j;
                    auto* p = static_cast<uint64_t*>(pool.try_alloc(worker, i % 2 ? 64 : 128, 64));
                    assert(p);
                    p[i % 2 ? 7 : 15] = pass * items.size() + i;
                    items[i] = p;
                }
                sync.arrive_and_wait();
                for (size_t j = 0; j < width; ++j) {
                    size_t i = ((lane + 1) % lanes) * width + j;
                    auto* p = static_cast<uint64_t*>(items[i]);
                    assert(p[i % 2 ? 7 : 15] == pass * items.size() + i);
                    assert(pool.try_free(worker, p));
                }
                sync.arrive_and_wait();
            }
        });
    }
    consumers.clear();
    items.clear();
    while (auto* p = pool.try_alloc(shared, 128, 64)) {
        items.push_back(p);
        assert(items.size() <= 65536);
    }
    assert(items.size() >= 4096 && !pool.try_alloc(shared, 128, 64));
    for (auto* p : items) assert(pool.try_free(shared, p));
    auto* last = pool.try_alloc(shared, 128, 64);
    assert(last && pool.try_free(shared, last));
    std::printf("PASS task pool: owners, headers, cross-thread reuse, fallback, first=%zu peak=%zu slots128=%zu\n",
                first, peak, items.size());
}
