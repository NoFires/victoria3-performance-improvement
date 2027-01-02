/* SPDX-License-Identifier: MIT
 * Opt in to [gui] and [content]. No save, script runner or gameplay state.
 */
#include "v3mf_gui.h"
#include <string.h>

#define TAG "example.gui"
#define PACK "example.gui"
#define WIDGET "V3MFDemoPanel"
#define ACTION "V3MFDemoSend"
#define QUERY "V3MFDemoHasReply"

V3MF_PLUGIN_MANIFEST_EX(TAG, "1.0.0", "V3MF", "Localized main menu and native GUI bindings",
                        "release/1.15.3", NULL, "gui content", V3MF_FLAG_REQUIRE_BUILD, 1u);

static const V3MF_API *host;
static const V3MF_Gui *gui;
static int replied;
static unsigned clicks;

static void send_or_reset(void *user) {
    int *state = user;
    *state = !*state;
    host->log(V3MF_LOG_INFO, TAG, "click=%u reply=%d", ++clicks, *state);
}

static int has_reply(void *user) {
    return *(const int *)user;
}

static void startup(const char *name, void *data, void *user) {
    (void)data; (void)user;
    if (!strcmp(name, V3MF_EVENT_VFS_READY)) {
        if (!gui->is_registered(ACTION) || !gui->is_registered(QUERY)) {
            host->log(V3MF_LOG_WARN, TAG, "bindings unavailable, menu skipped");
            return;
        }
        int rc = gui->request_menu_pack(PACK, WIDGET);
        if (rc) host->log(V3MF_LOG_WARN, TAG, "menu request failed (%d)", rc);
    } else {
        int mounted = gui->menu_mounted(PACK);
        host->log(mounted == 1 ? V3MF_LOG_INFO : V3MF_LOG_WARN, TAG, "menu mounted=%d", mounted);
    }
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    host = api;
    gui = v3mf_gui_get(api);
    if (!gui || !api->get_service(V3MF_CONTENT_SERVICE)) {
        api->log(V3MF_LOG_INFO, TAG, "menu inactive, enable [gui] and [content]");
        return V3MF_OK;
    }
    if (gui->register_action(ACTION, send_or_reset, &replied) ||
        gui->register_bool(QUERY, has_reply, &replied) ||
        api->on_event(V3MF_EVENT_VFS_READY, startup, NULL) ||
        api->on_event(V3MF_EVENT_CONTENT_READY, startup, NULL)) return V3MF_EFAIL;
    return V3MF_OK;
}
