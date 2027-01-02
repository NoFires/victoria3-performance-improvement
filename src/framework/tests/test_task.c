/* SPDX-License-Identifier: MIT
 * Standalone offline unit tests for v3mf.task.v1.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/task.c"

static const HMODULE kOwnerA = (HMODULE)(uintptr_t)0x5101u;
static const HMODULE kOwnerB = (HMODULE)(uintptr_t)0x5202u;

static HMODULE g_caller_mod = NULL;
static int g_caller_grant = 1;
static volatile LONG g_owner_a_alive = 1;

static __declspec(thread) HMODULE g_tls_owner = NULL;

static HMODULE test_caller(void) {
    return g_caller_grant ? g_caller_mod : NULL;
}

static HMODULE test_swap(HMODULE next) {
    HMODULE prev = g_tls_owner;
    g_tls_owner = next;
    return prev;
}

static int test_owner_running(HMODULE owner) {
    /* Prove g_task.lock is NEVER held when invoking external host callback owner_running(). */
    assert(TryAcquireSRWLockExclusive(&g_task.lock) != 0);
    ReleaseSRWLockExclusive(&g_task.lock);
    if (owner == kOwnerA) {
        return InterlockedCompareExchange(&g_owner_a_alive, 0, 0) != 0;
    }
    return 1;
}

static SRWLOCK g_fault_lock = SRWLOCK_INIT;
static int g_fault_count = 0;
static HMODULE g_fault_owner = NULL;
static uint32_t g_fault_code = 0;
static char g_fault_stage[64];

static void test_fault(HMODULE owner, uint32_t code, const char *stage) {
    AcquireSRWLockExclusive(&g_fault_lock);
    ++g_fault_count;
    g_fault_owner = owner;
    g_fault_code = code;
    if (stage) {
        size_t len = strlen(stage);
        if (len >= sizeof(g_fault_stage)) len = sizeof(g_fault_stage) - 1;
        memcpy(g_fault_stage, stage, len);
        g_fault_stage[len] = '\0';
    }
    ReleaseSRWLockExclusive(&g_fault_lock);
}

/* ---- ABI & lazy start tests ---- */

static V3MF_Task g_abi_table;

static const void *abi_lookup(const char *name) {
    return (name && strcmp(name, V3MF_TASK_SERVICE) == 0) ? &g_abi_table : NULL;
}

static void noop_task(void *user) {
    (void)user;
}

static void test_abi_and_lazy_pool(void) {
    V3MF_API api;
    memset(&api, 0, sizeof(api));
    api.struct_size = (uint32_t)sizeof(api);
    api.get_service = abi_lookup;

    v3mf_task_start(&api, test_caller, test_swap, test_fault, test_owner_running);
    const V3MF_Task *t = v3mf_task_service();
    assert(t != NULL && v3mf_task_valid(t));
    g_abi_table = *t;
    assert(v3mf_task_get(&api) == &g_abi_table);

    g_abi_table.abi_version = 3u;
    assert(v3mf_task_get(&api) == NULL);
    g_abi_table.abi_version = V3MF_TASK_VERSION;

    /* Zero submissions -> strictly 0 worker threads. */
    assert(t->worker_count() == 0u);

    /* Invalid / unauthorized submissions must NOT start worker threads. */
    g_caller_grant = 0;
    g_caller_mod = kOwnerA;
    uint64_t id = 0;
    assert(t->submit_parallel(NULL, NULL, &id) == V3MF_EARG);
    assert(t->submit_parallel(noop_task, NULL, &id) == V3MF_EPERM);
    assert(t->worker_count() == 0u);

    /* First valid submission spawns worker(s). */
    g_caller_grant = 1;
    assert(t->submit_parallel(noop_task, NULL, &id) == V3MF_OK);
    assert(id != 0u && t->worker_count() >= 1u);
    assert(t->wait_task(id, 5000u) == V3MF_OK);

    v3mf_task_shutdown_join(5000u);
}

/* ---- FIFO submission order test ---- */

typedef struct FifoContext {
    int values[32];
    volatile LONG pos;
} FifoContext;

typedef struct FifoItem {
    FifoContext *ctx;
    int index;
} FifoItem;

static void fifo_task(void *user) {
    FifoItem *item = (FifoItem *)user;
    assert(g_tls_owner == kOwnerA);
    LONG p = InterlockedIncrement(&item->ctx->pos) - 1;
    item->ctx->values[p] = item->index;
}

