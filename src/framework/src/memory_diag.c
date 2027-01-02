/* SPDX-License-Identifier: MIT
 * Process memory diagnostics service (v3mf.memory.v1).
 *
 * Guarantees:
 * - Zero static import of psapi.dll / GetProcessMemoryInfo (works when tests
 *   link only against kernel32/user32/advapi32/shell32).
 * - Dynamically resolves kernel32!K32GetProcessMemoryInfo first, falling back
 *   to LoadLibraryExW(L"psapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32).
 * - Completely independent of the built-in v3_memory optimization plugin.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string.h>
#include "memory_diag.h"

/* Exact Win64 binary layout of PROCESS_MEMORY_COUNTERS_EX without <psapi.h>. */
typedef struct V3mfProcessMemoryCountersEx {
    DWORD  cb;
    DWORD  PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivateUsage;
} V3mfProcessMemoryCountersEx;

V3MF_STATIC_ASSERT(sizeof(V3mfProcessMemoryCountersEx) == 80, "PROCESS_MEMORY_COUNTERS_EX Win64 size");
V3MF_STATIC_ASSERT(offsetof(V3mfProcessMemoryCountersEx, PrivateUsage) == 72, "PrivateUsage offset");

typedef BOOL (WINAPI *V3mfGetProcessMemoryInfoFn)(HANDLE process,
                                                   V3mfProcessMemoryCountersEx *counters,
                                                   DWORD cb);

static struct {
    const V3MF_API            *api;
    SRWLOCK                    lock;
    volatile LONG              started;
    volatile LONG              stopped;

    INIT_ONCE                  resolve_once;
    V3mfGetProcessMemoryInfoFn get_mem_info;
    int                        resolver_source; /* 0=none, 1=kernel32!K32, 2=psapi.dll */

    V3mfMemoryProviderFn       custom_provider;
    void                      *custom_ctx;
} g_mem;

static BOOL CALLBACK mem_resolve_once_cb(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once;
    (void)param;
    (void)context;

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) {
        FARPROC p = GetProcAddress(k32, "K32GetProcessMemoryInfo");
        if (p) {
            g_mem.get_mem_info = (V3mfGetProcessMemoryInfoFn)(uintptr_t)p;
            g_mem.resolver_source = 1;
            return TRUE;
        }
    }

    HMODULE psapi = GetModuleHandleW(L"psapi.dll");
    if (!psapi) {
        psapi = LoadLibraryExW(L"psapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (psapi) {
        FARPROC p = GetProcAddress(psapi, "GetProcessMemoryInfo");
        if (p) {
            g_mem.get_mem_info = (V3mfGetProcessMemoryInfoFn)(uintptr_t)p;
            g_mem.resolver_source = 2;
            return TRUE;
        }
    }

    g_mem.get_mem_info = NULL;
    g_mem.resolver_source = 0;
    return TRUE;
}

static int mem_query_process(V3MF_MemoryStats *out) {
    if (!out || out->struct_size < sizeof(V3MF_MemoryStats)) return V3MF_EARG;
    if (!InterlockedCompareExchange(&g_mem.started, 0, 0) ||
        InterlockedCompareExchange(&g_mem.stopped, 0, 0)) {
        return V3MF_EBUSY;
    }

    V3mfMemoryProviderFn provider = NULL;
    void *provider_ctx = NULL;
    AcquireSRWLockShared(&g_mem.lock);
    provider = g_mem.custom_provider;
    provider_ctx = g_mem.custom_ctx;
    ReleaseSRWLockShared(&g_mem.lock);

    if (provider) {
        V3MF_MemoryStats tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.struct_size = (uint32_t)sizeof(tmp);
        int rc = provider(&tmp, provider_ctx);
        if (rc != V3MF_OK) return rc;
        tmp.struct_size = (uint32_t)sizeof(V3MF_MemoryStats);
        *out = tmp;
        return V3MF_OK;
    }

    InitOnceExecuteOnce(&g_mem.resolve_once, mem_resolve_once_cb, NULL, NULL);
    if (!g_mem.get_mem_info) return V3MF_EFAIL;

    V3mfProcessMemoryCountersEx pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = (DWORD)sizeof(pmc);
    if (!g_mem.get_mem_info(GetCurrentProcess(), &pmc, pmc.cb)) {
        return V3MF_EFAIL;
    }

    out->struct_size = (uint32_t)sizeof(V3MF_MemoryStats);
    out->page_fault_count = (uint32_t)pmc.PageFaultCount;
    out->private_bytes = (uint64_t)pmc.PrivateUsage;
    out->working_set_bytes = (uint64_t)pmc.WorkingSetSize;
    out->peak_working_set_bytes = (uint64_t)pmc.PeakWorkingSetSize;
    out->pagefile_bytes = (uint64_t)pmc.PagefileUsage;
    return V3MF_OK;
}

void v3mf_memory_start(const V3MF_API *api) {
    memset(&g_mem, 0, sizeof(g_mem));
    InitializeSRWLock(&g_mem.lock);
    InitOnceInitialize(&g_mem.resolve_once);
    g_mem.api = api;
    InterlockedExchange(&g_mem.started, 1);
}

void v3mf_memory_set_provider(V3mfMemoryProviderFn provider, void *ctx) {
    if (!InterlockedCompareExchange(&g_mem.started, 0, 0)) return;
    AcquireSRWLockExclusive(&g_mem.lock);
    g_mem.custom_provider = provider;
    g_mem.custom_ctx = ctx;
    ReleaseSRWLockExclusive(&g_mem.lock);
}

void v3mf_memory_stop(void) {
    if (!InterlockedCompareExchange(&g_mem.started, 0, 0)) return;
    InterlockedExchange(&g_mem.stopped, 1);
}

const V3MF_Memory *v3mf_memory_service(void) {
    static const V3MF_Memory service = {
        (uint32_t)sizeof(V3MF_Memory),
        V3MF_MEMORY_VERSION,
        mem_query_process
    };
    if (!InterlockedCompareExchange(&g_mem.started, 0, 0) ||
        InterlockedCompareExchange(&g_mem.stopped, 0, 0)) {
        return NULL;
    }
    return &service;
}
