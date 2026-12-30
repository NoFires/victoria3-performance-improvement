#include "wave3_refill.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <thread>

namespace {
using namespace v3::refill;
using Branch = ModePrngBranch;
using Image = std::array<Byte, 0x50>;
constexpr Key key{127, 213, 0x1020};

EvalSlot fixed_slot() {
    EvalSlot slot{};
    slot.ready = 1;
    slot.eval_mode = 1;
    return slot;
}

// Each test starts with a cold key, then models a batch whose first state
// won in mode 2. The other fixed mode 1 states all failed the live gate.
void prime() {
    plan.history[key.index()] = {};
    plan.begin(key);
    const Image er{};
    const auto slot = fixed_slot();
    assert(!plan.choose(0, true, false, 2, Branch::both, er.data()));
    for (int i = 1; i < kMaxStates; ++i) {
        assert(!plan.choose(i, false, false, 1, Branch::both, er.data()));
        assert(!plan.needs_eval(i, slot, 1));
    }
    assert(plan.batch.rejected == kMaxStates - 1 && !plan.batch.saved);
    plan.finish();
    plan.begin(key);
    assert(plan.prior && !plan.prior->used(0));
    assert(!plan.batch.ready && !plan.batch.rejected);
}

void test_history_and_hints() {
    prime();
    const Image er{};
    const auto fixed = [&](int i) { return plan.choose(i, false, false, 1, Branch::both, er.data()); };
    assert(!plan.choose(1, false, true, 1, Branch::only_mode1, er.data()));
    assert(!fixed(511));
    assert(!plan.choose(64, true, false, 2, Branch::both, er.data()));
    assert(!fixed(63) && fixed(65));
    assert(!plan.choose(2, false, true, 1, Branch::both, er.data()));
    assert(fixed(3));
    assert(!plan.choose(4, true, false, 1, Branch::both, er.data()));
    assert(!plan.choose(5, false, true, 1, Branch::only_mode1, er.data()));
    assert(!plan.choose(6, false, true, 2, Branch::only_mode2, er.data()));
    assert(!plan.choose(7, false, false, 0, Branch::both, er.data()));
    assert(!plan.choose(8, false, true, 1, Branch::both, er.data()));
    assert(!plan.choose(0, true, true, 2, Branch::only_mode2, er.data()));
    assert(fixed(9));

    // The current batch replaces all bits, including unused suffixes.
    const auto slot = fixed_slot();
    assert(!plan.needs_eval(3, slot, 1));
    assert(plan.needs_eval(9, slot, 0));
    plan.finish();
    plan.begin(key);
    assert(!plan.choose(0, true, true, 2, Branch::only_mode2, er.data()));
    assert(fixed(3) && !fixed(9) && !fixed(65) && !fixed(511));

    // A distinct aligned type can map to the same table cell.
    Key other = key;
    other.type ^= 0x10010u;
    assert(other != key && other.index() == key.index());
    plan.begin(other);
    assert(!plan.prior);
    assert(!plan.choose(0, true, false, 2, Branch::both, er.data()));
    assert(!fixed(3));
    plan.finish();
    plan.begin(key);
    assert(!plan.prior);
}

Image image_for(int i) {
    Image er{};
    for (unsigned j = 0; j < er.size(); ++j)
        er[j] = static_cast<Byte>(i * 17 + (i >> 8) + 23 * j);
    return er;
}

void test_concurrent_seeds_and_collection() {
    prime();
    const Image zero{};
    auto hint = [&](int i) { assert(!plan.choose(i, true, false, 2, Branch::both, zero.data())); };
    std::thread h1(hint, 51), h2(hint, 19), h3(hint, 125);
    hint(97);
    h1.join();
    h2.join();
    h3.join();
    assert(!plan.choose(18, false, false, 1, Branch::both, zero.data()));
    assert(plan.choose(20, false, false, 1, Branch::both, zero.data()));

    plan.begin(key);
    assert(!plan.choose(0, true, false, 2, Branch::both, zero.data()));
    constexpr int lanes = 4;
    auto prepare = [](int lane) {
        for (int i = kMaxStates - 1 - lane; i >= 1; i -= lanes) {
            auto er = image_for(i);
            assert(plan.choose(i, false, false, 1, Branch::both, er.data()));
            er.fill(0);
        }
    };
    std::thread a(prepare, 0), b(prepare, 1), c(prepare, 2);
    prepare(3);
    a.join();
    b.join();
    c.join();
    std::array<EvalSlot, kMaxStates> slots;
    slots.fill(fixed_slot());
    for (int i = 1; i < kMaxStates; ++i) {
        const auto& seed = plan.seeds[i];
        const auto expected = image_for(i);
        assert(seed.pending && !seed.filled && !seed.helper && !seed.mismatch);
        assert(std::memcmp(seed.initial, expected.data(), expected.size()) == 0);
    }
    assert(plan.collect(kMaxStates, kMaxStates, slots.data()) == 0);
    assert(plan.collect(1, kMaxStates, slots.data()) == kMaxStates - 1);
    for (int i = 1; i < kMaxStates; ++i) assert(plan.items[i - 1] == i);

    // A new generation can leave a previously deferred slot non-ready.
    plan.begin(key);
    assert(!plan.choose(0, true, false, 2, Branch::both, zero.data()));
    for (int i = 1; i < kMaxStates; ++i) {
        if (i % 7 == 0) {
            slots[i].ready = 0;
            continue;
        }
        assert(plan.choose(i, false, false, 1, Branch::both, zero.data()));
        plan.seeds[i].filled = i % 5 == 0;
    }
    for (int start : {1, 63, 64, 65, 127, 255, 511}) {
        const int count = plan.collect(start, kMaxStates, slots.data());
        int n = 0;
        for (int i = start; i < kMaxStates; ++i) {
            if (i % 7 && i % 5) {
                assert(n < count && plan.items[n] == i);
                ++n;
            }
        }
        assert(n == count);
    }
}

void test_mode_boundaries() {
    prime();
    const Image er{};
    assert(!plan.choose(0, true, false, 2, Branch::both, er.data()));
    std::array<EvalSlot, 10> slots;
    slots.fill(fixed_slot());
    for (int i : {1, 2, 4, 6, 8, 9})
        assert(plan.choose(i, false, false, 1, Branch::both, er.data()));
    slots[2].ready = 0;
    slots[2].eval_mode = 2; // stale metadata
    slots[3].needs_mode_prng = 1;
    slots[3].mode_branch = static_cast<Byte>(Branch::only_mode1);
    slots[5].needs_mode_prng = 1;
    slots[5].mode_branch = static_cast<Byte>(Branch::both);
    slots[7].eval_mode = 2;
    assert(plan.collect(1, 10, slots.data()) == 2);
    assert(plan.items[0] == 1 && plan.items[1] == 4);
    assert(plan.collect(6, 10, slots.data()) == 1 && plan.items[0] == 6);
    slots[5].mode_branch = static_cast<Byte>(Branch::only_mode2);
    slots[5].eval_mode = 2;
    assert(plan.collect(1, 10, slots.data()) == 2);
    slots[5].mode_branch = static_cast<Byte>(Branch::only_mode1);
    slots[5].eval_mode = 1;
    assert(plan.collect(1, 10, slots.data()) == 3 && plan.items[2] == 6);
    assert(plan.collect(8, 10, slots.data()) == 2);
    for (unsigned budget = 1; budget <= kMaxHelpers + 1; ++budget) {
        for (int n = 1; n <= kMaxStates; ++n) {
            auto w = refill_workers(n, budget);
            assert(w >= 1 && w <= budget);
            if (n < 6 || budget == 1) assert(w == 1);
            else assert(w > 1 && w <= static_cast<unsigned>(n));
        }
    }
}

void test_ordered_commit() {
    prime();
    const Image er{};
    auto pass = fixed_slot();
    pass.pass_if_b81 = 1;
    auto draw = fixed_slot();
    draw.needs_mode_prng = 1;
    draw.mode_branch = static_cast<Byte>(Branch::both);
    auto second = pass;
    second.eval_mode = 2;
    const auto fixed = fixed_slot();
    assert(!plan.choose(0, false, true, 1, Branch::both, er.data()));
    for (int i : {1, 2, 4, 5, 7}) assert(plan.choose(i, false, false, 1, Branch::both, er.data()));
    assert(!plan.choose(3, true, false, 2, Branch::both, er.data()));
    assert(!plan.choose(6, true, false, 1, Branch::both, er.data()));

    // The first possible mode 2 did not win. The first late request fires,
    // after which refill completions arrive out of order.
    assert(!plan.needs_eval(0, draw, 0));
    assert(plan.needs_eval(1, fixed, 0));
    for (int i : {7, 4, 2, 1}) plan.seeds[i].filled = true;
    assert(!plan.needs_eval(2, fixed, 0));
    assert(!plan.needs_eval(3, second, 0));
    // A mode 2 win rejects both a prefetched and an uncomputed state.
    assert(!plan.needs_eval(4, fixed, 1));
    assert(!plan.needs_eval(5, fixed, 1));
    assert(!plan.needs_eval(6, pass, 1));
    // A later mode 1 win clears the flag. Use the existing refill exactly once.
    assert(!plan.needs_eval(7, fixed, 0));
    const auto& b = plan.batch;
    assert(b.ready == 8 && b.fixed == 5 && b.rejected == 2);
    assert(b.late == 3 && b.extra == 1 && b.saved == 1);
    for (int i = 0; i < 8; ++i) assert(plan.next.used(i) == (i == 4 || i == 5));

    auto& s = plan.seeds[4];
    s.mismatch = s.helper = true;
    publish();
    plan.begin(key);
    assert(!plan.choose(4, false, false, 1, Branch::both, er.data()));
    assert(!s.pending && !s.filled && !s.helper && !s.mismatch);
    char buf[512]{};
    const auto size = v3::refill::summary(buf, sizeof(buf));
    assert(size && size == std::strlen(buf));
    assert(std::strstr(buf, "batches=1 ready=8 fixed=5 rejected=2 saved=1 late=3 "));
    assert(!v3::refill::summary(buf, 8));
}
} // namespace

int main() {
    test_history_and_hints();
    test_concurrent_seeds_and_collection();
    test_mode_boundaries();
    test_ordered_commit();
    std::puts("PASS Wave 3 refill hints, collisions, concurrent seeds, collection and ordered commit");
}
