#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "pop_rewrite_fast.hpp"

namespace {

using namespace v3::pop_rewrite_fast;

struct FakeMap24 {
    std::vector<Map24Slot> slots;
    std::int32_t count = 0;
    std::int32_t mask = 0;
    std::uint8_t max_psl = 0;
    alignas(8) unsigned char hdr[0x20]{};

    void init(std::int32_t cap_pow2, std::uint8_t psl_lim = 8u) {
        mask = cap_pow2 - 1;
        max_psl = psl_lim;
        count = 0;
        slots.assign(static_cast<std::size_t>(cap_pow2) + static_cast<std::size_t>(psl_lim) + 2u,
                     Map24Slot{});
        slots[static_cast<std::size_t>(mask) + 1u + static_cast<std::size_t>(max_psl)].psl = 0xffu;
        sync();
    }

    void insert(std::uint32_t key, std::int64_t val, std::uint8_t forced_disp = 0u) {
        const std::size_t home = static_cast<std::size_t>(fnv1a32_u32(key) & static_cast<std::uint32_t>(mask));
        std::size_t idx = home + forced_disp;
        std::uint8_t cl = static_cast<std::uint8_t>(1u + forced_disp);
        while (slots[idx].psl != 0u) {
            assert(slots[idx].psl != 0xffu);
            ++idx;
            ++cl;
        }
        slots[idx].psl = cl;
        slots[idx].key = key;
        slots[idx].val = val;
        ++count;
        sync();
    }

    void sync() noexcept {
        store_pod<const Map24Slot*>(hdr + kMap24BucketsOff, slots.data());
        store_pod<std::int32_t>(hdr + kMap24CountOff, count);
        store_pod<std::int32_t>(hdr + kMap24MaskOff, mask);
        store_pod<std::uint8_t>(hdr + kMap24MaxPslOff, max_psl);
    }
};

void test_env_and_summary() {
    const std::uint8_t roles[]{0u, 1u, 2u, 3u, 255u, 0u};
    unsigned char role = 0;
    for (auto next : roles) {
        role = next;
        assert(single_player(&role) == (next == 0u));
    }

    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env(""));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));
    assert(!parse_shadow_env(nullptr));
    assert(!parse_shadow_env("0"));
    assert(parse_shadow_env("1"));

    assert(count_bucket(0) == 0u);
    assert(count_bucket(1) == 1u);
    assert(count_bucket(2) == 2u);
    assert(count_bucket(13) == 2u);
    assert(count_bucket(14) == 3u);
    assert(count_bucket(32) == 3u);
    assert(count_bucket(33) == 4u);

    char buf[512]{};
    const std::size_t nc = format_summary_compact(buf, sizeof(buf), 1u, 1u, 0u, 0u, 0u, 0ULL, 0ULL, 0u);
    assert(nc > 0 && buf[nc - 1] == '\n');
    assert(format_summary_compact(buf, 8, 1u, 1u, 0u, 0u, 0u, 0ULL, 0ULL, 0u) == 0);
    assert(buf[0] == '\0');

#ifdef V3_PROFILE
    const unsigned long long b[5] = {1, 2, 3, 4, 5};
    const std::size_t np = format_summary(buf, sizeof(buf), 1u, 1u, 1u, 0u, 0u,
                                          b, 15, 1, 2, 9, 3, 1, 15, 0, 0u);
    assert(np > 0 && buf[np - 1] == '\n');
    assert(format_summary(buf, 12, 1u, 1u, 1u, 0u, 0u,
                          b, 15, 1, 2, 9, 3, 1, 15, 0, 0u) == 0);
    assert(buf[0] == '\0');
#endif
}

