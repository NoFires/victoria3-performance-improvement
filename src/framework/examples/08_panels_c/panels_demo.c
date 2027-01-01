/* SPDX-License-Identifier: MIT
 * Cached national data on the vanilla market and state panels.
 * The game owns the panel's context. Native reads refer to the player.
 */
#include "v3mf_data.h"
#include "v3mf_gui.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define PACK "example.panels"
#define STATE_TEXT "V3MFPlayerState"
#define TOTAL_TEXT "V3MFPlayerTotals"
#define OPEN_STATE "V3MFVisitState"
#define OPEN_MARKET "V3MFVisitMarket"
#define NEXT_STATE "V3MFCycleState"
#define READY "V3MFHasState"

V3MF_PLUGIN_MANIFEST_EX(PACK, "1.0.0", "V3MF", "Player economy and in-game panel navigation",
                       "release/1.15.3", NULL, "data gui content", V3MF_FLAG_REQUIRE_BUILD, 1u);

static const V3MF_API *host;
static const V3MF_Gui *gui;
static const V3MF_Data *data;
static char summary[256], totals[256], state_id[64];
static uint32_t row;
static int requested, pending;
static ULONGLONG next_update;
enum { VISIT_STATE = 1, VISIT_MARKET, CYCLE };

static void label(char *out, size_t capacity, void *user) {
    requested = 1;
    snprintf(out, capacity, "%s", (const char *)user);
}

static int ready(void *user) {
    (void)user;
    requested = 1;
    return state_id[0] != 0;
}

static void action(void *user) {
    if (!pending) pending = (int)(uintptr_t)user;
}

static int field(const char *expr, char *out, size_t size) {
    return data->read_item(V3MF_DATA_STATES, row, expr, out, size);
}

static void frame(void *user) {
    (void)user;
    if (!requested && !pending) return;
    int cmd = pending;
    pending = requested = 0;
    ULONGLONG now = GetTickCount64();
    if (!cmd && now < next_update) return;
    next_update = now + 500;
    uint32_t states, goods;
    char id[64], name[128], infra[48], country[128];
    if (data->list_size(V3MF_DATA_STATES, &states) || !states ||
        data->list_size(V3MF_DATA_MARKET_GOODS, &goods) ||
        data->read("GetPlayer.GetNameNoFormatting", country, sizeof(country))) goto unavailable;
    if (cmd == CYCLE) ++row;
    if (row >= states) row = 0;
    if (field("State.GetID", id, sizeof(id)) || !id[0] ||
        field("State.GetNameNoFormatting", name, sizeof(name)) ||
        field("State.GetInfrastructure|1", infra, sizeof(infra))) goto unavailable;
    if (cmd == VISIT_MARKET || (cmd == VISIT_STATE && !strcmp(id, state_id))) {
        int rc = cmd == VISIT_MARKET ? data->open_panel(V3MF_DATA_OPEN_MARKET, 0) :
                                       data->open_panel(V3MF_DATA_OPEN_STATE, row);
        host->log(rc ? V3MF_LOG_WARN : V3MF_LOG_INFO, PACK, "open %s rc=%d",
                  cmd == VISIT_MARKET ? "market" : "state", rc);
    }
    strcpy(state_id, id);
    snprintf(summary, sizeof(summary), "%u/%u   %s   %s", row+1, states, name, infra);
    snprintf(totals, sizeof(totals), "%s   %u / %u", country, states, goods);
    return;
unavailable:
    state_id[0] = summary[0] = totals[0] = 0;
    row = 0;
}

static void startup(const char *event, void *payload, void *user) {
    (void)payload; (void)user;
    if (!strcmp(event, V3MF_EVENT_VFS_READY)) {
        const char *names[] = {STATE_TEXT, TOTAL_TEXT, OPEN_STATE, OPEN_MARKET, NEXT_STATE, READY};
        for (unsigned i = 0; i < sizeof(names)/sizeof(names[0]); ++i)
            if (!gui->is_registered(names[i])) return;
        int rc = gui->request_panels(PACK, "V3MFMarketCard", "V3MFStateCard");
        if (rc) host->log(V3MF_LOG_WARN, PACK, "panel request failed (%d)", rc);
    } else {
        host->log(V3MF_LOG_INFO, PACK, "market=%d state=%d",
                  gui->panel_mounted(PACK, V3MF_GUI_PANEL_MARKET),
                  gui->panel_mounted(PACK, V3MF_GUI_PANEL_STATE));
    }
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    host = api;
    gui = v3mf_gui_panels_get(api);
    data = v3mf_data_get(api);
    if (!gui || !data || !api->get_service(V3MF_CONTENT_SERVICE)) {
        api->log(V3MF_LOG_INFO, PACK, "panels inactive, enable [data], [gui] and [content]");
        return V3MF_OK;
    }
    if (gui->register_text(STATE_TEXT, label, summary) ||
        gui->register_text(TOTAL_TEXT, label, totals) ||
        gui->register_bool(READY, ready, NULL) ||
        gui->register_action(OPEN_STATE, action, (void *)VISIT_STATE) ||
        gui->register_action(OPEN_MARKET, action, (void *)VISIT_MARKET) ||
        gui->register_action(NEXT_STATE, action, (void *)CYCLE) ||
        api->on_event(V3MF_EVENT_VFS_READY, startup, NULL) ||
        api->on_event(V3MF_EVENT_CONTENT_READY, startup, NULL) ||
        api->on_frame(frame, NULL)) return V3MF_EFAIL;
    return V3MF_OK;
}
