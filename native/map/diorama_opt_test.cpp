#include "diorama_opt.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <limits>

int main() {
    using namespace v3::map_opt;
    const float nan = std::numeric_limits<float>::quiet_NaN();

    // Strict > (naval fleet diorama cutoff)
    assert(!is_height_dormant(false, 900.0f, 600.0f, true));
    assert(!is_height_dormant(true, nan, 600.0f, true));
    assert(!is_height_dormant(true, 900.0f, 0.0f, true));
    assert(!is_height_dormant(true, 900.0f, -10.0f, true));
    assert(!is_height_dormant(true, 599.9f, 600.0f, true));
    assert(!is_height_dormant(true, 600.0f, 600.0f, true));
    assert(is_height_dormant(true, 600.1f, 600.0f, true));

    // Non-strict >= (map430 cutoff)
    assert(!is_height_dormant(true, 599.9f, 600.0f, false));
    assert(is_height_dormant(true, 600.0f, 600.0f, false));
    assert(is_height_dormant(true, 800.0f, 600.0f, false));
    assert(!is_height_dormant(false, 800.0f, 600.0f, false));

    // NavalSideCache behavior
    NavalSideCache cache;
    assert(!cache.is_synced(0x1000, 0x2000, 0, 10, 5));
    cache.mark_synced(0x1000, 0x2000, 0, 10, 5);
    assert(cache.is_synced(0x1000, 0x2000, 0, 10, 5));
    assert(!cache.is_synced(0x1000, 0x2000, 1, 10, 5));
    assert(!cache.is_synced(0x1000, 0x2001, 0, 10, 5));
    assert(!cache.is_synced(0x1000, 0x2000, 0, 11, 5));
    assert(!cache.is_synced(0x1000, 0x2000, 0, 10, 6));
    assert(!cache.is_synced(0x1010, 0x2000, 0, 10, 5));

    // Updating same side overwrites previous epoch
    cache.mark_synced(0x1000, 0x2000, 0, 11, 6);
    assert(!cache.is_synced(0x1000, 0x2000, 0, 10, 5));
    assert(cache.is_synced(0x1000, 0x2000, 0, 11, 6));

    // Saturation/eviction stays memory-safe and bounded
    for (uintptr_t i = 0; i < 200; ++i) {
        cache.mark_synced(0x10000 + i * 0x40, 0x30000 + i * 0x10, 0, 12, 7);
    }
    assert(cache.is_synced(0x10000 + 199 * 0x40, 0x30000 + 199 * 0x10, 0, 12, 7));

    cache.clear();
    assert(!cache.is_synced(0x10000 + 199 * 0x40, 0x30000 + 199 * 0x10, 0, 12, 7));

    std::puts("PASS diorama height dormancy and naval side sync cache");
}