void test_fixed_math_rounding_and_overflow() {
    // Two-stage contract matching 0xe86b45..0xe86bfc / 0xea1dd3..0xea1e89 / 0xe86fcf..0xe8707e:
    // given a = val * 100000 and b = ratio (1e5-scaled), returns round(((a * b) / 100000) / 100000).
    assert(mul_div_round_100k(100000LL, 0LL) == 0LL);
    assert(mul_div_round_100k(100000LL, 49999LL) == 0LL);
    assert(mul_div_round_100k(100000LL, 50000LL) == 1LL);
    assert(mul_div_round_100k(100000LL, 50001LL) == 1LL);
    assert(mul_div_round_100k(100000LL, 100000LL) == 1LL);
    assert(mul_div_round_100k(-100000LL, 49999LL) == 0LL);
    assert(mul_div_round_100k(-100000LL, 50000LL) == -1LL);
    assert(mul_div_round_100k(-100000LL, 50001LL) == -1LL);
    assert(mul_div_round_100k(300000LL, 50000LL) == 2LL);
    assert(mul_div_round_100k(-300000LL, 50000LL) == -2LL);
    assert(mul_div_round_100k(1000LL * kFixedScale, 50000LL) == 500LL);
    assert(mul_div_round_100k(1LL * kFixedScale, 50000LL) == 1LL);

    // Truncating mul matches vanilla 0xe86a5d..0xe86afb.
    assert(mul_div_trunc_100k(1LL, 99999LL) == 0LL);
    assert(mul_div_trunc_100k(-1LL, 99999LL) == 0LL);
    assert(mul_div_trunc_100k(250000LL, 40000LL) == 100000LL);

    // Split-mul overflow path (> 0xb504f333) for positive & negative operands.
    const std::int64_t big_a = 4000000000LL; // 4e9 > 3.037e9 (kMulSafeBias)
    const std::int64_t big_b = 50000000LL;   // 5e7
    assert(mul_div_trunc_100k(big_a, big_b) == 2000000000000LL);
    assert(mul_div_trunc_100k(-big_a, big_b) == -2000000000000LL);
    assert(mul_div_round_100k(big_a, big_b) == 20000000LL);
    assert(mul_div_round_100k(-big_a, big_b) == -20000000LL);
    assert(mul_div_round_100k(big_b, -big_a) == -20000000LL);
    assert(mul_div_round_100k(-4000000001LL, -50000000LL) == 20000000LL);
    assert(mul_div_round_100k(-100001LL, -4000000000LL) == 40000LL);
    // Exact fast-path / split-mul boundary agreement.
    assert(mul_div_round_100k(3000000000LL, 50000LL) == 15000LL);
    assert(mul_div_round_100k(3037000500LL, 50000LL) == 15185LL);
}

void test_ig_quirky_transition() {
    std::int64_t stored = -1;
    bool wrote = false;

    // old == new: clamp only if out of [0, max].
    assert(eval_ig_transition(50, 50, 100, stored, wrote) == IgAction::None && !wrote);
    assert(eval_ig_transition(-5, -5, 100, stored, wrote) == IgAction::None && wrote && stored == 0);
    assert(eval_ig_transition(120, 120, 100, stored, wrote) == IgAction::None && wrote && stored == 100);

    // old != new:
    // (1) old > 0, new > 0 -> store clamped, None
    assert(eval_ig_transition(10, 200, 100, stored, wrote) == IgAction::None && wrote && stored == 100);
    // (2) old > 0, new <= 0 -> store 0, Remove
    assert(eval_ig_transition(10, 0, 100, stored, wrote) == IgAction::Remove && wrote && stored == 0);
    assert(eval_ig_transition(10, -3, 100, stored, wrote) == IgAction::Remove && wrote && stored == 0);
    // (3) Quirky vanilla branch (0xe78f7e -> 0xe78f5d): old <= 0, new <= 0, old != new -> Remove!
    assert(eval_ig_transition(-5, 0, 100, stored, wrote) == IgAction::Remove && wrote && stored == 0);
    assert(eval_ig_transition(0, -2, 100, stored, wrote) == IgAction::Remove && wrote && stored == 0);
    // (4) old <= 0, new > 0 -> store clamped, Add
    assert(eval_ig_transition(0, 25, 100, stored, wrote) == IgAction::Add && wrote && stored == 25);
    assert(eval_ig_transition(-1, 250, 100, stored, wrote) == IgAction::Add && wrote && stored == 100);
}

