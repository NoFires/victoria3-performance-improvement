/* SPDX-License-Identifier: MIT
 * Fake scheduler deliberately separates submission from execution. Only
 * fixture paths are used. All panel calls must stay on the host thread.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "script_errors_fixture.h"
#include "../plugins/v3mf-script-errors/error_parser.c"
#include "../plugins/v3mf-script-errors/log_reader.c"
#include "../plugins/v3mf-script-errors/mod_resolver.c"
#include "../plugins/v3mf-script-errors/source.c"
#include "../plugins/v3mf-script-errors/editor.c"
#include "../plugins/v3mf-script-errors/symbols.c"
#include "../plugins/v3mf-script-errors/diagnosis.c"
#include "../plugins/v3mf-script-errors/baseline.c"
#include "../plugins/v3mf-script-errors/report.c"
#include "../plugins/v3mf-script-errors/panel.c"
#include "../plugins/v3mf-script-errors/service.c"
#include "../plugins/v3mf-script-errors/script_errors.c"

static wchar_t folder[SE_PATH], logdir[SE_PATH], logfile[SE_PATH];
static char folder_utf8[SE_PATH*3];
static int task_busy, in_task, present, failures, queue_count, changed;
static v3mf_task_fn pending;
static void *work_arg;
static v3mf_frame_fn on_tick;
static v3mf_command_fn open_panel;
static V3MF_PanelEvent event;
static const wchar_t *dir_w(void) { return folder; }
static const char *dir_utf8(void) { return folder_utf8; }
static int submit(v3mf_task_fn fn, void *arg, uint64_t *id) {
    assert(!pending && !id && !in_task);
    if (task_busy) return V3MF_EQUOTA;
    pending = fn;
    work_arg = arg;
    ++queue_count;
    return 0;
}
static int no_wait(uint64_t id, uint32_t timeout) { (void)id; (void)timeout; abort(); }
static int no_cancel(uint64_t id) { (void)id; abort(); }
static uint32_t pool(void) { return 1; }
static const V3MF_Task tasks = {sizeof(tasks), 1, submit, no_wait, no_cancel, pool};

static int create(const char *title, V3MF_PanelHandle *panel) {
    assert(!in_task && strstr(title, "脚本错误"));
    *panel = 17;
    return 0;
}
static int destroy(V3MF_PanelHandle h) { assert(h == 17); return 0; }
static int rows(V3MF_PanelHandle h, const V3MF_PanelRow *data, uint32_t count, uint32_t stride) {
    assert(!in_task && h == 17 && count <= V3MF_PANEL_MAX_ROWS && stride == sizeof(*data));
    for (uint32_t i=0; i<count; ++i) {
        const V3MF_PanelRow *r = &data[i];
        assert(r->label && *r->label && strlen(r->label) < SE_WIDTH);
        assert(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, r->label, -1, NULL, 0));
        if (r->value) assert(r->kind == V3MF_PANEL_TEXT && strlen(r->value) < SE_WIDTH);
        if (r->kind != V3MF_PANEL_TEXT) assert(r->id && !r->value);
    }
    ++changed;
    return 0;
}
static int show(V3MF_PanelHandle h, int on) {
    assert(!in_task && h == 17);
    if (present != on) event.kind = on ? V3MF_PANEL_SHOWN : V3MF_PANEL_HIDDEN;
    present = on;
    return 0;
}
static int poll(V3MF_PanelHandle h, V3MF_PanelEvent *ev) {
    assert(!in_task && h == 17);
    if (!event.kind) return V3MF_ENOTFOUND;
    *ev = event;
    event.kind = 0;
    return 0;
}
static int set_ms(V3MF_PanelHandle h, uint32_t ms) { (void)h; (void)ms; return 0; }
static const V3MF_Panel ui = {sizeof(ui), 1, create, destroy, rows, show, set_ms, poll};
static int live_mode;
static int read_live(const V3PerfLogKey *key, V3PerfLogCounts *out) {
    assert(in_task && out->struct_size == sizeof(*out));
    if (live_mode == 2) return V3MF_EBUSY;
    *out = (V3PerfLogCounts){.struct_size=sizeof(*out),.errors=606,.suppressed=600,.exempt=1};
    if (key) {
        const char *body = "invalid effect at events/demo.txt:35";
        V3PerfLogKey expected = v3perf_log_key("jomini_effect.cpp:3",body,strlen(body));
        assert(key->a==expected.a && key->b==expected.b);
        out->matches = 605;
        out->matches_suppressed = 600;
    }
    return 0;
}
static const V3PerfLogFilterV1 live_service = {sizeof(live_service),1,read_live};
static const void *service(const char *name) {
    if (live_mode && !strcmp(name,V3PERF_LOG_FILTER_SERVICE)) return &live_service;
    return !strcmp(name, V3MF_TASK_SERVICE) ? &tasks : NULL;
}
static int linked,requests;
static uint32_t target_type, target_id;
static const DiagnosticLink *registered;
static const V3MF_Errors *stats;
static unsigned signals;
static uint64_t last_notice;
static int register_link(const char *name, const void *table) {
    if (!strcmp(name,V3MF_ERRORS_SERVICE)) {
        stats = table;
        return 0;
    }
    assert(!strcmp(name,ERRORS_LINK) && table);
    registered = table;
    return 0;
}
static int inspect(uint32_t type, uint32_t id) {
    assert(!in_task);
    ++requests;
    target_type = type;
    target_id = id;
    return 0;
}
static const DiagnosticLink peer = {sizeof(DiagnosticLink),1,inspect};
static const void *service_from(const char *id, const char *name) {
    if (!strcmp(id,V3MF_ERRORS_PROVIDER) && !strcmp(name,V3MF_ERRORS_SERVICE)) return stats;
    if (!strcmp(id,"v3mf-inspector") && !strcmp(name,INSPECTOR_LINK)) return linked ? &peer : NULL;
    assert(!strcmp(id,V3MF_PANEL_PROVIDER) && !strcmp(name,V3MF_PANEL_SERVICE));
    return &ui;
}
static int subscribe_frame(v3mf_frame_fn fn, void *user) { (void)user; on_tick = fn; return 0; }
static int subscribe(const char *name, v3mf_event_fn fn, void *user) {
    (void)name; (void)fn; (void)user; return 0;
}
static int reg(const char *name, const char *help, v3mf_command_fn fn, void *user) {
    assert(!strcmp(name,"v3errors") && help && !user);
    open_panel = fn;
    return 0;
}
static int console(const char *fmt, ...) { (void)fmt; return 0; }
static void log_msg(int level, const char *tag, const char *fmt, ...) {
    (void)level; (void)tag; (void)fmt; ++failures;
}
static int on_summary(const char *name, void *data);
static const V3MF_API host = {
    .emit_event = on_summary,
    .register_service = register_link,
    .struct_size = sizeof(host), .api_version = 2, .log = log_msg, .print = console, .get_service = service,
    .get_service_from = service_from, .game_dir_w = dir_w, .framework_dir_w = dir_w, .user_dir_utf8 = dir_utf8,
    .on_frame = subscribe_frame, .on_event = subscribe, .register_command = reg
};

static int on_summary(const char *name, void *data) {
    assert(!strcmp(name,V3MF_EVENT_ERRORS_CHANGED) && !data && !in_task);
    V3MF_ErrorSummary s = {.struct_size = sizeof(s)};
    const V3MF_Errors *provider = v3mf_errors_get(&host);
    assert(provider && !provider->summary(&s) && s.revision > last_notice);
    last_notice = s.revision;
    ++signals;
    return 0;
}

static void append(const char *text) {
    HANDLE h = CreateFileW(logfile, FILE_APPEND_DATA, FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD n = 0;
    assert(h != INVALID_HANDLE_VALUE && WriteFile(h, text, (DWORD)strlen(text), &n, NULL) && n == strlen(text));
    CloseHandle(h);
}
static void finish_task(void) {
    assert(pending && state == BUSY);
    on_tick(NULL);
    in_task = 1;
    pending(work_arg);
    pending = NULL;
    in_task = 0;
    assert(state == READY);
    on_tick(NULL);
}
static void tick(void) {
    due = 0;
    on_tick(NULL);
    finish_task();
}
static uint32_t id_for(SeAction a, uint32_t key) {
    for (uint32_t i=0; i<shown.count; ++i) {
        const SeInput *in = &shown.rows[i].input;
        if (in->action == a && (key == UINT32_MAX || in->arg == key)) return serial+i+1;
    }
    assert(!"action missing");
    return 0;
}
static void click(SeAction a, unsigned arg) {
    event.kind = a == SE_UNREAD || a == SE_RECENT ? V3MF_PANEL_CHANGED : V3MF_PANEL_CLICKED;
    event.id = id_for(a, event.kind == V3MF_PANEL_CHANGED ? UINT32_MAX : arg);
    event.checked = arg;
    on_tick(NULL);
    finish_task();
}
static int has(const char *text) {
    for (unsigned i=0; i<shown.count; ++i)
        if (strstr(shown.rows[i].label,text) || strstr(shown.rows[i].value,text)) return 1;
    return 0;
}

static void test_diagnostics(void) {
    wchar_t events[SE_PATH], path[SE_PATH], baseline[SE_PATH], other[SE_PATH], dir[SE_PATH];
    assert(se_join(events,folder,L"events") && CreateDirectoryW(events,NULL));
    assert(se_join(path,events,L"demo.txt") && se_join(baseline,folder,L"script-errors-baseline.v1"));
    FILE *file = _wfopen(path,L"wb");
    assert(file);
    for (int i=1; i<=40; ++i) fprintf(file,"PrivateSource%d\r\n",i);
    assert(!fclose(file));
    /* Reuse one directory in the fake scheduler. The core test builds
     * independent copies of the same script in seven real directories. */
    SeFile *f = &job.store.paths[1];
    job.mods.count = 8;
    for (unsigned i=0; i<8; ++i) {
        wcscpy(job.mods.roots[i].dir,folder);
        snprintf(job.mods.roots[i].label,192,"候选%u",i);
    }
    assert(se_join(dir,logdir,L"events") && CreateDirectoryW(dir,NULL) && se_join(other,dir,L"demo.txt"));
    wcscpy(job.mods.roots[0].dir,logdir);
    file = _wfopen(other,L"wb");
    assert(file);
    for (int i=1; i<=40; ++i) fprintf(file,"VersionA%d\r\n",i);
    assert(!fclose(file));
    f->hits = 8;
    f->matches[0] = 255;
    assert(registered && registered->open(2,1) == V3MF_EARG);
    click(SE_COMPARE,0);
    assert(has("基线缺失"));
    click(SE_SAVE,0);
    click(SE_BACK,0);
    assert(has("基线缺失") && GetFileAttributesW(baseline)==INVALID_FILE_ATTRIBUTES);
    click(SE_SAVE,0);
    click(SE_WRITE,0);
    assert(has("已保存") && GetFileAttributesW(baseline)!=INVALID_FILE_ATTRIBUTES);
    append("[10:27:02][jomini_script_system.cpp:4]: invalid scope state id=0x01000007 at events/demo.txt:35\n");
    linked = 1;
    tick();
    tick();
    click(SE_COMPARE,0);
    assert(has("新增 1 条") && has("复现 1 条"));
    click(SE_SELECT,2);
    assert(has("排查建议") && has("0x01000007") && has("候选7"));
    click(SE_LAYERS,1);
    assert(has("可能被覆盖") && has("候选7") && !has("候选1"));
    click(SE_NEXT,0);
    assert(has("候选0") && !has("候选7"));
    click(SE_OPEN_COPY,0);
    assert(has("▶ 35") && has("VersionA32") && has("VersionA38") && !has("VersionA39"));
    assert(has("目标行显示文本不同") && has("PrivateSource35") && !has("PrivateSource34"));
    click(SE_BACK,0);
    assert(has("候选0"));
    click(SE_BACK,0);
    click(SE_PREVIEW,1);
    assert(has("候选7") && has("PrivateSource35"));
    assert(DeleteFileW(path));
    click(SE_RELOAD,0);
    assert(!has("PrivateSource") && has("不可用"));
    click(SE_BACK,0);
    assert(!job.browser.source.count);
    click(SE_INSPECT,0);
    assert(requests == 1 && target_type == V3MF_SCRIPT_STATE && target_id == 0x01000007);
    show(window,0);
    tick();
    assert(!shown.count && !registered->open(0,0));
    tick();
    assert(has("排查建议") && job.browser.entry == 2);
    signal_change(V3MF_EVENT_SESSION_RESET,NULL,NULL);
    tick();
    /* The original diagnostic text still contains its old ID. Only the
     * button must stop offering to resolve it in a different session. */
    assert(has("玩家概览") && !has("查看当前战局"));
    click(SE_INSPECT,0);
    assert(requests == 2 && !target_type && !target_id);
    linked = 0;
    click(SE_INSPECT,0);
    assert(requests == 2 && has("检查器不可用"));
    click(SE_BACK,0);
    assert(has("新增 1 条"));
    click(SE_BACK,0);
    click(SE_MODS,0);
    click(SE_NEXT,0);
    click(SE_BY_MOD,7);
    assert(has("demo.txt"));
    assert(DeleteFileW(other) && RemoveDirectoryW(dir));
    assert(DeleteFileW(baseline) && RemoveDirectoryW(events));
}

