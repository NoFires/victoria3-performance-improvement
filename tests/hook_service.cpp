// Offline Win64 test. The task fixture and real host each link their own MinHook.
// No game, third-party plugins or production test exports are required.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include "../src/framework/src/hook_registry.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <thread>

using Target = int (WINAPI *)(int);

struct ObserverFixture {
    void *entry;
    int deliveries = 0;
};

#ifdef V3_TEST_OBSERVER_DLL
// Fill the event quota, then fault on the first sample. All remaining
// subscriptions must disappear before they can receive that sample.
V3MF_PLUGIN_MANIFEST("test.observer", "1.0", "V3MF", "Faulting observer", "*");
static const V3MF_API *host;
static void fail_sample(const char*, void*, void *user) {
    ++static_cast<ObserverFixture*>(user)->deliveries;
    RaiseException(0xE0420001, 0, 0, nullptr);
}

static void arm(const char*, void *data, void*) {
    auto fixture = static_cast<ObserverFixture*>(data);
    // The ordinary test.arm subscription already uses one slot.
    for (unsigned i = 1; i < V3MF_QUOTA_EVENTS; ++i)
        assert(host->subscribe_hook(fixture->entry, fail_sample, fixture) == V3MF_OK);
    assert(host->subscribe_hook(fixture->entry, fail_sample, fixture) == V3MF_EQUOTA);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    host = api;
    return api->on_event("test.arm", arm, nullptr);
}
#elif defined(V3_TEST_TASK_DLL)
static Target original;
static std::atomic<uint64_t> calls;
static int WINAPI count_call(int value) {
    ++calls;
    return original(value);
}

extern "C" __declspec(dllexport) MH_STATUS WINAPI operation(char op, void *target) {
    switch (op) {
    case 'i': return MH_Initialize();
    case 'c': {
        auto rc = MH_CreateHook(target, reinterpret_cast<void*>(count_call),
                                reinterpret_cast<void**>(&original));
        if (rc == MH_OK) v3_hook_counter(target, "test.calls", []() -> uint64_t { return calls.load(); });
        return rc;
    }
    case 'e': return MH_EnableHook(target);
    case 'd': return MH_DisableHook(target);
    case 'r': return MH_RemoveHook(target);
    case 'u': return MH_Uninitialize();
    default: return MH_UNKNOWN;
    }
}
extern "C" __declspec(dllexport) int WINAPI registry_op(char op, const void *target, uint32_t kind, size_t size) {
    switch (op) {
    case 'c': return v3_hook_claim(target, kind, size);
    case 'a': v3_hook_update(target, kind, V3MF_HOOK_ACTIVE, 1u); return V3MF_OK;
    case 'R': v3_hook_update(target, kind, V3MF_HOOK_RETAINED, 0u); return V3MF_OK;
    case 'r': v3_hook_release(target, kind); return V3MF_OK;
    default: return V3MF_EARG;
    }
}
#else
using Operation = MH_STATUS (WINAPI *)(char, void*);
using RegistryOp = int (WINAPI *)(char, const void*, uint32_t, size_t);
static Operation task;
static RegistryOp task_reg;
static const V3MF_API *api;
static volatile int seed = 42;
static int safe_calls, observed;
static uint64_t latest;
static DWORD main_tid;

__attribute__((noinline, aligned(32))) static int WINAPI sample(int x) { return x + seed; }
__attribute__((noinline, aligned(32))) static int WINAPI other(int x) { return x - seed; }
static Target volatile invoke = sample;
static void *const target = reinterpret_cast<void*>(sample);
static void *const independent = reinterpret_cast<void*>(other);
static void pre(V3MF_HookCall*) { ++safe_calls; }

template<class T>
static T symbol(HMODULE mod, const char *name) {
    auto proc = GetProcAddress(mod, name);
    assert(proc);
    T fn;
    std::memcpy(&fn, &proc, sizeof(fn));
    return fn;
}

