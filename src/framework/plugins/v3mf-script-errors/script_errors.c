/* SPDX-License-Identifier: MIT */
#include "view.h"
#include "v3mf_config.h"
#include "v3mf_task.h"
#include "v3mf_errors.h"
#include "../diagnostic_link.h"

#define TAG "v3mf-script-errors"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.3.0", "V3MF", "Script error diagnostics for Victoria 3",
                        NULL, V3MF_PANEL_PROVIDER, "gui config", V3MF_FLAG_NONE, 2u);

/* This single mailbox has one owner at a time. A task never calls into the
 * panel or game. It publishes an immutable page before returning ownership.
 * Even during catch-up there is at most one outstanding disk operation. */
enum { IDLE, BUSY, READY };
extern const V3MF_Errors se_errors_service;
typedef struct {
    wchar_t user[SE_PATH], game[SE_PATH], framework[SE_PATH];
    const char *game_version, *host_version;
    SeInput input;
    char query[SE_TERM];
    int settings, unread, recent, visible, changed, initialized, link_result;
    int stats_enabled, stats_changed;
    LONG resets;
    SeReader reader;
    SeStore store;
    SeMods mods;
    SeBrowser browser;
    SeView result;
} Job;
static Job job;
static volatile LONG state, changed_settings, resets, show_requested;
static SRWLOCK query_lock = SRWLOCK_INIT;
static char pending_query[SE_TERM];
static volatile LONG64 occurrences;
static const V3MF_API *api;
static V3MF_PanelHandle window;
static SeView shown;
static uint32_t serial, interval = 250;
static int visible;
static ULONGLONG due;

static int resume_errors(uint32_t type, uint32_t id) {
    if (type || id) return V3MF_EARG;
    InterlockedExchange(&show_requested,2);
    return V3MF_OK;
}
static const DiagnosticLink resume_link = {sizeof(DiagnosticLink),1,resume_errors};

static int update_search(Job *j) {
    SeBrowser *b = &j->browser;
    SeSearch *s = &b->search;
    if (b->screen != SE_RESULTS_PAGE) return 0;
    char query[SE_TERM] = {0};
    switch (j->input.action) {
    case SE_SEARCH:
        se_search_cancel(s);
        memset(s,0,sizeof(*s));
        break;
    case SE_QUERY: strcpy(query,j->query); break;
    case SE_SUGGEST: se_suggestion(query,j->store.entries[b->entry].text); break;
    case SE_RESCAN: strcpy(query,s->query); break;
    case SE_PASTE:
        if (!se_clipboard_query(query)) strcpy(b->notice,"请先复制一个符号名，最多 96 个字符");
        break;
    default: break;
    }
    if (*query) se_search_start(s,&j->mods,query);
    if (!s->running) return 0;
    if (!j->visible) {
        se_search_cancel(s);
        s->limited = 1;
        strcpy(b->notice,"隐藏时已停止查找，可重新搜索");
    } else se_search_step(s,&j->mods);
    return 1;
}

static void update_code(Job *j) {
    SeBrowser *b = &j->browser;
    const SeStore *s = &j->store;
    if (b->screen == SE_EDITOR_CONFIRM) {
        if (j->input.action == SE_LAUNCH || !j->visible) {
            if (j->visible) snprintf(b->notice,sizeof(b->notice),"%s",se_editor_launch(&b->editor));
            memset(&b->editor,0,sizeof(b->editor));
            b->screen = SE_CODE;
        }
        return;
    }
    if (b->screen != SE_CODE) return;
    const SeFile *file = b->from_search ? &b->symbol_file : &s->paths[b->file];
    if (j->input.action == SE_EDITOR) {
        const char *error = se_editor_prepare(&b->editor,&j->mods,file,b->root,&b->source);
        if (error) snprintf(b->notice,sizeof(b->notice),"%s",error);
        else b->screen = SE_EDITOR_CONFIRM;
        return;
    }
    SeAction a = j->input.action;
    if (a != SE_PREVIEW && a != SE_OPEN_COPY && a != SE_RELOAD && a != SE_HIT) return;
    const SeEntry *e = &s->entries[b->entry];
    uint32_t line = b->from_search ? b->search.hits[b->hit].line : e->line_file == b->file ? e->line : 0;
    se_preview(&b->source,&j->mods,file,b->root,line);
    unsigned first = se_preferred(file);
    memset(&b->reference,0,sizeof(b->reference));
    if (!b->from_search && first != b->root && line && !b->source.error)
        se_preview(&b->reference,&j->mods,file,first,line);
}

