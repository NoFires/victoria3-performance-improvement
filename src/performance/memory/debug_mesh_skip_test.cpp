#include "debug_mesh_skip.hpp"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace v3::debug_mesh_skip;

namespace {

MsvcStringView make_sso_str(const char* s) {
    MsvcStringView v{};
    const std::size_t len = std::strlen(s);
    assert(len <= 15u);
    std::memcpy(v.storage.inline_buf, s, len + 1u);
    v.size = len;
    v.cap = 15u;
    return v;
}

MsvcStringView make_heap_str(const std::string& s) {
    MsvcStringView v{};
    v.storage.heap_ptr = s.c_str();
    v.size = s.size();
    v.cap = s.size() > 15u ? s.size() : 16u;
    return v;
}

void test_env_gating() {
    assert(!parse_enabled_env(""));
    assert(!parse_enabled_env(nullptr));
    assert(parse_enabled_env("1"));
    assert(parse_enabled_env("ON"));
    assert(parse_enabled_env("true"));
    assert(!parse_enabled_env("0"));
    assert(!parse_enabled_env("off"));
    assert(!parse_enabled_env("FALSE"));
    assert(!parse_enabled_env("auto"));
}

void test_msvc_string_and_filter() {
    char buf[kMaxStringLen]{};
    const MsvcStringView sso = make_sso_str("test.mesh");
    assert(read_msvc_string(sso, buf, sizeof(buf)));
    assert(std::strcmp(buf, "test.mesh") == 0);

    const std::string heap_path = "gfx/models/debug/shader_test_simple.mesh";
    const MsvcStringView heap = make_heap_str(heap_path);
    assert(read_msvc_string(heap, buf, sizeof(buf)));
    assert(std::strcmp(buf, heap_path.c_str()) == 0);

    MsvcStringView bad = heap;
    bad.size = bad.cap + 1u;
    assert(!read_msvc_string(bad, buf, sizeof(buf)));

    bad = heap;
    bad.storage.heap_ptr = nullptr;
    assert(!read_msvc_string(bad, buf, sizeof(buf)));

    // Strict allow/deny checks.
    assert(should_skip_debug_mesh(kPdxMeshTypeId, 0, "shader_test_mesh",
                                  "gfx/models/debug/shader_test.mesh"));
    assert(should_skip_debug_mesh(kPdxMeshTypeId, 0, "color_reference_mesh",
                                  ".\\GFX\\\\Models\\Debug\\color_reference.MESH"));
    // Preserve NULL_MESH ("test_object_mesh").
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 0, "test_object_mesh",
                                   "gfx/models/debug/test_cube.mesh"));
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 0, "TEST_OBJECT_MESH",
                                   "gfx/models/debug/test_cube.mesh"));
    // Never skip textures (no_normal.dds) or non-mesh debug assets.
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 0, "no_normal",
                                   "gfx/models/debug/no_normal.dds"));
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 0, "shader_test",
                                   "gfx/models/debug/shader_test.asset"));
    // Strict prefix (no substring false positives) and traversal rejection.
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 0, "mod_mesh",
                                   "mods/gfx/models/debug/foo.mesh"));
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 0, "mod_mesh",
                                   "gfx/models/debug_extra/foo.mesh"));
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 0, "esc_mesh",
                                   "gfx/models/debug/../portraits/hero.mesh"));
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 0, "normal_mesh",
                                   "gfx/models/buildings/factory.mesh"));
    // Wrong type id or already loaded.
    assert(!should_skip_debug_mesh(0x181u, 0, "shader_test_mesh",
                                   "gfx/models/debug/shader_test.mesh"));
    assert(!should_skip_debug_mesh(kPdxMeshTypeId, 1, "shader_test_mesh",
                                   "gfx/models/debug/shader_test.mesh"));
}

