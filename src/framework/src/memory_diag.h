/* SPDX-License-Identifier: MIT
 * Host-internal interface for v3mf.memory.v1.
 */
#ifndef V3MF_HOST_MEMORY_DIAG_H
#define V3MF_HOST_MEMORY_DIAG_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "v3mf_memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Optional test/offline counter provider override. Return V3MF_OK on success. */
typedef int (*V3mfMemoryProviderFn)(V3MF_MemoryStats *out, void *ctx);

void v3mf_memory_start(const V3MF_API *api);
void v3mf_memory_set_provider(V3mfMemoryProviderFn provider, void *ctx);
void v3mf_memory_stop(void);
const V3MF_Memory *v3mf_memory_service(void);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_HOST_MEMORY_DIAG_H */