static void load_tasks() {
    auto mod = LoadLibraryW(L".\\V3TaskQueue.dll");
    assert(mod);
    task = symbol<Operation>(mod, "operation");
    task_reg = symbol<RegistryOp>(mod, "registry_op");
    assert(task('i', nullptr) == MH_OK);
}

static void load_host() {
    auto mod = LoadLibraryW(L".\\V3ModFramework.dll");
    assert(mod);
    assert(symbol<v3mf_host_init_sync_fn>(mod, "v3mf_host_init_sync")() == V3MF_OK);
    api = symbol<v3mf_get_api_fn>(mod, "v3mf_get_api")();
    assert(V3MF_HAS(api, unsubscribe_hook));
}

static V3MF_HookInfo query(const void *address, int expected = V3MF_OK) {
    V3MF_HookInfo info{};
    info.struct_size = sizeof(info);
    assert(api->query_hook(address, &info) == expected);
    return info;
}

static void watch(const char *event, void *data, void*) {
    auto info = static_cast<const V3MF_HookInfo*>(data);
    assert(GetCurrentThreadId() == main_tid);
    assert(strcmp(event, V3MF_EVENT_HOOK_SAMPLE) == 0);
    assert(info && info->target == target && info->kind == V3MF_HOOK_TASK);
    latest = info->value;
    assert(query(target).value == latest);
    if (++observed == 2) assert(api->unsubscribe_hook(target, watch, nullptr) == V3MF_OK);
}

static void poll() {
    MSG msg{};
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
}

static void verify_task_claim() {
    assert(query(target).state == V3MF_HOOK_PREPARED);
    assert(api->hook_safe(target, pre, nullptr, nullptr) == V3MF_EHOOK_CONFLICT);
    void *orig = nullptr;
    assert(api->hook_raw(target, independent, &orig) == V3MF_EHOOK_CONFLICT && !orig);
    assert(api->unhook(target) == V3MF_ENOTFOUND);
    const auto p = reinterpret_cast<uintptr_t>(target);
    // Both ends, including the possible x64 hot-patch area and a crossing range.
    unsigned char bytes[8]{};
    assert(api->patch_bytes(reinterpret_cast<void*>(p - 10), bytes, 6) == V3MF_EHOOK_CONFLICT);
    assert(api->patch_bytes(reinterpret_cast<void*>(p + 4), bytes, 1) == V3MF_EHOOK_CONFLICT);
    assert(invoke(1) == 43);
    assert(task('e', MH_ALL_HOOKS) == MH_OK);
    assert(query(target).state == V3MF_HOOK_ACTIVE);
    assert(api->hook_safe(target, pre, nullptr, nullptr) == V3MF_EHOOK_CONFLICT);
    V3MF_HookInfo too_small{};
    assert(api->query_hook(target, &too_small) == V3MF_EARG);
    unsigned matches = 0;
    assert(api->enum_hooks([](const V3MF_HookInfo *info, void *user) {
        if (info->target != target) return;
        assert(query(target).kind == V3MF_HOOK_TASK); // enumeration is reentrant
        assert(!strcmp(info->counter, "test.calls"));
        ++*static_cast<unsigned*>(user);
    }, &matches) >= 1 && matches == 1);
    ObserverFixture fixture{target};
    assert(api->emit_event("test.arm", &fixture) == V3MF_OK);
    assert(api->subscribe_hook(target, watch, nullptr) == V3MF_OK);
    assert(invoke(3) == 45 && invoke(4) == 46 && observed == 0);
    poll();
    assert(fixture.deliveries == 1 && observed == 1 && latest == 2);
    assert(api->emit_event(V3MF_EVENT_HOOK_SAMPLE, nullptr) == V3MF_EPERM && observed == 1);
    assert(invoke(8) == 50);
    Sleep(270);
    poll();
    assert(observed == 2 && latest == 3);
    assert(invoke(9) == 51);
    Sleep(270);
    poll();
    assert(fixture.deliveries == 1 && observed == 2);

    // Disabling a task batch must leave unrelated framework targets intact.
    assert(api->hook_safe(independent, pre, nullptr, nullptr) == V3MF_OK);
    assert(task('d', MH_ALL_HOOKS) == MH_OK);
    assert(query(target).state == V3MF_HOOK_RETAINED);
    assert(api->hook_safe(target, pre, nullptr, nullptr) == V3MF_EHOOK_CONFLICT);
    assert(api->subscribe_hook(target, watch, nullptr) == V3MF_EPERM);
    assert(task('e', target) == MH_OK);
    assert(query(target).state == V3MF_HOOK_ACTIVE);
    assert(task('r', target) == MH_OK);
    query(target, V3MF_ENOTFOUND);
    assert(api->subscribe_hook(target, watch, nullptr) == V3MF_ENOTFOUND);
    assert(task('c', target) == MH_OK);
    assert(task('u', nullptr) == MH_OK);
    query(target, V3MF_ENOTFOUND);
    assert(query(independent).kind == V3MF_HOOK_SAFE);
    assert(api->unhook(independent) == V3MF_OK);
    assert(task('i', nullptr) == MH_OK);
}

