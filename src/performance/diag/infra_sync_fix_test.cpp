#include "infra_sync_fix.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#ifdef V3_PROFILE
#include <barrier>
#include <thread>
#endif

using namespace v3::infra_sync_fix;

namespace {

unsigned g_create_calls = 0;
unsigned g_enable_calls = 0, g_remove_calls = 0;
MH_STATUS g_create_status = MH_OK;
MH_STATUS g_enable_status = MH_OK;
bool g_missing_original = false;
LPVOID g_last_target = nullptr;
std::uint32_t g_orig_set_flag = 1u;
unsigned g_orig_calls = 0;

void WINAPI fake_orig_setup(void*, std::uint32_t* desc) {
    ++g_orig_calls;
    if (desc) *desc |= g_orig_set_flag;
}

#ifdef V3_PROFILE
using v3::infra_parallel::Byte;

struct RoadCall {
    void* state;
    Byte kind, enabled, extra;
    bool operator==(const RoadCall&) const = default;
};

constexpr int kStates = 97; // Full coverage words and a one-state tail.
struct RoadModel {
    bool roads[kStates]{false, true}; // B off, A on
    unsigned travel_connection = 0;
    std::vector<RoadCall> calls;
    bool connected() const { return roads[1] && roads[0]; }
} g_network;

void WINAPI fake_road(void* state, Byte kind, Byte enabled, Byte extra) {
    const bool before = g_network.connected();
    *static_cast<bool*>(state) = enabled != 0;
    g_network.travel_connection += before != g_network.connected();
    g_network.calls.push_back({state, kind, enabled, extra});
}

namespace ip = v3::infra_parallel;
int workers = 1;
std::barrier<>* start = nullptr;
void* state_order[kStates]{};

void WINAPI fake_range(void*, void*, const int* range, const bool* last) {
    if (!ip::local) assert(*last && range[0] == 0 && range[1] == kStates);
    else start->arrive_and_wait();
    for (int i = range[0]; i < range[1]; ++i) {
        if (ip::local) assert(ip::local->capture(state_order[i], 4, Byte(i % 2), Byte(255 - i)));
        else fake_road(state_order[i], 4, Byte(i % 2), Byte(255 - i));
    }
}

void WINAPI fake_dispatch(void*, Byte* desc, void*) {
    auto* context = ip::load<Byte*>(desc, 0x88) + 8;
    assert(ip::owner.load() == context);
    std::barrier gate(workers);
    start = &gate;
    std::vector<std::thread> threads;
    for (int w = workers - 1; w >= 0; --w) {
        threads.emplace_back([&, w] {
            const int range[]{w * kStates / workers, (w + 1) * kStates / workers};
            const bool last = w == workers - 1;
            ip::on_range(context, nullptr, range, &last);
            assert(!ip::local);
        });
    }
    for (auto& thread : threads) thread.join();
    start = nullptr;
    assert(g_network.calls.empty());
}

void test_parallel_roads(Byte* base) {
    state_order[0] = &g_network.roads[1];
    state_order[1] = &g_network.roads[0];
    for (int i = 2; i < kStates; ++i) state_order[i] = &g_network.roads[kStates + 1 - i];

    // B then A briefly creates a connection and removes it again.
    fake_road(state_order[1], 4, 1, 0);
    fake_road(state_order[0], 4, 0, 0);
    assert(!g_network.connected() && g_network.travel_connection == 2);

    g_network = {};
    ip::Slot sparse[kStates]{};
    ip::Batch one{sparse, kStates};
    assert(one.commit(fake_road) == 0);
    ip::Slice slice{sparse + 9, sparse + 10};
    assert(slice.capture(state_order[9], 0, 0, 0));
    assert(!slice.capture(state_order[10], 4, 1, 1));
    one.queued = 1;
    assert(one.commit(fake_road) == 1);
    assert((g_network.calls == std::vector<RoadCall>{{state_order[9], 0, 0, 0}}));

    struct Vec { void** data; int capacity, size; } vec{state_order, kStates, kStates};
    struct Closure { Byte* vtable; Vec* vec; } closure{base + 0x470cc38, &vec};
    auto* ptr = &closure;
    alignas(8) std::uint32_t words[0xb8 / 4]{3};
    auto* desc = reinterpret_cast<Byte*>(words);
    std::memcpy(desc + 0x88, &ptr, sizeof(ptr));
    std::memcpy(desc + 0x94, &vec.size, sizeof(vec.size));
    ip::image = base;
    ip::ready = true;
    ip::dispatch = fake_dispatch;
    ip::run_range = fake_range;
    ip::road = fake_road;
    assert(ip::eligible(desc));
    for (Byte role : {1, 2}) {
        base[kMpRoleRva] = role;
        apply_post_setup(base, words);
        assert(*words == 3);
    }
    desc[0xb0] = 1;
    assert(!ip::eligible(desc));
    for (Byte role : {1, 2}) {
        base[kMpRoleRva] = role;
        *words = 0x11;
        apply_post_setup(base, words);
        assert(*words == 0x12);
    }
    base[kMpRoleRva] = 0;
    *words = 3;
    desc[0xb0] = 0;
    ip::fallback = 0;
    std::vector<RoadCall> expected;
    for (int i = 0; i < kStates; ++i)
        expected.push_back({state_order[i], 4, Byte(i % 2), Byte(255 - i)});
    for (int n : {1, 2, 5, 8}) {
        workers = n;
        g_network = {};
        ip::run_batch(nullptr, desc, nullptr);
        assert(!ip::owner.load() && !ip::active && !ip::local && !ip::busy.test());
        assert(g_network.calls == expected);
        assert(!g_network.roads[1] && g_network.roads[0] && !g_network.travel_connection);
    }
    assert(!ip::bad && !ip::fallback && ip::batches == 4 && ip::states == 4 * kStates);
    assert(ip::queued == ip::states && ip::committed == ip::states);
    ip::requested = true;
    char line[256]{};
    assert(ip::summary(line, sizeof(line)) > 0);
    assert(std::strstr(line, "ready=1 batches=4 states=388 queued=388 committed=388 fallback=0 bad=0 overlapped=3"));
    ip::requested = false;

    // Neither a changed vector nor a nested dispatch can capture into an outer slice.
    ip::local = &slice;
    for (bool nested : {false, true}) {
        if (nested) ip::busy.test_and_set();
        vec.size = nested ? kStates : kStates + 1;
        g_network = {};
        ip::run_batch(nullptr, desc, nullptr);
        assert(ip::local == &slice && ip::busy.test() == nested);
        assert(g_network.calls == expected && !g_network.travel_connection);
        ip::busy.clear();
    }
    assert(ip::fallback == 2 && ip::batches == 4);
    ip::local = nullptr;

    // 4:Counters: only A and B change, with an entirely clean chunk between them.
    // Finishing B first must not produce the two transient travel_connection changes.
    ip::run_range = [](void*, void*, const int* range, const bool*) {
        for (int i = range[0]; i < range[1]; ++i) {
            if (i == 31) assert(ip::local->capture(state_order[0], 4, 0, 255));
            if (i == 96) assert(ip::local->capture(state_order[1], 4, 1, 254));
        }
    };
    ip::dispatch = [](void*, Byte* d, void*) {
        auto* ctx = ip::load<Byte*>(d, 0x88) + 8;
        const int a[]{0, 32}, clean[]{32, 96}, b[]{96, kStates};
        for (auto* range : {b, clean, a}) ip::on_range(ctx, nullptr, range, nullptr);
        assert(g_network.calls.empty());
    };
    g_network = {};
    ip::run_batch(nullptr, desc, nullptr);
    assert(g_network.calls == std::vector<RoadCall>(expected.begin(), expected.begin() + 2));
    assert(!g_network.travel_connection && !ip::bad);
    assert(ip::queued == 4 * kStates + 2 && ip::committed == ip::queued);

    // No road calls. Overlap at index 8 hides a missing last state from a length sum.
    unsigned calls = 0;
    ip::run_range = [](void*, void* counter, const int*, const bool*) {
        ++*static_cast<unsigned*>(counter);
    };
    ip::dispatch = [](void*, Byte* d, void* counter) {
        auto* ctx = ip::load<Byte*>(d, 0x88) + 8;
        const int a[]{0, 9}, b[]{8, kStates - 1};
        ip::on_range(ctx, counter, a, nullptr);
        ip::on_range(ctx, counter, b, nullptr);
    };
    ip::run_batch(nullptr, desc, &calls);
    assert(ip::bad && calls == 1);
    assert(!ip::eligible(desc));
    base[kMpRoleRva] = 1;
    apply_post_setup(base, words);
    assert(*words == kFlagSerialSinglePass);
    base[kMpRoleRva] = 0;
    assert(!ip::owner.load() && !ip::active && !ip::local && !ip::busy.test());
    ip::bad = 0;
    ip::dispatch = [](void*, Byte* d, void* counter) {
        auto* ctx = ip::load<Byte*>(d, 0x88) + 8;
        const int negative[]{-1, 0}, reversed[]{4, 2}, beyond[]{0, kStates + 1};
        ip::on_range(ctx, counter, nullptr, nullptr);
        for (auto* bounds : {negative, reversed, beyond}) ip::on_range(ctx, counter, bounds, nullptr);
    };
    ip::run_batch(nullptr, desc, &calls);
    assert(ip::bad && calls == 1);
    ip::bad = 0;
    ip::ready = false;
}
#endif

void test_rewrite_and_roles() {
    assert(parse_env_enabled(nullptr));
    assert(parse_env_enabled(L""));
    assert(parse_env_enabled(L"1"));
    assert(parse_env_enabled(L"00"));
    assert(!parse_env_enabled(L"0"));

    // Roles 1 & 2 flip bit 0 -> bit 1 while preserving upper bits.
    for (unsigned role : {1u, 2u}) {
        bool changed = false;
        assert(rewrite_flags(role, 0u, &changed) == 0u && !changed);
        assert(rewrite_flags(role, 1u, &changed) == 2u && changed);
        assert(rewrite_flags(role, 2u, &changed) == 2u && !changed);
        assert(rewrite_flags(role, 3u, &changed) == 2u && changed);
        assert(rewrite_flags(role, 0x15u, &changed) == 0x16u && changed);
        assert(rewrite_flags(role, 0x14u, &changed) == 0x14u && !changed);
    }

    // Roles 0, 3, 255 leave all flags untouched.
    for (unsigned role : {0u, 3u, 255u}) {
        bool changed = true;
        for (std::uint32_t f : {0u, 1u, 2u, 3u, 0x15u}) {
            assert(rewrite_flags(role, f, &changed) == f && !changed);
        }
    }
}

void test_prepare_and_hook() {
    std::vector<unsigned char> base_vec(kMpRoleRva + 16u, 0);
    unsigned char* base = base_vec.data();
#ifdef V3_PROFILE
    test_parallel_roads(base);
#endif

    // Explicit opt-out skips this hook.
    g_create_calls = 0;
    assert(SetEnvironmentVariableW(L"V3PERF_INFRA_SERIAL", L"1"));
    assert(install(base, false) && g_create_calls == 0 && !g_enabled.load());
    assert(!install(nullptr, true) && g_create_calls == 0 && !g_enabled.load());
    assert(SetEnvironmentVariableW(L"V3PERF_INFRA_SERIAL", L"0"));
    std::memcpy(base + kInfraTaskSetupRva, kInfraTaskSetupSig, 24);
    assert(install(base, true) && g_create_calls == 0 && !g_enabled.load());
    assert(SetEnvironmentVariableW(L"V3PERF_INFRA_SERIAL", nullptr));

    // Reject even a mismatch in the last signature byte before creating any hook.
    base[kInfraTaskSetupRva + 23] ^= 1u;
    assert(!install(base, true) && g_create_calls == 0 && !g_enabled.load());
    base[kInfraTaskSetupRva + 23] ^= 1u;

    // MH_CreateHook failure returns false and leaves g_enabled false.
    g_create_status = MH_ERROR_UNSUPPORTED_FUNCTION;
    assert(!install(base, true) && g_create_calls == 1 && !g_enabled.load());
    g_create_status = MH_OK;
    g_missing_original = true;
    assert(!install(base, true) && g_create_calls == 2 && !g_enabled.load());
    g_missing_original = false;
    assert(g_enable_calls == 0 && g_remove_calls == 1);

    // After the core batch is live, only this target may be enabled or removed.
    g_enable_status = MH_ERROR_MEMORY_PROTECT;
    assert(!install(base, true) && !g_enabled.load());
    assert(g_enable_calls == 1 && g_remove_calls == 2);
    g_enable_status = MH_OK;

    // Valid install enables hook on exact RVA.
    g_create_calls = 0;
    assert(install(base, true) && g_create_calls == 1 && g_enabled.load());
    assert(g_enable_calls == 2 && g_remove_calls == 2);
    assert(g_last_target == base + kInfraTaskSetupRva);

    // SP role=0 preserves parallel bit 0.
    base[kMpRoleRva] = 0;
    alignas(8) std::uint32_t storage[0xb8 / 4]{0x10u};
    auto& desc = storage[0];
    g_orig_set_flag = 1u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x11u && g_orig_calls == 1);

