/* SPDX-License-Identifier: MIT
 * Read-only observers for Steam Win64 1.15.3. No plugin calls or waits in
 * engine detours. Each accepted operation reserves space for BOTH edges.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include "lifecycle.h"
#include "v3mf_ini.h"

#define LC_LOAD 0x3e11e30u
#define LC_SAVE 0x3688d80u
#define LC_CAPACITY 64

/* Check both entry points and the instructions identifying the task label,
 * save arguments and SaveGameState string before claiming either entry. */
static const struct { uint32_t rva; uint8_t bytes[24]; } lc_checks[] = {
    {LC_LOAD, {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48, 0x89, 0x78, 0x20, 0x55, 0x48, 0x8d, 0x68, 0xa1, 0x48, 0x81, 0xec, 0xa0}},
    {0x3e11e50, {0x48, 0x8b, 0xf1, 0x48, 0x8b, 0x01, 0x48, 0x8b, 0x90, 0x50, 0x01, 0x00, 0x00, 0xc5, 0xf8, 0x10, 0xb2, 0x18, 0x01, 0x00, 0x00, 0xe8, 0x36, 0x07}},
    {0x3e11f2b, {0x48, 0x8d, 0x87, 0x68, 0x01, 0x00, 0x00, 0x48, 0x89, 0x45, 0x27, 0x48, 0x8d, 0x05, 0x43, 0x95, 0x9f, 0xfc, 0x48, 0x89, 0x45, 0x2f, 0xc5, 0xf8}},
    {LC_SAVE, {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x18, 0x48, 0x89, 0x50, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d}},
    {0x3688da9, {0x41, 0x0f, 0xb6, 0xf1, 0x45, 0x0f, 0xb6, 0xe8, 0x48, 0x8b, 0xd9, 0x33, 0xff, 0x89, 0x7c, 0x24, 0x50, 0x4c, 0x8d, 0x61, 0x29, 0x4c, 0x89, 0x65}},
    {0x3689095, {0x48, 0x8d, 0x05, 0xd4, 0x99, 0x42, 0x01, 0x48, 0x89, 0x44, 0x24, 0x70, 0x48, 0x8d, 0x85, 0xa0, 0x00, 0x00, 0x00, 0x48, 0x89, 0x45, 0x70, 0x40}},
};

static int lc_layout(const V3MF_API *api) {
    if (api->image_size() != 0x612f000 || strcmp(api->game_build_id(), "6b0d428d-612f000") ||
        strcmp(api->game_version(), "release/1.15.3")) return 0;
    const uint8_t *p = (const uint8_t *)api->image_base();
    if (!p) return 0;
    for (size_t i = 0; i < sizeof(lc_checks)/sizeof(lc_checks[0]); ++i)
        if (memcmp(p + lc_checks[i].rva, lc_checks[i].bytes, sizeof(lc_checks[i].bytes))) return 0;
    return !memcmp(p + 0x4ab2a70, "SaveGameState", sizeof("SaveGameState"));
}

int v3mf_lifecycle_reserved(const char *name) {
    return v3mf_ascii_ieq(name, V3MF_EVENT_LOAD_TRANSITION_BEGIN) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_LOAD_TRANSITION) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_SAVE_BEGIN) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_SAVE_END);
}

typedef struct LifeSlot {
    volatile LONG busy;
    volatile LONG64 begin, end;
    /* Immutable after begin publication, except generation assigned by consumer. */
    V3MF_LifecycleEvent event;
    LARGE_INTEGER started;
    /* Written separately so the begin snapshot can be consumed concurrently. */
    uint64_t elapsed;
    uint32_t outcome;
} LifeSlot;

static struct {
    const V3MF_API *api;
    V3mfDeliverEvent deliver;
    DWORD main_id;
    LARGE_INTEGER frequency;
    void *load_original, *save_original;
    volatile LONG active;
    volatile LONG64 issued, generation, dropped;
    LifeSlot slots[LC_CAPACITY];
    /* Main thread only. */
    LONG64 delivered, reported;
    int dispatching, main_depth;
} lc;

_Static_assert(sizeof(V3MF_LifecycleEvent) == 144, "lifecycle snapshot ABI");

/* [context] -> task. The label at task+0x168 is an MSVC string. Resolve
 * inline and heap storage while the task is alive. Never keep its pointers. */
