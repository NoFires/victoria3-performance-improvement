#include "market_rows.hpp"
#include "state_trades_fast.hpp"
#include "../scheduling/session_reset.hpp"
#ifdef V3_PROFILE
#include "../diag/mp_gui_diag.hpp"
#endif

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <type_traits>
#include <vector>

namespace st = v3::state_trades_fast;

static void test_gates() {
    const int dummy = 0;
    const void* p = &dummy;
    std::int64_t out = 0;

    for (std::uint8_t role : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}}) {
        assert(st::gate_941960(true, role, st::kRet941960SiteA, p, p));
        assert(st::gate_941960(true, role, st::kRet941960SiteB, p, p));
        assert(st::gate_dd6260(true, role, st::kRetDd6260Site, p, &out, p));
    }
    assert(!st::gate_941960(false, 0, st::kRet941960SiteA, p, p));
    assert(!st::gate_941960(true, 3, st::kRet941960SiteA, p, p));
    assert(!st::gate_941960(true, 255, st::kRet941960SiteA, p, p));
    assert(!st::gate_941960(true, 0, 0xdd6ba2u, p, p));
    assert(!st::gate_941960(true, 0, st::kRetDd6260Site, p, p));
    assert(!st::gate_941960(true, 0, st::kRet941960SiteA, nullptr, p));
    assert(!st::gate_941960(true, 0, st::kRet941960SiteA, p, nullptr));

    assert(!st::gate_dd6260(false, 0, st::kRetDd6260Site, p, &out, p));
    assert(!st::gate_dd6260(true, 3, st::kRetDd6260Site, p, &out, p));
    assert(!st::gate_dd6260(true, 255, st::kRetDd6260Site, p, &out, p));
    assert(!st::gate_dd6260(true, 0, st::kRet941960SiteA, p, &out, p));
    assert(!st::gate_dd6260(true, 0, st::kRetDd6260Site, nullptr, &out, p));
    assert(!st::gate_dd6260(true, 0, st::kRetDd6260Site, p, nullptr, p));
    assert(!st::gate_dd6260(true, 0, st::kRetDd6260Site, p, &out, nullptr));
}

static void test_epoch_invalidation() {
    st::ScopeState scope;
    st::PairCache<std::uint8_t, st::kBoolCacheSlots> bool_cache;
    st::PairCache<std::int64_t, st::kValueCacheSlots> val_cache;

    const void* a = reinterpret_cast<const void*>(0x10000100ULL);
    const void* b = reinterpret_cast<const void*>(0x20000200ULL);
    const void* c = reinterpret_cast<const void*>(0x30000300ULL);

    assert(!scope.active());
    const std::uint64_t e0 = scope.epoch();
    assert(e0 == 1);

    bool_cache.store(0, a, b, 1);
    std::uint8_t bv = 9;
    assert(!bool_cache.lookup(0, a, b, bv));

    {
        st::ScopeGuard g1(scope);
        assert(scope.active());
        const std::uint64_t e1 = scope.epoch();
        assert(e1 == e0 + 1);

        bool_cache.store(e1, a, b, 1);
        val_cache.store(e1, a, c, -1234567890123LL);

        assert(bool_cache.lookup(e1, a, b, bv) && bv == 1);
        assert(!bool_cache.lookup(e1, b, a, bv));

        std::int64_t vv = 0;
        assert(val_cache.lookup(e1, a, c, vv) && vv == -1234567890123LL);
        assert(!val_cache.lookup(e1, c, a, vv));

        {
            st::ScopeGuard g2(scope);
            assert(scope.active());
            const std::uint64_t e2 = scope.epoch();
            assert(e2 == e1 + 1);
            assert(!bool_cache.lookup(e2, a, b, bv));
            assert(!val_cache.lookup(e2, a, c, vv));
            bool_cache.store(e2, a, b, 0);
            assert(bool_cache.lookup(e2, a, b, bv) && bv == 0);
        }
        assert(scope.active());
        assert(scope.epoch() == e1 + 2);
        assert(!bool_cache.lookup(scope.epoch(), a, b, bv));
    }

    assert(!scope.active());
    assert(scope.epoch() == e0 + 4);
    assert(!bool_cache.lookup(scope.epoch(), a, b, bv));
}