void test_deferred_table_concurrency_and_bounds() {
    DeferredTable tbl;
    constexpr std::uintptr_t kTypeA = 0x100100u;
    constexpr std::uintptr_t kTypeB = 0x100200u;
    constexpr std::uintptr_t kTypeUnknown = 0x100300u;

    assert(tbl.try_insert_deferred(kTypeA) == InsertResult::InsertedDeferred);
    assert(tbl.try_insert_deferred(kTypeA) == InsertResult::AlreadyPresent);
    assert(tbl.find(kTypeA) != nullptr);
    assert(tbl.find(kTypeUnknown) == nullptr);

    std::uint64_t fake_ms = 100u;
    auto noop_yield = [](std::uint32_t) noexcept {};
    assert(tbl.ensure_loaded(kTypeUnknown, 1u, 1000u, []() noexcept {},
                             [&]() noexcept { return fake_ms; }, noop_yield) ==
           EnsureResult::Untracked);

    // Concurrent fallback: exactly one thread executes load, all others wait until Done.
    std::atomic<int> load_calls{0};
    std::atomic<int> loaded_now{0};
    std::atomic<int> waited{0};
    std::atomic<int> ready{0};
    std::vector<std::thread> threads;
    for (std::uint32_t i = 1u; i <= 8u; ++i) {
        threads.emplace_back([&, i]() {
            const EnsureResult r = tbl.ensure_loaded(
                kTypeA, i, 5000u,
                [&]() noexcept {
                    load_calls.fetch_add(1, std::memory_order_relaxed);
                    std::this_thread::yield();
                    std::this_thread::yield();
                },
                []() noexcept -> std::uint64_t { return 0u; },
                [](std::uint32_t) noexcept { std::this_thread::yield(); });
            if (r == EnsureResult::LoadedNow) loaded_now.fetch_add(1);
            else if (r == EnsureResult::Waited) waited.fetch_add(1);
            else if (r == EnsureResult::AlreadyLoaded) ready.fetch_add(1);
            else assert(false);
        });
    }
    for (auto& t : threads) t.join();
    assert(load_calls.load() == 1);
    assert(loaded_now.load() == 1);
    assert(waited.load() + ready.load() == 7);

    // Re-entrant call from owning thread never deadlocks.
    assert(tbl.try_insert_deferred(kTypeB) == InsertResult::InsertedDeferred);
    int inner_reentrant = 0;
    const EnsureResult outer = tbl.ensure_loaded(
        kTypeB, 42u, 100u,
        [&]() noexcept {
            const EnsureResult r = tbl.ensure_loaded(
                kTypeB, 42u, 100u, []() noexcept { assert(false); },
                [&]() noexcept { return fake_ms; }, noop_yield);
            if (r == EnsureResult::Reentrant) inner_reentrant = 1;
        },
        [&]() noexcept { return fake_ms; }, noop_yield);
    assert(outer == EnsureResult::LoadedNow);
    assert(inner_reentrant == 1);

    // Timeout path when another thread is stuck in Loading.
    constexpr std::uintptr_t kTypeC = 0x100400u;
    DeferredTable::Slot* slot_c = nullptr;
    assert(tbl.try_insert_deferred(kTypeC, &slot_c) == InsertResult::InsertedDeferred);
    assert(slot_c != nullptr);
    slot_c->owner_tid.store(99u, std::memory_order_release);
    slot_c->state.store(static_cast<std::uint32_t>(SlotState::Loading),
                        std::memory_order_release);
    std::uint64_t tick = 0u;
    const EnsureResult tr = tbl.ensure_loaded(
        kTypeC, 1u, 10u, []() noexcept { assert(false); },
        [&]() noexcept { return tick += 5u; }, noop_yield);
    assert(tr == EnsureResult::Timeout);

    constexpr std::uintptr_t failed_key = 0x100500u;
    assert(tbl.try_insert_deferred(failed_key) == InsertResult::InsertedDeferred);
    try {
        tbl.ensure_loaded(failed_key, 1u, 100u, [] { throw 1; },
                          [&]() noexcept { return fake_ms; }, noop_yield);
        assert(false);
    } catch (int) {}
    assert(tbl.ensure_loaded(failed_key, 1u, 100u, []() noexcept {},
                             [&]() noexcept { return fake_ms; }, noop_yield) == EnsureResult::LoadedNow);

    // Fill-limit safety: table returns TableFull at 3/4 load instead of hanging.
    tbl.reset();
    for (std::size_t i = 0u; i < kTableMaxLoad; ++i) {
        assert(tbl.try_insert_deferred(0x200000u + i * 16u) == InsertResult::InsertedDeferred);
    }
    assert(tbl.try_insert_deferred(0x900000u) == InsertResult::TableFull);
}

void test_summary_and_fail_closed() {
    assert(prepare(nullptr, true));
    char out[256]{};
    const std::size_t n = format_summary(out, sizeof(out));
    assert(n > 0u);
    assert(std::strstr(out, "[debug_mesh_skip] installed=0 skipped=0 lazy_fallbacks=0") != nullptr);
}

}  // namespace

int main() {
    test_env_gating();
    test_msvc_string_and_filter();
    test_deferred_table_concurrency_and_bounds();
    test_summary_and_fail_closed();
    std::puts("debug_mesh_skip_test OK");
    return 0;
}
