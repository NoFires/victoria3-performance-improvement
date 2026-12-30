#ifdef NDEBUG
#undef NDEBUG
#endif
#include "particle_pages.hpp"
#include <windows.h>
#include <barrier>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <thread>

static MEMORY_BASIC_INFORMATION query(const void* p) {
    MEMORY_BASIC_INFORMATION info{};
    assert(VirtualQuery(p, &info, sizeof(info)) == sizeof(info));
    return info;
}

template<size_t size>
static void exercise() {
    v3::particle::Pages<size> pool;
    constexpr size_t prefix = size == 0x4060 ? 0x58 : 0x40;
    alignas(16) unsigned char src[size]{};
    assert(!pool.copy(nullptr) && !pool.owns(src) && !pool.owns(nullptr));
    for (size_t i = 0; i < size; i += 4096) {
        if (i == 0 || (size == 0x8050 && i == 0x4000)) {
            std::memset(src + i, i ? 0xb4 : 0x65, 4096);
            continue;
        }
        const size_t last = size - i < 4096 ? size - 1 : i + 4095;
        for (auto pos : {i, last}) {
            src[pos] = 1;
            assert(!pool.copy(src));
            src[pos] = 0;
        }
    }
    auto* a = pool.copy(src);
    auto* b = pool.copy(src);
    assert(a && b && a != b && pool.owns(a) && pool.owns(b));
    assert(!pool.owns(a + 1) && !std::memcmp(a, src, size));
    assert(b - a == ((size + 127) & ~127u));
    for (size_t i = 0; i < size; i += 4096) {
        auto page = query(a + i);
        assert(page.Type == MEM_MAPPED);
        if (i == 0 || i == (size & ~4095u))
            assert(page.Protect == PAGE_WRITECOPY || page.Protect == PAGE_READWRITE);
        else
            assert(page.Protect == PAGE_READONLY);
    }
    for (size_t pos : {prefix, size_t(4095), size - 1, size - 0x4008}) {
        src[pos] ^= 1;
        assert(!pool.copy(src));
        src[pos] ^= 1;
    }
    std::memset(a, 0x78, prefix);
    assert(!std::memcmp(a + prefix, src + prefix, size - prefix));
    pool.release(a);
    assert(!pool.owns(a) && pool.owns(b) && !std::memcmp(b, src, size));
    src[prefix - 1] ^= 1;
    auto* c = pool.copy(src);
    assert(c == a && !std::memcmp(c, src, size));
    pool.release(c);
    src[prefix - 1] ^= 1;
    pool.release(b);
    assert(!pool.owns(b) && query(b).State == MEM_FREE);

    // Cross the group boundary and release each batch from a different thread.
    constexpr int workers = 4;
    unsigned char* batch[workers][17]{};
    std::barrier sync(workers);
    std::jthread threads[workers];
    for (int t = 0; t < workers; ++t) {
        threads[t] = std::jthread([&, t] {
            for (int round = 0; round < 32; ++round) {
                for (auto& p : batch[t]) {
                    p = pool.copy(src);
                    assert(p && pool.owns(p) && !std::memcmp(p, src, size));
                    assert(reinterpret_cast<uintptr_t>(p) % 128 == 0);
                    std::memset(p, t, prefix);
                }
                sync.arrive_and_wait();
                const int other = (t + 1) % workers;
                for (auto* p : batch[other]) {
                    assert(*p == other && pool.owns(p) && !std::memcmp(p + prefix, src + prefix, size - prefix));
                    pool.release(p);
                }
                sync.arrive_and_wait();
            }
        });
    }
    for (auto& thread : threads) thread.join();
    for (auto& group : batch)
        for (auto* p : group) assert(!pool.owns(p));
}

int main() {
    exercise<0x4060>();
    exercise<0x8050>();
    std::puts("particle_pages_test OK");
}
