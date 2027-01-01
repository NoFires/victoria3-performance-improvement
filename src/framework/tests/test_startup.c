/* SPDX-License-Identifier: MIT
 * Exercise startup with synthetic search paths. A retail image, when supplied,
 * is mapped only as data. No engine code runs during this test. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdlib.h>
#include "../src/startup.c"
#include "v3mf_testkit.h"

static V3MF_API api;
static DWORD main_id;
static unsigned char *image;
static HMODULE owner;
static int observed, refreshes, mounts, inject, late, early;
static V3MF_StartupEvent last;
static char parent[1024];
static wchar_t temp[1024];
static const char *roots[] = {
    "Z:/sandbox/game", "Z:/sandbox/platform_specific_game_data", "Z:/sandbox/jomini",
    "Z:/sandbox/clausewitz", "Z:/data", NULL
};
static struct { unsigned char pad[0x28]; const char **paths; } context = {{0}, roots};

static uintptr_t base(void) { return (uintptr_t)image; }
static size_t bytes(void) { return 0x612f000; }
static const char *version(void) { return "release/1.15.3"; }
static const char *build(void) { return "6b0d428d-612f000"; }
static int mode(void) { return V3MF_MODE_STANDALONE_PROXY; }
static int bundled_mode(void) { return V3MF_MODE_BUNDLED_HOST; }
static int early_phase(void) { return early; }
static uint32_t thread_id(void) { return main_id; }
static const wchar_t *bin(void) { return L"Z:\\sandbox\\binaries\\"; }
static const char *dir(void) { return parent; }
static const char *package_dir(void) {
    static char path[1100];
    snprintf(path, sizeof(path), "%sV3Performance\\", parent);
    return path;
}
static const char *userdir(void) { return "Z:\\data\\"; }
static HMODULE caller(void) { return owner; }
static void logger(int level, const char *tag, const char *fmt, ...) {
    (void)level; (void)tag; (void)fmt;
}
static void *current(void) { return &context; }
static void refresh(void) { ++refreshes; }
static int mount_test(void *unused, const char *dir_name, const char *point) {
    assert(!unused && !point && !strchr(dir_name, '\\'));
    assert(request_pack("late") == V3MF_EBUSY);
    const char *id = strrchr(dir_name, '/') + 1;
    static const char *order[] = { "base", "broken", "plugin" };
    assert(mounts < 3 && !strcmp(id, order[mounts]));
    return ++mounts != 2;
}

static void receive(const char *name, void *data) {
    const V3MF_StartupEvent *e = data;
    assert(e->struct_size == sizeof(*e) && e->thread_id == GetCurrentThreadId());
    assert((int)e->sequence == ++observed);
    v3mf_startup_poll(receive); /* recursive message pump */
    if (!strcmp(name, V3MF_EVENT_VFS_READY)) {
        assert(observed == 1 && e->vfs_ready && !mounts);
        if (inject) assert(request_pack("plugin") == V3MF_OK);
        if (late) roots[0] = "Z:/playset";
    } else if (!strcmp(name, V3MF_EVENT_CONTENT_READY)) {
        assert(!last.struct_size);
        last = *e;
    } else {
        assert(!strcmp(name, V3MF_EVENT_FIRST_FRAME) && last.sequence + 1 == e->sequence);
    }
}

static DWORD WINAPI worker(void *p) {
    (void)p;
    assert(request_pack("plugin") == V3MF_EPERM && mounted("base") == V3MF_EPERM);
    v3mf_startup_poll(receive);
    return 0;
}

static void start_with_default(const char *ini, int content_default) {
    memset(&cp, 0, sizeof(cp));
    memset(&last, 0, sizeof(last));
    mounts = refreshes = observed = inject = late = 0;
    roots[0] = "Z:/sandbox/game";
    owner = NULL;
    v3mf_startup_init(&api, caller, ini, strlen(ini), content_default);
    if (cp.context) {
        cp.context = current;
        cp.mount = mount_test;
        cp.refresh = refresh;
    }
}

static void start(const char *ini) { start_with_default(ini, 0); }

