/* SPDX-License-Identifier: MIT
 * Once per process, read the first player state and check a trigger with the
 * state as ROOT. With only data granted, the same example still reads names.
 */
#include <windows.h>
#include <string.h>
#include "v3mf_objects.h"

#define TAG "example.objects"
#define KEY "v3mf_example_state"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.0.0", "V3MF", "State and owner lookup with an optional scoped trigger",
                        "release/1.15.3", NULL, "data script", V3MF_FLAG_REQUIRE_BUILD, 1u);

static const V3MF_API *host;
static const V3MF_Objects *objects;
static const V3MF_Script *script;

static int is_state(const V3MF_ScriptScope *scope, const char *text, void *user) {
    (void)user;
    return scope->type == V3MF_SCRIPT_STATE && !strcmp(text, "yes");
}

static void read_once(void *user) {
    static ULONGLONG next;
    ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 500;
    V3MF_ObjectRef player, state, owner;
    uint32_t count = 0;
    char country[256] = {0}, name[256] = {0}, error[128] = {0};
    int rc = objects->player(&player);
    if (!rc) rc = objects->state_count(&player, &count);
    if (!rc && !count) rc = V3MF_ENOTFOUND;
    if (!rc) rc = objects->state_at(&player, 0, &state);
    if (!rc) rc = objects->state_owner(&state, &owner);
    if (!rc && owner.scope.id != player.scope.id) rc = V3MF_OBJECT_ESTALE;
    if (!rc) rc = objects->read(&owner, "Country.GetNameNoFormatting", country, sizeof(country));
    if (!rc) rc = objects->read(&state, "State.GetNameNoFormatting", name, sizeof(name));
    int result = -1;
    if (!rc && script && script->is_registered(KEY))
        rc = objects->eval_trigger(&state, KEY " = yes", &result, error, sizeof(error));
    if (rc == V3MF_DATA_ESTATE || rc == V3MF_EBUSY || rc == V3MF_SCRIPT_ESTATE) return;
    host->off_frame(read_once, user);
    host->log(rc ? V3MF_LOG_WARN : V3MF_LOG_INFO, TAG,
              "country=%s states=%u first=%s trigger=%d rc=%d %s", country, count, name, result, rc, error);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    host = api;
    objects = v3mf_objects_get(api);
    if (!objects || !V3MF_HAS(api, on_frame) || !V3MF_HAS(api, off_frame)) return V3MF_ENOTFOUND;
    script = v3mf_script_get(api);
    if (script && script->register_trigger(KEY, is_state, NULL)) script = NULL;
    return api->on_frame(read_once, NULL);
}
