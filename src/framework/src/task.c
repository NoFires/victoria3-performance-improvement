/* SPDX-License-Identifier: MIT
 * Framework background worker task service (v3mf.task.v1).
 *
 * Guarantees:
 * - Strictly lazy thread pool: zero threads created until first submit_parallel.
 * - Preserves FIFO submission order.
 * - Every task callback runs under Win64 SEH isolation with TLS owner attribution.
 * - Faulting or disabled owners have all queued tasks cancelled and future work blocked.
 * - v3mf_task_shutdown_nonblocking() never blocks or waits on worker threads,
 *   preventing deadlocks inside ntdll!RtlExitUserProcess.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string.h>
#include "task.h"

#define V3MF_TASK_MAX_WORKERS  8u
#define V3MF_TASK_MAX_QUEUE    256u
#define V3MF_TASK_MAX_RECORDS  512u
#define V3MF_TASK_MAX_DISABLED 128u

typedef enum TaskState {
    TASK_EMPTY = 0,
    TASK_QUEUED = 1,
    TASK_RUNNING = 2,
    TASK_DONE = 3,
    TASK_CANCELLED = 4,
    TASK_FAULTED = 5,
    TASK_ABORTED = 6
} TaskState;

typedef struct TaskRecord {
    uint64_t      id;
    HMODULE       owner;
    v3mf_task_fn  fn;
    void         *user;
    TaskState     state;
    DWORD         running_tid;
} TaskRecord;

static struct {
    const V3MF_API       *api;
    V3mfTaskCaller        caller;
    V3mfTaskSwap          swap;
    V3mfTaskFault         fault;
    V3mfTaskOwnerRunning  owner_running;

    SRWLOCK               lock;
    CONDITION_VARIABLE    cond_work;
    CONDITION_VARIABLE    cond_done;

    volatile LONG         started;
    volatile LONG         shutting_down;
    volatile LONG         live_workers;

    uint32_t              configured_workers;
    uint32_t              spawned_workers;
    HANDLE                workers[V3MF_TASK_MAX_WORKERS];

    TaskRecord            records[V3MF_TASK_MAX_RECORDS];
    uint32_t              queue[V3MF_TASK_MAX_QUEUE];
    uint32_t              q_head;
    uint32_t              q_tail;
    uint32_t              q_count;
    uint64_t              next_id;

    HMODULE               disabled_owners[V3MF_TASK_MAX_DISABLED];
    uint32_t              disabled_count;
} g_task;

static int task_owner_disabled_locked(HMODULE owner) {
    if (!owner) return 0;
    for (uint32_t i = 0; i < g_task.disabled_count; ++i) {
        if (g_task.disabled_owners[i] == owner) return 1;
    }
    return 0;
}

static void task_disable_owner_locked(HMODULE owner) {
    if (!owner) return;
    if (!task_owner_disabled_locked(owner) && g_task.disabled_count < V3MF_TASK_MAX_DISABLED) {
        g_task.disabled_owners[g_task.disabled_count++] = owner;
    }
    uint32_t kept = 0;
    for (uint32_t i = 0; i < g_task.q_count; ++i) {
        uint32_t rec_idx = g_task.queue[(g_task.q_head + i) % V3MF_TASK_MAX_QUEUE];
        TaskRecord *r = &g_task.records[rec_idx];
        if (r->owner == owner && r->state == TASK_QUEUED) {
            r->state = TASK_CANCELLED;
        } else {
            g_task.queue[(g_task.q_head + kept++) % V3MF_TASK_MAX_QUEUE] = rec_idx;
        }
    }
    g_task.q_count = kept;
    g_task.q_tail = (g_task.q_head + kept) % V3MF_TASK_MAX_QUEUE;
    WakeAllConditionVariable(&g_task.cond_done);
}

static int task_find_record_locked(uint64_t id) {
    if (id == 0u) return -1;
    for (uint32_t i = 0; i < V3MF_TASK_MAX_RECORDS; ++i) {
        if (g_task.records[i].state != TASK_EMPTY && g_task.records[i].id == id) {
            return (int)i;
        }
    }
    return -1;
}

static int task_alloc_record_locked(void) {
    int oldest_terminal = -1;
    uint64_t oldest_id = UINT64_MAX;
    for (uint32_t i = 0; i < V3MF_TASK_MAX_RECORDS; ++i) {
        TaskState st = g_task.records[i].state;
        if (st == TASK_EMPTY) return (int)i;
        if (st != TASK_QUEUED && st != TASK_RUNNING && g_task.records[i].id < oldest_id) {
            oldest_id = g_task.records[i].id;
            oldest_terminal = (int)i;
        }
    }
    return oldest_terminal;
}

static int task_invoke_seh(HMODULE owner, v3mf_task_fn fn, void *user, uint32_t *out_code) {
    HMODULE prev = g_task.swap ? g_task.swap(owner) : NULL;
    volatile uint32_t code = 0;
    volatile int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(user);
    } __except (code = (uint32_t)GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(user);
#endif
    if (g_task.swap) g_task.swap(prev);
    if (out_code) *out_code = code;
    return faulted;
}

static DWORD WINAPI task_worker_proc(LPVOID param) {
    (void)param;
    InterlockedIncrement(&g_task.live_workers);

    for (;;) {
        AcquireSRWLockExclusive(&g_task.lock);
        while (g_task.q_count == 0u && !InterlockedCompareExchange(&g_task.shutting_down, 0, 0)) {
            SleepConditionVariableSRW(&g_task.cond_work, &g_task.lock, INFINITE, 0);
        }

        if (InterlockedCompareExchange(&g_task.shutting_down, 0, 0)) {
            while (g_task.q_count > 0u) {
                uint32_t idx = g_task.queue[g_task.q_head];
                g_task.q_head = (g_task.q_head + 1u) % V3MF_TASK_MAX_QUEUE;
                --g_task.q_count;
                if (g_task.records[idx].state == TASK_QUEUED) {
                    g_task.records[idx].state = TASK_ABORTED;
                }
            }
            WakeAllConditionVariable(&g_task.cond_done);
            ReleaseSRWLockExclusive(&g_task.lock);
            break;
        }

        uint32_t rec_idx = g_task.queue[g_task.q_head];
        g_task.q_head = (g_task.q_head + 1u) % V3MF_TASK_MAX_QUEUE;
        --g_task.q_count;

        TaskRecord *rec = &g_task.records[rec_idx];
        if (rec->state != TASK_QUEUED) {
            ReleaseSRWLockExclusive(&g_task.lock);
            continue;
        }

        HMODULE owner = rec->owner;
        if (task_owner_disabled_locked(owner)) {
            rec->state = TASK_CANCELLED;
            WakeAllConditionVariable(&g_task.cond_done);
            ReleaseSRWLockExclusive(&g_task.lock);
            continue;
        }

        v3mf_task_fn fn = rec->fn;
        void *user = rec->user;
        rec->state = TASK_RUNNING;
        rec->running_tid = GetCurrentThreadId();
        ReleaseSRWLockExclusive(&g_task.lock);

        uint32_t exc_code = 0;
        int faulted = 0;
        int aborted = 0;
        int cancelled = 0;

        /* Never call external owner_running() while holding g_task.lock (avoids lock-order inversion). */
        if (InterlockedCompareExchange(&g_task.shutting_down, 0, 0)) {
            aborted = 1;
        } else if (g_task.owner_running && !g_task.owner_running(owner)) {
            cancelled = 1;
        } else {
            faulted = task_invoke_seh(owner, fn, user, &exc_code);
        }

        AcquireSRWLockExclusive(&g_task.lock);
        rec->running_tid = 0;
        if (aborted) {
            rec->state = TASK_ABORTED;
        } else if (cancelled) {
            rec->state = TASK_CANCELLED;
        } else if (faulted) {
            rec->state = TASK_FAULTED;
            task_disable_owner_locked(owner);
        } else {
            rec->state = TASK_DONE;
        }
        WakeAllConditionVariable(&g_task.cond_done);
        ReleaseSRWLockExclusive(&g_task.lock);

        if (faulted && g_task.fault) {
            g_task.fault(owner, exc_code, "task_parallel");
        }
    }

    InterlockedDecrement(&g_task.live_workers);
    return 0;
}