static void test_fifo_order(void) {
    v3mf_task_start(NULL, test_caller, test_swap, test_fault, test_owner_running);
    v3mf_task_set_max_workers(1u);
    const V3MF_Task *t = v3mf_task_service();

    g_caller_grant = 1;
    g_caller_mod = kOwnerA;
    InterlockedExchange(&g_owner_a_alive, 1);

    FifoContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    FifoItem items[32];
    uint64_t ids[32];

    for (int i = 0; i < 32; ++i) {
        items[i].ctx = &ctx;
        items[i].index = i;
        assert(t->submit_parallel(fifo_task, &items[i], &ids[i]) == V3MF_OK);
    }
    assert(t->worker_count() == 1u);
    for (int i = 0; i < 32; ++i) {
        assert(t->wait_task(ids[i], 5000u) == V3MF_OK);
    }
    assert(ctx.pos == 32);
    for (int i = 0; i < 32; ++i) {
        assert(ctx.values[i] == i);
    }

    v3mf_task_shutdown_join(5000u);
}

/* ---- True parallel execution + cancel + cross-owner isolation ---- */

typedef struct BarrierPair {
    HANDLE arrived[2];
    HANDLE release_ev;
    volatile LONG done_count;
} BarrierPair;

static void barrier_task_0(void *user) {
    BarrierPair *b = (BarrierPair *)user;
    SetEvent(b->arrived[0]);
    assert(WaitForSingleObject(b->arrived[1], 5000) == WAIT_OBJECT_0);
    InterlockedIncrement(&b->done_count);
}

static void barrier_task_1(void *user) {
    BarrierPair *b = (BarrierPair *)user;
    SetEvent(b->arrived[1]);
    assert(WaitForSingleObject(b->arrived[0], 5000) == WAIT_OBJECT_0);
    InterlockedIncrement(&b->done_count);
}

static void wait_event_task(void *user) {
    HANDLE ev = (HANDLE)user;
    WaitForSingleObject(ev, 5000);
}

static void increment_task(void *user) {
    volatile LONG *counter = (volatile LONG *)user;
    InterlockedIncrement(counter);
}

typedef struct SelfWaitCtx {
    const V3MF_Task *svc;
    volatile LONG64 id;
    int self_wait_rc;
} SelfWaitCtx;

static void self_wait_task(void *user) {
    SelfWaitCtx *c = (SelfWaitCtx *)user;
    while (InterlockedCompareExchange64(&c->id, 0, 0) == 0) {
        SwitchToThread();
    }
    c->self_wait_rc = c->svc->wait_task((uint64_t)InterlockedCompareExchange64(&c->id, 0, 0), 1000u);
}

static void test_parallel_cancel_and_self_wait(void) {
    v3mf_task_start(NULL, test_caller, test_swap, test_fault, test_owner_running);
    v3mf_task_set_max_workers(2u);
    const V3MF_Task *t = v3mf_task_service();

    g_caller_grant = 1;
    g_caller_mod = kOwnerA;

    /* Two tasks cross-signal each other -> proves 2 workers run concurrently. */
    BarrierPair bp;
    memset(&bp, 0, sizeof(bp));
    bp.arrived[0] = CreateEventW(NULL, TRUE, FALSE, NULL);
    bp.arrived[1] = CreateEventW(NULL, TRUE, FALSE, NULL);
    uint64_t id0 = 0, id1 = 0;
    assert(t->submit_parallel(barrier_task_0, &bp, &id0) == V3MF_OK);
    assert(t->submit_parallel(barrier_task_1, &bp, &id1) == V3MF_OK);
    assert(t->worker_count() == 2u);
    assert(t->wait_task(id0, 5000u) == V3MF_OK);
    assert(t->wait_task(id1, 5000u) == V3MF_OK);
    assert(bp.done_count == 2);
    CloseHandle(bp.arrived[0]);
    CloseHandle(bp.arrived[1]);

    /* Self-wait protection returns V3MF_EBUSY without deadlock. */
    SelfWaitCtx sw = {t, 0, 0};
    uint64_t sw_id = 0;
    assert(t->submit_parallel(self_wait_task, &sw, &sw_id) == V3MF_OK);
    InterlockedExchange64(&sw.id, (LONG64)sw_id);
    assert(t->wait_task(sw_id, 5000u) == V3MF_OK);
    assert(sw.self_wait_rc == V3MF_EBUSY);

    v3mf_task_shutdown_join(5000u);

    /* Single-worker cancel test + cross-owner permission isolation. */
    v3mf_task_start(NULL, test_caller, test_swap, test_fault, test_owner_running);
    v3mf_task_set_max_workers(1u);
    t = v3mf_task_service();

    HANDLE gate = CreateEventW(NULL, TRUE, FALSE, NULL);
    volatile LONG cancelled_ran = 0;
    volatile LONG survivor_ran = 0;
    uint64_t blocker_id = 0, cancel_id = 0, survive_id = 0;

    g_caller_mod = kOwnerA;
    assert(t->submit_parallel(wait_event_task, gate, &blocker_id) == V3MF_OK);
    assert(t->submit_parallel(increment_task, (void *)&cancelled_ran, &cancel_id) == V3MF_OK);
    g_caller_mod = kOwnerB;
    assert(t->submit_parallel(increment_task, (void *)&survivor_ran, &survive_id) == V3MF_OK);

    /* Poll timeout on running blocker returns V3MF_EBUSY. */
    assert(t->wait_task(blocker_id, 0u) == V3MF_EBUSY);

    /* Owner B cannot cancel Owner A's task. */
    assert(t->cancel_task(cancel_id) == V3MF_EPERM);

    /* Owner A cancels queued task cleanly. */
    g_caller_mod = kOwnerA;
    assert(t->cancel_task(cancel_id) == V3MF_OK);
    assert(t->wait_task(cancel_id, 1000u) == V3MF_ENOTFOUND);

    SetEvent(gate);
    assert(t->wait_task(blocker_id, 5000u) == V3MF_OK);
    assert(t->wait_task(survive_id, 5000u) == V3MF_OK);
    assert(cancelled_ran == 0 && survivor_ran == 1);

    CloseHandle(gate);
    v3mf_task_shutdown_join(5000u);
}

