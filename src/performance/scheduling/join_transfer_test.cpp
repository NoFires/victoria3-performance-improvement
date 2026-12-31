#include "join_transfer.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>

int main() {
    using namespace v3::join_transfer;

    // 1. Default-on env parser (only exact "0" disables).
    assert(parse_enabled_default_on(nullptr));
    assert(parse_enabled_default_on(""));
    assert(parse_enabled_default_on("1"));
    assert(parse_enabled_default_on("00"));
    assert(parse_enabled_default_on("true"));
    assert(!parse_enabled_default_on("0"));

    // 2. Public-network poll interval (0.016s = 62.5 Hz .. 1/12s = 12 Hz).
    assert(!due(-1.0));
    assert(!due(0.008));
    assert(!due(0.0159));
    assert(due(0.016));
    assert(due(1.0 / 12.0));
    assert(!due(0.1));

    // 3. Transfer preset tuning (chunk cap 491,520 B on host; sim 2->3 on client).
    Config cfg{1024000, 3, 0, 1};
    assert(tune(cfg, 2, 2) && cfg.chunk == 0x78000 && cfg.simultaneous == 3);
    assert(!tune(cfg, 2, 2));
    cfg = {16000, 2, 0, 1};
    assert(tune(cfg, 2, 1) && cfg.chunk == 16000 && cfg.simultaneous == 3);
    assert(!tune(cfg, 2, 1));
    cfg = {128000, 5, 0, 1};
    assert(!tune(cfg, 2, 1) && cfg.simultaneous == 5);
    cfg = {128000, 2, 1, 1};
    assert(!tune(cfg, 2, 1));
    cfg = {128000, 2, 0, 1};
    assert(!tune(cfg, 4, 1));

    // 4. Nested transfer depth tracker.
    unsigned depth = 0u;
    track_create(depth, false, false);
    assert(depth == 0u);
    track_create(depth, true, false);
    assert(depth == 1u);
    track_create(depth, false, false);
    assert(depth == 2u);
    track_create(depth, false, true);
    assert(depth == 1u);
    track_create(depth, true, true);
    assert(depth == 0u);

    std::puts("PASS join_transfer default-on env, 16ms poll due, chunk/sim tune, track_create");
    return 0;
}
