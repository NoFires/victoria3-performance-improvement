// SPDX-License-Identifier: MIT
#include "../native/v3ai_engine_bridge.hpp"
#include <cstdio>

using namespace v3ai;

namespace {
EngineSimCache cache{};
EngineDbCatalog catalog{};
ResolvedEngineBindings bindings{};
PageValidTlb tlb{};
int failures = 0;

void check(bool ok, const char *what) {
    if (!ok) {
        std::fprintf(stderr, "failed: %s\n", what);
        ++failures;
    }
}

template<class T>
void put(uint8_t *dst, T value) {
    std::memcpy(dst, &value, sizeof(value));
}

void test_orders() {
    alignas(8) uint8_t market[0x278]{}, state[0x1DD0]{};
    alignas(8) uint8_t slot[16]{};
    auto &meta = cache.refresh_meta;
    meta.epoch = 1;
    MarketCachePayload mc{};
    StateCachePayload st{};
    check(!rebuild_market_snapshot_entry(bindings, tlb, catalog, cache, 1, 0, mc), "missing market pool");
    check(!get_market_snapshot(bindings, tlb, catalog, cache, 1, kInvalidHandle, true, mc), "invalid market");
    meta.market_slots = meta.state_slots = slot;
    meta.market_cap = meta.state_cap = 1;
    put(slot + 8, market);
    auto *sell = market + 0x228;
    put(sell + 0x14, 1);
    put(sell + 0x20, uint64_t{1});
    check(!rebuild_market_snapshot_entry(bindings, tlb, catalog, cache, 1, 0, mc), "missing sell array");
    int64_t amount = 3 * kFixedScale;
    put(sell + 8, &amount);
    check(rebuild_market_snapshot_entry(bindings, tlb, catalog, cache, 1, 0, mc) &&
          mc.has_exact_orders && mc.good_sell_units[0] == 3.0f, "readable sell array");
    put(sell + 0x20, uint64_t{2});
    check(!rebuild_market_snapshot_entry(bindings, tlb, catalog, cache, 1, 0, mc), "set bit outside capacity");
    int64_t sparse[kMaxGoodsCatalog]{};
    sparse[127] = 7 * kFixedScale;
    put(sell + 8, sparse);
    put(sell + 0x14, 128);
    put(sell + 0x20, uint64_t{0});
    put(sell + 0x28, uint64_t{1} << 63);
    check(rebuild_market_snapshot_entry(bindings, tlb, catalog, cache, 1, 0, mc) &&
          mc.good_sell_units[127] == 7.0f, "last bit of order map");
    put(slot + 8, state);
    catalog.idx_electricity = 0;
    auto *buy = state + 0x80;
    put(buy + 0x14, 1);
    put(buy + 0x20, uint64_t{1});
    put(buy + 8, uintptr_t{1});
    check(!rebuild_state_snapshot_entry(bindings, tlb, catalog, cache, 1, 0, st), "unreadable local orders");
    put(buy + 0x20, uint64_t{0});
    check(rebuild_state_snapshot_entry(bindings, tlb, catalog, cache, 1, 0, st) &&
          st.has_local_orders && st.local_elec_buy == 0.0f, "empty local orders");
    put(buy + 0x14, -1);
    check(!rebuild_state_snapshot_entry(bindings, tlb, catalog, cache, 1, 0, st), "negative order count");
}

void test_epoch() {
    clear_sim_cache(cache);
    alignas(8) uint8_t country[0x24E2]{}, slot[16]{};
    auto &meta = cache.refresh_meta;
    meta.epoch = meta.ctrl_cap = meta.country_cap = 1;
    meta.ctrl_valid = true;
    meta.ctrl_human_flags[0] = 1;
    meta.country_slots = slot;
    put(slot + 8, country);
    put(country + 0xB1C, 2u);
    put(country + 0xB94, 7);
    CountryCachePayload cc{};
    check(get_country_snapshot(bindings, tlb, catalog, cache, 1, 0, true, cc) &&
          cc.is_human && cc.market_id == 2 && cc.budget.gov_queue_len == 7, "human budget");
    MarketCachePayload mc{};
    StateCachePayload st{};
    mc.epoch = st.epoch = mc.is_valid = st.is_valid = 1;
    seqlock_publish_slot(cache.markets[0], mc);
    seqlock_publish_slot(cache.states[0], st);
    check(get_state_snapshot(bindings, tlb, catalog, cache, 1, 0, false, st), "current epoch hit");
    mark_state_coastal(cache, 0, 1);
    check(is_state_known_coastal(cache, 0, 1), "current coastal state");
    page_tlb_advance_epoch(tlb);
    check(!is_state_known_coastal(cache, 0, 2), "same state ID in another epoch");
    check(!get_state_snapshot(bindings, tlb, catalog, cache, 1, 0, false, st), "invalidated caller epoch");
    check(!get_market_snapshot(bindings, tlb, catalog, cache, 2, 0, false, mc), "expired read-only market");
    cache.refresh_lock = 1;
    check(!get_state_snapshot(bindings, tlb, catalog, cache, 2, 0, true, st), "busy expired state");
    cache.refresh_lock = 0;
    check(!get_country_snapshot(bindings, tlb, catalog, cache, 2, 0, true, cc), "failed country refresh");
    const auto count = cache.refresh_count;
    check(!get_country_snapshot(bindings, tlb, catalog, cache, 2, 0, true, cc) &&
          count == cache.refresh_count, "negative cache replaces expired entry");
    meta.epoch = page_tlb_advance_epoch(tlb);
    meta.ctrl_valid = true;
    meta.ctrl_cap = meta.country_cap = 1;
    meta.country_slots = slot;
    check(get_country_snapshot(bindings, tlb, catalog, cache, 3, 0, true, cc) &&
          !cc.is_human && cc.inst_epoch == 3, "new generation replaces cached failure");
    cc.gov_ig_mask = 0x7f;
    seqlock_publish_slot(cache.countries[0], cc);
    meta.epoch = page_tlb_advance_epoch(tlb);
    check(get_country_snapshot(bindings, tlb, catalog, cache, 4, 0, true, cc) &&
          !cc.gov_ig_mask && cc.inst_epoch == 4, "same country ID must not inherit institutions");
    const auto rebuild = [](StateCachePayload &next) {
        next = {};
        next.epoch = 4;
        next.is_valid = 1;
        page_tlb_advance_epoch(tlb);
        return true;
    };
    check(!get_snapshot(tlb, cache, cache.states[0], &StateCachePayload::state_id, 4, 0, true, st, rebuild) &&
          seqlock_read_slot(cache.states[0], st) && st.epoch == 1 && !cache.refresh_lock,
          "invalidation during refresh must not publish a result");
}

DWORD WINAPI publish_markets(void *) {
    MarketCachePayload mc{};
    for (uint32_t i = 1; i <= 50000; ++i) {
        mc.epoch = mc.market_id = i;
        mc.good_sell_units[kMaxGoodsCatalog - 1] = static_cast<float>(i);
        seqlock_publish_slot(cache.markets[0], mc);
    }
    return 0;
}

void test_concurrent_publish() {
    clear_sim_cache(cache);
    HANDLE thread = CreateThread(nullptr, 0, publish_markets, nullptr, 0, nullptr);
    check(thread != nullptr, "writer creation");
    if (!thread) return;
    MarketCachePayload mc{};
    for (int i = 0; i < 50000; ++i) {
        if (!seqlock_read_slot(cache.markets[0], mc)) continue;
        check(mc.market_id == mc.epoch && mc.good_sell_units[kMaxGoodsCatalog - 1] == mc.epoch,
              "torn market record");
    }
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    check(seqlock_read_slot(cache.markets[0], mc) && mc.epoch == 50000, "final publication");
}
}

int main() {
    page_tlb_init(tlb);
    clear_db_catalog(catalog);
    test_orders();
    test_epoch();
    test_concurrent_publish();
    return failures != 0;
}
