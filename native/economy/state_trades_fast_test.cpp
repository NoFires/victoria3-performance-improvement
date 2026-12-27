#include "state_trades_fast.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <thread>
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

static void test_thread_cache() {
    using Local = st::ThreadCache<std::int64_t, 4>;
    std::atomic<unsigned long long> published{0};
    const int key = 0;
    auto check = [&](int worker) {
        assert(Local::view.pending == 0 && !Local::view.cache);
        auto& direct = Local::get<false>();
        assert(!Local::view.cache);
        std::int64_t value = 0;
        assert(!direct.lookup(1, &key, &key, value));
        direct.store(1, &key, &key, worker);
        for (int i = 1; i <= 129; ++i) {
            auto& cached = Local::get<true>();
            assert(&cached == &direct);
            assert(cached.lookup(1, &key, &key, value) && value == worker);
            assert(!cached.lookup(2, &key, &key, value));
            Local::record_hit(published);
            assert(Local::view.pending == static_cast<unsigned>(i % 64));
        }
    };
    std::thread a(check, 1), b(check, 2);
    a.join();
    b.join();
    assert(published.load() == 256);
    assert(Local::view.pending == 0 && !Local::view.cache);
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

int main() {
    test_gates();
    test_epoch_invalidation();
    test_collisions_and_return_out();
    test_thread_cache();
    test_multithread_concurrency();
    std::puts("PASS state_trades_fast gates, epoch invalidation, collisions, per-thread counters, and 8-thread concurrency");
    return 0;
}
