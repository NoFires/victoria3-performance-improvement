/* SPDX-License-Identifier: MIT
 * Only the provider needs gfx. The consumer runs exclusively on the host's
 * main thread and publishes plain UTF-8, never device objects or callbacks.
 */
#include "v3mf_panel.h"
#include <stdio.h>

#define TAG "example.panel"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.0.0", "V3MF", "Interactive panel demo",
                        NULL, V3MF_PANEL_PROVIDER, "gui", V3MF_FLAG_NONE, 2u);

static const V3MF_API *host;
static V3MF_PanelHandle panel;
static uint32_t expanded = 1, automatic = 1, ticks;
enum { GROUP = 1, AUTO, RESET };

static int update(const V3MF_Panel *p) {
    char value[32];
    snprintf(value, sizeof(value), "%u", ticks);
    V3MF_PanelRow rows[] = {
        {sizeof(*rows), V3MF_PANEL_TEXT, 0, 0, "切换窗口", "Ctrl + F8"},
        {sizeof(*rows), V3MF_PANEL_GROUP, GROUP, expanded, "交互示例", NULL},
        {sizeof(*rows), V3MF_PANEL_TEXT, 0, 0, "刷新次数", value},
        {sizeof(*rows), V3MF_PANEL_CHECKBOX, AUTO, automatic, "每秒刷新", NULL},
        {sizeof(*rows), V3MF_PANEL_BUTTON, RESET, 0, "重置计数", NULL}
    };
    return p->set_rows(panel, rows, (uint32_t)(sizeof(rows) / sizeof(*rows)), sizeof(*rows));
}

static void frame(void *user) {
    (void)user;
    const V3MF_Panel *p = v3mf_panel_get(host);
    if (!p) return;
    int dirty = 0;
    V3MF_PanelEvent ev = {.struct_size = sizeof(ev)};
    while (p->poll(panel, &ev) == V3MF_OK) {
        if (ev.kind == V3MF_PANEL_UNAVAILABLE) {
            host->log(V3MF_LOG_WARN, TAG, "Overlay unavailable");
            return;
        }
        if (ev.kind == V3MF_PANEL_CLICKED && ev.id == RESET) ticks = 0;
        if (ev.kind == V3MF_PANEL_CHANGED && ev.id == GROUP) expanded = ev.checked;
        if (ev.kind == V3MF_PANEL_CHANGED && ev.id == AUTO) {
            automatic = ev.checked;
            p->set_refresh_interval(panel, automatic ? 1000 : 0);
        }
        if (ev.kind == V3MF_PANEL_REFRESH && automatic) ++ticks;
        dirty = 1;
    }
    if (dirty && update(p)) host->log(V3MF_LOG_WARN, TAG, "Panel update failed");
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    const V3MF_Panel *p = v3mf_panel_get(api);
    if (!p) return V3MF_ENOTFOUND;
    host = api;
    int rc = p->create("V3MF   /   面板示例", &panel);
    if (!rc) rc = update(p);
    if (!rc) rc = p->set_refresh_interval(panel, 1000);
    if (!rc) rc = p->show(panel, 1);
    if (!rc) rc = api->on_frame(frame, NULL);
    if (rc && panel) p->destroy(panel);
    return rc;
}
