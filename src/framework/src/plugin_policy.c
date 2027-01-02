/* SPDX-License-Identifier: MIT */
#include "plugin_policy.h"
#include "pe_inspect.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifndef V3MF_CAP_CONFIG
#define V3MF_CAP_CONFIG (1u << 7)
#endif

/* Keep the ASCII-only fold in sync with the manager's _path_key. */
void v3mf_policy_key(V3mfPolicy *policy, const wchar_t *file) {
    wchar_t full[1024];
    DWORD n = GetFullPathNameW(file, 1024, full, NULL);
    if (!n || n >= 1024) return;
    for (DWORD i = 0; i < n; ++i) {
        if (full[i] == L'/') full[i] = L'\\';
        if (full[i] >= L'A' && full[i] <= L'Z') full[i] += L'a' - L'A';
    }
    v3mf_sha256_bytes(full, n * sizeof(*full), policy->path_key);
}

/* All file names consist entirely of locally calculated hex digests. */
static int path_for(wchar_t *out, const wchar_t *dir, const char *key, const char *sha,
                    const wchar_t *suffix) {
    if (wcslen(dir) + 84 >= 1024 || strlen(key) != 64 || (sha && strlen(sha) != 64)) return 0;
    /* Keep guard names as short as the grant. A pair of full hex strings can
     * exceed MAX_PATH even when Windows can open the grant and DLL. */
    char identity[65];
    if (sha) {
        char pair[130];
        snprintf(pair, sizeof(pair), "%s-%s", key, sha);
        v3mf_sha256_bytes(pair, 129, identity);
        key = identity;
    }
    int n = swprintf(out, 1024, L"%lstrust\\%hs.%ls", dir, key, suffix);
    return n > 0 && n < 1024;
}

static int exists_or_inaccessible(const wchar_t *path) {
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return 1;
    DWORD code = GetLastError();
    return code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND;
}

const char *v3mf_policy_check(V3mfPolicy *p, const wchar_t *dir, const char *source,
                              const char *id, const char *sha, const char *build) {
    p->granted = 0;
    if (p->requested & ~V3MF_CAP_VALID) return "invalid_capabilities";
    if (!*id || strpbrk(id, "\t\r\n") || !*p->path_key || strlen(sha) != 64) return "trust_invalid";
    if (!build[0] || !strcmp(build, "00000000-00000000") || !strcmp(build, "00000000-0"))
        return "unknown_build";
    wchar_t path[1024];
    if (!path_for(path, dir, p->path_key, sha, L"fault")) return "trust_invalid";
    if (exists_or_inaccessible(path)) return "quarantined";
    if (!path_for(path, dir, p->path_key, sha, L"pending")) return "trust_invalid";
    if (exists_or_inaccessible(path)) return "quarantined";
    if (p->bundled && (p->requested & ~V3MF_CAP_CONFIG) == 0) {
        p->granted = p->requested;
        return NULL;
    }
    if (!path_for(path, dir, p->path_key, NULL, L"allow")) return "trust_invalid";
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ? "untrusted" : "trust_invalid";
    }
    char record[512], expected[512];
    DWORD size = 0;
    BOOL ok = ReadFile(file, record, sizeof(record), &size, NULL);
    CloseHandle(file);
    if (!ok || size < 3 || size == sizeof(record) || memchr(record, 0, size) || record[size-1] != '\n')
        return "trust_invalid";
    /* Exactly one canonical record. No wildcards, trailing data or extra grant bits. */
    unsigned granted = 0;
    /* %02x keeps legacy grants byte-for-byte. Bit 8 needs a third digit. */
    DWORD start = size - 3;
    if (start && record[start - 1] == '1') --start;
    if (!start || record[start - 1] != '\t') return "trust_invalid";
    for (DWORD i = start; i < size-1; ++i) {
        const char *hex = "0123456789abcdef";
        const char *digit = strchr(hex, record[i]);
        if (!digit) return "trust_invalid";
        granted = granted * 16 + (unsigned)(digit - hex);
    }
    int n = snprintf(expected, sizeof(expected), "V3MF1\t%s\t%s\t%s\t%s\t%s\t%02x\t%02x\n",
                     p->path_key, source, id, sha, build, (unsigned)p->requested, granted);
    if (n < 0 || (DWORD)n != size || memcmp(record, expected, size)) return "trust_changed";
    if ((granted & ~p->requested) != 0) return "trust_invalid";
    /* A DLL can import graphics libraries before its entry point runs. */
    if ((p->requested & V3MF_CAP_GFX) && !(granted & V3MF_CAP_GFX)) return "gfx_not_granted";
    p->granted = granted;
    return NULL;
}

/* Keep a non-deletable marker open across DllMain and plugin initialization.
 * A process termination closes the handle but leaves the marker on disk. */
HANDLE v3mf_policy_begin(const wchar_t *dir, const char *key, const char *sha) {
    wchar_t path[1024];
    if (!path_for(path, dir, key, sha, L"pending")) return INVALID_HANDLE_VALUE;
    /* A fresh bundled install has no user grants yet. */
    wchar_t *leaf = wcsrchr(path, L'\\');
    *leaf = 0;
    if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return INVALID_HANDLE_VALUE;
    DWORD attrs = GetFileAttributesW(path);
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        return INVALID_HANDLE_VALUE;
    *leaf = L'\\';
    return CreateFileW(path, DELETE | GENERIC_WRITE, FILE_SHARE_READ, NULL,
                       CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
}

void v3mf_policy_end(HANDLE guard) {
    FILE_DISPOSITION_INFO remove = {TRUE};
    SetFileInformationByHandle(guard, FileDispositionInfo, &remove, sizeof(remove));
    CloseHandle(guard);
}

int v3mf_policy_fault(const wchar_t *dir, const char *key, const char *sha,
                      const char *stage, uint32_t code) {
    wchar_t path[1024];
    if (!path_for(path, dir, key, sha, L"fault")) return 0;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_EXISTS;
    char record[96];
    int n = snprintf(record, sizeof(record), "%s\t%08x\n", stage, (unsigned)code);
    DWORD written = 0;
    int ok = n > 0 && (size_t)n < sizeof(record) &&
             WriteFile(file, record, (DWORD)n, &written, NULL) && written == (DWORD)n;
    CloseHandle(file);
    return ok;
}