static uint32_t task_default_worker_count(void) {
    if (g_task.configured_workers > 0u) {
        return g_task.configured_workers > V3MF_TASK_MAX_WORKERS
                   ? V3MF_TASK_MAX_WORKERS
                   : g_task.configured_workers;
    }
    SYSTEM_INFO si;
    memset(&si, 0, sizeof(si));
    GetSystemInfo(&si);
    uint32_t cores = (uint32_t)(si.dwNumberOfProcessors > 0 ? si.dwNumberOfProcessors : 1);
    uint32_t n = cores / 2u;
    if (n < 1u) n = 1u;
    if (n > 4u) n = 4u;
    return n;
}

static int task_ensure_workers_locked(void) {
    if (g_task.spawned_workers > 0u) return V3MF_OK;
    uint32_t target = task_default_worker_count();
    for (uint32_t i = 0; i < target; ++i) {
        HANDLE h = CreateThread(NULL, 0, task_worker_proc, NULL, 0, NULL);
        if (h) {
            g_task.workers[g_task.spawned_workers++] = h;
        }
    }
    return g_task.spawned_workers > 0u ? V3MF_OK : V3MF_EFAIL;
}

/* ---- Public V3MF_Task API methods ---- */

static int task_submit_parallel(v3mf_task_fn fn, void *user, uint64_t *out_id) {
    if (out_id) *out_id = 0;
    if (!fn) return V3MF_EARG;
    if (!InterlockedCompareExchange(&g_task.started, 0, 0) ||
        InterlockedCompareExchange(&g_task.shutting_down, 0, 0)) {
        return V3MF_EBUSY;
    }

    HMODULE owner = g_task.caller ? g_task.caller() : NULL;
    if (!owner) return V3MF_EPERM;
    /* Check owner_running outside g_task.lock to prevent AB-BA lock inversion with host plugin lock. */
    if (g_task.owner_running && !g_task.owner_running(owner)) return V3MF_EPERM;

    AcquireSRWLockExclusive(&g_task.lock);
    if (InterlockedCompareExchange(&g_task.shutting_down, 0, 0)) {
        ReleaseSRWLockExclusive(&g_task.lock);
        return V3MF_EBUSY;
    }
    if (task_owner_disabled_locked(owner)) {
        ReleaseSRWLockExclusive(&g_task.lock);
        return V3MF_EPERM;
    }
    if (g_task.q_count >= V3MF_TASK_MAX_QUEUE) {
        ReleaseSRWLockExclusive(&g_task.lock);
        return V3MF_EQUOTA;
    }

    int rec_idx = task_alloc_record_locked();
    if (rec_idx < 0) {
        ReleaseSRWLockExclusive(&g_task.lock);
        return V3MF_EQUOTA;
    }

    int wrc = task_ensure_workers_locked();
    if (wrc != V3MF_OK) {
        ReleaseSRWLockExclusive(&g_task.lock);
        return wrc;
    }

    uint64_t id = ++g_task.next_id;
    TaskRecord *r = &g_task.records[rec_idx];
    r->id = id;
    r->owner = owner;
    r->fn = fn;
    r->user = user;
    r->state = TASK_QUEUED;
    r->running_tid = 0;

    g_task.queue[g_task.q_tail] = (uint32_t)rec_idx;
    g_task.q_tail = (g_task.q_tail + 1u) % V3MF_TASK_MAX_QUEUE;
    ++g_task.q_count;

    WakeConditionVariable(&g_task.cond_work);
    ReleaseSRWLockExclusive(&g_task.lock);

    if (out_id) *out_id = id;
    return V3MF_OK;
}