static void test_role_during_trade() {
    st::ScopeState scope;
    st::PairCache<std::int64_t, 4> cache;
    std::int64_t out = 0;
    auto query = [&](std::uint8_t role, std::int64_t native) {
        if (st::gate_dd6260(scope.usable(role), role, st::kRetDd6260Site, &scope, &out, &cache)) {
            if (cache.lookup(scope.epoch(), &scope, &cache, out)) return out;
            cache.store(scope.epoch(), &scope, &cache, native);
        }
        return native;
    };
    for (std::uint8_t base_role : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}}) {
        {
            st::ScopeGuard batch(scope, base_role);
            assert(scope.active());
            assert(query(base_role, 1) == 1 && query(base_role, 2) == 1);
            {
                st::ScopeGuard same_nested(scope, base_role);
                assert(scope.active());
            }
            assert(scope.active());
        }
        for (std::uint8_t other : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}, std::uint8_t{255}}) {
            if (other == base_role) continue;
            {
                st::ScopeGuard batch(scope, base_role);
                assert(query(base_role, 1) == 1 && query(base_role, 2) == 1);
                std::thread worker([&] { assert(query(other, 3) == 3); });
                worker.join();
                assert(!scope.active());
                assert(query(base_role, 4) == 4);
                st::ScopeGuard nested(scope, base_role);
                assert(!scope.active());
            }
            {
                st::ScopeGuard batch(scope, base_role);
                assert(scope.active());
                st::ScopeGuard switch_nested(scope, other);
                assert(!scope.active());
                assert(!scope.usable(base_role));
            }
        }
    }
    for (std::uint8_t invalid : {std::uint8_t{3}, std::uint8_t{255}}) {
        st::ScopeGuard bad(scope, invalid);
        assert(!scope.active());
        for (std::uint8_t r : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}, std::uint8_t{255}}) {
            assert(!scope.usable(r));
        }
    }
}

#ifdef V3_PROFILE
static void test_week_review() {
    using namespace v3::mp_gui_diag;
    WeekTaskWindow window;
    window.image_size = 0x6000000;
    auto cpu = [](std::uint64_t&, std::uint64_t&) noexcept { return true; };
    st::ScopeState scope;
    st::ReviewRound round;
    st::PairCache<std::int64_t, 4> cache;
    int state{}, good{};
    std::uint64_t clock = 10;
    for (unsigned role : {1u, 2u}) {
        window.begin(0, 73, cpu);
        window.time(73, kWeekCpuKeys[0], [&] {
            assert(window.owner.load() == 0);
            st::ScopeGuard guard(scope);
            round.begin(scope, role, 900);
            const auto epoch = round.ticket(scope, role, 900);
            assert(epoch == scope.epoch());
            assert(st::compare(cache, epoch, &state, &good, std::int64_t{3}) == st::Match::cold);
            assert(st::compare(cache, epoch, &state, &good, std::int64_t{3}) == st::Match::equal);
            assert(st::compare(cache, epoch, &state, &good, std::int64_t{4}) == st::Match::different);
            assert(!round.ticket(scope, 0, 900));
            assert(!round.ticket(scope, role, 900));
        }, [&] { return ++clock; });
        assert(window.count == 1 && !window.lost && window.cpu[0].calls == 1);
    }
    st::ScopeGuard guard(scope);
    for (std::uint64_t token : {std::uint64_t{0}, UINT64_MAX}) {
        round.begin(scope, 2, token);
        assert(!round.ticket(scope, 2, token));
    }
    round.begin(scope, 2, 123);
    assert(!round.ticket(scope, 2, 124));
    assert(!round.ticket(scope, 2, 123));
    round.begin(scope, 1, 456);
    ++v3::session_reset::g_session_gen;
    assert(!round.ticket(scope, 1, 456));
}
#endif

