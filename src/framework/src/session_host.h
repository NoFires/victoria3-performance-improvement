/* SPDX-License-Identifier: MIT
 * Host-side fallback provider for v3perf.{session,gui,game}.v1 when V3TaskQueue.dll
 * is absent or did not publish those services (zero dependency on host_core.c internals).
 */
#ifndef V3MF_SESSION_HOST_H
#define V3MF_SESSION_HOST_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "v3mf.h"
#include "v3mf_services.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*SessionHostRegister)(const char *service_name, const void *service_table);
typedef int (*SessionHostPostEvent)(const char *event_name, const void *payload, size_t payload_size);

/*
 * Inspects the host service table first; only publishes missing v3perf.{session,gui,game}.v1
 * fallback tables. When v3perf.session.v1 is missing on a validated live 1.15.3 image, installs
 * all 5 session-reset raw hooks via v3mf_hook_raw_add with static persistent out_orig slots and
 * full rollback on any failure. In offline mode (V3MF_MODE_OFFLINE_TESTKIT) or on unverified
 * images, installs 0 hooks and fails closed with is_singleplayer() == 0.
 */
int  v3mf_session_host_start(const V3MF_API *api, SessionHostRegister publish, SessionHostPostEvent post);
void v3mf_session_host_stop(void);
int  v3mf_session_host_active(void);
int  v3mf_session_host_hooks_installed(void);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_SESSION_HOST_H */
