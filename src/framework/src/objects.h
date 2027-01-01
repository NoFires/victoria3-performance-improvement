/* SPDX-License-Identifier: MIT */
#ifndef V3MF_HOST_OBJECTS_H
#define V3MF_HOST_OBJECTS_H
#include "v3mf_objects.h"

typedef uint64_t (*ObjectLifetime)(int script);
typedef int (*ObjectScript)(const V3MF_ScriptScope *, const char *, int *, char *, size_t);
void v3mf_objects_start(const V3MF_API *api, ObjectLifetime lifetime, ObjectScript script);
const V3MF_Objects *v3mf_objects_service(void);
#endif