static void verify_framework_claim() {
    assert(api->hook_safe(target, pre, nullptr, nullptr) == V3MF_OK);
    assert(api->hook_safe(target, pre, nullptr, nullptr) == V3MF_OK);
    assert(query(target).writers == 2);
    assert(api->subscribe_hook(target, watch, nullptr) == V3MF_EPERM);
    assert(task('c', target) == MH_ERROR_ALREADY_CREATED);
    assert(task('r', target) == MH_ERROR_NOT_CREATED);
    assert(invoke(2) == 44 && safe_calls == 2);
    assert(api->unhook(target) == V3MF_OK);
    query(target, V3MF_ENOTFOUND);
    void *orig = nullptr;
    assert(api->hook_raw(target, independent, &orig) == V3MF_OK && orig);
    assert(query(target).kind == V3MF_HOOK_RAW && invoke(45) == 3);
    assert(task('c', target) == MH_ERROR_ALREADY_CREATED);
    assert(api->unhook(target) == V3MF_OK && invoke(1) == 43);

    // Creation failure releases a provisional claim. An actual patch blocks
    // a later task or host hook before MinHook reads the target.
    unsigned char data[16]{};
    assert(task('c', data) == MH_ERROR_NOT_EXECUTABLE);
    query(data, V3MF_ENOTFOUND);
    static unsigned char buffer[16];
    unsigned char value = 7;
    assert(api->patch_bytes(buffer, &value, 1) == V3MF_OK && buffer[0] == 7);
    assert(api->patch_bytes(buffer, &value, 1) == V3MF_EHOOK_CONFLICT);
    assert(api->patch_bytes(buffer+1, &value, 1) == V3MF_OK);
    assert(task('c', buffer) == MH_ERROR_ALREADY_CREATED);
    assert(api->hook_safe(buffer, pre, nullptr, nullptr) == V3MF_EHOOK_CONFLICT);
}

static void race_claims() {
    for (int i = 0; i < 12; ++i) {
        std::atomic<bool> start{};
        MH_STATUS result = MH_UNKNOWN;
        std::thread worker([&] {
            while (!start.load()) SwitchToThread();
            result = task('c', target);
        });
        start.store(true);
        int other_rc = api->hook_safe(target, pre, nullptr, nullptr);
        worker.join();
        if (result == MH_OK) {
            assert(other_rc == V3MF_EHOOK_CONFLICT);
            assert(task('r', target) == MH_OK);
        } else {
            assert(result == MH_ERROR_ALREADY_CREATED && other_rc == V3MF_OK);
            assert(api->unhook(target) == V3MF_OK);
        }
        query(target, V3MF_ENOTFOUND);
    }
}

