/*
 * V3ModFramework - Bounded PE64 Offline Inspector, FIPS 180-4 SHA-256 & Code Scanner
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef V3MF_PE_INSPECT_H
#define V3MF_PE_INSPECT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct V3mfPeInspectResult {
    HANDLE   file_handle;            /* Kept open on success to prevent TOCTOU until LoadLibraryW returns */
    int      valid_x64_dll;
    int      has_v3mf_load;
    int      has_v3nl_init;
    int      has_manifest;
    uint32_t time_date_stamp;
    uint32_t size_of_image;
    uint32_t manifest_struct_size;
    uint32_t manifest_flags;
    uint32_t manifest_min_api_version;
    char     id[128];
    char     version[64];
    char     author[128];
    char     description[256];
    char     game_builds[512];
    char     dependencies[512];
    char     capabilities[256];
    char     sha256[65];
    char     error[192];
} V3mfPeInspectResult;

/* Pure scalar FIPS 180-4 SHA-256 producing 64 lowercase hex characters + NUL */
void v3mf_sha256_bytes(const void *data, size_t len, char out_hex[65]);
/* Stream a file without mapping it. Failure leaves an empty identity. */
int v3mf_sha256_file_w(const wchar_t *path, uint64_t *size, char out_hex[65]);

/* Bounded offline PE64 DLL validator + manifest reader. Retains file_handle on success (rc == 0). */
int  v3mf_pe_inspect_file(const wchar_t *path, V3mfPeInspectResult *out);
void v3mf_pe_inspect_close(V3mfPeInspectResult *res);

/* Live / mapped PE64 code discovery helpers backing V3MF_API */
void *v3mf_img_pattern_scan(uintptr_t image_base, size_t image_size, const char *ida_pattern);
void *v3mf_img_find_string(uintptr_t image_base, size_t image_size, const char *exact_ascii);
void *v3mf_img_find_xref(uintptr_t image_base, size_t image_size, const void *target, int index);
void *v3mf_img_function_start(uintptr_t image_base, size_t image_size, const void *code_addr);

/* Returns PE TimeDateStamp and SizeOfImage for a mapped module */
int v3mf_img_build_info(uintptr_t image_base, size_t image_size, uint32_t *out_timestamp, uint32_t *out_size_of_image);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_PE_INSPECT_H */
