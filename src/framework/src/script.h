/* SPDX-License-Identifier: MIT */
#ifndef V3MF_HOST_SCRIPT_H
#define V3MF_HOST_SCRIPT_H
#include <windows.h>
#include "v3mf_script.h"

/* The host supplies attribution for callbacks and permission checks. */
typedef HMODULE (*ScriptOwner)(void);
typedef HMODULE (*ScriptSwap)(HMODULE);
typedef void (*ScriptFault)(HMODULE owner, uint32_t code, const char *stage);
void v3mf_script_start(const V3MF_API *api, ScriptOwner owner, ScriptSwap swap, ScriptFault fault);
int v3mf_script_busy(void);
/* Internal only. Caller has resolved the scope in the current world and
 * released Interface access. A result pointer selects trigger evaluation. */
int v3mf_script_at(const V3MF_ScriptScope *scope, const char *text, int *result, char *error, size_t capacity);
void v3mf_script_publish(void);
void v3mf_script_disable(HMODULE owner);
const V3MF_Script *v3mf_script_service(void);
#endif
