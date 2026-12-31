/*
 * V3ModFramework - Clean-Room Standalone version.dll Proxy
 *
 * SPDX-License-Identifier: MIT
 *
 * Built with -DV3MF_BUILD_VERSION_PROXY=1 to produce standalone binaries/version.dll
 * exporting all 17 standard Windows version.dll entrypoints with TLS reentrancy
 * protection and optional chain_dll.txt / version_orig.dll secondary forwarding.
 *
 * Built with -DV3MF_BUILD_VERSION_PROXY=0 (default for v3mod_framework.dll) to
 * guarantee zero version.dll symbol exports when chained from V3Performance v0.5.4+.
 *
 * NOTE: Deliberately avoids #include <windows.h> / <winver.h> in proxy mode so
 * dllimport declarations never conflict with our dllexport definitions.
 */
#include "proxy_version.h"

#if !defined(V3MF_BUILD_VERSION_PROXY)
#define V3MF_BUILD_VERSION_PROXY 0
#endif

#if !V3MF_BUILD_VERSION_PROXY

int v3mf_proxy_is_enabled(void) {
    return 0;
}

#else /* V3MF_BUILD_VERSION_PROXY == 1 */

#include <stddef.h>
#include <stdint.h>

#define V3MF_VER_EXPORT __declspec(dllexport)
#define V3MF_API_IMPORT __declspec(dllimport)
#define V3MF_WINAPI     __stdcall

typedef void          *V3_HANDLE;
typedef void          *V3_HMODULE;
typedef int            V3_BOOL;
typedef uint32_t       V3_DWORD;
typedef unsigned int   V3_UINT;
typedef uint16_t       V3_WCHAR;
typedef void          *V3_LPVOID;
typedef const void    *V3_LPCVOID;
typedef const char    *V3_LPCSTR;
typedef char          *V3_LPSTR;
typedef const V3_WCHAR *V3_LPCWSTR;
typedef V3_WCHAR      *V3_LPWSTR;
typedef intptr_t       V3_FARPROC;

typedef struct V3_INIT_ONCE {
    void *Ptr;
} V3_INIT_ONCE;

#define V3_INIT_ONCE_STATIC_INIT { (void *)0 }
#define V3_TLS_OUT_OF_INDEXES    ((V3_DWORD)0xFFFFFFFFu)
#define V3_ERROR_MOD_NOT_FOUND   126u
#define V3_GET_MODULE_EX_FROM_ADDR 0x00000004u
#define V3_GET_MODULE_EX_UNCHANGED 0x00000002u
#define V3_GENERIC_READ          0x80000000u
#define V3_FILE_SHARE_READ       0x00000001u
#define V3_OPEN_EXISTING         3u
#define V3_FILE_ATTRIBUTE_NORMAL 0x00000080u
#define V3_INVALID_HANDLE        ((V3_HANDLE)(intptr_t)-1)
#define V3_INVALID_FILE_ATTRS    ((V3_DWORD)0xFFFFFFFFu)
#define V3_CP_UTF8               65001u

typedef V3_BOOL (V3MF_WINAPI *V3_PINIT_ONCE_FN)(V3_INIT_ONCE *InitOnce, V3_LPVOID Parameter, V3_LPVOID *Context);