static void test_search_navigation(void) {
    wchar_t path[SE_PATH], dir[SE_PATH];
    assert(se_join(dir,folder,L"events") && CreateDirectoryW(dir,NULL));
    assert(se_join(path,dir,L"demo.txt"));
    FILE *file = _wfopen(path,L"wb");
    assert(file && fputs("namespace = demo\ndemo.1 = {\n}\n",file)>=0 && !fclose(file));
    open_panel("find ../bad",NULL);
    assert(!show_requested);
    open_panel("find demo.1",NULL);
    tick();
    for (int i=0; job.browser.search.running && i<12; ++i) tick();
    assert(has("查找完成") && has("demo.1") && has("候选7") && has("1 / 2"));
    click(SE_NEXT,0);
    assert(has("2 / 2"));
    click(SE_HIT,6);
    assert(has("▶ 2") && has("候选1") && has("VS Code"));
    click(SE_BACK,0);
    assert(has("2 / 2"));
    click(SE_RESCAN,0);
    click(SE_BACK,0);
    assert(!job.browser.search.running && !job.browser.search.depth && has("日志记录"));
    assert(DeleteFileW(path) && RemoveDirectoryW(dir));
}

static void test_pages_and_text(void) {
    SeStore *s = &job.store;
    memset(s, 0, sizeof(*s));
    SeParser parser = {0};
    char line[192];
    for (unsigned i = 1; i <= 10; ++i) {
        int n = snprintf(line, sizeof(line), "[12:00:00][lexer.cpp:3]: events/demo.txt:%u\n", i);
        se_feed(&parser, s, line, (size_t)n);
    }
    int n = snprintf(line, sizeof(line), "[12:00:01][lexer.cpp:3]: events/demo.txt:11 ");
    se_feed(&parser, s, line, (size_t)n);
    for (int i = 0; i < 800; ++i) se_feed(&parser, s, "测试", strlen("测试"));
    se_feed(&parser, s, " END\n", 5);
    se_flush(&parser, s);
    assert(s->groups == 1 && s->count == 11);
    SeBrowser *b = &job.browser;
    b->screen = SE_ITEMS;
    b->group = 1;
    b->recent = b->unread = 0;
    b->pages[SE_ITEMS] = 0;
    se_render(&shown, b, s, &job.reader, &job.mods);
    assert(has("1 / 2") && has("行 1 ") && !has("行 11 "));
    se_navigate(b, (SeInput){.action=SE_NEXT}, s);
    se_render(&shown, b, s, &job.reader, &job.mods);
    assert(has("2 / 2") && has("行 11 "));
    se_navigate(b, (SeInput){.action=SE_SELECT,.arg=11}, s);
    for (int k = 0; k < 20; ++k) {
        se_render(&shown, b, s, &job.reader, &job.mods);
        assert(shown.count < V3MF_PANEL_MAX_ROWS && has("测试"));
        if (!has("下一段")) break;
        se_navigate(b, (SeInput){.action=SE_MORE_TEXT}, s);
    }
    assert(has("END") && has("上一段"));
    se_navigate(b, (SeInput){.action=SE_BACK}, s);
    assert(b->screen == SE_ITEMS && b->pages[SE_ITEMS] == 1);
}

