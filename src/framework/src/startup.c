/* SPDX-License-Identifier: MIT
 * Steam Win64 1.15.3. The first host poll follows the base VFS setup. Do not
 * replay initialization, modify content_load.json or change the write dir. */
#include "startup.h"
#include "v3mf_ini.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

typedef void *(*GetContext)(void);
typedef int (*MountDir)(void *, const char *, const char *);
typedef void (*RefreshRoots)(void);

typedef struct Pack {
    HMODULE owner;
    char id[64];
    char widget[START_WIDGETS][64];
    char path[2048];
    int mounted;
} Pack;

enum { START_OFF, START_OPEN, START_DISPATCH, START_CLOSED, START_DONE };
static struct {
    const V3MF_API *api;
    StartupOwner caller;
    GetContext context;
    MountDir mount;
    RefreshRoots refresh;
    DWORD main_id, early_id;
    int enabled, state, sealed;
    unsigned count, rejected;
    StartupMenu build_menu;
    int overlay[START_TARGETS];
    Pack packs[V3MF_CONTENT_MAX_PACKS];
} cp;
static SRWLOCK pack_lock = SRWLOCK_INIT;
static StartupVfsRootCheck cp_vfs_root_allowed = NULL;

void v3mf_startup_set_vfs_checker(StartupVfsRootCheck check) {
    cp_vfs_root_allowed = check;
}

/* Verify the context, cached list, mount, prepend and both call sites. */
static const struct { uint32_t rva; unsigned char bytes[24]; } cp_sites[] = {
    {0x3e43b90u, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83}},
    {0x3e3d950u, {0x40, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0x5c, 0x24, 0x30, 0x48, 0x89, 0x74, 0x24, 0x38, 0xe8, 0x2b, 0x62, 0x00, 0x00, 0x48, 0x8b, 0xf8}},
    {0x3e3d9a7u, {0xe8, 0x94, 0x66, 0xfe, 0xff, 0x48, 0x8b, 0x74, 0x24, 0x38, 0x45, 0x32, 0xdb, 0x48, 0x89, 0x47, 0x28, 0x4c, 0x8b, 0xd0, 0x48, 0x8b, 0x08, 0x48}},
    {0x3e25e30u, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x50}},
    {0x3e25f5eu, {0x49, 0x8b, 0x06, 0x48, 0x89, 0x42, 0x30, 0x49, 0x89, 0x16, 0x40, 0x84, 0xed, 0x75, 0x08, 0x48, 0x8b, 0xcb, 0xe8, 0xb7, 0xb8, 0x5e, 0x00, 0xb8}},
    {0x3e3e6a7u, {0x45, 0x33, 0xc0, 0xe8, 0x81, 0x77, 0xfe, 0xff, 0x85, 0xc0, 0x74, 0x20, 0x48, 0x8d, 0x54, 0x24, 0x30, 0x48, 0x83, 0x7c, 0x24, 0x48, 0x0f, 0x48}},
    {0x3e3ea1du, {0xe8, 0x2e, 0xef, 0xff, 0xff, 0x90, 0x48, 0x8d, 0x4d, 0xa0, 0xe8, 0xa4, 0x0f, 0x84, 0xfc, 0x90, 0x48, 0x8d, 0x4d, 0x10, 0xe8, 0x9a, 0x0f, 0x84}},
};

static int cp_layout(const V3MF_API *api) {
    if (api->image_size() != 0x612f000 || strcmp(api->game_build_id(), "6b0d428d-612f000") ||
        strcmp(api->game_version(), "release/1.15.3")) return 0;
    const unsigned char *image = (const unsigned char *)api->image_base();
    if (!image) return 0;
    for (size_t i = 0; i < sizeof(cp_sites)/sizeof(cp_sites[0]); ++i)
        if (memcmp(image + cp_sites[i].rva, cp_sites[i].bytes, 24)) return 0;
    return 1;
}

static int cp_read(const void *at, void *out, size_t len) {
    return at && ReadProcessMemory(GetCurrentProcess(), at, out, len, NULL);
}

