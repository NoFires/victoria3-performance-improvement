// SPDX-License-Identifier: MIT
#include <cstdio>
#include "../native/v3ai_pm_bridge.hpp"

namespace {
using namespace v3ai;

PmStaticCatalog lut{};
constexpr int64_t initial_score = 1000LL * kFixedScale;
int failures = 0;

void check(bool ok, const char *name) {
    if (!ok) {
        std::printf("FAIL %s\n", name);
        ++failures;
    }
}

struct Fixture {
    alignas(8) uint8_t country[kOffArgCountryId + 4]{};
    alignas(8) uint8_t building[kOffArgBldgStateId + 8]{};
    int64_t score = initial_score;
    PmGoodView goods[3]{
        {1, 1, {}, 80, 80, 0.0f},
        {1, 1, {}, 90, 60, 0.50f},
        {1, 1, {}, 20, 80, -0.5f}
    };
    int fail_good = -1;
    PmPolicyParams policy = default_pm_policy_params();
    PmStateView state{1, 1, 0, 0, 1.0f, 0.08f, 1000, 1000};
    mutable uint8_t role = 0;
    uint8_t switch_role = 0;
    V3MF_HookCall call{};

    Fixture() {
        clear_pm_catalog(lut);
        lut.pm_count = 3;
        lut.pmg_count = 1;
        lut.goods_count = 3;
        auto &group = lut.pmgs[0];
        group.member_count = 2;
        group.member_lut_ids[1] = 1;
        group.member_lut_ids[2] = 2;
        auto &candidate = lut.pms[1];
        candidate.input_count = 1;
        candidate.inputs[0] = {0, 0, 5, 20};
        candidate.outputs[0] = {1, 0, 10, 20};
        const int32_t level = 10;
        std::memcpy(building + kOffArgBldgStateId + sizeof(uint32_t), &level, sizeof(level));
        call.args[0] = reinterpret_cast<uintptr_t>(&score);
        call.args[1] = reinterpret_cast<uintptr_t>(country);
        call.args[2] = reinterpret_cast<uintptr_t>(building);
        call.args[3] = reinterpret_cast<uintptr_t>(&candidate);
        call.args[4] = reinterpret_cast<uintptr_t>(&group);
        call.args[6] = 1;
        pm_ptr_map_insert(lut.pm_ptr_map, kPmPtrHashSlotsPms, call.args[3], 1);
        pm_ptr_map_insert(lut.pmg_ptr_map, kPmPtrHashSlotsPmgs, call.args[4], 0);
        lut.ready = 1;
    }

    PmEvalDecisionKind run(int64_t raw = initial_score) {
        const PmSnapshotAdapter adapter{
            this,
            [](const void *, uint32_t, PmCountryView &out) noexcept {
                out = {1, 0, 0, 0, 1, 0.7f};
                return true;
            },
            [](const void *ctx, uint32_t, PmStateView &out) noexcept {
                out = static_cast<const Fixture *>(ctx)->state;
                return true;
            },
            [](const void *ctx, uint32_t, uint32_t, uint16_t id, uint8_t, PmGoodView &out) noexcept {
                const auto &f = *static_cast<const Fixture *>(ctx);
                if (id == f.fail_good || id >= 3) return false;
                if (f.switch_role) __atomic_store_n(&f.role, f.switch_role, __ATOMIC_RELEASE);
                out = f.goods[id];
                return true;
            },
            &role
        };
        score = raw;
        return eval_pm_score_with_adapter(&call, lut, adapter, policy, true, true);
    }

