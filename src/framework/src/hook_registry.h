/* Internal V3TaskQueue / V3ModFramework ownership protocol. SPDX-License-Identifier: MIT */
#pragma once
#include <windows.h>
#include "../include/v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t (*v3_counter_fn)(void);
SRWLOCK *v3_hook_writer_lock(void);
int v3_hook_claim(const void *target, uint32_t kind, size_t patch_size);
void v3_hook_update(const void *target, uint32_t kind, uint32_t state, unsigned writers);
void v3_hook_release(const void *target, uint32_t kind);
void v3_hook_counter(const void *target, const char *name, v3_counter_fn read);
int v3_hook_query(const void *target, V3MF_HookInfo *info);
int v3_hook_enum(v3mf_enum_hook_fn fn, void *user);

#ifdef __cplusplus
}
#endif