static DWORD WINAPI bootstrap(void *arg) {
    main_id = 0;
    early = 1;
    start(arg);
    owner = (HMODULE)(uintptr_t)1;
    assert(request_pack("cancel") == V3MF_OK);
    v3mf_startup_cancel(owner);
    owner = (HMODULE)(uintptr_t)2;
    assert(request_pack("plugin") == V3MF_OK && mounted("plugin") == V3MF_EPERM);
    v3mf_startup_poll(receive);
    assert(!observed);
    early = 0;
    assert(request_pack("cancel") == V3MF_EPERM);
    return 0;
}

static void fixtures(int create) {
    static const wchar_t *names[] = {L"", L"\\content_packs", L"\\content_packs\\base",
        L"\\content_packs\\broken", L"\\content_packs\\plugin", L"\\content_packs\\cancel"};
    for (int i = 0; i < 6; ++i) {
        wchar_t path[1024];
        int n = swprintf(path, 1024, L"%ls%ls", temp, names[create ? i : 5-i]);
        assert(n > 0 && n < 1024);
        if (create) assert(CreateDirectoryW(path, NULL));
        else assert(RemoveDirectoryW(path));
    }
}

static int menu_builds, panels, settings;
static int build_menu(const V3MF_API *host, unsigned target, const char *const *types, unsigned count, unsigned pages,
                      char *path, size_t capacity) {
    assert(!pages && host == &api && count == 1);
    assert(!strcmp(types[0], settings ? "V3MFSettings" : "V3MFPanel"));
    if (settings) assert(target == START_MENU || target == START_PAUSE);
    else assert(panels ? target == START_MARKET || target == START_STATE : target == START_MENU);
    ++menu_builds;
    int n = snprintf(path, capacity, "%scontent_packs/base", parent);
    assert(n > 0 && (size_t)n < capacity);
    return 1;
}

static int mount_menu(void *unused, const char *path, const char *point) {
    assert(!unused && !point);
    const char *id = strrchr(path, '/') + 1;
    assert(!strcmp(id, mounts ? "base" : settings ? "v3mf.settings" : "plugin"));
    ++mounts;
    return 1;
}