V3MF_API_IMPORT V3_HMODULE V3MF_WINAPI LoadLibraryW(V3_LPCWSTR lpLibFileName);
V3MF_API_IMPORT V3_FARPROC V3MF_WINAPI GetProcAddress(V3_HMODULE hModule, V3_LPCSTR lpProcName);
V3MF_API_IMPORT V3_UINT    V3MF_WINAPI GetSystemDirectoryW(V3_LPWSTR lpBuffer, V3_UINT uSize);
V3MF_API_IMPORT V3_BOOL    V3MF_WINAPI GetModuleHandleExW(V3_DWORD dwFlags, V3_LPCWSTR lpModuleName, V3_HMODULE *phModule);
V3MF_API_IMPORT V3_DWORD   V3MF_WINAPI GetModuleFileNameW(V3_HMODULE hModule, V3_LPWSTR lpFilename, V3_DWORD nSize);
V3MF_API_IMPORT void       V3MF_WINAPI SetLastError(V3_DWORD dwErrCode);
V3MF_API_IMPORT V3_DWORD   V3MF_WINAPI GetLastError(void);
V3MF_API_IMPORT V3_BOOL    V3MF_WINAPI InitOnceExecuteOnce(V3_INIT_ONCE *InitOnce, V3_PINIT_ONCE_FN InitFn, V3_LPVOID Parameter, V3_LPVOID *Context);
V3MF_API_IMPORT V3_DWORD   V3MF_WINAPI TlsAlloc(void);
V3MF_API_IMPORT V3_LPVOID  V3MF_WINAPI TlsGetValue(V3_DWORD dwTlsIndex);
V3MF_API_IMPORT V3_BOOL    V3MF_WINAPI TlsSetValue(V3_DWORD dwTlsIndex, V3_LPVOID lpTlsValue);
V3MF_API_IMPORT V3_HANDLE  V3MF_WINAPI CreateFileW(V3_LPCWSTR lpFileName, V3_DWORD dwDesiredAccess, V3_DWORD dwShareMode, V3_LPVOID lpSec, V3_DWORD dwCreation, V3_DWORD dwFlags, V3_HANDLE hTpl);
V3MF_API_IMPORT V3_BOOL    V3MF_WINAPI ReadFile(V3_HANDLE hFile, V3_LPVOID lpBuffer, V3_DWORD nBytesToRead, V3_DWORD *lpBytesRead, V3_LPVOID lpOverlapped);
V3MF_API_IMPORT V3_BOOL    V3MF_WINAPI CloseHandle(V3_HANDLE hObject);
V3MF_API_IMPORT V3_DWORD   V3MF_WINAPI GetFileAttributesW(V3_LPCWSTR lpFileName);
V3MF_API_IMPORT int        V3MF_WINAPI MultiByteToWideChar(V3_UINT CodePage, V3_DWORD dwFlags, V3_LPCSTR lpMultiByteStr, int cbMultiByte, V3_LPWSTR lpWideCharStr, int cchWideChar);

/* Function pointer types for the 17 standard version.dll exports */
typedef V3_BOOL  (V3MF_WINAPI *fn_GetFileVersionInfoA)(V3_LPCSTR, V3_DWORD, V3_DWORD, V3_LPVOID);
typedef V3_BOOL  (V3MF_WINAPI *fn_GetFileVersionInfoW)(V3_LPCWSTR, V3_DWORD, V3_DWORD, V3_LPVOID);
typedef V3_BOOL  (V3MF_WINAPI *fn_GetFileVersionInfoByHandle)(int, V3_HANDLE, V3_LPVOID *, V3_UINT *);
typedef V3_BOOL  (V3MF_WINAPI *fn_GetFileVersionInfoExA)(V3_DWORD, V3_LPCSTR, V3_DWORD, V3_DWORD, V3_LPVOID);
typedef V3_BOOL  (V3MF_WINAPI *fn_GetFileVersionInfoExW)(V3_DWORD, V3_LPCWSTR, V3_DWORD, V3_DWORD, V3_LPVOID);
typedef V3_DWORD (V3MF_WINAPI *fn_GetFileVersionInfoSizeA)(V3_LPCSTR, V3_DWORD *);
typedef V3_DWORD (V3MF_WINAPI *fn_GetFileVersionInfoSizeW)(V3_LPCWSTR, V3_DWORD *);
typedef V3_DWORD (V3MF_WINAPI *fn_GetFileVersionInfoSizeExA)(V3_DWORD, V3_LPCSTR, V3_DWORD *);
typedef V3_DWORD (V3MF_WINAPI *fn_GetFileVersionInfoSizeExW)(V3_DWORD, V3_LPCWSTR, V3_DWORD *);
typedef V3_DWORD (V3MF_WINAPI *fn_VerFindFileA)(V3_DWORD, V3_LPSTR, V3_LPSTR, V3_LPSTR, V3_LPSTR, V3_UINT *, V3_LPSTR, V3_UINT *);
typedef V3_DWORD (V3MF_WINAPI *fn_VerFindFileW)(V3_DWORD, V3_LPWSTR, V3_LPWSTR, V3_LPWSTR, V3_LPWSTR, V3_UINT *, V3_LPWSTR, V3_UINT *);
typedef V3_DWORD (V3MF_WINAPI *fn_VerInstallFileA)(V3_DWORD, V3_LPSTR, V3_LPSTR, V3_LPSTR, V3_LPSTR, V3_LPSTR, V3_LPSTR, V3_UINT *);
typedef V3_DWORD (V3MF_WINAPI *fn_VerInstallFileW)(V3_DWORD, V3_LPWSTR, V3_LPWSTR, V3_LPWSTR, V3_LPWSTR, V3_LPWSTR, V3_LPWSTR, V3_UINT *);
typedef V3_DWORD (V3MF_WINAPI *fn_VerLanguageNameA)(V3_DWORD, V3_LPSTR, V3_DWORD);
typedef V3_DWORD (V3MF_WINAPI *fn_VerLanguageNameW)(V3_DWORD, V3_LPWSTR, V3_DWORD);
typedef V3_BOOL  (V3MF_WINAPI *fn_VerQueryValueA)(V3_LPCVOID, V3_LPCSTR, V3_LPVOID *, V3_UINT *);
typedef V3_BOOL  (V3MF_WINAPI *fn_VerQueryValueW)(V3_LPCVOID, V3_LPCWSTR, V3_LPVOID *, V3_UINT *);

