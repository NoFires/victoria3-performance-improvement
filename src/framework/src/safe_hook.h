/*
 * V3ModFramework - W^X Win64 Safe Hook, Raw Hook, Memory Patch & Owner Rollback
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef V3MF_SAFE_HOOK_H
#define V3MF_SAFE_HOOK_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include "../include/v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Optional callbacks registered by host_core.c for TLS owner attribution & fault reporting */
typedef HMODULE (*v3mf_owner_swap_fn)(HMODULE next_owner);
typedef void    (*v3mf_hook_fault_fn)(HMODULE owner, uint32_t exception_code, const char *stage);

int  v3mf_hook_subsystem_init(v3mf_owner_swap_fn owner_swap, v3mf_hook_fault_fn fault_cb,
                              int (*running)(HMODULE));

/* Core hooking / patching operations (serialized by a single global lock) */
int  v3mf_hook_safe_add(HMODULE owner, void *target, v3mf_hook_fn pre, v3mf_hook_fn post, void *user);
int  v3mf_hook_raw_add(HMODULE owner, void *target, void *detour, void **out_original);
int  v3mf_hook_remove(HMODULE owner, void *target);
int  v3mf_patch_bytes_apply(HMODULE owner, void *addr, const void *data, size_t len);

/* Revert all hooks and memory patches attributed to `owner` (called on plugin load failure / fault) */
void v3mf_hook_rollback_owner(HMODULE owner);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_SAFE_HOOK_H */