/* ---- SEH fault isolation & owner unload blocking ---- */

typedef struct CrashCtx {
    HANDLE gate;
} CrashCtx;

static void crash_task(void *user) {
    CrashCtx *c = (CrashCtx *)user;
    if (c && c->gate) {
        WaitForSingleObject(c->gate, 5000);
    }
    RaiseException(0xE0771122u, 0, 0, NULL);
}

static void test_seh_fault_and_owner_disable(void) {
    v3mf_task_start(NULL, test_caller, test_swap, test_fault, test_owner_running);
    v3mf_task_set_max_workers(1u);
    const V3MF_Task *t = v3mf_task_service();

    g_fault_count = 0;
    g_fault_owner = NULL;
    g_fault_code = 0;
    g_fault_stage[0] = '\0';
    InterlockedExchange(&g_owner_a_alive, 1);

    HANDLE gate = CreateEventW(NULL, TRUE, FALSE, NULL);
    CrashCtx cctx = {gate};
    volatile LONG a_queued_ran = 0;
    volatile LONG b_queued_ran = 0;
    uint64_t crash_id = 0, a_next_id = 0, b_id = 0;

    g_caller_grant = 1;
    g_caller_mod = kOwnerA;
    assert(t->submit_parallel(crash_task, &cctx, &crash_id) == V3MF_OK);
    assert(t->submit_parallel(increment_task, (void *)&a_queued_ran, &a_next_id) == V3MF_OK);
    g_caller_mod = kOwnerB;
    assert(t->submit_parallel(increment_task, (void *)&b_queued_ran, &b_id) == V3MF_OK);

    SetEvent(gate);
    assert(t->wait_task(crash_id, 5000u) == V3MF_EFAIL);
    assert(t->wait_task(a_next_id, 5000u) == V3MF_ENOTFOUND);
    assert(t->wait_task(b_id, 5000u) == V3MF_OK);
    assert(a_queued_ran == 0 && b_queued_ran == 1);

    /* Wait briefly for fault callback after lock release. */
    for (int tries = 0; tries < 100 && g_fault_count == 0; ++tries) {
        Sleep(5);
    }
    assert(g_fault_count == 1);
    assert(g_fault_owner == kOwnerA);
    assert(g_fault_code == 0xE0771122u);
    assert(strcmp(g_fault_stage, "task_parallel") == 0);

    /* Faulted Owner A is permanently blocked from further submissions. */
    g_caller_mod = kOwnerA;
    uint64_t rejected = 0;
    assert(t->submit_parallel(noop_task, NULL, &rejected) == V3MF_EPERM);

    CloseHandle(gate);
    v3mf_task_shutdown_join(5000u);

    /* Explicit disable_owner cancels queued tasks and blocks execution. */
    v3mf_task_start(NULL, test_caller, test_swap, test_fault, test_owner_running);
    v3mf_task_set_max_workers(1u);
    t = v3mf_task_service();

    HANDLE hold = CreateEventW(NULL, TRUE, FALSE, NULL);
    volatile LONG disabled_ran = 0;
    uint64_t hold_id = 0, dis_id = 0;

    g_caller_mod = kOwnerB;
    assert(t->submit_parallel(wait_event_task, hold, &hold_id) == V3MF_OK);
    g_caller_mod = kOwnerA;
    assert(t->submit_parallel(increment_task, (void *)&disabled_ran, &dis_id) == V3MF_OK);

    v3mf_task_disable_owner(kOwnerA);
    SetEvent(hold);
    assert(t->wait_task(hold_id, 5000u) == V3MF_OK);
    assert(t->wait_task(dis_id, 5000u) == V3MF_ENOTFOUND);
    assert(disabled_ran == 0);

    CloseHandle(hold);
    v3mf_task_shutdown_join(5000u);

    /* Owner unload callback (owner_running == 0) blocks both queued execution and new submissions. */
    v3mf_task_start(NULL, test_caller, test_swap, test_fault, test_owner_running);
    v3mf_task_set_max_workers(1u);
    t = v3mf_task_service();

    HANDLE unload_hold = CreateEventW(NULL, TRUE, FALSE, NULL);
    volatile LONG unloaded_ran = 0;
    uint64_t uhold_id = 0, unl_id = 0, rej_id = 0;
    InterlockedExchange(&g_owner_a_alive, 1);

    g_caller_mod = kOwnerB;
    assert(t->submit_parallel(wait_event_task, unload_hold, &uhold_id) == V3MF_OK);
    g_caller_mod = kOwnerA;
    assert(t->submit_parallel(increment_task, (void *)&unloaded_ran, &unl_id) == V3MF_OK);

    InterlockedExchange(&g_owner_a_alive, 0);
    assert(t->submit_parallel(noop_task, NULL, &rej_id) == V3MF_EPERM);
    SetEvent(unload_hold);
    assert(t->wait_task(uhold_id, 5000u) == V3MF_OK);
    assert(t->wait_task(unl_id, 5000u) == V3MF_ENOTFOUND);
    assert(unloaded_ran == 0);
    InterlockedExchange(&g_owner_a_alive, 1);

    CloseHandle(unload_hold);
    v3mf_task_shutdown_join(5000u);
}

