#ifdef NDEBUG
#undef NDEBUG
#endif
#include "post_cmd_refresh_fast.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace pcr = v3::post_cmd_refresh_fast;

namespace {

struct MockState {
    unsigned char pad0[pcr::kStateGdpIdx0Off]{};
    std::uint32_t idx0 = 0u;
    std::uint32_t prev0 = 0u;
    std::uint32_t idx1 = 0u;
    std::uint32_t prev1 = 0u;
    std::uint32_t idx2 = 0u;
    std::uint32_t prev2 = 0u;
    unsigned char pad1[pcr::kStateVerPtrOff - pcr::kStateGdpPrev2Off - sizeof(std::uint32_t)]{};
    const std::uint32_t* ver_ptr = nullptr;
    unsigned char pad2[pcr::kStateVerCountOff - pcr::kStateVerPtrOff - sizeof(void*)]{};
    std::uint32_t ver_count = 0u;
};
static_assert(offsetof(MockState, idx0) == pcr::kStateGdpIdx0Off);
static_assert(offsetof(MockState, prev2) == pcr::kStateGdpPrev2Off);
static_assert(offsetof(MockState, ver_ptr) == pcr::kStateVerPtrOff);
static_assert(offsetof(MockState, ver_count) == pcr::kStateVerCountOff);

void test_gdp_prescan_and_no_prev_mutation() {
    const std::uint32_t vers[4] = {10u, 20u, 30u, 40u};
    std::vector<MockState> states(12);
    std::vector<unsigned char*> ptrs(states.size());
    for (std::size_t i = 0; i < states.size(); ++i) {
        states[i].ver_ptr = vers;
        states[i].ver_count = 4u;
        states[i].idx0 = 0u; states[i].prev0 = 10u;
        states[i].idx1 = 1u; states[i].prev1 = 20u;
        states[i].idx2 = 2u; states[i].prev2 = 30u;
        ptrs[i] = reinterpret_cast<unsigned char*>(&states[i]);
    }
    const pcr::ArrayView<unsigned char> view{ptrs.data(), 12, 12};
    pcr::DirtyList dl{};

    // All clean -> skip.
    assert(pcr::prescan_gdp_states(view, pcr::kDefaultInlineMax, dl) == pcr::PrescanPlan::skip);
    assert(dl.count == 0);

    // cur_idx >= count defaults to 1 (matches 0xdd8c6f).
    states[3].idx2 = 99u; // out of range -> value = 1
    states[3].prev2 = 1u; // matches default 1 -> clean
    assert(pcr::prescan_gdp_states(view, pcr::kDefaultInlineMax, dl) == pcr::PrescanPlan::skip);
    states[3].prev2 = 0u; // mismatches default 1 -> dirty!
    assert(pcr::prescan_gdp_states(view, pcr::kDefaultInlineMax, dl) == pcr::PrescanPlan::inline_run);
    assert(dl.count == 1 && dl.indices[0] == 3);
    assert(states[3].prev2 == 0u); // Strictly read-only: never mutated prev!

    // Multiple dirty states <= K stay ascending.
    states[1].prev0 = 999u;
    states[9].prev1 = 999u;
    assert(pcr::prescan_gdp_states(view, pcr::kDefaultInlineMax, dl) == pcr::PrescanPlan::inline_run);
    assert(dl.count == 3 && dl.indices[0] == 1 && dl.indices[1] == 3 && dl.indices[2] == 9);

    // Exceeding inline_max -> fallback.
    assert(pcr::prescan_gdp_states(view, 2, dl) == pcr::PrescanPlan::fallback);

    // Null ver_ptr when idx < count -> fallback.
    states[5].ver_ptr = nullptr;
    assert(pcr::prescan_gdp_states(view, pcr::kDefaultInlineMax, dl) == pcr::PrescanPlan::fallback);

    // Invalid view -> fallback.
    const pcr::ArrayView<unsigned char> bad_view{ptrs.data(), 4, 5};
    assert(pcr::prescan_gdp_states(bad_view, pcr::kDefaultInlineMax, dl) == pcr::PrescanPlan::fallback);
}

struct MockCountry {
    unsigned char pad0[pcr::kCountryVerPtrOff]{};
    const std::uint32_t* ver_ptr = nullptr;
    unsigned char pad1[pcr::kCountryVerCountOff - pcr::kCountryVerPtrOff - sizeof(void*)]{};
    std::uint32_t ver_count = 0u;
};
struct MockGovObj {
    unsigned char pad0[pcr::kGovObjCountryIdOff]{};
    std::uint32_t country_id = 0u;
    unsigned char pad1[pcr::kGovObjIdxOff - pcr::kGovObjCountryIdOff - sizeof(std::uint32_t)]{};
    std::uint32_t idx = 0u;
    std::uint32_t prev = 0u;
};
static_assert(offsetof(MockCountry, ver_ptr) == pcr::kCountryVerPtrOff);
static_assert(offsetof(MockCountry, ver_count) == pcr::kCountryVerCountOff);
static_assert(offsetof(MockGovObj, country_id) == pcr::kGovObjCountryIdOff);
static_assert(offsetof(MockGovObj, idx) == pcr::kGovObjIdxOff);
static_assert(offsetof(MockGovObj, prev) == pcr::kGovObjPrevOff);

void test_gov_stance_indirection_prescan() {
    const std::uint32_t vers_a[3] = {5u, 6u, 7u};
    const std::uint32_t vers_b[2] = {11u, 12u};
    MockCountry countries[2]{};
    countries[0].ver_ptr = vers_a;
    countries[0].ver_count = 3u;
    countries[1].ver_ptr = vers_b;
    countries[1].ver_count = 2u;

    auto resolve = [&](const std::uint32_t* id) -> const unsigned char* {
        if (!id || *id >= 2u) return nullptr;
        return reinterpret_cast<const unsigned char*>(&countries[*id]);
    };

    std::vector<MockGovObj> objs(10);
    std::vector<unsigned char*> ptrs(objs.size());
    for (std::size_t i = 0; i < objs.size(); ++i) {
        objs[i].country_id = static_cast<std::uint32_t>(i & 1u);
        objs[i].idx = 0u;
        objs[i].prev = (i & 1u) ? 11u : 5u;
        ptrs[i] = reinterpret_cast<unsigned char*>(&objs[i]);
    }
    const pcr::ArrayView<unsigned char> view{ptrs.data(), 10, 10};
    pcr::DirtyList dl{};

    // All clean via indirect country lookup -> skip.
    assert(pcr::prescan_gov_objs(view, pcr::kDefaultInlineMax, dl, resolve) == pcr::PrescanPlan::skip);
    // cur_idx >= country.ver_count defaults to 1 (matches 0x9337ba..0x9337d3).
    objs[2].idx = 50u;
    objs[2].prev = 1u;
    assert(pcr::prescan_gov_objs(view, pcr::kDefaultInlineMax, dl, resolve) == pcr::PrescanPlan::skip);
    objs[2].prev = 99u; // mismatches default 1 -> dirty, never mutates prev.
    objs[7].prev = 88u;
    assert(pcr::prescan_gov_objs(view, pcr::kDefaultInlineMax, dl, resolve) == pcr::PrescanPlan::inline_run);
    assert(dl.count == 2 && dl.indices[0] == 2 && dl.indices[1] == 7);
    assert(objs[2].prev == 99u && objs[7].prev == 88u);
    // Exceeding inline_max -> fallback.
    assert(pcr::prescan_gov_objs(view, 1, dl, resolve) == pcr::PrescanPlan::fallback);
    // Null resolved country -> fallback.
    objs[4].country_id = 9u;
    assert(pcr::prescan_gov_objs(view, pcr::kDefaultInlineMax, dl, resolve) == pcr::PrescanPlan::fallback);
}

void test_budget_and_sub_parallel_plans() {
    unsigned char role = 0;
    assert(pcr::refresh_allowed(&role, false));
    assert(!pcr::refresh_allowed(&role, true));
    for (unsigned char mp : {1u, 2u, 3u, 255u}) {
        role = mp;
        assert(!pcr::refresh_allowed(&role, false));
    }
    role = 0;
    assert(pcr::refresh_allowed(&role, false));
    pcr::ParallelParams edge{nullptr, 1, INT32_MIN, INT32_MAX, 8, 1, 2};
    assert(!pcr::plan_budget_params(edge));
    assert(!pcr::plan_sub_parallel_params(edge));
    assert(edge.mode == 2 && edge.grain == 1);
    edge.begin = INT32_MAX - 4;
    assert(pcr::plan_sub_parallel_params(edge) && edge.mode == 3);

    pcr::ParallelParams bp{nullptr, 1, 0, 120, 8, 1, 2};
    assert(pcr::plan_budget_params(bp));
    assert(bp.mode == 1 && bp.grain == 5); // max(1, (120/8)/3) = 5

    pcr::ParallelParams bp_small{nullptr, 1, 0, 10, 8, 1, 2};
    assert(pcr::plan_budget_params(bp_small));
    assert(bp_small.mode == 1 && bp_small.grain == 1);

    pcr::ParallelParams bp_other{nullptr, 1, 0, 120, 8, 2, 1};
    assert(!pcr::plan_budget_params(bp_other));

    pcr::ParallelParams sp1{nullptr, 1, 0, 4, 8, 1, 2};
    assert(pcr::plan_sub_parallel_params(sp1) && sp1.mode == 3);
    pcr::ParallelParams sp2{nullptr, 1, 0, 5, 8, 1, 2};
    assert(!pcr::plan_sub_parallel_params(sp2) && sp2.mode == 2);
    pcr::ParallelParams sp3{nullptr, 1, 0, 2, 8, 1, 3};
    assert(!pcr::plan_sub_parallel_params(sp3));
    sp3.mode = -1;
    assert(!pcr::plan_sub_parallel_params(sp3));
    sp3.mode = 4;
    assert(!pcr::plan_sub_parallel_params(sp3));
}

void test_seg_lookup_env_and_summary() {
    for (std::size_t i = 0; i < pcr::kNumSegs; ++i) {
        if (i > 0) assert(pcr::kSegRetRvas[i] > pcr::kSegRetRvas[i - 1]);
        assert(pcr::find_seg_index(pcr::kSegRetRvas[i]) == static_cast<int>(i));
    }
    assert(pcr::find_seg_index(0x123456u) == -1);
    assert(pcr::find_seg_index(pcr::kSegRetRvas[0] - 1u) == -1);
    assert(pcr::find_seg_index(pcr::kSegRetRvas[pcr::kNumSegs - 1u] + 1u) == -1);

    assert(pcr::parse_enabled_env(nullptr));
    assert(pcr::parse_enabled_env("1"));
    assert(!pcr::parse_enabled_env("0"));
    assert(!pcr::parse_shadow_env(nullptr));
    assert(pcr::parse_shadow_env("1"));

    char buf[256]{};
    const std::size_t n = pcr::format_summary(buf, sizeof(buf), 1, 0, 0, 10, 2, 8, 1, 5, 7, 3, 0, 0);
    assert(n > 0);
    assert(std::string(buf) ==
           "[post_cmd_refresh_fast] enabled=1 shadow=0 tripped=0 "
           "gdp_skip=10 gdp_inline=2 gov_skip=8 gov_inline=1 "
           "budget_coarse=5 sub_inline=7 fallbacks=3 "
           "shadow_checked=0 shadow_mismatches=0\n");
    char tiny[8]{};
    assert(pcr::format_summary(tiny, sizeof(tiny), 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0) == 0);
    assert(tiny[0] == '\0');
}

} // namespace

int main() {
    test_gdp_prescan_and_no_prev_mutation();
    test_gov_stance_indirection_prescan();
    test_budget_and_sub_parallel_plans();
    test_seg_lookup_env_and_summary();
    std::puts("PASS post_cmd_refresh_fast GDP prescan, cur>=count default, budget/sub plans, 28 segs, summary");
    return 0;
}
