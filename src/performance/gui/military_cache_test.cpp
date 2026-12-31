#include "military_cache.cpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

MH_STATUS WINAPI MH_CreateHook(void*, void*, void**) { return MH_ERROR_NOT_INITIALIZED; }
uint64_t v3::pace::command_epoch() noexcept { return 1; }

namespace {
alignas(8) unsigned char base[0x5c9d6dc], app[0x610], logic[0x118], formation[0x18];
int32_t calls{};

int32_t WINAPI query(const unsigned char*) {
    if (++calls == 2) base[0x54658c8] = 0;
    return calls;
}

int32_t WINAPI nested_query(const unsigned char* f) {
    logic[0x08] = 2;
    const auto result = v3::gui_cache::on_query<1>(f);
    logic[0x08] = 1;
    return result;
}

void test_access_loss() {
    using namespace v3::gui_cache;
    image = base;
    for (auto& fn : orig_query) fn = query;
    const auto* a = app;
    const auto* l = logic;
    std::memcpy(base + 0x5c70d70, &a, sizeof(a));
    std::memcpy(app + 0x608, &l, sizeof(l));
    app[0x588] = 4;
    app[0x58c] = 6;
    base[0x5c9d6db] = base[0x54658c8] = 1;

    assert(on_query<0>(formation) == 1 && on_query<0>(formation) == 1);
    assert(on_query<1>(formation) == 2); // Access is withdrawn inside this callback.
    base[0x54658c8] = 1;
    assert(on_query<1>(formation) == 3);
    assert(on_query<0>(formation) == 4 && on_query<0>(formation) == 4);

    // A nested query sees CDate 2 while the outer query returns in CDate 1.
    logic[0x08] = 1;
    orig_query[0] = nested_query;
    assert(on_query<0>(formation) == 5);
    // Switching back to 2 before the next lookup cannot revive the nested result.
    logic[0x08] = 2;
    assert(on_query<1>(formation) == 6);
    logic[0x08] = 1;
    assert(on_query<0>(formation) == 7);
    orig_query[0] = query;
    assert(on_query<0>(formation) == 8 && on_query<0>(formation) == 8);
    v3::session_reset::g_session_gen.fetch_add(1);
    assert(on_query<0>(formation) == 9);
    orig_query[1] = [](const unsigned char*) -> int32_t {
        logic[0x08] = 2;
        return ++calls;
    };
    assert(on_query<1>(formation) == 10);
    logic[0x08] = 1;
    assert(on_query<0>(formation) == 11);

    // Extended bindings (Modes 4, 5, 6) are isolated from one another and invalidate on logic+0x08.
    static int32_t ext_calls = 0;
    orig_query[4] = [](const unsigned char*) -> int32_t { return 400 + ++ext_calls; };
    orig_query[5] = [](const unsigned char*) -> int32_t { return 500 + ++ext_calls; };
    orig_query[6] = [](const unsigned char*) -> int32_t { return 600 + ++ext_calls; };
    const int32_t m4 = on_query<4>(formation);
    const int32_t m5 = on_query<5>(formation);
    const int32_t m6 = on_query<6>(formation);
    assert(m4 == 401 && m5 == 502 && m6 == 603);
    assert(on_query<4>(formation) == 401 && on_query<5>(formation) == 502 && on_query<6>(formation) == 603);
    logic[0x08] = 3;
    assert(on_query<5>(formation) == 504 && on_query<6>(formation) == 605);
    assert(on_query<4>(formation) == 406);
}
} // namespace

int main() {
    test_access_loss();
    v3::gui_cache::MilitaryQueryCache cache;
    static_assert(sizeof(cache) <= 24 * cache.kSize + 24);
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
    assert(!cache.lookup(0x1000, 7, 0, 100, 1, 2, out));
    for (uint32_t i = 0; i < 1000; ++i) {
        cache.store(0x1000, 7, 0, 100, i, 2, 111);
        assert(cache.lookup(0x1000, 7, 0, 100, i, 2, out) && out == 111);
        assert(!cache.lookup(0x1000, 7, 0, 100, i + 1, 2, out));
        assert(!cache.lookup(0x1000, 7, 0, 100, i, 2, out));
    }

    // Overwrite and collision eviction remain correct
    for (uint32_t i = 0; i < 4096; ++i) {
        cache.store(0x20000 + i * 0x20, i, 2, 50, 3, 4, static_cast<int32_t>(i));
    }
    assert(cache.lookup(0x20000 + 4095 * 0x20, 4095, 2, 50, 3, 4, out) && out == 4095);

    cache.clear();
    assert(!cache.lookup(0x20000 + 4095 * 0x20, 4095, 2, 50, 3, 4, out));
    std::puts("PASS military GUI query cache lookup, invalidation, and eviction");
}
