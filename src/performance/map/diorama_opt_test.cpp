#include "diorama_opt.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>
#include <limits>

static void test_naval_fog() {
    using namespace v3::map_opt;
    unsigned char rows[2 * 0x78]{}, fog[0x11c]{}, model[0xa1]{}, seen[]{0, 1};
    const unsigned char* table = rows;
    const unsigned char* data = seen;
    std::memcpy(fog + 8, &table, sizeof(table));
    fog[0x118] = 1;
    auto* row = rows + 0x78;
    std::memcpy(row, &data, sizeof(data));
    row[0x0c] = 2;
    const auto* side = model + 0x40;
    assert(naval_fog(nullptr, nullptr, side, 0) == NavalFog::visible);
    assert(naval_fog(fog, fog, side, 0) == NavalFog::hidden);
    model[2] = 1;
    assert(naval_fog(fog, fog, model + 0xa0, 1) == NavalFog::visible);
    assert(naval_fog(fog, nullptr, side, 0) == NavalFog::invalid);
    assert(naval_fog(nullptr, fog, side, 0) == NavalFog::invalid);
    unsigned char replacement[0x11c]{};
    assert(naval_fog(fog, replacement, side, 0) == NavalFog::invalid);
    assert(naval_fog(replacement, replacement, side, 0) == NavalFog::invalid);
    model[2] = 2;
    assert(naval_fog(fog, fog, side, 0) == NavalFog::invalid);
    model[2] = 0;
    row[0x0c] = 0;
    assert(naval_fog(fog, fog, side, 0) == NavalFog::invalid);
    row[0x0c] = 2;
    std::memset(row, 0, sizeof(data));
    assert(naval_fog(fog, fog, side, 0) == NavalFog::invalid);
    std::memset(fog + 0x118, 0xff, 4);
    assert(naval_fog(fog, fog, side, 0) == NavalFog::invalid);
}

int main() {
    using namespace v3::map_opt;
    test_naval_fog();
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

    // 10% hidden-side zoom hysteresis [cutoff, 1.1 * cutoff]:
    // map430 cutoff = 300 (sleep >= 330, wake < 300); naval cutoff = 600 (sleep > 660, wake <= 600).
    HysteresisState mh{};
    assert(!mh.update(true, 300.0f, 300.0f, false));
    assert(!mh.update(true, 329.9f, 300.0f, false));
    assert(mh.update(true, 330.0f, 300.0f, false));
    assert(mh.update(true, 315.0f, 300.0f, false));
    assert(mh.update(true, 300.0f, 300.0f, false));
    assert(!mh.update(true, 299.9f, 300.0f, false));  // Wakes immediately on frame 0 in visible range!
    assert(!mh.update(true, 329.9f, 300.0f, false));  // Stays awake in hysteresis band.
    assert(mh.update(true, 335.0f, 300.0f, false));
    assert(!mh.update(false, 335.0f, 300.0f, false));
    assert(!mh.dormant);
    assert(mh.update(true, 335.0f, 300.0f, false));
    assert(!mh.update(true, nan, 300.0f, false));
    assert(!mh.dormant);

    HysteresisState nh{};
    assert(!nh.update(true, 600.0f, 600.0f, true));
    assert(!nh.update(true, 660.0f, 600.0f, true));
    assert(nh.update(true, 660.1f, 600.0f, true));
    assert(nh.update(true, 600.1f, 600.0f, true));
    assert(!nh.update(true, 600.0f, 600.0f, true));  // Wakes immediately at <= 600.
    assert(!nh.update(true, 650.0f, 600.0f, true));
    assert(nh.update(true, 665.0f, 600.0f, true));
    nh.reset();
    assert(!nh.dormant);

    // NavalSideCache behavior
    NavalSideCache cache;
    unsigned char fog{}, new_fog{};
    cache.begin_frame(&fog);
    assert(!cache.is_synced(0x1000, 0x2000, 0, 10, 5));
    cache.mark_synced(0x1000, 0x2000, 0, 10, 5);
    cache.begin_frame(&fog);
    assert(cache.is_synced(0x1000, 0x2000, 0, 10, 5));
    cache.begin_frame(&new_fog);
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

    // A frame without fog breaks continuity even when all object addresses and ticks recur.
    cache.mark_synced(0x1060, 0x2000, 1, 11, 6);
    cache.begin_frame(nullptr);
    assert(!cache.fog() && !cache.is_synced(0x1000, 0x2000, 0, 11, 6));
    assert(!cache.is_synced(0x1060, 0x2000, 1, 11, 6));
    cache.mark_synced(0x1060, 0x2000, 1, 11, 6);
    cache.begin_frame(&new_fog);
    assert(cache.fog() == &new_fog && !cache.is_synced(0x1060, 0x2000, 1, 11, 6));

    // Saturation/eviction stays memory-safe and bounded
    for (uintptr_t i = 0; i < 200; ++i) {
        cache.mark_synced(0x10000 + i * 0x40, 0x30000 + i * 0x10, 0, 12, 7);
    }
    assert(cache.is_synced(0x10000 + 199 * 0x40, 0x30000 + 199 * 0x10, 0, 12, 7));

    cache.clear();
    assert(!cache.is_synced(0x10000 + 199 * 0x40, 0x30000 + 199 * 0x10, 0, 12, 7));

    std::puts("PASS diorama height dormancy and naval side sync cache");
}
