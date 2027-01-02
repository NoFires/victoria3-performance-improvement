/* SPDX-License-Identifier: MIT
 * Included by host_core.c only. A standard SDK or proxy build trusts no files.
 */
#ifndef V3MF_HOST_BUNDLED_H
#define V3MF_HOST_BUNDLED_H

#include "pe_inspect.h"
#include "../include/v3mf.h"
#include <string.h>
#include <wchar.h>

#if defined(V3MF_EMBED_BUNDLE) && V3MF_EMBED_BUNDLE
/* The manager reads this exact exported ASCII string without loading the host.
 * Each row is ID, DLL SHA-256 and plugin.json SHA-256, separated by tabs. */
V3MF_EXPORT const char v3mf_bundled_plugins_v1[] =
#include <v3mf_bundle_data.inc>
;

static int v3mf_has_bundle(void) { return 1; }

static const char *bundle_row(const char *id) {
    if (!id || !*id) return NULL;
    size_t n = strlen(id);
    const char *row = v3mf_bundled_plugins_v1 + sizeof("V3MF_BUNDLE_V1\n") - 1;
    while (row && *row) {
        const char *tab = strchr(row, '\t');
        if (!tab) break;
        if ((size_t)(tab - row) == n && !_strnicmp(row, id, n)) return row;
        row = strchr(tab, '\n');
        if (row) ++row;
    }
    return NULL;
}

static int v3mf_bundle_id(const char *id) { return bundle_row(id) != NULL; }

static int bundle_plain_path(const wchar_t *path) {
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}

static const wchar_t *v3mf_bundle_root(const wchar_t *game_dir) {
    static const wchar_t *const kRoots[] = { L"V3Performance", L"V3ModFramework" };
    if (!game_dir || !*game_dir) return NULL;
    /* Resolve the module containing the table, not another DLL with the same name. */
    HMODULE self = NULL;
    wchar_t host[1024], path[1024];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)v3mf_bundled_plugins_v1, &self)) return NULL;
    DWORD n = GetModuleFileNameW(self, host, 1024);
    if (!n || n >= 1024) return NULL;
    for (size_t i = 0; i < sizeof(kRoots) / sizeof(kRoots[0]); ++i) {
        int plen = swprintf(path, 1024, L"%ls%ls\\V3ModFramework.dll", game_dir, kRoots[i]);
        if (plen > 0 && plen < 1024 && !_wcsicmp(path, host) && bundle_plain_path(path)) {
            return kRoots[i];
        }
    }
    return NULL;
}

static int v3mf_bundled_plugin(const wchar_t *game_dir, const wchar_t *dll,
                               const V3mfPeInspectResult *pe, const char *json_sha256) {
    if (!game_dir || !*game_dir || !dll || !pe || !json_sha256 || strlen(json_sha256) != 64 ||
        !pe->has_v3mf_load || !pe->has_manifest || pe->has_v3nl_init ||
        pe->manifest_struct_size != sizeof(V3MF_PluginManifest) || pe->manifest_min_api_version != 2 ||
        pe->manifest_flags != V3MF_FLAG_EARLY_INIT || strcmp(pe->version, "1.0.0") ||
        strcmp(pe->author, "V3Performance") || strcmp(pe->game_builds, "*") ||
        *pe->dependencies || (*pe->capabilities && strcmp(pe->capabilities, "config"))) return 0;
    const char *row = bundle_row(pe->id);
    size_t len = strlen(pe->id);
    if (!row || memcmp(row, pe->id, len) || strlen(pe->sha256) != 64 ||
        memcmp(row + len + 1, pe->sha256, 64) || memcmp(row + len + 66, json_sha256, 64)) return 0;

    const wchar_t *root = v3mf_bundle_root(game_dir);
    if (!root) return 0;
    wchar_t path[1024];
    int plen = swprintf(path, 1024, L"%ls%ls\\plugins\\%hs\\%hs.dll", game_dir, root, pe->id, pe->id);
    if (plen <= 0 || plen >= 1024 || _wcsicmp(path, dll) || !bundle_plain_path(path)) return 0;
    for (wchar_t *p = path + wcslen(game_dir); *p; ++p) {
        if (*p != L'\\') continue;
        *p = 0;
        if (!bundle_plain_path(path)) return 0;
        *p = L'\\';
    }
    wchar_t *leaf = wcsrchr(path, L'\\');
    if (!leaf || (size_t)(leaf + 1 - path) + sizeof("plugin.json") > 1024) return 0;
    wcscpy(leaf + 1, L"plugin.json");
    return bundle_plain_path(path);
}
#else
static int v3mf_has_bundle(void) { return 0; }
static int v3mf_bundle_id(const char *id) { (void)id; return 0; }
static inline const wchar_t *v3mf_bundle_root(const wchar_t *game_dir) { (void)game_dir; return NULL; }
static int v3mf_bundled_plugin(const wchar_t *game_dir, const wchar_t *dll,
                               const V3mfPeInspectResult *pe, const char *json_sha256) {
    (void)game_dir; (void)dll; (void)pe; (void)json_sha256;
    return 0;
}
#endif
#endif
