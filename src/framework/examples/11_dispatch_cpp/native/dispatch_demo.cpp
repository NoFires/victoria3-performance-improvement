/* SPDX-License-Identifier: MIT
 * Synthetic routes. No engine pointers, simulation changes or frame polling.
 */
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "v3mf_sdk.h"
#include "v3mf_services.h"

#define ID "example.dispatch"
#define LABELS ID ".labels"
#define ACTION "V3MFDispatchNext"
#define ROUTE_TEXT "V3MFDispatchRoute"

V3MF_PLUGIN_MANIFEST_EX(ID, "1.0.0", "V3MF", "Synthetic route preview",
                        "release/1.15.3", nullptr, "content gui config",
                        V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT, 2u);

namespace {
const V3MF_API *host;
bool pending, labels_queued, menu_queued;
unsigned units = 12;
volatile LONG revision; // Service removal may arrive off the main thread.
struct Snapshot {
    uint64_t session;
    LONG revision;
    unsigned route;
};
Snapshot queued, shown;
char caption[64];

LONG current_revision() { return InterlockedCompareExchange(&revision, 0, 0); }

void dirty(void *) {
    if (auto gui = v3perf_gui_get(host)) gui->mark_gui_dirty();
}

void invalidate(const char *event, void *data, void *) {
    if (!std::strcmp(event, V3MF_EVENT_SERVICE_REMOVED)) {
        auto removed = static_cast<const V3MF_ServiceRemoved *>(data);
        if (!removed || removed->struct_size < sizeof(*removed) ||
            _stricmp(removed->name, V3PERF_SESSION_SERVICE)) return;
    }
    InterlockedIncrement(&revision);
    host->run_on_main(dirty, nullptr);
}

void label(char *out, size_t size, void *) {
    std::snprintf(out, size, "%s", shown.revision == current_revision() && *caption ? caption : "--");
}

void publish(void *) {
    const Snapshot copy = queued;
    pending = false;
    auto session = v3perf_session_get(host);
    if (copy.revision != current_revision() || !session || copy.session != session->session_gen()) {
        *caption = 0;
    } else {
        int32_t reverse = 0;
        if (auto config = v3mf_config_get(host)) config->get("reverse", &reverse);
        const char a = char('A' + copy.route), b = char('A' + (copy.route + 1) % 3);
        std::snprintf(caption, sizeof(caption), "%c -> %c    %u",
                      reverse ? b : a, reverse ? a : b, units);
        shown = copy;
    }
    dirty(nullptr);
}

void next(void *) {
    if (pending) return;
    const LONG token = current_revision();
    auto session = v3perf_session_get(host);
    if (!session) return;
    const uint64_t gen = session->session_gen();
    const bool same = *caption && shown.revision == token && shown.session == gen;
    queued = {gen, token, same ? (shown.route + 1) % 3 : 0};
    pending = host->run_on_main(publish, nullptr) == V3MF_OK;
}

// The release never supplies or replaces dispatch.user.ini.
void read_override() {
    const char *dir = host->plugin_dir_utf8();
    wchar_t file[1024];
    constexpr wchar_t suffix[] = L"dispatch.user.ini";
    if (!dir || !*dir) return;
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, dir, -1, file,
                                  int(_countof(file) - _countof(suffix) + 1));
    if (!len) return;
    std::memcpy(file + len - 1, suffix, sizeof(suffix));
    unsigned value = GetPrivateProfileIntW(L"preview", L"units", 12, file);
    units = value >= 1 && value <= 5000 ? value : 12;
}

void startup(const char *name, void *, void *) {
    auto gui = v3mf_gui_panels_get(host);
    auto content = v3mf_content_get(host);
    if (!std::strcmp(name, V3MF_EVENT_VFS_READY)) {
        if (!gui || !content || !gui->is_registered(ACTION) || !gui->is_registered(ROUTE_TEXT)) return;
        int rc = gui->request_menu_pack(ID, "V3MFDispatchPanel");
        menu_queued = rc == V3MF_OK;
        if (rc) host->log(V3MF_LOG_WARN, ID, "menu request rc=%d", rc);
    } else {
        bool labels = labels_queued && content && content->mounted(LABELS) == 1;
        bool menu = menu_queued && gui && gui->menu_mounted(ID) == 1;
        host->log(menu && labels ? V3MF_LOG_INFO : V3MF_LOG_WARN, ID,
                  "menu mounted=%d labels mounted=%d", int(menu), int(labels));
        if (menu || labels) {
            if (auto game = v3perf_game_get(host)) game->invalidate_vfs_neg_cache();
        }
    }
}

void main_ready(const char *, void *, void *) {
    read_override();
    if (!v3perf_session_get(host))
        host->log(V3MF_LOG_WARN, ID, "session service unavailable; preview inactive");
    if (auto config = v3mf_config_get(host); config && labels_queued) {
        V3MF_Option option{};
        option.struct_size = sizeof(option);
        option.kind = V3MF_CONFIG_BOOL;
        option.key = "reverse";
        option.label = "V3MF_DISPATCH_REVERSE";
        int rc = config->define(&option);
        if (rc) host->log(V3MF_LOG_WARN, ID, "setting unavailable rc=%d", rc);
    }
    auto gui = v3mf_gui_panels_get(host);
    if (!gui || !v3mf_content_get(host) || gui->register_action(ACTION, next, nullptr) ||
        gui->register_text(ROUTE_TEXT, label, nullptr)) {
        host->log(V3MF_LOG_WARN, ID, "GUI or content unavailable; menu skipped");
    }
}
} // namespace

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2 ||
        !V3MF_HAS(api, log) || !V3MF_HAS(api, get_service) || !V3MF_HAS(api, on_event) ||
        !V3MF_HAS(api, plugin_dir_utf8) || !V3MF_HAS(api, run_on_main)) return V3MF_EARG;
    host = api;
    pending = false;
    labels_queued = false;
    menu_queued = false;
    units = 12;
    InterlockedExchange(&revision, 0);
    queued = {};
    shown = {};
    caption[0] = '\0';
    if (host->on_event(V3MF_EVENT_SESSION_RESET, invalidate, nullptr) ||
        host->on_event(V3MF_EVENT_SERVICE_REMOVED, invalidate, nullptr) ||
        host->on_event(V3MF_EVENT_CONFIG_CHANGED, invalidate, nullptr) ||
        host->on_event(V3MF_EVENT_VFS_READY, startup, nullptr) ||
        host->on_event(V3MF_EVENT_CONTENT_READY, startup, nullptr)) return V3MF_EFAIL;
    if (auto content = v3mf_content_get(host)) {
        int rc = content->request_pack(LABELS);
        labels_queued = rc == V3MF_OK;
        if (rc) host->log(V3MF_LOG_WARN, ID, "label request rc=%d", rc);
    }
    if (host->is_early_init_phase())
        return host->on_event(V3MF_EVENT_MAIN_READY, main_ready, nullptr);
    main_ready(nullptr, nullptr, nullptr);
    return V3MF_OK;
}
