// Run both real plugin entry points with isolated host and worker substitutes.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <initializer_list>
#include "../src/performance/memory/options.hpp"

#define v3mf_plugin_load load_scheduler
#define v3mf_plugin_manifest scheduler_manifest
#include "../src/performance/plugins/v3_scheduler.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
#define v3mf_plugin_load load_memory
#define v3mf_plugin_manifest memory_manifest
#include "../src/performance/plugins/v3_memory.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load

static V3PerfBootV1 boot{sizeof(boot), 1, v3::feature::player, 0, 0, 0};
static const V3PerfSchedulerV1* scheduler;
static const V3PerfMemoryV1* memory;
static v3mf_event_fn on_exit;
static int samples, stops, prepared, applied, warnings;

extern "C" unsigned WINAPI V3ScheduleSample() { return ++samples == 1 ? 0u : 4u; }
extern "C" void WINAPI V3ScheduleStop() { ++stops; }
extern "C" BOOL WINAPI V3PrepareMemory() {
    ++prepared;
    return v3::memory::prepare_environment();
}
extern "C" BOOL WINAPI V3ApplyMemoryDefaults() {
    assert(prepared == 1 && v3::memory::expected_segment_delay() == 42);
    ++applied;
    return FALSE; // Unsupported table still permits observations.
}
extern "C" BOOL WINAPI V3MemorySnapshot(int* out) {
    if (!out) return FALSE;
    out[2] = 42;
    return TRUE;
}
extern "C" BOOL WINAPI V3CommitSnapshot(unsigned long long* out) {
    if (!out) return FALSE;
    out[3] = 9;
    return TRUE;
}

static void log_warning(int level, const char* tag, const char*, ...) {
    assert(level == V3MF_LOG_WARN && !std::strcmp(tag, "v3_memory"));
    ++warnings;
}

int main() {
    assert(!std::strcmp(scheduler_manifest.id, "v3_scheduler"));
    assert(!std::strcmp(memory_manifest.id, "v3_memory"));
    for (auto* m : {&scheduler_manifest, &memory_manifest}) {
        assert(m->min_api_version == 2 && m->flags == V3MF_FLAG_EARLY_INIT);
        assert(!m->capabilities && !m->dependencies);
    }
    V3MF_API api{};
    api.api_version = 2;
    api.log = log_warning;
    api.on_event = [](const char* name, v3mf_event_fn fn, void*) {
        assert(!std::strcmp(name, V3MF_EVENT_PROCESS_EXIT));
        on_exit = fn;
        return V3MF_OK;
    };
    api.register_service = [](const char* name, const void* table) {
        if (!std::strcmp(name, V3PERF_SCHEDULER_SERVICE)) {
            scheduler = static_cast<const V3PerfSchedulerV1*>(table);
        } else {
            assert(!std::strcmp(name, V3PERF_MEMORY_SERVICE));
            if (memory) return V3MF_EEXIST;
            memory = static_cast<const V3PerfMemoryV1*>(table);
        }
        return V3MF_OK;
    };
    for (auto load : {load_scheduler, load_memory}) {
        auto invalid = api;
        assert(load(nullptr) == V3MF_EARG);
        invalid.is_early_init_phase = [] { return 0; };
        invalid.struct_size = offsetof(V3MF_API, get_service_from) - 1;
        assert(load(&invalid) == V3MF_EARG);
        invalid.struct_size = sizeof(api);
        assert(load(&invalid) == V3MF_EPERM);
        invalid.is_early_init_phase = [] { return 1; };
        assert(load(&invalid) == V3MF_ENOTFOUND);
    }
    assert(!scheduler && !memory && !on_exit && !prepared && !applied);
    api.struct_size = sizeof(api);
    api.is_early_init_phase = [] { return 1; };
    api.get_service = [](const char* name) -> const void* {
        assert(!std::strcmp(name, V3PERF_BOOT_SERVICE));
        return &boot;
    };

    boot.requested |= v3::feature::pool;
    assert(SetEnvironmentVariableW(v3::memory::kSegmentDelay, L"42"));
    assert(!load_memory(&api));
    assert(memory && memory->abi_version == 1 && memory->struct_size == sizeof(*memory));
    assert(memory->mask == (v3::feature::compact_save | v3::feature::pool));
    assert(load_memory(&api) == V3MF_EEXIST && prepared == 1 && applied == 1 && warnings == 1);
    int values[3]{};
    unsigned long long counters[4]{};
    assert(memory->snapshot(values) && values[2] == 42 && !memory->snapshot(nullptr));
    assert(memory->commit(counters) && counters[3] == 9 && !memory->commit(nullptr));

    boot.record = boot.explicit_mode = 1;
    assert(SetEnvironmentVariableW(L"V3PERF_TEST_SCHEDULER", L"1"));
    assert(!load_scheduler(&api) && scheduler && !scheduler->active && !scheduler->sample());
    scheduler->stop();
    boot.requested |= v3::feature::mp_resync_guard;
    assert(SetEnvironmentVariableW(L"V3PERF_TEST_SCHEDULER", L"11"));
    assert(!load_scheduler(&api) && !scheduler->active && !scheduler->sample());
    assert(!on_exit && !samples && !stops);
    assert(SetEnvironmentVariableW(L"V3PERF_TEST_SCHEDULER", L"1"));
    assert(!load_scheduler(&api) && scheduler->active && on_exit);
    boot = {sizeof(boot), 1, v3::feature::player, 0, 0, 0};
    on_exit = nullptr;
    assert(!load_scheduler(&api) && scheduler->active && on_exit);
    assert(scheduler->abi_version == 1 && scheduler->struct_size == sizeof(*scheduler));
    assert(!samples && !scheduler->sample() && scheduler->sample() == 4);
    on_exit(V3MF_EVENT_PROCESS_EXIT, nullptr, nullptr);
    scheduler->stop();
    assert(!scheduler->sample() && samples == 2 && stops == 1);
}
