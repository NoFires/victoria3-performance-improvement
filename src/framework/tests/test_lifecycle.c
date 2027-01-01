/* SPDX-License-Identifier: MIT
 * Exercise the real lifecycle publisher against a fake engine. The optional
 * retail image is mapped as data and never executed. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include "../src/lifecycle.c"
#include "v3mf_testkit.h"

static V3MF_API api;
static DWORD main_id;
static uint8_t *image;
static int fail_at, installs, unhooks, nested, raises;
static volatile LONG calls;
static V3MF_LifecycleEvent events[1024];
static unsigned count;
static LONG overflow;
static uint64_t previous;

static uintptr_t base(void) { return (uintptr_t)image; }
static size_t size(void) { return 0x612f000; }
static const char *version(void) { return "release/1.15.3"; }
static const char *build(void) { return "6b0d428d-612f000"; }
static int mode(void) { return V3MF_MODE_STANDALONE_PROXY; }
static uint32_t thread_id(void) { return main_id; }
static void logger(int level, const char *tag, const char *fmt, ...) {
    (void)level;
    assert(!strcmp(tag, "lifecycle"));
    if (strstr(fmt, "queue full")) {
        va_list args;
        va_start(args, fmt);
        overflow += (LONG)va_arg(args, unsigned long long);
        va_end(args);
    }
}

static void receive(const char *name, void *data) {
    const V3MF_LifecycleEvent *e = data;
    assert(GetCurrentThreadId() == main_id);
    assert(count < 1024 && e->struct_size == sizeof(*e));
    assert(e->sequence == ++previous);
    int load = e->save_format == UINT32_MAX;
    int begin = e->status == V3MF_LIFECYCLE_BEGIN;
    const char *expected = load ? (begin ? "load_transition_begin" : "load_transition")
                                : (begin ? "save_begin" : "save_end");
    assert(!strcmp(expected, name));
    if (begin) assert(e->operation_id == e->sequence && !e->elapsed_us);
    else assert(e->operation_id < e->sequence);
    events[count++] = *e;
    memset(data, 0xa5, sizeof(*e)); /* never shared with the matching end */
    v3mf_lifecycle_drain(); /* recursive frame */
}

static uintptr_t engine(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    (void)a;
    assert(b == 12 && d == 45);
    InterlockedIncrement(&calls);
    v3mf_lifecycle_drain(); /* must not reenter plugins from the detour */
    if (nested && c == 22) {
        assert(GetLastError() == 123);
        assert(lc_save(0, 12, 0x103, 45) == 0x103 + 5);
        assert(!count);
    }
    if (raises) RaiseException(0xe0000031u, 0, 0, NULL);
    SetLastError(456);
    return c + 5;
}

static int install(void *target, void *detour, void **out) {
    ++installs;
    assert(target == image + (installs == 1 ? LC_LOAD : LC_SAVE));
    assert(detour == (installs == 1 ? (void *)lc_load : (void *)lc_save));
    if (fail_at == installs) return V3MF_EHOOK_CONFLICT;
    *out = (void *)engine;
    return V3MF_OK;
}

static int undo(void *target) {
    assert(target == image + LC_LOAD);
    ++unhooks;
    return V3MF_OK;
}