/* Copy only through the terminating NUL, including at a page boundary. */
static int cp_root(const char *ptr, wchar_t *path, int cap) {
    char text[2048];
    for (size_t i = 0; i < sizeof(text); ++i) {
        if (!cp_read(ptr + i, text + i, 1)) return 0;
        if (!text[i]) return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, path, cap) > 1;
        if (text[i] == '/') text[i] = '\\';
    }
    return 0;
}

static int cp_norm_path_w(const wchar_t *in, wchar_t *out, DWORD cap) {
    if (!in || !in[0] || !out || cap == 0) return 0;
    DWORD len = GetFullPathNameW(in, cap, out, NULL);
    if (!len || len >= cap) return 0;
    while (len > 3 && (out[len - 1] == L'\\' || out[len - 1] == L'/')) {
        out[--len] = L'\0';
    }
    return 1;
}

static int cp_path_under_plugins_dir(const char *base_utf8, const wchar_t *norm_path) {
    if (!base_utf8 || !base_utf8[0] || !norm_path) return 0;
    wchar_t base_w[2048], raw_plugins[2048], norm_plugins[2048];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, base_utf8, -1, base_w, 2048)) return 0;
    for (size_t i = 0; base_w[i]; ++i) {
        if (base_w[i] == L'/') base_w[i] = L'\\';
    }
    int n = swprintf(raw_plugins, 2048, L"%ls\\plugins", base_w);
    if (n < 1 || n >= 2048 || !cp_norm_path_w(raw_plugins, norm_plugins, 2048)) return 0;
    size_t plen = wcslen(norm_plugins);
    size_t nlen = wcslen(norm_path);
    return nlen > plen + 1 && _wcsnicmp(norm_path, norm_plugins, plen) == 0 && norm_path[plen] == L'\\';
}

static int cp_is_early_plugin_root(const wchar_t *norm_path) {
    if (!cp.api || !norm_path) return 0;
    if (cp.api->framework_dir_utf8 && cp_path_under_plugins_dir(cp.api->framework_dir_utf8(), norm_path)) {
        return 1;
    }
    if (cp.api->load_mode && cp.api->load_mode() == V3MF_MODE_BUNDLED_HOST && cp.api->game_dir_utf8) {
        DWORD override_size = GetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", NULL, 0);
        if (override_size <= 1 || override_size > 1024) {
            const char *bin = cp.api->game_dir_utf8();
            if (bin && *bin) {
                char bundled[2048];
                int n = snprintf(bundled, sizeof(bundled), "%sV3Performance\\", bin);
                if (n > 0 && (size_t)n < sizeof(bundled) && cp_path_under_plugins_dir(bundled, norm_path)) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int cp_window(void) {
    if (!cp.context) return 0;
    const unsigned char *context = cp.context();
    const char **list;
    if (!context || !cp_read(context + 0x28, &list, sizeof(list)) || !list) return 0;
    static const wchar_t *const roots[] = { L"game", L"platform_specific_game_data", L"jomini", L"clausewitz" };
    wchar_t path[2048], rel[2048], norm[2048], user_expected[2048];
    wchar_t base_expected[4][2048];
    const char *ptr;
    for (unsigned i = 0; i < 4; ++i) {
        int n = swprintf(rel, 2048, L"%ls..\\%ls", cp.api->game_dir_w(), roots[i]);
        if (n < 1 || n >= 2048 || !cp_norm_path_w(rel, base_expected[i], 2048)) return 0;
    }

    int has_user_dir = 0;
    if (cp.api->user_dir_utf8 && cp.api->user_dir_utf8()[0] &&
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, cp.api->user_dir_utf8(), -1, rel, 2048) > 1 &&
        cp_norm_path_w(rel, user_expected, 2048)) {
        has_user_dir = 1;
    }

    /* Single pass covering prepended early mounts as well as trailing roots:
     *   - All 4 base roots must appear exactly once in their original relative order.
     *   - Before/between/after them, allow at most one user_dir, paths explicitly
     *     registered via v3mf.vfs.v1, and early mounts under <framework_dir>/plugins/.
     *   - Reject DLC, playset, duplicate/out-of-order base roots, duplicate user_dir,
     *     or any unknown path. */
    unsigned base_idx = 0;
    int seen_user_dir = 0;
    for (unsigned i = 0; i < 128; ++i) {
        if (!cp_read(list + i, &ptr, sizeof(ptr))) return 0;
        if (!ptr) return base_idx == 4;
        if (!cp_root(ptr, path, 2048) || !cp_norm_path_w(path, norm, 2048)) return 0;

        int matched_base = -1;
        for (unsigned k = 0; k < 4; ++k) {
            if (!_wcsicmp(base_expected[k], norm)) {
                matched_base = (int)k;
                break;
            }
        }
        if (matched_base >= 0) {
            if ((unsigned)matched_base != base_idx) return 0;
            ++base_idx;
            continue;
        }
        if (!seen_user_dir && has_user_dir && !_wcsicmp(user_expected, norm)) {
            seen_user_dir = 1;
            continue;
        }
        if (cp_vfs_root_allowed && cp_vfs_root_allowed(norm)) {
            continue;
        }
        if (cp_is_early_plugin_root(norm)) {
            continue;
        }
        return 0;
    }
    return 0;
}

static int cp_valid(const char *s) {
    if (!s || !s[0] || s[0] == '.' || s[0] == '_') return 0;
    for (size_t i = 0; i < 64; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (!c) return s[i-1] != '.';
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != '_' && c != '-' && c != '.') return 0;
    }
    return 0;
}

static int cp_directory(const wchar_t *dir) {
    DWORD attr = GetFileAttributesW(dir);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) && !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

static int cp_exists(const char *path) {
    wchar_t dir[2048];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, dir, 2048)) return 0;
    wchar_t *sep = wcsrchr(dir, L'/');
    if (!sep || !cp_directory(dir)) return 0;
    *sep = 0;
    return cp_directory(dir);
}

