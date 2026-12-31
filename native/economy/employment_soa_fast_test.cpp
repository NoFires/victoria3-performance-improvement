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
    assert(es::format_summary(buf, sizeof(buf), 1, 1, 0, 10, 2, 10, 0, 33, 44) > 0);
    assert(std::string(buf) ==
           "[employment_soa_fast] enabled=1 shadow=1 tripped=0 fast_hits=10 "
           "fallbacks=2 shadow_checked=10 shadow_mismatches=0 p2a_hits=33 p2b_hits=44\n");
    char tiny[8]{};
    assert(es::format_summary(tiny, sizeof(tiny), 1, 0, 0, 0, 0, 0, 0) == 0 && tiny[0] == '\0');
}

struct MockAllocator {
    int alloc_calls = 0;
    int free_calls = 0;
    bool fail_alloc = false;
    std::size_t last_alloc_bytes = 0;
    std::size_t last_alloc_align = 0;
    void* last_freed = nullptr;
    int len_at_free = -1;
    std::int32_t* observed_len_slot = nullptr;

    static void* alloc_impl(void* self, std::size_t size, std::size_t align) {
        auto* a = static_cast<MockAllocator*>(self);
        ++a->alloc_calls;
        a->last_alloc_bytes = size;
        a->last_alloc_align = align;
        if (a->fail_alloc) return nullptr;
        return std::malloc(size);
    }

    static void free_impl(void* self, void* ptr) {
        auto* a = static_cast<MockAllocator*>(self);
        ++a->free_calls;
        a->last_freed = ptr;
        if (a->observed_len_slot) a->len_at_free = *a->observed_len_slot;
        // Do not free stack SBO buffer in tests; track heap buffers separately.
        if (ptr && !a->is_sbo(ptr)) std::free(ptr);
    }

    void* sbo_ptr = nullptr;
    bool is_sbo(const void* p) const noexcept { return p == sbo_ptr; }
};

void test_phase2_reentry() {
    unsigned depth = 0;
    {
        es::BbeCall outer(depth);
        assert(outer.outermost());
        {
            es::BbeCall nested(depth);
            assert(!nested.outermost());
            {
                es::BbeCall third(depth);
                assert(!third.outermost());
            }
            assert(!nested.outermost());
        }
        assert(outer.outermost());
    }
    assert(depth == 0);
}

