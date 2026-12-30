#include "wave3_delay.hpp"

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
using namespace v3::delay;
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

void test_concurrent_seeds() {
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
    const auto slot = fixed_slot();
    for (int i = 1; i < kMaxStates; ++i) {
        const auto& seed = plan.seeds[i];
        const auto expected = image_for(i);
        assert(seed.pending && std::memcmp(seed.initial, expected.data(), expected.size()) == 0);
        assert(plan.needs_eval(i, slot, i & 1) == !(i & 1));
    }
    assert(plan.batch.late == 255 && plan.batch.saved == 256 && plan.batch.fixed == 511);
    plan.finish();
    plan.begin(key);
    assert(!plan.choose(0, true, true, 2, Branch::only_mode2, zero.data()));
    for (int i = 1; i < kMaxStates; ++i) {
        assert(plan.choose(i, false, false, 1, Branch::both, zero.data()) == bool(i & 1));
        assert(plan.seeds[i].pending == bool(i & 1));
    }
}

void test_admission() {
    // The delay plan is only entered after the existing Wave 3 checks.
    std::array<Byte, kCandCloneSize> cand{};
    const std::int32_t mode = 1;
    std::memcpy(cand.data() + kCandModeOff, &mode, sizeof(mode));
    std::array<std::uint32_t, kMaxStates> ids{};
    const auto admitted = [&](std::uint8_t role, int count) {
        return eligible(role, cand.data(), count, ids.data(), kDefaultMinStates);
    };
    assert(admitted(0, kDefaultMinStates) && admitted(0, kMaxStates));
    assert(!admitted(0, kMaxStates + 1) && !admitted(0, kDefaultMinStates - 1));
    assert(!admitted(1, 128) && !admitted(2, 128) && !admitted(255, 128));
    cand[kCandFlag81Off] = 1;
    assert(!admitted(0, 128));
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

    // A possible mode 2 does not necessarily win. Commit must still fill the misses.
    assert(!plan.needs_eval(0, draw, 0));
    assert(plan.needs_eval(1, fixed, 0));
    assert(plan.needs_eval(2, fixed, 0));
    assert(!plan.needs_eval(3, second, 0));
    // A mode 2 win blocks the next two states. A subsequent mode 1 win clears the flag.
    assert(!plan.needs_eval(4, fixed, 1));
    assert(!plan.needs_eval(5, fixed, 1));
    assert(!plan.needs_eval(6, pass, 1));
    assert(plan.needs_eval(7, fixed, 0));
    const auto& b = plan.batch;
    assert(b.ready == 8 && b.fixed == 5 && b.rejected == 2 && b.saved == 2 && b.late == 3);
    for (int i = 0; i < 8; ++i) assert(plan.next.used(i) == (i == 4 || i == 5));

    publish();
    char buf[256]{};
    const auto size = v3::delay::summary(buf, sizeof(buf));
    assert(size && size == std::strlen(buf));
    assert(std::strstr(buf, check ? "check=1 " : "check=0 "));
    assert(std::strstr(buf, "batches=1 ready=8 fixed=5 rejected=2 saved=2 late=3 "));
    assert(!v3::delay::summary(buf, 8));
}
} // namespace

int main() {
    test_admission();
    test_history_and_hints();
    test_concurrent_seeds();
    test_ordered_commit();
    std::puts("PASS Wave 3 delay admission, collisions, concurrent seeds, ordered commit and counters");
}