typedef struct V3VersionTable {
    fn_GetFileVersionInfoA        pGetFileVersionInfoA;
    fn_GetFileVersionInfoW        pGetFileVersionInfoW;
    fn_GetFileVersionInfoByHandle pGetFileVersionInfoByHandle;
    fn_GetFileVersionInfoExA      pGetFileVersionInfoExA;
    fn_GetFileVersionInfoExW      pGetFileVersionInfoExW;
    fn_GetFileVersionInfoSizeA    pGetFileVersionInfoSizeA;
    fn_GetFileVersionInfoSizeW    pGetFileVersionInfoSizeW;
    fn_GetFileVersionInfoSizeExA  pGetFileVersionInfoSizeExA;
    fn_GetFileVersionInfoSizeExW  pGetFileVersionInfoSizeExW;
    fn_VerFindFileA               pVerFindFileA;
    fn_VerFindFileW               pVerFindFileW;
    fn_VerInstallFileA            pVerInstallFileA;
    fn_VerInstallFileW            pVerInstallFileW;
    fn_VerLanguageNameA           pVerLanguageNameA;
    fn_VerLanguageNameW           pVerLanguageNameW;
    fn_VerQueryValueA             pVerQueryValueA;
    fn_VerQueryValueW             pVerQueryValueW;
} V3VersionTable;

static V3_INIT_ONCE   g_ver_once = V3_INIT_ONCE_STATIC_INIT;
static V3_DWORD       g_ver_tls_reentry = V3_TLS_OUT_OF_INDEXES;
static V3_HMODULE     g_sys_version = (V3_HMODULE)0;
static V3_HMODULE     g_fwd_version = (V3_HMODULE)0;
static V3VersionTable g_sys_tbl;
static V3VersionTable g_fwd_tbl;

static size_t v3w_len(const V3_WCHAR *s) {
    size_t n = 0;
    if (!s) return 0;
    while (s[n] != 0) ++n;
    return n;
}

static void v3w_copy(V3_WCHAR *dst, size_t cap, const V3_WCHAR *src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] != 0 && i + 1 < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = 0;
}

static void v3w_append(V3_WCHAR *dst, size_t cap, const V3_WCHAR *src) {
    if (!dst || cap == 0 || !src) return;
    size_t len = v3w_len(dst);
    size_t i = 0;
    while (src[i] != 0 && len + i + 1 < cap) {
        dst[len + i] = src[i];
        ++i;
    }
    dst[len + i] = 0;
}

static V3_WCHAR v3w_tolower_ascii(V3_WCHAR c) {
    return (c >= 'A' && c <= 'Z') ? (V3_WCHAR)(c + ('a' - 'A')) : c;
}

static int v3w_ieq_ascii(const V3_WCHAR *a, const V3_WCHAR *b) {
    if (!a || !b) return a == b;
    size_t i = 0;
    while (a[i] != 0 && b[i] != 0) {
        if (v3w_tolower_ascii(a[i]) != v3w_tolower_ascii(b[i])) return 0;
        ++i;
    }
    return a[i] == b[i];
}

static const V3_WCHAR *v3w_basename(const V3_WCHAR *path) {
    if (!path) return (const V3_WCHAR *)L"";
    const V3_WCHAR *last = path;
    for (size_t i = 0; path[i] != 0; ++i) {
        if (path[i] == '\\' || path[i] == '/') last = path + i + 1;
    }
    return last;
}

