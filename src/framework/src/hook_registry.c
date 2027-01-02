/* Internal V3TaskQueue / V3ModFramework ownership protocol. SPDX-License-Identifier: MIT
 * Compiled into both DLLs. Only registration and inspection touch this table.
 * Never hold its lock across MinHook, module discovery or plugin callbacks. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "hook_registry.h"

#define ENTRY_LIMIT 2048u
typedef struct {
    V3MF_HookInfo info;
    const void *manager;
    v3_counter_fn read;
} Entry;
typedef struct {
    SRWLOCK lock;
    SRWLOCK writer;
    unsigned count;
    Entry entries[ENTRY_LIMIT];
} Registry;

static Registry local;
static PVOID volatile selected;
typedef Registry *(WINAPI *GetRegistry)(size_t);

/* Only look at already loaded peers. Keep the peer's storage and counters resident.
 * A mismatched peer must not silently create a second registry. */
static Registry *peer(HMODULE module, const char *symbol) {
    FARPROC proc = GetProcAddress(module, symbol);
    HMODULE pinned;
    if (!proc || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)proc, &pinned)) return NULL;
    GetRegistry get;
    memcpy(&get, &proc, sizeof(get));
    return get(sizeof(Registry));
}

#ifdef V3_TASK_QUEUE
/* Leaf accessor. Never call back into the host from this function. */
__declspec(dllexport) Registry *WINAPI V3TaskHookStorageV1(size_t bytes) {
    return bytes == sizeof(local) ? &local : NULL;
}

static Registry *resolve(void) {
    static const LPCWSTR hosts[] = {L"V3ModFramework.dll", L"v3mod_framework.dll",
                                    L"version_orig.dll", L"version.dll"};
    for (unsigned i = 0; i < ARRAYSIZE(hosts); ++i) {
        HMODULE host = GetModuleHandleW(hosts[i]);
        if (host && GetProcAddress(host, "v3mf_host_init_sync"))
            return peer(host, "v3mf_hook_registry_v1");
    }
    return &local;
}
#else
static Registry *resolve(void) {
    HMODULE queue = GetModuleHandleW(L"V3TaskQueue.dll");
    return queue ? peer(queue, "V3TaskHookStorageV1") : &local;
}
#endif

static Registry *registry(void) {
    Registry *r = (Registry *)InterlockedCompareExchangePointer(&selected, NULL, NULL);
    if (r) return r;
    r = resolve();
    if (!r) return NULL;
    Registry *first = (Registry *)InterlockedCompareExchangePointer(&selected, r, NULL);
    return first ? first : r;
}

#ifndef V3_TASK_QUEUE
/* If the host started alone it keeps its table when the queue arrives. Otherwise
 * both use the queue storage, including concurrent initialization. */
__declspec(dllexport) Registry *WINAPI v3mf_hook_registry_v1(size_t bytes) {
    return bytes == sizeof(local) ? registry() : NULL;
}
#endif

/* Serialise thread suspension and page-protection changes across engines.
 * Readers never take this lock. If resolution fails, claims still fail closed. */
SRWLOCK *v3_hook_writer_lock(void) {
    Registry *r = registry();
    return r ? &r->writer : &local.writer;
}

