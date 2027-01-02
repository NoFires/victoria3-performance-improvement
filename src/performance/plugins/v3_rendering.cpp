#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_config.h"
#include "../../framework/sdk/v3mf_ini.h"
#include "../../framework/sdk/v3mf_performance.h"
#include "../scheduling/features.hpp"
#include "../scheduling/pace.hpp"
#include <windows.h>
#include <cstdio>
#include <cwchar>

V3MF_PLUGIN_MANIFEST_EX("v3_rendering", "1.0.0", "V3Performance",
                        "Map, scene, military UI and adaptive frame pacing",
                        "*", NULL, "config", V3MF_FLAG_EARLY_INIT, 2u);

namespace {
bool ren_read_saved_ini(const V3MF_API* api, char* out, size_t cap, size_t& out_len) noexcept {
    out_len = 0;
    if (!V3MF_HAS(api, framework_dir_w) || !out || cap < 2) return false;
    const wchar_t* dir = api->framework_dir_w();
    if (!dir || !*dir) return false;
    const size_t dir_len = std::wcslen(dir);
    const wchar_t* sep = (dir[dir_len - 1] == L'\\' || dir[dir_len - 1] == L'/') ? L"" : L"\\";
    wchar_t path[1024]{};
    if (std::swprintf(path, 1024, L"%ls%lsframework.ini", dir, sep) <= 0) return false;
    HANDLE hf = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    const BOOL ok = ReadFile(hf, out, static_cast<DWORD>(cap - 1), &got, nullptr);
    CloseHandle(hf);
    if (!ok || got == 0) return false;
    out[got] = '\0';
    out_len = got;
    return true;
}

unsigned long long interval(const wchar_t* key, const char* ini_key,
                            const char* ini_text, size_t ini_len, unsigned fallback) {
    wchar_t buf[32]{};
    const DWORD n = GetEnvironmentVariableW(key, buf, 32);
    if (n > 0) {
        if (n >= 32 || std::wcsspn(buf, L"0123456789") != n) return fallback;
        return std::wcstoull(buf, nullptr, 10);
    }
    if (ini_text && ini_len > 0 && ini_key) {
        const long long saved = v3mf_ini_get_int(ini_text, ini_len, "cfg.v3_rendering", ini_key, -1);
        if (saved >= 0) return static_cast<unsigned long long>(saved);
    }
    return fallback;
}

void ren_on_main_ready(const char*, void*, void* user) {
    const auto* api = static_cast<const V3MF_API*>(user);
    const V3MF_Config* cfg = v3mf_config_get(api);
    if (!cfg) return;

    V3MF_Option pace_ms{};
    pace_ms.struct_size = static_cast<uint32_t>(sizeof(pace_ms));
    pace_ms.kind = V3MF_CONFIG_NUMBER;
    pace_ms.flags = V3MF_CONFIG_RESTART;
    pace_ms.key = "pace_ms";
    pace_ms.label = "V3MF_PERF_PACE_MS";
    pace_ms.initial = static_cast<int32_t>(v3::pace::kDefaultPaceMs);
    pace_ms.minimum = 0;
    pace_ms.maximum = 100;
    pace_ms.step = 1;
    (void)cfg->define(&pace_ms);

    V3MF_Option pace_max{};
    pace_max.struct_size = static_cast<uint32_t>(sizeof(pace_max));
    pace_max.kind = V3MF_CONFIG_NUMBER;
    pace_max.flags = V3MF_CONFIG_RESTART;
    pace_max.key = "pace_max_ms";
    pace_max.label = "V3MF_PERF_PACE_MAX_MS";
    pace_max.initial = static_cast<int32_t>(v3::pace::kDefaultPaceMaxMs);
    pace_max.minimum = 16;
    pace_max.maximum = 250;
    pace_max.step = 1;
    (void)cfg->define(&pace_max);

    V3MF_Option mp_pace{};
    mp_pace.struct_size = static_cast<uint32_t>(sizeof(mp_pace));
    mp_pace.kind = V3MF_CONFIG_NUMBER;
    mp_pace.flags = V3MF_CONFIG_RESTART;
    mp_pace.key = "mp_pace_ms";
    mp_pace.label = "V3MF_PERF_MP_PACE_MS";
    mp_pace.initial = static_cast<int32_t>(v3::pace::kDefaultMpPaceMs);
    mp_pace.minimum = 0;
    mp_pace.maximum = 100;
    mp_pace.step = 1;
    (void)cfg->define(&mp_pace);
}
} // namespace

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API* api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2 ||
        !V3MF_HAS(api, register_service)) return V3MF_EARG;
    if (!api->is_early_init_phase()) return V3MF_EPERM;
    const auto* boot = v3perf_boot_get(api);
    if (!boot) return V3MF_ENOTFOUND;

    char ini_buf[65536]{};
    size_t ini_len = 0;
    const char* ini_text = ren_read_saved_ini(api, ini_buf, sizeof(ini_buf), ini_len) ? ini_buf : nullptr;

    using namespace v3::feature;
    constexpr uint64_t paths = smart_pace | release_short_label | yield_fast_skip | smart_lock_gate |
        map_diorama_opt | marker_diff_fast | military_gui_cache | adaptive_pace | gui_update_skip;
    using namespace v3::pace;
    const unsigned base = clamp_pace_ms(interval(L"V3PERF_PACE_MS", "pace_ms", ini_text, ini_len, kDefaultPaceMs));
    static const V3PerfRenderingV1 service{
        sizeof(service), 1, boot->requested & paths, boot->requested != memory_only, base,
        clamp_pace_max_ms(interval(L"V3PERF_PACE_MAX_MS", "pace_max_ms", ini_text, ini_len, kDefaultPaceMaxMs), base),
        clamp_mp_pace_ms(interval(L"V3PERF_MP_PACE_MS", "mp_pace_ms", ini_text, ini_len, kDefaultMpPaceMs))
    };
    const int rc = api->register_service(V3PERF_RENDERING_SERVICE, &service);
    if (rc != V3MF_OK) return rc;

    if (V3MF_HAS(api, load_mode) && V3MF_HAS(api, on_event) && V3MF_HAS(api, get_service)) {
        (void)api->on_event(V3MF_EVENT_MAIN_READY, ren_on_main_ready, const_cast<V3MF_API*>(api));
    }
    return V3MF_OK;
}