static void start(void) {
    main_id = GetCurrentThreadId();
    api.image_base = base;
    api.image_size = size;
    api.game_version = version;
    api.game_build_id = build;
    api.load_mode = mode;
    api.log = logger;
    api.main_thread_id = thread_id;
    api.hook_raw = install;
    api.unhook = undo;
    image = calloc(1, size());
    assert(image);
    memcpy(image + 0x4ab2a70, "SaveGameState", sizeof("SaveGameState"));
    for (size_t i = 0; i < sizeof(lc_checks)/sizeof(lc_checks[0]); ++i)
        memcpy(image + lc_checks[i].rva, lc_checks[i].bytes, 24);
    assert(lc_layout(&api));
    for (size_t i = 0; i < sizeof(lc_checks)/sizeof(lc_checks[0]); ++i) {
        image[lc_checks[i].rva + 23] ^= 1;
        v3mf_lifecycle_start(&api, receive);
        assert(!installs && !lc.active);
        image[lc_checks[i].rva + 23] ^= 1;
    }
    api.game_build_id = version;
    v3mf_lifecycle_start(&api, receive);
    assert(!installs && !lc.active);
    api.game_build_id = build;
    for (fail_at = 1; fail_at <= 2; ++fail_at) {
        installs = unhooks = 0;
        v3mf_lifecycle_start(&api, receive);
        assert(installs == fail_at && unhooks == fail_at - 1 && !lc.active);
    }
    installs = fail_at = 0;
    v3mf_lifecycle_start(&api, receive);
    assert(lc.active && installs == 2);
    assert(v3mf_lifecycle_reserved("SAVE_END") && !v3mf_lifecycle_reserved("custom.event"));
}

static void labels_and_nesting(void) {
    struct Task {
        uint8_t padding[0x168];
        union { char local[16]; const char *ptr; } str;
        size_t len, cap;
    } task = {0}, *p = &task;
    memcpy(task.str.local, "Empty->Game", 11);
    task.len = 11;
    task.cap = 15;
    nested = 1;
    SetLastError(123);
    assert(lc_load((uintptr_t)&p, 12, 22, 45) == 27);
    assert(GetLastError() == 456 && !count);
    nested = 0;
    task.str.ptr = "Game->MainMenuScreen";
    task.len = strlen(task.str.ptr);
    task.cap = 31;
    lc_load((uintptr_t)&p, 12, 0, 45);
    task.str.ptr = (void *)1;
    lc_load((uintptr_t)&p, 12, 0, 45);
    lc_load(1, 12, 0, 45);
    assert(!count);
    v3mf_lifecycle_drain();
    assert(count == 10 && calls == 5);
    assert(events[0].operation_id == events[3].operation_id && events[3].generation == 1);
    assert(!strcmp(events[3].from_state, "Empty") && !strcmp(events[3].to_state, "Game"));
    assert(events[1].save_format == 3 && events[2].generation == 1);
    assert(events[2].operation_id == events[1].operation_id && events[2].status == V3MF_LIFECYCLE_RETURNED);
    assert(!strcmp(events[4].to_state, "MainMenuScreen") && events[5].generation == 2);
    assert(!events[6].from_state[0] && !events[8].to_state[0]);
}

static DWORD WINAPI producer(void *arg) {
    uintptr_t format = (uintptr_t)arg;
    for (int i = 0; i < 8; ++i) {
        assert(lc_save(0, 12, format, 45) == format + 5);
        v3mf_lifecycle_drain();
    }
    return 0;
}

static void workers(void) {
    unsigned first = count;
    HANDLE threads[4];
    for (uintptr_t i = 0; i < 4; ++i) {
        threads[i] = CreateThread(NULL, 0, producer, (void *)i, 0, NULL);
        assert(threads[i]);
    }
    assert(WaitForMultipleObjects(4, threads, TRUE, 5000) == WAIT_OBJECT_0);
    for (unsigned i = 0; i < 4; ++i) CloseHandle(threads[i]);
    assert(count == first);
    v3mf_lifecycle_drain();
    assert(count == first + 64);
    unsigned ends = 0;
    for (unsigned i = first; i < count; ++i) {
        V3MF_LifecycleEvent *e = &events[i];
        assert(e->source_thread_id != main_id && e->generation == 4);
        if (e->status == V3MF_LIFECYCLE_RETURNED) {
            ++ends;
            const V3MF_LifecycleEvent *begin = &events[e->operation_id - 1];
            assert(begin->source_thread_id == e->source_thread_id && begin->save_format == e->save_format);
        }
    }
    assert(ends == 32);
}

/* Pause a producer after publishing its begin. A later operation can finish
 * before this one, even across a transition to the next generation. */
static HANDLE published, resume_worker;