int v3_hook_claim(const void *target, uint32_t kind, size_t patch_size) {
    uintptr_t first = (uintptr_t)target;
    size_t len = patch_size;
    if (kind != V3MF_HOOK_PATCH) {
        /* Cover both x64 MinHook layouts: five bytes at entry, or a hot-patch
         * jump five bytes above plus a short jump at entry. Do not read padding. */
        if (first < 5) return V3MF_EARG;
        first -= 5;
        len = 10;
    }
    if (!target || !len || len > UINTPTR_MAX - first) return V3MF_EARG;
    Registry *r = registry();
    if (!r) return V3MF_EHOOK_CONFLICT;
    AcquireSRWLockExclusive(&r->lock);
    int rc = V3MF_EQUOTA;
    for (unsigned i = 0; i < r->count; ++i) {
        const V3MF_HookInfo *info = &r->entries[i].info;
        uintptr_t other = (uintptr_t)info->protected_begin;
        if (first < other + info->protected_size && other < first + len) {
            rc = V3MF_EHOOK_CONFLICT;
            goto done;
        }
    }
    if (r->count < ENTRY_LIMIT) {
        Entry *e = &r->entries[r->count++];
        memset(e, 0, sizeof(*e));
        e->manager = &local;
        e->info.struct_size = sizeof(e->info);
        e->info.kind = kind;
        e->info.state = V3MF_HOOK_PREPARED;
        e->info.target = target;
        e->info.protected_begin = (const void *)first;
        e->info.protected_size = len;
        e->info.writers = 1;
        rc = V3MF_OK;
    }
done:
    ReleaseSRWLockExclusive(&r->lock);
    return rc;
}

/* A NULL target is the MinHook all-hooks operation, scoped to this module. */
void v3_hook_update(const void *target, uint32_t kind, uint32_t state, unsigned writers) {
    Registry *r = registry();
    if (!r) return;
    AcquireSRWLockExclusive(&r->lock);
    for (unsigned i = r->count; i > 0; --i) {
        Entry *e = &r->entries[i - 1];
        if (e->manager != &local || e->info.kind != kind ||
            (target && e->info.target != target)) continue;
        if (state) {
            e->info.state = state;
            e->info.writers = writers;
        } else {
            *e = r->entries[--r->count];
        }
    }
    ReleaseSRWLockExclusive(&r->lock);
}

void v3_hook_release(const void *target, uint32_t kind) {
    v3_hook_update(target, kind, 0, 0);
}

void v3_hook_counter(const void *target, const char *name, v3_counter_fn read) {
    Registry *r = registry();
    if (!r || !name || !read || strlen(name) >= sizeof(r->entries[0].info.counter)) return;
    AcquireSRWLockExclusive(&r->lock);
    for (unsigned i = 0; i < r->count; ++i) {
        Entry *e = &r->entries[i];
        if (e->manager == &local && e->info.kind == V3MF_HOOK_TASK && e->info.target == target) {
            memcpy(e->info.counter, name, strlen(name) + 1);
            e->read = read;
            break;
        }
    }
    ReleaseSRWLockExclusive(&r->lock);
}

/* The only readers are built-in relaxed atomic loads, never third-party code. */
static V3MF_HookInfo snapshot(const Entry *e) {
    V3MF_HookInfo info = e->info;
    if (e->read) info.value = e->read();
    return info;
}

int v3_hook_query(const void *target, V3MF_HookInfo *info) {
    if (!target || !info || info->struct_size < sizeof(*info)) return V3MF_EARG;
    Registry *r = registry();
    if (!r) return V3MF_EFAIL;
    V3MF_HookInfo copy;
    int result = V3MF_ENOTFOUND;
    AcquireSRWLockShared(&r->lock);
    for (unsigned i = 0; i < r->count; ++i) {
        if (r->entries[i].info.target != target) continue;
        copy = snapshot(&r->entries[i]);
        result = V3MF_OK;
        break;
    }
    ReleaseSRWLockShared(&r->lock);
    /* Never write to a caller-owned buffer under the registry lock. */
    if (result == V3MF_OK) *info = copy;
    return result;
}

int v3_hook_enum(v3mf_enum_hook_fn fn, void *user) {
    if (!fn) return V3MF_EARG;
    Registry *r = registry();
    if (!r) return V3MF_EFAIL;
    V3MF_HookInfo *list = (V3MF_HookInfo *)malloc(ENTRY_LIMIT * sizeof(*list));
    if (!list) return V3MF_EFAIL;
    AcquireSRWLockShared(&r->lock);
    unsigned count = r->count;
    for (unsigned i = 0; i < count; ++i) list[i] = snapshot(&r->entries[i]);
    ReleaseSRWLockShared(&r->lock);
    for (unsigned i = 0; i < count; ++i) fn(&list[i], user);
    free(list);
    return (int)count;
}