static void test_reset_during_trade() {
    st::ScopeState scope;
    st::PairCache<std::uint8_t, 4> cache;
    std::uint8_t value = 0;
    std::int64_t out = 0;
    {
        st::ScopeGuard old(scope);
        cache.store(scope.epoch(), &scope, &cache, 1);
        ++v3::session_reset::g_session_gen;
        assert(!scope.active());
        scope.trade_epoch.fetch_add(1, std::memory_order_acq_rel);
        st::ScopeGuard nested(scope);
        for (auto role : {2, 1, 0}) {
            assert(!st::gate_941960(scope.active(), role, st::kRet941960SiteA, &scope, &cache));
            assert(!st::gate_dd6260(scope.active(), role, st::kRetDd6260Site, &scope, &out, &cache));
        }
    }
    assert(!scope.active() && scope.active_depth.load() == 0);
    st::ScopeGuard fresh(scope);
    assert(scope.active() && !cache.lookup(scope.epoch(), &scope, &cache, value));
}

static void test_collisions_and_return_out() {
    st::PairCache<std::int64_t, 4> tiny;
    const std::uint64_t epoch = 7;

    struct Entry {
        const void* a;
        const void* b;
        std::int64_t val;
    };
    std::vector<Entry> entries;
    for (std::uintptr_t i = 1; i <= 64; ++i) {
        entries.push_back({
            reinterpret_cast<const void*>(0x100000ULL + i * 0x40ULL),
            reinterpret_cast<const void*>(0x500000ULL + (i ^ 0x15ULL) * 0x80ULL),
            static_cast<std::int64_t>(i * 100003LL - 500000LL),
        });
    }

    const Entry* first = &entries[0];
    const Entry* collider = nullptr;
    const std::size_t bucket0 = st::mix_pair(first->a, first->b) & 3u;
    for (std::size_t i = 1; i < entries.size(); ++i) {
        if ((st::mix_pair(entries[i].a, entries[i].b) & 3u) == bucket0) {
            collider = &entries[i];
            break;
        }
    }
    assert(collider != nullptr);

    tiny.store(epoch, first->a, first->b, first->val);
    std::int64_t got = 0;
    assert(tiny.lookup(epoch, first->a, first->b, got) && got == first->val);
    assert(!tiny.lookup(epoch, collider->a, collider->b, got));
    tiny.store(epoch, collider->a, collider->b, collider->val);
    assert(tiny.lookup(epoch, collider->a, collider->b, got) && got == collider->val);
    assert(!tiny.lookup(epoch, first->a, first->b, got));

    std::int64_t target = 0x5555;
    auto simulate_hit = [&](const void* s, const void* g, std::int64_t* out) -> std::int64_t* {
        std::int64_t cached = 0;
        if (tiny.lookup(epoch, s, g, cached)) {
            *out = cached;
            return out;
        }
        return nullptr;
    };
    std::int64_t* ret = simulate_hit(collider->a, collider->b, &target);
    assert(ret == &target && target == collider->val);
    assert(simulate_hit(first->a, first->b, &target) == nullptr);
#ifdef V3_PROFILE
    auto& slot = tiny.probe(collider->a, collider->b);
    assert(&slot == &tiny.slots[bucket0]);
    assert(&tiny.probe(collider->a, collider->b) == &slot);
    assert(!tiny.lookup(epoch + 1, collider->a, collider->b, got));
    tiny.refresh(slot, epoch + 1, collider->a, collider->b, collider->val);
    assert(tiny.lookup(epoch + 1, collider->a, collider->b, got) && got == collider->val);
    // Re-entry can change the last index or overwrite the probed bucket.
    for (const auto& e : entries) {
        auto& other = tiny.probe(e.a, e.b);
        tiny.refresh(other, epoch + 1, e.a, e.b, e.val);
        assert(tiny.lookup(epoch + 1, e.a, e.b, got) && got == e.val);
    }
    tiny.refresh(slot, epoch + 2, first->a, first->b, -1);
    assert(tiny.lookup(epoch + 2, first->a, first->b, got) && got == -1);
    assert(!tiny.lookup(epoch + 2, collider->a, collider->b, got));
#endif
}

