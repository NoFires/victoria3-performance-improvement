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
    meta.epoch = meta.country_cap = 1;
    uint32_t mode = 1;
    tlb.controls = {&mode, 1};
    meta.country_slots = slot;
    put(slot + 8, country);
    put(country + 0xB1C, 2u);
    put(country + 0xB94, 7);
    CountryCachePayload cc{};
    check(get_country_snapshot(bindings, tlb, catalog, cache, 1, 0, true, cc) &&
          cc.is_human && cc.market_id == 2 && cc.budget.gov_queue_len == 7, "human budget");
    mode = 0;
    check(get_country_snapshot(bindings, tlb, catalog, cache, 1, 0, false, cc) &&
          !cc.is_human, "player left country this week");
    mode = 2;
    check(get_country_snapshot(bindings, tlb, catalog, cache, 1, 0, false, cc) &&
          cc.is_human, "player took country this week");
    tlb.controls.count = 0;
    check(!get_country_snapshot(bindings, tlb, catalog, cache, 1, 0, false, cc), "no controller entry");
    MarketCachePayload mc{};
    StateCachePayload st{};
    mc.epoch = st.epoch = mc.is_valid = st.is_valid = 1;
    seqlock_publish_slot(cache.markets[0], mc);
    seqlock_publish_slot(cache.states[0], st);
    check(get_state_snapshot(bindings, tlb, catalog, cache, 1, 0, false, st), "current epoch hit");
    page_tlb_advance_epoch(tlb);
    check(!get_state_snapshot(bindings, tlb, catalog, cache, 1, 0, false, st), "invalidated caller epoch");
    check(!get_market_snapshot(bindings, tlb, catalog, cache, 2, 0, false, mc), "expired read-only market");
    check(!get_state_snapshot(bindings, tlb, catalog, cache, 2, 0, false, st), "expired read-only state");
    check(!get_country_snapshot(bindings, tlb, catalog, cache, 2, 0, true, cc), "failed country refresh");
    const auto count = cache.refresh_count;
    check(!get_country_snapshot(bindings, tlb, catalog, cache, 2, 0, true, cc) &&
          count == cache.refresh_count, "negative cache replaces expired entry");
    meta.epoch = page_tlb_advance_epoch(tlb);
    mode = 0;
    tlb.controls.count = meta.country_cap = 1;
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
          seqlock_read_slot(cache.states[0], st) && st.epoch == 1,
          "invalidation during refresh must not publish a result");
}

void test_clock() {
    page_tlb_init(tlb);
    alignas(8) uint8_t app[0x610]{}, logic[0x128]{}, replacement[0x128]{};
    const void *app_ptr = app;
    put(app + 0x608, logic);
    put(logic + 8, 169);
    put(logic + 0x120, app);
    uint32_t mode = 0;
    put(logic + 0xE0, &mode);
    put(logic + 0xEC, 1u);
    ResolvedEngineBindings rt{};
    rt.global_app_slot = &app_ptr;
    check(live_country_allowed(rt, 0, true), "AI controller");
    mode = 1;
    check(!live_country_allowed(rt, 0, true) && live_country_allowed(rt, 0, false), "human before write");
    check(!live_country_allowed(rt, 1, false), "country beyond control table");
    put(logic + 0xEC, 0u);
    check(!live_country_allowed(rt, 0, false), "empty control table");
    const auto original = simulation_epoch(tlb, &app_ptr);
    put(logic + 0x120, uintptr_t{0});
    check(!simulation_epoch(tlb, &app_ptr), "missing world");
    put(logic + 0x120, app);
    const auto restored = simulation_epoch(tlb, &app_ptr);
    check(restored > original, "world address reused after unload");
    std::memcpy(replacement, logic, sizeof(logic));
    put(app + 0x608, replacement);
    check(simulation_epoch(tlb, &app_ptr) > restored, "world address reused by different session");
    SimulationClock delayed{};
    const auto revision = tlb.clock_revision;
    check(read_simulation_clock(&app_ptr, delayed), "captured old sample");
    put(replacement + 8, 336);
    const auto next_week = simulation_epoch(tlb, &app_ptr);
    check(!publish_clock(tlb, revision, delayed) && simulation_epoch(tlb, &app_ptr) == next_week,
          "late sample must not imitate a rewind");

    uint64_t budgets[kCountryCacheSlots]{};
    check(hot_check_queue_unblock_cooldown(budgets, 1, 5, 0, 1), "first queue attempt");
    check(!hot_check_queue_unblock_cooldown(budgets, 1, 4, 0, 1), "late worker cannot rewind budget");
    check(!hot_check_queue_unblock_cooldown(budgets, 1, 5, 0, 1), "new week budget retained");
}

