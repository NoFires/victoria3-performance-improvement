/* SPDX-License-Identifier: MIT
 * Offline consumer tests. The fake engine changes the lifetime on every tick.
 * Never open the system clipboard or require an installed game.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <windows.h>

/* Exercise UTF-16 conversion and ownership transfer with a private sink. */
static int clipboard_busy, clipboard_opens;
static HGLOBAL clipboard;
static HWND active = HWND_MESSAGE, foreground;
static DWORD fake_process(HWND h, DWORD *pid) {
    *pid = h == HWND_MESSAGE ? GetCurrentProcessId() : GetCurrentProcessId() + 1;
    return 1;
}
static int fake_open(HWND h) {
    assert(h == HWND_MESSAGE && !clipboard);
    ++clipboard_opens;
    return !clipboard_busy;
}
static HANDLE fake_set(UINT type, HANDLE mem) {
    assert(type == CF_UNICODETEXT && mem && !clipboard_busy);
    clipboard = mem;
    return mem;
}
#define GetActiveWindow() active
#define GetForegroundWindow() foreground
#define GetWindowThreadProcessId fake_process
#define OpenClipboard fake_open
#define EmptyClipboard() TRUE
#define SetClipboardData fake_set
#define CloseClipboard() ((void)0)
#include "../plugins/v3mf-inspector/inspector.c"
#undef GetActiveWindow
#undef GetForegroundWindow
#undef GetWindowThreadProcessId
#undef OpenClipboard
#undef EmptyClipboard
#undef SetClipboardData
#undef CloseClipboard

static Page shown;
static V3MF_PanelEvent events[16];
static unsigned head, tail;
static int opened, destroyed, reg_fail, missing_panel, no_session, no_objects, prints;
static v3mf_frame_fn tick;
static v3mf_command_fn command;
static v3mf_event_fn notify;
static int in_tick, single = 1, playing = 1, stale, transferred, reset_during_read;
static uint64_t session_id = 9, lifetime;
static unsigned player_calls, next_calls, resolves, reads, total = 9;
static uint32_t my_id = 0x02000001u;
static const char *gdp = "£ 42.3M";
static const char *names[] = {"普鲁士", "勃兰登堡", "钢铁厂", "德意志市场", "卡尔", "实业家", "工程师"};

static void post(unsigned kind, unsigned id, unsigned checked) {
    assert(tail - head < 16);
    events[tail++ % 16] = (V3MF_PanelEvent){sizeof(V3MF_PanelEvent), kind, id, checked};
}
static int create_ui(const char *title, V3MF_PanelHandle *h) {
    assert(strstr(title, "对象检查器"));
    *h = 123;
    return 0;
}
static int remove_ui(V3MF_PanelHandle h) {
    assert(h == 123);
    destroyed++;
    opened = 0;
    head = tail;
    return 0;
}
static int show_ui(V3MF_PanelHandle h, int value) {
    assert(h == 123);
    if (opened != value) post(value ? V3MF_PANEL_SHOWN : V3MF_PANEL_HIDDEN, 0, 0);
    opened = value;
    return 0;
}
static int interval_ui(V3MF_PanelHandle h, uint32_t ms) {
    assert(h == 123 && ms == 1000);
    return 0;
}
static int poll_ui(V3MF_PanelHandle h, V3MF_PanelEvent *e) {
    assert(h == 123 && e->struct_size == sizeof(*e));
    if (head == tail) return V3MF_ENOTFOUND;
    *e = events[head++ % 16];
    return 0;
}
static int set_ui(V3MF_PanelHandle h, const V3MF_PanelRow *rows, uint32_t n, uint32_t stride) {
    assert(h == 123 && n <= MAX_ROWS && stride == sizeof(*rows));
    memset(&shown, 0, sizeof(shown));
    shown.count = n;
    for (uint32_t i = 0; i < n; ++i) {
        V3MF_PanelRow *out = &shown.rows[i];
        *out = rows[i];
        assert(out->struct_size == stride && out->label && *out->label);
        for (uint32_t j = 0; out->id && j < i; ++j) assert(out->id != shown.rows[j].id);
        assert(!out->value || out->kind == V3MF_PANEL_TEXT);
        for (int j = 0; j < 2; ++j) {
            const char **str = j ? &out->value : &out->label;
            if (!*str) continue;
            assert(strlen(*str) < BYTES && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, *str, -1, NULL, 0));
            *str = strcpy(shown.strings[i][j], *str);
        }
    }
    return 0;
}
static const V3MF_Panel ui = {sizeof(ui), 1, create_ui, remove_ui, set_ui, show_ui, interval_ui, poll_ui};

