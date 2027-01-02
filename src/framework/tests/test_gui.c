/* SPDX-License-Identifier: MIT
 * The real game, if available, is mapped only as data. Use synthetic
 * registration functions to exercise the callback ABIs and rollback. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "../src/pe_inspect.c"
#include "../src/startup.c"
#include "../src/gui.c"
#include "v3mf_testkit.h"

static V3MF_API api;
static uint8_t *image;
static DWORD main_id;
static HMODULE owner, current;
static int grants, faults, calls, binds;
static GuiExec invoke, check, crash, label;
static const V3MF_Gui *g;
static uintptr_t base(void) { return (uintptr_t)image; }
static size_t bytes(void) { return 0x612f000; }
static const char *version(void) { return "release/1.15.3"; }
static const char *build(void) { return "6b0d428d-612f000"; }
static uint32_t main_thread(void) { return main_id; }
static int mode(void) { return V3MF_MODE_STANDALONE_PROXY; }
static void logger(int level, const char *tag, const char *fmt, ...) {
    (void)level; (void)tag; (void)fmt;
}
static HMODULE caller(void) { return grants ? owner : NULL; }
static HMODULE swap(HMODULE m) { HMODULE prev = current; current = m; return prev; }
static void fault(HMODULE mod, uint32_t code, const char *stage) {
    assert(mod == owner && !current && code == 0xe0424242 && !strcmp(stage, "gui_action"));
    ++faults;
    v3mf_gui_disable(mod);
}
static void click(void *u) {
    assert(u == &calls && current == owner && GetCurrentThreadId() == main_id);
    ++calls;
    assert(invoke(NULL, NULL, NULL)); /* no recursion */
}
static int read_flag(void *u) {
    assert(u == &calls && current == owner && GetCurrentThreadId() == main_id);
    return calls;
}
static int invalid;
static void read_text(char *buf, size_t n, void *u) {
    assert(u == &calls && current == owner && v3mf_gui_busy() && n == V3MF_GUI_TEXT_CAP);
    GuiTextView sub;
    assert(label(NULL, &sub, NULL) && !sub.length);
    if (invalid == 2) memset(buf, 'x', n);
    else strcpy(buf, invalid ? "\xff" : "GDP \xc2\xa3");
}
static void text_assign(void *out, const GuiTextView *text) {
    assert(text->s && !text->flags && strlen(text->s) == (size_t)text->length);
    *(GuiTextView *)out = *text;
}
static void broken(void *u) { (void)u; RaiseException(0xe0424242, 0, 0, NULL); }
static void *init_array(void *data) {
    ((uintptr_t *)data)[2] = 42;
    return data;
}
static void assign(void *dst, const uint8_t *v) { *(uint8_t *)dst = *v; }
static uint8_t mock_reg(const GuiString *n, GuiExec query, GuiExec action,
                        void *x, void *y, int z, GuiDesc *d) {
    assert(!x && !y && !z && !d->description.length && d->description.capacity == 15);
    assert(d->args[2] == 42 && !d->args[0] && !d->args[1]);
    const char *s = n->capacity == 15 ? n->data.text : n->data.ptr;
    assert(strlen(s) == n->length && n->capacity >= n->length);
    ++binds;
    if (!strcmp(s, "V3MFGo")) invoke = action;
    else if (!strcmp(s, "V3MFTestLongStateName")) check = query;
    else if (!strcmp(s, "V3MFLabel")) label = query;
    else if (!strcmp(s, "V3MFException")) crash = action;
    else { assert(!strcmp(s, "V3MFRejected")); return 0; }
    return 1;
}
static void start(void) {
    memset(&gui, 0, sizeof(gui));
    v3mf_gui_start(&api, caller, swap, fault);
    gui.array_init = init_array;
    gui.action = gui.query = gui.text = mock_reg;
    gui.set_text = text_assign;
    gui.set_bool = assign;
    g = v3mf_gui_service();
}
static DWORD WINAPI worker(void *unused) {
    (void)unused;
    assert(g->register_action("V3MFWorker", click, &calls) == V3MF_EPERM);
    GuiTextView v;
    assert(label(NULL, &v, NULL) && !v.length);
    uint8_t out = 2;
    assert(invoke(NULL, NULL, NULL) && check(NULL, &out, NULL) && !out);
    return 0;
}