void test_phase2_point_a() {
    const int profs[4]{10, 20, 30, 40};
    const void* const def_prof = &profs[3];

    MockSub sub_default{};
    MockSub sub_alt{};
    sub_alt.flags = 1u << 10;

    MockBuildingType bt_default{};
    bt_default.sub = &sub_default;
    bt_default.alt_prof = &profs[2];

    MockBuildingType bt_alt{};
    bt_alt.sub = &sub_alt;
    bt_alt.alt_prof = &profs[2];

    MockBuildingType bt_no_sub{};
    bt_no_sub.sub = nullptr;
    bt_no_sub.alt_prof = &profs[2];

    MockBuilding b_alt{ {}, 100u, {}, &bt_alt };
    MockBuilding b_def{ {}, 200u, {}, &bt_default };
    MockBuilding b_null_bt{ {}, 300u, {}, nullptr };
    MockBuilding b_null_sub{ {}, 400u, {}, &bt_no_sub };

    // Exact vs alt dual-hit: alt job (idx 0) appears BEFORE exact job (idx 2).
    // Duplicate (b_id, prof) at idx 3 must preserve first (idx 2).
    std::vector<MockJob> jobs(7);
    jobs[0].building = &b_alt;      jobs[0].prof = &profs[2]; // alt hit for b=100
    jobs[1].building = &b_alt;      jobs[1].prof = &profs[1]; // unrelated
    jobs[2].building = &b_alt;      jobs[2].prof = &profs[0]; // exact hit for b=100, prof[0]
    jobs[3].building = &b_alt;      jobs[3].prof = &profs[0]; // dup exact for b=100, prof[0]
    jobs[4].building = &b_def;      jobs[4].prof = def_prof;  // default hit for b=200
    jobs[5].building = &b_null_bt;  jobs[5].prof = &profs[2]; // null bt safe skip alt
    jobs[6].building = &b_null_sub; jobs[6].prof = &profs[2]; // null sub safe skip alt

    std::vector<unsigned char*> job_ptrs;
    for (auto& j : jobs) job_ptrs.push_back(reinterpret_cast<unsigned char*>(&j));
    const es::ArrayView<unsigned char> jv{
        job_ptrs.data(),
        static_cast<std::int32_t>(job_ptrs.size()),
        static_cast<std::int32_t>(job_ptrs.size())
    };

    es::FlatJobIndex job_idx, alt_idx;
    assert(es::build_job_indices(jv, job_idx, alt_idx, def_prof));

    MockWorkplace wp100{ {}, 100u };
    MockWorkplace wp200{ {}, 200u };
    MockWorkplace wp300{ {}, 300u };
    MockWorkplace wp400{ {}, 400u };
    MockWorkplace wp999{ {}, 999u };

    auto check_pop = [&](const MockPop& p, std::uint32_t expected) {
        std::uint32_t got = 12345u, lin = 54321u;
        const auto* raw = reinterpret_cast<const unsigned char*>(&p);
        assert(es::find_first_job_for_pop(raw, job_idx, alt_idx, got));
        assert(es::find_first_job_for_pop_linear(raw, jv, def_prof, lin));
        assert(got == expected);
        assert(lin == expected);
    };

    // Dual-hit with flags&1 takes min(exact=2, alt=0) == 0.
    MockPop p_dual{}; p_dual.flags = 1u; p_dual.workplace = &wp100; p_dual.prof = &profs[0];
    check_pop(p_dual, 0u);
    // Without flags&1, takes exact=2 (ignoring dup idx 3).
    MockPop p_exact{}; p_exact.flags = 0u; p_exact.workplace = &wp100; p_exact.prof = &profs[0];
    check_pop(p_exact, 2u);
    // Default prof fallback when sub_flags bit 10 is 0.
    MockPop p_def{}; p_def.flags = 1u; p_def.workplace = &wp200; p_def.prof = &profs[0];
    check_pop(p_def, 4u);
    // Null bt & null sub safely skip alt matching.
    MockPop p_null_bt{}; p_null_bt.flags = 1u; p_null_bt.workplace = &wp300; p_null_bt.prof = &profs[0];
    check_pop(p_null_bt, es::kInvalidIndex);
    MockPop p_null_sub{}; p_null_sub.flags = 1u; p_null_sub.workplace = &wp400; p_null_sub.prof = &profs[0];
    check_pop(p_null_sub, es::kInvalidIndex);
    // Null bt still matches exact profession!
    MockPop p_null_bt_exact{}; p_null_bt_exact.flags = 1u; p_null_bt_exact.workplace = &wp300; p_null_bt_exact.prof = &profs[2];
    check_pop(p_null_bt_exact, 5u);
    // Unknown building returns invalid index.
    MockPop p_miss{}; p_miss.flags = 1u; p_miss.workplace = &wp999; p_miss.prof = &profs[0];
    check_pop(p_miss, es::kInvalidIndex);
    // Duplicate (b_id, alt) keeps first alt job; exact earlier than alt wins.
    jobs[0].building = &b_alt; jobs[0].prof = &profs[0];
    jobs[2].building = &b_alt; jobs[2].prof = &profs[2];
    assert(es::build_job_indices(jv, job_idx, alt_idx, def_prof));
    check_pop(p_dual, 0u);
    // Empty jobs view succeeds cleanly.
    const es::ArrayView<unsigned char> empty_jv{nullptr, 0, 0};
    assert(es::build_job_indices(empty_jv, job_idx, alt_idx, def_prof));
    std::uint32_t out_empty = 7u;
    assert(es::find_first_job_for_pop(reinterpret_cast<const unsigned char*>(&p_dual), job_idx, alt_idx, out_empty));
    assert(out_empty == es::kInvalidIndex);
}