static void work(void *user) {
    Job *j = user;
    SeStore *s = &j->store;
    SeReader *r = &j->reader;
    SeBrowser *b = &j->browser;
    int dirty = !j->initialized || j->changed || j->input.action || j->settings || j->resets;
    if (!j->initialized) {
        se_load_mods(&j->mods, j->user, j->game);
        j->initialized = 1;
    }
    if (j->settings) {
        b->unread = j->unread;
        b->recent = j->recent;
    }
    if (j->resets) {
        s->boundaries += (unsigned)j->resets;
        s->last_reset = s->total;
        snprintf(b->notice, sizeof(b->notice), "战局重置 · 此前已读取 %llu 次", s->total);
    }
    /* Apply seen marks before polling. New errors in this batch remain unread. */
    if (j->input.action != SE_NONE) se_navigate(b, j->input, s);
    if (j->input.action == SE_INSPECT && j->link_result)
        strcpy(b->notice,"检查器不可用，请检查插件和单机战局");
    dirty |= update_search(j);
    update_code(j);
    const V3PerfLogFilterV1 *filter = v3perf_log_filter_get(api);
    V3PerfLogCounts live = {0};
    const SeEntry *selected = b->screen == SE_DETAIL ? &s->entries[b->entry] : NULL;
    int rc = se_read_counts(filter,selected,&live);
    if (rc == V3MF_EBUSY && !j->input.action) live = r->live;
    else if (rc) memset(&live,0,sizeof(live));
    if (memcmp(&r->live,&live,sizeof(live))) {
        r->live = live;
        if (selected || b->screen == SE_OVERVIEW) dirty = 1;
    }
    if (j->input.action == SE_MD || j->input.action == SE_JSON) {
        char file[96];
        if (se_export(j->framework, s, r, &j->mods, j->game_version, j->host_version,
                      j->input.action == SE_JSON, file, sizeof(file), filter))
            snprintf(b->notice, sizeof(b->notice), "已导出  reports/%s", file);
        else strcpy(b->notice, "导出失败，请检查框架目录写入权限");
    }
    uint64_t before = s->total + s->invalid + s->summaries + r->gaps;
    int waiting = r->waiting, backlog = r->backlog;
    uint32_t file = j->mods.next_file;
    se_poll(r, s, j->user);
    se_resolve(&j->mods, s, 256);
    if (j->input.action == SE_COMPARE || j->input.action == SE_WRITE) {
        int save = j->input.action == SE_WRITE;
        b->diff_error = se_baseline(j->framework,s,r,&b->diff,save);
        if (save) snprintf(b->notice,sizeof(b->notice),"%s",b->diff_error ? b->diff_error : "已保存本次活动日志基线");
    }
    dirty |= before != s->total + s->invalid + s->summaries + r->gaps ||
             waiting != r->waiting || backlog != r->backlog || file != j->mods.next_file;
    if (dirty && j->visible) se_render(&j->result, b, s, r, &j->mods);
    if (j->stats_enabled)
        j->stats_changed |= se_publish_stats(s,r,j->input.action == SE_MARK_ALL ||
                                            j->input.action == SE_MARK_KIND || j->input.action == SE_MARK_ENTRY);
    j->changed = dirty;
    InterlockedExchange64(&occurrences, (LONG64)s->total);
    InterlockedExchange(&state, READY);
}

static void signal_change(const char *event, void *data, void *user) {
    (void)data; (void)user;
    if (!strcmp(event, V3MF_EVENT_SESSION_RESET)) InterlockedIncrement(&resets);
    else InterlockedExchange(&changed_settings, 1);
}

static void command(const char *args, void *user) {
    (void)user;
    if (!args || !*args) InterlockedExchange(&show_requested, 1);
    else if (!_strnicmp(args,"find ",5)) {
        char term[SE_TERM];
        if (!se_query(term,args+5)) { api->print("Expected one identifier, 1-96 characters\n"); return; }
        AcquireSRWLockExclusive(&query_lock);
        strcpy(pending_query,term);
        ReleaseSRWLockExclusive(&query_lock);
        InterlockedExchange(&show_requested,3);
        return;
    } else if (_stricmp(args, "status")) { api->print("v3errors [status | find <symbol>]\n"); return; }
    api->print("v3mf-script-errors: %llu log records\n", (unsigned long long)InterlockedCompareExchange64(&occurrences,0,0));
}