static void lc_label(uintptr_t context, V3MF_LifecycleEvent *e) {
    struct { union { char local[16]; uintptr_t ptr; } str; size_t len, cap; } name;
    char text[96];
    uintptr_t task;
    HANDLE self = GetCurrentProcess();
    if (!ReadProcessMemory(self, (void *)context, &task, sizeof(task), NULL) ||
        !task || task > UINTPTR_MAX - 0x168 ||
        !ReadProcessMemory(self, (void *)(task + 0x168), &name, sizeof(name), NULL) ||
        name.len < 4 || name.len >= sizeof(text) || name.len > name.cap || name.cap < 15) return;
    if (name.cap == 15) memcpy(text, name.str.local, name.len);
    else if (!ReadProcessMemory(self, (void *)name.str.ptr, text, name.len, NULL)) return;
    for (size_t i = 0; i < name.len; ++i)
        if ((unsigned char)text[i] < 32 || (unsigned char)text[i] >= 127) return;
    text[name.len] = 0;
    char *split = strstr(text, "->");
    if (!split || split == text || !split[2] || strstr(split + 2, "->")) return;
    size_t left = (size_t)(split - text), right = name.len - left - 2;
    if (left >= sizeof(e->from_state) || right >= sizeof(e->to_state)) return;
    memcpy(e->from_state, text, left);
    memcpy(e->to_state, split + 2, right);
}

static LifeSlot *lc_begin(uintptr_t context, uint32_t format) {
    if (!InterlockedCompareExchange(&lc.active, 0, 0)) return NULL;
    for (int i = 0; i < LC_CAPACITY; ++i) {
        LifeSlot *s = &lc.slots[i];
        if (InterlockedCompareExchange(&s->busy, 1, 0)) continue;
        V3MF_LifecycleEvent *e = &s->event;
        memset(e, 0, sizeof(*e));
        e->struct_size = sizeof(*e);
        e->source_thread_id = GetCurrentThreadId();
        e->save_format = format;
        if (format == UINT32_MAX) lc_label(context, e);
        QueryPerformanceCounter(&s->started);
        LONG64 id = InterlockedIncrement64(&lc.issued);
        e->operation_id = (uint64_t)id;
        InterlockedExchange64(&s->begin, id);
        return s;
    }
    InterlockedIncrement64(&lc.dropped);
    return NULL;
}

static void lc_finish(LifeSlot *s, uint32_t outcome) {
    if (!s) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const uint64_t dt = (uint64_t)(now.QuadPart - s->started.QuadPart);
    const uint64_t hz = (uint64_t)lc.frequency.QuadPart;
    s->elapsed = dt / hz * 1000000 + (dt % hz) * 1000000 / hz;
    s->outcome = outcome;
    InterlockedExchange64(&s->end, InterlockedIncrement64(&lc.issued));
}

typedef uintptr_t (*LifeOriginal)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

/* Preserve Win64 register arguments, RAX, LastError and engine exceptions.
 * A reentrant PeekMessage on the same stack must not deliver our own events. */
static uintptr_t lc_call(void *original, uint32_t format, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    DWORD error = GetLastError();
    int main = GetCurrentThreadId() == lc.main_id;
    if (main) ++lc.main_depth;
    LifeSlot *slot = lc_begin(a, format);
    uintptr_t result;
    volatile uint32_t outcome = V3MF_LIFECYCLE_UNWOUND;
    SetLastError(error);
#if defined(_MSC_VER) || defined(__clang__)
    __try {
#endif
        result = ((LifeOriginal)original)(a, b, c, d);
        outcome = V3MF_LIFECYCLE_RETURNED;
#if defined(_MSC_VER) || defined(__clang__)
    } __finally {
#endif
        error = GetLastError();
        lc_finish(slot, outcome);
        if (main) --lc.main_depth;
        SetLastError(error);
#if defined(_MSC_VER) || defined(__clang__)
    }
#endif
    return result;
}

static uintptr_t lc_load(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    return lc_call(lc.load_original, UINT32_MAX, a, b, c, d);
}

static uintptr_t lc_save(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    return lc_call(lc.save_original, (uint8_t)c, a, b, c, d);
}

static void lc_deliver(LifeSlot *s, LONG64 sequence, uint32_t status) {
    const int begin = status == V3MF_LIFECYCLE_BEGIN;
    const int load = s->event.save_format == UINT32_MAX;
    if (begin) {
        if (load) InterlockedIncrement64(&lc.generation);
        s->event.generation = (uint64_t)lc.generation;
    }
    V3MF_LifecycleEvent event = s->event;
    event.sequence = (uint64_t)sequence;
    event.status = status;
    if (!begin && status != V3MF_LIFECYCLE_INCOMPLETE) event.elapsed_us = s->elapsed;
    const char *name = load ? (begin ? V3MF_EVENT_LOAD_TRANSITION_BEGIN : V3MF_EVENT_LOAD_TRANSITION)
                            : (begin ? V3MF_EVENT_SAVE_BEGIN : V3MF_EVENT_SAVE_END);
    lc.deliver(name, &event);
}