static uint64_t gen(void) { return session_id; }
static uint8_t zero(void) { return 0; }
static int sp(void) { return single; }
static const V3PerfSessionV1 sessions = {sizeof(sessions), 1, gen, zero, zero, sp};

static V3MF_ObjectRef make(uint16_t type, uint32_t id) {
    assert(in_tick && single);
    return (V3MF_ObjectRef){.scope = {.type = type, .id = id}, .lifetime = lifetime};
}
static void valid(const V3MF_ObjectRef *ref) {
    assert(in_tick && single && ref->lifetime == lifetime);
}
static int get_player(V3MF_ObjectRef *out) {
    ++player_calls;
    if (!playing) return V3MF_DATA_ESTATE;
    *out = make(V3MF_SCRIPT_COUNTRY, my_id);
    return 0;
}
static int lookup(const V3MF_ScriptScope *s, V3MF_ObjectRef *out) {
    assert(!s->reserved[0] && !s->reserved[1] && !s->reserved[2] && s->id < UINT32_MAX);
    ++resolves;
    if (stale) return V3MF_ENOTFOUND;
    *out = make(s->type, (uint32_t)s->id);
    return 0;
}
static int get_next(uint16_t type, uint32_t *cursor, V3MF_ObjectRef *out) {
    ++next_calls;
    if (*cursor / 3 >= total) return V3MF_ENOTFOUND;
    *out = make(type, 0x82000000u + *cursor);
    *cursor += 3; /* holes */
    return 0;
}
static int count_states(const V3MF_ObjectRef *ref, uint32_t *out) {
    valid(ref);
    assert(ref->scope.type == V3MF_SCRIPT_COUNTRY);
    *out = 6;
    return 0;
}
static int get_state(const V3MF_ObjectRef *ref, uint32_t i, V3MF_ObjectRef *out) {
    valid(ref);
    assert(ref->scope.id == my_id && i < 6);
    *out = make(V3MF_SCRIPT_STATE, 0x01000007u + i);
    return 0;
}
static int owner_of(const V3MF_ObjectRef *ref, V3MF_ObjectRef *out) {
    valid(ref);
    assert(ref->scope.type == V3MF_SCRIPT_STATE);
    *out = make(V3MF_SCRIPT_COUNTRY, my_id + transferred);
    return 0;
}
static int read_obj(const V3MF_ObjectRef *ref, const char *expr, char *out, size_t cap) {
    valid(ref);
    ++reads;
    if (reset_during_read) { ++session_id; reset_during_read = 0; }
    for (int i = 0; i < KIND_COUNT; ++i) {
        if (kinds[i].type != ref->scope.type) continue;
        if (!strcmp(expr, kinds[i].getter)) {
            if (strlen(names[i]) >= cap) return V3MF_DATA_ESIZE;
            strcpy(out, names[i]);
            return 0;
        }
        if (i == STATE && !strcmp(expr, "State.GetInfrastructure|1")) {
            snprintf(out, cap, "86.5");
            return 0;
        }
    }
    assert(0);
    return -1;
}
static int no_trigger(const V3MF_ObjectRef *obj, const char *expr, int *out, char *error, size_t n) {
    (void)obj; (void)expr; (void)out; (void)error; (void)n;
    abort();
}
static int no_effect(const V3MF_ObjectRef *obj, const char *expr, char *error, size_t n) {
    return no_trigger(obj, expr, NULL, error, n);
}
static const V3MF_Objects objects = {
    sizeof(objects), 1, get_player, lookup, get_next, count_states, get_state, owner_of,
    read_obj, no_trigger, no_effect
};