static int publish(const V3MF_Panel *p) {
    const SeView *v = &job.result;
    if (!memcmp(v, &shown, sizeof(shown))) return V3MF_OK;
    V3MF_PanelRow rows[V3MF_PANEL_MAX_ROWS];
    uint32_t next = serial + 128;
    for (uint32_t i=0; i<v->count; ++i) {
        const SeRow *line = &v->rows[i];
        SeAction action = line->input.action;
        int check = action == SE_UNREAD || action == SE_RECENT;
        rows[i] = (V3MF_PanelRow){
            sizeof(*rows), !action ? V3MF_PANEL_TEXT : check ? V3MF_PANEL_CHECKBOX : V3MF_PANEL_BUTTON,
            action ? next+i+1 : 0, line->input.checked, line->label, line->value[0] ? line->value : NULL
        };
    }
    int rc = p->set_rows(window, rows, v->count, sizeof(*rows));
    if (!rc) {
        serial = next;
        shown = *v;
    }
    return rc;
}

static void options(void) {
    const V3MF_Config *c = v3mf_config_get(api);
    int32_t value;
    if (c && !c->get("refresh_ms", &value) && value >= 250 && value <= 2000) interval = (uint32_t)value;
    if (c && !c->get("only_new", &value)) job.unread = !!value;
    if (c && !c->get("recent", &value)) job.recent = !!value;
}