void test_map24_defset_and_sort() {
    // 1. Displaced Robin Hood lookup + sentinel collision guard.
    FakeMap24 m;
    m.init(16, 4);
    m.insert(42u, 1111LL);
    const std::uint32_t k2 = 0x80000077u; // high bit set to verify unsigned sort!
    const std::size_t h2 = static_cast<std::size_t>(fnv1a32_u32(k2) & static_cast<std::uint32_t>(m.mask));
    m.slots[h2].psl = 1u;
    m.slots[h2].key = 1001u;
    m.slots[h2].val = 2222LL;
    m.slots[h2 + 1u].psl = 2u;
    m.slots[h2 + 1u].key = 1002u;
    m.slots[h2 + 1u].val = 3333LL;
    m.count += 2;
    m.insert(k2, 4444LL, 2u);

    const Map24View mv = read_map24(m.hdr);
    assert(map24_valid(mv));
    assert(map24_lookup_val(mv, 42u) == 1111LL);
    assert(map24_lookup_val(mv, k2) == 4444LL);
    assert(map24_lookup_val(mv, 999999u) == 0LL);

    // Sentinel collision guard + invalid header rejection inside map24_lookup_val.
    const std::size_t sent = static_cast<std::size_t>(mv.mask) + 1u + static_cast<std::size_t>(mv.max_psl);
    m.slots[sent].key = 999999u;
    m.slots[sent].val = 777777LL;
    assert(map24_lookup_val(mv, 999999u) == 0LL);
    Map24View bad_lk = mv;
    bad_lk.mask = -1;
    assert(map24_lookup_val(bad_lk, 42u) == 0LL);
    bad_lk = mv;
    bad_lk.max_psl = 0xffu;
    assert(map24_lookup_val(bad_lk, 42u) == 0LL);

    // Invalid masks / counts rejected cleanly.
    Map24View bad = mv;
    bad.mask = 6;
    assert(!map24_valid(bad));
    bad = mv;
    bad.max_psl = 0xffu;
    assert(!map24_valid(bad));
    bad = mv;
    bad.count = -1;
    assert(!map24_valid(bad));
    bad = mv;
    bad.count = 0;
    bad.buckets = nullptr;
    assert(map24_valid(bad));

    // 2. Extraction & unsigned ascending sort for counts 0, 1, 13, 14, 32, 33, 257.
    for (int n : {0, 1, 13, 14, 32, 33, 257}) {
        std::int32_t cap = 16;
        while (cap < n * 2 + 8) cap *= 2;
        FakeMap24 fm;
        fm.init(cap, 16);
        std::vector<std::uint32_t> expected;
        for (int i = 0; i < n; ++i) {
            const std::uint32_t k = (i % 2 == 0)
                ? (0x80000000u + static_cast<std::uint32_t>(n - i))
                : static_cast<std::uint32_t>(n - i);
            fm.insert(k, static_cast<std::int64_t>(i + 1));
            expected.push_back(k);
        }
        std::sort(expected.begin(), expected.end());

        std::vector<KvEntry> out(static_cast<std::size_t>(n + 4));
        std::vector<KvEntry> tmp(static_cast<std::size_t>(n + 4));
        const std::size_t got_n = extract_map24_entries(
            read_map24(fm.hdr), out.data(), static_cast<std::int32_t>(out.size()));
        assert(static_cast<std::int32_t>(got_n) == n);
        sort_kv_entries(out.data(), tmp.data(), n);
        for (int i = 0; i < n; ++i) {
            assert(out[static_cast<std::size_t>(i)].key == expected[static_cast<std::size_t>(i)]);
        }
    }

    // 3. Read-only 1-probe check on def+0xf8 (8B buckets).
    alignas(16) unsigned char def[0x120]{};
    std::vector<DefSetBucket8> b8(16 + 4 + 2);
    b8[16 + 4].psl = 0xffu;
    b8[16 + 4].pop_id = 555u; // sentinel collision test
    const std::uint32_t pid = 123456u;
    const std::size_t ph = static_cast<std::size_t>(fnv1a32_u32(pid) & 15u);
    b8[ph].psl = 1u;
    b8[ph].pop_id = pid;
    store_pod<const DefSetBucket8*>(def + kDefSetBucketsOff, b8.data());
    store_pod<std::int32_t>(def + kDefSetMaskOff, 15);
    store_pod<std::uint8_t>(def + kDefSetMaxPslOff, 4u);
    assert(def_set_contains_readonly(def, pid));
    assert(!def_set_contains_readonly(def, 555u));
    assert(!def_set_contains_readonly(def, 999u));
    store_pod<std::int32_t>(def + kDefSetMaskOff, 10); // invalid pow2-1 -> false (forces fn_mov_add)
    assert(!def_set_contains_readonly(def, pid));
}