static int metric(const char *expr, char *out, size_t cap) {
    assert(in_tick && single);
    if (!strcmp(expr, "GetPlayer.GetGDP|0")) snprintf(out, cap, "%s", gdp);
    else {
        assert(!strcmp(expr, "GetMetaPlayer.GetPlayedOrObservedCountry.GetTotalPopulation"));
        snprintf(out, cap, "14.2M");
    }
    return 0;
}
static int no_list(uint32_t id, uint32_t *count) { (void)id; (void)count; abort(); }
static int no_item(uint32_t id, uint32_t i, const char *expr, char *out, size_t cap) {
    (void)id; (void)i; (void)expr; (void)out; (void)cap; abort();
}
static int no_open(uint32_t id, uint32_t i) { (void)id; (void)i; abort(); }
static const V3MF_Data metrics = {sizeof(metrics), 1, metric, no_list, no_item, no_open};

static const void *service(const char *key) {
    if (!strcmp(key, V3PERF_SESSION_SERVICE)) return no_session ? NULL : &sessions;
    if (!strcmp(key, V3MF_OBJECTS_SERVICE)) return no_objects ? NULL : &objects;
    if (!strcmp(key, V3MF_DATA_SERVICE)) return &metrics;
    abort();
}
static const DiagnosticLink *registered;
static int linked, returns;
static int back_to_errors(uint32_t type, uint32_t id) {
    assert(!type && !id && in_tick);
    ++returns;
    return 0;
}
static const DiagnosticLink other_tool = {sizeof(DiagnosticLink),1,back_to_errors};
static int register_link(const char *name, const void *table) {
    assert(!strcmp(name,INSPECTOR_LINK));
    registered = table;
    return 0;
}
static const void *from(const char *provider, const char *key) {
    if (!strcmp(provider,"v3mf-script-errors") && !strcmp(key,ERRORS_LINK))
        return linked ? &other_tool : NULL;
    assert(!strcmp(provider, "v3mf-overlay") && !strcmp(key, V3MF_PANEL_SERVICE));
    return missing_panel ? NULL : &ui;
}
static int on_tick(v3mf_frame_fn fn, void *user) { assert(!user); tick = fn; return 0; }
static int on_event(const char *name, v3mf_event_fn fn, void *user) {
    assert(name && !user);
    notify = fn;
    return 0;
}
static int reg(const char *name, const char *help, v3mf_command_fn fn, void *user) {
    assert(!strcmp(name, "v3inspect") && help && !user);
    command = fn;
    return reg_fail ? V3MF_EEXIST : 0;
}
static int console(const char *fmt, ...) { assert(fmt); ++prints; return 0; }
static void log_msg(int level, const char *tag, const char *fmt, ...) {
    (void)level; (void)tag; (void)fmt;
}
static const V3MF_API api = {
    .register_service = register_link,
    .api_version = 2, .struct_size = sizeof(api), .get_service = service, .get_service_from = from,
    .on_frame = on_tick, .on_event = on_event, .register_command = reg, .print = console, .log = log_msg
};

static void pump(void) {
    ++lifetime;
    in_tick = 1;
    tick(NULL);
    in_tick = 0;
}
static void refresh(void) { post(V3MF_PANEL_REFRESH, 0, 0); pump(); }
static void click(unsigned id) {
    for (uint32_t i = 0; i < shown.count; ++i) {
        const V3MF_PanelRow *r = &shown.rows[i];
        if (!r->id || r->id != action_base + id) continue;
        post(r->kind == V3MF_PANEL_CHECKBOX ? V3MF_PANEL_CHANGED : V3MF_PANEL_CLICKED, r->id, !r->checked);
        pump();
        return;
    }
    assert(!"missing action");
}
static int contains(const char *s) {
    for (uint32_t i = 0; i < shown.count; ++i)
        if (strstr(shown.rows[i].label, s) || (shown.rows[i].value && strstr(shown.rows[i].value, s))) return 1;
    return 0;
}

