/* SPDX-License-Identifier: MIT */
#ifndef V3MF_HOST_DATA_H
#define V3MF_HOST_DATA_H
#include "v3mf_data.h"

typedef int (*DataAccess)(int navigate);
/* Cache 24-byte site verification before profiler hooks can patch 0x36af840 / 0x36af950. */
void v3mf_data_precheck(const V3MF_API *api);
void v3mf_data_start(const V3MF_API *api, DataAccess permitted);
const V3MF_Data *v3mf_data_service(void);
/* Host-only localization of a literal key. No player context or navigation. */
int v3mf_localize_key(const char *key, char *out, size_t cap);
/* Host-only visitor. Pointers are borrowed inside the engine Interface
 * guard. The visitor must not call plugins or run effects while it is held. */
typedef int (*DataVisit)(void *request, uint32_t player);
int v3mf_data_visit(DataVisit visit, void *request);
int v3mf_data_read_object(void *object, const char *root, const char *anchor,
                          const char *expression, char *out, size_t capacity);
#endif
