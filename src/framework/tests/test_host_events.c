/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include "../src/host_events.h"

/* The lifecycle and startup suites exercise their own reserved-name lists. */
int v3mf_lifecycle_reserved(const char *name) { return v3mf_ascii_ieq(name, V3MF_EVENT_SAVE_END); }
int v3mf_startup_reserved(const char *name) { return v3mf_ascii_ieq(name, V3MF_EVENT_FIRST_FRAME); }

enum { WORKERS = 4, PER_WORKER = HOST_EVENT_CAPACITY / WORKERS };
static DWORD main_id;
static unsigned seen[WORKERS], calls;
static uint64_t generation;

static void reset(uint64_t gen) {
    V3SessionResetEventV1 event = {sizeof(event), 'L', gen};
    assert(!v3mf_post_host_event_main(V3MF_EVENT_SESSION_RESET, &event, sizeof(event)));
}

static void receive(const char *name, void *data) {
    assert(GetCurrentThreadId() == main_id);
    ++calls;
    if (!strcmp(name, "number")) {
        unsigned value;
        memcpy(&value, data, sizeof(value));
        unsigned id = value / PER_WORKER;
        assert(id < WORKERS && seen[id]++ == value % PER_WORKER);
    } else if (!strcmp(name, V3MF_EVENT_SESSION_RESET)) {
        V3SessionResetEventV1 event;
        memcpy(&event, data, sizeof(event));
        assert(event.reason == 'L' && event.session_gen > generation);
        generation = event.session_gen;
    } else if (!strcmp(name, "again")) {
        assert(!data);
        assert(!v3mf_post_host_event_main("done", NULL, 0));
        v3mf_host_events_drain(main_id, receive);
    } else if (!strcmp(name, "switch")) {
        reset(11);
        v3mf_host_events_drain(main_id, receive);
    } else if (!strcmp(name, "stop")) {
        v3mf_host_events_stop();
    } else {
        assert(!strcmp(name, "done") && !data);
    }
}

static DWORD WINAPI producer(void *arg) {
    unsigned id = (unsigned)(uintptr_t)arg;
    for (unsigned i = 0; i < PER_WORKER; ++i) {
        unsigned value = id * PER_WORKER + i;
        char name[] = "number";
        assert(!v3mf_post_host_event_main(name, &value, sizeof(value)));
        memset(name, 0, sizeof(name));
        value = UINT32_MAX;
    }
    v3mf_host_events_drain(main_id, receive); /* Wrong thread. */
    return 0;
}

int main(void) {
    main_id = GetCurrentThreadId();
    char long_name[97];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = 0;
    assert(v3mf_post_host_event_main(long_name, NULL, 0) == V3MF_EARG);
    assert(v3mf_post_host_event_main(NULL, NULL, 0) == V3MF_EARG);
    assert(v3mf_post_host_event_main("", NULL, 0) == V3MF_EARG);
    assert(v3mf_post_host_event_main("x", NULL, 1) == V3MF_EARG);
    assert(v3mf_post_host_event_main("x", long_name, HOST_EVENT_BYTES + 1) == V3MF_EARG);
    assert(v3mf_post_host_event_main("V3MF.MAIN_READY", NULL, 0) == V3MF_EPERM);
    assert(v3mf_post_host_event_main(V3MF_EVENT_SERVICE_REMOVED, NULL, 0) == V3MF_EPERM);
    assert(v3mf_post_host_event_main(V3MF_EVENT_SAVE_END, NULL, 0) == V3MF_EPERM);
    assert(v3mf_post_host_event_main(V3MF_EVENT_FIRST_FRAME, NULL, 0) == V3MF_EPERM);
    V3SessionResetEventV1 bad = {0};
    assert(v3mf_host_event_reserved(V3MF_EVENT_SESSION_RESET));
    assert(v3mf_post_host_event_main(V3MF_EVENT_SESSION_RESET, NULL, 0) == V3MF_EARG);
    assert(v3mf_post_host_event_main(V3MF_EVENT_SESSION_RESET, &bad, sizeof(bad)) == V3MF_EARG);
    bad.struct_size = sizeof(bad);
    assert(v3mf_post_host_event_main(V3MF_EVENT_SESSION_RESET, &bad, sizeof(bad)) == V3MF_EARG);

    HANDLE workers[WORKERS];
    for (unsigned i = 0; i < WORKERS; ++i) {
        workers[i] = CreateThread(NULL, 0, producer, (void *)(uintptr_t)i, 0, NULL);
        assert(workers[i]);
    }
    assert(WaitForMultipleObjects(WORKERS, workers, TRUE, 10000) == WAIT_OBJECT_0);
    for (unsigned i = 0; i < WORKERS; ++i) CloseHandle(workers[i]);
    assert(v3mf_post_host_event_main("full", NULL, 0) == V3MF_EQUOTA);
    v3mf_host_events_drain(0, receive); /* Before main-thread binding. */
    assert(!calls);
    v3mf_host_events_drain(main_id, receive);
    assert(calls == HOST_EVENT_CAPACITY);
    for (unsigned i = 0; i < WORKERS; ++i) assert(seen[i] == PER_WORKER);

    calls = 0;
    assert(!v3mf_post_host_event_main("again", NULL, 0));
    v3mf_host_events_drain(main_id, receive);
    assert(calls == 1);
    v3mf_host_events_drain(main_id, receive);
    assert(calls == 2);

    for (unsigned i = 0; i < HOST_EVENT_CAPACITY; ++i)
        assert(!v3mf_post_host_event_main("stale", NULL, 0));
    reset(8);
    reset(10);
    assert(!v3mf_post_host_event_main("done", NULL, 0));
    reset(9); /* Worker posted out of order. */
    reset(10);
    v3mf_host_events_drain(main_id, receive);
    assert(generation == 10 && calls == 4);
    assert(!v3mf_post_host_event_main("switch", NULL, 0));
    assert(!v3mf_post_host_event_main("stale", NULL, 0));
    v3mf_host_events_drain(main_id, receive);
    assert(generation == 10 && calls == 5);
    v3mf_host_events_drain(main_id, receive);
    assert(generation == 11 && calls == 6);
    assert(!v3mf_post_host_event_main("stop", NULL, 0));
    assert(!v3mf_post_host_event_main("stale", NULL, 0));
    v3mf_host_events_drain(main_id, receive);
    v3mf_host_events_stop();
    assert(calls == 7 && v3mf_post_host_event_main("done", NULL, 0) == V3MF_EBUSY);
    puts("[host events] PASS: copies, thread, capacity, reentry, reset and exit");
    return 0;
}
