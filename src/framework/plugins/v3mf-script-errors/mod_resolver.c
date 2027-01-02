/* SPDX-License-Identifier: MIT
 * Resolve game-relative files against local directories in the selected
 * playset. A disk match is a candidate, never proof of engine precedence.
 */
#include "errors.h"
#include <stdlib.h>
#include <wchar.h>

static wchar_t *read_json(const wchar_t *dir, const wchar_t *name, DWORD limit) {
    wchar_t path[SE_PATH];
    if (!se_join(path, dir, name) || !se_local_path(path, 0)) return NULL;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    BY_HANDLE_FILE_INFORMATION st;
    DWORD n = 0;
    char *buf = NULL;
    if (GetFileInformationByHandle(h, &st) && !st.nFileSizeHigh && st.nFileSizeLow <= limit &&
        !(st.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))) {
        buf = malloc(st.nFileSizeLow + 1);
        if (buf && (!ReadFile(h, buf, st.nFileSizeLow, &n, NULL) || n != st.nFileSizeLow || memchr(buf, 0, n))) {
            free(buf);
            buf = NULL;
        }
    }
    CloseHandle(h);
    if (!buf) return NULL;
    buf[n] = 0;
    wchar_t *out = malloc((n+1) * sizeof(wchar_t));
    if (out && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, buf, -1, out, (int)n+1)) {
        free(out);
        out = NULL;
    }
    free(buf);
    return out;
}

/* Minimal JSON cursor for the two launcher files. Only read direct members
 * of the requested object, never match a path in a nested object or string. */
static const wchar_t *ws(const wchar_t *p) {
    return p + wcsspn(p, L" \t\r\n");
}

static const wchar_t *string_value(const wchar_t *p, wchar_t *out, size_t cap) {
    if (*p != '"') return NULL;
    size_t n = 0;
    for (++p; *p && *p != '"'; ) {
        wchar_t ch = *p++;
        if (ch < 32) return NULL;
        if (ch == '\\') {
            ch = *p++;
            if (ch == 'u') {
                unsigned code = 0;
                const wchar_t *hex = L"0123456789abcdefABCDEF";
                for (int j = 0; j < 4; ++j) {
                    if (!*p) return NULL;
                    const wchar_t *d = wcschr(hex, *p++);
                    if (!d) return NULL;
                    unsigned value = (unsigned)(d-hex);
                    code = code * 16 + (value > 15 ? value-6 : value);
                }
                ch = (wchar_t)code;
            } else if (!ch || !wcschr(L"\"\\/bfnrt", ch)) return NULL;
            else if (wcschr(L"bfnrt", ch)) ch = '\n';
        }
        if (out) {
            if (n+1 >= cap || ch < 32) return NULL;
            out[n++] = ch;
        }
    }
    if (*p != '"') return NULL;
    if (out) out[n] = 0;
    return p+1;
}

static const wchar_t *skip_value(const wchar_t *p, unsigned depth) {
    if (depth > 24) return NULL;
    if (*p == '"') return string_value(p, NULL, 0);
    if (*p == '[' || *p == '{') {
        wchar_t end = *p == '[' ? ']' : '}';
        p = ws(p+1);
        if (*p == end) return p+1;
        for (;;) {
            if (end == '}') {
                p = string_value(p, NULL, 0);
                if (!p || *(p=ws(p)) != ':') return NULL;
                p = ws(p+1);
            }
            p = skip_value(p, depth+1);
            if (!p) return NULL;
            p = ws(p);
            if (*p == end) return p+1;
            if (*p != ',') return NULL;
            p = ws(p+1);
        }
    }
    size_t n = wcscspn(p, L" \t\r\n,]}");
    if (!n) return NULL;
    if ((n==4 && (!wcsncmp(p,L"true",4) || !wcsncmp(p,L"null",4))) ||
        (n==5 && !wcsncmp(p,L"false",5))) return p+n;
    return wcsspn(p, L"0123456789+-.eE") == n ? p+n : NULL;
}

static const wchar_t *member(const wchar_t *p, const wchar_t *name) {
    if (*p != '{') return NULL;
    for (p = ws(p+1); *p == '"'; p = ws(p+1)) {
        wchar_t key[96];
        p = string_value(p, key, 96);
        if (!p || *(p=ws(p)) != ':') break;
        p = ws(p+1);
        if (!wcscmp(name, key)) return p;
        p = skip_value(p, 1);
        if (!p || *(p=ws(p)) != ',') break;
    }
    return NULL;
}

