#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_performance.h"
#include "../scheduling/features.hpp"
#include <windows.h>

V3MF_PLUGIN_MANIFEST_EX("v3_memory", "1.0.0", "V3Performance",
                        "Prepare allocator defaults and report memory statistics",
                        "*", NULL, NULL, V3MF_FLAG_EARLY_INIT, 2u);

extern "C" BOOL WINAPI V3PrepareMemory();
extern "C" BOOL WINAPI V3ApplyMemoryDefaults();
extern "C" BOOL WINAPI V3MemorySnapshot(int*);
extern "C" BOOL WINAPI V3CommitSnapshot(unsigned long long*);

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

    // Play may have supplied defaults before process creation. The in-process
    // path must also run for direct launches and preserve explicit overrides.
    const BOOL prepared = V3PrepareMemory();
    const BOOL applied = V3ApplyMemoryDefaults();
    if ((!prepared || !applied) && V3MF_HAS(api, log))
        api->log(V3MF_LOG_WARN, "v3_memory", "Allocator defaults: prepared=%d applied=%d",
                 prepared, applied);
    return V3MF_OK;
}