void test_budget() {
    alignas(8) uint8_t budget[0xED0]{};
    CountryCachePayload cc{};
    BudgetSnapshot out{};
    put(budget + 0xA78, INT64_MAX);
    put(budget + 0xA80, int64_t{1});
    check(!hot_read_budget_from_arg(budget, cc, out), "expense overflow");
    std::memset(budget, 0, sizeof(budget));
    put(budget + 0xB28, INT64_MIN);
    put(budget + 0xB60, int64_t{-1});
    check(!hot_read_budget_from_arg(budget, cc, out), "transfer underflow");
    put(budget + 0xB28, INT64_MAX / 100);
    check(!hot_read_budget_from_arg(budget, cc, out), "percentage outside supported range");
    put(budget + 0xB28, int64_t{1000});
    check(hot_read_budget_from_arg(budget, cc, out) && out.reg_income_100k == 1000 &&
          out.tot_income_100k == 999, "valid transfer");
    out.tot_income_100k = 0;
    out.tot_expenses_100k = INT64_MAX;
    check(!eval_healthy_budget_override(0, out), "cannot unlock overflowing budget");
}

struct ColdRead {
    HANDLE rebuilding, release, waiting;
    LONG builds;
    bool read() {
        StateCachePayload out{};
        return get_snapshot(tlb, cache, cache.states[1], &StateCachePayload::state_id, 1, 1, true, out,
            [&](StateCachePayload &next) {
                InterlockedIncrement(&builds);
                SetEvent(rebuilding);
                if (WaitForSingleObject(release, 5000) != WAIT_OBJECT_0) return false;
                next = {};
                next.epoch = next.state_id = next.is_valid = 1;
                next.market_access = 0.75f;
                return true;
            }) && out.state_id == 1 && out.market_access == 0.75f;
    }
};

DWORD WINAPI read_cold(void *arg) {
    auto &c = *static_cast<ColdRead *>(arg);
    SetEvent(c.waiting);
    return c.read() ? 0 : 1;
}

void test_cold_read() {
    page_tlb_init(tlb);
    clear_sim_cache(cache);
    ColdRead c{CreateEventW(nullptr, TRUE, FALSE, nullptr), CreateEventW(nullptr, TRUE, FALSE, nullptr),
               CreateEventW(nullptr, FALSE, FALSE, nullptr), 0};
    HANDLE writer = CreateThread(nullptr, 0, read_cold, &c, 0, nullptr);
    check(WaitForSingleObject(c.rebuilding, 5000) == WAIT_OBJECT_0, "rebuild started");
    ResetEvent(c.waiting);
    StateCachePayload out{};
    check(!get_state_snapshot(bindings, tlb, catalog, cache, 1, 1, false, out) &&
          WaitForSingleObject(writer, 0) == WAIT_TIMEOUT, "read-only miss returns while writer is blocked");
    HANDLE reader = CreateThread(nullptr, 0, read_cold, &c, 0, nullptr);
    check(WaitForSingleObject(c.waiting, 5000) == WAIT_OBJECT_0, "second reader started");
    check(WaitForSingleObject(reader, 100) == WAIT_TIMEOUT, "refreshable reader must wait");
    SetEvent(c.release);
    HANDLE threads[] = {writer, reader};
    for (HANDLE t : threads) {
        DWORD code;
        check(WaitForSingleObject(t, 5000) == WAIT_OBJECT_0 && GetExitCodeThread(t, &code) && code == 0,
              "both cold readers receive a snapshot");
        CloseHandle(t);
    }
    check(c.builds == 1, "build once");
    CloseHandle(c.waiting);
    CloseHandle(c.release);
    CloseHandle(c.rebuilding);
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
    test_clock();
    test_budget();
    test_cold_read();
    test_concurrent_publish();
    return failures != 0;
}
