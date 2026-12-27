// This binary also runs standalone. Keep the existing assert-based tests active.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "ship_queue_batch_fast.hpp"
#include "ship_queue_pass.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string_view>
#include <vector>

namespace sb = v3::ship_queue_batch_fast;

namespace {

struct Model {
    int owner = 0;
    int other = 0;
    sb::Context ctx{};
    sb::Session session{1, 2, true};
    sb::Key input{&owner, &other, &owner, 3353, 100000};
    int native_calls = 0;
    int dirty = 0;
    std::int64_t result = -37123456789LL;
    bool fail = false;

    void query(std::uintptr_t ret = sb::kRetCapacity, bool tooltip = false, bool foreign = false) {
        auto* country = foreign ? &other : &owner;
        std::int64_t out = 123;
        auto orig = [&](std::int64_t* dest, void* who, void* explanation) {
            assert(dest == &out && who == country && !!explanation == tooltip);
            ++native_calls;
            if (fail) throw 7;
            *dest = result;
            return dest;
        };
        auto* actual = sb::scalar(ctx, ret, &out, country, tooltip ? &other : nullptr,
                                 orig, [&] { return session; }, [&](void*) { return input; });
        assert(actual == &out && out == result);
    }

    template <class F>
    void refresh(F fn, std::uintptr_t ret = sb::kRetRefresh) {
        sb::RefreshScope scope(ctx, &owner, ret, session);
        ++dirty;
        fn();
    }
};

void test_native_order_and_lifetime() {
    Model m;
    for (int i = 0; i < 666; ++i) {
        sb::CommandScope cmd(m.ctx, i % 2 ? 0x1097e92 : 0x1097ea3, m.session);
        ++m.result;
        m.refresh([&] {
            for (int building = 0; building < 40; ++building) {
                m.query();
                m.query(sb::kRetQueue);
                m.query();
                ++m.dirty;
            }
        });
    }
    assert(m.dirty == 666 * 41 && m.native_calls == 666);
    assert(m.ctx.hits == 666 * 119 && m.ctx.misses == 666 && !m.ctx.fallbacks);
    // No pending work if a command fails before reaching the refresh.
    { sb::CommandScope cmd(m.ctx, 0x1097e92, m.session); }
    ++m.result;
    m.query();
    assert(m.native_calls == 667 && m.ctx.fallbacks == 1);
}

void test_guards_and_invalidation() {
    Model m;
    m.refresh([&] { m.query(); m.query(); }); // no command
    { sb::CommandScope cmd(m.ctx, 0, m.session); m.refresh([&] { m.query(); m.query(); }); }
    assert(m.native_calls == 4);
    sb::CommandScope cmd(m.ctx, 0x1097e92, m.session);
    m.refresh([&] { m.query(); m.query(); }, 0xd4a217);
    assert(m.native_calls == 6);
    m.refresh([&] {
        m.query();
        m.query();
        assert(m.native_calls == 7);
        m.query(0);
        m.query(sb::kRetQueue, true);
        m.query(sb::kRetCapacity, false, true);
        assert(m.native_calls == 10);
        auto changed = [&] {
            ++m.result;
            int calls = m.native_calls;
            m.query();
            assert(m.native_calls == calls + 1);
        };
        m.input.count -= 1; changed();
        m.input.ids = &m.other; changed();
        m.input.multiplier = 9; changed();
        m.input.ships = &m.owner; changed();
        m.input.templates = nullptr; changed(); changed();
        m.input.templates = &m.other; changed();
        m.input.count = 0; changed(); changed();
        m.input.count = 7; changed();
        m.refresh([&] { changed(); changed(); }); // re-entrant refresh
        changed();
        m.session.allowed = false; changed(); changed();
        m.session.allowed = true;
        m.session.role = 1; changed(); changed();
        ++m.session.gen;
        m.session.role = 2; changed(); changed();
    });
}

void test_exception_propagates() {
    Model m;
    m.fail = true;
    try {
        sb::CommandScope cmd(m.ctx, 0x1097ea3, m.session);
        m.refresh([&] { m.query(); });
        assert(false);
    } catch (int e) {
        assert(e == 7);
    }
    m.fail = false;
    sb::CommandScope cmd(m.ctx, 0x1097ea3, m.session);
    m.refresh([&] { m.query(); m.query(); });
    assert(m.native_calls == 2 && m.ctx.hits == 1);
}

namespace queue_tests {
using namespace sb::pass;
static Scratch scratch;
struct Item { std::uint64_t pad; std::uint32_t id; };

void check(const std::vector<std::uint32_t>& ids, I64 budget, I64 charge,
           bool replace_queue = false, unsigned trial = 0) {
    assert(!ids.empty());
    std::vector<Item> items;
    items.reserve(ids.size());
    for (auto id : ids) items.push_back({0, id});
    std::vector<Entry> entries;
    entries.reserve(ids.size());
    for (auto& v : items) entries.push_back(reinterpret_cast<Entry>(&v));

    // Linear reference independent of Seen, first_linear and signed budget helpers.
    struct Step { I64 before; bool compute; Pair output; };
    std::vector<Step> expected;
    expected.reserve(ids.size());
    auto remaining = budget;
    for (auto it = ids.begin(); it != ids.end() && remaining > 0; ++it) {
        const bool first = std::find(ids.begin(), it, *it) == it;
        expected.push_back({remaining, first, first ? Pair{charge, remaining ^ *it} : Pair{}});
        if (first) {
            remaining = std::bit_cast<I64>(std::uint64_t(remaining) - std::uint64_t(charge));
        }
    }

    std::size_t row = 0;
    auto require = [&](bool ok, const char* reason) {
        if (ok) return;
        std::fprintf(stderr, "ship queue trial %u, row %zu of %zu: %s\n", trial, row, ids.size(), reason);
        std::exit(EXIT_FAILURE);
    };
    // Reallocation during prepare must invalidate both the address and the length.
    Entry original[64];
    std::fill_n(original, 64, entries.back());
    Range current = replace_queue ? Range{original, 64} : Range{entries.data(), int(entries.size())};
    bool prepared = false;
    const Pair* computed = nullptr;
    const bool ok = run(scratch, [&] { return current; },
        [&] {
            require(!prepared, "transaction restarted");
            prepared = true;
            current = {entries.data(), int(entries.size())};
            return budget;
        },
        [&](Entry item, I64 amount, Pair& output) {
            require(prepared && !computed && row < expected.size() && expected[row].compute,
                    "unexpected compute");
            require(item == entries[row] && amount == expected[row].before, "wrong item or budget");
            require(output == Pair{}, "stale output");
            computed = &output;
            output = {charge, amount ^ read<std::uint32_t>(item + 8)};
        }, [&](const Pair& p) {
            require(prepared && row < expected.size() && (computed != nullptr) == expected[row].compute,
                    "unexpected append");
            require(!computed || computed == &p, "copied computed pair");
            require(p == expected[row].output, "wrong output pair");
            computed = nullptr;
            ++row;
        });
    require(ok && !scratch.busy && prepared && !computed && row == expected.size(), "incomplete pass");
}

void collision_and_refresh() {
    // The first 64 keys all start at the final slot of Seen<4096>. Wrap the
    // probe chain around slot zero, then revisit those keys in reverse order.
    constexpr std::uint32_t low = 0x1055u;
    static_assert((low * 0x9e377900u >> 19) == 8191u);
    std::vector<std::uint32_t> ids;
    for (unsigned i = 0; i < 64; ++i) ids.push_back((i << 24) | low);
    for (int i = 63; i >= 0; --i) ids.push_back(ids[i]);
    check(ids, 65, 1);

    ids.resize(4097, 0x1234u);
    ids[4093] = 0x80001234u;
    ids[4094] = 0x1234u;
    ids[4095] = UINT32_MAX;
    ids[4096] = 0xffff1234u;
    check(ids, 67, 1, true); // Linear fallback stops just before the last entry.
    check(ids, 68, 1, true);
    ids.pop_back();
    check(ids, 68, 1, true); // The same prefix still fits the table.

    ship_dedup::Seen<1> seen;
    assert(seen.reset(1) && seen.first(UINT32_MAX));
    for (unsigned i = 1; i < UINT16_MAX; ++i) assert(seen.reset(0));
    assert(seen.reset(1) && seen.first(UINT32_MAX)); // No stale tag after rollover.
}

void stress() {
    std::mt19937 rng(0x604d);
    for (unsigned trial = 1; trial <= 50000; ++trial) {
        std::vector<std::uint32_t> ids(64 + rng() % 193);
        for (auto& id : ids) {
            switch (trial % 3) {
                case 0: id = rng(); break;
                case 1: id = rng() % 17; break;
                default: id = ((rng() % 97) << 24) | 0x1234u; break;
            }
        }
        const I64 budget = trial % 4 == 0 ? INT64_MAX : I64(rng() % 257);
        const I64 charge = I64(rng() % 7) - 1;
        check(ids, budget, charge, trial % 2 == 0, trial);
    }
    std::printf("ship queue differential: 50000 trials passed (seed 0x604d)\n");
}

void exercise() {
    assert(available(8, 9) == 0 && available(8, 8) == 0 && available(8, 1) == 7);
    assert(available(INT64_MIN, 1) == INT64_MAX && available(INT64_MAX, -1) == 0);
    assert(subtract(INT64_MIN, -1) == INT64_MIN + 1);
    for (int n : {1, 13, 64, 257, 4096}) {
        std::vector<std::uint32_t> generated;
        for (int i = 0; i < n; ++i) generated.push_back(std::uint32_t(i) * 0x9e3779b9u);
        check(generated, n + 1, 1);
        check(generated, 17, 2);
        for (auto& id : generated) id %= 31;
        check(generated, 5, 1);
        check(generated, INT64_MAX, 1);
    }
    const std::vector<std::uint32_t> mixed={0,0,1,UINT32_MAX,1,UINT32_MAX,0,0x40000001,3,0};
    for(I64 b : {I64(-1),I64(0),I64(1),I64(2),I64(3),INT64_MAX})
        for(I64 c : {I64(1),I64(2),I64(0),I64(-1),INT64_MIN}) check(mixed,b,c);
    std::vector<std::uint32_t> collisions;
    for (std::uint32_t i = 0; i < 256; ++i) collisions.push_back((i << 24) | 7);
    for (std::uint32_t i = 256; i > 0; --i) collisions.push_back(collisions[i - 1]);
    check(collisions, 257, 1);
    check(collisions, 128, 1);
    auto nop=[](Entry,I64,Pair&){};
    auto append=[](const Pair&){};
    unsigned char raw[12]{};
    Entry ptr=raw;
    auto one = [&]{ return Range{&ptr,1}; };
    int emitted=0;
    assert(run(scratch,one,[]{return 3;},[&](Entry,I64,Pair& p) {
        p.used=1;
        assert(!run(scratch,one,[](){assert(false);return 1;},nop,append));
        assert(scratch.busy && p.used==1 && p.allocated==0);
    },[&](const Pair& p) { assert(p.used==1 && p.allocated==0); ++emitted; }));
    assert(emitted==1 && !scratch.busy);
    try {
        run(scratch,one,[]{return 3;},[](Entry,I64,Pair& p) { p.used=1; throw 8; },
            [](const Pair&) { assert(false); });
        assert(false);
    } catch(int i) { assert(i==8); }
    assert(!scratch.busy);
    assert(!run(scratch,[&]{return Range{&ptr,4097};},[](){assert(false);return 0;},nop,append));
    assert(!run(scratch,[]{return Range{nullptr,1};},[](){assert(false);return 0;},nop,append));
    for (int n : {0, 2, 4097}) {
        std::vector<Entry> newer(n,ptr);
        Range current{&ptr,1};
        int nprep=0, ncalc=0, nemit=0;
        assert(run(scratch,[&]{return current;},[&]{
            ++nprep; current={newer.data(),n}; return 3;
        },[&](Entry,I64,Pair& p){ ++ncalc; p.used=1;},[&](Pair){ ++nemit; }));
        assert(nprep==1 && ncalc==(n>0) && nemit==n);
    }
    try {
        run(scratch,one,[&]() -> I64 {
            assert(!run(scratch,one,[](){assert(false);return 1;},nop,append));
            return 1;
        },nop,[](const Pair&){throw 7;});
        assert(false);
    } catch(int i) { assert(i==7); }
    assert(!scratch.busy);
    unsigned char q[0x60]{}, dest[0x100]{};
    auto put=[](unsigned char* p,auto n){std::memcpy(p,&n,sizeof n);};
    put(q+0x10,&ptr);
    put(q+0x18,80);
    put(q+0x1c,64);
    put(dest,dest+0x20);
    put(dest+8,13);
    put(dest+16,dest+0x18);
    assert(can_enter(q,dest,0,true,scratch));
    assert(!can_enter(q,dest,2,true,scratch));
    assert(!can_enter(q,dest,1u<<26,true,scratch));
    assert(!can_enter(q,dest,0,false,scratch));
    assert(!can_enter(nullptr,dest,0,true,scratch));
    put(dest+12,1);
    assert(!can_enter(q,dest,0,true,scratch));
    put(dest+12,0);
    q[0x54]=1;
    assert(!can_enter(q,dest,0,true,scratch));
    q[0x54]=0;
    put(q+0x1c,81);
    assert(!can_enter(q,dest,0,true,scratch));
}

} // namespace queue_tests

} // namespace

int main(int argc, char** argv) {
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--stress")) {
        std::fprintf(stderr, "usage: ship_queue_batch_fast_test [--stress]\n");
        return EXIT_FAILURE;
    }
    static_assert(sb::player_role(0) && sb::player_role(1) && sb::player_role(2));
    static_assert(!sb::player_role(3) && !sb::player_role(255));
    queue_tests::exercise();
    queue_tests::collision_and_refresh();
    if (argc == 2) queue_tests::stress();
    test_native_order_and_lifetime();
    test_guards_and_invalidation();
    test_exception_propagates();
    std::printf("ship_queue_batch_fast_test: ok\n");
    return 0;
}