static void settings_fixture(void) {
    wchar_t root[1100], packs[1150], pack[1200], gui[1250], file[1300];
    swprintf(root, 1100, L"%ls\\V3Performance", temp);
    swprintf(packs, 1150, L"%ls\\content_packs", root);
    swprintf(pack, 1200, L"%ls\\v3mf.settings", packs);
    swprintf(gui, 1250, L"%ls\\gui", pack);
    swprintf(file, 1300, L"%ls\\V3MFSettings.gui", gui);
    assert(CreateDirectoryW(root, NULL) && CreateDirectoryW(packs, NULL));
    assert(CreateDirectoryW(pack, NULL) && CreateDirectoryW(gui, NULL));
    FILE *p = _wfopen(file, L"wb");
    assert(p && !fclose(p));
    api.framework_dir_utf8 = package_dir;
    start("[content]\nenabled=1\npacks=v3mf.settings\n");
    assert(!cp.count && cp.rejected == 1);
    assert(v3mf_startup_settings(build_menu) == V3MF_OK);
    api.framework_dir_utf8 = dir;
    start_with_default("", 1);
    assert(v3mf_startup_settings(build_menu) == V3MF_ENOTFOUND); /* standalone */
    api.load_mode = bundled_mode;
    assert(SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", temp));
    assert(v3mf_startup_settings(build_menu) == V3MF_ENOTFOUND); /* explicit root */
    assert(SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", NULL));
    owner = GetModuleHandleW(NULL);
    assert(request_pack("V3MF.Settings") == V3MF_EPERM);
    assert(v3mf_startup_settings(build_menu) == V3MF_OK);
    cp.mount = mount_menu;
    settings = 1;
    menu_builds = 0;
    v3mf_startup_poll(receive);
    assert(menu_builds == 2 && mounts == 3 && refreshes == 1);
    assert(last.mounted == 1 && !last.failed && cp.overlay[START_MENU] && cp.overlay[START_PAUSE]);
    settings = 0;
    api.load_mode = mode;
    assert(DeleteFileW(file) && RemoveDirectoryW(gui) && RemoveDirectoryW(pack));
    assert(RemoveDirectoryW(packs) && RemoveDirectoryW(root));
}

static void request_menu(const char *name, void *data) {
    receive(name, data);
    if (strcmp(name, V3MF_EVENT_VFS_READY)) return;
    if (panels) {
        assert(v3mf_startup_panel_pack("plugin", "V3MFPanel", "missing", build_menu) == V3MF_ENOTFOUND);
        assert(v3mf_startup_panel_pack("plugin", "V3MFPanel", "V3MFPanel", build_menu) == V3MF_OK);
        assert(v3mf_startup_panel_mounted("plugin", START_STATE) == V3MF_EBUSY);
        return;
    }
    assert(v3mf_startup_menu_pack("plugin", "V3MFUnknown", build_menu) == V3MF_ENOTFOUND);
    assert(v3mf_startup_menu_pack("plugin", "V3MFPanel", build_menu) == V3MF_OK);
    assert(v3mf_startup_menu_pack("plugin", "V3MFPanel", build_menu) == V3MF_EEXIST);
    assert(v3mf_startup_menu_mounted("plugin") == V3MF_EBUSY);
}

static void menu_fixture(int conflict) {
    wchar_t dir[1200], subdir[1280], file[1400], other[1400];
    swprintf(dir, 1200, L"%ls\\content_packs\\plugin\\gui", temp);
    swprintf(subdir, 1280, L"%ls\\frontend", dir);
    swprintf(file, 1400, L"%ls\\V3MFPanel.gui", dir);
    if (panels) swprintf(other, 1400, L"%ls\\market_panel.gui", dir);
    else swprintf(other, 1400, L"%ls\\frontend_main.gui", subdir);
    assert(CreateDirectoryW(dir, NULL) && CreateDirectoryW(subdir, NULL));
    FILE *p = _wfopen(file, L"wb");
    assert(p && !fclose(p));
    if (conflict) {
        p = _wfopen(other, L"wb");
        assert(p && !fclose(p));
    }
    start("[content]\nenabled=1\n");
    owner = GetModuleHandleW(NULL);
    cp.mount = mount_menu;
    menu_builds = 0;
    assert(v3mf_startup_menu_pack("plugin", "V3MFPanel", build_menu) == V3MF_EBUSY);
    v3mf_startup_poll(request_menu);
    assert(menu_builds == 1 + panels - conflict && mounts == 2 + panels - conflict && refreshes == 1);
    assert(last.requested == 1 && last.mounted == 1 && !last.failed);
    assert(mounted("plugin") == 1 && v3mf_startup_menu_mounted("PLUGIN") == (!panels && !conflict));
    assert(v3mf_startup_panel_mounted("plugin", START_MARKET) == (panels && !conflict));
    assert(v3mf_startup_panel_mounted("plugin", START_STATE) == panels);
    assert(v3mf_startup_panel_mounted("plugin", START_MENU) == V3MF_EARG);
    assert(v3mf_startup_panel_mounted("plugin", 42) == V3MF_EARG);
    assert(!v3mf_startup_menu_mounted("missing"));
    if (conflict) assert(DeleteFileW(other));
    assert(DeleteFileW(file) && RemoveDirectoryW(subdir) && RemoveDirectoryW(dir));
}

int main(void) {
    const char *exe = getenv("V3MF_VIC3_EXE");
    if (exe && *exe) {
        const V3MF_API *offline = v3mf_testkit_open_exe(exe, 1);
        assert(offline && cp_layout(offline));
        v3mf_testkit_close();
        puts("[startup] verified seven VFS signatures on 1.15.3");
    }
    main_id = GetCurrentThreadId();
    wchar_t prefix[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, prefix);
    assert(n && n < MAX_PATH);
    assert(swprintf(temp, 1024, L"%lsv3mf-content-%lu-%llu", prefix, GetCurrentProcessId(),
                    (unsigned long long)GetTickCount64()) > 0);
    fixtures(1);
    int sz = WideCharToMultiByte(CP_UTF8, 0, temp, -1, parent, sizeof(parent)-1, NULL, NULL);
    assert(sz > 1);
    parent[sz-1] = '\\';
    parent[sz] = 0;
    image = calloc(1, bytes());
    assert(image);
    for (size_t i = 0; i < sizeof(cp_sites)/sizeof(cp_sites[0]); ++i)
        memcpy(image + cp_sites[i].rva, cp_sites[i].bytes, 24);
    api.image_base = base; api.image_size = bytes; api.game_build_id = build; api.game_version = version;
    api.load_mode = mode; api.main_thread_id = thread_id; api.log = logger;
    api.framework_dir_utf8 = dir; api.plugin_dir_utf8 = dir; api.game_dir_w = bin; api.user_dir_utf8 = userdir;
    api.struct_size = sizeof(api); api.is_early_init_phase = early_phase; api.game_dir_utf8 = dir;

    start("");
    v3mf_startup_poll(receive);
    assert(!observed && !v3mf_content_service());
    start_with_default("[content]\nenabled=0\n", 1);
    assert(!v3mf_content_service());
    settings_fixture();
    start("[startup]\nenabled=yes\n");
    v3mf_startup_poll(receive);
    assert(observed == 3 && !mounts && !last.content_enabled && !v3mf_content_service());
    const char *config = "[content]\nenabled=1\npacks=base,broken,missing,BASE\n";
    HANDLE init = CreateThread(NULL, 0, bootstrap, (void *)config, 0, NULL);
    assert(init && WaitForSingleObject(init, 5000) == WAIT_OBJECT_0);
    CloseHandle(init);
    early = 1;
    assert(request_pack("cancel") == V3MF_EPERM); /* wrong bootstrap thread */
    early = 0;
    main_id = GetCurrentThreadId();
    assert(request_pack("cancel") == V3MF_EPERM);
    v3mf_startup_init(&api, caller, config, strlen(config), 1);
    v3mf_startup_poll(receive);
    assert(last.requested == 5 && last.mounted == 2 && last.failed == 3);
    assert(mounted("plugin") == 1 && !mounted("cancel"));
    for (size_t i = 0; i < sizeof(cp_sites)/sizeof(cp_sites[0]); ++i) {
        image[cp_sites[i].rva+23] ^= 1;
        start(config);
        assert(!v3mf_content_service());
        v3mf_startup_poll(receive);
        assert(observed == 2 && !last.vfs_ready && !mounts);
        image[cp_sites[i].rva+23] ^= 1;
    }
    start(config);
    assert(v3mf_content_service()->version == 1 && mounted("base") == V3MF_EBUSY);
    assert(request_pack("plugin") == V3MF_EPERM);
    owner = (HMODULE)(uintptr_t)1;
    assert(request_pack("cancel") == V3MF_OK);
    assert(request_pack("base") == V3MF_EEXIST);
    assert(request_pack("..") == V3MF_EARG && request_pack("..\\base") == V3MF_EARG);
    assert(request_pack("base/foo") == V3MF_EARG && request_pack("foo:bar") == V3MF_EARG);
    assert(request_pack("missing") == V3MF_ENOTFOUND);
    v3mf_startup_cancel(owner);
    HANDLE th = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    assert(th && WaitForSingleObject(th, 5000) == WAIT_OBJECT_0);
    CloseHandle(th);
    assert(!observed);
    inject = 1;
    v3mf_startup_poll(receive);
    v3mf_startup_poll(receive);
    assert(observed == 3 && mounts == 3 && refreshes == 1);
    assert(last.mounted == 2 && last.requested == 5 && last.failed == 3);
    assert(mounted("cancel") == 0 && mounted("BASE") == 1 && mounted("broken") == 0);
    v3mf_startup_cancel(owner);
    assert(request_pack("cancel") == V3MF_EBUSY && mounted("plugin") == 1);
    start(config);
    late = 1;
    v3mf_startup_poll(receive);
    assert(observed == 3 && !mounts && !refreshes && !last.vfs_ready && last.failed == 4);
    start(config);
    roots[0] = "Z:/sandbox/game/dlc/late";
    v3mf_startup_poll(receive);
    assert(observed == 2 && !mounts && !refreshes && !last.vfs_ready);
    menu_fixture(0);
    menu_fixture(1);
    panels = 1;
    menu_fixture(0);
    menu_fixture(1);
    free(image);
    fixtures(0);
    puts("[startup] PASS: ordering, late roots, thread, rollback, malformed IDs and partial failure");
    return 0;
}
