/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "v3mf_sdk.h"
#include "v3mf_testkit.h"

static const V3MF_API *host;
static int frames, events, jobs;
static void tick(void *user) {
    assert(user == &frames);
    assert(host->off_frame(tick, user) == V3MF_OK);
    assert(v3mf_testkit_step() == V3MF_EBUSY);
    ++frames;
}
static void task(void *user) {
    assert(user == &jobs);
    if (!jobs++) assert(!host->run_on_main(task, user));
}
static void event(const char *name, void *data, void *user) {
    assert(data == &jobs && user == &events);
    assert(host->off_event(name, event, user) == V3MF_OK);
    ++events;
}
static void status(const char *args, void *user) {
    assert(user == &jobs && host->exec_command("status") == V3MF_EBUSY);
    host->print("value=%s", args);
}
static void capture(const char *text, void *user) {
    assert(!strcmp(text,"value=a b"));
    ++*(int *)user;
}
static uint64_t count(void) { return 7; }

int main(void) {
    assert(v3mf_testkit_step() == V3MF_EPERM);
    host = v3mf_testkit_open_mock(1);
    assert(host && host->load_mode() == V3MF_MODE_OFFLINE_TESTKIT && !host->image_base());
    assert(!v3mf_sdk_services(NULL) && !v3mf_sdk_services(host));
    assert(v3mf_sdk_is_main(host, GetCurrentThreadId()) && !v3mf_sdk_is_main(host, 0));
    assert(!strcmp(v3mf_result_name(-36), "V3MF_OBJECT_ESTALE"));
    V3MF_Lifecycle service = {sizeof(service), 1, count, count};
    const char *name = V3MF_LIFECYCLE_SERVICE;
    assert(host->register_service(name, &service) == V3MF_EPERM);
    assert(host->emit_event(V3MF_EVENT_PLUGINS_LOADED, NULL) == V3MF_EPERM);
    assert(!v3mf_testkit_emit(V3MF_EVENT_PLUGINS_LOADED, NULL));
    assert(!v3mf_testkit_provide(name, &service));
    assert(v3mf_testkit_provide(name, &service) == V3MF_EEXIST);
    assert(v3mf_sdk_services(host) == V3MF_SDK_LIFECYCLE);
    assert(v3mf_lifecycle_get(host)->generation() == 7);
    service.version = 2;
    assert(!v3mf_lifecycle_get(host));
    service.version = 1;
    --service.struct_size;
    assert(!v3mf_lifecycle_get(host));
    ++service.struct_size;
    service.generation = NULL;
    assert(!v3mf_lifecycle_get(host));
    assert(!v3mf_testkit_withdraw(name));
    assert(!v3mf_service_checked(host, name, 1, sizeof(service)));
    V3MF_API old = *host;
    old.struct_size = offsetof(V3MF_API,get_service) + sizeof(old.get_service) - 1;
    assert(!v3mf_sdk_services(&old));
    assert(!host->on_frame(tick, &frames) && !host->run_on_main(task, &jobs));
    assert(!v3mf_testkit_step() && frames == 1 && jobs == 2);
    assert(!v3mf_testkit_step() && frames == 1 && jobs == 2 && !g_v3mf_tk_.pending);
    assert(!host->on_event("demo", event, &events));
    assert(!host->emit_event("demo", &jobs) && !host->emit_event("demo", &jobs) && events == 1);
    int calls = 0;
    assert(!host->register_command("status", NULL, status, &jobs));
    assert(host->register_command("STATUS", "", status, NULL) == V3MF_EEXIST);
    assert(!host->exec_capture(" status   a b", capture, &calls) && calls == 1);
    assert(!host->unregister_command("status"));
    assert(host->exec_command("status") == V3MF_ENOTFOUND);
    for (int i = 0; i < V3MF_QUOTA_EVENTS; ++i) assert(!host->on_event("demo", event, NULL));
    assert(host->on_event("extra", event, NULL) == V3MF_EQUOTA);
    v3mf_testkit_close();
    assert(v3mf_testkit_step() == V3MF_EPERM);
    puts("[devkit] PASS: optional tables, task pump, event, command and removal");
    return 0;
}