static int task_wait_task(uint64_t id, uint32_t timeout_ms) {
    if (id == 0u) return V3MF_EARG;
    if (!InterlockedCompareExchange(&g_task.started, 0, 0)) return V3MF_ENOTFOUND;

    DWORD self_tid = GetCurrentThreadId();
    ULONGLONG deadline = (timeout_ms == UINT32_MAX) ? 0ull : (GetTickCount64() + (ULONGLONG)timeout_ms);

    AcquireSRWLockExclusive(&g_task.lock);
    for (;;) {
        int idx = task_find_record_locked(id);
        if (idx < 0) {
            ReleaseSRWLockExclusive(&g_task.lock);
            return V3MF_ENOTFOUND;
        }
        TaskRecord *r = &g_task.records[idx];
        if (r->state == TASK_DONE) {
            ReleaseSRWLockExclusive(&g_task.lock);
            return V3MF_OK;
        }
        if (r->state == TASK_CANCELLED) {
            ReleaseSRWLockExclusive(&g_task.lock);
            return V3MF_ENOTFOUND;
        }
        if (r->state == TASK_FAULTED || r->state == TASK_ABORTED) {
            ReleaseSRWLockExclusive(&g_task.lock);
            return V3MF_EFAIL;
        }
        if (InterlockedCompareExchange(&g_task.shutting_down, 0, 0)) {
            ReleaseSRWLockExclusive(&g_task.lock);
            return V3MF_EFAIL;
        }
        if (r->state == TASK_RUNNING && r->running_tid == self_tid) {
            ReleaseSRWLockExclusive(&g_task.lock);
            return V3MF_EBUSY;
        }
        if (timeout_ms == 0u) {
            ReleaseSRWLockExclusive(&g_task.lock);
            return V3MF_EBUSY;
        }

        DWORD wait_slice = INFINITE;
        if (timeout_ms != UINT32_MAX) {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline) {
                ReleaseSRWLockExclusive(&g_task.lock);
                return V3MF_EBUSY;
            }
            ULONGLONG rem = deadline - now;
            wait_slice = (rem > (ULONGLONG)0x7FFFFFFFu) ? (DWORD)0x7FFFFFFFu : (DWORD)rem;
        }

        if (!SleepConditionVariableSRW(&g_task.cond_done, &g_task.lock, wait_slice, 0)) {
            if (GetLastError() == ERROR_TIMEOUT) {
                ReleaseSRWLockExclusive(&g_task.lock);
                return V3MF_EBUSY;
            }
        }
    }
}

