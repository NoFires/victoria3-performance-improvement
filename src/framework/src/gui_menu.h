/* SPDX-License-Identifier: MIT
 * Compose widget references from verified local 1.15.3 GUI files.
 * No game UI assets are distributed with the SDK. */
#ifndef V3MF_GUI_MENU_H
#define V3MF_GUI_MENU_H
#include "pe_inspect.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { GM_EXTRA = 512 + V3MF_CONTENT_MAX_PACKS * 80 };
static const struct {
    const wchar_t *file;
    DWORD size;
    const char *sha256, *anchor;
} gm_files[START_TARGETS] = {
    {L"gui\\frontend\\frontend_main.gui", 18522,
     "df33f415a045a39cf0c1d74e2c5de4df2c0697404b281b63eb2cf925091b29af",
     "\n}\n\ntemplate main_menu_shimmer"},
    {L"gui\\market_panel.gui", 66697,
     "8f59dea7b057fb3f7ae33b67a9e5d5a21aec893220bdd3d91f7278bdc2cdd80f",
     "\t\tblockoverride \"fixed_top\"\n\t\t{\n\t\t\ttab_buttons = {"},
    {L"gui\\states_panel.gui", 130706,
     "99cd4b6aa515dc9e1f8e58f718c052a2e4b3ce31092111c39dec3ef70cf15cd6",
     "\t\tblockoverride \"fixed_top\" {\n\t\t\ttab_buttons = {"},
    {L"gui\\frontend\\frontend_ingame_menu.gui", 13733,
     "dba47196fadea18a3bf22f10d006bbc4ec3984febc9c2bcfe1f29690d9eb581a",
     "\n}\n\nwindow = {\n\tname = \"ingame_load_ingame\""}
};

static int gm_load(const wchar_t *path, char *data, DWORD size) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD n = 0;
    int ok = GetFileInformationByHandle(f, &info) &&
             !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
             !info.nFileSizeHigh && info.nFileSizeLow == size &&
             ReadFile(f, data, size, &n, NULL) && n == size;
    CloseHandle(f);
    if (ok) data[size] = 0;
    return ok;
}

/* Build only the type references. The widget definitions and localization
 * remain in their original packs and follow normal VFS precedence. */
static size_t gm_compose(unsigned target, char *data, const char *const *widgets, unsigned count, unsigned pages) {
    if (!count || count > V3MF_CONTENT_MAX_PACKS || pages > V3MF_CONTENT_MAX_PACKS-count) return 0;
    if (target >= START_TARGETS) return 0;
    const char *anchor = gm_files[target].anchor;
    char *at = strstr(data, anchor);
    if (!at || strstr(at + 1, anchor)) return 0;
    int frontend = target == START_MENU || target == START_PAUSE;
    int settings = 0;
    if (!frontend) at += strlen(anchor) - strlen("\t\t\ttab_buttons = {");
    char insert[GM_EXTRA];
    int used = 0;
    if (frontend) used = snprintf(insert, sizeof(insert),
        "\n\tflowcontainer = {\n\t\tname = \"v3mf_main_menu\"\n\t\tdirection = vertical\n"
        "\t\tscale = \"[ScaleToFitElementInside('(int32)1920', '(int32)1080')]\"\n\t\tparentanchor = top|right\n"
        "\t\tposition = { -32 32 }\n\t\tspacing = 10\n");
    if (used < 0 || (size_t)used >= sizeof(insert) - 4) return 0;
    for (unsigned i = 0; i < count; ++i) {
        if (!strcmp(widgets[i], "V3MFSettings")) settings = 1;
        int n = snprintf(insert + used, sizeof(insert) - used, "\t\t%s = {}\n", widgets[i]);
        if (n < 0 || (size_t)n >= sizeof(insert) - used - 4) return 0;
        used += n;
    }
    if (frontend) {
        memcpy(insert + used, "\t}\n", 3);
        used += 3;
    }
    if (frontend && settings) {
        int n = snprintf(insert+used, sizeof(insert)-used,
                         "\n\tV3MFSettingsDialog = {\n\t\tblockoverride \"config_pages\" {\n");
        if (n < 0 || (size_t)n >= sizeof(insert)-used) return 0;
        used += n;
        for (unsigned i = 0; i < pages; ++i) {
            n = snprintf(insert+used, sizeof(insert)-used, "\t\t\t%s = {}\n", widgets[count+i]);
            if (n < 0 || (size_t)n >= sizeof(insert)-used) return 0;
            used += n;
        }
        const char *tail = "\t\t}\n\t}\n";
        if (strlen(tail) >= sizeof(insert)-used) return 0;
        memcpy(insert+used, tail, strlen(tail));
        used += (int)strlen(tail);
    }
    memmove(at + used, at, strlen(at) + 1);
    memcpy(at, insert, used);
    return strlen(data);
}