static const wchar_t *document(const wchar_t *text) {
    if (!text) return NULL;
    const wchar_t *p = ws(text + (text[0] == 0xfeff));
    const wchar_t *end = skip_value(p, 0);
    return end && !*ws(end) ? p : NULL;
}

static void add_root(SeMods *m, const wchar_t *user, const wchar_t *value) {
    if (*value == '{') {
        const wchar_t *enabled = member(value, L"enabled");
        if (enabled && wcsncmp(enabled, L"true", 4) && !(*enabled == '1' && wcschr(L",} \t\r\n",enabled[1]))) return;
        value = member(value, L"path");
    }
    wchar_t dir[SE_PATH], abs[SE_PATH];
    if (!value || !string_value(value, dir, SE_PATH) || !*dir || m->count >= SE_ROOTS) {
        m->partial = 1;
        return;
    }
    for (wchar_t *p = dir; *p; ++p) if (*p == '/') *p = '\\';
    size_t n = wcslen(dir);
    if (dir[n-1] == '\\') dir[--n] = 0;
    if (!n || dir[0] == '\\' || (dir[1] != ':' && !se_join(abs, user, dir))) {
        m->partial = 1;
        return;
    }
    const wchar_t *full = dir[1] == ':' ? dir : abs;
    if (!se_local_path(full, 0) || !(GetFileAttributesW(full) & FILE_ATTRIBUTE_DIRECTORY)) {
        m->partial = 1;
        return;
    }
    for (uint32_t i = 0; i < m->count; ++i) if (!_wcsicmp(m->roots[i].dir, full)) return;
    SeRoot *r = &m->roots[m->count++];
    wcscpy(r->dir, full);
    wchar_t *text = read_json(full, L".metadata\\metadata.json", 512u * 1024u);
    const wchar_t *obj = document(text);
    const wchar_t *name = obj ? member(obj, L"name") : NULL;
    r->uncertain = !obj;
    const wchar_t *data = obj ? member(obj, L"game_custom_data") : NULL;
    if ((obj && (member(obj, L"replace_path") || member(obj, L"replace_paths"))) ||
        (data && (member(data, L"replace_path") || member(data, L"replace_paths"))))
        m->replacement = 1;
    wchar_t label[192];
    if (!name || !string_value(name, label, 192) || !*label ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, label, -1, r->label, sizeof(r->label), NULL, NULL))
        snprintf(r->label, sizeof(r->label), "Mod #%u", m->count-1);
    free(text);
}

void se_load_mods(SeMods *m, const wchar_t *user, const wchar_t *binaries) {
    memset(m, 0, sizeof(*m));
    m->count = m->next_file = 1;
    wchar_t tmp[SE_PATH];
    DWORD len = se_join(tmp, binaries, L"..\\game") ?
        GetFullPathNameW(tmp, SE_PATH, m->roots[0].dir, NULL) : 0;
    if (!len || len >= SE_PATH || !se_local_path(m->roots[0].dir, 0)) {
        m->roots[0].dir[0] = 0;
        m->partial = 1;
    }
    strcpy(m->roots[0].label, "游戏目录");
    wchar_t *text = read_json(user, L"content_load.json", 8u * 1024u * 1024u);
    const wchar_t *obj = document(text);
    const wchar_t *p = obj ? member(obj, L"enabledMods") : NULL;
    if (!p || *p != '[') m->partial = 1;
    else for (p = ws(p+1); *p != ']'; p = ws(p+1)) {
        add_root(m, user, p);
        p = skip_value(p, 1);
        if (!p || *(p=ws(p)) != ',') break;
    }
    free(text);
}

/* Each distinct virtual file is tested once per root. Bound the number of
 * probes so a large playset cannot monopolize a framework worker. */
void se_resolve(SeMods *m, SeStore *s, unsigned probes) {
    if (!m->count) return;
    while (m->next_file <= s->files && probes) {
        SeFile *f = &s->paths[m->next_file];
        wchar_t path[SE_PATH], rel[SE_PATH];
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, f->name, -1, rel, SE_PATH)) {
            for (; m->next_root < m->count; ++m->next_root) {
                if (!probes) return;
                --probes;
                if (!se_join(path, m->roots[m->next_root].dir, rel) || !se_local_path(path, 0)) continue;
                DWORD a = GetFileAttributesW(path);
                if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) continue;
                f->matches[m->next_root/32] |= 1u << (m->next_root%32);
                ++f->hits;
            }
        }
        f->resolved = 1;
        ++m->next_file;
        m->next_root = 0;
    }
}