static int task_cancel_task(uint64_t id) {
    if (id == 0u) return V3MF_EARG;
    if (!InterlockedCompareExchange(&g_task.started, 0, 0)) return V3MF_ENOTFOUND;

    HMODULE owner = g_task.caller ? g_task.caller() : NULL;
    if (!owner) return V3MF_EPERM;

    AcquireSRWLockExclusive(&g_task.lock);
    int idx = task_find_record_locked(id);
    if (idx < 0) {
        ReleaseSRWLockExclusive(&g_task.lock);
        return V3MF_ENOTFOUND;
    }
    TaskRecord *r = &g_task.records[idx];
    if (r->owner != owner) {
        ReleaseSRWLockExclusive(&g_task.lock);
        return V3MF_EPERM;
    }
    if (r->state != TASK_QUEUED) {
        ReleaseSRWLockExclusive(&g_task.lock);
        return V3MF_EBUSY;
    }

    r->state = TASK_CANCELLED;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < g_task.q_count; ++i) {
        uint32_t cur = g_task.queue[(g_task.q_head + i) % V3MF_TASK_MAX_QUEUE];
        if (cur != (uint32_t)idx) {
            g_task.queue[(g_task.q_head + kept++) % V3MF_TASK_MAX_QUEUE] = cur;
        }
    }
    g_task.q_count = kept;
    g_task.q_tail = (g_task.q_head + kept) % V3MF_TASK_MAX_QUEUE;
    WakeAllConditionVariable(&g_task.cond_done);
    ReleaseSRWLockExclusive(&g_task.lock);
    return V3MF_OK;
}

static uint32_t task_worker_count(void) {
    if (!InterlockedCompareExchange(&g_task.started, 0, 0)) return 0u;
    AcquireSRWLockShared(&g_task.lock);
    uint32_t n = g_task.spawned_workers;
    ReleaseSRWLockShared(&g_task.lock);
    return n;
}

/* ---- Host lifecycle ---- */

