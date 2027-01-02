/* SPDX-License-Identifier: MIT
 * Parse -userdir from a Windows process command line using MSVC UCRT
 * argv quoting rules without adding a shell32.dll import to V3ModFramework.dll.
 */
#ifndef V3MF_HOST_CMDLINE_H
#define V3MF_HOST_CMDLINE_H

#include <stddef.h>
#include <wchar.h>

static int v3mf_cmdline_ieq_ascii_n(const wchar_t *a, const wchar_t *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        wchar_t ca = a[i];
        wchar_t cb = b[i];
        if (ca >= L'A' && ca <= L'Z') ca = (wchar_t)(ca + (L'a' - L'A'));
        if (cb >= L'A' && cb <= L'Z') cb = (wchar_t)(cb + (L'a' - L'A'));
        if (ca != cb) return 0;
    }
    return 1;
}

static const wchar_t *v3mf_cmdline_skip_argv0(const wchar_t *p) {
    while (*p == L' ' || *p == L'\t') ++p;
    if (!*p) return p;
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"') ++p;
        if (*p == L'"') ++p;
    } else {
        while (*p && *p != L' ' && *p != L'\t') ++p;
    }
    return p;
}

static int v3mf_cmdline_next_arg(const wchar_t **cursor, wchar_t *buf, size_t cap,
                                 size_t *out_len, int *out_overflow) {
    const wchar_t *p = *cursor;
    while (*p == L' ' || *p == L'\t') ++p;
    if (!*p) {
        *cursor = p;
        return 0;
    }

    size_t n = 0;
    int overflow = 0;
    int in_quote = 0;
    while (*p) {
        if (!in_quote && (*p == L' ' || *p == L'\t')) break;
        if (*p == L'\\') {
            size_t bs = 0;
            while (*p == L'\\') {
                ++bs;
                ++p;
            }
            if (*p == L'"') {
                size_t emit = bs / 2;
                for (size_t i = 0; i < emit; ++i) {
                    if (n + 1 < cap) buf[n++] = L'\\';
                    else overflow = 1;
                }
                if ((bs & 1u) != 0u) {
                    if (n + 1 < cap) buf[n++] = L'"';
                    else overflow = 1;
                    ++p;
                } else if (in_quote && p[1] == L'"') {
                    if (n + 1 < cap) buf[n++] = L'"';
                    else overflow = 1;
                    p += 2;
                } else {
                    in_quote = !in_quote;
                    ++p;
                }
            } else {
                for (size_t i = 0; i < bs; ++i) {
                    if (n + 1 < cap) buf[n++] = L'\\';
                    else overflow = 1;
                }
            }
        } else if (*p == L'"') {
            if (in_quote && p[1] == L'"') {
                if (n + 1 < cap) buf[n++] = L'"';
                else overflow = 1;
                p += 2;
            } else {
                in_quote = !in_quote;
                ++p;
            }
        } else {
            if (n + 1 < cap) buf[n++] = *p;
            else overflow = 1;
            ++p;
        }
    }

    if (cap > 0) buf[n] = L'\0';
    *cursor = p;
    *out_len = n;
    *out_overflow = overflow;
    return 1;
}

static int v3mf_cmdline_looks_like_flag(const wchar_t *tok) {
    if (tok[0] != L'-' || tok[1] == L'\0') return 0;
    for (const wchar_t *p = tok + 1; *p && *p != L'='; ++p) {
        if (*p == L'\\' || *p == L'/') return 0;
    }
    return 1;
}

static int v3mf_parse_userdir_cmdline_w(const wchar_t *cmd, wchar_t *out, size_t cap) {
    if (!cmd || !out || cap < 2) return 0;
    out[0] = L'\0';

    wchar_t tok[2048];
    const wchar_t *p = v3mf_cmdline_skip_argv0(cmd);
    size_t len = 0;
    int overflow = 0;
    int expect_value = 0;
    int found = 0;

    while (v3mf_cmdline_next_arg(&p, tok, sizeof(tok) / sizeof(tok[0]), &len, &overflow)) {
        if (expect_value) {
            expect_value = 0;
            if (!overflow && len > 0 && !v3mf_cmdline_looks_like_flag(tok)) {
                if (len < cap) {
                    wmemcpy(out, tok, len + 1);
                    found = 1;
                } else {
                    out[0] = L'\0';
                    found = 0;
                }
                continue;
            }
            if (overflow) {
                out[0] = L'\0';
                found = 0;
                continue;
            }
        }

        if (overflow) {
            if (len >= 9 && v3mf_cmdline_ieq_ascii_n(tok, L"-userdir=", 9)) {
                out[0] = L'\0';
                found = 0;
            }
            continue;
        }
        if (len >= 9 && v3mf_cmdline_ieq_ascii_n(tok, L"-userdir=", 9)) {
            size_t vlen = len - 9;
            if (vlen > 0) {
                if (vlen < cap) {
                    wmemcpy(out, tok + 9, vlen + 1);
                    found = 1;
                } else {
                    out[0] = L'\0';
                    found = 0;
                }
            }
        } else if (len == 8 && v3mf_cmdline_ieq_ascii_n(tok, L"-userdir", 8)) {
            expect_value = 1;
        }
    }

    return found;
}

#endif