static int cp_file(const char *pack, const char *relative) {
    char path[2304];
    wchar_t file[2304];
    int n = snprintf(path, sizeof(path), "%s/%s", pack, relative);
    if (n < 0 || (size_t)n >= sizeof(path) ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, file, 2304)) return 0;
    DWORD a = GetFileAttributesW(file);
    return a != INVALID_FILE_ATTRIBUTES && !(a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

static int cp_widget_file(const char *path, const char *widget) {
    char relative[96];
    snprintf(relative, sizeof(relative), "gui/%s.gui", widget);
    return cp_file(path, relative);
}

static int cp_files(const Pack *p) {
    if (!cp_exists(p->path)) return 0;
    for (unsigned i = 0; i < START_WIDGETS; ++i)
        if (p->widget[i][0] && !cp_widget_file(p->path, p->widget[i])) return 0;
    return 1;
}

/* Enqueue on the bootstrap thread until main binds. Rollback can cancel requests. */
static int cp_queue(const char *id, const char *parent, HMODULE owner, const char *const *widgets) {
    if (!cp_valid(id) || !parent || !*parent) return V3MF_EARG;
    if (v3mf_ascii_ieq(id, "v3mf.settings") && (owner || !widgets)) return V3MF_EPERM;
    char path[2048];
    int n = snprintf(path, sizeof(path), "%scontent_packs/%s", parent, id);
    if (n <= 0 || (size_t)n >= sizeof(path)) return V3MF_EARG;
    for (int i = 0; i < n; ++i) if (path[i] == '\\') path[i] = '/';
    Pack entry = {0};
    memcpy(entry.path, path, (size_t)n + 1);
    if (widgets) for (unsigned j = 0; j < START_WIDGETS; ++j) {
        if (!widgets[j]) continue;
        if (!cp_valid(widgets[j])) return V3MF_EARG;
        memcpy(entry.widget[j], widgets[j], strlen(widgets[j]) + 1);
    }
    if (!cp_files(&entry)) return V3MF_ENOTFOUND;
    AcquireSRWLockExclusive(&pack_lock);
    int rc = V3MF_OK;
    for (unsigned i = 0; !rc && i < cp.count; ++i) {
        if (v3mf_ascii_ieq(cp.packs[i].id, id)) rc = V3MF_EEXIST;
        for (unsigned j = 0; widgets && j < START_WIDGETS; ++j) {
            if (!widgets[j]) continue;
            for (unsigned k = 0; k < START_WIDGETS; ++k)
                if (v3mf_ascii_ieq(cp.packs[i].widget[k], widgets[j])) rc = V3MF_EEXIST;
        }
    }
    if (!rc && cp.count >= V3MF_CONTENT_MAX_PACKS) rc = V3MF_EQUOTA;
    if (!rc) {
        Pack *p = &cp.packs[cp.count++];
        *p = entry;
        p->owner = owner;
        memcpy(p->id, id, strlen(id) + 1);
    }
    ReleaseSRWLockExclusive(&pack_lock);
    return rc;
}

static int request_pack(const char *id) {
    if (!cp.enabled) return V3MF_EPERM;
    if (!cp.main_id) {
        if (GetCurrentThreadId() != cp.early_id || !V3MF_HAS(cp.api, is_early_init_phase) ||
            !cp.api->is_early_init_phase()) return V3MF_EPERM;
    } else if (GetCurrentThreadId() != cp.main_id) return V3MF_EPERM;
    if (cp.state != START_OPEN && cp.state != START_DISPATCH) return V3MF_EBUSY;
    HMODULE owner = cp.caller();
    if (!owner) return V3MF_EPERM;
    return cp_queue(id, cp.api->plugin_dir_utf8(), owner, NULL);
}

static int cp_widgets(const char *id, const char *const *widgets, StartupMenu build) {
    if (GetCurrentThreadId() != cp.main_id || !cp.enabled || !cp.context) return V3MF_EPERM;
    if (cp.state != START_DISPATCH) return V3MF_EBUSY;
    if (!build) return V3MF_EARG;
    HMODULE owner = cp.caller();
    if (!owner) return V3MF_EPERM;
    int rc = cp_queue(id, cp.api->plugin_dir_utf8(), owner, widgets);
    if (!rc) cp.build_menu = build;
    return rc;
}

int v3mf_startup_menu_pack(const char *id, const char *widget, StartupMenu build) {
    const char *widgets[START_WIDGETS] = {[START_MENU]=widget};
    return widget ? cp_widgets(id, widgets, build) : V3MF_EARG;
}

int v3mf_startup_panel_pack(const char *id, const char *market, const char *state, StartupMenu build) {
    const char *widgets[START_WIDGETS] = {[START_MARKET]=market, [START_STATE]=state};
    return market || state ? cp_widgets(id, widgets, build) : V3MF_EARG;
}

int v3mf_startup_settings(StartupMenu build) {
    if (GetCurrentThreadId() != cp.main_id || !cp.enabled || !cp.context || !build) return V3MF_EPERM;
    if (cp.state != START_OPEN) return V3MF_EBUSY;
    const char *widgets[START_WIDGETS] = {[START_MENU]="V3MFSettings", [START_PAUSE]="V3MFSettings"};
    const char *parent = cp.api->framework_dir_utf8();
    char bundled[2048];
    /* Keep the shipped pack separate from legacy user configuration. Match
     * resolve_directories, allowing for the terminator in a size query. */
    DWORD override_size = GetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", NULL, 0);
    if (cp.api->load_mode() == V3MF_MODE_BUNDLED_HOST && (override_size <= 1 || override_size > 1024)) {
        const char *bin = cp.api->game_dir_utf8();
        if (!bin || !*bin) return V3MF_EARG;
        int n = snprintf(bundled, sizeof(bundled), "%sV3Performance/", bin);
        if (n < 0 || (size_t)n >= sizeof(bundled)) return V3MF_EARG;
        parent = bundled;
    }
    int rc = cp_queue("v3mf.settings", parent, NULL, widgets);
    if (!rc) cp.build_menu = build;
    return rc;
}

int v3mf_startup_page(const char *id, const char *widget) {
    const char *widgets[START_WIDGETS] = {[START_CUSTOM]=widget};
    return widget ? cp_widgets(id, widgets, cp.build_menu) : V3MF_EARG;
}

static int mounted(const char *id) {
    if (GetCurrentThreadId() != cp.main_id) return V3MF_EPERM;
    if (cp.state != START_DONE) return V3MF_EBUSY;
    if (!cp_valid(id)) return V3MF_EARG;
    for (unsigned i = 0; i < cp.count; ++i)
        if (v3mf_ascii_ieq(cp.packs[i].id, id)) return cp.packs[i].mounted;
    return 0;
}

static int cp_mounted(const char *id, unsigned target) {
    int rc = mounted(id);
    if (rc != 1) return rc;
    for (unsigned i = 0; i < cp.count; ++i)
        if (v3mf_ascii_ieq(cp.packs[i].id, id)) return cp.overlay[target] && cp.packs[i].widget[target][0];
    return 0;
}

int v3mf_startup_menu_mounted(const char *id) { return cp_mounted(id, START_MENU); }
int v3mf_startup_panel_mounted(const char *id, uint32_t target) {
    if (target != START_MARKET && target != START_STATE) return V3MF_EARG;
    return cp_mounted(id, target);
}

/* Compose each surface independently. A full replacement from a mounted pack
 * wins only for that surface. Later game mods can still override the result. */
static void cp_mount_overlay(unsigned target) {
    static const char *const files[] = {
        "gui/frontend/frontend_main.gui", "gui/market_panel.gui", "gui/states_panel.gui", "gui/frontend/frontend_ingame_menu.gui"
    };
    const char *widgets[V3MF_CONTENT_MAX_PACKS];
    unsigned count = 0;
    for (unsigned i = 0; i < cp.count; ++i) {
        const Pack *p = &cp.packs[i];
        if (p->mounted && p->widget[target][0]) widgets[count++] = p->widget[target];
    }
    if (!count) return;
    for (unsigned i = 0; i < cp.count; ++i) {
        const Pack *p = &cp.packs[i];
        if (p->mounted && cp_file(p->path, files[target])) {
            cp.api->log(V3MF_LOG_WARN, "gui", "pack %s supplies %s, overlay skipped", p->id, files[target]);
            return;
        }
    }
    char path[2048];
    unsigned pages = 0;
    if (target == START_MENU || target == START_PAUSE)
        for (unsigned i = 0; i < cp.count; ++i) {
            const Pack *p = &cp.packs[i];
            if (p->mounted && p->widget[START_CUSTOM][0]) widgets[count + pages++] = p->widget[START_CUSTOM];
        }
    cp.overlay[target] = cp.build_menu(cp.api, target, widgets, count, pages, path, sizeof(path)) &&
                         cp_exists(path) && cp.mount(NULL, path, NULL);
    cp.api->log(cp.overlay[target] ? V3MF_LOG_INFO : V3MF_LOG_WARN, "gui",
                "%s widgets=%u overlay=%d", files[target], count, cp.overlay[target]);
}

const V3MF_Content *v3mf_content_service(void) {
    static const V3MF_Content service = {sizeof(V3MF_Content), 1, request_pack, mounted};
    return cp.enabled && cp.context ? &service : NULL;
}

void v3mf_startup_cancel(HMODULE owner) {
    if (!owner) return;
    AcquireSRWLockExclusive(&pack_lock);
    if (!cp.sealed) {
        unsigned keep = 0;
        for (unsigned i = 0; i < cp.count; ++i) {
            if (cp.packs[i].owner == owner) continue;
            if (i != keep) cp.packs[keep] = cp.packs[i];
            ++keep;
        }
        cp.count = keep;
    }
    ReleaseSRWLockExclusive(&pack_lock);
}

int v3mf_startup_reserved(const char *name) {
    return v3mf_ascii_ieq(name, V3MF_EVENT_VFS_READY) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_CONTENT_READY) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_FIRST_FRAME);
}

