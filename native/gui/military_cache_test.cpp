#include "military_cache.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

int main() {
    v3::gui_cache::MilitaryQueryCache cache;
    int32_t out = -1;

    assert(!cache.lookup(0x1000, 7, 0, 100, 1, 2, out));
    cache.store(0x1000, 7, 0, 100, 1, 2, 0);
    assert(cache.lookup(0x1000, 7, 0, 100, 1, 2, out) && out == 0);

    // Every key field invalidates lookup
    assert(!cache.lookup(0x1010, 7, 0, 100, 1, 2, out));
    assert(!cache.lookup(0x1000, 8, 0, 100, 1, 2, out));
    assert(!cache.lookup(0x1000, 7, 1, 100, 1, 2, out));
    assert(!cache.lookup(0x1000, 7, 0, 101, 1, 2, out));
    assert(!cache.lookup(0x1000, 7, 0, 100, 2, 2, out));
    assert(!cache.lookup(0x1000, 7, 0, 100, 1, 3, out));

    // Overwrite and collision eviction remain correct
    for (uint32_t i = 0; i < 4096; ++i) {
        cache.store(0x20000 + i * 0x20, i, 2, 50, 3, 4, static_cast<int32_t>(i));
    }
    assert(cache.lookup(0x20000 + 4095 * 0x20, 4095, 2, 50, 3, 4, out) && out == 4095);

    cache.clear();
    assert(!cache.lookup(0x20000 + 4095 * 0x20, 4095, 2, 50, 3, 4, out));
    std::puts("PASS military GUI query cache lookup, invalidation, and eviction");
}
