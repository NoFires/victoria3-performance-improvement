#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "navy_ai_prep_fast.hpp"

namespace {

using namespace v3::navy_ai_prep_fast;

struct FakeEntry {
    std::int32_t pad0 = 0;
    std::int32_t pad1 = 0;
    std::int32_t id = 0;
    std::int32_t type = 0;
    std::int64_t pad2 = 0;
};
static_assert(sizeof(FakeEntry) == kEntryStride && offsetof(FakeEntry, type) == kEntryTypeOff);

void test_env_and_summary() {
    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));
    assert(!parse_shadow_env(nullptr));
    assert(parse_shadow_env("1"));

    char buf[256]{};
    assert(format_summary(buf, sizeof(buf), 1u, 1u, 12ULL, 1ULL, 12ULL, 0ULL) > 0);
    assert(std::strcmp(
        buf,
        "[navy_ai_prep_fast] enabled=1 shadow=1 fast_hits=12 fallbacks=1 "
        "shadow_checked=12 shadow_mismatches=0\n") == 0);
}

void test_filtering_and_early_exit() {
    std::vector<FakeEntry> entries = {
        {0, 0, 1, 0x05, 0}, // skipped without divisor call
        {0, 0, 2, 0x16, 0}, // i=1, idx=11 % 3 != 0
        {0, 0, 3, 0x16, 0}, // i=2, idx=12 % 3 == 0 -> hit 0x16
        {0, 0, 4, 0x16, 0}, // skipped (already have 0x16)
        {0, 0, 5, 0x09, 0}, // skipped (unwanted type)
        {0, 0, 6, 0x26, 0}, // i=5, idx=15 % 5 == 0 -> hit 0x26 -> break!
        {0, 0, 7, 0x26, 0}, // must not be visited
    };
    int div_calls = 0;
    const auto res = collect_wanted_pair(
        reinterpret_cast<const unsigned char*>(entries.data()),
        static_cast<std::int32_t>(entries.size()),
        6, 4, // base_idx = 10
        [&](const unsigned char* e) noexcept -> std::int32_t {
            ++div_calls;
            const auto t = load_u<std::int32_t>(e + kEntryTypeOff);
            assert(t == kWantedTypeA || t == kWantedTypeB);
            return (t == kWantedTypeA) ? 3 : 5;
        });
    assert(res.ok && res.has_16 && res.has_26 && res.count == 2);
    assert(div_calls == 3); // i=1, i=2, i=5 only!
    assert(res.entries[0] == reinterpret_cast<const unsigned char*>(&entries[2]));
    assert(res.entries[1] == reinterpret_cast<const unsigned char*>(&entries[5]));

    PdxPtrArray arr{};
    const unsigned char* storage[2]{res.entries[0], res.entries[1]};
    arr.data = storage; arr.cap = 2; arr.size = 2;
    bool h16 = false, h26 = false;
    scan_type_bits(arr, h16, h26);
    assert(h16 && h26);
}

void test_edge_cases() {
    // count == 0 is a no-op ok.
    const auto empty = collect_wanted_pair(nullptr, 0, 0, 0, [](const unsigned char*) { return 1; });
    assert(empty.ok && empty.count == 0 && !empty.has_16 && !empty.has_26);

    // negative count or null begin falls back.
    const auto bad = collect_wanted_pair(nullptr, 3, 0, 0, [](const unsigned char*) { return 1; });
    assert(!bad.ok);

    // divisor == 0 falls back cleanly.
    FakeEntry e0{0, 0, 1, 0x16, 0};
    const auto div0 = collect_wanted_pair(
        reinterpret_cast<const unsigned char*>(&e0), 1, 0, 0,
        [](const unsigned char*) { return 0; });
    assert(!div0.ok);

    // negative idx with divisor -1 hits without UB.
    const auto neg = collect_wanted_pair(
        reinterpret_cast<const unsigned char*>(&e0), 1, INT32_MIN, 0,
        [](const unsigned char*) { return -1; });
    assert(neg.ok && neg.has_16 && !neg.has_26 && neg.count == 1);
}

} // namespace

int main() {
    test_env_and_summary();
    test_filtering_and_early_exit();
    test_edge_cases();
    std::printf("navy_ai_prep_fast_test PASS\n");
    return 0;
}