static void test_stats(void) {
    V3MF_ErrorSummary s = {.struct_size=sizeof(s)};
    V3MF_ErrorEntry page[3] = {0};
    uint32_t written = 100;
    assert(!stats->summary(&s) && s.revision && s.source == V3MF_ERRORS_DISK);
    assert(s.records == 5 && s.distinct == 2 && s.unread == 2 && s.current == 5);
    assert(s.kinds[V3MF_ERROR_EFFECT].records == 4 && s.kinds[V3MF_ERROR_SCOPE].unread == 1);
    assert(!stats->read(s.revision,1,page,3,sizeof(*page),&written) && written == 2);
    assert(page[1].id == 2 && page[1].line == 35 && page[0].file_id == page[1].file_id);
    assert(page[0].unread == 1 && page[1].current == 1 && page[1].kind == V3MF_ERROR_SCOPE);
    page[0].unread = 999;
    assert(!stats->read(s.revision,1,page,1,sizeof(*page),&written) && written==1 && page[0].unread==1);
    assert(stats->read(s.revision,3,page,1,sizeof(*page),&written)==V3MF_ENOTFOUND && !written);
    assert(stats->read(s.revision,0,page,1,sizeof(*page),&written)==V3MF_EARG);
    assert(stats->read(s.revision,1,page,65,sizeof(*page),&written)==V3MF_EARG);
    assert(stats->read(s.revision,1,page,1,sizeof(*page)-1,&written)==V3MF_EARG && !written);
    assert(stats->read(s.revision,1,NULL,1,sizeof(*page),&written)==V3MF_EARG);
    assert(stats->read(s.revision,1,page,1,sizeof(*page),NULL)==V3MF_EARG);
    assert(stats->summary(NULL)==V3MF_EARG && stats->summary(&(V3MF_ErrorSummary){0})==V3MF_EARG);
    AcquireSRWLockExclusive(&stats_lock);
    assert(stats->summary(&s)==V3MF_EBUSY);
    assert(stats->read(s.revision,1,page,1,sizeof(*page),&written)==V3MF_EBUSY && !written);
    ReleaseSRWLockExclusive(&stats_lock);
    uint64_t before = s.revision;
    tick();
    assert(!stats->summary(&s) && s.revision==before);
    show(window,0);
    append("[12:02:01][x.cpp:10]: [v3perf log_filter] suppressed=500 dup(s)\n");
    tick();
    assert(!stats->summary(&s) && (s.flags & V3MF_ERRORS_PENDING));
    tick();
    assert(stats->read(before,1,page,1,sizeof(*page),&written)==V3MF_EBUSY && !written);
    assert(!stats->summary(&s) && s.records==5 && s.filter_summaries==1 && !s.flags);
    Sleep(260);
    tick();
    assert(signals>=2 && last_notice==s.revision && !shown.count);
    unsigned n = signals;
    tick();
    assert(signals==n);
    const V3MF_Errors *saved = stats;
    V3MF_Errors invalid = *saved;
    stats = &invalid;
    invalid.abi_version++;
    assert(!v3mf_errors_get(&host));
    invalid = *saved;
    invalid.struct_size--;
    assert(!v3mf_errors_get(&host));
    stats = NULL;
    assert(!v3mf_errors_get(&host));
    stats = saved;
}

