/* SPDX-License-Identifier: MIT */
#ifndef V3MF_LIFECYCLE_H
#define V3MF_LIFECYCLE_H

#include "v3mf.h"

typedef void (*V3mfDeliverEvent)(const char *name, void *data);
int v3mf_lifecycle_reserved(const char *event_name);
void v3mf_lifecycle_start(const V3MF_API *api, V3mfDeliverEvent deliver);
void v3mf_lifecycle_drain(void);
void v3mf_lifecycle_stop(void);
const V3MF_Lifecycle *v3mf_lifecycle_service(void);
#endif
