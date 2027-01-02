#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_config.h"
#include "../../framework/sdk/v3mf_ini.h"
#include "../../framework/sdk/v3mf_performance.h"
#include "../scheduling/features.hpp"
#include <windows.h>
#include <cstdio>
#include <cwchar>

V3MF_PLUGIN_MANIFEST_EX("v3_scheduler", "1.0.0", "V3Performance",
                        "Sample worker activity and manage ideal processor hints",
                        "*", NULL, "config", V3MF_FLAG_EARLY_INIT, 2u);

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

bool sched_env_unset(const wchar_t* name) noexcept {
    wchar_t buf[2]{};
    return GetEnvironmentVariableW(name, buf, 2) == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND;
}

void sched_apply_saved_config(const V3MF_API* api) noexcept {
    if (!V3MF_HAS(api, framework_dir_w) || !sched_env_unset(L"V3PERF_AUTO_TASKTHREADS")) return;
    const wchar_t* dir = api->framework_dir_w();
    if (!dir || !*dir) return;
    const size_t dir_len = std::wcslen(dir);
    const wchar_t* sep = (dir[dir_len - 1] == L'\\' || dir[dir_len - 1] == L'/') ? L"" : L"\\";
    wchar_t path[1024]{};
    if (std::swprintf(path, 1024, L"%ls%lsframework.ini", dir, sep) <= 0) return;
    HANDLE hf = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return;
    char buf[65536]{};
    DWORD got = 0;
    const BOOL ok = ReadFile(hf, buf, static_cast<DWORD>(sizeof(buf) - 1), &got, nullptr);
    CloseHandle(hf);
    if (!ok || got == 0) return;
    buf[got] = '\0';
    char val[32]{};
    if (v3mf_ini_get_str(buf, got, "cfg.v3_scheduler", "auto_taskthreads", val, sizeof(val), nullptr)) {
        const int on = v3mf_ini_get_bool(buf, got, "cfg.v3_scheduler", "auto_taskthreads", 1);
        SetEnvironmentVariableW(L"V3PERF_AUTO_TASKTHREADS", on ? L"1" : L"0");
    }
}

void sched_on_main_ready(const char*, void*, void* user) {
    const auto* api = static_cast<const V3MF_API*>(user);
    const V3MF_Config* cfg = v3mf_config_get(api);
    if (!cfg) return;
    V3MF_Option opt{};
    opt.struct_size = static_cast<uint32_t>(sizeof(opt));
    opt.kind = V3MF_CONFIG_BOOL;
    opt.flags = V3MF_CONFIG_RESTART;
    opt.key = "auto_taskthreads";
    opt.label = "V3MF_PERF_AUTO_THREADS";
    opt.initial = 1;
    (void)cfg->define(&opt);
}
} // namespace

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API* api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2 ||
        !V3MF_HAS(api, register_service) || !V3MF_HAS(api, on_event)) return V3MF_EARG;
    if (!api->is_early_init_phase()) return V3MF_EPERM;
    const auto* boot = v3perf_boot_get(api);
    if (!boot) return V3MF_ENOTFOUND;

    sched_apply_saved_config(api);

    static const V3PerfSchedulerV1 enabled{sizeof(enabled), 1, sample, stop, 1};
    static const V3PerfSchedulerV1 disabled{sizeof(disabled), 1, [] { return 0u; }, [] {}, 0};
    int rc = V3MF_OK;
    if (!sampling_enabled(*boot)) {
        rc = api->register_service(V3PERF_SCHEDULER_SERVICE, &disabled);
    } else {
        rc = api->on_event(V3MF_EVENT_PROCESS_EXIT,
                           [](const char*, void*, void*) { stop(); }, nullptr);
        if (rc != V3MF_OK) return rc;
        rc = api->register_service(V3PERF_SCHEDULER_SERVICE, &enabled);
    }
    if (rc != V3MF_OK) return rc;

    if (V3MF_HAS(api, load_mode) && V3MF_HAS(api, get_service)) {
        (void)api->on_event(V3MF_EVENT_MAIN_READY, sched_on_main_ready, const_cast<V3MF_API*>(api));
    }
    return V3MF_OK;
}