static void v3_resolve_table(V3_HMODULE mod, V3VersionTable *tbl) {
    if (!mod || !tbl) return;
    tbl->pGetFileVersionInfoA        = (fn_GetFileVersionInfoA)GetProcAddress(mod, "GetFileVersionInfoA");
    tbl->pGetFileVersionInfoW        = (fn_GetFileVersionInfoW)GetProcAddress(mod, "GetFileVersionInfoW");
    tbl->pGetFileVersionInfoByHandle = (fn_GetFileVersionInfoByHandle)GetProcAddress(mod, "GetFileVersionInfoByHandle");
    tbl->pGetFileVersionInfoExA      = (fn_GetFileVersionInfoExA)GetProcAddress(mod, "GetFileVersionInfoExA");
    tbl->pGetFileVersionInfoExW      = (fn_GetFileVersionInfoExW)GetProcAddress(mod, "GetFileVersionInfoExW");
    tbl->pGetFileVersionInfoSizeA    = (fn_GetFileVersionInfoSizeA)GetProcAddress(mod, "GetFileVersionInfoSizeA");
    tbl->pGetFileVersionInfoSizeW    = (fn_GetFileVersionInfoSizeW)GetProcAddress(mod, "GetFileVersionInfoSizeW");
    tbl->pGetFileVersionInfoSizeExA  = (fn_GetFileVersionInfoSizeExA)GetProcAddress(mod, "GetFileVersionInfoSizeExA");
    tbl->pGetFileVersionInfoSizeExW  = (fn_GetFileVersionInfoSizeExW)GetProcAddress(mod, "GetFileVersionInfoSizeExW");
    tbl->pVerFindFileA               = (fn_VerFindFileA)GetProcAddress(mod, "VerFindFileA");
    tbl->pVerFindFileW               = (fn_VerFindFileW)GetProcAddress(mod, "VerFindFileW");
    tbl->pVerInstallFileA            = (fn_VerInstallFileA)GetProcAddress(mod, "VerInstallFileA");
    tbl->pVerInstallFileW            = (fn_VerInstallFileW)GetProcAddress(mod, "VerInstallFileW");
    tbl->pVerLanguageNameA           = (fn_VerLanguageNameA)GetProcAddress(mod, "VerLanguageNameA");
    tbl->pVerLanguageNameW           = (fn_VerLanguageNameW)GetProcAddress(mod, "VerLanguageNameW");
    tbl->pVerQueryValueA             = (fn_VerQueryValueA)GetProcAddress(mod, "VerQueryValueA");
    tbl->pVerQueryValueW             = (fn_VerQueryValueW)GetProcAddress(mod, "VerQueryValueW");
}

static int v3_is_forbidden_chain_target(const V3_WCHAR *self_path, const V3_WCHAR *candidate) {
    if (!candidate || candidate[0] == 0) return 1;
    if (self_path && v3w_ieq_ascii(self_path, candidate)) return 1;
    const V3_WCHAR *base = v3w_basename(candidate);
    if (v3w_ieq_ascii(base, (const V3_WCHAR *)L"version.dll")) return 1;
    return 0;
}

static int v3_try_load_candidate_utf8(const V3_WCHAR *self_path, const V3_WCHAR *self_dir, const char *utf8_name) {
    if (!utf8_name || utf8_name[0] == '\0') return 0;
    V3_WCHAR target_w[520];
    int n = MultiByteToWideChar(V3_CP_UTF8, 0, utf8_name, -1, target_w, 520);
    if (n <= 1) return 0;

    V3_WCHAR full_w[520];
    int is_abs = ((target_w[0] != 0 && target_w[1] == ':') ||
                  (target_w[0] == '\\' && target_w[1] == '\\'));
    if (is_abs) {
        v3w_copy(full_w, 520, target_w);
    } else {
        v3w_copy(full_w, 520, self_dir);
        v3w_append(full_w, 520, target_w);
    }
    if (v3_is_forbidden_chain_target(self_path, full_w)) return 0;
    if (GetFileAttributesW(full_w) == V3_INVALID_FILE_ATTRS) return 0;

    V3_HMODULE mod = LoadLibraryW(full_w);
    if (!mod) return 0;
    g_fwd_version = mod;
    v3_resolve_table(mod, &g_fwd_tbl);
    return 1;
}

