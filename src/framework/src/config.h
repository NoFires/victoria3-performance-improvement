/* SPDX-License-Identifier: MIT */
#ifndef V3MF_HOST_CONFIG_H
#define V3MF_HOST_CONFIG_H
#include <windows.h>
#include "v3mf_config.h"
typedef HMODULE (*ConfigCaller)(void);
typedef void (*ConfigNotify)(HMODULE owner);
typedef int (*ConfigBusy)(void);
int v3mf_config_menu_enabled(const char *ini, size_t length, int third_party);
void v3mf_config_start(const V3MF_API *, ConfigCaller, ConfigNotify, ConfigBusy, const char *, size_t, int);
void v3mf_config_track(HMODULE, const char *, const char *, const char *, const char *,
                       const char (*)[128], int, const char *, const char *);
void v3mf_config_set_default(const char *id, int default_enabled);
void v3mf_config_status(const char *id, const char *reason, const char *blocked_by);
void v3mf_config_disable(HMODULE);
void v3mf_config_publish(void);
void v3mf_config_frame(void);
const V3MF_Config *v3mf_config_service(void);
#endif