/* There is one consumer. A producer may be preempted between taking a
 * sequence number and publishing it. Defer the gap to the next frame. */
static void lc_drain_ready(void) {
    LONG64 limit = InterlockedCompareExchange64(&lc.issued, 0, 0);
    while (lc.delivered < limit) {
        LONG64 next = lc.delivered + 1;
        int i;
        for (i = 0; i < LC_CAPACITY; ++i) {
            LifeSlot *s = &lc.slots[i];
            if (InterlockedCompareExchange64(&s->begin, 0, 0) == next) {
                lc_deliver(s, next, V3MF_LIFECYCLE_BEGIN);
                break;
            }
            if (InterlockedCompareExchange64(&s->end, 0, 0) == next) {
                lc_deliver(s, next, s->outcome);
                InterlockedExchange64(&s->begin, 0);
                InterlockedExchange64(&s->end, 0);
                InterlockedExchange(&s->busy, 0);
                break;
            }
        }
        if (i == LC_CAPACITY) break;
        lc.delivered = next;
    }
    LONG64 total = InterlockedCompareExchange64(&lc.dropped, 0, 0);
    if (total != lc.reported) {
        lc.api->log(V3MF_LOG_WARN, "lifecycle", "queue full, dropped %llu operation(s)",
                    (unsigned long long)(total - lc.reported));
        lc.reported = total;
    }
}

void v3mf_lifecycle_drain(void) {
    if (!lc.active || GetCurrentThreadId() != lc.main_id || lc.dispatching || lc.main_depth) return;
    if (lc.issued == lc.delivered && lc.dropped == lc.reported) return;
    lc.dispatching = 1;
    lc_drain_ready();
    lc.dispatching = 0;
}

void v3mf_lifecycle_stop(void) {
    if (!InterlockedExchange(&lc.active, 0)) return;
    if (GetCurrentThreadId() != lc.main_id || lc.dispatching || lc.main_depth) return;
    lc_drain_ready();
    for (int i = 0; i < LC_CAPACITY; ++i) {
        LifeSlot *s = &lc.slots[i];
        LONG64 begin = InterlockedCompareExchange64(&s->begin, 0, 0);
        if (begin && begin <= lc.delivered)
            lc_deliver(s, InterlockedIncrement64(&lc.issued), V3MF_LIFECYCLE_INCOMPLETE);
    }
}

static uint64_t lc_current_generation(void) {
    return (uint64_t)InterlockedCompareExchange64(&lc.generation, 0, 0);
}

static uint64_t lc_total_dropped(void) {
    return (uint64_t)InterlockedCompareExchange64(&lc.dropped, 0, 0);
}

const V3MF_Lifecycle *v3mf_lifecycle_service(void) {
    static const V3MF_Lifecycle service = {
        sizeof(V3MF_Lifecycle), 1, lc_current_generation, lc_total_dropped
    };
    return InterlockedCompareExchange(&lc.active, 0, 0) ? &service : NULL;
}

void v3mf_lifecycle_start(const V3MF_API *api, V3mfDeliverEvent deliver) {
    if (api->load_mode() == V3MF_MODE_OFFLINE_TESTKIT || !lc_layout(api) ||
        !QueryPerformanceFrequency(&lc.frequency) || lc.frequency.QuadPart <= 0) {
        api->log(V3MF_LOG_WARN, "lifecycle", "unavailable: unsupported game build or signature mismatch");
        return;
    }
    lc.main_id = api->main_thread_id();
    lc.api = api;
    lc.deliver = deliver;
    void *load = (void *)(api->image_base() + LC_LOAD);
    void *save = (void *)(api->image_base() + LC_SAVE);
    int rc = api->hook_raw(load, (void *)lc_load, &lc.load_original);
    if (rc == V3MF_OK) {
        rc = api->hook_raw(save, (void *)lc_save, &lc.save_original);
        if (rc != V3MF_OK) api->unhook(load);
    }
    if (rc != V3MF_OK) {
        api->log(V3MF_LOG_WARN, "lifecycle", "observers disabled, hook error %d", rc);
        return;
    }
    InterlockedExchange(&lc.active, 1);
    api->log(V3MF_LOG_INFO, "lifecycle", "load and save observers active");
}