void test_phase2_point_b_sbo_and_oom() {
    // Growth multiplier exact check (e.g. 1.5f).
    std::int32_t grown = 0;
    assert(es::calc_grown_cap(8, 9, 1.5f, grown) && grown == 12);
    assert(es::calc_grown_cap(8, 19, 1.5f, grown) && grown == 27); // 8->12->18->27
    assert(es::calc_grown_cap(0, 1, 1.5f, grown) && grown == 1);
    assert(es::calc_grown_cap(8, 8, 1.5f, grown) && grown == 8);
    assert(!es::calc_grown_cap(-1, 5, 1.5f, grown));
    assert(!es::calc_grown_cap(8, 9, 0.5f, grown));

    std::vector<unsigned char> dummy(40);
    std::vector<unsigned char*> src;
    for (std::size_t i = 0; i < dummy.size(); ++i) src.push_back(&dummy[i]);

    // Case 1: 0 matches -> SBO untouched, allocator never called.
    {
        unsigned char* sbo[8]{};
        void* cur_data = sbo;
        std::int32_t cur_cap = 8;
        std::int32_t cur_len = 5;
        MockAllocator ma{};
        ma.sbo_ptr = sbo;
        bool cleared = false;
        assert(es::commit_pop_matches(cur_data, cur_cap, cur_len, &ma, src.data(), 0u, 1.5f,
                                      &MockAllocator::alloc_impl, &MockAllocator::free_impl,
                                      [&]() noexcept { cleared = true; }));
        assert(cur_data == sbo && cur_cap == 8 && cur_len == 0);
        assert(ma.alloc_calls == 0 && ma.free_calls == 0 && !cleared);
    }

    // Case 2: <= 8 matches -> copied directly into SBO, allocator never called.
    {
        unsigned char* sbo[8]{};
        void* cur_data = sbo;
        std::int32_t cur_cap = 8;
        std::int32_t cur_len = 0;
        MockAllocator ma{};
        ma.sbo_ptr = sbo;
        assert(es::commit_pop_matches(cur_data, cur_cap, cur_len, &ma, src.data(), 8u, 1.5f,
                                      &MockAllocator::alloc_impl, &MockAllocator::free_impl,
                                      []() noexcept {}));
        assert(cur_data == sbo && cur_cap == 8 && cur_len == 8);
        assert(ma.alloc_calls == 0 && ma.free_calls == 0);
        assert(std::memcmp(sbo, src.data(), 8u * sizeof(unsigned char*)) == 0);
    }

    // Case 3: > 8 matches (19 > 8) -> float multiplier growth (8->12->18->27), clears len before free.
    {
        unsigned char* sbo[8]{};
        void* cur_data = sbo;
        std::int32_t cur_cap = 8;
        std::int32_t cur_len = 0;
        std::int32_t live_len_slot = 99;
        MockAllocator ma{};
        ma.sbo_ptr = sbo;
        ma.observed_len_slot = &live_len_slot;
        assert(es::commit_pop_matches(cur_data, cur_cap, cur_len, &ma, src.data(), 19u, 1.5f,
                                      &MockAllocator::alloc_impl, &MockAllocator::free_impl,
                                      [&]() noexcept { live_len_slot = 0; }));
        assert(cur_data != sbo && cur_cap == 27 && cur_len == 19);
        assert(ma.alloc_calls == 1 && ma.free_calls == 1);
        assert(ma.last_alloc_bytes == 27u * 8u && ma.last_alloc_align == 8u);
        assert(ma.last_freed == sbo && ma.len_at_free == 0);
        assert(std::memcmp(cur_data, src.data(), 19u * sizeof(unsigned char*)) == 0);
        std::free(cur_data);
    }

    // Case 4: OOM during growth -> zero dirty writes, returns false.
    {
        unsigned char* sbo[8]{};
        sbo[0] = &dummy[3];
        void* cur_data = sbo;
        std::int32_t cur_cap = 8;
        std::int32_t cur_len = 1;
        bool cleared = false;
        MockAllocator ma{};
        ma.sbo_ptr = sbo;
        ma.fail_alloc = true;
        assert(!es::commit_pop_matches(cur_data, cur_cap, cur_len, &ma, src.data(), 15u, 1.5f,
                                       &MockAllocator::alloc_impl, &MockAllocator::free_impl,
                                       [&]() noexcept { cleared = true; }));
        assert(cur_data == sbo && cur_cap == 8 && cur_len == 1 && sbo[0] == &dummy[3]);
        assert(ma.alloc_calls == 1 && ma.free_calls == 0 && !cleared);
    }
}

