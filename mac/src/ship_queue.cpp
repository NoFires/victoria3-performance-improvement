#include "features.hpp"
#include "runtime.hpp"
#include "ship_queue.hpp"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>

namespace v3mac::ship_queue {
namespace {

struct Allocator {
    struct Table {
        void* reserved[2];
        void* (*allocate)(Allocator*, std::size_t bytes, std::size_t align);
        void (*release)(Allocator*, void* data);
    };
    const Table* table;
};
struct PairArray {  // CPdxArray<SPredictedConstructionSpeedData, int>
    Pair* data;
    std::int32_t capacity, size;
    Allocator* allocator;
};
struct SpeedCalculator {  // CMilitaryShipConstructionSpeedCalculator
    const void* country;
    std::int64_t cap_modifier;
};

using Progress = void (*)(const void* queue, PairArray* out);
using Consume = void (*)(const void* queue, const void* building, void* pool, void* supply_pool);
using Refresh = void (*)(void* buildings, const void* country);

const void* (*lookup_country)(const std::uint32_t* ref);
bool (*cheat_enabled)(int type);
std::int64_t (*military_construction)(const void* country, void* text);
std::int64_t (*maintenance_demand)(const void* country, void* text);
std::int64_t (*efficiency)(const void* item);
std::int64_t (*progress_cap)(const SpeedCalculator* self, const void* item);
Pair (*predict)(std::int64_t cap, std::int64_t remaining, std::int64_t budget, std::int64_t efficiency);
const void* (*lookup_template)(const std::uint32_t* ref);
void (*add_goods)(void* pool, const void* goods, std::int64_t amount);
Consume consume_target, native_consume;
Progress progress_target, native_progress;
Refresh refresh_target, native_refresh;

std::uint64_t shadow = 0;  // compare every Nth call with the native result; 0 = never
thread_local int depth = 0;
thread_local Memo memo;
thread_local bool busy = false;
thread_local bool collecting = false, reached = false;  // on_consume wants the plan, not the output
thread_local bool checking = false;
thread_local std::uint64_t turn = 0;
std::atomic<std::uint64_t> calls, reused, fallback, checked, mismatched, refreshes, grouped, in_order, group_checked, group_mismatched;
std::atomic<std::int32_t> longest;

// Modifier storage: 0x18-byte robin-hood entries, 16-bit FNV-1a keys, value at +0x10.
std::int64_t modifier(const void* table, std::uint16_t key) {
    const auto* entry = read<const std::uint8_t*>(table, 0x10);
    const std::uint32_t hash = (((0x811c9dc5u ^ (key & 0xff)) * 0x01000193u) ^ (key >> 8)) * 0x01000193u;
    entry += static_cast<std::size_t>(hash & read<std::uint32_t>(table, 0x1c)) * 0x18;
    for (std::uint8_t distance = 1; entry[4] >= distance; ++distance, entry += 0x18)
        if (read<std::uint16_t>(entry, 8) == key) return read<std::int64_t>(entry, 0x10);
    return *at<const std::int64_t*>(0x105e45d78);
}

void append(PairArray* out, const std::vector<Pair>& pairs) {
    const auto n = static_cast<std::int32_t>(pairs.size());
    if (!n) return;
    if (out->capacity - out->size < n) {
        const std::int32_t capacity = std::max(out->size + n, static_cast<std::int32_t>(out->capacity * 1.5f));
        auto* data = static_cast<Pair*>(out->allocator->table->allocate(
            out->allocator, static_cast<std::size_t>(capacity) * sizeof(Pair), alignof(Pair)));
        if (out->size) std::memcpy(data, out->data, static_cast<std::size_t>(out->size) * sizeof(Pair));
        out->allocator->table->release(out->allocator, out->data);
        out->data = data;
        out->capacity = capacity;
    }
    std::memcpy(out->data + out->size, pairs.data(), pairs.size() * sizeof(Pair));
    out->size += n;
}

void on_progress(const void* queue, PairArray* out) {
    if (read<std::uint8_t>(queue, 0x54) & 1) return;  // same early exit as the native entry
    const auto count = read<std::int32_t>(queue, 0x1c);
    const auto ref = read<std::uint32_t>(queue, 0x50);
    const void* country = lookup_country(&ref);
    if (busy || multiplayer() || !country || cheat_enabled(1) || count < 0 || static_cast<std::size_t>(count) > kMaxQueue) {
        fallback.fetch_add(1, std::memory_order_relaxed);
        return native_progress(queue, out);
    }
    busy = true;
    calls.fetch_add(1, std::memory_order_relaxed);
    if (count > longest.load(std::memory_order_relaxed)) longest.store(count, std::memory_order_relaxed);
    const auto construction = military_construction(country, nullptr);
    const auto demand = maintenance_demand(country, nullptr);
    const auto budget = std::max<std::int64_t>(0, static_cast<std::int64_t>(
        static_cast<std::uint64_t>(construction) - static_cast<std::uint64_t>(demand)));
    const auto* entries = read<const void* const*>(queue, 0x10);
    if (memo.matches(queue, entries, count, budget)) {
        reused.fetch_add(1, std::memory_order_relaxed);
    } else {
        thread_local const auto seen = std::make_unique<Seen>();
        const SpeedCalculator calculator{country, modifier(read<const void*>(country, 0x9b0), *at<const std::uint16_t*>(0x106c73e94))};
        progress(*seen, entries, count, budget, memo.pairs, [&](const void* item, std::int64_t left) {
            const auto e = efficiency(item);
            return predict(progress_cap(&calculator, item), read<std::int64_t>(item, 0x48), left, e);
        });
        memo.queue = queue;
        memo.entries = entries;
        memo.count = count;
        memo.budget = budget;
        memo.valid = depth > 0;
        memo.needs_valid = false;
    }
    busy = false;
    if (collecting) {
        reached = true;
        if (!checking) return;  // the caller sees an empty plan and skips its per-entry loop
    } else if (!shadow || ++turn % shadow) {
        return append(out, memo.pairs);
    }
    const auto before = out->size;
    native_progress(queue, out);
    checked.fetch_add(1, std::memory_order_relaxed);
    const auto n = static_cast<std::size_t>(out->size - before);
    if (n != memo.pairs.size() || std::memcmp(out->data + before, memo.pairs.data(), n * sizeof(Pair)))
        if (mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
            log("ship_queue MISMATCH count=%d native=%zu ours=%zu", count, n, memo.pairs.size());
}

template<class Visit>
void each_batch(const void* const* entries, Visit visit) {
    for (std::size_t i = 0; i < memo.pairs.size(); ++i) {
        const auto* item = static_cast<const std::uint8_t*>(entries[i]);
        const bool custom = item[0x54] == 2;  // these entries carry their own cost list
        const auto* source = custom ? item : static_cast<const std::uint8_t*>(
            lookup_template(reinterpret_cast<const std::uint32_t*>(item + 0x3c)));
        const auto cost = read<std::int64_t>(source, 0x28);
        if (cost >= 1 && memo.pairs[i].used) visit(source + (custom ? 0x10 : 0x30), fixed::div(memo.pairs[i].used, cost));
    }
}

template<class Visit>
void each_good(const void* list, Visit visit) {
    const auto* row = read<const std::uint8_t*>(list, 0);
    for (auto n = read<std::int32_t>(list, 0xc); n > 0; --n, row += 0x28)
        visit(read<const void*>(row, 0), read<std::int64_t>(row, 8));
}

void add_in_order(void* pool, const void* goods, std::int64_t share) {
    each_batch(static_cast<const void* const*>(memo.entries), [&](const void* list, std::int64_t ratio) {
        each_good(list, [&](const void* good, std::int64_t amount) {
            if (good == goods) add_goods(pool, good, fixed::mul(fixed::mul(ratio, amount), share));
        });
    });
}

void group_needs(const void* const* entries) {
    memo.needs.clear();
    each_batch(entries, [](const void* list, std::int64_t ratio) { memo.needs.add(list, ratio); });
    memo.needs.finish([](const void* list, auto visit) { each_good(list, visit); });
    memo.needs_valid = true;
}

std::int64_t stock(const void* pool, std::int32_t good) {
    return good < read<std::int32_t>(pool, 0x14) ? read<const std::int64_t*>(pool, 8)[good] : 0;
}

void on_consume(const void* queue, const void* building, void* pool, void* supply_pool) {
    if (!depth || collecting || pool == supply_pool)
        return native_consume(queue, building, pool, supply_pool);
    std::vector<std::int64_t> before;
    const auto details = read<std::int32_t>(pool, 0x3c);
    checking = shadow && !(++turn % shadow);
    if (checking)
        for (std::int32_t i = 0; i < 512; ++i) before.push_back(stock(pool, i));
    collecting = true;
    reached = false;
    native_consume(queue, building, pool, supply_pool);
    collecting = false;
    if (!reached || !memo.valid) return;
    if (!memo.needs_valid) group_needs(static_cast<const void* const*>(memo.entries));
    const auto key = *at<const std::uint16_t*>(0x106c65e50);
    const auto ref = read<std::uint32_t>(queue, 0x50);
    const auto whole = modifier(read<const void*>(lookup_country(&ref), 0x9b0), key);
    const auto own = modifier(read<const void*>(read<const void*>(building, 0x270), 0x30), key);
    const auto share = fixed::div(own, whole);  // native only reaches the plan when both are positive
    grouped.fetch_add(1, std::memory_order_relaxed);
    if (!checking)
        return memo.needs.scale(share, [&](const void* goods, std::int64_t least, std::int64_t total) {
            // CGoodsPool drops a good's detail row (+0x30, 32 bytes each) when its amount passes
            // through exactly zero. One combined addition is only equivalent if that cannot happen.
            if (!details || (least >= 0 && stock(pool, read<std::int32_t>(goods, 8)) >= 0)) return add_goods(pool, goods, total);
            in_order.fetch_add(1, std::memory_order_relaxed);
            add_in_order(pool, goods, share);
        });
    if (read<std::int32_t>(pool, 0x3c) != details) log("ship_goods detail rows changed %d -> %d", details, read<std::int32_t>(pool, 0x3c));
    memo.needs.scale(share, [&](const void* goods, std::int64_t, std::int64_t total) {
        const auto good = read<std::int32_t>(goods, 8);
        if (good >= 0 && good < 512) before[static_cast<std::size_t>(good)] += total;
    });
    group_checked.fetch_add(1, std::memory_order_relaxed);
    for (std::int32_t i = 0; i < 512; ++i)
        if (stock(pool, i) != before[static_cast<std::size_t>(i)]) {
            if (group_mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
                log("ship_goods MISMATCH good=%d native=%lld ours=%lld", i, stock(pool, i), before[static_cast<std::size_t>(i)]);
            break;
        }
}

void on_refresh(void* buildings, const void* country) {
    if (multiplayer()) return native_refresh(buildings, country);  // depth stays 0: on_consume is native too
    refreshes.fetch_add(1, std::memory_order_relaxed);
    struct Scope {
        Scope() { if (!depth++) memo.valid = false; }
        ~Scope() { if (!--depth) memo.valid = false; }
    } scope;
    native_refresh(buildings, country);
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    const char* every = std::getenv("V3PERF_SHADOW");
    shadow = every ? std::strtoull(every, nullptr, 10) : 0;
    const auto want = [&](const char* name, auto& out) { symbols.push_back({name, reinterpret_cast<void**>(&out)}); };
    want("__ZNK7TPdxRefI8CCountryE6LookupEv", lookup_country);
    want("__ZN7NCheats9IsEnabledE10ECheatType", cheat_enabled);
    want("__ZN6NShips24CalcMilitaryConstructionERK8CCountryP7CString", military_construction);
    want("__ZN6NShips29CalcMilitaryMaintenanceDemandERK8CCountryP7CString", maintenance_demand);
    want("__ZNK17CShipConstruction13GetEfficiencyEv", efficiency);
    want("__ZN40CMilitaryShipConstructionSpeedCalculator24CalcEffectiveProgressCapERK17CShipConstruction", progress_cap);
    want("__ZN18CConstructionQueue28PredictConstructionSpeedDataE11CFixedPointS0_S0_S0_", predict);
    want("__ZNK7TPdxRefI20CShipTemplateVersionE6LookupEv", lookup_template);
    want("__ZN10CGoodsPool3AddERK6CGoods11CFixedPoint", add_goods);
    want("__ZN12_GLOBAL__N_132CalcConstructionConsumptionGoodsERK22CShipConstructionQueueRK9CBuildingR10CGoodsPoolS7_", consume_target);
    hooks.push_back({&consume_target, reinterpret_cast<void*>(on_consume), reinterpret_cast<void**>(&native_consume)});
    want("__ZN6NShips32CalcMilitaryConstructionProgressERK22CShipConstructionQueueR9CPdxArrayI31SPredictedConstructionSpeedDataiE", progress_target);
    want("__ZN12_GLOBAL__N_137UpdateShipConstructionBuildingsBudgetER16CBuildingManagerRK8CCountry", refresh_target);
    hooks.push_back({&progress_target, reinterpret_cast<void*>(on_progress), reinterpret_cast<void**>(&native_progress)});
    hooks.push_back({&refresh_target, reinterpret_cast<void*>(on_refresh), reinterpret_cast<void**>(&native_refresh)});
}

void report() {
    log("ship_goods grouped=%llu in_order=%llu checked=%llu mismatched=%llu", grouped.load(), in_order.load(), group_checked.load(), group_mismatched.load());
    log("ship_queue calls=%llu reused=%llu refreshes=%llu fallback=%llu longest=%d checked=%llu mismatched=%llu multiplayer=%d",
        calls.load(), reused.load(), refreshes.load(), fallback.load(), longest.load(), checked.load(), mismatched.load(), multiplayer());
}

} // namespace v3mac::ship_queue