static int v3_ascii_ieq_span(const char *a, size_t n, const char *lit) {
    size_t i = 0;
    for (; i < n && lit[i] != '\0'; ++i) {
        int ca = (unsigned char)a[i];
        int cb = (unsigned char)lit[i];
        if (ca >= 'A' && ca <= 'Z') ca += ('a' - 'A');
        if (cb >= 'A' && cb <= 'Z') cb += ('a' - 'A');
        if (ca != cb) return 0;
    }
    return (i == n && lit[i] == '\0');
}

static void v3_try_load_secondary_forwarder(const V3_WCHAR *self_path, const V3_WCHAR *self_dir) {
    /* 1. Check V3ModFramework\framework.ini [chain] next_dll = <filename> (written by v3mf_manager.py) */
    V3_WCHAR ini_cfg[520];
    v3w_copy(ini_cfg, 520, self_dir);
    v3w_append(ini_cfg, 520, (const V3_WCHAR *)L"V3ModFramework\\framework.ini");
    V3_HANDLE h_ini = CreateFileW(ini_cfg, V3_GENERIC_READ, V3_FILE_SHARE_READ, (V3_LPVOID)0,
                                  V3_OPEN_EXISTING, V3_FILE_ATTRIBUTE_NORMAL, (V3_HANDLE)0);
    if (h_ini != V3_INVALID_HANDLE) {
        char ibuf[4096];
        V3_DWORD igot = 0;
        V3_BOOL iok = ReadFile(h_ini, ibuf, (V3_DWORD)(sizeof(ibuf) - 1), &igot, (V3_LPVOID)0);
        CloseHandle(h_ini);
        if (iok && igot > 0) {
            ibuf[igot] = '\0';
            size_t ip = (igot >= 3 && (unsigned char)ibuf[0] == 0xEFu &&
                         (unsigned char)ibuf[1] == 0xBBu && (unsigned char)ibuf[2] == 0xBFu) ? 3u : 0u;
            int in_chain_sec = 0;
            while (ip < (size_t)igot) {
                size_t ls = ip;
                while (ip < (size_t)igot && ibuf[ip] != '\n') ++ip;
                size_t le = ip;
                if (ip < (size_t)igot && ibuf[ip] == '\n') ++ip;
                if (le > ls && ibuf[le - 1] == '\r') --le;
                while (ls < le && (ibuf[ls] == ' ' || ibuf[ls] == '\t')) ++ls;
                while (le > ls && (ibuf[le - 1] == ' ' || ibuf[le - 1] == '\t')) --le;
                if (ls >= le || ibuf[ls] == '#' || ibuf[ls] == ';') continue;
                if (ibuf[ls] == '[' && ibuf[le - 1] == ']') {
                    size_t ss = ls + 1, se = le - 1;
                    while (ss < se && (ibuf[ss] == ' ' || ibuf[ss] == '\t')) ++ss;
                    while (se > ss && (ibuf[se - 1] == ' ' || ibuf[se - 1] == '\t')) --se;
                    in_chain_sec = v3_ascii_ieq_span(ibuf + ss, se - ss, "chain");
                    continue;
                }
                if (!in_chain_sec) continue;
                size_t eq = ls;
                while (eq < le && ibuf[eq] != '=') ++eq;
                if (eq >= le) continue;
                size_t ke = eq;
                while (ke > ls && (ibuf[ke - 1] == ' ' || ibuf[ke - 1] == '\t')) --ke;
                if (!v3_ascii_ieq_span(ibuf + ls, ke - ls, "next_dll")) continue;
                size_t vs = eq + 1;
                while (vs < le && (ibuf[vs] == ' ' || ibuf[vs] == '\t')) ++vs;
                if (vs < le && (ibuf[vs] == '"' || ibuf[vs] == '\'')) {
                    char q = ibuf[vs++];
                    size_t qe = vs;
                    while (qe < le && ibuf[qe] != q) ++qe;
                    le = qe;
                }
                if (vs < le) {
                    ibuf[le] = '\0';
                    if (v3_try_load_candidate_utf8(self_path, self_dir, ibuf + vs)) {
                        return;
                    }
                }
                break;
            }
        }
    }

    /* 2. Try V3ModFramework\chain_dll.txt (first non-empty, non-comment UTF-8 line) */
    V3_WCHAR chain_cfg[520];
    v3w_copy(chain_cfg, 520, self_dir);
    v3w_append(chain_cfg, 520, (const V3_WCHAR *)L"V3ModFramework\\chain_dll.txt");
    V3_HANDLE h = CreateFileW(chain_cfg, V3_GENERIC_READ, V3_FILE_SHARE_READ, (V3_LPVOID)0,
                              V3_OPEN_EXISTING, V3_FILE_ATTRIBUTE_NORMAL, (V3_HANDLE)0);
    if (h != V3_INVALID_HANDLE) {
        char buf[1024];
        V3_DWORD got = 0;
        V3_BOOL ok = ReadFile(h, buf, (V3_DWORD)(sizeof(buf) - 1), &got, (V3_LPVOID)0);
        CloseHandle(h);
        if (ok && got > 0) {
            buf[got] = '\0';
            size_t pos = (got >= 3 && (unsigned char)buf[0] == 0xEFu &&
                          (unsigned char)buf[1] == 0xBBu && (unsigned char)buf[2] == 0xBFu) ? 3u : 0u;
            while (pos < (size_t)got) {
                size_t ls = pos;
                while (pos < (size_t)got && buf[pos] != '\n') ++pos;
                size_t le = pos;
                if (pos < (size_t)got && buf[pos] == '\n') ++pos;
                if (le > ls && buf[le - 1] == '\r') --le;
                while (ls < le && (buf[ls] == ' ' || buf[ls] == '\t')) ++ls;
                while (le > ls && (buf[le - 1] == ' ' || buf[le - 1] == '\t')) --le;
                if (ls >= le || buf[ls] == '#' || buf[ls] == ';') continue;
                buf[le] = '\0';
                if (v3_try_load_candidate_utf8(self_path, self_dir, buf + ls)) {
                    return;
                }
            }
        }
    }

    /* 3. Fallback to sibling version_orig.dll */
    V3_WCHAR orig_path[520];
    v3w_copy(orig_path, 520, self_dir);
    v3w_append(orig_path, 520, (const V3_WCHAR *)L"version_orig.dll");
    if (GetFileAttributesW(orig_path) != V3_INVALID_FILE_ATTRS &&
        !v3_is_forbidden_chain_target(self_path, orig_path)) {
        V3_HMODULE mod = LoadLibraryW(orig_path);
        if (mod) {
            g_fwd_version = mod;
            v3_resolve_table(mod, &g_fwd_tbl);
        }
    }
}

