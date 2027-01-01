#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_performance.h"
#include "../scheduling/features.hpp"
#include <windows.h>

V3MF_PLUGIN_MANIFEST_EX("v3_scheduler", "1.0.0", "V3Performance",
                        "Sample worker activity and manage ideal processor hints",
                        "*", NULL, NULL, V3MF_FLAG_EARLY_INIT, 2u);

extern "C" unsigned WINAPI V3ScheduleSample();
extern "C" void WINAPI V3ScheduleStop();

namespace {
// The engine samples once per second. Process exit may run on another thread.
SRWLOCK scheduler_lock = SRWLOCK_INIT;
bool stopped = false;

unsigned sample() {
    AcquireSRWLockExclusive(&scheduler_lock);
    const unsigned active = stopped ? 0 : V3ScheduleSample();
    ReleaseSRWLockExclusive(&scheduler_lock);
    return active;
}

void stop() {
    AcquireSRWLockExclusive(&scheduler_lock);
    if (!stopped) {
        stopped = true;
        V3ScheduleStop();
    }
    ReleaseSRWLockExclusive(&scheduler_lock);
}

bool sampling_enabled(const V3PerfBootV1& boot) {
    if (!boot.explicit_mode) return true;
    if (!boot.record || !(boot.requested & v3::feature::mp_resync_guard)) return false;
    wchar_t opt[2]{};
    return GetEnvironmentVariableW(L"V3PERF_TEST_SCHEDULER", opt, 2) == 1 && opt[0] == L'1';
}
} // namespace

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API* api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2 ||
        !V3MF_HAS(api, register_service) || !V3MF_HAS(api, on_event)) return V3MF_EARG;
    if (!api->is_early_init_phase()) return V3MF_EPERM;
    const auto* boot = v3perf_boot_get(api);
    if (!boot) return V3MF_ENOTFOUND;

    static const V3PerfSchedulerV1 enabled{sizeof(enabled), 1, sample, stop, 1};
    static const V3PerfSchedulerV1 disabled{sizeof(disabled), 1, [] { return 0u; }, [] {}, 0};
    if (!sampling_enabled(*boot))
        return api->register_service(V3PERF_SCHEDULER_SERVICE, &disabled);
    const int rc = api->on_event(V3MF_EVENT_PROCESS_EXIT,
                                 [](const char*, void*, void*) { stop(); }, nullptr);
    if (rc != V3MF_OK) return rc;
    return api->register_service(V3PERF_SCHEDULER_SERVICE, &enabled);
}
