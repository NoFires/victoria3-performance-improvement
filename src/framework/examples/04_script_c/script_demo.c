/* SPDX-License-Identifier: MIT
 * Single-player smoke test. Both keywords are read-only. No commands or save writes.
 */
#include <windows.h>
#include <string.h>
#include "v3mf_script.h"

V3MF_PLUGIN_MANIFEST_EX("example.script", "1.0.0", "V3MF", "Native script example",
                        "release/1.15.3", NULL, "script", V3MF_FLAG_REQUIRE_BUILD, 1u);

static const V3MF_API *host;
static const V3MF_Script *script;

static int is_country(const V3MF_ScriptScope *scope, const char *value, void *user) {
    (void)user;
    return scope->type == V3MF_SCRIPT_COUNTRY && strcmp(value, "yes") == 0;
}

static void note(const V3MF_ScriptScope *scope, const char *value, void *user) {
    (void)user;
    host->log(V3MF_LOG_INFO, "example.script", "scope=%u id=%llu value=%.64s",
              (unsigned)scope->type, (unsigned long long)scope->id, value);
}

static void run_once(void *user) {
    static ULONGLONG next;
    ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 250;
    int result = 0;
    char error[192] = {0};
    int rc = V3MF_SCRIPT_ELATE;
    if (script->is_registered("v3mf_example_country") && script->is_registered("v3mf_example_note")) {
        rc = script->eval_trigger_text("v3mf_example_country = yes", &result, error, sizeof(error));
        if (rc == V3MF_SCRIPT_ESTATE || rc == V3MF_EBUSY) return;
        if (rc == V3MF_OK && result) {
            rc = script->run_effect_text("if = { limit = { v3mf_example_country = yes } "
                                         "v3mf_example_note = ready }", error, sizeof(error));
            if (rc == V3MF_EBUSY) return;
        }
    }
    host->off_frame(run_once, user);
    host->log(!rc && result ? V3MF_LOG_INFO : V3MF_LOG_WARN, "example.script",
              "trigger=%d rc=%d %s", result, rc, error);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    host = api;
    script = v3mf_script_get(api);
    if (!script || !V3MF_HAS(api, on_frame) || !V3MF_HAS(api, off_frame)) {
        api->log(V3MF_LOG_WARN, "example.script", "script service missing, check [script] enabled=1");
        return V3MF_ENOTFOUND;
    }
    int rc = script->register_trigger("v3mf_example_country", is_country, NULL);
    if (!rc) rc = script->register_effect("v3mf_example_note", note, NULL);
    return rc ? rc : api->on_frame(run_once, NULL);
}