static V3_BOOL V3MF_WINAPI v3_ver_init_once_cb(V3_INIT_ONCE *once, V3_LPVOID param, V3_LPVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;

    if (g_ver_tls_reentry == V3_TLS_OUT_OF_INDEXES) {
        g_ver_tls_reentry = TlsAlloc();
    }

    V3_WCHAR sys_dir[520];
    V3_UINT len = GetSystemDirectoryW(sys_dir, 512);
    if (len > 0 && len < 490) {
        if (sys_dir[len - 1] != '\\') {
            sys_dir[len++] = '\\';
            sys_dir[len] = 0;
        }
        v3w_append(sys_dir, 520, (const V3_WCHAR *)L"version.dll");
        g_sys_version = LoadLibraryW(sys_dir);
        if (g_sys_version) {
            v3_resolve_table(g_sys_version, &g_sys_tbl);
        }
    }

    /* Optional secondary forwarder (TLS-guarded against reentrancy) */
    V3_HMODULE self_mod = (V3_HMODULE)0;
    if (GetModuleHandleExW(V3_GET_MODULE_EX_FROM_ADDR | V3_GET_MODULE_EX_UNCHANGED,
                           (V3_LPCWSTR)&v3_ver_init_once_cb, &self_mod) && self_mod) {
        V3_WCHAR self_path[520];
        V3_DWORD plen = GetModuleFileNameW(self_mod, self_path, 520);
        if (plen > 0 && plen < 520) {
            V3_WCHAR self_dir[520];
            v3w_copy(self_dir, 520, self_path);
            size_t slen = v3w_len(self_dir);
            while (slen > 0 && self_dir[slen - 1] != '\\' && self_dir[slen - 1] != '/') {
                --slen;
            }
            self_dir[slen] = 0;
            v3_try_load_secondary_forwarder(self_path, self_dir);
        }
    }

    return 1;
}

static void v3_ensure_init(void) {
    V3_DWORD saved = GetLastError();
    InitOnceExecuteOnce(&g_ver_once, v3_ver_init_once_cb, (V3_LPVOID)0, (V3_LPVOID *)0);
    SetLastError(saved);
}

