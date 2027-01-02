/* SPDX-License-Identifier: MIT
 * Host-internal interface for v3mf.gui_vars.v1 (zero dependency on host_core.c internals).
 */
#ifndef V3MF_HOST_GUI_VARS_H
#define V3MF_HOST_GUI_VARS_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "v3mf_gui_vars.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef HMODULE (*GuiVarsCaller)(void);

void v3mf_gui_vars_init(const V3MF_API *api, GuiVarsCaller caller);
void v3mf_gui_vars_disable(HMODULE owner);
void v3mf_gui_vars_shutdown(void);
const V3MF_GuiVars *v3mf_gui_vars_service(void);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_HOST_GUI_VARS_H */