void v3mf_task_start(const V3MF_API *api, V3mfTaskCaller caller,
                     V3mfTaskSwap swap, V3mfTaskFault fault,
                     V3mfTaskOwnerRunning owner_running) {
    if (InterlockedCompareExchange(&g_task.started, 0, 0)) {
        v3mf_task_shutdown_join(2000u);
    }
    memset(&g_task, 0, sizeof(g_task));
    InitializeSRWLock(&g_task.lock);
    InitializeConditionVariable(&g_task.cond_work);
    InitializeConditionVariable(&g_task.cond_done);
    g_task.api = api;
    g_task.caller = caller;
    g_task.swap = swap;
    g_task.fault = fault;
    g_task.owner_running = owner_running;
    InterlockedExchange(&g_task.started, 1);
}

void v3mf_task_set_max_workers(uint32_t count) {
    if (!InterlockedCompareExchange(&g_task.started, 0, 0)) return;
    AcquireSRWLockExclusive(&g_task.lock);
    if (g_task.spawned_workers == 0u) {
        g_task.configured_workers = count;
    }
    ReleaseSRWLockExclusive(&g_task.lock);
}

void v3mf_task_disable_owner(HMODULE owner) {
    if (!owner || !InterlockedCompareExchange(&g_task.started, 0, 0)) return;
    AcquireSRWLockExclusive(&g_task.lock);
    task_disable_owner_locked(owner);
    ReleaseSRWLockExclusive(&g_task.lock);
}

/* Safe inside ntdll!RtlExitUserProcess: NEVER waits on worker threads or blocking locks. */
void v3mf_task_shutdown_nonblocking(void) {
    if (!InterlockedCompareExchange(&g_task.started, 0, 0)) return;
    InterlockedExchange(&g_task.shutting_down, 1);

    if (TryAcquireSRWLockExclusive(&g_task.lock)) {
        while (g_task.q_count > 0u) {
            uint32_t idx = g_task.queue[g_task.q_head];
            g_task.q_head = (g_task.q_head + 1u) % V3MF_TASK_MAX_QUEUE;
            --g_task.q_count;
            if (g_task.records[idx].state == TASK_QUEUED) {
                g_task.records[idx].state = TASK_ABORTED;
            }
        }
        ReleaseSRWLockExclusive(&g_task.lock);
    }

    WakeAllConditionVariable(&g_task.cond_work);
    WakeAllConditionVariable(&g_task.cond_done);
}

void v3mf_task_shutdown_join(uint32_t timeout_ms) {
    if (!InterlockedCompareExchange(&g_task.started, 0, 0)) return;
    InterlockedExchange(&g_task.shutting_down, 1);

    HANDLE handles[V3MF_TASK_MAX_WORKERS];
    uint32_t count = 0;

    AcquireSRWLockExclusive(&g_task.lock);
    while (g_task.q_count > 0u) {
        uint32_t idx = g_task.queue[g_task.q_head];
        g_task.q_head = (g_task.q_head + 1u) % V3MF_TASK_MAX_QUEUE;
        --g_task.q_count;
        if (g_task.records[idx].state == TASK_QUEUED) {
            g_task.records[idx].state = TASK_ABORTED;
        }
    }
    count = g_task.spawned_workers;
    for (uint32_t i = 0; i < count; ++i) {
        handles[i] = g_task.workers[i];
        g_task.workers[i] = NULL;
    }
    g_task.spawned_workers = 0u;
    WakeAllConditionVariable(&g_task.cond_work);
    WakeAllConditionVariable(&g_task.cond_done);
    ReleaseSRWLockExclusive(&g_task.lock);

    if (count > 0u) {
        WaitForMultipleObjects(count, handles, TRUE, timeout_ms);
        for (uint32_t i = 0; i < count; ++i) {
            if (handles[i]) CloseHandle(handles[i]);
        }
    }
}

const V3MF_Task *v3mf_task_service(void) {
    static const V3MF_Task service = {
        (uint32_t)sizeof(V3MF_Task),
        V3MF_TASK_VERSION,
        task_submit_parallel,
        task_wait_task,
        task_cancel_task,
        task_worker_count
    };
    if (!InterlockedCompareExchange(&g_task.started, 0, 0) ||
        InterlockedCompareExchange(&g_task.shutting_down, 0, 0)) {
        return NULL;
    }
    return &service;
}