static int v3_reentry_enter(void) {
    if (g_ver_tls_reentry == V3_TLS_OUT_OF_INDEXES) return 0;
    V3_DWORD saved = GetLastError();
    if (TlsGetValue(g_ver_tls_reentry) != (V3_LPVOID)0) {
        SetLastError(saved);
        return 0;
    }
    TlsSetValue(g_ver_tls_reentry, (V3_LPVOID)1);
    SetLastError(saved);
    return 1;
}

static void v3_reentry_leave(void) {
    if (g_ver_tls_reentry != V3_TLS_OUT_OF_INDEXES) {
        V3_DWORD saved = GetLastError();
        TlsSetValue(g_ver_tls_reentry, (V3_LPVOID)0);
        SetLastError(saved);
    }
}

int v3mf_proxy_is_enabled(void) {
    return 1;
}

/* ---- All 17 standard Windows version.dll exports ---- */

V3MF_VER_EXPORT V3_BOOL V3MF_WINAPI GetFileVersionInfoA(V3_LPCSTR fn, V3_DWORD h, V3_DWORD len, V3_LPVOID data) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoA && v3_reentry_enter()) {
        V3_BOOL r = g_fwd_tbl.pGetFileVersionInfoA(fn, h, len, data);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoA) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoA(fn, h, len, data);
}

V3MF_VER_EXPORT V3_BOOL V3MF_WINAPI GetFileVersionInfoW(V3_LPCWSTR fn, V3_DWORD h, V3_DWORD len, V3_LPVOID data) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoW && v3_reentry_enter()) {
        V3_BOOL r = g_fwd_tbl.pGetFileVersionInfoW(fn, h, len, data);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoW) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoW(fn, h, len, data);
}

V3MF_VER_EXPORT V3_BOOL V3MF_WINAPI GetFileVersionInfoByHandle(int flags, V3_HANDLE hf, V3_LPVOID *out, V3_UINT *olen) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoByHandle && v3_reentry_enter()) {
        V3_BOOL r = g_fwd_tbl.pGetFileVersionInfoByHandle(flags, hf, out, olen);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoByHandle) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoByHandle(flags, hf, out, olen);
}

V3MF_VER_EXPORT V3_BOOL V3MF_WINAPI GetFileVersionInfoExA(V3_DWORD flags, V3_LPCSTR fn, V3_DWORD h, V3_DWORD len, V3_LPVOID data) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoExA && v3_reentry_enter()) {
        V3_BOOL r = g_fwd_tbl.pGetFileVersionInfoExA(flags, fn, h, len, data);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoExA) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoExA(flags, fn, h, len, data);
}