static int gm_dir(const wchar_t *path) {
    if (CreateDirectoryW(path, NULL)) return 1;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

/* Never overwrite an existing file. Concurrent writers can reuse an identical
 * cached result. A partial or manually edited cache is not mounted. */
static int gm_store(unsigned target, const wchar_t *root, const char *data, DWORD size, char *cache,
                    char *path, size_t capacity) {
    char hash[65];
    v3mf_sha256_bytes(data, size, hash);
    wchar_t dir[2048], out[2048], temp[2048];
    if (!root || !*root || wcslen(root) > 1800) return 0;
    swprintf(dir, 2048, L"%lsgenerated", root);
    if (!gm_dir(dir)) return 0;
    swprintf(dir, 2048, L"%lsgenerated\\menu-%hs", root, hash);
    if (!gm_dir(dir) || !WideCharToMultiByte(CP_UTF8, 0, dir, -1, path, (int)capacity, NULL, NULL)) return 0;
    for (char *p = path; *p; ++p) if (*p == '\\') *p = '/';
    swprintf(out, 2048, L"%ls\\gui", dir);
    if (!gm_dir(out)) return 0;
    if (target == START_MENU || target == START_PAUSE) {
        swprintf(out, 2048, L"%ls\\gui\\frontend", dir);
        if (!gm_dir(out)) return 0;
    }
    swprintf(out, 2048, L"%ls\\%ls", dir, gm_files[target].file);
    if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) {
        swprintf(temp, 2048, L"%ls.%lu.tmp", out, GetCurrentProcessId());
        HANDLE f = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) return 0;
        DWORD n = 0;
        BOOL ok = WriteFile(f, data, size, &n, NULL);
        if (!CloseHandle(f) || !ok || n != size || !MoveFileW(temp, out)) DeleteFileW(temp);
    }
    return gm_load(out, cache, size) && !memcmp(data, cache, size);
}

static int gui_build_menu(const V3MF_API *api, unsigned target, const char *const *widgets, unsigned count, unsigned pages,
                          char *path, size_t capacity) {
    wchar_t file[2048];
    if (target >= START_TARGETS) return 0;
    DWORD size = gm_files[target].size;
    size_t cap = size + GM_EXTRA;
    int n = swprintf(file, 2048, L"%ls..\\game\\%ls", api->game_dir_w(), gm_files[target].file);
    if (n <= 0 || n >= 2048) return 0;
    char *data = malloc(2 * cap);
    if (!data) return 0;
    char hash[65] = {0};
    int ok = 0;
    if (gm_load(file, data, size)) v3mf_sha256_bytes(data, size, hash);
    if (strcmp(hash, gm_files[target].sha256)) {
        api->log(V3MF_LOG_WARN, "gui", "unrecognized GUI file for target %u, skipped", target);
    } else {
        size_t length = gm_compose(target, data, widgets, count, pages);
        ok = length && gm_store(target, api->framework_dir_w(), data, (DWORD)length, data + cap, path, capacity);
        if (!ok) api->log(V3MF_LOG_WARN, "gui", "cannot prepare verified GUI cache");
    }
    free(data);
    return ok;
}
#endif
