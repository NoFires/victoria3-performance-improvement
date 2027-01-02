/* SPDX-License-Identifier: MIT
 * A transaction edits the last matching key like v3mf_ini_get_str. Preserve
 * unrelated sections, comments, BOM, quoting and existing line endings.
 */
#ifndef V3MF_CONFIG_FILE_H
#define V3MF_CONFIG_FILE_H
#include "v3mf_ini.h"
#include <stdio.h>
#include <wchar.h>

enum { CFG_INI_MAX = 512 * 1024 };
typedef struct { char *text; size_t length; int missing; } CfgFile;

static int cfg_clone(CfgFile *file, const char *ini, size_t n) {
    if (n > CFG_INI_MAX || (n && (!ini || memchr(ini, 0, n)))) return 0;
    file->missing = !ini;
    file->text = malloc(n + 1);
    if (!file->text) return 0;
    if (n) memcpy(file->text, ini, n);
    file->text[n] = 0;
    file->length = n;
    return 1;
}

static int cfg_splice(CfgFile *file, size_t start, size_t end, const char *value) {
    size_t n = strlen(value), next = file->length - (end-start) + n;
    if (next > CFG_INI_MAX) return 0;
    char *p = file->text;
    if (next > file->length) {
        p = realloc(p, next + 1);
        if (!p) return 0;
        file->text = p;
    }
    memmove(p + start + n, p + end, file->length - end + 1);
    memcpy(p + start, value, n);
    file->length = next;
    return 1;
}

static int cfg_space(char c) { return c == ' ' || c == '\t'; }

static int cfg_edit(CfgFile *file, const char *section, const char *key, const char *value) {
    const char *s = file->text;
    size_t n = file->length, at = SIZE_MAX, end = 0, insert = SIZE_MAX;
    int inside = 0;
    for (size_t pos = n >= 3 && !memcmp(s, "\xef\xbb\xbf", 3) ? 3 : 0; pos < n;) {
        size_t a = pos;
        while (pos < n && s[pos] != '\n') ++pos;
        size_t b = pos;
        if (pos < n) ++pos;
        if (b > a && s[b-1] == '\r') --b;
        while (a < b && cfg_space(s[a])) ++a;
        while (b > a && cfg_space(s[b-1])) --b;
        if (a == b || s[a] == ';' || s[a] == '#') continue;
        if (s[a] == '[') {
            size_t e = ++a;
            while (e < b && s[e] != ']') ++e;
            if (e == b) continue;
            while (a < e && cfg_space(s[a])) ++a;
            while (e > a && cfg_space(s[e-1])) --e;
            inside = v3mf_ascii_ieq_n(s+a, e-a, section, strlen(section));
            if (inside) insert = pos;
            continue;
        }
        if (!inside) continue;
        insert = pos;
        size_t eq = a;
        while (eq < b && s[eq] != '=') ++eq;
        if (eq == b) continue;
        size_t k = eq;
        while (k > a && cfg_space(s[k-1])) --k;
        if (!v3mf_ascii_ieq_n(s+a, k-a, key, strlen(key))) continue;
        at = eq+1;
        while (at < b && cfg_space(s[at])) ++at;
        end = at;
        if (at < b && (s[at] == '"' || s[at] == '\'')) {
            char quote = s[at++];
            end = at;
            while (end < b && s[end] != quote) ++end;
            if (end == b) return 0;
        } else {
            while (end < b && !((s[end] == ';' || s[end] == '#') &&
                   (end == at || cfg_space(s[end-1])))) ++end;
            while (end > at && cfg_space(s[end-1])) --end;
        }
    }
    char line[1024];
    if (at != SIZE_MAX) {
        if (at == end && at < n && (s[at] == ';' || s[at] == '#')) {
            int len = snprintf(line, sizeof(line), "%s ", value);
            if (len < 0 || (size_t)len >= sizeof(line)) return 0;
            value = line;
        }
        return cfg_splice(file, at, end, value);
    }
    const char *nl = strstr(s, "\r\n") ? "\r\n" : "\n";
    int missing = insert == SIZE_MAX;
    if (missing) insert = n;
    const char *sep = insert && s[insert-1] != '\n' ? nl : "";
    int len = missing ? snprintf(line, sizeof(line), "%s[%s]%s%s=%s%s", sep, section, nl, key, value, nl)
                      : snprintf(line, sizeof(line), "%s%s=%s%s", sep, key, value, nl);
    return len > 0 && (size_t)len < sizeof(line) && cfg_splice(file, insert, insert, line);
}

/* Exclude writers while comparing the snapshot and preparing the update.
 * Windows requires the destination handle closed before MoveFileEx. */
static int cfg_store(const wchar_t *root, const CfgFile *before, const CfgFile *after) {
    wchar_t path[2048], tmp[2048];
    if (!root || !*root || wcslen(root) > 1800) return V3MF_CONFIG_EIO;
    swprintf(path, 2048, L"%lsframework.ini", root);
    swprintf(tmp, 2048, L"%ls.%lu.%llu.tmp", path, GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    HANDLE f = INVALID_HANDLE_VALUE;
    int rc = V3MF_CONFIG_EIO;
    DWORD got;
    if (!before->missing) {
        f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (f == INVALID_HANDLE_VALUE) return V3MF_CONFIG_EIO;
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(f, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                                      FILE_ATTRIBUTE_READONLY))) goto done;
        rc = V3MF_CONFIG_ECONFLICT;
        if (info.nFileSizeHigh || info.nFileSizeLow != before->length) goto done;
        char buf[4096];
        for (size_t i = 0; i < before->length;) {
            DWORD count = (DWORD)(before->length - i);
            if (count > sizeof(buf)) count = sizeof(buf);
            if (!ReadFile(f, buf, count, &got, NULL) || got != count || memcmp(buf, before->text+i, count))
                goto done;
            i += count;
        }
    }
    rc = V3MF_CONFIG_EIO;
    HANDLE out = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) goto done;
    int ok = WriteFile(out, after->text, (DWORD)after->length, &got, NULL) &&
             got == after->length && FlushFileBuffers(out);
    if (!CloseHandle(out)) ok = 0;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    f = INVALID_HANDLE_VALUE;
    /* First save must never replace a file created since the initial scan. */
    DWORD flags = MOVEFILE_WRITE_THROUGH | (before->missing ? 0 : MOVEFILE_REPLACE_EXISTING);
    if (ok && MoveFileExW(tmp, path, flags))
        rc = V3MF_OK;
    else {
        DWORD error = GetLastError();
        if (ok && before->missing && (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS))
            rc = V3MF_CONFIG_ECONFLICT;
        DeleteFileW(tmp);
    }
done:
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    return rc;
}
#endif