void test_prologue_guard_excludes_hooked_peers() {
    const std::uintptr_t guarded[] = {
        kRvaPopRewriteBody, kRvaEa1d20, kRvaE78e00, kRvaE78e60,
        kRvaE78f90, kRvaE7a330, kRvaE79a60, kRvaMapErase, kRvaResolveDef,
        kRvaResolveState, kRvaResolveCountry, kRvaResolveIgHandle, kRvaResolveIg,
        kRvaRatioDiv,
        kRvaPop0e0Read, kRvaPop0e0Write, kRvaPop0c8Read, kRvaPop0c8Write,
    };
    std::uintptr_t max_rva = kRvaIgRemove;
    for (std::uintptr_t rva : guarded) {
        if (rva > max_rva) max_rva = rva;
    }
    std::vector<unsigned char> img(max_rva + 0x1000u, 0x90u);
    std::uint64_t seed = 0x0102030405060708ULL;
    for (std::uintptr_t rva : guarded) {
        store_pod<std::uint64_t>(img.data() + rva, seed);
        seed += 0x1111111111111111ULL;
    }

    const PrologueGuard g = capture_prologue_guard(img.data());
    assert(g.valid && prologue_guard_intact(img.data(), g));
    assert(!prologue_guard_intact(nullptr, g));

    // Patching self-hooked 0xe869c0, Release pop_set_fast hooks (0xfb4c60, 0xfb4e10, 0xe65b10,
    // 0xe65cd0), and peer hooks (0xe79b80, 0xe83730) MUST NOT trip!
    for (std::uintptr_t peer :
         {kRvaPopRewrite, kRvaIgAdd, kRvaIgRemove, kRvaE79b80,
          static_cast<std::uintptr_t>(0x0e83730u), kRvaMovAdd, kRvaMovRemove}) {
        img[peer] = 0xE9u;
        assert(prologue_guard_intact(img.data(), g));
        img[peer] = 0x90u;
    }

    // Patching every guarded entry/body MUST trip!
    for (std::uintptr_t rva : guarded) {
        const std::uint64_t saved = load_pod<std::uint64_t>(img.data() + rva);
        img[rva] = 0xE9u;
        assert(!prologue_guard_intact(img.data(), g));
        store_pod<std::uint64_t>(img.data() + rva, saved);
        assert(prologue_guard_intact(img.data(), g));
    }

    // allow_e869c0_hook=false returns true without hooking.
    assert(prepare(img.data(), true, false));
    assert(!is_hooked());
}

} // namespace

int main() {
    test_env_and_summary();
    test_fixed_math_rounding_and_overflow();
    test_ig_quirky_transition();
    test_map24_defset_and_sort();
    test_prologue_guard_excludes_hooked_peers();
    std::printf("pop_rewrite_fast_test PASS\n");
    return 0;
}