void v3mf_startup_init(const V3MF_API *api, StartupOwner caller, const char *ini, size_t len,
                        int content_default) {
    if (cp.api) {
        /* Preserve the original queue, including explicit cancellations. */
        if (!cp.main_id && cp.api == api) cp.main_id = api->main_thread_id();
        return;
    }
    int enabled = v3mf_ini_get_bool(ini, len, "content", "enabled", content_default);
    if (!enabled && !v3mf_ini_get_bool(ini, len, "startup", "enabled", 0)) return;
    cp.api = api;
    cp.caller = caller;
    cp.main_id = api->main_thread_id();
    if (!cp.main_id) cp.early_id = GetCurrentThreadId();
    cp.enabled = enabled;
    cp.state = START_OPEN;
    if (api->load_mode() == V3MF_MODE_OFFLINE_TESTKIT || !cp_layout(api)) {
        api->log(V3MF_LOG_WARN, "startup", "unsupported image, content disabled");
        return;
    }
    uintptr_t base = api->image_base();
    cp.context = (GetContext)(base + cp_sites[0].rva);
    cp.refresh = (RefreshRoots)(base + cp_sites[1].rva);
    cp.mount = (MountDir)(base + cp_sites[3].rva);
    if (!enabled) return;
    char names[512];
    if (!v3mf_ini_get_str(ini, len, "content", "packs", names, sizeof(names), NULL)) return;
    /* The common INI parser stores 511 bytes. Never mount a truncated ID. */
    if (strlen(names) == sizeof(names) - 1) {
        ++cp.rejected;
        api->log(V3MF_LOG_WARN, "content", "packs list exceeds 510 bytes, ignored");
        return;
    }
    char *p = names;
    while (*p) {
        p += strspn(p, " \t,;");
        if (!*p) break;
        char *id = p;
        p += strcspn(p, " \t,;");
        if (*p) *p++ = 0;
        int rc = cp_queue(id, api->framework_dir_utf8(), NULL, NULL);
        if (rc) {
            ++cp.rejected;
            api->log(V3MF_LOG_WARN, "content", "configured pack '%.63s' rejected (%d)", id, rc);
        }
    }
}