    bool unchanged() { return run() == kPmDecUnchanged && score == initial_score; }
};

void test_score_bounds() {
    Fixture f;
    check(f.run(kPmScoreClampMinFp5 - 1) == kPmDecUnchanged && f.score == kPmScoreClampMinFp5 - 1,
          "clamping a loss cannot increase the score under shortage");
    f.goods[0].sell_orders = 200;
    lut.pms[1].output_count = 1;
    check(f.run(INT64_MAX) == kPmDecUnchanged && f.score == INT64_MAX, "boost cannot reduce score");
    f.policy.min_skilled_cov_ratio = 1.5f;
    lut.pms[1].total_skilled_per_lvl = 80;
    check(f.run(kFixedScale) == kPmDecQualShortageDamp && f.score < kFixedScale,
          "125 percent coverage below a configured 150 percent threshold never grants a bonus");
}

void test_live_commit() {
    Fixture f;
    static EngineSimCache cache{};
    static EngineDbCatalog db{};
    PageValidTlb tlb{};
    page_tlb_init(tlb);
    alignas(8) uint8_t app[0x610]{}, logic[0x128]{};
    const void *world = app, *clock = logic;
    const int32_t hour = 169;
    const uint32_t cid = 7;
    uint32_t controls[cid + 1]{};
    const ControlTable table{controls, cid + 1};
    std::memcpy(app + 0x608, &clock, sizeof(clock));
    std::memcpy(logic + 8, &hour, sizeof(hour));
    std::memcpy(logic + 0x120, &world, sizeof(world));
    std::memcpy(logic + 0xE0, &table.modes, sizeof(table.modes));
    std::memcpy(logic + 0xEC, &table.count, sizeof(table.count));
    std::memcpy(f.country + kOffArgCountryId, &cid, sizeof(cid));
    ResolvedEngineBindings rt{};
    rt.bound = true;
    rt.mp_role_flag_ptr = &f.role;
    rt.global_app_slot = &world;
    db.ready = 1;
    db.n_indexed_goods = 3;
    CountryCachePayload country{};
    MarketCachePayload market{};
    StateCachePayload state{};
    country.epoch = market.epoch = state.epoch = simulation_epoch(tlb, &world);
    country.country_id = cid;
    country.is_valid = market.is_valid = state.is_valid = market.has_exact_orders = 1;
    seqlock_publish_slot(cache.countries[cid], country);
    seqlock_publish_slot(cache.markets[0], market);
    seqlock_publish_slot(cache.states[0], state);
    PmTelemetryCounters counts{};
    bool allow = false;
    uint32_t checked = kInvalidHandle;
    const auto run = [&] {
        f.score = initial_score;
        return eval_pm_score_live_post(&f.call, rt, tlb, db, cache, lut, f.policy, true, false, true,
                                      &counts, [&](uint32_t id) { checked = id; return allow; });
    };
    check(run() == kPmDecUnchanged && f.score == initial_score && checked == cid &&
          counts.cand_supply_damps == 0, "denied candidate commit");
    allow = true;
    check(run() == kPmDecSupplyShortageDamp && f.score < initial_score &&
          counts.cand_supply_damps == 1, "accepted candidate commit counted once");
    f.call.args[6] = 0;
    allow = false;
    checked = kInvalidHandle;
    check(run() == kPmDecUnchanged && f.score == initial_score && checked == cid &&
          counts.active_starved_damps == 0, "denied active commit");
    allow = true;
    check(run() == kPmDecActiveStarvedDamp && f.score < initial_score &&
          counts.active_starved_damps == 1, "accepted active commit counted once");
}

void test_workforce() {
    Fixture f;
    clear_pm_catalog(lut);
    PageValidTlb tlb{};
    page_tlb_init(tlb);
    alignas(8) uint8_t good_db[0x90]{}, pop_db[0xff0]{}, type_db[0x90]{};
    alignas(8) uint8_t good[0x50]{}, pop[0x40]{}, type[0xb0]{}, group[0x50]{};
    alignas(8) uint8_t pm[2][0x5b0]{}, modifier[0x30]{}, bucket[kModNodeBucketStride]{};
    const uint8_t *goods[]{good}, *pops[]{pop}, *types[]{type}, *groups[]{group};
    const uint8_t *methods[]{pm[0], pm[1]}, *mods[]{modifier};
    auto put = [](uint8_t *dest, auto value) { std::memcpy(dest, &value, sizeof(value)); };
    auto items = [&](uint8_t *db, const uint8_t **entries) {
        put(db + kOffDbItemsPtr, entries);
        put(db + kOffDbItemsCount, int32_t{1});
    };
    items(good_db, goods);
    items(pop_db, pops);
    items(type_db, types);
    uint16_t ids[19]{};
    ids[9] = 100;
    put(pop_db + kOffPopsDbModIdsPtr, ids);
    put(pop_db + kOffPopsDbModIdsLen, int32_t{19});
    auto *key = pop + kOffEntryKeyStr;
    std::memcpy(key, "laborers", 8);
    put(key + 0x10, uint64_t{8});
    put(key + 0x18, uint64_t{15});
    char buf[64]{};
    check(rebuild_pm_read_std_string(tlb, key, buf, sizeof(buf)) && !std::strcmp(buf, "laborers"), "valid short string");
    put(key + 0x10, uint64_t{16});
    check(!rebuild_pm_read_std_string(tlb, key, buf, sizeof(buf)), "short string length exceeds capacity");
    put(key + 0x10, uint64_t{8});
    put(type + kOffBTypePmgsPtr, groups);
    put(type + kOffBTypePmgsCount, int32_t{1});
    put(group + kOffPmgPmsPtr, methods);
    put(group + kOffPmgPmsCount, int32_t{2});
    int64_t input = kFixedScale;
    put(pm[1] + kOffPmInputBundle + kOffBundleAmountsPtr, &input);
    put(pm[1] + kOffPmInputBundle + kOffBundleAmountsLen, int32_t{1});
    put(pm[1] + kOffPmInputBundle + kOffBundleBitset, uint64_t{1});
    put(pm[1] + kOffPmCompiledModsPtr, mods);
    put(modifier + kOffModNodeInline + kOffModNodeBucketsPtr, bucket);
    put(modifier + kOffModNodeInline + kOffModNodeCount, int32_t{1});
    bucket[4] = 1;
    put(bucket + 8, ids[9]);
    put(bucket + 16, -500 * kFixedScale);
    f.call.args[3] = reinterpret_cast<uintptr_t>(pm[1]);
    f.call.args[4] = reinterpret_cast<uintptr_t>(group);
    check(rebuild_pm_catalog_snapshot_from_dbs(tlb, good_db, pop_db, type_db, lut), "mock PM catalog");
    check(lut.pms[1].total_workforce_per_lvl == -500, "negative employment modifier");
    f.state.free_labor_ratio = 0.35f;
    f.goods[0].price_rel = 0.16f;
    check(f.run() == kPmDecLaborSavingDamp, "abundant labor with costly automation");
    f.state.free_labor_ratio = 0.01f;
    f.goods[0].price_rel = 0;
    check(f.run() == kPmDecAutomationBoost, "scarce labor with affordable automation");
    clear_pm_catalog(lut);
    put(modifier + kOffModNodeInline + kOffModNodeCount, int32_t{2});
    (void)rebuild_pm_catalog_snapshot_from_dbs(tlb, good_db, pop_db, type_db, lut);
    check(f.unchanged(), "truncated modifier list cannot affect automation");
    clear_pm_catalog(lut);
    put(modifier + kOffModNodeInline + kOffModNodeCount, int32_t{1});
    put(bucket + 16, INT64_MIN);
    (void)rebuild_pm_catalog_snapshot_from_dbs(tlb, good_db, pop_db, type_db, lut);
    check(f.unchanged(), "invalid modifier is not a negative employment change");
}

void test_bundle() {
    PageValidTlb tlb{};
    page_tlb_init(tlb);
    alignas(8) uint8_t hdr[0x30]{};
    PmGoodAmount amounts[kPmMaxSparseIo]{};
    uint8_t count = 0;
    auto decode = [&] { return rebuild_pm_decode_bundle(tlb, hdr, lut, amounts, count); };
    check(decode() && !count, "valid empty bundle");
    hdr[kOffBundleBitset] = 1;
    check(!decode(), "nonempty bundle with missing amounts");
    int64_t raw[kPmMaxSparseIo + 1]{};
    const auto *data = raw;
    std::memcpy(hdr + kOffBundleAmountsPtr, &data, sizeof(data));
    check(!decode(), "nonempty bundle with zero length");
    const int32_t length = kPmMaxSparseIo + 1;
    std::memcpy(hdr + kOffBundleAmountsLen, &length, sizeof(length));
    lut.goods_count = kPmMaxSparseIo + 1;
    for (uint32_t i = 0; i < lut.goods_count; ++i) {
        raw[i] = kFixedScale;
        lut.good_base_price[i] = 10;
    }
    hdr[kOffBundleBitset] = 0xff;
    check(decode() && count == kPmMaxSparseIo, "full input list");
    hdr[kOffBundleBitset + 1] = 1;
    check(!decode() && !count, "extra inputs must not be silently dropped");
    hdr[kOffBundleBitset + 1] = 2;
    check(!decode() && !count, "unknown input");
    hdr[kOffBundleBitset] = 1;
    hdr[kOffBundleBitset + 1] = 0;
    raw[0] = 1000000000LL;
    check(decode() && count == 1u, "large exact order");
    raw[0] += 1;
    check(!decode(), "ambiguous order after float rounding");
}
} // namespace

