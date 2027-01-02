// Run real official plugin entry points with isolated host and worker substitutes.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <windows.h>
#include <cassert>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include "../src/framework/include/v3mf.h"
#include "../src/framework/sdk/v3mf_performance.h"
#include "../src/performance/scheduling/features.hpp"
#include "../src/performance/scheduling/pace.hpp"
#include "../src/performance/wait/policy.hpp"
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

// v3_simulation.cpp and v3_rendering.cpp store their published table in a function-local
// static const, so instantiate separate translation-unit-local copies for distinct boot cases.
namespace sim_case_player {
#define v3mf_plugin_load load_sim_player
#define v3mf_plugin_manifest sim_manifest_player
#include "../src/performance/plugins/v3_simulation.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}
namespace sim_case_profile {
#define v3mf_plugin_load load_sim_profile
#define v3mf_plugin_manifest sim_manifest_profile
#include "../src/performance/plugins/v3_simulation.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}
namespace sim_case_subset {
#define v3mf_plugin_load load_sim_subset
#define v3mf_plugin_manifest sim_manifest_subset
#include "../src/performance/plugins/v3_simulation.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}
namespace sim_case_quick {
#define v3mf_plugin_load load_sim_quick
#define v3mf_plugin_manifest sim_manifest_quick
#include "../src/performance/plugins/v3_simulation.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}

namespace ren_case_default {
#define v3mf_plugin_load load_ren_default
#define v3mf_plugin_manifest ren_manifest_default
#include "../src/performance/plugins/v3_rendering.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}
namespace ren_case_memonly {
#define v3mf_plugin_load load_ren_memonly
#define v3mf_plugin_manifest ren_manifest_memonly
#include "../src/performance/plugins/v3_rendering.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}
namespace ren_case_high_invalid {
#define v3mf_plugin_load load_ren_high_invalid
#define v3mf_plugin_manifest ren_manifest_high_invalid
#include "../src/performance/plugins/v3_rendering.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}
namespace ren_case_low_clamp {
#define v3mf_plugin_load load_ren_low_clamp
#define v3mf_plugin_manifest ren_manifest_low_clamp
#include "../src/performance/plugins/v3_rendering.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}
namespace ren_case_zero_mp {
#define v3mf_plugin_load load_ren_zero_mp
#define v3mf_plugin_manifest ren_manifest_zero_mp
#include "../src/performance/plugins/v3_rendering.cpp"
#undef v3mf_plugin_manifest
#undef v3mf_plugin_load
}

static V3PerfBootV1 boot{sizeof(boot), 1, v3::feature::player, 0, 0, 0};
static const V3PerfSchedulerV1* scheduler;
static const V3PerfMemoryV1* memory;
static const V3PerfSimulationV1* simulation;
static const V3PerfRenderingV1* rendering;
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

static void check_manifest_contract(const V3MF_PluginManifest* m, const char* expected_id) {
    assert(!std::strcmp(m->id, expected_id));
    assert(m->min_api_version == 2u && m->flags == V3MF_FLAG_EARLY_INIT);
    assert(!m->dependencies);
    assert(!m->capabilities || !std::strcmp(m->capabilities, "config"));
}

int main() {
    check_manifest_contract(&scheduler_manifest, "v3_scheduler");
    check_manifest_contract(&memory_manifest, "v3_memory");
    check_manifest_contract(&sim_case_player::sim_manifest_player, "v3_simulation");
    check_manifest_contract(&ren_case_default::ren_manifest_default, "v3_rendering");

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
        } else if (!std::strcmp(name, V3PERF_MEMORY_SERVICE)) {
            if (memory) return V3MF_EEXIST;
            memory = static_cast<const V3PerfMemoryV1*>(table);
        } else if (!std::strcmp(name, V3PERF_SIMULATION_SERVICE)) {
            simulation = static_cast<const V3PerfSimulationV1*>(table);
        } else if (!std::strcmp(name, V3PERF_RENDERING_SERVICE)) {
            rendering = static_cast<const V3PerfRenderingV1*>(table);
        } else {
            assert(false);
        }
        return V3MF_OK;
    };
    for (auto load : {load_scheduler, load_memory,
                      sim_case_player::load_sim_player, ren_case_default::load_ren_default}) {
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
    assert(!scheduler && !memory && !simulation && !rendering && !on_exit && !prepared && !applied);
    api.struct_size = sizeof(api);
    api.is_early_init_phase = [] { return 1; };
    api.get_service = [](const char* name) -> const void* {
        assert(!std::strcmp(name, V3PERF_BOOT_SERVICE));
        return &boot;
    };

    // v3_memory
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

    // v3_scheduler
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

    // v3_simulation: profile=0 & player -> player_paths=1, calibrated wait policy.
    boot = {sizeof(boot), 1, v3::feature::player, 0, 0, 0};
    simulation = nullptr;
    assert(sim_case_player::load_sim_player(&api) == V3MF_OK);
    assert(simulation && simulation->abi_version == 1 && simulation->struct_size == sizeof(*simulation));
    assert(simulation->player_paths == 1);
    assert((simulation->mask & v3::feature::wait) != 0);
    assert((simulation->mask & (v3::feature::compact_save | v3::feature::smart_pace)) == 0);
    assert(simulation->wait_rounds > 0 && simulation->wait_cap > 0);
    const uint64_t player_sim_mask = simulation->mask;
    const uint32_t normal_wait_cap = simulation->wait_cap;

    // v3_simulation: profile=1 -> player_paths=0 even when requested == player.
    boot = {sizeof(boot), 1, v3::feature::player, 1, 0, 1};
    simulation = nullptr;
    assert(sim_case_profile::load_sim_profile(&api) == V3MF_OK);
    assert(simulation && simulation->player_paths == 0 && simulation->mask == player_sim_mask);

    // v3_simulation: subset of player -> player_paths=0.
    boot = {sizeof(boot), 1, v3::feature::player ^ v3::feature::queue_eval_fast, 0, 1, 0};
    simulation = nullptr;
    assert(sim_case_subset::load_sim_subset(&api) == V3MF_OK);
    assert(simulation && simulation->player_paths == 0);
    assert(simulation->mask == (player_sim_mask ^ v3::feature::queue_eval_fast));

    // v3_simulation: quick_wait calibration (ignores non-simulation pool bit).
    boot = {sizeof(boot), 1, v3::feature::quick_wait | v3::feature::pool, 0, 1, 0};
    simulation = nullptr;
    assert(sim_case_quick::load_sim_quick(&api) == V3MF_OK);
    assert(simulation && simulation->mask == v3::feature::quick_wait && simulation->player_paths == 0);
    assert(simulation->wait_rounds > 0 && simulation->wait_cap > 0 &&
           simulation->wait_cap <= normal_wait_cap);

    // v3_rendering: default intervals & scene_caches=1.
    SetEnvironmentVariableW(L"V3PERF_PACE_MS", nullptr);
    SetEnvironmentVariableW(L"V3PERF_PACE_MAX_MS", nullptr);
    SetEnvironmentVariableW(L"V3PERF_MP_PACE_MS", nullptr);
    boot = {sizeof(boot), 1, v3::feature::player, 0, 0, 0};
    rendering = nullptr;
    assert(ren_case_default::load_ren_default(&api) == V3MF_OK);
    assert(rendering && rendering->abi_version == 1 && rendering->struct_size == sizeof(*rendering));
    assert(rendering->scene_caches == 1);
    assert(rendering->pace_ms == v3::pace::kDefaultPaceMs);
    assert(rendering->pace_max_ms == v3::pace::kDefaultPaceMaxMs);
    assert(rendering->mp_pace_ms == v3::pace::kDefaultMpPaceMs);
    assert((rendering->mask | player_sim_mask | v3::feature::compact_save) == v3::feature::player);

    // v3_rendering: memory_only disables scene_caches and selects 0 rendering bits.
    boot = {sizeof(boot), 1, v3::feature::memory_only, 0, 1, 0};
    rendering = nullptr;
    assert(ren_case_memonly::load_ren_memonly(&api) == V3MF_OK);
    assert(rendering && rendering->scene_caches == 0 && rendering->mask == 0);

    // v3_rendering: clamp high PACE_MS to 100, clamp PACE_MAX_MS >= base (100), fallback invalid MP_PACE_MS to 50.
    boot = {sizeof(boot), 1, v3::feature::player, 0, 0, 0};
    assert(SetEnvironmentVariableW(L"V3PERF_PACE_MS", L"999"));
    assert(SetEnvironmentVariableW(L"V3PERF_PACE_MAX_MS", L"10"));
    assert(SetEnvironmentVariableW(L"V3PERF_MP_PACE_MS", L"invalid"));
    rendering = nullptr;
    assert(ren_case_high_invalid::load_ren_high_invalid(&api) == V3MF_OK);
    assert(rendering && rendering->pace_ms == 100u && rendering->pace_max_ms == 100u &&
           rendering->mp_pace_ms == v3::pace::kDefaultMpPaceMs);

    // v3_rendering: low clamps (PACE_MS=0 allowed, PACE_MAX_MS>=16, nonzero MP_PACE_MS clamped to >=25).
    assert(SetEnvironmentVariableW(L"V3PERF_PACE_MS", L"0"));
    assert(SetEnvironmentVariableW(L"V3PERF_PACE_MAX_MS", L"5"));
    assert(SetEnvironmentVariableW(L"V3PERF_MP_PACE_MS", L"10"));
    rendering = nullptr;
    assert(ren_case_low_clamp::load_ren_low_clamp(&api) == V3MF_OK);
    assert(rendering && rendering->pace_ms == 0u && rendering->pace_max_ms == 16u &&
           rendering->mp_pace_ms == 25u);

    // v3_rendering: MP_PACE_MS=0 disables MP pacing, PACE_MAX_MS>250 clamped to 250.
    assert(SetEnvironmentVariableW(L"V3PERF_PACE_MS", L"bad"));
    assert(SetEnvironmentVariableW(L"V3PERF_PACE_MAX_MS", L"999"));
    assert(SetEnvironmentVariableW(L"V3PERF_MP_PACE_MS", L"0"));
    rendering = nullptr;
    assert(ren_case_zero_mp::load_ren_zero_mp(&api) == V3MF_OK);
    assert(rendering && rendering->pace_ms == v3::pace::kDefaultPaceMs &&
           rendering->pace_max_ms == 250u && rendering->mp_pace_ms == 0u);

    SetEnvironmentVariableW(L"V3PERF_PACE_MS", nullptr);
    SetEnvironmentVariableW(L"V3PERF_PACE_MAX_MS", nullptr);
    SetEnvironmentVariableW(L"V3PERF_MP_PACE_MS", nullptr);
}
