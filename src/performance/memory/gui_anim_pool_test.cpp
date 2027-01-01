#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#include "gui_anim_pool.hpp"

namespace {

using namespace v3::gui_anim_pool;

struct MockAlloc {
    const PdxAllocVtbl* vtbl;
    unsigned alloc_calls = 0;
    unsigned free_calls = 0;
    void* last_freed = nullptr;
};

void* WINAPI mock_dtor(void* self, unsigned) { return self; }
void* WINAPI mock_alloc(void* self, std::size_t bytes, std::size_t) {
    auto* m = static_cast<MockAlloc*>(self);
    ++m->alloc_calls;
    return std::malloc(bytes);
}
void WINAPI mock_dealloc(void* self, void* ptr) {
    auto* m = static_cast<MockAlloc*>(self);
    ++m->free_calls;
    m->last_freed = ptr;
    std::free(ptr);
}

constexpr PdxAllocVtbl kMockVtbl{&mock_dtor, &mock_alloc, &mock_dealloc};

std::atomic<int> g_fail_reserve{0};
std::atomic<int> g_fail_commit_after{0};
std::atomic<int> g_commit_attempts{0};
std::atomic<int> g_release_calls{0};

void* fake_reserve(std::size_t bytes) noexcept {
    if (g_fail_reserve.load()) return nullptr;
    return VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS);
}
bool fake_commit(void* addr, std::size_t bytes) noexcept {
    const int n = g_commit_attempts.fetch_add(1) + 1;
    const int limit = g_fail_commit_after.load();
    if (limit > 0 && n > limit) return false;
    return VirtualAlloc(addr, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}
void fake_release(void* addr) noexcept {
    if (!addr) return;
    g_release_calls.fetch_add(1);
    VirtualFree(addr, 0, MEM_RELEASE);
}

void test_env_and_align() {
    assert(parse_arena_enabled_env(nullptr) == true);
    assert(parse_arena_enabled_env("") == true);
    assert(parse_arena_enabled_env("1") == true);
    assert(parse_arena_enabled_env("0") == false);
    assert(align_up(0, 4096) == 0);
    assert(align_up(1, 4096) == 4096);
    assert(align_up(4096, 4096) == 4096);
    assert(align_up(4097, 4096) == 8192);
}

void test_arena_fixed_base_and_release() {
    g_registry.reset_for_test();
    g_fail_reserve = 0;
    g_fail_commit_after = 0;
    g_commit_attempts = 0;
    g_release_calls = 0;
    // Small 4 MiB reserve, 64 KiB commit chunk (~84 slots per chunk, ~5400 cap).
    g_registry.reserve_bytes = 4ull * 1024ull * 1024ull;
    g_registry.commit_chunk_bytes = 64ull * 1024ull;
    g_registry.vm = VmOps{&fake_reserve, &fake_commit, &fake_release};

    MockAlloc orig{&kMockVtbl};
    PoolHeader pool{};
    pool.alloc = reinterpret_cast<PdxAlloc*>(&orig);

    unsigned char* initial_base = nullptr;
    for (int i = 0; i < 300; ++i) {
        bool saw_growth = false;
        assert(g_registry.ensure_capacity(&pool, true, saw_growth));
        assert(!saw_growth);
        // Native inserts must see only complete slots in the committed prefix.
        const auto committed = g_commit_attempts.load() * g_registry.commit_chunk_bytes;
        assert(pool.cap == static_cast<std::int32_t>(committed / kElemSize));
        assert(pool.cap > pool.used);
        if (i == 0) {
            initial_base = pool.data;
            assert(initial_base != nullptr);
            assert(pool.alloc != reinterpret_cast<PdxAlloc*>(&orig));
        } else {
            // Address never moves across chunk commits.
            assert(pool.data == initial_base);
        }
        // Touch the element slot to confirm pages are committed and writable.
        std::memset(pool.data + static_cast<std::size_t>(i) * kElemSize, i & 0x7f, kElemSize);
        pool.used = i + 1;
        g_registry.record_post_insert(&pool);
    }
    assert(g_commit_attempts.load() == 4); // 300 * 776 = 232,800 B -> 4 * 64 KiB
    assert(orig.alloc_calls == 0);

    // Non-arena pointers must forward transparently to orig_alloc.
    void* other = pool.alloc->vtbl->alloc(pool.alloc, 128, 8);
    assert(other != nullptr && orig.alloc_calls == 1);
    pool.alloc->vtbl->dealloc(pool.alloc, other);
    assert(orig.free_calls == 1 && orig.last_freed == other);

    // Free-list reuse bypasses commit growth.
    pool.free_n = 5;
    bool saw_growth = false;
    assert(g_registry.ensure_capacity(&pool, true, saw_growth));
    assert(g_commit_attempts.load() == 4);
    pool.free_n = 0;

    // Simulate ~Pool() calling pool->alloc->vtbl->dealloc(pool->alloc, pool->data).
    pool.alloc->vtbl->dealloc(pool.alloc, pool.data);
    pool.data = nullptr;
    assert(pool.alloc == reinterpret_cast<PdxAlloc*>(&orig));
    assert(orig.free_calls == 1); // Arena was NOT forwarded to mock_dealloc.
    assert(g_release_calls.load() == 1);
    assert(g_registry.stats.arenas_released.load() == 1);

    // Belt-and-suspenders detach after ~AnimMgr is safe as a no-op.
    g_registry.detach_pool(&pool);
    assert(g_release_calls.load() == 1);
}

void test_arena_cap_fallback_transitions_cleanly() {
    g_registry.reset_for_test();
    g_fail_reserve = 0;
    g_fail_commit_after = 0;
    g_commit_attempts = 0;
    g_release_calls = 0;
    g_registry.reserve_bytes = 64ull * 1024ull; // ~84 slots
    g_registry.commit_chunk_bytes = 64ull * 1024ull;
    g_registry.vm = VmOps{&fake_reserve, &fake_commit, &fake_release};

    MockAlloc orig{&kMockVtbl};
    PoolHeader pool{};
    pool.alloc = reinterpret_cast<PdxAlloc*>(&orig);
    const std::int32_t max_slots = static_cast<std::int32_t>(g_registry.reserve_bytes / kElemSize);
    for (std::int32_t i = 0; i < max_slots; ++i) {
        bool saw_growth = false;
        assert(g_registry.ensure_capacity(&pool, true, saw_growth));
        pool.used = i + 1;
    }

    // Next insert exceeds arena_cap: ensure_capacity sets pool.cap = pool.used and returns false.
    bool saw_growth = false;
    assert(!g_registry.ensure_capacity(&pool, true, saw_growth));
    assert(pool.cap == pool.used);
    assert(g_registry.stats.fallback_cap.load() == 1);

    // Simulate orig_insert() fallback regrow sequence (0x3956aa9..0x3956b38).
    void* new_buf = pool.alloc->vtbl->alloc(pool.alloc, static_cast<std::size_t>(max_slots + 4) * kElemSize, 8);
    assert(new_buf != nullptr && orig.alloc_calls == 1);
    pool.alloc->vtbl->dealloc(pool.alloc, pool.data);
    pool.data = static_cast<unsigned char*>(new_buf);
    assert(pool.alloc == reinterpret_cast<PdxAlloc*>(&orig));
    assert(g_release_calls.load() == 1);
    assert(orig.free_calls == 0);

    // Cleanup heap buffer via restored orig_alloc.
    pool.alloc->vtbl->dealloc(pool.alloc, pool.data);
    assert(orig.free_calls == 1);
    g_registry.detach_pool(&pool);
}

void test_reserve_and_commit_failures_and_preallocated_skip() {
    g_registry.reset_for_test();
    g_fail_reserve = 1;
    g_fail_commit_after = 0;
    g_commit_attempts = 0;
    g_release_calls = 0;
    g_registry.reserve_bytes = 256ull * 1024ull;
    g_registry.commit_chunk_bytes = 64ull * 1024ull;
    g_registry.vm = VmOps{&fake_reserve, &fake_commit, &fake_release};

    MockAlloc orig{&kMockVtbl};
    PoolHeader pool1{};
    pool1.alloc = reinterpret_cast<PdxAlloc*>(&orig);
    bool saw_growth = false;
    assert(!g_registry.ensure_capacity(&pool1, true, saw_growth));
    assert(pool1.data == nullptr && pool1.alloc == reinterpret_cast<PdxAlloc*>(&orig));
    assert(g_registry.stats.fallback_reserve.load() == 1);

    // Pre-allocated pool is never migrated.
    g_fail_reserve = 0;
    PoolHeader pool2{};
    unsigned char dummy[kElemSize]{};
    pool2.data = dummy;
    pool2.cap = 1;
    pool2.used = 1;
    pool2.alloc = reinterpret_cast<PdxAlloc*>(&orig);
    assert(!g_registry.ensure_capacity(&pool2, true, saw_growth));
    assert(saw_growth && pool2.data == dummy);

    // Commit failure after initial chunk sets pool.cap = pool.used and cleans up via detach.
    g_fail_commit_after = 1;
    PoolHeader pool3{};
    pool3.alloc = reinterpret_cast<PdxAlloc*>(&orig);
    assert(g_registry.ensure_capacity(&pool3, true, saw_growth));
    pool3.used = static_cast<std::int32_t>(64ull * 1024ull / kElemSize);
    assert(!g_registry.ensure_capacity(&pool3, true, saw_growth));
    assert(pool3.cap == pool3.used);
    assert(g_registry.stats.fallback_commit.load() == 1);
    g_registry.detach_pool(&pool3);
    assert(g_release_calls.load() == 1);
}

void test_vtable_histogram_and_concurrency() {
    VtableHist hist{};
    constexpr std::size_t kThreads = 4;
    std::vector<std::thread> threads;
    for (std::size_t t = 0; t < kThreads; ++t) {
        threads.emplace_back([&hist, t]() {
            for (int i = 0; i < 200; ++i) {
                hist.record(0x1000u + (t * 0x10u), true);
                if (i % 2 == 0) hist.record(0x1000u + (t * 0x10u), false);
            }
            hist.record(0x9999u, true);
        });
    }
    for (auto& th : threads) th.join();

    VtableEntry top[5]{};
    const std::size_t k = hist.top_live(top, 5);
    assert(k == 5);
    assert(top[0].created - top[0].torn_down == 100);
    assert(top[4].rva == 0x9999u && (top[4].created - top[4].torn_down) == 4);
    assert(hist.overflow.load() == 0);
}

void test_summary_and_multithread_pools() {
    g_registry.reset_for_test();
    g_fail_reserve = 0;
    g_fail_commit_after = 0;
    g_commit_attempts = 0;
    g_release_calls = 0;
    g_registry.reserve_bytes = 256ull * 1024ull;
    g_registry.commit_chunk_bytes = 64ull * 1024ull;
    g_registry.vm = VmOps{&fake_reserve, &fake_commit, &fake_release};

    constexpr std::size_t kN = 4;
    std::vector<std::thread> threads;
    for (std::size_t t = 0; t < kN; ++t) {
        threads.emplace_back([]() {
            MockAlloc orig{&kMockVtbl};
            PoolHeader pool{};
            pool.alloc = reinterpret_cast<PdxAlloc*>(&orig);
            for (int i = 0; i < 120; ++i) {
                bool saw_growth = false;
                assert(g_registry.ensure_capacity(&pool, true, saw_growth));
                pool.used = i + 1;
                g_registry.record_post_insert(&pool);
            }
            pool.alloc->vtbl->dealloc(pool.alloc, pool.data);
            pool.data = nullptr;
            g_registry.detach_pool(&pool);
        });
    }
    for (auto& th : threads) th.join();
    assert(g_registry.stats.arenas_attached.load() == kN);
    assert(g_registry.stats.arenas_released.load() == kN);

    char buf[1024]{};
    const std::size_t n = summary(buf, sizeof(buf));
    assert(n > 0 && std::strstr(buf, "[gui_anim_pool]") != nullptr);
    assert(std::strstr(buf, " live=0 used=0 free=0 ") != nullptr);
    assert(buf[n - 1] == '\n' && buf[n] == '\0');

    // Truncation contract: returns 0 and leaves buf[0] == '\0'.
    char tiny[32];
    std::memset(tiny, 'X', sizeof(tiny));
    assert(summary(tiny, sizeof(tiny)) == 0 && tiny[0] == '\0');
    assert(summary(tiny, 1) == 0 && tiny[0] == '\0');
    assert(summary(nullptr, 16) == 0);

    // Held exclusive lock must not block summary() or VtableHist::top_live().
    AcquireSRWLockExclusive(&g_registry.lock);
    char busy_buf[1024]{};
    const std::size_t bn = summary(busy_buf, sizeof(busy_buf));
    ReleaseSRWLockExclusive(&g_registry.lock);
    assert(bn > 0 && std::strstr(busy_buf, "stats_busy=1") != nullptr && busy_buf[bn - 1] == '\n');

    VtableHist vh{};
    vh.record(0x2000u, true);
    AcquireSRWLockExclusive(&vh.lock);
    VtableEntry out[1]{};
    assert(vh.top_live(out, 1) == 0);
    ReleaseSRWLockExclusive(&vh.lock);

    // prepare() stays gracefully disabled and returns true on null base.
    assert(prepare(nullptr, 0, true) == true);
    char dis_buf[1024]{};
    assert(summary(dis_buf, sizeof(dis_buf)) > 0 && std::strstr(dis_buf, "installed=0") != nullptr);
}

} // namespace

int main() {
    test_env_and_align();
    test_arena_fixed_base_and_release();
    test_arena_cap_fallback_transitions_cleanly();
    test_reserve_and_commit_failures_and_preallocated_skip();
    test_vtable_histogram_and_concurrency();
    test_summary_and_multithread_pools();
    std::puts("gui_anim_pool_test: ok");
    return 0;
}