V3MF_VER_EXPORT V3_BOOL V3MF_WINAPI GetFileVersionInfoExW(V3_DWORD flags, V3_LPCWSTR fn, V3_DWORD h, V3_DWORD len, V3_LPVOID data) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoExW && v3_reentry_enter()) {
        V3_BOOL r = g_fwd_tbl.pGetFileVersionInfoExW(flags, fn, h, len, data);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoExW) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoExW(flags, fn, h, len, data);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI GetFileVersionInfoSizeA(V3_LPCSTR fn, V3_DWORD *h) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoSizeA && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pGetFileVersionInfoSizeA(fn, h);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoSizeA) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoSizeA(fn, h);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI GetFileVersionInfoSizeW(V3_LPCWSTR fn, V3_DWORD *h) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoSizeW && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pGetFileVersionInfoSizeW(fn, h);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoSizeW) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoSizeW(fn, h);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI GetFileVersionInfoSizeExA(V3_DWORD flags, V3_LPCSTR fn, V3_DWORD *h) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoSizeExA && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pGetFileVersionInfoSizeExA(flags, fn, h);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoSizeExA) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoSizeExA(flags, fn, h);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI GetFileVersionInfoSizeExW(V3_DWORD flags, V3_LPCWSTR fn, V3_DWORD *h) {
    v3_ensure_init();
    if (g_fwd_tbl.pGetFileVersionInfoSizeExW && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pGetFileVersionInfoSizeExW(flags, fn, h);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pGetFileVersionInfoSizeExW) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pGetFileVersionInfoSizeExW(flags, fn, h);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI VerFindFileA(V3_DWORD flags, V3_LPSTR fn, V3_LPSTR win_d, V3_LPSTR app_d, V3_LPSTR cur_d, V3_UINT *cur_l, V3_LPSTR dst_d, V3_UINT *dst_l) {
    v3_ensure_init();
    if (g_fwd_tbl.pVerFindFileA && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pVerFindFileA(flags, fn, win_d, app_d, cur_d, cur_l, dst_d, dst_l);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pVerFindFileA) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pVerFindFileA(flags, fn, win_d, app_d, cur_d, cur_l, dst_d, dst_l);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI VerFindFileW(V3_DWORD flags, V3_LPWSTR fn, V3_LPWSTR win_d, V3_LPWSTR app_d, V3_LPWSTR cur_d, V3_UINT *cur_l, V3_LPWSTR dst_d, V3_UINT *dst_l) {
    v3_ensure_init();
    if (g_fwd_tbl.pVerFindFileW && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pVerFindFileW(flags, fn, win_d, app_d, cur_d, cur_l, dst_d, dst_l);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pVerFindFileW) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pVerFindFileW(flags, fn, win_d, app_d, cur_d, cur_l, dst_d, dst_l);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI VerInstallFileA(V3_DWORD flags, V3_LPSTR src_fn, V3_LPSTR dst_fn, V3_LPSTR src_d, V3_LPSTR dst_d, V3_LPSTR cur_d, V3_LPSTR tmp_f, V3_UINT *tmp_l) {
    v3_ensure_init();
    if (g_fwd_tbl.pVerInstallFileA && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pVerInstallFileA(flags, src_fn, dst_fn, src_d, dst_d, cur_d, tmp_f, tmp_l);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pVerInstallFileA) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pVerInstallFileA(flags, src_fn, dst_fn, src_d, dst_d, cur_d, tmp_f, tmp_l);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI VerInstallFileW(V3_DWORD flags, V3_LPWSTR src_fn, V3_LPWSTR dst_fn, V3_LPWSTR src_d, V3_LPWSTR dst_d, V3_LPWSTR cur_d, V3_LPWSTR tmp_f, V3_UINT *tmp_l) {
    v3_ensure_init();
    if (g_fwd_tbl.pVerInstallFileW && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pVerInstallFileW(flags, src_fn, dst_fn, src_d, dst_d, cur_d, tmp_f, tmp_l);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pVerInstallFileW) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pVerInstallFileW(flags, src_fn, dst_fn, src_d, dst_d, cur_d, tmp_f, tmp_l);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI VerLanguageNameA(V3_DWORD lang, V3_LPSTR buf, V3_DWORD cch) {
    v3_ensure_init();
    if (g_fwd_tbl.pVerLanguageNameA && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pVerLanguageNameA(lang, buf, cch);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pVerLanguageNameA) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pVerLanguageNameA(lang, buf, cch);
}

V3MF_VER_EXPORT V3_DWORD V3MF_WINAPI VerLanguageNameW(V3_DWORD lang, V3_LPWSTR buf, V3_DWORD cch) {
    v3_ensure_init();
    if (g_fwd_tbl.pVerLanguageNameW && v3_reentry_enter()) {
        V3_DWORD r = g_fwd_tbl.pVerLanguageNameW(lang, buf, cch);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pVerLanguageNameW) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pVerLanguageNameW(lang, buf, cch);
}

V3MF_VER_EXPORT V3_BOOL V3MF_WINAPI VerQueryValueA(V3_LPCVOID block, V3_LPCSTR sub, V3_LPVOID *out, V3_UINT *olen) {
    v3_ensure_init();
    if (g_fwd_tbl.pVerQueryValueA && v3_reentry_enter()) {
        V3_BOOL r = g_fwd_tbl.pVerQueryValueA(block, sub, out, olen);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pVerQueryValueA) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pVerQueryValueA(block, sub, out, olen);
}

V3MF_VER_EXPORT V3_BOOL V3MF_WINAPI VerQueryValueW(V3_LPCVOID block, V3_LPCWSTR sub, V3_LPVOID *out, V3_UINT *olen) {
    v3_ensure_init();
    if (g_fwd_tbl.pVerQueryValueW && v3_reentry_enter()) {
        V3_BOOL r = g_fwd_tbl.pVerQueryValueW(block, sub, out, olen);
        v3_reentry_leave();
        return r;
    }
    if (!g_sys_tbl.pVerQueryValueW) { SetLastError(V3_ERROR_MOD_NOT_FOUND); return 0; }
    return g_sys_tbl.pVerQueryValueW(block, sub, out, olen);
}

#endif /* V3MF_BUILD_VERSION_PROXY */
