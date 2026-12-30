#include "auto_place.hpp"
#include <array>
#include <atomic>
#include <barrier>
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

namespace {
using namespace v3::auto_place;

// 0xdcf4b8..0xdcf4fc checks and sets a single AlreadyInAutoPlace flag.
// Make overlap deterministic without introducing a data race in the test.
void test_whole_state_conflict() {
    std::atomic_flag entered{};
    std::barrier both(2);
    auto attempt = [&] {
        const bool conflict = entered.test_and_set();
        both.arrive_and_wait();
        if (!conflict) entered.clear();
        return conflict;
    };
    bool worker{};
    std::thread other([&] { worker = attempt(); });
    const bool caller = attempt();
    other.join();
    assert(worker != caller && !entered.test());
}

void test_lookup() {
    // Full generation bits matter. Both keys start in bucket 6 for mask 7.
    constexpr auto a = 0x0000000200000001ULL;
    constexpr auto b = 0x9455667781112233ULL;
    static_assert(key(0x81112233, Type{0x94556677, true}) == b);
    Bucket slots[9]{};
    slots[6] = {a, 101, 1};
    slots[7] = {b, 102, 2};
    slots[8] = {0x0000000300000001ULL, 103, 2};
    Index index{slots, 7};
    assert(index.find(a) == 6 && index.find(b) == 7);
    assert(index.find(slots[8].key) == 8); // probe continues past mask
    assert(index.resolve(b, 6) == 102);
    assert(index.resolve(a, missing) == 101);
    assert(index.resolve(0, 0) == missing);
    slots[7].distance = 1;
    assert(index.find(b) == missing);
    assert((Index{std::span(slots, 7), 7}.find(b) == missing));
    assert((Index{{}, 0}.find(a) == missing));
}

void test_against_serial_scan() {
    const Type a{0x94556677, true}, b{27, true}, invalid{3, false}, last{4, true};
    const Type* options[]{&a, &b, &invalid, &last, nullptr};
    Bucket before[8]{}, after[16]{};
    const auto state_id = 0x81112233u;
    before[6] = {key(state_id, a), 50, 1};
    after[14] = {key(state_id, a), 51, 1};
    std::uint32_t hints[4]{};
    const Batch batch{hints, 4};
    for (unsigned flags : {0u, 0x40u, 0x200u, 0x240u, UINT32_MAX}) {
        for (auto* fixed : options) for (auto* regional : options) {
            const Group groups[]{{flags, fixed}, {0x200, &a}, {0x240, &b}};
            const State states[]{{state_id, groups, regional, &last}};
            assert(batch.query(states, {before, 7}, 0, 1));
            using Event = std::pair<const Type*, unsigned>;
            std::vector<Event> expected, actual;
            // Independent reference: no hints and no hash lookup.
            auto visit = [&](const Type* t) {
                unsigned id = missing;
                for (const auto& slot : after)
                    if (slot.distance && std::uint32_t(slot.key) == state_id &&
                        slot.key >> 32 == t->id) id = slot.building;
                expected.emplace_back(t, id);
            };
            for (auto group : groups) {
                if ((group.flags & 512) == 0) continue;
                auto* t = (group.flags & 64) ? regional : group.fixed;
                if (t && t != &last && t->valid) visit(t);
            }
            visit(&last);
            assert(batch.commit(1, [&](unsigned i) { return states[i]; },
                [&] { return Index{after, 15}; },
                [&](unsigned, const Type& t, unsigned id) { actual.emplace_back(&t, id); }));
            assert(actual == expected);
        }
    }
}

void test_ordered_recheck() {
    const Type a{2, true}, b{3, true}, c{4, true}, last{5, true}, invalid{6, false};
    const Group groups[]{{0x40, &c}, {0x200, &a}, {0x240, &a}, {0x200, &a},
                         {0x200, &invalid}, {0x200, &last}, {0x200, nullptr}};
    const State states[]{{1, groups, &b, &last}, {2, groups, &b, nullptr},
                         {3, groups, &c, &last}, {4, {}, nullptr, &last}};
    constexpr unsigned count = std::size(states);
    for (unsigned workers : {1u, 2u, 3u, 6u}) {
        for (unsigned stride : {1u, 4u}) {
            Bucket table[8]{};
            table[6] = {key(1, a), 10, 1};
            table[7] = {key(1, b), 20, 1};
            const Index index{table, 7};
            std::vector<std::uint32_t> hints(stride * count);
            const Batch batch{hints, stride};
            std::vector<std::thread> threads;
            std::barrier start(workers);
            for (unsigned w = workers; w-- > 0;) {
                threads.emplace_back([&, w] {
                    start.arrive_and_wait();
                    assert(batch.query(states, index, w * count / workers, (w + 1) * count / workers));
                });
            }
            for (auto& thread : threads) thread.join();
            assert(hints[0] == 6 && hints[stride] == missing);
            if (stride == 4) assert(hints[1] == 7 && hints[2] == 6 && hints[3] == missing);

            // A frozen result would commit building 10 twice and omit state 2.
            // Mutate the world only in serial callbacks, as placement does.
            unsigned next = 0;
            auto prepare = [&](unsigned i) {
                assert(i == next++);
                auto view = states[i];
                if (i == 0) {
                    table[6].building = 11;
                    view.regional = &c;
                }
                if (i == 1 && table[2].distance) view.last = &last;
                if (i == 2) view.last = nullptr;
                return view;
            };
            using Event = std::array<unsigned, 3>;
            std::vector<Event> applied;
            auto apply = [&](unsigned i, const Type& type, unsigned building) {
                applied.push_back({i, type.id, building});
                if (i == 0 && &type == &a) table[0] = {key(1, c), 30, 1};
                if (i == 0 && &type == &c) table[6].distance = 0;
                if (i == 0 && &type == &last) table[2] = {key(2, last), 40, 1};
            };
            auto live = [&] { return index; };
            assert(!batch.query(states, index, 0, count + 1));
            assert(!batch.commit(count + 1, prepare, live, apply) && !next);
            assert(batch.commit(count, prepare, live, apply) && next == count);
            const std::vector<Event> expected{
                {0, 2, 11}, {0, 4, 30}, {0, 2, missing}, {0, 5, missing},
                {1, 2, missing}, {1, 3, missing}, {1, 2, missing}, {1, 5, 40},
                {3, 5, missing}};
            assert(applied == expected);
        }
    }
}

} // namespace

int main() {
    test_whole_state_conflict();
    test_lookup();
    test_against_serial_scan();
    test_ordered_recheck();
    std::puts("ok: auto placement conflict, parallel queries and ordered rechecks");
}
