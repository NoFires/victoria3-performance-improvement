/* SPDX-License-Identifier: MIT */
#ifndef V3MF_HOST_GUI_H
#define V3MF_HOST_GUI_H
#include <windows.h>
#include "v3mf_gui.h"

typedef HMODULE (*GuiOwner)(void);
typedef HMODULE (*GuiSwap)(HMODULE);
typedef void (*GuiFault)(HMODULE, uint32_t, const char *);
void v3mf_gui_start(const V3MF_API *api, GuiOwner owner, GuiSwap swap, GuiFault fault);
int v3mf_gui_busy(void);
/* Reserved host slots never consume the 64 plugin registrations. */
int v3mf_gui_internal(const char *, v3mf_gui_action_fn, v3mf_gui_bool_fn, v3mf_gui_text_fn, void *);
int v3mf_gui_settings(void);
int v3mf_gui_page(const char *, const char *);
void v3mf_gui_publish(void);
void v3mf_gui_disable(HMODULE owner);
const V3MF_Gui *v3mf_gui_service(void);
#endif