static void verify_capacity_and_retained() {
    // 1. Verify framework 512 patch-log quota (2 entries were already applied in verify_framework_claim).
    static unsigned char patch_pool[520]{};
    const unsigned char mark = 0x5Au;
    unsigned applied = 0;
    for (unsigned i = 0; i < 512; ++i) {
        int rc = api->patch_bytes(&patch_pool[i], &mark, 1);
        if (rc == V3MF_OK) {
            assert(patch_pool[i] == mark);
            ++applied;
        } else {
            assert(rc == V3MF_EQUOTA);
            break;
        }
    }
    assert(applied == 510); // 2 prior patches + 510 new patches == 512 V3MF_PATCH_MAX_LOGS
    assert(api->patch_bytes(&patch_pool[515], &mark, 1) == V3MF_EQUOTA);

    // 2. Verify shared hook_registry expanded capacity to 2048 (> legacy 1024) + RETAINED visibility.
    int baseline = api->enum_hooks([](const V3MF_HookInfo*, void*) {}, nullptr);
    assert(baseline >= 512 && baseline < 2048);

    static unsigned char reg_pool[2200 * 16]{};
    const unsigned fill = static_cast<unsigned>(2048 - baseline);
    assert(fill > 1024); // Proves expansion past legacy 1024 limit.
    for (unsigned i = 0; i < fill; ++i) {
        const void *addr = &reg_pool[i * 16];
        assert(task_reg('c', addr, V3MF_HOOK_PATCH, 4) == V3MF_OK);
        assert(task_reg(i == 0 ? 'R' : 'a', addr, V3MF_HOOK_PATCH, 0) == V3MF_OK);
    }
    assert(task_reg('c', &reg_pool[fill * 16], V3MF_HOOK_PATCH, 4) == V3MF_EQUOTA);
    assert(api->enum_hooks([](const V3MF_HookInfo*, void*) {}, nullptr) == 2048);

    // RETAINED entry registered in V3TaskQueue.dll is visible and blocks framework hooks.
    const V3MF_HookInfo retained = query(&reg_pool[0]);
    assert(retained.kind == V3MF_HOOK_PATCH && retained.state == V3MF_HOOK_RETAINED && retained.writers == 0);
    assert(api->hook_safe(&reg_pool[0], pre, nullptr, nullptr) == V3MF_EHOOK_CONFLICT);

    // Releasing one slot frees capacity for a subsequent claim.
    assert(task_reg('r', &reg_pool[1 * 16], V3MF_HOOK_PATCH, 0) == V3MF_OK);
    assert(task_reg('c', &reg_pool[fill * 16], V3MF_HOOK_PATCH, 4) == V3MF_OK);
    assert(task_reg('c', &reg_pool[(fill + 1) * 16], V3MF_HOOK_PATCH, 4) == V3MF_EQUOTA);

    // Clean up all temporary registry entries created by this test.
    assert(task_reg('r', &reg_pool[fill * 16], V3MF_HOOK_PATCH, 0) == V3MF_OK);
    for (unsigned i = 0; i < fill; ++i) {
        if (i == 1) continue;
        assert(task_reg('r', &reg_pool[i * 16], V3MF_HOOK_PATCH, 0) == V3MF_OK);
    }
    assert(api->enum_hooks([](const V3MF_HookInfo*, void*) {}, nullptr) == baseline);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    main_tid = GetCurrentThreadId();
    SetEnvironmentVariableW(L"V3MF_ALLOW_HOST", L"1");
    SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", nullptr);
    SetEnvironmentVariableW(L"V3MF_USER_DIR", L".\\empty");
    if (!strcmp(argv[1], "host-first")) {
        load_host();
        assert(api->hook_safe(target, pre, nullptr, nullptr) == V3MF_OK);
        load_tasks();
        assert(task('c', target) == MH_ERROR_ALREADY_CREATED);
        assert(api->unhook(target) == V3MF_OK);
        assert(task('c', target) == MH_OK);
    } else {
        load_tasks();
        assert(task('c', target) == MH_OK);
        load_host();
    }
    verify_task_claim();
    verify_framework_claim();
    race_claims();
    verify_capacity_and_retained();
    assert(task('u', nullptr) == MH_OK);
    std::printf("PASS hook service: %s, ownership, observers, rollback, races, capacity\n", argv[1]);
}
#endif
