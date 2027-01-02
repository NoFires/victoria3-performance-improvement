#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_config.h"
#include "../../framework/sdk/v3mf_ini.h"
#include "../../framework/sdk/v3mf_performance.h"
#include "../scheduling/features.hpp"
#include <windows.h>
#include <cstdio>
#include <cwchar>

V3MF_PLUGIN_MANIFEST_EX("v3_memory", "1.0.0", "V3Performance",
                        "Prepare allocator defaults and report memory statistics",
                        "*", NULL, "config", V3MF_FLAG_EARLY_INIT, 2u);

extern "C" BOOL WINAPI V3PrepareMemory();
extern "C" BOOL WINAPI V3ApplyMemoryDefaults();
extern "C" BOOL WINAPI V3MemorySnapshot(int*);
extern "C" BOOL WINAPI V3CommitSnapshot(unsigned long long*);

namespace {
bool mem_env_unset(const wchar_t* name) noexcept {
    wchar_t buf[2]{};
    return GetEnvironmentVariableW(name, buf, 2) == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND;
}

void mem_apply_saved_config(const V3MF_API* api) noexcept {
    if (!V3MF_HAS(api, framework_dir_w)) return;
    const bool need_low_mem = mem_env_unset(L"V3PERF_LOW_MEM");
    const bool need_stream = mem_env_unset(L"V3PERF_STREAM_SAVE");
    if (!need_low_mem && !need_stream) return;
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
    if (need_low_mem && v3mf_ini_get_str(buf, got, "cfg.v3_memory", "low_mem", val, sizeof(val), nullptr)) {
        const int on = v3mf_ini_get_bool(buf, got, "cfg.v3_memory", "low_mem", 0);
        SetEnvironmentVariableW(L"V3PERF_LOW_MEM", on ? L"1" : L"0");
    }
    if (need_stream && v3mf_ini_get_str(buf, got, "cfg.v3_memory", "stream_save", val, sizeof(val), nullptr)) {
        const int on = v3mf_ini_get_bool(buf, got, "cfg.v3_memory", "stream_save", 1);
        SetEnvironmentVariableW(L"V3PERF_STREAM_SAVE", on ? L"1" : L"0");
    }
}

void mem_on_main_ready(const char*, void*, void* user) {
    const auto* api = static_cast<const V3MF_API*>(user);
    const V3MF_Config* cfg = v3mf_config_get(api);
    if (!cfg) return;
    V3MF_Option low_mem{};
    low_mem.struct_size = static_cast<uint32_t>(sizeof(low_mem));
    low_mem.kind = V3MF_CONFIG_BOOL;
    low_mem.flags = V3MF_CONFIG_RESTART;
    low_mem.key = "low_mem";
    low_mem.label = "V3MF_PERF_LOW_MEM";
    low_mem.initial = 0;
    (void)cfg->define(&low_mem);

    V3MF_Option stream_save{};
    stream_save.struct_size = static_cast<uint32_t>(sizeof(stream_save));
    stream_save.kind = V3MF_CONFIG_BOOL;
    stream_save.flags = V3MF_CONFIG_RESTART;
    stream_save.key = "stream_save";
    stream_save.label = "V3MF_PERF_STREAM_SAVE";
    stream_save.initial = 1;
    (void)cfg->define(&stream_save);
}
} // namespace

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API* api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2 ||
        !V3MF_HAS(api, register_service)) return V3MF_EARG;
    if (!api->is_early_init_phase()) return V3MF_EPERM;
    const auto* boot = v3perf_boot_get(api);
    if (!boot) return V3MF_ENOTFOUND;

    using namespace v3::feature;
    static const V3PerfMemoryV1 service{
        sizeof(service), 1, boot->requested & (compact_save | memory_only | pool),
        V3MemorySnapshot, V3CommitSnapshot
    };
    const int rc = api->register_service(V3PERF_MEMORY_SERVICE, &service);
    if (rc != V3MF_OK) return rc;

    mem_apply_saved_config(api);

    // Play may have supplied defaults before process creation. The in-process
    // path must also run for direct launches and preserve explicit overrides.
    const BOOL prepared = V3PrepareMemory();
    const BOOL applied = V3ApplyMemoryDefaults();
    if ((!prepared || !applied) && V3MF_HAS(api, log))
        api->log(V3MF_LOG_WARN, "v3_memory", "Allocator defaults: prepared=%d applied=%d",
                 prepared, applied);

    if (V3MF_HAS(api, load_mode) && V3MF_HAS(api, on_event) && V3MF_HAS(api, get_service)) {
        (void)api->on_event(V3MF_EVENT_MAIN_READY, mem_on_main_ready, const_cast<V3MF_API*>(api));
    }
    return V3MF_OK;
}
