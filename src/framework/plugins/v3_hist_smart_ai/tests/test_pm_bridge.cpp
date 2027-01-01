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

    PmEvalDecisionKind run() {
        const PmSnapshotAdapter adapter{
            this,
            [](const void *, uint32_t, PmCountryView &out) noexcept {
                out = {1, 0, 0, 0, 1, 0.7f};
                return true;
            },
            [](const void *, uint32_t, PmStateView &out) noexcept {
                out = {1, 1, 0, 0, 1.0f, 0.08f, 1000, 1000};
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
        score = initial_score;
        return eval_pm_score_with_adapter(&call, lut, adapter, default_pm_policy_params(), true, true);
    }

    bool unchanged() { return run() == kPmDecUnchanged && score == initial_score; }
};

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
    if (!failures) std::puts("PASS PM orders, existing demand and fallback");
    return failures ? 1 : 0;
}