static void test_multithread_concurrency() {
    st::ScopeState scope;
    std::atomic<bool> stop{false};
    std::atomic<int> ready{0};
    std::atomic<unsigned long long> total_checks{0};
    std::atomic<unsigned long long> total_hits{0};

    constexpr int kWorkers = 8;
    constexpr int kEpochs = 40;
    constexpr unsigned long long kMinChecksPerEpoch = 4000;

    std::vector<std::thread> threads;
    threads.reserve(kWorkers);
    for (int t = 0; t < kWorkers; ++t) {
        threads.emplace_back([&, t]() {
            st::PairCache<std::int64_t, st::kValueCacheSlots> local_cache;
            unsigned long long hits = 0;
            ready.fetch_add(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire)) {
                if (!scope.active()) {
                    std::this_thread::yield();
                    continue;
                }
                const std::uint64_t e = scope.epoch();
                if (e == 0) continue;
                for (int i = 0; i < 64; ++i) {
                    const std::uintptr_t s_id = static_cast<std::uintptr_t>((i & 15) + 1);
                    const std::uintptr_t g_id = static_cast<std::uintptr_t>((t + i) & 7) + 1;
                    const void* s = reinterpret_cast<const void*>(0x1000000ULL + s_id * 0x100ULL);
                    const void* g = reinterpret_cast<const void*>(0x2000000ULL + g_id * 0x40ULL);
                    const std::int64_t expected =
                        static_cast<std::int64_t>(e * 1000000ULL + s_id * 100ULL + g_id);
                    std::int64_t got = 0;
                    if (local_cache.lookup(e, s, g, got)) {
                        assert(got == expected);
                        ++hits;
                    } else if (scope.epoch() == e) {
                        local_cache.store(e, s, g, expected);
                    }
                }
                total_checks.fetch_add(64, std::memory_order_relaxed);
            }
            total_hits.fetch_add(hits, std::memory_order_relaxed);
        });
    }

    while (ready.load(std::memory_order_acquire) < kWorkers) {
        std::this_thread::yield();
    }

    for (int ep = 0; ep < kEpochs; ++ep) {
        st::ScopeGuard g(scope);
        const unsigned long long start = total_checks.load(std::memory_order_relaxed);
        while (total_checks.load(std::memory_order_relaxed) - start < kMinChecksPerEpoch) {
            std::this_thread::yield();
        }
    }

    stop.store(true, std::memory_order_release);
    for (auto& th : threads) th.join();
    assert(total_hits.load(std::memory_order_relaxed) > 0);
}