void v3mf_startup_poll(StartupDeliver deliver) {
    if (cp.state != START_OPEN || GetCurrentThreadId() != cp.main_id) return;
    cp.state = START_DISPATCH;
    V3MF_StartupEvent ev = {0};
    ev.struct_size = sizeof(ev);
    ev.content_enabled = cp.enabled;
    ev.thread_id = cp.main_id;
    ev.vfs_ready = cp.context && cp_layout(cp.api) && cp_window();
    if (ev.vfs_ready) {
        AcquireSRWLockShared(&pack_lock);
        ev.requested = cp.count + cp.rejected;
        ReleaseSRWLockShared(&pack_lock);
        ++ev.sequence;
        deliver(V3MF_EVENT_VFS_READY, &ev);
    }
    AcquireSRWLockExclusive(&pack_lock);
    cp.sealed = 1;
    cp.state = START_CLOSED;
    ev.requested = cp.count + cp.rejected;
    ReleaseSRWLockExclusive(&pack_lock);
    /* A plugin may have taken time or touched the VFS. Recheck before writing. */
    if (ev.vfs_ready && cp.count) ev.vfs_ready = cp_layout(cp.api) && cp_window();
    if (!ev.vfs_ready) {
        cp.api->log(V3MF_LOG_WARN, "startup", "base VFS window unavailable, no packs mounted");
    } else {
        for (unsigned i = 0; i < cp.count; ++i) {
            Pack *p = &cp.packs[i];
            p->mounted = cp_files(p) && cp.mount(NULL, p->path, NULL);
            if (p->mounted) ++ev.mounted;
            cp.api->log(p->mounted ? V3MF_LOG_INFO : V3MF_LOG_WARN, "content",
                         "pack=%s mounted=%d", p->id, p->mounted);
        }
        if (cp.build_menu) for (unsigned i = 0; i < START_TARGETS; ++i) cp_mount_overlay(i);
        if (ev.mounted) cp.refresh();
    }
    ev.failed = ev.requested - ev.mounted;
    cp.state = START_DONE;
    ++ev.sequence;
    deliver(V3MF_EVENT_CONTENT_READY, &ev);
    ++ev.sequence;
    deliver(V3MF_EVENT_FIRST_FRAME, &ev);
}
