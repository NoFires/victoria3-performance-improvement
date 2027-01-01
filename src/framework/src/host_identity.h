/* SPDX-License-Identifier: MIT
 * Included once by host_core.c. Publish the complete identity atomically.
 * Bootstrap normally supplies it before the first plugin queries the API.
 */
#ifndef V3MF_HOST_IDENTITY_H
#define V3MF_HOST_IDENTITY_H

#include "pe_inspect.h"
#include "../include/v3mf.h"
#include <string.h>

typedef struct {
    uint64_t size;
    char sha256[65];
} V3mfExeIdentity;

static INIT_ONCE g_exe_once = INIT_ONCE_STATIC_INIT;
static V3mfExeIdentity g_exe;

static BOOL CALLBACK init_exe_identity(PINIT_ONCE once, PVOID supplied, PVOID *context) {
    (void)once;
    (void)context;
    if (supplied) {
        g_exe = *(const V3mfExeIdentity *)supplied;
    } else {
        wchar_t path[1024];
        DWORD len = GetModuleFileNameW(NULL, path, 1024);
        if (len && len < 1024) v3mf_sha256_file_w(path, &g_exe.size, g_exe.sha256);
    }
    return TRUE; /* Also cache an unavailable identity. */
}

V3MF_EXPORT int v3mf_set_exe_identity(uint64_t file_size, const char *sha256_hex64) {
    if (!file_size || !sha256_hex64) return V3MF_EARG;
    V3mfExeIdentity input = {file_size, {0}};
    for (int i = 0; i < 64; ++i) {
        char c = sha256_hex64[i];
        if (c >= 'A' && c <= 'F') c += 'a' - 'A';
        if (!(c >= 'a' && c <= 'f') && !(c >= '0' && c <= '9')) return V3MF_EARG;
        input.sha256[i] = c;
    }
    if (sha256_hex64[64]) return V3MF_EARG;
    if (!InitOnceExecuteOnce(&g_exe_once, init_exe_identity, &input, NULL)) return V3MF_EFAIL;
    return g_exe.size == file_size && !strcmp(g_exe.sha256, input.sha256) ? V3MF_OK : V3MF_EEXIST;
}

static const char *api_exe_sha256(void) {
    return InitOnceExecuteOnce(&g_exe_once, init_exe_identity, NULL, NULL) ? g_exe.sha256 : "";
}

static uint64_t api_exe_size(void) {
    return InitOnceExecuteOnce(&g_exe_once, init_exe_identity, NULL, NULL) ? g_exe.size : 0;
}

#endif
