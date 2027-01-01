/* SPDX-License-Identifier: MIT
 * Declarative settings and an optional plugin-defined preview. No game writes.
 */
#include "v3mf_config.h"
#include "v3mf_gui.h"
#include <stdio.h>
#include <string.h>

#define ID "example.settings"
V3MF_PLUGIN_MANIFEST_EX(ID, "1.0.0", "V3MF", "Native settings and a custom preview",
                        "release/1.15.3", NULL, "config gui content", V3MF_FLAG_REQUIRE_BUILD, 1u);
static const V3MF_Config *config;
static const V3MF_Gui *gui;
static const V3MF_API *host;
static char preview[128];
static void refresh(const char *event, void *data, void *user) {
    (void)data; (void)user;
    int32_t enabled = 0, scale = 0, mode = 0, rows = 0, saved = 0;
    config->get("enabled", &enabled);
    config->get("scale", &scale);
    config->get("style", &mode);
    config->get("rows", &rows);
    config->get_saved("rows", &saved);
    host->log(V3MF_LOG_INFO, ID, "%s enabled=%d scale=%d style=%d rows=%d saved=%d",
              event, (int)enabled, (int)scale, (int)mode, (int)rows, (int)saved);
    snprintf(preview, sizeof(preview), "%s   %d%%   %s   %d",
             enabled ? "ON" : "OFF", (int)scale, mode == 0 ? "I" : mode == 1 ? "II" : "III", (int)rows);
}
static int active(void *u) { (void)u; return config->page_active(); }
static void label(char *out, size_t capacity, void *u) {
    (void)u;
    snprintf(out, capacity, "%s", preview);
}
static void request(const char *name, void *data, void *user) {
    (void)name; (void)data; (void)user;
    if (gui->is_registered("V3MFPreviewActive") && gui->is_registered("V3MFPreviewText") &&
        !config->request_page(ID, "V3MFPreview")) return;
    const V3MF_Content *c = host->get_service(V3MF_CONTENT_SERVICE);
    if (c) c->request_pack(ID);
}
V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    host = api;
    config = v3mf_config_get(api);
    if (!config) return V3MF_OK;
    const char *choices[] = {"V3MF_SAMPLE_A", "V3MF_SAMPLE_B", "V3MF_SAMPLE_C"};
    V3MF_Option settings[] = {
        {sizeof(V3MF_Option), V3MF_CONFIG_BOOL, 0, "enabled", "V3MF_SAMPLE_ENABLED", 1, 0,0,0,0,0,NULL},
        {sizeof(V3MF_Option), V3MF_CONFIG_NUMBER, 0, "scale", "V3MF_SAMPLE_SCALE", 100, 50,200,5,2,0,NULL},
        {sizeof(V3MF_Option), V3MF_CONFIG_CHOICE, 0, "style", "V3MF_SAMPLE_STYLE", 0, 0,0,0,0,3,choices},
        {sizeof(V3MF_Option), V3MF_CONFIG_NUMBER, V3MF_CONFIG_RESTART,
         "rows", "V3MF_SAMPLE_ROWS", 4, 1,10,1,0,0,NULL}
    };
    for (unsigned i = 0; i < sizeof(settings)/sizeof(settings[0]); ++i)
        if (config->define(settings+i)) return V3MF_EFAIL;
    refresh("loaded", NULL, NULL);
    if (api->on_event(V3MF_EVENT_CONFIG_CHANGED, refresh, NULL)) return V3MF_EFAIL;
    gui = v3mf_gui_panels_get(api);
    if (gui && api->get_service(V3MF_CONTENT_SERVICE)) {
        if (gui->register_bool("V3MFPreviewActive", active, NULL) ||
            gui->register_text("V3MFPreviewText", label, NULL) ||
            api->on_event(V3MF_EVENT_VFS_READY, request, NULL)) return V3MF_EFAIL;
    }
    return V3MF_OK;
}
