/* SPDX-License-Identifier: MIT
 * Enable [content] and [script]. The pack depends on a native trigger.
 * Install this DLL and its content_packs/ sibling together. */
#include <windows.h>
#include <string.h>
#include "v3mf_script.h"

#define TAG "example.content"
#define PACK "example.content"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.0.0", "V3MF", "Startup and content pack example",
                        "release/1.15.3", NULL, "content script", V3MF_FLAG_REQUIRE_BUILD, 1u);

static const V3MF_API *host;
static const V3MF_Content *content;
static const V3MF_Script *script;
static unsigned calls;

static int native_check(const V3MF_ScriptScope *scope, const char *value, void *user) {
    (void)user;
    ++calls;
    return scope->type == V3MF_SCRIPT_COUNTRY && !strcmp(value, "yes");
}

static void verify(void *user) {
    static ULONGLONG next;
    ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 250;
    int result = 0;
    char error[160] = {0};
    int rc = script->eval_trigger_text("v3mf_pack_probe = yes", &result, error, sizeof(error));
    if (rc == V3MF_SCRIPT_ESTATE || rc == V3MF_EBUSY) return;
    host->off_frame(verify, user);
    host->log(rc || !result || !calls ? V3MF_LOG_WARN : V3MF_LOG_INFO, TAG,
              "pack trigger=%d native_calls=%u rc=%d %s", result, calls, rc, error);
}

static void observe(const char *name, void *data, void *user) {
    (void)user;
    const V3MF_StartupEvent *ev = data;
    if (!ev || ev->struct_size < sizeof(*ev)) return;
    host->log(V3MF_LOG_INFO, TAG, "%s seq=%u vfs=%u requested=%u mounted=%u failed=%u main=%lu",
              name, ev->sequence, ev->vfs_ready, ev->requested, ev->mounted, ev->failed, GetCurrentThreadId());
    if (!strcmp(name, V3MF_EVENT_VFS_READY) && content && script) {
        /* Only expose scripts whose native dependency was actually published. */
        if (!script->is_registered("v3mf_content_native")) return;
        int rc = content->request_pack(PACK);
        if (rc) host->log(V3MF_LOG_WARN, TAG, "pack request rejected (%d)", rc);
    }
    if (!strcmp(name, V3MF_EVENT_CONTENT_READY) && content && content->mounted(PACK) == 1 && script) {
        int rc = host->on_frame(verify, NULL);
        if (rc) host->log(V3MF_LOG_WARN, TAG, "frame registration failed (%d)", rc);
    }
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!V3MF_HAS(api, on_event) || !V3MF_HAS(api, get_service)) return V3MF_EFAIL;
    host = api;
    const char *names[] = { V3MF_EVENT_VFS_READY, V3MF_EVENT_CONTENT_READY, V3MF_EVENT_FIRST_FRAME };
    for (unsigned i = 0; i < 3; ++i) {
        int rc = api->on_event(names[i], observe, NULL);
        if (rc) return rc;
    }
    content = (const V3MF_Content *)api->get_service(V3MF_CONTENT_SERVICE);
    if (!content || content->struct_size < sizeof(*content) || content->version != 1) {
        content = NULL;
        api->log(V3MF_LOG_INFO, TAG, "content service unavailable");
        return V3MF_OK;
    }
    script = v3mf_script_get(api);
    if (script) return script->register_trigger("v3mf_content_native", native_check, NULL);
    api->log(V3MF_LOG_WARN, TAG, "pack skipped, check [script] enabled=1");
    return V3MF_OK;
}