static DWORD WINAPI parked_save(void *arg) {
    (void)arg;
    LifeSlot *slot = lc_begin(0, 0);
    assert(slot && SetEvent(published));
    assert(WaitForSingleObject(resume_worker, 5000) == WAIT_OBJECT_0);
    lc_finish(slot, V3MF_LIFECYCLE_RETURNED);
    return 0;
}

static void in_flight(void) {
    unsigned first = count;
    published = CreateEventW(NULL, FALSE, FALSE, NULL);
    resume_worker = CreateEventW(NULL, FALSE, FALSE, NULL);
    assert(published && resume_worker);
    HANDLE thread = CreateThread(NULL, 0, parked_save, NULL, 0, NULL);
    assert(thread && WaitForSingleObject(published, 5000) == WAIT_OBJECT_0);
    v3mf_lifecycle_drain();
    assert(count == first + 1 && events[first].generation == 4);
    assert(events[first].source_thread_id != main_id);
    lc_load(0, 12, 0, 45);
    v3mf_lifecycle_drain();
    assert(count == first + 3 && events[first + 2].generation == 5);
    assert(SetEvent(resume_worker));
    assert(WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0);
    v3mf_lifecycle_drain();
    assert(count == first + 4 && events[first + 3].generation == 4);
    assert(events[first + 3].operation_id == events[first].operation_id);
    assert(events[first + 3].source_thread_id == events[first].source_thread_id);
    assert(events[first + 3].status == V3MF_LIFECYCLE_RETURNED);
    CloseHandle(thread);
    CloseHandle(published);
    CloseHandle(resume_worker);
}

static void unwind(void) {
#if defined(_MSC_VER) || defined(__clang__)
    unsigned before = count;
    volatile int caught = 0;
    raises = 1;
    __try {
        lc_save(0, 12, 0, 45);
    } __except (GetExceptionCode() == 0xe0000031u ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        caught = 1;
    }
    raises = 0;
    assert(caught && !lc.main_depth);
    v3mf_lifecycle_drain();
    assert(count == before + 2 && events[before+1].status == V3MF_LIFECYCLE_UNWOUND);
#endif
}

int main(void) {
    const char *exe = getenv("V3MF_VIC3_EXE");
    if (exe && *exe) {
        const V3MF_API *offline = v3mf_testkit_open_exe(exe, 1);
        assert(offline && lc_layout(offline));
        v3mf_lifecycle_start(offline, receive);
        assert(!lc.active);
        v3mf_testkit_close();
        puts("[lifecycle] 1.15.3 real image: load and save signatures verified");
    }
    assert(!v3mf_lifecycle_service());
    start();
    const V3MF_Lifecycle *service = v3mf_lifecycle_service();
    assert(service && service->version == 1 && !service->generation());
    labels_and_nesting();
    assert(service->generation() == 4 && !service->dropped_operations());
    workers();
    in_flight();
    assert(service->generation() == 5);
    unwind();
    unsigned before = count;
    LONG prior_calls = calls;
    for (int i = 0; i < LC_CAPACITY + 3; ++i) lc_save(0, 12, 7, 45);
    v3mf_lifecycle_drain();
    assert(overflow == 3 && calls == prior_calls + LC_CAPACITY + 3 && count == before + LC_CAPACITY * 2);
    assert(service->dropped_operations() == 3);
    LifeSlot *pending = lc_begin(0, 2);
    assert(pending);
    lc_save(0, 12, 7, 45);
    v3mf_lifecycle_stop();
    assert(events[count-1].status == V3MF_LIFECYCLE_INCOMPLETE);
    assert(events[count-1].operation_id == events[count-4].operation_id && !lc.active);
    before = count;
    lc_finish(pending, V3MF_LIFECYCLE_RETURNED);
    lc_save(0, 12, 3, 45);
    v3mf_lifecycle_drain();
    assert(count == before && !v3mf_lifecycle_service());
    free(image);
    puts("[lifecycle] PASS: ownership, nested operations, threads, unwind, backpressure, exit and rollback");
    return 0;
}