static V3MF_Gui published;
static const void *get_service(const char *name) {
    return !strcmp(name, V3MF_GUI_SERVICE) ? &published : NULL;
}
static void test_compatibility(void) {
    V3MF_API older = {0};
    older.struct_size = sizeof(older);
    older.get_service = get_service;
    const V3MF_API *host = &older;
    published = *g;
    published.struct_size = offsetof(V3MF_Gui, register_text);
    assert(v3mf_gui_get(host) == &published && !v3mf_gui_panels_get(host));
    --published.struct_size;
    assert(!v3mf_gui_get(host));
    published = *g;
    assert(v3mf_gui_panels_get(host) == &published);
    published.panel_mounted = NULL;
    assert(v3mf_gui_get(host) && !v3mf_gui_panels_get(host));
}

static void test_bindings(void) {
    assert(!v3mf_gui_service());
    image[GUI_ARRAY] ^= 1;
    start();
    assert(!g);
    image[GUI_ARRAY] ^= 1;
    image[GUI_READY] = 1;
    start();
    assert(!g);
    image[GUI_READY] = 0;
    start();
    assert(g && g->version == 1 && g->struct_size == sizeof(*g));
    test_compatibility();
    assert(g->register_action("V3MFGo", click, NULL) == V3MF_EPERM);
    grants = 1;
    assert(g->register_action("OpenWikiUrl", click, NULL) == V3MF_EARG);
    assert(g->register_action("V3MF", click, NULL) == V3MF_EARG);
    assert(g->register_action("V3MFSettingsOpen", click, NULL) == V3MF_EARG);
    assert(g->request_menu_pack("pack", "V3MFSettings") == V3MF_EARG);
    assert(g->request_panels("pack", "V3MFSettings", NULL) == V3MF_EARG);
    assert(g->request_panels("pack", NULL, "V3MFsettingsDialog") == V3MF_EARG);
    assert(g->register_bool("V3MF())", read_flag, NULL) == V3MF_EARG);
    assert(g->register_bool("V3MFNil", NULL, NULL) == V3MF_EARG);
    assert(g->register_action("V3MFNotLocal", (v3mf_gui_action_fn)(void *)GetTickCount, NULL) == V3MF_EPERM);
    assert(g->request_menu_pack("demo", "V3MFInvalid{}") == V3MF_EARG);
    assert(g->request_menu_pack("demo", "V3MFPanel") == V3MF_EPERM);
    assert(g->request_panels("demo", NULL, NULL) == V3MF_EARG);
    assert(g->request_panels("demo", "../x", NULL) == V3MF_EARG);
    assert(g->request_panels("demo", "V3MFCard", NULL) == V3MF_EPERM);
    assert(!g->register_action("V3MFSkip", click, NULL));
    v3mf_gui_disable(owner);
    assert(!g->register_action("V3MFGo", click, &calls));
    assert(g->register_bool("V3MFgo", read_flag, NULL) == V3MF_EEXIST);
    assert(!g->register_bool("V3MFTestLongStateName", read_flag, &calls));
    assert(!g->register_text("V3MFLabel", read_text, &calls));
    assert(g->register_bool("V3MFLabel", read_flag, NULL) == V3MF_EEXIST);
    assert(!g->register_action("V3MFException", broken, NULL));
    assert(!g->register_bool("V3MFRejected", read_flag, NULL));
    assert(!g->is_registered("V3MFGo"));
    v3mf_gui_publish();
    v3mf_gui_publish();
    assert(binds == 5 && invoke && check && crash && g->is_registered("V3MFGo"));
    assert(!g->is_registered("V3MFSkip") && !g->is_registered("V3MFRejected"));
    assert(g->register_action("V3MFLate", click, NULL) == V3MF_EBUSY);
    uint8_t out = 2;
    assert(check(NULL, &out, NULL) && !out && !check(NULL, NULL, NULL));
    assert(invoke(NULL, NULL, NULL) && calls == 1 && !current);
    assert(check(NULL, &out, NULL) && out == 1 && !current);
    GuiTextView v;
    assert(!label(NULL, NULL, NULL) && label(NULL, &v, NULL) && v.length == 6 && !current);
    for (invalid = 1; invalid < 3; ++invalid) assert(label(NULL, &v, NULL) && !v.length);
    invalid = 0;
    HANDLE t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    assert(t && WaitForSingleObject(t, 5000) == WAIT_OBJECT_0);
    CloseHandle(t);
    assert(calls == 1 && crash(NULL, NULL, NULL) && faults == 1);
    assert(label(NULL, &v, NULL) && !v.length);
    assert(!g->is_registered("V3MFGo") && invoke(NULL, NULL, NULL) && calls == 1);
    assert(check(NULL, &out, NULL) && !out && crash(NULL, NULL, NULL) && faults == 1);
    start();
    for (int i = 0; i < GUI_PER_PLUGIN; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "V3MFName%d", i);
        assert(!g->register_action(name, click, NULL));
    }
    assert(g->register_action("V3MFOver", click, NULL) == V3MF_EQUOTA);
    image[GUI_READY] = 1;
    v3mf_gui_publish();
    assert(!g->is_registered("V3MFName0") && binds == 5);
}

