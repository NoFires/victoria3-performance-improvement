#include "command_ids.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <utility>
#include <vector>

namespace {

using v3::ai::FirstSeen;
using Table = FirstSeen<32768>;
static_assert(sizeof(Table) < 1024 * 1024);
static_assert(noexcept(std::declval<Table&>().reset()));
static_assert(noexcept(std::declval<Table&>().insert(0)));

void check(bool ok, const char* test) {
    if (!ok) {
        std::fprintf(stderr, "FirstSeen failed: %s\n", test);
        std::abort();
    }
}

void boundaries() {
    FirstSeen<1> single;
    check(single.insert(0), "capacity one");
    single.reset();
    check(single.insert(0), "capacity one reset");

    FirstSeen<16> table;
    constexpr std::uint32_t ids[] = {
        0, 0xffffffffu, 0x80000000u, 0x7fffffffu,
        0x00001234u, 0x01001234u, 0x80001234u, 0xffff1234u,
    };
    for (auto id : ids) check(table.insert(id), "distinct full-width IDs");
    for (auto id : ids) check(!table.insert(id), "duplicate full-width IDs");
    // Return to the initial epoch without touching any of its slots.
    for (unsigned i = 0; i < 65535; ++i) table.reset();
    for (auto id : ids) check(table.insert(id), "epoch rollover");
}

void collisions() {
    FirstSeen<32> table;
    std::array<std::uint32_t, 16> ids{};
    std::size_t count = 0;
    // All keys start at the final slot, forcing linear probes to wrap.
    for (std::uint32_t id = 0; count < ids.size(); ++id) {
        if ((id * 2654435769u) >> 26 == 63) ids[count++] = id;
    }
    for (auto id : ids) check(table.insert(id), "collision");
    for (auto id : ids) check(!table.insert(id), "collision duplicate");
    table.reset();
    std::reverse(ids.begin(), ids.end());
    for (auto id : ids) check(table.insert(id), "reversed collision");
}

void differential() {
    FirstSeen<256> table;
    std::array<std::uint32_t, 256> input{};
    std::mt19937 rng(12345);
    for (unsigned round = 0; round < 1000; ++round) {
        table.reset();
        for (std::size_t i = 0; i < input.size(); ++i) {
            auto id = static_cast<std::uint32_t>(rng());
            if (round % 3 == 0) id &= 31u;
            if (round % 3 == 1) id <<= 16;
            if (i && rng() % 3 == 0) id = input[rng() % i];
            const auto end = input.begin() + i;
            const bool first = std::find(input.begin(), end, id) == end;
            check(table.insert(id) == first, "random differential");
            input[i] = id;
        }
    }
}

using namespace v3::ai::command_ids;

void compare_command(const std::vector<std::uint32_t>& ids, Word budget, Word initial_cost = 1) {
    // Independent reference: search the input prefix and stop on a nonpositive
    // signed balance. A nonzero second word marks every evaluated entry.
    std::vector<Pair> expected;
    std::uint64_t balance = budget;
    unsigned duplicates = 0;
    for (auto it = ids.begin(); it != ids.end() && balance && balance <= INT64_MAX; ++it) {
        if (std::find(ids.begin(), it, *it) == it) {
            expected.push_back({it == ids.begin() ? initial_cost : 1, Word(balance)});
            balance -= std::uint64_t(expected.back().first);
        } else {
            expected.push_back({});
            ++duplicates;
        }
    }

    static Table seen;
    std::size_t visits = 0, keys = 0, writes = 0;
    bool evaluated = false;
    const auto repeats = process(seen, int(ids.size()), budget,
        [&](int i) {
            check(std::size_t(i) == writes && visits == writes && writes < expected.size(),
                  "visit in order, never read exhausted tail");
            ++visits;
            return i;
        },
        [&](int i) {
            check(keys < visits && std::size_t(i) == keys, "key order");
            return ids[keys++];
        },
        [&](int i, Word left) {
            check(writes < keys && std::size_t(i) == writes && !evaluated && left > 0 &&
                  expected[writes].second == left, "evaluate first occurrence once with exact balance");
            evaluated = true;
            return Pair{i == 0 ? initial_cost : 1, left};
        },
        [&](Pair value) {
            check(writes < keys, "append after lookup");
            const auto ref = expected[writes++];
            check(evaluated == (ref.second != 0) && ref.first == value.first &&
                  ref.second == value.second, "ordered pairs including duplicate zeros");
            evaluated = false;
        });
    check(writes == expected.size() && visits == writes && repeats == duplicates, "command totals");
}

void command_differential() {
    std::vector<std::uint32_t> ids(128, UINT32_MAX);
    compare_command(ids, 2);
    ids[2] = 0;
    ids[3] = 0x80000000u;
    for (Word budget : {-1, 0, 1, 2, 3, 4}) compare_command(ids, budget);
    compare_command(ids, 1, -1);
    compare_command(ids, INT64_MAX, -1);
    compare_command(ids, 1, 2);

    // Force the production table's last bucket, then revisit the same keys.
    constexpr std::uint32_t inverse = 340573321u;
    static_assert(inverse * 2654435769u == 1u);
    for (std::uint32_t i = 0; i < ids.size(); ++i) ids[i] = (0xffff0000u + i % 64) * inverse;
    compare_command(ids, limit);

    ids.resize(4096);
    std::mt19937 rng(701);
    for (auto& id : ids) id = rng() % 1500;
    compare_command(ids, limit);

    ids.resize(limit);
    for (std::uint32_t i = 0; i < ids.size(); ++i) ids[i] = (i << 17) | 0x1234u;
    compare_command(ids, limit);
}

void audit_checks() {
    unsigned char out[0x100]{};
    check(inline_output(out, out + 0x20, out + 0x18, 13), "fresh output");
    check(!inline_output(out, out, out + 0x18, 13) &&
          !inline_output(out, out + 0x20, out, 13) &&
          !inline_output(out, out + 0x20, out + 0x18, 14), "unverified output layout");

    const Pair pairs[] = {{-7, INT64_MAX}, {}, {11, INT64_MIN}};
    int reads = 0;
    auto read = [&](int i) { ++reads; return pairs[i]; };
    Audit a, b;
    check(!a.observe(-1, 0, 0, read) && !a.observe(1, 2, 3, read) &&
          !a.observe(3, 3, 2, read) && !a.observe(1, -1, 2, read) &&
          !a.calls && !reads, "invalid output never read");
    check(a.observe(128, 3, 13, read) && reads == 3 && a.calls == 1 &&
          a.inputs == 128 && a.outputs == 3, "only emitted pairs are read");
    check(b.observe(128, 3, 13, read) && a.shape == b.shape && a.values == b.values,
          "same native output");
    Audit reversed, changed, partition;
    reversed.observe(128, 3, 13, [&](int i) { return pairs[2 - i]; });
    changed.observe(128, 3, 13, [&](int i) {
        auto v = pairs[i];
        if (i == 1) v.second = 1;
        return v;
    });
    partition.observe(1, 1, 13, read);
    partition.observe(127, 2, 13, [&](int i) { return pairs[i + 1]; });
    check(reversed.shape == a.shape && reversed.values != a.values &&
          changed.values != a.values, "pair order and second word matter");
    check(partition.inputs == a.inputs && partition.outputs == a.outputs &&
          partition.shape != a.shape && partition.values != a.values, "call boundaries matter");
    check(a.observe(3, 0, 0, read) && a.calls == 2 && a.outputs == 3,
          "empty result still recorded");
}

void command_checks() {
    check(!in_command, "outside command");
    {
        CommandScope top(0x604d, 0, 0);
        check(!in_command, "non-nested command");
    }
    {
        CommandScope multiplayer(0x604d, 1, 1);
        check(!in_command, "multiplayer");
    }
    {
        CommandScope scope(0x604d, 1, 0);
        check(in_command, "nested single player");
        std::thread other_thread([] { check(!in_command, "thread-local scope"); });
        other_thread.join();
        { CommandScope other(0x308a, 1, 0); check(!in_command, "other command"); }
        check(in_command, "restore outer scope");
    }
    check(!in_command, "restore on exit");
    check(!eligible(127, 0, 0, 0) && eligible(128, 0, 0, 0), "small list");
    check(eligible(limit, 0, 0, 4) && !eligible(limit + 1, 0, 0, 4), "budget");
    check(!eligible(128, 1, 0, 0) && !eligible(128, 0, 1, 5) &&
          !eligible(128, 0, 0, -1), "unsupported cases");

    static Workspace w;
    {
        Lease outer(w);
        check(outer.acquired, "workspace");
        { Lease inner(w); check(!inner.acquired, "reentry"); }
        std::thread concurrent([] {
            Lease blocked(w);
            check(!blocked.acquired, "concurrent fallback");
        });
        concurrent.join();
    }
    Lease again(w);
    check(again.acquired, "workspace released");
    check(subtract(INT64_MIN, 1) == INT64_MAX, "word wrap");
}

}  // namespace

int main() {
    audit_checks();
    command_checks();
    boundaries();
    collisions();
    differential();
    command_differential();
    std::printf("FirstSeen passed (32768 entries, %zu bytes per table)\n", sizeof(Table));
}