static void test_overview(void) {
    missing_panel = 1;
    assert(v3mf_plugin_load(&api) == V3MF_ENOTFOUND && !opened);
    missing_panel = 0;
    reg_fail = 1;
    assert(v3mf_plugin_load(&api) == V3MF_EEXIST && destroyed == 1 && !opened);
    reg_fail = 0;
    assert(!v3mf_plugin_load(&api) && opened && tick && command && notify);
    no_session = 1;
    pump();
    assert(contains("等待战局服务") && !player_calls);
    no_session = 0;
    no_objects = 1;
    refresh();
    assert(contains("[data]") && !player_calls);
    no_objects = 0;
    playing = 0;
    refresh();
    assert(contains("等待单机") && !reads);
    playing = 1;
    refresh();
    assert(contains("普鲁士") && contains("0x02000001") && contains("14.2M") && contains(gdp));
    unsigned n = reads;
    pump();
    refresh();
    assert(reads == n);
    gdp = "£ 42.9M"; /* pre-watch changes are not deltas */
    click(TRACK);
    assert(contains("等待字段变化") && !contains("→"));
    gdp = "£ 43.1M";
    refresh();
    assert(contains("£ 42.9M → £ 43.1M"));
    refresh();
    assert(contains("£ 42.9M → £ 43.1M"));
    click(TRACK);
    assert(!contains("→"));
    click(OWNED);
    assert(browser.items == 4 && browser.owned && browser.more);
    click(PICK_BASE);
    assert(contains("勃兰登堡") && contains("86.5") && contains("普鲁士"));
    char buf[4096];
    assert(!format_copy(&browser.last, buf, 6));
    assert(format_copy(&browser.last, buf, sizeof(buf)) &&
           strstr(buf, "v3inspect state 0x01000007\r\nscope=76 id=16777223") && strstr(buf, "所属国家\t普鲁士"));
    clipboard_busy = 1;
    click(COPY);
    assert(!clipboard && contains("复制失败"));
    clipboard_busy = 0;
    active = NULL;
    assert(!copy_unicode("no window"));
    foreground = (HWND)(uintptr_t)1;
    assert(!copy_unicode("foreign window") && clipboard_opens == 1);
    foreground = HWND_MESSAGE;
    click(COPY);
    active = HWND_MESSAGE;
    foreground = NULL;
    assert(clipboard && contains("已复制快照"));
    const wchar_t *wide = (const wchar_t *)GlobalLock(clipboard);
    assert(wide && wcsstr(wide, L"勃兰登堡") && wcsstr(wide, L"v3inspect state 0x01000007"));
    GlobalUnlock(clipboard);
    clipboard = GlobalFree(clipboard);
    transferred = 1;
    click(COPY);
    assert(contains("归属") && !contains("勃兰登堡") && !browser.last.count && clipboard_opens == 2);
    transferred = 0;
    click(HOME);
}

static void test_pages(void) {
    click(BROWSE);
    for (int i = 0; i < KIND_COUNT; ++i) {
        next_calls = 0;
        click(TYPE_BASE + i);
        assert(browser.items == 4 && next_calls == 5 && contains(names[i]));
        refresh();
        assert(next_calls == 5);
        unsigned old = action_base + PICK_BASE;
        click(NEXT);
        assert(browser.cursor == 12 && contains("0x8200000C") && browser.more);
        post(V3MF_PANEL_CLICKED, old, 0);
        pump();
        assert(browser.screen == LIST);
        click(NEXT);
        assert(browser.items == 1 && !browser.more && contains("0x82000018"));
        click(PREV);
        click(PICK_BASE + 1);
        assert(contains(names[i]) && contains("0x8200000F") && contains(kinds[i].getter));
        click(BACK);
        assert(browser.page == 1);
        click(BROWSE);
    }
    total = 200;
    click(TYPE_BASE + KIND_COUNT - 1);
    for (int i = 0; i < 35; ++i) click(NEXT);
    assert(browser.depth == HISTORY);
    click(FIRST);
    assert(!browser.cursor && !browser.page && !browser.depth);
    char long_name[480] = "";
    for (int i = 0; i < 150; ++i) strcat(long_name, "汉");
    const char *saved = names[KIND_COUNT - 1];
    names[KIND_COUNT - 1] = long_name;
    click(RELOAD);
    assert(contains("...") && contains("汉汉"));
    names[KIND_COUNT - 1] = saved;
    total = 0;
    click(RELOAD);
    assert(contains("暂无对象") && !browser.items);
    total = 9;
    click(BROWSE);
    click(HOME);
}

