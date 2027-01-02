/* SPDX-License-Identifier: MIT
 * Optional, read-only provider. Never dereference a custom event payload
 * or retain a service pointer after returning from the callback.
 */
#include "v3mf_errors.h"
#include <windows.h>

#define TAG "example.errors"
V3MF_PLUGIN_MANIFEST_EX(TAG,"1.0.0","V3MF","Read-only script error summary",
                        NULL,NULL,"none",V3MF_FLAG_NONE,2u);

static const V3MF_API *host;
static volatile LONG pending = 1, revisions;

static void changed(const char *name, void *data, void *user) {
    (void)name; (void)data; (void)user;
    InterlockedExchange(&pending,2); /* a notification, rather than the initial probe */
}

static int query(V3MF_ErrorSummary *s, V3MF_ErrorEntry *first) {
    const V3MF_Errors *e = v3mf_errors_get(host);
    if (!e) return V3MF_ENOTFOUND;
    s->struct_size = sizeof(*s);
    int rc = e->summary(s);
    if (rc || !s->distinct) return rc;
    uint32_t count = 0;
    return e->read(s->revision,1,first,1,sizeof(*first),&count);
}

static void frame(void *user) {
    (void)user;
    static uint64_t last;
    static int logged;
    LONG reason = InterlockedExchange(&pending,0);
    if (!reason) return;
    V3MF_ErrorSummary s;
    V3MF_ErrorEntry first = {0};
    int rc = query(&s,&first);
    if (rc == V3MF_EBUSY) InterlockedCompareExchange(&pending,reason,0);
    if (!rc && last != s.revision) {
        last = s.revision;
        InterlockedIncrement(&revisions);
    }
    if (!rc && reason == 2 && !logged) {
        logged = 1;
        host->log(V3MF_LOG_INFO,TAG,"First change notification: revision=%llu records=%llu",s.revision,s.records);
    }
}

static void status(const char *args, void *user) {
    (void)args; (void)user;
    V3MF_ErrorSummary s;
    V3MF_ErrorEntry first = {0};
    if (query(&s,&first)) host->print("No snapshot available\n");
    else host->print("updates=%ld records=%llu unread=%llu first_line=%u\n",
                     InterlockedCompareExchange(&revisions,0,0),s.records,s.unread,first.line);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!V3MF_HAS(api,on_event) || !V3MF_HAS(api,on_frame) || !V3MF_HAS(api,register_command) ||
        !V3MF_HAS(api,log) || !V3MF_HAS(api,print)) return V3MF_ENOTFOUND;
    host = api;
    int rc = api->on_event(V3MF_EVENT_ERRORS_CHANGED,changed,NULL);
    if (!rc) rc = api->on_frame(frame,NULL);
    if (!rc) rc = api->register_command("errorstats","Show script error summary",status,NULL);
    return rc;
}