int main(void) {
    wchar_t tmp[SE_PATH], leaf[96];
    se_test_temp_dir(tmp);
    swprintf(leaf, 96, L"V3MF UI %lu-%llu", GetCurrentProcessId(), GetTickCount64());
    assert(se_join(folder,tmp,leaf) && CreateDirectoryW(folder,NULL));
    assert(se_join(logdir,folder,L"logs") && CreateDirectoryW(logdir,NULL));
    assert(se_join(logfile,logdir,L"error.log"));
    assert(WideCharToMultiByte(CP_UTF8,0,folder,-1,folder_utf8,sizeof(folder_utf8),NULL,NULL));
    const char *line = "[10:25:30][jomini_effect.cpp:3]: invalid effect at events/demo.txt:35\n";
    append(line);
    append(line);
    assert(!v3mf_plugin_load(&host) && present);
    assert(stats && v3mf_errors_get(&host)==stats);
    V3MF_ErrorSummary initial = {.struct_size=sizeof(initial)};
    assert(stats->summary(&initial)==V3MF_EBUSY);
    task_busy = 1;
    on_tick(NULL);
    assert(!queue_count && state == IDLE);
    task_busy = 0;
    tick();
    tick();
    assert(has("2 次") && has("效果") && job.store.total == 2);
    assert(has("过滤前计数不可用"));
    live_mode = 1;
    tick();
    assert(has("606 次") && has("抑制 600") && job.store.total==2);
    int before = changed;
    tick();
    assert(changed == before); /* idle poll must not rebuild the window */
    uint32_t old = id_for(SE_MARK_ALL,0);
    event = (V3MF_PanelEvent){sizeof(event),V3MF_PANEL_CLICKED,old,0};
    on_tick(NULL);
    append(line);
    finish_task();
    tick();
    assert(job.store.entries[1].seen == 2 && job.store.total == 3 && has("+1"));
    click(SE_UNREAD,1);
    click(SE_BY_KIND,SE_EFFECT);
    assert(has("demo.txt"));
    click(SE_GROUP,1);
    assert(has("行 35"));
    click(SE_SELECT,1);
    assert(has("events/demo.txt") && has("jomini_effect.cpp:3") && has("脚本行号"));
    assert(has("605 次") && has("抑制 600"));
    live_mode = 2;
    tick();
    assert(has("605 次"));
    live_mode = 0;
    tick();
    assert(!has("605 次") && job.store.total==3);
    click(SE_SEARCH,0);
    assert(has("v3errors find"));
    click(SE_BACK,0);
    assert(has("脚本行号"));
    event = (V3MF_PanelEvent){sizeof(event),V3MF_PANEL_CLICKED,old,0};
    tick();
    assert(job.store.entries[1].seen == 2); /* stale action */
    click(SE_MARK_ENTRY,1);
    click(SE_BACK,0);
    assert(has("暂无新增"));
    click(SE_HOME,0);
    click(SE_UNREAD,0);
    click(SE_MODS,0);
    click(SE_BY_MOD,SE_UNKNOWN);
    assert(has("demo.txt"));
    click(SE_RECENT,1);
    assert(job.browser.recent);
    show(window,0);
    append(line);
    tick();
    tick();
    assert(!shown.count && job.store.total == 4);
    signal_change(V3MF_EVENT_SESSION_RESET,NULL,NULL);
    open_panel("",NULL);
    on_tick(NULL);
    finish_task();
    if (pending) finish_task();
    assert(present && job.store.boundaries == 1 && has("4 次") && !failures);
    test_diagnostics();
    test_search_navigation();
    test_stats();
    test_pages_and_text();
    assert(DeleteFileW(logfile) && RemoveDirectoryW(logdir) && RemoveDirectoryW(folder));
    puts("PASS script error panel: scheduling, overload, seen race, stale clicks, drilldown and hidden updates");
    return 0;
}