void test_phase2_fuzz_1000() {
    const int profs[5]{1, 2, 3, 4, 5};
    const void* const def_prof = &profs[4];

    MockSub sub_def{};
    MockSub sub_alt{};
    sub_alt.flags = 1u << 10;

    MockBuildingType bt_def{ {}, &sub_def, {}, &profs[3] };
    MockBuildingType bt_alt{ {}, &sub_alt, {}, &profs[3] };
    MockBuildingType bt_null_sub{ {}, nullptr, {}, &profs[3] };
    MockBuildingType bt_null_alt{ {}, &sub_alt, {}, nullptr };

    std::mt19937 rng(0x20261231u);
    es::FlatJobIndex job_idx, alt_idx;
    es::FlatPopCsr csr;
    std::vector<unsigned char*> out_csr, out_lin;

    for (int trial = 0; trial < 1000; ++trial) {
        const std::size_t n_b = 1 + (rng() % 12);
        const std::size_t n_j = 1 + (rng() % 24);
        const std::size_t n_p = 1 + (rng() % 48);

        std::vector<MockBuilding> buildings(n_b);
        std::vector<MockWorkplace> workplaces(n_b);
        for (std::size_t b = 0; b < n_b; ++b) {
            const std::uint32_t id = (b == 0 && (trial & 7) == 0)
                ? UINT32_MAX
                : static_cast<std::uint32_t>(rng() % 20 + 1);
            buildings[b].id = id;
            const std::uint32_t kind = rng() % 5;
            buildings[b].bt = (kind == 0) ? nullptr
                            : (kind == 1) ? &bt_null_sub
                            : (kind == 2) ? &bt_null_alt
                            : (kind == 3) ? &bt_def
                                          : &bt_alt;
            workplaces[b].building_id = id;
        }

        std::vector<MockJob> jobs(n_j);
        std::vector<unsigned char*> job_ptrs(n_j);
        for (std::size_t j = 0; j < n_j; ++j) {
            jobs[j].building = &buildings[rng() % n_b];
            jobs[j].prof = &profs[rng() % 5];
            job_ptrs[j] = reinterpret_cast<unsigned char*>(&jobs[j]);
        }

        std::vector<MockPop> pops(n_p);
        std::vector<unsigned char*> pop_ptrs(n_p);
        for (std::size_t i = 0; i < n_p; ++i) {
            pops[i].flags = static_cast<std::uint8_t>((rng() & 1u) ? 1u : 0u);
            pops[i].size = static_cast<std::int64_t>(static_cast<int>(rng() % 200) - 20);
            pops[i].workplace = &workplaces[rng() % n_b];
            pops[i].prof = &profs[rng() % 5];
            pop_ptrs[i] = reinterpret_cast<unsigned char*>(&pops[i]);
        }

        const es::ArrayView<unsigned char> jv{
            job_ptrs.data(), static_cast<std::int32_t>(n_j), static_cast<std::int32_t>(n_j)
        };
        const es::ArrayView<unsigned char> pv{
            pop_ptrs.data(), static_cast<std::int32_t>(n_p), static_cast<std::int32_t>(n_p)
        };

        assert(es::build_job_indices(jv, job_idx, alt_idx, def_prof));
        for (std::size_t i = 0; i < n_p; ++i) {
            std::uint32_t got = 0u, ref = 0u;
            assert(es::find_first_job_for_pop(pop_ptrs[i], job_idx, alt_idx, got));
            assert(es::find_first_job_for_pop_linear(pop_ptrs[i], jv, def_prof, ref));
            assert(got == ref);
        }

        assert(csr.build(pop_ptrs.data(), static_cast<std::uint32_t>(n_p)));
        out_csr.resize(n_p);
        out_lin.resize(n_p);
        for (std::size_t j = 0; j < n_j; ++j) {
            std::uint32_t mc = 0u, rc = 0u;
            std::int64_t ms = 0LL, rs = 0LL;
            assert(es::collect_matching_pops_csr(job_ptrs[j], csr, def_prof, out_csr.data(),
                                                 static_cast<std::uint32_t>(n_p), mc, ms));
            assert(es::collect_matching_pops_linear(job_ptrs[j], pv, def_prof, out_lin.data(),
                                                    static_cast<std::uint32_t>(n_p), rc, rs));
            assert(mc == rc && ms == rs);
            if (mc > 0u) {
                assert(std::memcmp(out_csr.data(), out_lin.data(),
                                   static_cast<std::size_t>(mc) * sizeof(unsigned char*)) == 0);
            }
        }
    }
}

} // namespace

int main() {
    test_fixed_point_math();
    test_csr_order_and_soa_equivalence();
    test_flat_job_index_and_fallbacks();
    test_phase2_reentry();
    test_phase2_point_a();
    test_phase2_point_b_sbo_and_oom();
    test_phase2_fuzz_1000();
    std::puts("PASS employment_soa_fast Phase 1 + Phase 2 (0xbbe860 Point A/B, SBO, OOM, 1000 fuzz trials)");
    return 0;
}
