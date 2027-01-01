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
static int slots;
const V3MF_Content *v3mf_content_service(void) { static V3MF_Content content; return &content; }
const V3MF_Gui *v3mf_gui_service(void) { static V3MF_Gui gui; return &gui; }
int v3mf_gui_internal(const char *name, v3mf_gui_action_fn a, v3mf_gui_bool_fn b, v3mf_gui_text_fn t, void *u) {
    (void)u;
    assert(!strncmp(name, "V3MFSettings", 12) && !!a+!!b+!!t == 1);
    ++slots;
    return 0;
}
int v3mf_gui_settings(void) { return 0; }
int v3mf_gui_page(const char *id, const char *widget) { (void)id; (void)widget; return V3MF_EPERM; }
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
static void setup(const char *ini) {
    free(cfg.file.text);
    memset(&cfg,0,sizeof(cfg));
    slots=0;
    v3mf_config_start(&api, caller, notify, is_busy, ini, strlen(ini));
    if (!cfg.api) return;
    assert(slots == 100);
    v3mf_config_track(current, "demo", "1", "author", "description", NULL, 0, "");
    v3mf_config_track((HMODULE)2, "second", "1", "", "", NULL, 0, "");
    v3mf_config_track(NULL, "disabled.mod", "1", "", "", NULL, 0, "disabled");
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
    assert(cfg_enabled(&cfg.file,"disabled.mod") && !cfg_enabled(&cfg.file,"abc") && !cfg_enabled(&cfg.file,"second"));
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
}
int main(void) {
    main_id = GetCurrentThreadId();
    current = GetModuleHandleW(NULL);
    api.main_thread_id = thread;
    api.framework_dir_w = root;
    api.log = logger;
    wchar_t tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH,tmp);
    assert(n && n < MAX_PATH);
    swprintf(dir,1200,L"%lsv3mf-config-%lu-%llu\\",tmp,GetCurrentProcessId(),(unsigned long long)GetTickCount64());
    assert(CreateDirectoryW(dir,NULL));
    swprintf(path,1400,L"%lsframework.ini",dir);
    test_file();
    test_config();
    assert(DeleteFileW(path) && RemoveDirectoryW(dir));
    puts("[config] PASS: owner, validation, staged changes, atomic file, persistence, faults");
    return 0;
}