/* ---- Non-blocking RtlExitUserProcess shutdown test ---- */

typedef struct StuckCtx {
    HANDLE started_ev;
    HANDLE release_ev;
} StuckCtx;

static void stuck_worker_task(void *user) {
    StuckCtx *c = (StuckCtx *)user;
    SetEvent(c->started_ev);
    WaitForSingleObject(c->release_ev, 5000);
}

static void test_nonblocking_shutdown(void) {
    v3mf_task_start(NULL, test_caller, test_swap, test_fault, test_owner_running);
    v3mf_task_set_max_workers(1u);
    const V3MF_Task *t = v3mf_task_service();

    g_caller_grant = 1;
    g_caller_mod = kOwnerB;

    StuckCtx sc;
    sc.started_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    sc.release_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    volatile LONG queued_after = 0;
    uint64_t stuck_id = 0, queued_id = 0;

    assert(t->submit_parallel(stuck_worker_task, &sc, &stuck_id) == V3MF_OK);
    assert(t->submit_parallel(increment_task, (void *)&queued_after, &queued_id) == V3MF_OK);
    assert(WaitForSingleObject(sc.started_ev, 5000) == WAIT_OBJECT_0);

    /* Worker is blocked on sc.release_ev. Nonblocking shutdown MUST return immediately! */
    ULONGLONG t0 = GetTickCount64();
    v3mf_task_shutdown_nonblocking();
    ULONGLONG elapsed_ms = GetTickCount64() - t0;
    assert(elapsed_ms < 250ull);

    /* Service withdrawn and new submissions rejected immediately. */
    assert(v3mf_task_service() == NULL);
    uint64_t post_id = 0;
    assert(t->submit_parallel(noop_task, NULL, &post_id) == V3MF_EBUSY);
    assert(t->wait_task(queued_id, 1000u) == V3MF_EFAIL);

    /* Now release the simulated stuck worker so the test process exits cleanly. */
    SetEvent(sc.release_ev);
    v3mf_task_shutdown_join(5000u);
    assert(queued_after == 0);

    CloseHandle(sc.started_ev);
    CloseHandle(sc.release_ev);
}

int main(void) {
    test_abi_and_lazy_pool();
    test_fifo_order();
    test_parallel_cancel_and_self_wait();
    test_seh_fault_and_owner_disable();
    test_nonblocking_shutdown();
    printf("test_task: ALL PASSED\n");
    return 0;
}
