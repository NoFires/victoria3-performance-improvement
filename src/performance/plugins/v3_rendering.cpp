#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_performance.h"
#include "../scheduling/features.hpp"
#include "../scheduling/pace.hpp"
#include <windows.h>
#include <cwchar>

V3MF_PLUGIN_MANIFEST_EX("v3_rendering", "1.0.0", "V3Performance",
                        "Map, scene, military UI and adaptive frame pacing",
                        "*", NULL, NULL, V3MF_FLAG_EARLY_INIT, 2u);

static unsigned long long interval(const wchar_t* key, unsigned fallback) {
    wchar_t buf[32]{};
    const DWORD n = GetEnvironmentVariableW(key, buf, 32);
    if (!n || n >= 32 || std::wcsspn(buf, L"0123456789") != n) return fallback;
    return std::wcstoull(buf, nullptr, 10);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API* api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2 ||
        !V3MF_HAS(api, register_service)) return V3MF_EARG;
    if (!api->is_early_init_phase()) return V3MF_EPERM;
    const auto* boot = v3perf_boot_get(api);
    if (!boot) return V3MF_ENOTFOUND;

    using namespace v3::feature;
    constexpr uint64_t paths = smart_pace | release_short_label | yield_fast_skip | smart_lock_gate |
        map_diorama_opt | marker_diff_fast | military_gui_cache | adaptive_pace | gui_update_skip;
    using namespace v3::pace;
    const unsigned base = clamp_pace_ms(interval(L"V3PERF_PACE_MS", kDefaultPaceMs));
    static const V3PerfRenderingV1 service{
        sizeof(service), 1, boot->requested & paths, boot->requested != memory_only, base,
        clamp_pace_max_ms(interval(L"V3PERF_PACE_MAX_MS", kDefaultPaceMaxMs), base),
        clamp_mp_pace_ms(interval(L"V3PERF_MP_PACE_MS", kDefaultMpPaceMs))
    };
    return api->register_service(V3PERF_RENDERING_SERVICE, &service);
}
