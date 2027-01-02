/* SPDX-License-Identifier: MIT
 * Host-internal interface for v3mf.task.v1.
 */
#ifndef V3MF_HOST_TASK_H
#define V3MF_HOST_TASK_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "v3mf_task.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef HMODULE (*V3mfTaskCaller)(void);
typedef HMODULE (*V3mfTaskSwap)(HMODULE next_owner);
typedef void    (*V3mfTaskFault)(HMODULE owner, uint32_t exception_code, const char *stage);
typedef int     (*V3mfTaskOwnerRunning)(HMODULE owner);

void v3mf_task_start(const V3MF_API *api, V3mfTaskCaller caller,
                     V3mfTaskSwap swap, V3mfTaskFault fault,
                     V3mfTaskOwnerRunning owner_running);

/* Optional: override worker pool size before the first lazy submission (0 = auto). */
void v3mf_task_set_max_workers(uint32_t count);

/* Cancels all queued tasks owned by `owner` and blocks execution for `owner`. */
void v3mf_task_disable_owner(HMODULE owner);

/* Non-blocking shutdown safe inside RtlExitUserProcess (never waits on workers). */
void v3mf_task_shutdown_nonblocking(void);

/* Clean shutdown with worker join (for offline tests only; never call in RtlExitUserProcess). */
void v3mf_task_shutdown_join(uint32_t timeout_ms);

const V3MF_Task *v3mf_task_service(void);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_HOST_TASK_H */