static void test_commands_and_sessions(void) {
    const char *bad[] = {"state", "bad 1", "pop -2", "state +3", "pop 4294967295",
                         "state 0x", "country 0xFFFFFFFF", "state 1x", "state 3 extra", "pop 999999999999999999999"};
    for (size_t i = 0; i < sizeof(bad)/sizeof(*bad); ++i) command(bad[i], NULL);
    assert(prints == (int)(sizeof(bad)/sizeof(*bad)) && !request.pending);
    command("country 0", NULL);
    pump();
    assert(contains("0x00000000") && !contains("总人口"));
    command("state 1", NULL);
    command("PoP 4294967294", NULL);
    pump();
    assert(contains("0xFFFFFFFE") && contains("工程师"));
    stale = 1;
    refresh();
    assert(contains("失效") && !contains("工程师") && !browser.last.count);
    stale = 0;
    command("state 0x01000007", NULL);
    pump();
    assert(contains("勃兰登堡"));
    click(TRACK);
    unsigned before = resolves;
    post(V3MF_PANEL_CLICKED, action_base + COPY, 0);
    command("state 0x01000007", NULL);
    ++session_id; /* even if the reset event is coalesced */
    pump();
    assert(resolves == before && browser.screen == PLAYER && !browser.tracking && !contains("勃兰登堡"));

    command("state 1", NULL);
    notify(V3MF_EVENT_SESSION_RESET, NULL, NULL);
    pump();
    assert(resolves == before && browser.screen == PLAYER);
    command("state 1", NULL);
    reset_during_read = 1;
    pump();
    assert(!browser.last.count && !contains("勃兰登堡"));
    pump();
    command("state 1", NULL);
    pump();
    ++my_id;
    refresh();
    assert(contains("玩家国家") && !contains("勃兰登堡"));
    command("state 1", NULL);
    pump();
    single = 0;
    before = player_calls;
    pump();
    command("state 1", NULL);
    refresh();
    assert(player_calls == before && !request.pending && contains("联机") && !browser.last.count);
    single = 1;
    refresh();
    assert(contains("玩家国家"));
    V3MF_ServiceRemoved removed = {sizeof(removed), V3MF_OBJECTS_SERVICE};
    no_objects = 1;
    notify(V3MF_EVENT_SERVICE_REMOVED, &removed, NULL);
    pump();
    assert(contains("[data]") && !contains("普鲁士"));
    no_objects = 0;
    refresh();

    /* The real provider reports visibility before any pending actions. */
    show_ui(window, 0);
    post(V3MF_PANEL_CLICKED, action_base + COPY, 0);
    before = player_calls;
    pump();
    refresh();
    assert(player_calls == before && !shown.count && !browser.last.count);
    command("", NULL);
    pump();
    assert(opened && contains("玩家国家"));
}

int main(void) {
    Snapshot full = {0};
    for (int i = 0; i < 6; ++i) assert(field(&full, "test") == &full.fields[i]);
    assert(!field(&full, "overflow") && full.count == 6);
    test_overview();
    test_pages();
    test_commands_and_sessions();
    assert(registered && !contains("脚本错误"));
    linked = 1;
    assert(registered->open(999,42)==V3MF_EARG && registered->open(V3MF_SCRIPT_STATE,UINT32_MAX)==V3MF_EARG);
    single = 0;
    assert(registered->open(V3MF_SCRIPT_STATE,1)==V3MF_EPERM && !request.pending);
    single = 1;
    assert(!registered->open(V3MF_SCRIPT_STATE,0x01000007));
    pump();
    assert(contains("勃兰登堡") && contains("返回脚本错误"));
    click(ERRORS);
    assert(returns == 1);
    linked = 0;
    click(ERRORS);
    assert(returns == 1 && !contains("返回脚本错误"));
    assert(!registered->open(V3MF_SCRIPT_STATE,0x01000007));
    ++session_id;
    pump();
    assert(browser.screen == PLAYER);
    assert(clipboard_opens == 2 && !clipboard);
    puts("PASS inspector: 7 types, paging, tracking, full IDs, Unicode, session and stale guards");
    return 0;
}
