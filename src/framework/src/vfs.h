/* SPDX-License-Identifier: MIT
 * Host-internal interface for v3mf.vfs.v1 (zero dependency on host_core.c internals).
 */
#ifndef V3MF_HOST_VFS_H
#define V3MF_HOST_VFS_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "v3mf_vfs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef HMODULE (*VfsCaller)(void);
/* Optional engine mount backend callback; return non-zero on mount success. */
typedef int (*VfsMountBackend)(const char *normalized_path, uint32_t kind, uint32_t flags, void *user);

void v3mf_vfs_init(const V3MF_API *api, VfsCaller caller);
void v3mf_vfs_set_backend(VfsMountBackend backend, void *user);
void v3mf_vfs_seal_registration(void);
void v3mf_vfs_disable(HMODULE owner);
void v3mf_vfs_shutdown(void);
const V3MF_Vfs *v3mf_vfs_service(void);

/* Returns 1 when `full_path_w` matches an active normalized directory/archive registered via v3mf.vfs.v1. */
int v3mf_vfs_is_registered_root_w(const wchar_t *full_path_w);
/* Returns 1 when a directory or archive mount with `id` is currently active. */
int v3mf_vfs_has_mount_id(const char *id);
/* Copies the highest-priority mounted memory file payload into `out`; returns V3MF_OK or error. */
int v3mf_vfs_read_memory_file(const char *virtual_path, void *out, size_t capacity, size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_HOST_VFS_H */
