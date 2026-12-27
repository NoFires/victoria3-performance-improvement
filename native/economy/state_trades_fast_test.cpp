#include "state_trades_tls.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <atomic>
#include <barrier>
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

    assert(st::gate_941960(true, 0, st::kRet941960SiteA, p, p));
    assert(st::gate_941960(true, 0, st::kRet941960SiteB, p, p));
    assert(!st::gate_941960(false, 0, st::kRet941960SiteA, p, p));
    assert(!st::gate_941960(true, 1, st::kRet941960SiteA, p, p));
    assert(!st::gate_941960(true, 0, 0xdd6ba2u, p, p));
    assert(!st::gate_941960(true, 0, st::kRetDd6260Site, p, p));
    assert(!st::gate_941960(true, 0, st::kRet941960SiteA, nullptr, p));
    assert(!st::gate_941960(true, 0, st::kRet941960SiteA, p, nullptr));

    assert(st::gate_dd6260(true, 0, st::kRetDd6260Site, p, &out, p));
    assert(!st::gate_dd6260(false, 0, st::kRetDd6260Site, p, &out, p));
    assert(!st::gate_dd6260(true, 1, st::kRetDd6260Site, p, &out, p));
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
}

static void test_tls_session_reset() {
    constexpr std::uint64_t epoch = 7;
    const int market = 0, goods[st::MarketRows::columns + 1]{};
    std::atomic<unsigned long long> published{0};
    std::barrier sync(2);

    auto worker = [&](int id) {
        auto& trades = st::tl_cache_941960;
        auto& costs = st::tl_cache_dd6260;
        assert(!trades.table && !costs.table && !trades.pending && !costs.pending);
        auto& batch = trades.get();
        assert(trades.table == &batch && !costs.table);
        auto& prices = costs.get();
        assert(costs.table == &prices);
        // Reset one MarketRows table and one overflow table, with identical keys on both threads.
        if (id == 2) {
            for (const auto& good : goods) batch.store(epoch, &market, &good, 0);
            assert(batch.legacy_epoch == epoch);
        }
        batch.store(epoch, &market, goods, static_cast<std::uint8_t>(id));
        prices.store(epoch, &market, goods, -id);
        sync.arrive_and_wait();

        std::uint8_t trade = 0;
        std::int64_t price = 0;
        for (int i = 0; i < 63; ++i) {
            assert(trades.get().lookup(epoch, &market, goods, trade) && trade == id);
            assert(costs.get().lookup(epoch, &market, goods, price) && price == -id);
            st::record_hit(published, trades.pending);
        }
        assert(trades.pending == 63 && costs.pending == 0 && published.load() == 0);
        sync.arrive_and_wait();
        if (id == 1) ++v3::session_reset::g_session_gen;
        sync.arrive_and_wait();

        // Keep epoch and keys fixed so the session change alone must invalidate both tables.
        assert(&trades.get() == &batch && !batch.lookup(epoch, &market, goods, trade));
        assert(&costs.get() == &prices && !prices.lookup(epoch, &market, goods, price));
        batch.store(epoch, &market, goods, 42);
        prices.store(epoch, &market, goods, 123);
        assert(batch.legacy_epoch == 0);
        assert(trades.get().lookup(epoch, &market, goods, trade) && trade == 42);
        assert(costs.get().lookup(epoch, &market, goods, price) && price == 123);
        st::record_hit(published, trades.pending);
        assert(trades.pending == 0);
    };
    std::thread a(worker, 1), b(worker, 2);
    a.join();
    b.join();
    assert(published.load() == 128);
    assert(!st::tl_cache_941960.table && !st::tl_cache_dd6260.table);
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
    test_epoch_invalidation();
    test_collisions_and_return_out();
    test_multithread_concurrency();
    test_reset_during_trade();
    test_tls_session_reset();
    test_market_rows_and_trade_batch();
    std::puts("PASS state_trades_fast gates, epoch invalidation, collisions, 8-thread concurrency, TLS session reset, MarketRows/TradeBatch");
    return 0;
}
