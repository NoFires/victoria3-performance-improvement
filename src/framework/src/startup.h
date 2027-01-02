/* SPDX-License-Identifier: MIT */
#ifndef V3MF_STARTUP_H
#define V3MF_STARTUP_H
#include <windows.h>
#include "v3mf.h"

typedef HMODULE (*StartupOwner)(void);
enum { START_MENU, START_MARKET, START_STATE, START_PAUSE, START_TARGETS, START_CUSTOM = START_TARGETS, START_WIDGETS };
typedef int (*StartupMenu)(const V3MF_API *, unsigned target, const char *const *, unsigned, unsigned, char *, size_t);
int v3mf_startup_settings(StartupMenu build);
int v3mf_startup_page(const char *id, const char *widget);
int v3mf_startup_menu_pack(const char *id, const char *widget, StartupMenu build);
int v3mf_startup_menu_mounted(const char *id);
int v3mf_startup_panel_pack(const char *id, const char *market, const char *state, StartupMenu build);
int v3mf_startup_panel_mounted(const char *id, uint32_t target);
typedef void (*StartupDeliver)(const char *, void *);
typedef int (*StartupVfsRootCheck)(const wchar_t *full_path_w);
void v3mf_startup_set_vfs_checker(StartupVfsRootCheck check);
void v3mf_startup_init(const V3MF_API *api, StartupOwner caller, const char *ini, size_t len,
                        int content_default);
void v3mf_startup_poll(StartupDeliver deliver);
void v3mf_startup_cancel(HMODULE owner);
int v3mf_startup_reserved(const char *name);
const V3MF_Content *v3mf_content_service(void);
#endif
