#ifdef NDEBUG
#undef NDEBUG
#endif
#include "employment_soa_fast.hpp"
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace es = v3::employment_soa_fast;

namespace {

struct MockWorkplace {
    unsigned char pad[es::kWorkplaceBuildingIdOff]{};
    std::uint32_t building_id = 0u;
};

struct MockSub {
    unsigned char pad[es::kBtSubFlagsOff]{};
    std::uint32_t flags = 0u;
};

struct MockBuildingType {
    unsigned char pad0[es::kBtSubOff]{};
    const MockSub* sub = nullptr;
    unsigned char pad1[es::kBtAltProfOff - es::kBtSubOff - sizeof(void*)]{};
    const void* alt_prof = nullptr;
};

struct MockBuilding {
    unsigned char pad0[es::kBuildingIdOff]{};
    std::uint32_t id = 0u;
    unsigned char pad1[es::kBuildingTypeOff - es::kBuildingIdOff - sizeof(std::uint32_t)]{};
    const MockBuildingType* bt = nullptr;
};

struct MockPop {
    std::uint8_t flags = 0u;
    unsigned char pad0[es::kPopSizeOff - 1u]{};
    std::int64_t size = 0;
    unsigned char pad1[es::kPopOut18Off - es::kPopSizeOff - sizeof(std::int64_t)]{};
    std::int64_t out18 = 0;
    std::int64_t out20 = 0;
    const MockWorkplace* workplace = nullptr;
    const void* prof = nullptr;
};

struct MockJob {
    unsigned char pad0[es::kJobCurrentOff]{};
    std::int64_t current = 0;
    std::int64_t target = 0;
    std::int64_t cap_base = 0;
    unsigned char pad1[es::kJobBuildingOff - es::kJobCapBaseOff - sizeof(std::int64_t)]{};
    const MockBuilding* building = nullptr;
    const void* prof = nullptr;
    unsigned char pad2[es::kJobMaxFireFracOff - es::kJobProfOff - sizeof(void*)]{};
    std::int64_t max_fire_frac = 0;
};

static_assert(offsetof(MockWorkplace, building_id) == es::kWorkplaceBuildingIdOff);
static_assert(offsetof(MockSub, flags) == es::kBtSubFlagsOff);
static_assert(offsetof(MockBuildingType, sub) == es::kBtSubOff);
static_assert(offsetof(MockBuildingType, alt_prof) == es::kBtAltProfOff);
static_assert(offsetof(MockBuilding, id) == es::kBuildingIdOff);
static_assert(offsetof(MockBuilding, bt) == es::kBuildingTypeOff);
static_assert(offsetof(MockPop, flags) == es::kPopFlagsOff);
static_assert(offsetof(MockPop, size) == es::kPopSizeOff);
static_assert(offsetof(MockPop, out18) == es::kPopOut18Off);
static_assert(offsetof(MockPop, out20) == es::kPopOut20Off);
static_assert(offsetof(MockPop, workplace) == es::kPopWorkplaceOff);
static_assert(offsetof(MockPop, prof) == es::kPopProfOff);
static_assert(offsetof(MockJob, current) == es::kJobCurrentOff);
static_assert(offsetof(MockJob, target) == es::kJobTargetOff);
static_assert(offsetof(MockJob, cap_base) == es::kJobCapBaseOff);
static_assert(offsetof(MockJob, building) == es::kJobBuildingOff);
static_assert(offsetof(MockJob, prof) == es::kJobProfOff);
static_assert(offsetof(MockJob, max_fire_frac) == es::kJobMaxFireFracOff);

// Reference assembly-exact 128-bit model of 0xbbd2d0.
__extension__ using i128 = __int128;

std::int64_t ref_div100k(std::int64_t x) noexcept {
    const auto hi = static_cast<std::int64_t>((static_cast<i128>(x) * static_cast<i128>(es::kMagicDiv100k)) >> 64);
    return (hi >> 14) + (hi < 0 ? 1LL : 0LL);
}

std::int64_t ref_fire_ratio(std::int64_t cur, std::int64_t tgt) noexcept {
    const std::int64_t diff = es::sub_wrap_i64(cur, tgt);
    if (static_cast<std::uint64_t>(diff) + 0x53e2d6238da3ULL <= 0xa7c5ac471b46ULL) {
        return (diff * 100000LL) / cur;
    }
    const std::int64_t abs_cur = (cur < 0) ? -cur : cur;
    if (abs_cur >= 0x2540be400LL) {
        return diff / ref_div100k(cur);
    }
    const std::int64_t k = ref_div100k(diff);
    const std::int64_t c = es::mul_wrap_i64(k, 100000LL);
    const std::int64_t rem = es::sub_wrap_i64(diff, c);
    return es::add_wrap_i64(
        es::add_wrap_i64(es::mul_wrap_i64(rem, 100000LL) / cur,
                         es::mul_wrap_i64(c % cur, 100000LL) / cur),
        es::mul_wrap_i64(c / cur, 100000LL));
}

std::int64_t ref_mul_round_asm(std::int64_t scaled_lhs, std::int64_t rhs) noexcept {
    // Exact x86-64 model of 0xbbd499..0xbbd531 (including vanilla's signed max/min
    // and 64-bit wrapping imul on rem * lo_arg).
    const bool fast_l = (static_cast<std::uint64_t>(scaled_lhs) + 0xb504f333ULL) <= 0x16a09e666ULL;
    const bool fast_r = (static_cast<std::uint64_t>(rhs) + 0xb504f333ULL) <= 0x16a09e666ULL;
    std::int64_t prod = 0;
    if (fast_l && fast_r) {
        prod = ref_div100k(es::mul_wrap_i64(scaled_lhs, rhs));
    } else {
        const std::int64_t hi_arg = (rhs < scaled_lhs) ? scaled_lhs : rhs;
        const std::int64_t lo_arg = (rhs > scaled_lhs) ? scaled_lhs : rhs;
        const std::int64_t q = ref_div100k(hi_arg);
        const std::int64_t rem = es::sub_wrap_i64(hi_arg, es::mul_wrap_i64(q, 100000LL));
        prod = es::add_wrap_i64(ref_div100k(es::mul_wrap_i64(rem, lo_arg)),
                                es::mul_wrap_i64(q, lo_arg));
    }
    return ref_div100k(prod < 0 ? es::sub_wrap_i64(prod, 50000LL) : es::add_wrap_i64(prod, 50000LL));
}

std::int64_t ref_mul_round_128(std::int64_t scaled_lhs, std::int64_t rhs) noexcept {
    i128 p = static_cast<i128>(scaled_lhs) * static_cast<i128>(rhs);
    auto prod = static_cast<std::int64_t>(p / 100000);
    return ref_div100k(prod < 0 ? prod - 50000LL : prod + 50000LL);
}

void ref_adjust_employment(const std::vector<MockPop*>& pops,
                           const std::vector<MockJob*>& jobs,
                           const void* def_prof) {
    for (const MockJob* j : jobs) {
        if (j->current == 0 || j->current <= j->target) continue;
        const std::int64_t ratio = ref_fire_ratio(j->current, j->target);
        for (MockPop* p : pops) {
            if (p->workplace->building_id != j->building->id) continue;
            if (p->prof != j->prof) {
                if ((p->flags & 1u) == 0u) continue;
                const void* alt = ((j->building->bt->sub->flags >> 10) & 1u)
                    ? j->building->bt->alt_prof
                    : def_prof;
                if (j->prof != alt) continue;
            }
            p->out18 = es::mul_div_100k_round(es::mul_wrap_i64(p->size, 100000LL), ratio);
            if (j->max_fire_frac < 100000LL) {
                const std::int64_t cap = es::mul_div_100k_round(
                    es::mul_wrap_i64(j->cap_base, 100000LL), j->max_fire_frac);
                const std::int64_t rem = es::sub_wrap_i64(p->size, cap);
                p->out20 = rem > 0 ? rem : 0LL;
            }
        }
    }
}

void test_fixed_point_math() {
    for (std::int64_t x : {0LL, 1LL, -1LL, 49999LL, -49999LL, 50000LL, -50000LL,
                           99999LL, -99999LL, 100000LL, -100000LL,
                           123456789012345LL, -123456789012345LL,
                           INT64_MAX, INT64_MIN}) {
        assert(es::div_100k_trunc(x) == x / 100000LL);
    }

    // Fire ratio fast path + both slow branches (>= 10^10 and < 10^10).
    const std::pair<std::int64_t, std::int64_t> cases[] = {
        {1000LL, 500LL},
        {1000LL, -500LL},
        {100000LL, 99999LL},
        {10000000000LL, -500000000000000LL},     // abs_cur >= 1e10, huge diff
        {500000000000000LL, -500000000000000LL}, // abs_cur >= 1e10, both huge
        {123456789LL, -9000000000000000LL},      // abs_cur < 1e10, huge diff
        {1LL, -900000000000000LL},
        {-1LL, -9000000000000000LL},             // negative current > target
    };
    for (const auto& [cur, tgt] : cases) {
        std::int64_t got = 0;
        assert(es::calc_fire_ratio(cur, tgt, got));
        assert(got == ref_fire_ratio(cur, tgt));
    }
    std::int64_t dummy = 0;
    assert(!es::calc_fire_ratio(0, -10, dummy));
    assert(!es::calc_fire_ratio(10, 10, dummy));
    assert(!es::calc_fire_ratio(10, 20, dummy));
    assert(!es::calc_fire_ratio(INT64_MIN, INT64_MIN, dummy));

    // Overflow & rounding tests against both exact 128-bit arithmetic (non-wrapping split
    // inputs) and the exact x86-64 wrapping model of 0xbbd499..0xbbd531.
    std::mt19937_64 rng(0x5eed1234ULL);
    int checked_128 = 0;
    int saw_wrap = 0;
    for (int i = 0; i < 2000; ++i) {
        const auto a = static_cast<std::int64_t>(rng() % 2000000000ULL) - 1000000000LL;
        const auto b = static_cast<std::int64_t>(rng() % 200000000ULL) - 100000000LL;
        const std::int64_t lhs = a * 100000LL;
        const std::int64_t got = es::mul_div_100k_round(lhs, b);
        assert(got == ref_mul_round_asm(lhs, b));
        const std::int64_t hi_arg = (b < lhs) ? lhs : b;
        const std::int64_t lo_arg = (b > lhs) ? lhs : b;
        const std::int64_t rem = hi_arg - (hi_arg / 100000LL) * 100000LL;
        const i128 rem_prod = static_cast<i128>(rem) * static_cast<i128>(lo_arg);
        if (rem_prod >= INT64_MIN && rem_prod <= INT64_MAX) {
            assert(got == ref_mul_round_128(lhs, b));
            ++checked_128;
        } else {
            ++saw_wrap;
        }
    }
    assert(checked_128 > 1900 && saw_wrap > 0);
    // Explicit vanilla signed-max/min 64-bit wrap case (rem * lo_arg < INT64_MIN).
    assert(es::mul_div_100k_round(-95498626400000LL, 76497206LL) ==
           ref_mul_round_asm(-95498626400000LL, 76497206LL));
    // Large split-mul boundary check.
    assert(es::mul_div_100k_round(3000000000000LL, 50000LL) == ref_mul_round_128(3000000000000LL, 50000LL));
    assert(es::mul_div_100k_round(-3000000000000LL, 50000LL) == ref_mul_round_128(-3000000000000LL, 50000LL));
}

void test_csr_order_and_soa_equivalence() {
    const int prof_tags[4]{1, 2, 3, 4};
    const void* const def_prof = &prof_tags[3];

    MockSub sub_normal{};
    MockSub sub_alt{};
    sub_alt.flags = 1u << 10;

    MockBuildingType bt_normal{};
    bt_normal.sub = &sub_normal;
    bt_normal.alt_prof = &prof_tags[2];

    MockBuildingType bt_alt{};
    bt_alt.sub = &sub_alt;
    bt_alt.alt_prof = &prof_tags[2];

    // Include UINT32_MAX building ID and many distinct buildings (> 128 buckets!).
    constexpr std::size_t kBuildings = 260;
    std::vector<MockBuilding> buildings(kBuildings);
    std::vector<MockWorkplace> workplaces(kBuildings);
    for (std::size_t b = 0; b < kBuildings; ++b) {
        const std::uint32_t id = (b == 0) ? UINT32_MAX : static_cast<std::uint32_t>(b * 37u + 13u);
        buildings[b].id = id;
        buildings[b].bt = (b % 2 == 0) ? &bt_normal : &bt_alt;
        workplaces[b].building_id = id;
    }

    constexpr std::size_t kPops = 1024;
    std::vector<MockPop> pops_soa(kPops);
    std::vector<MockPop> pops_ref(kPops);
    std::mt19937 rng(0x1337c0deu);
    for (std::size_t i = 0; i < kPops; ++i) {
        const std::size_t b = rng() % kBuildings;
        MockPop p{};
        p.flags = static_cast<std::uint8_t>((rng() & 3u) == 0u ? 1u : 0u);
        p.size = static_cast<std::int64_t>((rng() % 20000u) + 1u);
        p.out18 = -777LL;
        p.out20 = -888LL;
        p.workplace = &workplaces[b];
        p.prof = &prof_tags[rng() % 4];
        pops_soa[i] = p;
        pops_ref[i] = p;
    }

    // Include duplicate pop pointers to prove exact write-order preservation.
    std::vector<unsigned char*> pop_ptrs_soa;
    std::vector<MockPop*> pop_ptrs_ref;
    for (std::size_t i = 0; i < kPops; ++i) {
        pop_ptrs_soa.push_back(reinterpret_cast<unsigned char*>(&pops_soa[i]));
        pop_ptrs_ref.push_back(&pops_ref[i]);
        if (i % 97 == 0) {
            pop_ptrs_soa.push_back(reinterpret_cast<unsigned char*>(&pops_soa[i]));
            pop_ptrs_ref.push_back(&pops_ref[i]);
        }
    }

    // Multiple jobs targeting same building (including alt_prof, default_prof, cap < 100k, cap >= 100k).
    std::vector<MockJob> jobs(120);
    std::vector<unsigned char*> job_ptrs_soa;
    std::vector<MockJob*> job_ptrs_ref;
    for (std::size_t j = 0; j < jobs.size(); ++j) {
        const std::size_t b = (j * 5) % kBuildings;
        jobs[j].building = &buildings[b];
        jobs[j].prof = &prof_tags[j % 4];
        jobs[j].current = (j % 7 == 0) ? 0LL : static_cast<std::int64_t>(500 + (rng() % 5000));
        jobs[j].target = (j % 5 == 0) ? jobs[j].current + 100 : static_cast<std::int64_t>(rng() % 500);
        jobs[j].cap_base = static_cast<std::int64_t>(100 + (rng() % 2000));
        jobs[j].max_fire_frac = (j % 3 == 0) ? 100000LL : static_cast<std::int64_t>(rng() % 120000u);
        job_ptrs_soa.push_back(reinterpret_cast<unsigned char*>(&jobs[j]));
        job_ptrs_ref.push_back(&jobs[j]);
    }

    es::FlatPopCsr csr;
    const es::ArrayView<unsigned char> pv{pop_ptrs_soa.data(),
                                          static_cast<std::int32_t>(pop_ptrs_soa.size()),
                                          static_cast<std::int32_t>(pop_ptrs_soa.size())};
    const es::ArrayView<unsigned char> jv{job_ptrs_soa.data(),
                                          static_cast<std::int32_t>(job_ptrs_soa.size()),
                                          static_cast<std::int32_t>(job_ptrs_soa.size())};

    // Exercise CSR generation wraparound / reuse across multiple calls.
    std::uint32_t active = 0;
    assert(es::adjust_employment_soa(pv, jv, csr, def_prof, &active));
    assert(active > 0 && csr.group_count() <= kBuildings);

    // Verify UINT32_MAX group preserves exact forward order.
    const auto g_max = csr.find(UINT32_MAX);
    std::vector<unsigned char*> expected_max;
    for (std::size_t i = 0; i < pop_ptrs_soa.size(); ++i) {
        if (reinterpret_cast<const MockPop*>(pop_ptrs_soa[i])->workplace->building_id == UINT32_MAX) {
            expected_max.push_back(pop_ptrs_soa[i]);
        }
    }
    assert(g_max.count == expected_max.size());
    for (std::uint32_t i = 0; i < g_max.count; ++i) {
        assert(g_max.pops[i] == expected_max[i]);
    }

    ref_adjust_employment(pop_ptrs_ref, job_ptrs_ref, def_prof);
    for (std::size_t i = 0; i < kPops; ++i) {
        assert(pops_soa[i].out18 == pops_ref[i].out18);
        assert(pops_soa[i].out20 == pops_ref[i].out20);
    }

    // Reuse CSR a second time to verify O(1) gen-stamp reset.
    for (std::size_t i = 0; i < kPops; ++i) {
        pops_soa[i].out18 = -777LL;
        pops_soa[i].out20 = -888LL;
    }
    assert(es::adjust_employment_soa(pv, jv, csr, def_prof));
    for (std::size_t i = 0; i < kPops; ++i) {
        assert(pops_soa[i].out18 == pops_ref[i].out18);
        assert(pops_soa[i].out20 == pops_ref[i].out20);
    }
}

void test_flat_job_index_and_fallbacks() {
    es::FlatJobIndex idx;
    const int p1 = 1, p2 = 2;
    assert(idx.reset(1024));
    assert(idx.insert_first(UINT32_MAX, nullptr, 7));
    assert(idx.insert_first(UINT32_MAX, nullptr, 99)); // Duplicate must keep first (7)!
    assert(idx.insert_first(42, &p1, 3));
    assert(idx.insert_first(42, &p2, 5));
    assert(idx.find(UINT32_MAX, nullptr) == 7);
    assert(idx.find(42, &p1) == 3);
    assert(idx.find(42, &p2) == 5);
    assert(idx.find(42, nullptr) == es::kInvalidIndex);

    // Reset invalidates prior generation cleanly.
    assert(idx.reset(16));
    assert(idx.find(UINT32_MAX, nullptr) == es::kInvalidIndex);

    // Overflow / invalid input fallback checks.
    es::FlatPopCsr csr;
    assert(!csr.build(nullptr, 1));
    assert(!csr.build(reinterpret_cast<unsigned char* const*>(1), es::kMaxPopCap + 1));
    assert(!idx.reset(es::kMaxJobCap + 1));

    es::ArrayView<unsigned char> bad_p{nullptr, 1, 2};
    es::ArrayView<unsigned char> ok_j{nullptr, 0, 0};
    assert(!es::adjust_employment_soa(bad_p, ok_j, csr, nullptr));

    assert(es::parse_enabled_env(nullptr));
    assert(es::parse_enabled_env("1"));
    assert(!es::parse_enabled_env("0"));
    assert(!es::parse_shadow_env(nullptr));
    assert(!es::parse_shadow_env("0"));
    assert(es::parse_shadow_env("1"));

    char buf[256]{};
    assert(es::format_summary(buf, sizeof(buf), 1, 1, 0, 10, 2, 10, 0) > 0);
    assert(std::string(buf) ==
           "[employment_soa_fast] enabled=1 shadow=1 tripped=0 fast_hits=10 "
           "fallbacks=2 shadow_checked=10 shadow_mismatches=0\n");
    char tiny[8]{};
    assert(es::format_summary(tiny, sizeof(tiny), 1, 0, 0, 0, 0, 0, 0) == 0 && tiny[0] == '\0');
}

} // namespace

int main() {
    test_fixed_point_math();
    test_csr_order_and_soa_equivalence();
    test_flat_job_index_and_fallbacks();
    std::puts("PASS employment_soa_fast fixed-point, unlimited CSR order, alt_prof, duplicates, FlatJobIndex, fallbacks");
    return 0;
}
