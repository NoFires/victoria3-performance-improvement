/* SPDX-License-Identifier: MIT
 * Read-only example. Enable [lifecycle] enabled=1 in framework.ini.
 * Observe the engine call, never assume a returned save is already on disk.
 */
#include "v3mf.h"
#include <windows.h>

#define TAG "example.lifecycle"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.0.0", "V3MF", "Load and save timeline",
                        "release/1.15.3", NULL, "none", V3MF_FLAG_REQUIRE_BUILD, 1u);

static const V3MF_API *host;

static void observe(const char *name, void *data, void *user) {
    (void)user;
    const V3MF_LifecycleEvent *e = (const V3MF_LifecycleEvent *)data;
    if (!e || e->struct_size < sizeof(*e)) return;
    if (e->save_format == UINT32_MAX) {
        host->log(V3MF_LOG_INFO, TAG,
                  "%s seq=%llu id=%llu generation=%llu status=%u from=%s to=%s us=%llu source=%lu main=%lu",
                  name, (unsigned long long)e->sequence, (unsigned long long)e->operation_id,
                  (unsigned long long)e->generation, e->status, e->from_state, e->to_state,
                  (unsigned long long)e->elapsed_us, (unsigned long)e->source_thread_id, GetCurrentThreadId());
        return;
    }
    host->log(V3MF_LOG_INFO, TAG,
              "%s seq=%llu id=%llu generation=%llu status=%u format=%u us=%llu source=%lu main=%lu",
              name, (unsigned long long)e->sequence, (unsigned long long)e->operation_id,
              (unsigned long long)e->generation, e->status, e->save_format,
              (unsigned long long)e->elapsed_us, (unsigned long)e->source_thread_id, GetCurrentThreadId());
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!V3MF_HAS(api, on_event) || !V3MF_HAS(api, get_service)) return V3MF_EFAIL;
    const V3MF_Lifecycle *service = (const V3MF_Lifecycle *)api->get_service(V3MF_LIFECYCLE_SERVICE);
    if (!service || service->struct_size < sizeof(*service) || service->version != 1) {
        api->log(V3MF_LOG_INFO, TAG, "lifecycle unavailable, check game build and [lifecycle] enabled=1");
        return V3MF_OK; /* Optional feature. Remain inert on older hosts. */
    }
    host = api;
    static const char *const names[] = {
        V3MF_EVENT_LOAD_TRANSITION_BEGIN, V3MF_EVENT_LOAD_TRANSITION,
        V3MF_EVENT_SAVE_BEGIN, V3MF_EVENT_SAVE_END
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        int rc = api->on_event(names[i], observe, NULL);
        if (rc != V3MF_OK) return rc;
    }
    return V3MF_OK;
}
