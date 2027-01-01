/* SPDX-License-Identifier: MIT */
#ifndef V3MF_HOST_DATA_H
#define V3MF_HOST_DATA_H
#include "v3mf_data.h"

typedef int (*DataAccess)(int navigate);
void v3mf_data_start(const V3MF_API *api, DataAccess permitted);
const V3MF_Data *v3mf_data_service(void);
/* Host-only localization of a literal key. No player context or navigation. */
int v3mf_localize_key(const char *key, char *out, size_t cap);
#endif