static void test_cache(void) {
    char data[GM_EXTRA + 512] = "widget = {\n}\n\ntemplate main_menu_shimmer\n{}";
    const char *types[] = {"V3MFOne", "V3MFTwo"};
    assert(!gm_compose(START_MENU, data, types, 0, 0));
    char missing[GM_EXTRA + 512] = "widget = {}";
    assert(!gm_compose(START_MENU, missing, types, 1, 0));
    DWORD n = (DWORD)gm_compose(START_MENU, data, types, 2, 0);
    assert(n && strstr(data, "V3MFOne = {}\n\t\tV3MFTwo = {}"));
    for (unsigned i = START_MARKET; i <= START_STATE; ++i) {
        snprintf(missing, sizeof(missing), "%s%s", gm_files[i].anchor, gm_files[i].anchor);
        assert(!gm_compose(i, missing, types, 1, 0));
        strcpy(missing, gm_files[i].anchor);
        assert(gm_compose(i, missing, types, 2, 0));
        assert(strstr(missing, "V3MFOne = {}\n\t\tV3MFTwo = {}\n\t\t\ttab_buttons"));
    }
    const char *settings[] = {"V3MFSettings", "V3MFCustomA", "V3MFCustomB"};
    for (unsigned i = START_MENU; i <= START_PAUSE; i += START_PAUSE) {
        strcpy(missing, gm_files[i].anchor);
        assert(gm_compose(i, missing, settings, 1, 2));
        assert(strstr(missing, "V3MFSettingsDialog = {") &&
               strstr(missing, "V3MFCustomA = {}\n\t\t\tV3MFCustomB = {}"));
        assert(!gm_compose(i, missing, settings, 1, V3MF_CONTENT_MAX_PACKS));
    }
    wchar_t prefix[MAX_PATH], root[1024], file[2048];
    DWORD l = GetTempPathW(MAX_PATH, prefix);
    assert(l && l < MAX_PATH);
    int len = swprintf(root, 1024, L"%lsv3mf-gui-%lu-%llu\\", prefix, GetCurrentProcessId(),
                       (unsigned long long)GetTickCount64());
    assert(len > 0 && len < 1024 && CreateDirectoryW(root, NULL));
    char cache[GM_EXTRA + 512], path[2048];
    assert(gm_store(START_MENU, root, data, n, cache, path, sizeof(path)));
    assert(gm_store(START_MENU, root, data, n, cache, path, sizeof(path)));
    assert(cp_exists(path) && cp_file(path, "gui/frontend/frontend_main.gui"));
    wchar_t dir[1024];
    assert(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, dir, 1024));
    swprintf(file, 2048, L"%ls\\%ls", dir, gm_files[START_MENU].file);
    FILE *out = _wfopen(file, L"wb");
    assert(out && fputs("modified", out) >= 0 && !fclose(out));
    assert(!gm_store(START_MENU, root, data, n, cache, path, sizeof(path)));
    assert(gm_load(file, cache, 8) && !strcmp(cache, "modified"));
    assert(DeleteFileW(file));
    swprintf(file, 2048, L"%ls\\gui\\frontend", dir);
    assert(RemoveDirectoryW(file));
    swprintf(file, 2048, L"%ls\\gui", dir);
    assert(RemoveDirectoryW(file) && RemoveDirectoryW(dir));
    swprintf(file, 2048, L"%lsgenerated", root);
    assert(RemoveDirectoryW(file) && RemoveDirectoryW(root));
}

int main(void) {
    const char *exe = getenv("V3MF_VIC3_EXE");
    if (exe && *exe) {
        const V3MF_API *offline = v3mf_testkit_open_exe(exe, 1);
        assert(offline && gui_layout(offline) && !gui_window(offline));
        v3mf_testkit_close();
        puts("[gui] verified game GUI sites against 1.15.3");
    }
    main_id = GetCurrentThreadId();
    owner = GetModuleHandleW(NULL);
    api.image_base = base; api.image_size = bytes; api.load_mode = mode;
    api.game_version = version; api.game_build_id = build;
    api.main_thread_id = main_thread; api.log = logger;
    image = calloc(1, bytes());
    assert(image);
    for (size_t i = 0; i < sizeof(gui_sites)/sizeof(gui_sites[0]); ++i)
        memcpy(image + gui_sites[i].offset, gui_sites[i].bytes, 24);
    test_bindings();
    free(image);
    test_cache();
    puts("[gui] PASS: permissions, signatures, late init, callbacks, isolation, menu cache");
    return 0;
}