static void test_market_rows_and_trade_batch() {
    using Legacy = st::PairCache<std::uint8_t, st::kBoolCacheSlots>;
    using Cache = st::TradeBatch<Legacy>;
    static_assert(sizeof(Cache) <= 65536 + 16);
    static_assert(std::is_trivially_destructible_v<Cache>);
    static_assert(std::is_nothrow_default_constructible_v<st::MarketRows>);

    static int markets[400], goods[400];

    // Single-thread null/zero guards and full 0..255 byte range.
    {
        st::MarketRows mr{};
        std::uint8_t out = 0x5a;
        assert(!mr.lookup(0, markets, goods, out) && out == 0x5a);
        assert(!mr.lookup(1, nullptr, goods, out) && out == 0x5a);
        assert(!mr.lookup(1, markets, nullptr, out) && out == 0x5a);
        assert(mr.store(0, markets, goods, 1));
        assert(mr.store(1, nullptr, goods, 1));
        assert(mr.store(1, markets, nullptr, 1));
        assert(!mr.lookup(1, markets, goods, out) && out == 0x5a);
        // Full 0..255 byte range (4 markets x 64 goods = 256 distinct values at low load factor).
        for (unsigned m = 0; m < 4; ++m) {
            for (unsigned g = 0; g < 64; ++g) {
                const auto v = static_cast<std::uint8_t>(m * 64 + g);
                assert(mr.store(1, &markets[m], &goods[g], v));
            }
        }
        for (unsigned m = 0; m < 4; ++m) {
            for (unsigned g = 0; g < 64; ++g) {
                const auto v = static_cast<std::uint8_t>(m * 64 + g);
                assert(mr.lookup(1, &markets[m], &goods[g], out) && out == v);
            }
        }
        // >256 goods (or >12 probe steps) falls back cleanly (returns false).
        bool overflowed = false;
        for (unsigned i = 64; i < 400; ++i) {
            if (!mr.store(1, &markets[0], &goods[i], 0xaa)) {
                overflowed = true;
                break;
            }
        }
        assert(overflowed);
        mr.invalidate();
        assert(!mr.lookup(1, &markets[0], &goods[0], out));
    }

    // 8 threads: full byte values, changing order, 4 epochs, same-epoch reset, both overflows.
    auto worker = [](unsigned id) {
        thread_local Cache cache;
        std::uint8_t out = 41;
        assert(!cache.lookup(0, markets, goods, out) && out == 41);
        assert(!cache.lookup(1, nullptr, goods, out) && out == 41);
        assert(!cache.lookup(1, markets, nullptr, out) && out == 41);
        cache.store(0, markets, goods, 1);
        cache.store(1, nullptr, goods, 1);
        cache.store(1, markets, nullptr, 1);
        for (std::uint64_t epoch = 1; epoch <= 4; ++epoch) {
            for (unsigned round = 0; round < 2; ++round) {
                unsigned hits = 0;
                for (unsigned pass = 0; pass < 32; ++pass) {
                    for (unsigned m = 0; m < 16; ++m) {
                        for (unsigned i = 0; i < 96; ++i) {
                            const auto g = (i + pass) % 96;
                            const auto wanted = static_cast<std::uint8_t>(
                                m * 13 + g * 17 + id + epoch * 19 + round);
                            if (cache.lookup(epoch, &markets[m], &goods[g], out)) {
                                ++hits;
                                assert(out == wanted);
                            } else {
                                cache.store(epoch, &markets[m], &goods[g], wanted);
                            }
                        }
                    }
                }
                assert(hits == 31 * 16 * 96);
                // Overflow >256 goods (round==0) or >128 markets (round==1) triggers Legacy fallback.
                for (unsigned i = 0; i < 400; ++i) {
                    auto* a = markets + (round ? i : 0);
                    auto* b = goods + (round ? 0 : i);
                    const auto v = static_cast<std::uint8_t>(i + id);
                    cache.store(epoch, a, b, v);
                    assert(cache.lookup(epoch, a, b, out) && out == v);
                }
                assert(cache.legacy_epoch == epoch);
                if (!round) {
                    cache.invalidate();
                    assert(cache.legacy_epoch == 0);
                    assert(!cache.lookup(epoch, markets, &goods[399], out));
                    // Re-overflow in the same epoch after invalidate() cleanly retries MarketRows -> Legacy.
                    for (unsigned i = 0; i < 400; ++i) {
                        cache.store(epoch, &markets[0], &goods[i], static_cast<std::uint8_t>(i ^ id));
                        assert(cache.lookup(epoch, &markets[0], &goods[i], out) &&
                               out == static_cast<std::uint8_t>(i ^ id));
                    }
                    assert(cache.legacy_epoch == epoch);
                    cache.invalidate();
                    assert(!cache.lookup(epoch, &markets[0], &goods[399], out));
                }
            }
        }
    };

    std::thread workers[8];
    for (unsigned i = 0; i < 8; ++i) workers[i] = std::thread(worker, i);
    for (auto& t : workers) t.join();
}

int main() {
    test_gates();
    test_role_during_trade();
#ifdef V3_PROFILE
    test_week_review();
#endif
    test_epoch_invalidation();
    test_collisions_and_return_out();
    test_multithread_concurrency();
    test_reset_during_trade();
    test_market_rows_and_trade_batch();
    std::puts("PASS state_trades_fast gates, epoch invalidation, collisions, 8-thread concurrency, MarketRows/TradeBatch");
    return 0;
}