    // MP client role=1 flips bit 0 -> bit 1, preserving bit 4.
    base[kMpRoleRva] = 1;
    desc = 0x10u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x12u && g_orig_calls == 2);

    // MP host role=2 with bit0|bit1 -> bit1 only.
    base[kMpRoleRva] = 2;
    desc = 0x02u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x02u && g_orig_calls == 3);

    // MP host with bit 0 clear leaves flags untouched.
    desc = 0x04u;
    g_orig_set_flag = 0u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x04u && g_orig_calls == 4);

    // role > 2 leaves parallel bit 0 untouched.
    base[kMpRoleRva] = 3;
    desc = 0x00u;
    g_orig_set_flag = 1u;
    hook_setup(nullptr, &desc);
    assert(desc == 0x01u && g_orig_calls == 5);

    // Null desc is safe.
    base[kMpRoleRva] = 1;
    hook_setup(nullptr, nullptr);
    assert(g_orig_calls == 6);

    char line[128]{};
    assert(format_summary(line, sizeof(line), false, 99u) == 0);
    assert(format_summary(line, 10u, true, 99u) == 0);
#ifdef V3_PROFILE
    const std::size_t n = summary(line, sizeof(line));
    assert(n == std::strlen(line));
    assert(std::strcmp(line, "[diag_infra_fix] enabled=1 serialized=2\n") == 0);
#else
    assert(summary(line, sizeof(line)) == 0);
    const std::size_t n = format_summary(line, sizeof(line), true, 2u);
    assert(n == std::strlen(line));
    assert(std::strcmp(line, "[diag_infra_fix] enabled=1 serialized=2\n") == 0);
#endif
}

} // namespace

extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID target, LPVOID, LPVOID* original) {
    ++g_create_calls;
    g_last_target = target;
    if (original && !g_missing_original) *original = reinterpret_cast<LPVOID>(fake_orig_setup);
    return g_create_status;
}

extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID target) {
    assert(target && target == g_last_target && orig_setup == fake_orig_setup);
    ++g_enable_calls;
    return g_enable_status;
}

extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID target) {
    assert(target && target == g_last_target);
    ++g_remove_calls;
    return MH_OK;
}

int main() {
#ifdef V3_PROFILE
    SetEnvironmentVariableW(L"V3PERF_INFRA_PARALLEL", nullptr);
#endif
    test_rewrite_and_roles();
    test_prepare_and_hook();
    std::puts("ok: infra_sync_fix flags, role gating, env toggle, sig check, MH failure, summary");
    return 0;
}