static void frame(void *user) {
    (void)user;
    LONG phase = InterlockedCompareExchange(&state, IDLE, IDLE);
    if (phase == BUSY) return;
    ULONGLONG now = GetTickCount64();
    /* Consumers pull a fresh copy with get_service_from. Never call
     * listeners while the writer lock is held or on a worker thread. */
    static ULONGLONG next_signal;
    if (job.stats_changed && now >= next_signal && V3MF_HAS(api,emit_event)) {
        job.stats_changed = 0;
        next_signal = now + 250;
        api->emit_event(V3MF_EVENT_ERRORS_CHANGED,NULL);
    }
    const V3MF_Panel *p = v3mf_panel_get(api);
    if (!p) return;
    if (phase == READY) {
        static ULONGLONG retry;
        if (now < retry) return;
        if (visible && job.changed && publish(p)) {
            if (!retry) api->log(V3MF_LOG_WARN, TAG, "Panel rejected page");
            retry = now + 1000;
            return;
        }
        retry = 0;
        due = now + (job.reader.backlog || job.mods.next_file <= job.store.files ||
                     job.browser.search.running ? 25 : visible ? interval : 1000);
        job.changed = job.settings = job.resets = 0;
        job.input = (SeInput){0};
        InterlockedExchange(&state, IDLE);
    }
    LONG request = InterlockedExchange(&show_requested, 0);
    if (request) {
        if (p->show(window, 1)) return;
        if (request == 1) job.input = (SeInput){.action = SE_HOME};
        if (request == 3) {
            AcquireSRWLockShared(&query_lock);
            strcpy(job.query,pending_query);
            ReleaseSRWLockShared(&query_lock);
            job.input = (SeInput){.action = SE_QUERY};
        }
        visible = 1;
        job.changed = 1;
        due = 0;
    }
    V3MF_PanelEvent ev = {.struct_size = sizeof(ev)};
    while (!job.input.action && p->poll(window, &ev) == V3MF_OK) {
        if (ev.kind == V3MF_PANEL_SHOWN || ev.kind == V3MF_PANEL_HIDDEN ||
            ev.kind == V3MF_PANEL_UNAVAILABLE) {
            visible = ev.kind == V3MF_PANEL_SHOWN;
            if (!visible) {
                serial += 128;
                memset(&shown, 0, sizeof(shown));
                p->set_rows(window, NULL, 0, sizeof(V3MF_PanelRow));
                if (ev.kind == V3MF_PANEL_UNAVAILABLE) api->log(V3MF_LOG_WARN, TAG, "Panel unavailable");
            }
            job.changed = 1;
            due = 0;
        } else if (visible && (ev.kind == V3MF_PANEL_CLICKED || ev.kind == V3MF_PANEL_CHANGED)) {
            uint32_t i = ev.id - serial - 1;
            if (i >= shown.count) continue;
            job.input = shown.rows[i].input;
            job.input.checked = ev.checked;
            if (job.input.action == SE_INSPECT) {
                const DiagnosticLink *link = tool_link(api,1);
                job.link_result = !link || job.resets || InterlockedCompareExchange(&resets,0,0)
                    ? V3MF_EBUSY : link->open(shown.target_type,shown.target_id);
            }
            due = 0;
        }
    }
    if (InterlockedExchange(&changed_settings, 0)) {
        options();
        job.settings = 1;
        due = 0;
    }
    LONG changes = InterlockedExchange(&resets, 0);
    if (changes) { job.resets += changes; due = 0; }
    if (now < due) return;
    int inspector = tool_link(api,1) != NULL;
    if (job.browser.inspector != inspector) {
        job.browser.inspector = inspector;
        job.changed = 1;
    }
    const V3MF_Task *t = v3mf_task_get(api);
    job.visible = visible;
    InterlockedExchange(&state, BUSY);
    if (!t || t->submit_parallel(work, &job, NULL)) {
        InterlockedExchange(&state, IDLE);
        due = now + 1000;
    }
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *host) {
    const V3MF_Panel *p = v3mf_panel_get(host);
    if (!p || !v3mf_task_get(host) || !V3MF_HAS(host, on_frame) || !V3MF_HAS(host, on_event) ||
        !V3MF_HAS(host, user_dir_utf8) || !V3MF_HAS(host, game_dir_w) || !V3MF_HAS(host, framework_dir_w) ||
        !V3MF_HAS(host, register_command) || !V3MF_HAS(host, log) || !V3MF_HAS(host, print))
        return V3MF_ENOTFOUND;
    api = host;
    const wchar_t *game = api->game_dir_w(), *fw = api->framework_dir_w();
    const char *user = api->user_dir_utf8();
    if (!game || !fw || !user || !*user || !*fw || !*game || wcslen(game) >= SE_PATH ||
        wcslen(fw) >= SE_PATH || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, user, -1, job.user, SE_PATH))
        return V3MF_EARG;
    wcscpy(job.game, game);
    wcscpy(job.framework, fw);
    job.host_version = V3MF_HAS(api, loader_version) ? api->loader_version() : NULL;
    job.game_version = V3MF_HAS(api, game_version) ? api->game_version() : NULL;
    int rc = p->create("V3MF  /  脚本错误分析", &window);
    if (rc) return rc;
    const V3MF_Config *c = v3mf_config_get(api);
    if (c) {
        const V3MF_Option defs[] = {
            {sizeof(V3MF_Option), V3MF_CONFIG_NUMBER, 0, "refresh_ms", "V3MF_ERRORS_REFRESH_MS", 250,250,2000,250,0,0,NULL},
            {sizeof(V3MF_Option), V3MF_CONFIG_BOOL, 0, "only_new", "V3MF_ERRORS_ONLY_NEW", 0,0,0,0,0,0,NULL},
            {sizeof(V3MF_Option), V3MF_CONFIG_BOOL, 0, "recent", "V3MF_ERRORS_RECENT", 0,0,0,0,0,0,NULL}
        };
        for (unsigned i=0; i < sizeof(defs)/sizeof(*defs) && !rc; ++i) rc = c->define(&defs[i]);
        if (!rc) rc = api->on_event(V3MF_EVENT_CONFIG_CHANGED, signal_change, NULL);
        changed_settings = 1;
    }
    if (!rc) rc = api->on_event(V3MF_EVENT_SESSION_RESET, signal_change, NULL);
    if (!rc) rc = api->register_command("v3errors", "Open error panel or query status", command, NULL);
    if (!rc) rc = api->on_frame(frame, NULL);
    if (!rc) rc = p->show(window, 1);
    if (!rc && V3MF_HAS(api,register_service)) {
        job.stats_enabled = !api->register_service(V3MF_ERRORS_SERVICE,&se_errors_service);
        if (!job.stats_enabled) api->log(V3MF_LOG_WARN,TAG,"Read-only error service unavailable");
    }
    if (!rc && V3MF_HAS(api,register_service) && api->register_service(ERRORS_LINK,&resume_link))
        api->log(V3MF_LOG_WARN,TAG,"Inspector return link unavailable");
    if (rc) p->destroy(window);
    return rc;
}
