#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_performance.h"
#include "../scheduling/features.hpp"
#include <windows.h>
#include <cstdio>

V3MF_PLUGIN_MANIFEST_EX("v3_diagnostics", "1.0.0", "V3Performance",
                        "Select profiling features and write performance samples",
                        "*", NULL, NULL, V3MF_FLAG_EARLY_INIT, 2u);

namespace {
constexpr uint64_t diagnostic_mask(const V3PerfBootV1& boot) {
    using namespace v3::feature;
    constexpr uint64_t bits = timing | render_budget | short_label | wake | pulse_filter |
                              observe_calls | trivial_action | observe_save | fast_rate |
                              country_grain | audit_lookup | direct_lookup | audit_distance |
                              fast_distance | widget_counts | search | opt_probe | wall_profile;
    return boot.profile ? boot.requested & bits : 0;
}

void write_sample(const wchar_t* path, uint64_t mode, unsigned active, int ready,
                  const int* values, const unsigned long long* counters) {
    if (!path || !*path || !values || (mode && !counters)) return;
    if (FILE* file = _wfopen(path, L"a")) {
        std::fprintf(file, "%lu,%llu,%p,%u,%d,%d,%d,%d", GetCurrentProcessId(),
                     GetTickCount64(), static_cast<void*>(GetModuleHandleW(nullptr)),
                     active, ready, values[0], values[1], values[2]);
        if (mode) {
            std::fprintf(file, ",%llu", static_cast<unsigned long long>(mode));
            for (unsigned i = 0; i < 66; ++i) std::fprintf(file, ",%llu", counters[i]);
        }
        std::fputc('\n', file);
        std::fclose(file);
    }
}
} // namespace

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API* api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2 ||
        !V3MF_HAS(api, register_service)) return V3MF_EARG;
    if (!api->is_early_init_phase()) return V3MF_EPERM;
    const auto* boot = v3perf_boot_get(api);
    if (!boot) return V3MF_ENOTFOUND;

    static const V3PerfDiagnosticsV1 service{sizeof(service), 1, diagnostic_mask(*boot), write_sample};
    return api->register_service(V3PERF_DIAGNOSTICS_SERVICE, &service);
}
