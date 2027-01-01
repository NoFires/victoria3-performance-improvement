/* SPDX-License-Identifier: MIT
 * Observe a V3P counter without installing a detour or relying on game addresses.
 * Build with tools/v3mf_build.py --plugin examples/03_hook_stats_c. */
#include "v3mf.h"
#include <string.h>

#define TAG "example.hook_stats"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.0.0", "V3MF", "Read-only ship queue statistics",
                        "release/1.15.3", NULL, "hook", V3MF_FLAG_REQUIRE_BUILD, 1u);

static const V3MF_API *host;
static const void *entry;

static void find_counter(const V3MF_HookInfo *info, void *user) {
    (void)user;
    if (info->kind == V3MF_HOOK_TASK && info->state == V3MF_HOOK_ACTIVE &&
        strcmp(info->counter, "ship_queue.hits") == 0)
        entry = info->target;
}

static void on_sample(const char *event, void *data, void *user) {
    (void)event;
    (void)user;
    const V3MF_HookInfo *info = (const V3MF_HookInfo *)data;
    host->log(V3MF_LOG_INFO, TAG, "sample %s=%llu", info->counter, (unsigned long long)info->value);
}

static void on_exit(const char *event, void *data, void *user) {
    (void)event;
    (void)data;
    (void)user;
    host->unsubscribe_hook(entry, on_sample, NULL);
    /* Sampling may miss the final change if the game stops pumping messages. */
    V3MF_HookInfo info = {0};
    info.struct_size = sizeof(info);
    if (host->query_hook(entry, &info) == V3MF_OK)
        host->log(V3MF_LOG_INFO, TAG, "final %s=%llu", info.counter, (unsigned long long)info.value);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!V3MF_HAS(api, query_hook) || !V3MF_HAS(api, enum_hooks) ||
        !V3MF_HAS(api, subscribe_hook) || !V3MF_HAS(api, unsubscribe_hook))
        return V3MF_OK;  /* Older host. */
    host = api;
    int count = api->enum_hooks(find_counter, NULL);
    if (!entry) return V3MF_OK;  /* Standalone host or optimization disabled. */
    api->log(V3MF_LOG_INFO, TAG, "found ship_queue.hits among %d entries", count);
    int rc = api->subscribe_hook(entry, on_sample, NULL);
    if (rc != V3MF_OK) return rc;
    return api->on_event(V3MF_EVENT_PROCESS_EXIT, on_exit, NULL);
}
