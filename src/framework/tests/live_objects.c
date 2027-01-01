/* SPDX-License-Identifier: MIT
 * Optional live smoke test. Run once in a settled single-player game.
 * The effect only compares its ROOT against the selected object.
 */
#include <windows.h>
#include <string.h>
#include "v3mf_objects.h"

#define TAG "test.objects"
#define TRIGGER_KEY "v3mf_test_object_trigger"
#define EFFECT_KEY "v3mf_test_object_effect"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.0.0", "V3MF", "Verify live object getters and script roots",
                        "release/1.15.3", NULL, "data script", V3MF_FLAG_REQUIRE_BUILD, 1u);

static const V3MF_API *host;
static const V3MF_Objects *objects;
static V3MF_ScriptScope expected;
static int effect_ok;

static int matches(const V3MF_ScriptScope *scope, const char *value, void *user) {
    (void)user;
    return expected.type && scope->type == expected.type &&
           scope->id == expected.id && !strcmp(value, "yes");
}

static void record(const V3MF_ScriptScope *scope, const char *value, void *user) {
    effect_ok = matches(scope, value, user);
}

static int verify(uint16_t type, const char *expr) {
    V3MF_ObjectRef first, ref;
    uint32_t cursor = 0;
    char text[1024], error[128];
    int result = 0;
    int rc = objects->next(type, &cursor, &first);
    if (!rc) rc = objects->resolve(&first.scope, &ref);
    if (!rc && (first.scope.type != type || ref.scope.type != type || ref.scope.id != first.scope.id))
        rc = V3MF_OBJECT_ESTALE;
    if (!rc) rc = objects->read(&ref, expr, text, sizeof(text));
    if (!rc && !text[0]) rc = V3MF_ENOTFOUND;
    effect_ok = 0;
    if (!rc) {
        expected = ref.scope;
        rc = objects->eval_trigger(&ref, TRIGGER_KEY " = yes", &result, error, sizeof(error));
        if (!rc) rc = objects->run_effect(&ref, EFFECT_KEY " = yes", error, sizeof(error));
        expected = (V3MF_ScriptScope){0};
    }
    int ok = !rc && result == 1 && effect_ok;
    host->log(ok ? V3MF_LOG_INFO : V3MF_LOG_WARN, TAG,
              "%s rc=%d trigger=%d effect=%d", expr, rc, result, effect_ok);
    return ok;
}

static void frame(void *user) {
    static const struct { uint16_t type; const char *expr; } cases[] = {
        {V3MF_SCRIPT_COUNTRY, "Country.GetNameNoFormatting"},
        {V3MF_SCRIPT_STATE, "State.GetNameNoFormatting"},
        {V3MF_SCRIPT_BUILDING, "Building.GetNameNoFormatting"},
        {V3MF_SCRIPT_MARKET, "Market.GetNameNoFormatting"},
        {V3MF_SCRIPT_CHARACTER, "Character.GetFullName"},
        {V3MF_SCRIPT_INTEREST_GROUP, "InterestGroup.GetNameNoFormatting"},
        {V3MF_SCRIPT_POP, "Pop.GetNameNoIcon"}
    };
    static V3MF_ObjectRef expired; /* Intentionally reused only for the negative test. */
    static unsigned passed;
    static ULONGLONG next;
    if (expired.lifetime) {
        char out[32] = "old";
        int rc = objects->read(&expired, "Country.GetGDP", out, sizeof(out));
        int ok = passed == sizeof(cases)/sizeof(cases[0]) && rc == V3MF_OBJECT_ESTALE && !out[0];
        host->log(ok ? V3MF_LOG_INFO : V3MF_LOG_WARN, TAG, "%s passed=%u stale=%d", ok ? "PASS" : "FAIL", passed, rc);
        host->off_frame(frame, user);
        return;
    }
    ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 500;
    int rc = objects->player(&expired);
    if (rc == V3MF_DATA_ESTATE || rc == V3MF_EBUSY) return;
    if (rc) {
        host->log(V3MF_LOG_WARN, TAG, "FAIL player rc=%d", rc);
        host->off_frame(frame, user);
        return;
    }
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i)
        passed += verify(cases[i].type, cases[i].expr);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    host = api;
    objects = v3mf_objects_get(api);
    const V3MF_Script *script = v3mf_script_get(api);
    if (!objects || !script || !V3MF_HAS(api, on_frame) || !V3MF_HAS(api, off_frame)) return V3MF_ENOTFOUND;
    int rc = script->register_trigger(TRIGGER_KEY, matches, NULL);
    if (!rc) rc = script->register_effect(EFFECT_KEY, record, NULL);
    return rc ? rc : api->on_frame(frame, NULL);
}