int main() {
    Fixture f;
    check(f.run() == kPmDecSupplyShortageDamp && f.score < initial_score, "new input shock");
    lut.pmgs[0].member_count = 3;
    lut.pms[2].input_count = 1;
    lut.pms[2].inputs[0] = {0, 0, 4, 20};
    check(f.unchanged(), "unknown current method: market may include 40 units already");
    lut.pms[0].input_count = 1;
    lut.pms[0].inputs[0] = lut.pms[2].inputs[0];
    check(f.unchanged(), "known 40 existing units: add only 10");
    lut.pms[0].input_count = lut.pms[2].input_count = 0;
    check(f.run() == kPmDecSupplyShortageDamp, "all alternatives use zero");

    lut.pms[1].output_count = 1;
    f.fail_good = 0;
    check(f.unchanged(), "missing input must not boost scarce output");
    f.fail_good = -1;
    f.goods[0].valid = 0;
    check(f.unchanged(), "invalid input snapshot");
    f.goods[0].valid = 1;
    f.goods[0].has_exact_orders = 0;
    check(f.unchanged(), "unavailable order volumes");
    f.goods[0].has_exact_orders = 1;
    lut.pms[1].input_count = 2;
    lut.pms[1].inputs[1] = {2, 0, 2, 20};
    f.fail_good = 2;
    check(f.unchanged(), "missing second input cancels pending penalty");
    f.call.args[6] = 0;
    f.goods[0].sell_orders = 0;
    check(f.unchanged(), "active method with incomplete inputs");
    f.fail_good = -1;
    check(f.run() == kPmDecActiveStarvedDamp, "confirmed active shortage");
    f.switch_role = 1;
    check(f.unchanged(), "host transition before active write");
    f.role = 0;
    f.switch_role = 2;
    f.call.args[6] = 1;
    check(f.unchanged(), "client transition before candidate write");
    f.switch_role = f.role = 0;
    lut.pmgs[0].member_lut_ids[1] = 2;
    check(f.unchanged(), "method outside group");
    lut.pmgs[0].member_count = 0;
    check(f.unchanged(), "partial group");
    test_bundle();
    test_score_bounds();
    test_workforce();
    test_live_commit();
    if (!failures) std::puts("PASS PM orders, existing demand and fallback");
    return failures ? 1 : 0;
}
