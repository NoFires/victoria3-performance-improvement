/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "../src/config.c"

static V3MF_API api;
static wchar_t dir[1200], path[1400];
static HMODULE current;
static int events, busy;
static const V3MF_Config *service;
static DWORD main_id;
static const wchar_t *root(void) { return dir; }
static uint32_t thread(void) { return main_id; }
static HMODULE caller(void) { return current; }
static int is_busy(void) { return busy; }
static void notify(HMODULE owner) {
    assert(owner == current && cfg.notifying);
    assert(service->set("enabled", 1) == V3MF_EBUSY);
    ++events;
}
static void logger(int level, const char *tag, const char *fmt, ...) {
    (void)level; (void)tag; (void)fmt;
}
static int slots, settings, page_rc = V3MF_EPERM, page_mounted, page_calls, perf_gui_on = 1;
static uint64_t gui_dirty_epoch;
static int mock_mounted(const char *id) { return id && page_mounted ? 1 : 0; }
static void mock_mark_gui_dirty(void) { ++gui_dirty_epoch; }
static uint64_t mock_gui_dirty_epoch(void) { return gui_dirty_epoch; }
static const V3PerfGuiV1 mock_perf_gui = {
    sizeof(V3PerfGuiV1), 1u, mock_mark_gui_dirty, mock_gui_dirty_epoch
};
static const void *mock_get_service(const char *name) {
    return perf_gui_on && name && !strcmp(name, V3PERF_GUI_SERVICE) ? &mock_perf_gui : NULL;
}
const V3MF_Content *v3mf_content_service(void) {
    static const V3MF_Content content = {sizeof(V3MF_Content), 1u, NULL, mock_mounted};
    return &content;
}
const V3MF_Gui *v3mf_gui_service(void) { static V3MF_Gui gui; return &gui; }
int v3mf_gui_internal(const char *name, v3mf_gui_action_fn a, v3mf_gui_bool_fn b, v3mf_gui_text_fn t, void *u) {
    (void)u;
    assert(!strncmp(name, "V3MFSettings", 12) && !!a+!!b+!!t == 1);
    ++slots;
    return 0;
}
int v3mf_gui_settings(void) { ++settings; return 0; }
int v3mf_gui_page(const char *id, const char *widget) {
    if (page_rc != V3MF_OK) return page_rc;
    assert(id && *id && widget && *widget);
    ++page_calls;
    return V3MF_OK;
}
static void write_ini(const char *text) {
    FILE *f = _wfopen(path, L"wb");
    assert(f && fputs(text,f) >= 0 && !fclose(f));
}
static void read_ini(char *buf, size_t n) {
    FILE *file = _wfopen(path, L"rb");
    assert(file);
    size_t len = fread(buf, 1, n-1, file);
    buf[len] = 0;
    assert(!fclose(file));
}
static void test_file(void) {
    const char *raw = "\xef\xbb\xbf; keep\r\n[config]\r\nenabled=1\r\nmenu=1\r\n"
                      "[plugins]\r\ndisabled = \"x, y,z\" ; ok\r\n[cfg.demo]\r\nfoo=1\r\nFOO = 3  # keep";
    CfgFile a = {0}, b = {0};
    assert(cfg_clone(&a, raw, strlen(raw)) && cfg_clone(&b, raw, strlen(raw)));
    write_ini(raw);
    assert(cfg_edit(&b, "cfg.demo", "foo", "9"));
    assert(cfg_edit(&b, "cfg.demo", "bar", "12"));
    assert(cfg_edit(&b, "cfg.new", "n", "-5"));
    assert(cfg_listed(&b, "Y", 1) == 1);
    assert(!cfg_listed(&b, "y", 0) && cfg_listed(&b, "z", 0) == 1);
    assert(strstr(b.text, "FOO = 9  # keep\r\nbar=12\r\n[cfg.new]\r\nn=-5"));
    assert(strstr(b.text, "disabled = \"x,z\" ; ok"));
    int rc = cfg_store(dir, &a, &b);
    if (rc) fprintf(stderr,"cfg_store=%d error=%lu\n",rc,GetLastError());
    assert(!rc);
    char buf[2048];
    read_ini(buf, sizeof(buf));
    assert(!strcmp(buf, b.text));
    assert(cfg_store(dir, &a, &b) == V3MF_CONFIG_ECONFLICT);
    free(a.text); free(b.text);
}
int v3mf_localize_key(const char *key, char *out, size_t n) {
    snprintf(out,n,"test_%s",key);
    return 0;
}
static const char *names[] = {"OPT_A","OPT_B","OPT_C"};
static void begin(const char *ini, int third_party) {
    free(cfg.file.text);
    memset(&cfg,0,sizeof(cfg));
    slots=settings=0;
    page_rc = V3MF_EPERM;
    page_mounted = 0;
    page_calls = 0;
    perf_gui_on = 1;
    v3mf_config_start(&api, caller, notify, is_busy, ini, ini ? strlen(ini) : 0, third_party);
}
static void setup(const char *ini) {
    begin(ini, 1);
    if (!cfg.api) return;
    assert(slots == 100);
    v3mf_config_track(current, "demo", "1", "author", "description", NULL, 0, "", NULL);
    v3mf_config_track((HMODULE)2, "second", "1", "", "", NULL, 0, "", NULL);
    v3mf_config_track(NULL, "disabled.mod", "1", "", "", NULL, 0, "disabled", NULL);
    service=v3mf_config_service();
    assert(service && service->struct_size == sizeof(*service));
}
static void define_options(void) {
    V3MF_Option a = {.struct_size=sizeof(a),.kind=V3MF_CONFIG_BOOL,.key="enabled",.label="OPT_ON",.initial=1};
    V3MF_Option b = {.struct_size=sizeof(b),.kind=V3MF_CONFIG_NUMBER,.key="amount",.label="OPT_AMT",
                      .initial=100,.minimum=-100,.maximum=200,.step=5,.decimals=2};
    V3MF_Option c = {.struct_size=sizeof(c),.kind=V3MF_CONFIG_CHOICE,.key="selection",.label="OPT_PICK",
                      .count=3,.choices=names};
    V3MF_Option d = {.struct_size=sizeof(d),.kind=V3MF_CONFIG_BOOL,.key="restart",.label="NEXT",
                      .flags=V3MF_CONFIG_RESTART};
    assert(!service->define(&a) && !service->define(&b) && !service->define(&c) && !service->define(&d));
    a.key="ENABLED";
    assert(service->define(&a)==V3MF_EEXIST);
    a.key="key\nid";
    assert(service->define(&a)==V3MF_EARG);
    a.key="alt"; a.label="unsafe'()";
    assert(service->define(&a)==V3MF_EARG);
    b.key="alt"; b.step=0;
    assert(service->define(&b)==V3MF_EARG);
    b.step=3; b.initial=0;
    assert(service->define(&b)==V3MF_EARG);
    c.key="alt"; c.count=9;
    assert(service->define(&c)==V3MF_EARG);
}
static DWORD WINAPI worker(void *ignored) {
    int32_t value;
    (void)ignored;
    assert(!v3mf_config_service());
    assert(service->get("enabled",&value)==V3MF_EPERM);
    assert(service->set("enabled", 1)==V3MF_EPERM);
    return 0;
}
static int32_t value(const char *key) {
    int32_t v;
    assert(!service->get(key,&v));
    return v;
}
static void click(int id,int i) { cfg_action((void *)(uintptr_t)(8*id+i)); }
static int check_ui(int id,int i) { return cfg_check((void *)(uintptr_t)(8*id+i)); }
static void test_visibility(void) {
    begin(NULL, 0);
    assert(!cfg.api && !slots);
    begin("[config]\nenabled=1\nmenu=1\n[plugins]\ndisabled=old\n", 0);
    v3mf_config_publish();
    assert(!slots && !settings); /* Stale flags after uninstall. */
    const char *off[] = {"[config]\nmenu=0", "[gui]\nenabled=0", "[content]\nenabled=0"};
    for (size_t i = 0; i < sizeof(off)/sizeof(*off); ++i) {
        begin(off[i], 1);
        v3mf_config_track(current, "demo", "1", "", "", NULL, 0, "", NULL);
        v3mf_config_publish();
        assert(v3mf_config_service() && !slots && !settings);
    }
    begin(NULL, 1);
    v3mf_config_track(NULL, "failed", "1", "", "", NULL, 0, "dependency_failed", "upstream");
    v3mf_config_publish();
    assert(slots == 100 && settings == 1 && !v3mf_config_service());
    assert(GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES);
    click(UI_Open,0);
    char buf[512];
    cfg_text(buf, sizeof(buf), (void *)(uintptr_t)(UI_Info*8));
    cfg_text(buf, sizeof(buf), (void *)(uintptr_t)(UI_Load*8));
    v3mf_config_frame();
    cfg_text(buf, sizeof(buf), (void *)(uintptr_t)(UI_Info*8));
    assert(!strcmp(buf, "test_V3MF_CFG_BLOCKED_BY upstream"));
    cfg_text(buf, sizeof(buf), (void *)(uintptr_t)(UI_Load*8));
    assert(!strcmp(buf, "test_V3MF_CFG_BLOCKED"));
    click(UI_Toggle,0); click(UI_Apply,0); v3mf_config_frame();
    read_ini(buf,sizeof(buf));
    assert(strstr(buf, "failed=0"));
    assert(DeleteFileW(path));
    begin(NULL, 1);
    v3mf_config_track(NULL, "skipped", "1", "", "", NULL, 0, "untrusted", NULL);
    v3mf_config_publish();
    write_ini("; external\n");
    click(UI_Open,0); click(UI_Toggle,0); click(UI_Apply,0); v3mf_config_frame();
    assert(!strcmp(cfg.ui.status, "V3MF_CFG_CONFLICT"));
    read_ini(buf,sizeof(buf));
    assert(!strcmp(buf, "; external\n"));
    const char *disabled = "[plugins]\ndisabled=demo\n";
    write_ini(disabled);
    begin(disabled, 1);
    v3mf_config_track(NULL, "demo", "1", "", "", NULL, 0, "disabled", NULL);
    v3mf_config_publish();
    assert(settings == 1 && !cfg.plugins[0].draft);
    click(UI_Open,0); click(UI_Toggle,0); click(UI_Apply,0); v3mf_config_frame();
    assert(cfg_enabled_default(&cfg.file, "demo", 1));
    write_ini("");
    begin("", 1);
    v3mf_config_track(current, "demo", "1", "", "", NULL, 0, "", NULL);
    service = v3mf_config_service();
    assert(service);
    define_options();
    v3mf_config_status("DEMO", "init", NULL);
    v3mf_config_publish();
    assert(!v3mf_config_service() && !cfg_row(cfg.plugins, 0));
    assert(!strcmp(cfg.plugins[0].failure, "V3MF_CFG_INIT"));
    click(UI_Open,0); click(UI_Toggle,0); click(UI_Apply,0); v3mf_config_frame();
    read_ini(buf,sizeof(buf));
    assert(strstr(buf, "demo=0") && !events);
}
static void test_config(void) {
    const char *ini="\xef\xbb\xbf; test\n[config]\nenabled=1\nmenu=1\n"
                    "[plugins]\ndisabled=abc,disabled.mod\n[cfg.demo]\namount=bad\n";
    setup("[config]\nenabled=0\n");
    assert(!v3mf_config_service());
    write_ini(ini);
    setup(ini);
    define_options();
    assert(value("AMOUNT")==100 && value("enabled")==1 && value("selection")==0);
    assert(service->set("enabled",0)==V3MF_EBUSY);
    HMODULE me=current;
    current=(HMODULE)2;
    int32_t v=0;
    assert(service->get("enabled",&v)==V3MF_ENOTFOUND);
    current=NULL;
    assert(!v3mf_config_service() && service->get("enabled",&v)==V3MF_EPERM);
    current=me;
    v3mf_config_publish();
    assert(service->define(NULL)==V3MF_EBUSY);
    HANDLE t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    assert(t && WaitForSingleObject(t, 5000)==WAIT_OBJECT_0);
    CloseHandle(t);
    busy=1;
    assert(service->set("enabled",0)==V3MF_EBUSY);
    busy=0;
    assert(service->set("amount",103)==V3MF_EARG && service->set("amount",205)==V3MF_EARG);
    assert(service->set("selection",3)==V3MF_EARG);
    click(UI_Open,0);
    click(UI_Edit,0); click(UI_Plus,1); click(UI_Edit,2); click(UI_Select,1); click(UI_Plus,3);
    assert(value("enabled")==1 && value("amount")==100 && value("selection")==0);
    assert(service->set("amount",110)==V3MF_EBUSY);
    click(UI_Cancel,0);
    assert(!cfg_changes() && !events);
    click(UI_Open,0);
    click(UI_Edit,0); click(UI_Plus,1); click(UI_Edit,2); click(UI_Select,1); click(UI_Plus,3);
    click(UI_Pick,2); click(UI_Toggle,0);
    click(UI_Pick,1); click(UI_Toggle,0);
    click(UI_Apply,0);
    assert(!events);
    v3mf_config_frame();
    assert(events==1 && value("enabled")==0 && value("amount")==105 && value("selection")==1);
    assert(!service->get_saved("restart",&v) && v==1 && value("restart")==0);
    assert(cfg_enabled_default(&cfg.file,"disabled.mod",1) && !cfg_enabled_default(&cfg.file,"abc",1) && !cfg_enabled_default(&cfg.file,"second",1));
    char buf[2048];
    read_ini(buf,sizeof(buf));
    assert(!strcmp(buf,cfg.file.text));
    setup(buf);
    define_options();
    v3mf_config_publish();
    assert(value("restart")==1 && value("enabled")==0 && value("selection")==1);
    assert(!service->reset("amount") && value("amount")==100);
    v3mf_config_frame();
    assert(events==2);
    click(UI_Open,0); click(UI_Defaults,0); click(UI_Apply,0);
    v3mf_config_frame();
    assert(value("selection")==0 && value("enabled")==1 && events==3);
    click(UI_Cancel,0);
    write_ini(";external edit\n");
    assert(service->set("amount",110)==V3MF_CONFIG_ECONFLICT && value("amount")==100 && !cfg.notifications);
    read_ini(buf,sizeof(buf));
    assert(!strcmp(buf,";external edit\n"));
    v3mf_config_disable(me);
    assert(!v3mf_config_service() && service->set("amount",110)==V3MF_EPERM);
    free(cfg.file.text);
    cfg.file.text = NULL;
}
static void test_new_failure_reasons(void) {
    static const struct { const char *reason, *expected; } cases[] = {
        {"bundle_mismatch", "V3MF_CFG_BUNDLE"},
        {"framework_disabled", "V3MF_CFG_FW_OFF"},
        {"invalid_capabilities", "V3MF_CFG_BAD_CAPS"},
        {"unknown_build", "V3MF_CFG_NO_BUILD"}
    };
    begin("", 1);
    for (size_t i = 0; i < sizeof(cases)/sizeof(*cases); ++i) {
        char name[32];
        snprintf(name, sizeof(name), "fail.%u", (unsigned)i);
        v3mf_config_track(NULL, name, "1", "", "", NULL, 0, cases[i].reason, NULL);
    }
    v3mf_config_publish();
    click(UI_Open, 0);
    for (size_t i = 0; i < sizeof(cases)/sizeof(*cases); ++i) {
        click(UI_Pick, (int)i);
        assert(!strcmp(cfg.plugins[i].failure, cases[i].expected));
        char buf[256], want[256];
        cfg_text(buf, sizeof(buf), (void *)(uintptr_t)(UI_Load*8));
        uint64_t dirty_before = gui_dirty_epoch;
        v3mf_config_frame();
        assert(gui_dirty_epoch == dirty_before + 1);
        cfg_text(buf, sizeof(buf), (void *)(uintptr_t)(UI_Load*8));
        snprintf(want, sizeof(want), "test_%s", cases[i].expected);
        assert(!strcmp(buf, want));
    }
    uint64_t dirty_idle = gui_dirty_epoch;
    v3mf_config_frame();
    assert(gui_dirty_epoch == dirty_idle);
    click(UI_Cancel, 0);
}
static void test_default_disabled_toggle(void) {
    char buf[2048];
    write_ini("");
    begin("", 1);
    v3mf_config_track(NULL, "v3_diagnostics", "1", "V3Performance", "Diagnostics", NULL, 0, "disabled", NULL);
    v3mf_config_set_default("V3_DIAGNOSTICS", 0);
    v3mf_config_set_default("nonexistent.plugin", 0);
    v3mf_config_publish();
    v3mf_config_set_default("v3_diagnostics", 1);
    assert(!cfg.plugins[0].default_enabled && !cfg.plugins[0].initial &&
           !cfg.plugins[0].saved && !cfg.plugins[0].draft);
    click(UI_Open, 0);
    cfg_text(buf, sizeof(buf), (void *)(uintptr_t)(UI_Enabled*8));
    v3mf_config_frame();
    cfg_text(buf, sizeof(buf), (void *)(uintptr_t)(UI_Enabled*8));
    assert(!strcmp(buf, "test_V3MF_CFG_OFF"));
    click(UI_Toggle, 0);
    assert(cfg.plugins[0].draft == 1 && cfg_changes() == 2);
    click(UI_Apply, 0);
    uint64_t dirty_before = gui_dirty_epoch;
    v3mf_config_frame();
    assert(gui_dirty_epoch == dirty_before + 1);
    assert(!strcmp(cfg.ui.status, "V3MF_CFG_RESTARTING"));
    assert(cfg.plugins[0].saved == 1 && cfg_enabled_default(&cfg.file, "v3_diagnostics", 0) == 1);
    read_ini(buf, sizeof(buf));
    assert(strstr(buf, "v3_diagnostics=1"));

    begin(buf, 1);
    v3mf_config_track(current, "v3_diagnostics", "1", "V3Performance", "Diagnostics", NULL, 0, "", NULL);
    v3mf_config_set_default("v3_diagnostics", 0);
    v3mf_config_publish();
    assert(!cfg.plugins[0].default_enabled && cfg.plugins[0].initial == 1 &&
           cfg.plugins[0].saved == 1 && cfg.plugins[0].draft == 1);
    click(UI_Open, 0);
    click(UI_Toggle, 0);
    assert(cfg.plugins[0].draft == 0);
    click(UI_Apply, 0);
    perf_gui_on = 0;
    v3mf_config_frame();
    perf_gui_on = 1;
    assert(cfg.plugins[0].saved == 0 && !cfg_enabled_default(&cfg.file, "v3_diagnostics", 0));
    read_ini(buf, sizeof(buf));
    assert(strstr(buf, "v3_diagnostics=0"));
    click(UI_Cancel, 0);
}
static void test_custom_page_and_empty_mutex(void) {
    write_ini("");
    begin("", 1);
    v3mf_config_track(current, "custom.only", "1", "", "", NULL, 0, "", NULL);
    v3mf_config_track((HMODULE)2, "plain.other", "1", "", "", NULL, 0, "", NULL);
    service = v3mf_config_service();
    assert(service);
    assert(service->request_page("custom.pack", "CustomWidget") == V3MF_EPERM);
    page_rc = V3MF_OK;
    assert(service->request_page("custom.pack", "CustomWidget") == V3MF_OK && page_calls == 1);
    assert(service->request_page("custom.pack", "CustomWidget") == V3MF_EEXIST && page_calls == 1);
    v3mf_config_publish();

    assert(!service->page_active());
    click(UI_Open, 0);
    assert(!check_ui(UI_More, 0) && !check_ui(UI_Extra, 0) && check_ui(UI_Empty, 0));
    click(UI_Custom, 0);
    assert(!cfg.ui.custom && !service->page_active() && check_ui(UI_Empty, 0));

    page_mounted = 1;
    assert(check_ui(UI_More, 0) && !check_ui(UI_Extra, 0) && check_ui(UI_Empty, 0) && !service->page_active());
    click(UI_Custom, 0);
    assert(cfg.ui.custom && check_ui(UI_Extra, 0) && !check_ui(UI_Empty, 0) && service->page_active());

    click(UI_Pick, 1);
    assert(!cfg.ui.custom && !check_ui(UI_More, 0) && check_ui(UI_Empty, 0) && !service->page_active());

    click(UI_Pick, 0);
    click(UI_Custom, 0);
    assert(service->page_active() && !check_ui(UI_Empty, 0));
    click(UI_Custom, 0);
    assert(!service->page_active() && check_ui(UI_Empty, 0));
    click(UI_Custom, 0);
    assert(service->page_active());

    v3mf_config_disable(current);
    assert(!check_ui(UI_Extra, 0) && check_ui(UI_Empty, 0) && !service->page_active());
    click(UI_Cancel, 0);
    free(cfg.file.text);
    cfg.file.text = NULL;
}
int main(void) {
    main_id = GetCurrentThreadId();
    current = GetModuleHandleW(NULL);
    api.struct_size = sizeof(api);
    api.main_thread_id = thread;
    api.framework_dir_w = root;
    api.log = logger;
    api.get_service = mock_get_service;
    wchar_t tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH,tmp);
    assert(n && n < MAX_PATH);
    swprintf(dir,1200,L"%lsv3mf-config-%lu-%llu\\",tmp,GetCurrentProcessId(),(unsigned long long)GetTickCount64());
    assert(CreateDirectoryW(dir,NULL));
    swprintf(path,1400,L"%lsframework.ini",dir);
    test_visibility();
    test_file();
    test_config();
    test_new_failure_reasons();
    test_default_disabled_toggle();
    test_custom_page_and_empty_mutex();
    assert(DeleteFileW(path) && RemoveDirectoryW(dir));
    puts("[config] PASS: owner, validation, staged changes, atomic file, persistence, faults, defaults, custom page");
    return 0;
}
