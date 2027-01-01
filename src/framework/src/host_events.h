/* SPDX-License-Identifier: MIT
 * Host producers copy POD only. The message pump is the sole consumer.
 */
#ifndef V3MF_HOST_EVENTS_H
#define V3MF_HOST_EVENTS_H

#include <windows.h>
#include <stdatomic.h>
#include <string.h>
#include "v3mf_config.h"
#include "v3mf_ini.h"
#include "v3mf_services.h"
#include "lifecycle.h"
#include "startup.h"

enum { HOST_EVENT_CAPACITY = 64, HOST_EVENT_BYTES = 256 };

typedef struct {
    char name[96];
    size_t size;
    _Alignas(16) unsigned char payload[HOST_EVENT_BYTES];
} HostEvent;

static struct {
    SRWLOCK lock;
    HostEvent items[HOST_EVENT_CAPACITY];
    uint64_t generation;
    unsigned head;
    atomic_uint count; /* Empty polls take no lock. */
    int draining, stopped;
} host_events = {.lock = SRWLOCK_INIT};

static int v3mf_host_event_reserved(const char *name) {
    return v3mf_ascii_ieq(name, V3MF_EVENT_MAIN_READY) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_PLUGINS_LOADED) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_PROCESS_EXIT) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_CONFIG_RELOAD) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_PLUGIN_FAULTED) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_SERVICE_REMOVED) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_SESSION_RESET) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_HOOK_SAMPLE) ||
           v3mf_lifecycle_reserved(name) || v3mf_startup_reserved(name) ||
           v3mf_ascii_ieq(name, V3MF_EVENT_CONFIG_CHANGED);
}

V3MF_EXPORT int v3mf_post_host_event_main(const char *name, const void *payload, size_t size) {
    HostEvent event = {0};
    if (!name || !*name || strnlen(name, sizeof(event.name)) >= sizeof(event.name) ||
        size > sizeof(event.payload) || (size && !payload)) return V3MF_EARG;
    strcpy(event.name, name);
    event.size = size;
    if (size) memcpy(event.payload, payload, size);

    uint64_t generation = 0;
    if (v3mf_ascii_ieq(name, V3MF_EVENT_SESSION_RESET)) {
        V3SessionResetEventV1 reset;
        if (size != sizeof(reset)) return V3MF_EARG;
        memcpy(&reset, event.payload, sizeof(reset));
        if (reset.struct_size != sizeof(reset) || !reset.session_gen) return V3MF_EARG;
        generation = reset.session_gen;
    } else if (v3mf_host_event_reserved(name)) {
        return V3MF_EPERM;
    }

    int rc = V3MF_OK;
    AcquireSRWLockExclusive(&host_events.lock);
    if (host_events.stopped) {
        rc = V3MF_EBUSY;
    } else if (!generation && host_events.count == HOST_EVENT_CAPACITY) {
        rc = V3MF_EQUOTA;
    } else if (!generation || generation > host_events.generation) {
        /* Resets supersede all pending work, even at capacity. A delayed
         * producer must never replace a newer generation with an older one. */
        if (generation) {
            host_events.generation = generation;
            host_events.count = 0;
        }
        unsigned tail = (host_events.head + host_events.count) % HOST_EVENT_CAPACITY;
        host_events.items[tail] = event;
        ++host_events.count;
    }
    ReleaseSRWLockExclusive(&host_events.lock);
    return rc;
}

static void v3mf_host_events_drain(DWORD main_id, V3mfDeliverEvent deliver) {
    if (!host_events.count || !deliver || GetCurrentThreadId() != main_id) return;
    AcquireSRWLockExclusive(&host_events.lock);
    if (!host_events.draining) {
        host_events.draining = 1;
        /* A callback may enqueue or reset. Leave new work for the next poll. */
        uint64_t generation = host_events.generation;
        unsigned pending = host_events.count;
        while (pending-- && host_events.count && generation == host_events.generation) {
            HostEvent event = host_events.items[host_events.head];
            host_events.head = (host_events.head + 1) % HOST_EVENT_CAPACITY;
            --host_events.count;
            ReleaseSRWLockExclusive(&host_events.lock);
            deliver(event.name, event.size ? event.payload : NULL);
            AcquireSRWLockExclusive(&host_events.lock);
        }
        host_events.draining = 0;
    }
    ReleaseSRWLockExclusive(&host_events.lock);
}

static void v3mf_host_events_stop(void) {
    AcquireSRWLockExclusive(&host_events.lock);
    host_events.stopped = 1;
    host_events.count = 0;
    ReleaseSRWLockExclusive(&host_events.lock);
}

#endif
