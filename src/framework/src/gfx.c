/* SPDX-License-Identifier: MIT
 * Shared graphics host service (v3mf.gfx.v1).
 *
 * Guarantees:
 * - Strictly on-demand: zero DXGI hooks, zero D3D11 resources, and zero
 *   graphics DLL loads until at least one V3MF_CAP_GFX subscriber attaches.
 * - Zero static imports of d3d11.dll / dxgi.dll (dynamic resolution via
 *   GetModuleHandleW / LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_SYSTEM32)).
 * - Default DXGI hooks are owned by the host (owner = NULL via safe_hook),
 *   never attributed to the first subscribing plugin and never requiring
 *   V3MF_CAP_HOOK on graphics-only plugins.
 * - Strict unidirectional lock order: lifecycle_lock -> sub_lock.
 *   wndproc_lock is a standalone leaf lock.
 * - Never shares a C++ ImGuiContext* across DLLs; coordinates plugins through
 *   C-ABI Present/Resize/DeviceReset/WndProc/Hotkey callbacks under Win64 SEH.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string.h>
#include "gfx.h"

#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
#include "safe_hook.h"
#endif

#define V3MF_GFX_MAX_SUBS       64u
#define V3MF_GFX_PER_OWNER_MAX  16u

#define V3MF_DXGI_ERR_DEVICE_REMOVED ((int32_t)0x887A0005L)
#define V3MF_DXGI_ERR_DEVICE_RESET   ((int32_t)0x887A0007L)

typedef struct GfxPresentSub {
    int                 in_use;
    HMODULE             owner;
    v3mf_gfx_present_fn fn;
    void               *user;
    int32_t             order;
    uint32_t            phase;
    uint64_t            seq;
} GfxPresentSub;

typedef struct GfxResizeSub {
    int                in_use;
    HMODULE            owner;
    v3mf_gfx_resize_fn fn;
    void              *user;
    uint64_t           seq;
} GfxResizeSub;

typedef struct GfxDeviceSub {
    int                in_use;
    HMODULE            owner;
    v3mf_gfx_device_fn fn;
    void              *user;
    uint64_t           seq;
} GfxDeviceSub;

typedef struct GfxWndProcSub {
    int                 in_use;
    HMODULE             owner;
    v3mf_gfx_wndproc_fn fn;
    void               *user;
    int32_t             order;
    uint64_t            seq;
} GfxWndProcSub;

typedef struct GfxHotkeySub {
    int                in_use;
    HMODULE            owner;
    uint32_t           vk;
    uint32_t           modifiers;
    v3mf_gfx_hotkey_fn fn;
    void              *user;
    uint64_t           seq;
} GfxHotkeySub;

/* Minimal Win64 COM definitions to avoid static d3d11.h / dxgi.h dependencies. */
typedef struct GfxGuid {
    uint32_t d1;
    uint16_t d2;
    uint16_t d3;
    uint8_t  d4[8];
} GfxGuid;

typedef struct GfxDxgiModeDesc {
    uint32_t Width;
    uint32_t Height;
    uint32_t RefreshRateNum;
    uint32_t RefreshRateDen;
    uint32_t Format;
    uint32_t ScanlineOrdering;
    uint32_t Scaling;
} GfxDxgiModeDesc;

typedef struct GfxDxgiSampleDesc {
    uint32_t Count;
    uint32_t Quality;
} GfxDxgiSampleDesc;

typedef struct GfxDxgiSwapChainDesc {
    GfxDxgiModeDesc   BufferDesc;
    GfxDxgiSampleDesc SampleDesc;
    uint32_t          BufferUsage;
    uint32_t          BufferCount;
    HWND              OutputWindow;
    BOOL              Windowed;
    uint32_t          SwapEffect;
    uint32_t          Flags;
} GfxDxgiSwapChainDesc;

typedef int32_t (WINAPI *GfxQueryInterfaceFn)(void *self, const GfxGuid *riid, void **ppv);
typedef uint32_t (WINAPI *GfxReleaseFn)(void *self);
typedef int32_t (WINAPI *GfxGetDeviceFn)(void *self, const GfxGuid *riid, void **ppv);
typedef int32_t (WINAPI *GfxPresentFn)(void *self, uint32_t sync_interval, uint32_t flags);
typedef int32_t (WINAPI *GfxGetDescFn)(void *self, GfxDxgiSwapChainDesc *desc);
typedef int32_t (WINAPI *GfxResizeBuffersFn)(void *self, uint32_t buf_count, uint32_t width,
                                             uint32_t height, uint32_t format, uint32_t flags);
typedef int32_t (WINAPI *GfxPresent1Fn)(void *self, uint32_t sync_interval, uint32_t flags,
                                        const void *present_params);
typedef void    (WINAPI *GfxGetImmediateContextFn)(void *self, void **ppctx);
typedef int32_t (WINAPI *GfxD3D11CreateDeviceAndSwapChainFn)(
    void *adapter, uint32_t driver_type, HMODULE software, uint32_t flags,
    const uint32_t *feature_levels, uint32_t level_count, uint32_t sdk_version,
    const GfxDxgiSwapChainDesc *swap_desc, void **pp_swap_chain, void **pp_device,
    uint32_t *out_feature_level, void **pp_context);

static const GfxGuid kIidId3d11Device = {
    0xdb6f6ddbu, 0xac77u, 0x4e88u, {0x82u, 0x53u, 0x81u, 0x9du, 0xf9u, 0xbbu, 0xf1u, 0x40u}
};
static const GfxGuid kIidIdxgiSwapChain1 = {
    0x790a45f7u, 0x0d42u, 0x4876u, {0x98u, 0x3au, 0x0au, 0x55u, 0xcfu, 0xe6u, 0xf4u, 0xaau}
};

/* Static persistent hook trampolines (passed directly to hook_raw so the slot
 * is populated BEFORE MH_EnableHook activates; atomically read on hot paths
 * and never cleared to NULL). */
static void *g_gfx_orig_present = NULL;
static void *g_gfx_orig_present1 = NULL;
static void *g_gfx_orig_resize = NULL;
static void *g_gfx_hook_target_present = NULL;
static void *g_gfx_hook_target_present1 = NULL;
static void *g_gfx_hook_target_resize = NULL;

static struct {
    const V3MF_API *api;
    V3mfGfxCaller   caller;
    V3mfGfxSwap     swap;
    V3mfGfxFault    fault;

    /* Strict lock order: lifecycle_lock -> sub_lock. wndproc_lock is a leaf lock. */
    SRWLOCK         lifecycle_lock;
    SRWLOCK         sub_lock;
    SRWLOCK         wndproc_lock;

    GfxPresentSub   present_subs[V3MF_GFX_MAX_SUBS];
    GfxResizeSub    resize_subs[V3MF_GFX_MAX_SUBS];
    GfxDeviceSub    device_subs[V3MF_GFX_MAX_SUBS];
    GfxWndProcSub   wndproc_subs[V3MF_GFX_MAX_SUBS];
    GfxHotkeySub    hotkey_subs[V3MF_GFX_MAX_SUBS];

    uint64_t        next_seq;
    uint32_t        total_subs;
    volatile LONG   started;
    volatile LONG   stopped;
    volatile LONG   backend_attached;
    volatile LONG   device_lost_state;
    volatile LONG64 frame_counter;

    int             has_custom_backend;
    V3mfGfxBackend  custom_backend;

    int             has_hook_ops;
    V3mfGfxHookOps  hook_ops;

    /* Shared WndProc subclass state (orig_wndproc is atomic and never cleared on detach). */
    void *volatile  subclassed_hwnd;
    void *volatile  orig_wndproc;
    void *volatile  last_device;
    void *volatile  primary_swap_chain;
    void *volatile  primary_hwnd;
    void *volatile  device_lost_hook;
} g_gfx;

/* Per-thread reentrancy guard for Present / Present1 nesting (e.g. DXGI or Steam/RTSS
 * calling Present1 from inside Present). Uses OS TLS directly (zero emutls/atexit). */
static INIT_ONCE g_gfx_tls_once = INIT_ONCE_STATIC_INIT;
static DWORD     g_gfx_present_tls = TLS_OUT_OF_INDEXES;

static BOOL CALLBACK gfx_init_tls_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    g_gfx_present_tls = TlsAlloc();
    return TRUE;
}

static DWORD gfx_get_present_tls(void) {
    InitOnceExecuteOnce(&g_gfx_tls_once, gfx_init_tls_once, NULL, NULL);
    return g_gfx_present_tls;
}

static void *gfx_atomic_load_ptr(void *volatile *slot) {
    return InterlockedCompareExchangePointer((PVOID volatile *)slot, NULL, NULL);
}

static void *gfx_atomic_load_static_ptr(void **slot) {
    return InterlockedCompareExchangePointer((PVOID volatile *)slot, NULL, NULL);
}

static void gfx_atomic_store_ptr(void *volatile *slot, void *val) {
    InterlockedExchangePointer((PVOID volatile *)slot, val);
}

static int gfx_default_attach(void *ctx);
static void gfx_default_detach(void *ctx);

static int gfx_owner_in_list(const HMODULE *list, uint32_t count, HMODULE owner) {
    for (uint32_t i = 0; i < count; ++i) {
        if (list[i] == owner) return 1;
    }
    return 0;
}

static void gfx_record_faulted_owner(HMODULE *list, uint32_t *count, uint32_t cap, HMODULE owner) {
    if (!owner || *count >= cap || gfx_owner_in_list(list, *count, owner)) return;
    list[(*count)++] = owner;
}

static void gfx_handle_callback_fault(HMODULE owner, uint32_t exc_code, const char *stage) {
    if (owner) {
        v3mf_gfx_disable(owner);
    }
    if (g_gfx.fault) {
        g_gfx.fault(owner, exc_code, stage);
    }
}

/* Caller MUST hold lifecycle_lock exclusively and MUST NOT hold sub_lock. */
static void gfx_detach_locked(void) {
    if (!InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0)) return;
    InterlockedExchange(&g_gfx.backend_attached, 0);
    if (g_gfx.has_custom_backend) {
        if (g_gfx.custom_backend.detach) {
            g_gfx.custom_backend.detach(g_gfx.custom_backend.ctx);
        }
    } else {
        gfx_default_detach(NULL);
    }
}

/* Attempts to attach backend when transitioning 0 -> 1 subscribers.
 * Enforces lock order lifecycle_lock -> sub_lock and closes the 0<->1 TOCTOU
 * window by re-checking total_subs and stopped both before and after attach(). */
static int gfx_attach_if_needed(void) {
    AcquireSRWLockExclusive(&g_gfx.lifecycle_lock);
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        ReleaseSRWLockExclusive(&g_gfx.lifecycle_lock);
        return V3MF_EBUSY;
    }

    AcquireSRWLockShared(&g_gfx.sub_lock);
    uint32_t subs_before = g_gfx.total_subs;
    ReleaseSRWLockShared(&g_gfx.sub_lock);
    if (subs_before == 0u) {
        ReleaseSRWLockExclusive(&g_gfx.lifecycle_lock);
        return V3MF_OK;
    }

    if (InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0)) {
        ReleaseSRWLockExclusive(&g_gfx.lifecycle_lock);
        return V3MF_OK;
    }

    int rc = V3MF_OK;
    if (g_gfx.has_custom_backend) {
        if (g_gfx.custom_backend.attach) {
            rc = g_gfx.custom_backend.attach(g_gfx.custom_backend.ctx);
        }
    } else {
        rc = gfx_default_attach(NULL);
    }

    if (rc == V3MF_OK) {
        InterlockedExchange(&g_gfx.backend_attached, 1);

        AcquireSRWLockShared(&g_gfx.sub_lock);
        uint32_t subs_after = g_gfx.total_subs;
        ReleaseSRWLockShared(&g_gfx.sub_lock);
        int stopped_now = InterlockedCompareExchange(&g_gfx.stopped, 0, 0) != 0;

        if (subs_after == 0u || stopped_now) {
            gfx_detach_locked();
            if (stopped_now) rc = V3MF_EBUSY;
        }
    }

    ReleaseSRWLockExclusive(&g_gfx.lifecycle_lock);
    return rc;
}

/* Re-checks total_subs == 0 under lifecycle_lock -> sub_lock before detaching. */
static void gfx_detach_if_empty(void) {
    AcquireSRWLockExclusive(&g_gfx.lifecycle_lock);
    AcquireSRWLockShared(&g_gfx.sub_lock);
    uint32_t remaining = g_gfx.total_subs;
    ReleaseSRWLockShared(&g_gfx.sub_lock);
    if (remaining == 0u) {
        gfx_detach_locked();
    }
    ReleaseSRWLockExclusive(&g_gfx.lifecycle_lock);
}

static HMODULE gfx_require_caller(void) {
    if (!InterlockedCompareExchange(&g_gfx.started, 0, 0) ||
        InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        return NULL;
    }
    return g_gfx.caller ? g_gfx.caller() : NULL;
}

/* ---- SEH callback wrappers ---- */

static int gfx_invoke_present_seh(HMODULE owner, v3mf_gfx_present_fn fn,
                                  const V3MF_GfxFrame *frame, void *user,
                                  uint32_t *out_code) {
    HMODULE prev = g_gfx.swap ? g_gfx.swap(owner) : NULL;
    volatile uint32_t code = 0;
    volatile int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(frame, user);
    } __except (code = (uint32_t)GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(frame, user);
#endif
    if (g_gfx.swap) g_gfx.swap(prev);
    if (out_code) *out_code = code;
    return faulted;
}

static int gfx_invoke_resize_seh(HMODULE owner, v3mf_gfx_resize_fn fn,
                                 uint32_t width, uint32_t height, int is_before,
                                 void *user, uint32_t *out_code) {
    HMODULE prev = g_gfx.swap ? g_gfx.swap(owner) : NULL;
    volatile uint32_t code = 0;
    volatile int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(width, height, is_before, user);
    } __except (code = (uint32_t)GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(width, height, is_before, user);
#endif
    if (g_gfx.swap) g_gfx.swap(prev);
    if (out_code) *out_code = code;
    return faulted;
}

static int gfx_invoke_device_seh(HMODULE owner, v3mf_gfx_device_fn fn,
                                 int is_lost, void *user, uint32_t *out_code) {
    HMODULE prev = g_gfx.swap ? g_gfx.swap(owner) : NULL;
    volatile uint32_t code = 0;
    volatile int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(is_lost, user);
    } __except (code = (uint32_t)GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(is_lost, user);
#endif
    if (g_gfx.swap) g_gfx.swap(prev);
    if (out_code) *out_code = code;
    return faulted;
}

static int gfx_invoke_wndproc_seh(HMODULE owner, v3mf_gfx_wndproc_fn fn,
                                  void *hwnd, uint32_t msg, uintptr_t wparam,
                                  intptr_t lparam, V3MF_GfxInputResult *res,
                                  void *user, uint32_t *out_code) {
    HMODULE prev = g_gfx.swap ? g_gfx.swap(owner) : NULL;
    volatile uint32_t code = 0;
    volatile int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(hwnd, msg, wparam, lparam, res, user);
    } __except (code = (uint32_t)GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(hwnd, msg, wparam, lparam, res, user);
#endif
    if (g_gfx.swap) g_gfx.swap(prev);
    if (out_code) *out_code = code;
    return faulted;
}

static int gfx_invoke_hotkey_seh(HMODULE owner, v3mf_gfx_hotkey_fn fn,
                                 uint32_t vk, uint32_t modifiers, int is_down,
                                 void *user, int *out_consumed, uint32_t *out_code) {
    HMODULE prev = g_gfx.swap ? g_gfx.swap(owner) : NULL;
    volatile uint32_t code = 0;
    volatile int faulted = 0;
    volatile int consumed = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        consumed = fn(vk, modifiers, is_down, user) ? 1 : 0;
    } __except (code = (uint32_t)GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
        consumed = 0;
    }
#else
    consumed = fn(vk, modifiers, is_down, user) ? 1 : 0;
#endif
    if (g_gfx.swap) g_gfx.swap(prev);
    if (out_consumed) *out_consumed = consumed;
    if (out_code) *out_code = code;
    return faulted;
}

/* ---- Public V3MF_Gfx API methods ---- */

static int gfx_subscribe_present(v3mf_gfx_present_fn fn, void *user, int32_t order, uint32_t phase) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn || (phase != V3MF_GFX_PHASE_PRE && phase != V3MF_GFX_PHASE_POST)) return V3MF_EARG;

    int slot_idx = -1;
    uint64_t my_seq = 0;

    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EBUSY;
    }
    uint32_t owner_count = 0;
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxPresentSub *s = &g_gfx.present_subs[i];
        if (!s->in_use) {
            if (slot_idx < 0) slot_idx = (int)i;
            continue;
        }
        if (s->owner == owner) {
            ++owner_count;
            if (s->fn == fn && s->user == user && s->phase == phase) {
                ReleaseSRWLockExclusive(&g_gfx.sub_lock);
                return V3MF_EEXIST;
            }
        }
    }
    if (slot_idx < 0 || owner_count >= V3MF_GFX_PER_OWNER_MAX) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EQUOTA;
    }
    GfxPresentSub *dst = &g_gfx.present_subs[slot_idx];
    my_seq = ++g_gfx.next_seq;
    dst->in_use = 1;
    dst->owner = owner;
    dst->fn = fn;
    dst->user = user;
    dst->order = order;
    dst->phase = phase;
    dst->seq = my_seq;
    ++g_gfx.total_subs;
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (!InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0)) {
        int rc = gfx_attach_if_needed();
        if (rc != V3MF_OK) {
            AcquireSRWLockExclusive(&g_gfx.sub_lock);
            if (dst->in_use && dst->seq == my_seq) {
                memset(dst, 0, sizeof(*dst));
                if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            }
            ReleaseSRWLockExclusive(&g_gfx.sub_lock);
            return rc;
        }
    }
    return V3MF_OK;
}

static int gfx_unsubscribe_present(v3mf_gfx_present_fn fn, void *user) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn) return V3MF_EARG;

    uint32_t removed = 0;
    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxPresentSub *s = &g_gfx.present_subs[i];
        if (s->in_use && s->owner == owner && s->fn == fn && s->user == user) {
            memset(s, 0, sizeof(*s));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            ++removed;
        }
    }
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (removed == 0) return V3MF_ENOTFOUND;
    gfx_detach_if_empty();
    return V3MF_OK;
}

static int gfx_subscribe_resize(v3mf_gfx_resize_fn fn, void *user) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn) return V3MF_EARG;

    int slot_idx = -1;
    uint64_t my_seq = 0;

    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EBUSY;
    }
    uint32_t owner_count = 0;
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxResizeSub *s = &g_gfx.resize_subs[i];
        if (!s->in_use) {
            if (slot_idx < 0) slot_idx = (int)i;
            continue;
        }
        if (s->owner == owner) {
            ++owner_count;
            if (s->fn == fn && s->user == user) {
                ReleaseSRWLockExclusive(&g_gfx.sub_lock);
                return V3MF_EEXIST;
            }
        }
    }
    if (slot_idx < 0 || owner_count >= V3MF_GFX_PER_OWNER_MAX) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EQUOTA;
    }
    GfxResizeSub *dst = &g_gfx.resize_subs[slot_idx];
    my_seq = ++g_gfx.next_seq;
    dst->in_use = 1;
    dst->owner = owner;
    dst->fn = fn;
    dst->user = user;
    dst->seq = my_seq;
    ++g_gfx.total_subs;
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (!InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0)) {
        int rc = gfx_attach_if_needed();
        if (rc != V3MF_OK) {
            AcquireSRWLockExclusive(&g_gfx.sub_lock);
            if (dst->in_use && dst->seq == my_seq) {
                memset(dst, 0, sizeof(*dst));
                if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            }
            ReleaseSRWLockExclusive(&g_gfx.sub_lock);
            return rc;
        }
    }
    return V3MF_OK;
}

static int gfx_unsubscribe_resize(v3mf_gfx_resize_fn fn, void *user) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn) return V3MF_EARG;

    uint32_t removed = 0;
    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxResizeSub *s = &g_gfx.resize_subs[i];
        if (s->in_use && s->owner == owner && s->fn == fn && s->user == user) {
            memset(s, 0, sizeof(*s));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            ++removed;
        }
    }
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (removed == 0) return V3MF_ENOTFOUND;
    gfx_detach_if_empty();
    return V3MF_OK;
}

static int gfx_subscribe_device_reset(v3mf_gfx_device_fn fn, void *user) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn) return V3MF_EARG;

    int slot_idx = -1;
    uint64_t my_seq = 0;

    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EBUSY;
    }
    uint32_t owner_count = 0;
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxDeviceSub *s = &g_gfx.device_subs[i];
        if (!s->in_use) {
            if (slot_idx < 0) slot_idx = (int)i;
            continue;
        }
        if (s->owner == owner) {
            ++owner_count;
            if (s->fn == fn && s->user == user) {
                ReleaseSRWLockExclusive(&g_gfx.sub_lock);
                return V3MF_EEXIST;
            }
        }
    }
    if (slot_idx < 0 || owner_count >= V3MF_GFX_PER_OWNER_MAX) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EQUOTA;
    }
    GfxDeviceSub *dst = &g_gfx.device_subs[slot_idx];
    my_seq = ++g_gfx.next_seq;
    dst->in_use = 1;
    dst->owner = owner;
    dst->fn = fn;
    dst->user = user;
    dst->seq = my_seq;
    ++g_gfx.total_subs;
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (!InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0)) {
        int rc = gfx_attach_if_needed();
        if (rc != V3MF_OK) {
            AcquireSRWLockExclusive(&g_gfx.sub_lock);
            if (dst->in_use && dst->seq == my_seq) {
                memset(dst, 0, sizeof(*dst));
                if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            }
            ReleaseSRWLockExclusive(&g_gfx.sub_lock);
            return rc;
        }
    }
    return V3MF_OK;
}

static int gfx_unsubscribe_device_reset(v3mf_gfx_device_fn fn, void *user) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn) return V3MF_EARG;

    uint32_t removed = 0;
    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxDeviceSub *s = &g_gfx.device_subs[i];
        if (s->in_use && s->owner == owner && s->fn == fn && s->user == user) {
            memset(s, 0, sizeof(*s));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            ++removed;
        }
    }
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (removed == 0) return V3MF_ENOTFOUND;
    gfx_detach_if_empty();
    return V3MF_OK;
}

static int gfx_subscribe_wndproc(v3mf_gfx_wndproc_fn fn, void *user, int32_t order) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn) return V3MF_EARG;

    int slot_idx = -1;
    uint64_t my_seq = 0;

    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EBUSY;
    }
    uint32_t owner_count = 0;
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxWndProcSub *s = &g_gfx.wndproc_subs[i];
        if (!s->in_use) {
            if (slot_idx < 0) slot_idx = (int)i;
            continue;
        }
        if (s->owner == owner) {
            ++owner_count;
            if (s->fn == fn && s->user == user) {
                ReleaseSRWLockExclusive(&g_gfx.sub_lock);
                return V3MF_EEXIST;
            }
        }
    }
    if (slot_idx < 0 || owner_count >= V3MF_GFX_PER_OWNER_MAX) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EQUOTA;
    }
    GfxWndProcSub *dst = &g_gfx.wndproc_subs[slot_idx];
    my_seq = ++g_gfx.next_seq;
    dst->in_use = 1;
    dst->owner = owner;
    dst->fn = fn;
    dst->user = user;
    dst->order = order;
    dst->seq = my_seq;
    ++g_gfx.total_subs;
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (!InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0)) {
        int rc = gfx_attach_if_needed();
        if (rc != V3MF_OK) {
            AcquireSRWLockExclusive(&g_gfx.sub_lock);
            if (dst->in_use && dst->seq == my_seq) {
                memset(dst, 0, sizeof(*dst));
                if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            }
            ReleaseSRWLockExclusive(&g_gfx.sub_lock);
            return rc;
        }
    }
    return V3MF_OK;
}

static int gfx_unsubscribe_wndproc(v3mf_gfx_wndproc_fn fn, void *user) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn) return V3MF_EARG;

    uint32_t removed = 0;
    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxWndProcSub *s = &g_gfx.wndproc_subs[i];
        if (s->in_use && s->owner == owner && s->fn == fn && s->user == user) {
            memset(s, 0, sizeof(*s));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            ++removed;
        }
    }
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (removed == 0) return V3MF_ENOTFOUND;
    gfx_detach_if_empty();
    return V3MF_OK;
}

static int gfx_register_hotkey(uint32_t vk, uint32_t modifiers, v3mf_gfx_hotkey_fn fn, void *user) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn || vk == 0 || vk > 0xFFu ||
        (modifiers & ~(V3MF_GFX_MOD_ALT | V3MF_GFX_MOD_CTRL | V3MF_GFX_MOD_SHIFT | V3MF_GFX_MOD_WIN)) != 0u) {
        return V3MF_EARG;
    }

    int slot_idx = -1;
    uint64_t my_seq = 0;

    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EBUSY;
    }
    uint32_t owner_count = 0;
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxHotkeySub *s = &g_gfx.hotkey_subs[i];
        if (!s->in_use) {
            if (slot_idx < 0) slot_idx = (int)i;
            continue;
        }
        if (s->owner == owner) {
            ++owner_count;
            if (s->vk == vk && s->modifiers == modifiers && s->fn == fn && s->user == user) {
                ReleaseSRWLockExclusive(&g_gfx.sub_lock);
                return V3MF_EEXIST;
            }
        }
    }
    if (slot_idx < 0 || owner_count >= V3MF_GFX_PER_OWNER_MAX) {
        ReleaseSRWLockExclusive(&g_gfx.sub_lock);
        return V3MF_EQUOTA;
    }
    GfxHotkeySub *dst = &g_gfx.hotkey_subs[slot_idx];
    my_seq = ++g_gfx.next_seq;
    dst->in_use = 1;
    dst->owner = owner;
    dst->vk = vk;
    dst->modifiers = modifiers;
    dst->fn = fn;
    dst->user = user;
    dst->seq = my_seq;
    ++g_gfx.total_subs;
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (!InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0)) {
        int rc = gfx_attach_if_needed();
        if (rc != V3MF_OK) {
            AcquireSRWLockExclusive(&g_gfx.sub_lock);
            if (dst->in_use && dst->seq == my_seq) {
                memset(dst, 0, sizeof(*dst));
                if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            }
            ReleaseSRWLockExclusive(&g_gfx.sub_lock);
            return rc;
        }
    }
    return V3MF_OK;
}

static int gfx_unregister_hotkey(uint32_t vk, uint32_t modifiers, v3mf_gfx_hotkey_fn fn, void *user) {
    HMODULE owner = gfx_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!fn || vk == 0 || vk > 0xFFu) return V3MF_EARG;

    uint32_t removed = 0;
    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxHotkeySub *s = &g_gfx.hotkey_subs[i];
        if (s->in_use && s->owner == owner && s->vk == vk &&
            s->modifiers == modifiers && s->fn == fn && s->user == user) {
            memset(s, 0, sizeof(*s));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
            ++removed;
        }
    }
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (removed == 0) return V3MF_ENOTFOUND;
    gfx_detach_if_empty();
    return V3MF_OK;
}

static int gfx_is_active(void) {
    if (!InterlockedCompareExchange(&g_gfx.started, 0, 0) ||
        InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        return 0;
    }
    if (!InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0)) {
        return 0;
    }
    AcquireSRWLockShared(&g_gfx.sub_lock);
    uint32_t subs = g_gfx.total_subs;
    ReleaseSRWLockShared(&g_gfx.sub_lock);
    if (subs == 0) return 0;

    int (*is_live_fn)(void *) = NULL;
    void *is_live_ctx = NULL;
    AcquireSRWLockShared(&g_gfx.lifecycle_lock);
    if (g_gfx.has_custom_backend && g_gfx.custom_backend.is_live) {
        is_live_fn = g_gfx.custom_backend.is_live;
        is_live_ctx = g_gfx.custom_backend.ctx;
    }
    ReleaseSRWLockShared(&g_gfx.lifecycle_lock);

    if (is_live_fn) {
        return is_live_fn(is_live_ctx) ? 1 : 0;
    }
    return 1;
}

/* ---- Event pumps ---- */

void v3mf_gfx_pump_present(const V3MF_GfxFrame *frame) {
    if (!frame || frame->struct_size < sizeof(V3MF_GfxFrame) ||
        InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        return;
    }
    if (frame->phase != V3MF_GFX_PHASE_PRE && frame->phase != V3MF_GFX_PHASE_POST) {
        return;
    }

    GfxPresentSub snap[V3MF_GFX_MAX_SUBS];
    uint32_t count = 0;

    AcquireSRWLockShared(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        if (g_gfx.present_subs[i].in_use && g_gfx.present_subs[i].phase == frame->phase) {
            snap[count++] = g_gfx.present_subs[i];
        }
    }
    ReleaseSRWLockShared(&g_gfx.sub_lock);

    for (uint32_t i = 1; i < count; ++i) {
        GfxPresentSub key = snap[i];
        uint32_t j = i;
        while (j > 0 && (snap[j - 1].order > key.order ||
                         (snap[j - 1].order == key.order && snap[j - 1].seq > key.seq))) {
            snap[j] = snap[j - 1];
            --j;
        }
        snap[j] = key;
    }

    HMODULE faulted_owners[V3MF_GFX_MAX_SUBS];
    uint32_t faulted_count = 0;
    const char *stage = (frame->phase == V3MF_GFX_PHASE_PRE) ? "gfx_present_pre" : "gfx_present_post";

    for (uint32_t i = 0; i < count; ++i) {
        if (gfx_owner_in_list(faulted_owners, faulted_count, snap[i].owner)) continue;
        uint32_t code = 0;
        if (gfx_invoke_present_seh(snap[i].owner, snap[i].fn, frame, snap[i].user, &code)) {
            gfx_record_faulted_owner(faulted_owners, &faulted_count, V3MF_GFX_MAX_SUBS, snap[i].owner);
            gfx_handle_callback_fault(snap[i].owner, code, stage);
        }
    }
}

int32_t v3mf_gfx_pump_present_pair(V3MF_GfxFrame *frame,
                                   V3mfGfxOriginalPresentFn original_present,
                                   uint32_t sync_interval, void *ctx) {
    if (!frame || !original_present) return (int32_t)0x80070057L;

    DWORD tls = gfx_get_present_tls();
    uintptr_t depth = 0;
    if (tls != TLS_OUT_OF_INDEXES) {
        depth = (uintptr_t)TlsGetValue(tls);
        if (depth > 0u) {
            return original_present(frame->swap_chain, sync_interval, frame->present_flags, ctx);
        }
        TlsSetValue(tls, (LPVOID)(depth + 1u));
    }

    frame->struct_size = (uint32_t)sizeof(V3MF_GfxFrame);
    if (frame->frame_index == 0) {
        frame->frame_index = (uint64_t)InterlockedIncrement64(&g_gfx.frame_counter);
    }

    if (frame->device) {
        void *prev_dev = gfx_atomic_load_ptr(&g_gfx.last_device);
        if (!prev_dev) {
            (void)InterlockedCompareExchangePointer((PVOID volatile *)&g_gfx.last_device, frame->device, NULL);
        } else if (frame->device != prev_dev) {
            if (InterlockedCompareExchangePointer((PVOID volatile *)&g_gfx.last_device, frame->device, prev_dev) == prev_dev) {
                if (InterlockedCompareExchange(&g_gfx.device_lost_state, 1, 0) == 0) {
                    v3mf_gfx_pump_device_reset(1);
                }
                v3mf_gfx_pump_device_reset(0);
            }
        }
    }

    frame->phase = V3MF_GFX_PHASE_PRE;
    frame->last_hresult = 0;
    v3mf_gfx_pump_present(frame);

    int32_t hr = original_present(frame->swap_chain, sync_interval, frame->present_flags, ctx);

    frame->phase = V3MF_GFX_PHASE_POST;
    frame->last_hresult = hr;
    v3mf_gfx_pump_present(frame);

    if (hr == V3MF_DXGI_ERR_DEVICE_REMOVED || hr == V3MF_DXGI_ERR_DEVICE_RESET) {
        if (InterlockedCompareExchange(&g_gfx.device_lost_state, 1, 0) == 0) {
            v3mf_gfx_pump_device_reset(1);
        }
    } else if (hr >= 0 && InterlockedCompareExchange(&g_gfx.device_lost_state, 0, 1) == 1) {
        v3mf_gfx_pump_device_reset(0);
    }

    if (tls != TLS_OUT_OF_INDEXES) {
        TlsSetValue(tls, (LPVOID)depth);
    }
    return hr;
}

void v3mf_gfx_pump_resize(uint32_t width, uint32_t height, int is_before) {
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) return;

    GfxResizeSub snap[V3MF_GFX_MAX_SUBS];
    uint32_t count = 0;

    AcquireSRWLockShared(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        if (g_gfx.resize_subs[i].in_use) {
            snap[count++] = g_gfx.resize_subs[i];
        }
    }
    ReleaseSRWLockShared(&g_gfx.sub_lock);

    for (uint32_t i = 1; i < count; ++i) {
        GfxResizeSub key = snap[i];
        uint32_t j = i;
        while (j > 0 && snap[j - 1].seq > key.seq) {
            snap[j] = snap[j - 1];
            --j;
        }
        snap[j] = key;
    }

    HMODULE faulted_owners[V3MF_GFX_MAX_SUBS];
    uint32_t faulted_count = 0;
    const char *stage = is_before ? "gfx_resize_before" : "gfx_resize_after";

    for (uint32_t i = 0; i < count; ++i) {
        if (gfx_owner_in_list(faulted_owners, faulted_count, snap[i].owner)) continue;
        uint32_t code = 0;
        if (gfx_invoke_resize_seh(snap[i].owner, snap[i].fn, width, height,
                                  is_before ? 1 : 0, snap[i].user, &code)) {
            gfx_record_faulted_owner(faulted_owners, &faulted_count, V3MF_GFX_MAX_SUBS, snap[i].owner);
            gfx_handle_callback_fault(snap[i].owner, code, stage);
        }
    }
}

void v3mf_gfx_pump_device_reset(int is_lost) {
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) return;
    InterlockedExchange(&g_gfx.device_lost_state, is_lost ? 1 : 0);

    if (is_lost) {
        V3mfGfxDeviceLostHookFn hook =
            (V3mfGfxDeviceLostHookFn)(uintptr_t)gfx_atomic_load_ptr(&g_gfx.device_lost_hook);
        if (hook) {
            hook();
        }
    }

    GfxDeviceSub snap[V3MF_GFX_MAX_SUBS];
    uint32_t count = 0;

    AcquireSRWLockShared(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        if (g_gfx.device_subs[i].in_use) {
            snap[count++] = g_gfx.device_subs[i];
        }
    }
    ReleaseSRWLockShared(&g_gfx.sub_lock);

    for (uint32_t i = 1; i < count; ++i) {
        GfxDeviceSub key = snap[i];
        uint32_t j = i;
        while (j > 0 && snap[j - 1].seq > key.seq) {
            snap[j] = snap[j - 1];
            --j;
        }
        snap[j] = key;
    }

    HMODULE faulted_owners[V3MF_GFX_MAX_SUBS];
    uint32_t faulted_count = 0;
    const char *stage = is_lost ? "gfx_device_lost" : "gfx_device_reset";

    for (uint32_t i = 0; i < count; ++i) {
        if (gfx_owner_in_list(faulted_owners, faulted_count, snap[i].owner)) continue;
        uint32_t code = 0;
        if (gfx_invoke_device_seh(snap[i].owner, snap[i].fn, is_lost ? 1 : 0, snap[i].user, &code)) {
            gfx_record_faulted_owner(faulted_owners, &faulted_count, V3MF_GFX_MAX_SUBS, snap[i].owner);
            gfx_handle_callback_fault(snap[i].owner, code, stage);
        }
    }
}

int v3mf_gfx_pump_hotkey(uint32_t vk, uint32_t modifiers, int is_down) {
    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0) || vk == 0) return 0;

    GfxHotkeySub snap[V3MF_GFX_MAX_SUBS];
    uint32_t count = 0;

    AcquireSRWLockShared(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        GfxHotkeySub *s = &g_gfx.hotkey_subs[i];
        if (s->in_use && s->vk == vk && s->modifiers == modifiers) {
            snap[count++] = *s;
        }
    }
    ReleaseSRWLockShared(&g_gfx.sub_lock);

    for (uint32_t i = 1; i < count; ++i) {
        GfxHotkeySub key = snap[i];
        uint32_t j = i;
        while (j > 0 && snap[j - 1].seq > key.seq) {
            snap[j] = snap[j - 1];
            --j;
        }
        snap[j] = key;
    }

    HMODULE faulted_owners[V3MF_GFX_MAX_SUBS];
    uint32_t faulted_count = 0;

    for (uint32_t i = 0; i < count; ++i) {
        if (gfx_owner_in_list(faulted_owners, faulted_count, snap[i].owner)) continue;
        int consumed = 0;
        uint32_t code = 0;
        if (gfx_invoke_hotkey_seh(snap[i].owner, snap[i].fn, vk, modifiers,
                                  is_down ? 1 : 0, snap[i].user, &consumed, &code)) {
            gfx_record_faulted_owner(faulted_owners, &faulted_count, V3MF_GFX_MAX_SUBS, snap[i].owner);
            gfx_handle_callback_fault(snap[i].owner, code, "gfx_hotkey");
            continue;
        }
        if (consumed) return 1;
    }
    return 0;
}

static uint32_t gfx_query_current_modifiers(void) {
    uint32_t mods = V3MF_GFX_MOD_NONE;
    if ((GetKeyState(VK_MENU) & 0x8000) != 0) mods |= V3MF_GFX_MOD_ALT;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= V3MF_GFX_MOD_CTRL;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) mods |= V3MF_GFX_MOD_SHIFT;
    if (((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0) mods |= V3MF_GFX_MOD_WIN;
    return mods;
}

static int gfx_is_mouse_msg(uint32_t msg) {
    return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
           msg == WM_MOUSEHOVER || msg == WM_MOUSELEAVE ||
           msg == WM_NCMOUSEMOVE || msg == WM_NCLBUTTONDOWN || msg == WM_NCRBUTTONDOWN;
}

static int gfx_is_keyboard_msg(uint32_t msg) {
    return (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_INPUT;
}

int v3mf_gfx_pump_wndproc(void *hwnd, uint32_t msg, uintptr_t wparam, intptr_t lparam,
                          V3MF_GfxInputResult *out_result) {
    V3MF_GfxInputResult agg;
    memset(&agg, 0, sizeof(agg));

    if (InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        if (out_result) *out_result = agg;
        return 0;
    }

    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP) {
        int is_down = (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) ? 1 : 0;
        int is_repeat = is_down && ((lparam & ((intptr_t)1 << 30)) != 0);
        if (!is_repeat) {
            uint32_t mods = gfx_query_current_modifiers();
            if (v3mf_gfx_pump_hotkey((uint32_t)(wparam & 0xFFu), mods, is_down)) {
                agg.want_capture_keyboard = 1;
                agg.consumed = 1;
                if (out_result) *out_result = agg;
                return 1;
            }
        }
    }

    GfxWndProcSub snap[V3MF_GFX_MAX_SUBS];
    uint32_t count = 0;

    AcquireSRWLockShared(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        if (g_gfx.wndproc_subs[i].in_use) {
            snap[count++] = g_gfx.wndproc_subs[i];
        }
    }
    ReleaseSRWLockShared(&g_gfx.sub_lock);

    for (uint32_t i = 1; i < count; ++i) {
        GfxWndProcSub key = snap[i];
        uint32_t j = i;
        while (j > 0 && (snap[j - 1].order > key.order ||
                         (snap[j - 1].order == key.order && snap[j - 1].seq > key.seq))) {
            snap[j] = snap[j - 1];
            --j;
        }
        snap[j] = key;
    }

    HMODULE faulted_owners[V3MF_GFX_MAX_SUBS];
    uint32_t faulted_count = 0;

    for (uint32_t i = 0; i < count; ++i) {
        if (gfx_owner_in_list(faulted_owners, faulted_count, snap[i].owner)) continue;
        V3MF_GfxInputResult local = agg;
        uint32_t code = 0;
        if (gfx_invoke_wndproc_seh(snap[i].owner, snap[i].fn, hwnd, msg, wparam, lparam,
                                   &local, snap[i].user, &code)) {
            gfx_record_faulted_owner(faulted_owners, &faulted_count, V3MF_GFX_MAX_SUBS, snap[i].owner);
            gfx_handle_callback_fault(snap[i].owner, code, "gfx_wndproc");
            continue;
        }
        if (local.want_capture_mouse) agg.want_capture_mouse = 1;
        if (local.want_capture_keyboard) agg.want_capture_keyboard = 1;
        if (local.consumed) {
            agg.consumed = 1;
            break;
        }
    }

    int block_game = agg.consumed ? 1 : 0;
    if (!block_game) {
        if (agg.want_capture_mouse && gfx_is_mouse_msg(msg)) block_game = 1;
        if (agg.want_capture_keyboard && gfx_is_keyboard_msg(msg)) block_game = 1;
    }

    if (out_result) *out_result = agg;
    return block_game;
}

/* ---- Default dynamic DXGI/D3D11 backend (host-owned hooks, zero static gfx imports) ---- */

static LRESULT CALLBACK gfx_shared_wndproc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    V3MF_GfxInputResult res;
    if (v3mf_gfx_pump_wndproc((void *)hwnd, (uint32_t)msg, (uintptr_t)wparam, (intptr_t)lparam, &res)) {
        return 0;
    }
    WNDPROC orig = (WNDPROC)(uintptr_t)gfx_atomic_load_ptr(&g_gfx.orig_wndproc);
    return orig ? CallWindowProcW(orig, hwnd, msg, wparam, lparam)
                : DefWindowProcW(hwnd, msg, wparam, lparam);
}

static void gfx_ensure_wndproc_attached(HWND hwnd) {
    if (!hwnd) return;
    if ((HWND)gfx_atomic_load_ptr(&g_gfx.subclassed_hwnd) == hwnd) return;

    AcquireSRWLockExclusive(&g_gfx.wndproc_lock);
    HWND cur_hwnd = (HWND)gfx_atomic_load_ptr(&g_gfx.subclassed_hwnd);
    if (cur_hwnd == hwnd) {
        ReleaseSRWLockExclusive(&g_gfx.wndproc_lock);
        return;
    }
    if (cur_hwnd) {
        if (IsWindow(cur_hwnd)) {
            WNDPROC old_orig = (WNDPROC)(uintptr_t)gfx_atomic_load_ptr(&g_gfx.orig_wndproc);
            LONG_PTR cur_proc = GetWindowLongPtrW(cur_hwnd, GWLP_WNDPROC);
            if (old_orig && cur_proc == (LONG_PTR)(uintptr_t)gfx_shared_wndproc) {
                SetWindowLongPtrW(cur_hwnd, GWLP_WNDPROC, (LONG_PTR)(uintptr_t)old_orig);
            }
        }
        gfx_atomic_store_ptr(&g_gfx.subclassed_hwnd, NULL);
    }

    /* Pre-seed orig_wndproc before SetWindowLongPtrW so an in-flight UI-thread
     * message arriving during the swap always observes a valid original proc. */
    LONG_PTR existing = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    if (existing != 0 && existing != (LONG_PTR)(uintptr_t)gfx_shared_wndproc) {
        gfx_atomic_store_ptr(&g_gfx.orig_wndproc, (void *)(uintptr_t)existing);
    }
    SetLastError(0);
    LONG_PTR prev = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)(uintptr_t)gfx_shared_wndproc);
    if (prev != 0 || GetLastError() == 0) {
        if (prev != 0 && prev != (LONG_PTR)(uintptr_t)gfx_shared_wndproc) {
            gfx_atomic_store_ptr(&g_gfx.orig_wndproc, (void *)(uintptr_t)prev);
        }
        gfx_atomic_store_ptr(&g_gfx.subclassed_hwnd, (void *)hwnd);
    }
    ReleaseSRWLockExclusive(&g_gfx.wndproc_lock);
}

static void gfx_detach_wndproc(void) {
    AcquireSRWLockExclusive(&g_gfx.wndproc_lock);
    HWND cur_hwnd = (HWND)gfx_atomic_load_ptr(&g_gfx.subclassed_hwnd);
    WNDPROC orig = (WNDPROC)(uintptr_t)gfx_atomic_load_ptr(&g_gfx.orig_wndproc);
    if (cur_hwnd && orig && IsWindow(cur_hwnd)) {
        LONG_PTR cur_proc = GetWindowLongPtrW(cur_hwnd, GWLP_WNDPROC);
        if (cur_proc == (LONG_PTR)(uintptr_t)gfx_shared_wndproc) {
            SetWindowLongPtrW(cur_hwnd, GWLP_WNDPROC, (LONG_PTR)(uintptr_t)orig);
        }
    }
    /* Clear subclassed_hwnd only; keep orig_wndproc intact so any in-flight
     * gfx_shared_wndproc call on the UI thread still forwards to the game proc. */
    gfx_atomic_store_ptr(&g_gfx.subclassed_hwnd, NULL);
    ReleaseSRWLockExclusive(&g_gfx.wndproc_lock);
}

static int gfx_get_swapchain_desc(void *swap_chain, GfxDxgiSwapChainDesc *out_desc) {
    if (!swap_chain || !out_desc) return 0;
    void **vtbl = *(void ***)swap_chain;
    if (!vtbl) return 0;
    GfxGetDescFn get_desc = (GfxGetDescFn)(uintptr_t)vtbl[12];
    if (!get_desc) return 0;
    memset(out_desc, 0, sizeof(*out_desc));
    return get_desc(swap_chain, out_desc) >= 0 ? 1 : 0;
}

static int gfx_is_primary_candidate_hwnd(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return 0;
    return IsWindowVisible(hwnd) ? 1 : 0;
}

static int gfx_match_or_latch_primary(void *swap_chain, const GfxDxgiSwapChainDesc *desc) {
    if (!swap_chain) return 0;
    if (gfx_atomic_load_ptr(&g_gfx.primary_swap_chain) == swap_chain &&
        (!desc || (HWND)gfx_atomic_load_ptr(&g_gfx.primary_hwnd) == desc->OutputWindow)) {
        return 1;
    }

    AcquireSRWLockExclusive(&g_gfx.wndproc_lock);
    void *cur_sc = gfx_atomic_load_ptr(&g_gfx.primary_swap_chain);
    HWND cur_hwnd = (HWND)gfx_atomic_load_ptr(&g_gfx.primary_hwnd);
    if (cur_sc == swap_chain && (!desc || desc->OutputWindow == cur_hwnd)) {
        ReleaseSRWLockExclusive(&g_gfx.wndproc_lock);
        return 1;
    }
    if (cur_sc && cur_hwnd && !IsWindow(cur_hwnd)) {
        gfx_atomic_store_ptr(&g_gfx.primary_swap_chain, NULL);
        gfx_atomic_store_ptr(&g_gfx.primary_hwnd, NULL);
        cur_sc = NULL;
        cur_hwnd = NULL;
    }
    if (cur_sc && desc && desc->OutputWindow && desc->OutputWindow == cur_hwnd) {
        gfx_atomic_store_ptr(&g_gfx.primary_swap_chain, swap_chain);
        ReleaseSRWLockExclusive(&g_gfx.wndproc_lock);
        return 1;
    }
    if (!cur_sc && desc && desc->OutputWindow &&
        desc->BufferDesc.Width > 0u && desc->BufferDesc.Height > 0u &&
        gfx_is_primary_candidate_hwnd(desc->OutputWindow)) {
        gfx_atomic_store_ptr(&g_gfx.primary_swap_chain, swap_chain);
        gfx_atomic_store_ptr(&g_gfx.primary_hwnd, (void *)desc->OutputWindow);
        ReleaseSRWLockExclusive(&g_gfx.wndproc_lock);
        return 1;
    }
    ReleaseSRWLockExclusive(&g_gfx.wndproc_lock);
    return 0;
}

static void gfx_query_swapchain_info(void *swap_chain, const GfxDxgiSwapChainDesc *desc,
                                     V3MF_GfxFrame *frame,
                                     void **out_owned_dev, void **out_owned_ctx) {
    *out_owned_dev = NULL;
    *out_owned_ctx = NULL;
    if (!swap_chain) return;

    if (desc) {
        frame->width = desc->BufferDesc.Width;
        frame->height = desc->BufferDesc.Height;
        frame->hwnd = (void *)desc->OutputWindow;
        if (desc->OutputWindow) {
            gfx_ensure_wndproc_attached(desc->OutputWindow);
        }
    }

    void **vtbl = *(void ***)swap_chain;
    if (!vtbl) return;

    GfxGetDeviceFn get_dev = (GfxGetDeviceFn)(uintptr_t)vtbl[7];
    if (get_dev) {
        void *dev = NULL;
        if (get_dev(swap_chain, &kIidId3d11Device, &dev) >= 0 && dev) {
            *out_owned_dev = dev;
            frame->device = dev;
            void **dev_vtbl = *(void ***)dev;
            if (dev_vtbl) {
                GfxGetImmediateContextFn get_ctx = (GfxGetImmediateContextFn)(uintptr_t)dev_vtbl[40];
                if (get_ctx) {
                    void *dctx = NULL;
                    get_ctx(dev, &dctx);
                    *out_owned_ctx = dctx;
                    frame->device_context = dctx;
                }
            }
        }
    }
}

static void gfx_release_com(void *obj) {
    if (!obj) return;
    void **vtbl = *(void ***)obj;
    if (!vtbl) return;
    GfxReleaseFn rel = (GfxReleaseFn)(uintptr_t)vtbl[2];
    if (rel) rel(obj);
}

typedef struct GfxOrigPresent1Ctx {
    const void *present_params;
} GfxOrigPresent1Ctx;

static int32_t gfx_call_orig_present(void *swap_chain, uint32_t sync_interval, uint32_t flags, void *ctx) {
    (void)ctx;
    GfxPresentFn orig = (GfxPresentFn)(uintptr_t)gfx_atomic_load_static_ptr(&g_gfx_orig_present);
    return orig ? orig(swap_chain, sync_interval, flags) : 0;
}

static int32_t gfx_call_orig_present1(void *swap_chain, uint32_t sync_interval, uint32_t flags, void *ctx) {
    const GfxOrigPresent1Ctx *p = (const GfxOrigPresent1Ctx *)ctx;
    GfxPresent1Fn orig = (GfxPresent1Fn)(uintptr_t)gfx_atomic_load_static_ptr(&g_gfx_orig_present1);
    return orig ? orig(swap_chain, sync_interval, flags, p ? p->present_params : NULL) : 0;
}

static int32_t WINAPI gfx_hook_present(void *swap_chain, uint32_t sync_interval, uint32_t flags) {
    if (v3mf_gfx_subscriber_count() == 0) {
        return gfx_call_orig_present(swap_chain, sync_interval, flags, NULL);
    }
    GfxDxgiSwapChainDesc desc;
    if (!gfx_get_swapchain_desc(swap_chain, &desc) || !gfx_match_or_latch_primary(swap_chain, &desc)) {
        return gfx_call_orig_present(swap_chain, sync_interval, flags, NULL);
    }
    V3MF_GfxFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.struct_size = (uint32_t)sizeof(frame);
    frame.swap_chain = swap_chain;
    frame.present_flags = flags;

    void *owned_dev = NULL;
    void *owned_ctx = NULL;
    gfx_query_swapchain_info(swap_chain, &desc, &frame, &owned_dev, &owned_ctx);
    int32_t hr = v3mf_gfx_pump_present_pair(&frame, gfx_call_orig_present, sync_interval, NULL);
    gfx_release_com(owned_ctx);
    gfx_release_com(owned_dev);
    return hr;
}

static int32_t WINAPI gfx_hook_present1(void *swap_chain, uint32_t sync_interval, uint32_t flags,
                                        const void *present_params) {
    if (v3mf_gfx_subscriber_count() == 0) {
        GfxOrigPresent1Ctx pctx = {present_params};
        return gfx_call_orig_present1(swap_chain, sync_interval, flags, &pctx);
    }
    GfxDxgiSwapChainDesc desc;
    if (!gfx_get_swapchain_desc(swap_chain, &desc) || !gfx_match_or_latch_primary(swap_chain, &desc)) {
        GfxOrigPresent1Ctx pctx = {present_params};
        return gfx_call_orig_present1(swap_chain, sync_interval, flags, &pctx);
    }
    V3MF_GfxFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.struct_size = (uint32_t)sizeof(frame);
    frame.swap_chain = swap_chain;
    frame.present_flags = flags;

    void *owned_dev = NULL;
    void *owned_ctx = NULL;
    gfx_query_swapchain_info(swap_chain, &desc, &frame, &owned_dev, &owned_ctx);
    GfxOrigPresent1Ctx pctx = {present_params};
    int32_t hr = v3mf_gfx_pump_present_pair(&frame, gfx_call_orig_present1, sync_interval, &pctx);
    gfx_release_com(owned_ctx);
    gfx_release_com(owned_dev);
    return hr;
}

static int32_t WINAPI gfx_hook_resize(void *swap_chain, uint32_t buf_count, uint32_t width,
                                      uint32_t height, uint32_t format, uint32_t flags) {
    int should_pump = 0;
    if (v3mf_gfx_subscriber_count() > 0) {
        void *primary_sc = gfx_atomic_load_ptr(&g_gfx.primary_swap_chain);
        if (primary_sc && swap_chain == primary_sc) {
            should_pump = 1;
        } else {
            HWND primary_hwnd = (HWND)gfx_atomic_load_ptr(&g_gfx.primary_hwnd);
            GfxDxgiSwapChainDesc desc;
            if (primary_hwnd && gfx_get_swapchain_desc(swap_chain, &desc) &&
                desc.OutputWindow == primary_hwnd &&
                gfx_match_or_latch_primary(swap_chain, &desc)) {
                should_pump = 1;
            }
        }
    }
    if (should_pump) {
        v3mf_gfx_pump_resize(width, height, 1);
    }
    GfxResizeBuffersFn orig = (GfxResizeBuffersFn)(uintptr_t)gfx_atomic_load_static_ptr(&g_gfx_orig_resize);
    int32_t hr = orig ? orig(swap_chain, buf_count, width, height, format, flags) : 0;
    if (should_pump) {
        v3mf_gfx_pump_resize(width, height, 0);
    }
    return hr;
}

static int gfx_host_hook_raw(void *target, void *detour, void **out_orig) {
    if (g_gfx.has_hook_ops && g_gfx.hook_ops.hook_raw) {
        return g_gfx.hook_ops.hook_raw(target, detour, out_orig, g_gfx.hook_ops.ctx);
    }
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
    /* Always attribute shared DXGI hooks to the host itself (owner = NULL),
     * never to the first subscribing plugin and never requiring V3MF_CAP_HOOK. */
    return v3mf_hook_raw_add(NULL, target, detour, out_orig);
#else
    (void)target; (void)detour; (void)out_orig;
    return V3MF_EFAIL;
#endif
}

static int gfx_host_unhook(void *target) {
    if (g_gfx.has_hook_ops && g_gfx.hook_ops.unhook) {
        return g_gfx.hook_ops.unhook(target, g_gfx.hook_ops.ctx);
    }
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
    return v3mf_hook_remove(NULL, target);
#else
    (void)target;
    return V3MF_EFAIL;
#endif
}

static int gfx_install_dxgi_hooks(void *present_target, void *resize_target, void *present1_target) {
    if (!present_target || !resize_target) return V3MF_EFAIL;

    /* Pass addresses of the static persistent slots directly so hook_raw
     * populates *out_orig BEFORE enabling the detour (zero NULL window). */
    int rc = gfx_host_hook_raw(present_target, (void *)(uintptr_t)gfx_hook_present, &g_gfx_orig_present);
    if (rc != V3MF_OK) return rc;
    g_gfx_hook_target_present = present_target;

    rc = gfx_host_hook_raw(resize_target, (void *)(uintptr_t)gfx_hook_resize, &g_gfx_orig_resize);
    if (rc != V3MF_OK) {
        (void)gfx_host_unhook(present_target);
        g_gfx_hook_target_present = NULL;
        return rc;
    }
    g_gfx_hook_target_resize = resize_target;

    if (present1_target && present1_target != present_target) {
        if (gfx_host_hook_raw(present1_target, (void *)(uintptr_t)gfx_hook_present1, &g_gfx_orig_present1) == V3MF_OK) {
            g_gfx_hook_target_present1 = present1_target;
        }
    }
    return V3MF_OK;
}

static HMODULE gfx_load_system_dll(const wchar_t *name) {
    HMODULE mod = GetModuleHandleW(name);
    if (mod) return mod;
    return LoadLibraryExW(name, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

static int gfx_default_attach(void *ctx) {
    (void)ctx;
    if (g_gfx.api && V3MF_HAS(g_gfx.api, load_mode) &&
        g_gfx.api->load_mode() == V3MF_MODE_OFFLINE_TESTKIT) {
        return V3MF_EFAIL;
    }
#if !(defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST)
    if (!g_gfx.has_hook_ops || !g_gfx.hook_ops.hook_raw) {
        return V3MF_EFAIL;
    }
#endif

    HMODULE dxgi = gfx_load_system_dll(L"dxgi.dll");
    HMODULE d3d11 = gfx_load_system_dll(L"d3d11.dll");
    if (!dxgi || !d3d11) return V3MF_EFAIL;

    GfxD3D11CreateDeviceAndSwapChainFn create_fn =
        (GfxD3D11CreateDeviceAndSwapChainFn)(uintptr_t)GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain");
    if (!create_fn) return V3MF_EFAIL;

    HWND dummy = CreateWindowExW(0, L"STATIC", L"V3MFGfxProbe", WS_OVERLAPPEDWINDOW,
                                 0, 0, 8, 8, NULL, NULL, NULL, NULL);
    if (!dummy) return V3MF_EFAIL;

    GfxDxgiSwapChainDesc scd;
    memset(&scd, 0, sizeof(scd));
    scd.BufferDesc.Width = 2;
    scd.BufferDesc.Height = 2;
    scd.BufferDesc.Format = 28u; /* DXGI_FORMAT_R8G8B8A8_UNORM */
    scd.SampleDesc.Count = 1u;
    scd.BufferUsage = 0x20u;     /* DXGI_USAGE_RENDER_TARGET_OUTPUT */
    scd.BufferCount = 1u;
    scd.OutputWindow = dummy;
    scd.Windowed = TRUE;
    scd.SwapEffect = 0u;         /* DXGI_SWAP_EFFECT_DISCARD */

    const uint32_t levels[2] = {0xb000u, 0xa100u};
    uint32_t out_level = 0;
    void *swap_chain = NULL;
    void *device = NULL;
    void *dctx = NULL;

    int32_t hr = create_fn(NULL, 1u, NULL, 0u, levels, 2u, 7u, &scd,
                           &swap_chain, &device, &out_level, &dctx);
    if (hr < 0) {
        hr = create_fn(NULL, 5u, NULL, 0u, levels, 2u, 7u, &scd,
                       &swap_chain, &device, &out_level, &dctx);
    }
    if (hr < 0 || !swap_chain) {
        gfx_release_com(dctx);
        gfx_release_com(device);
        gfx_release_com(swap_chain);
        DestroyWindow(dummy);
        return V3MF_EFAIL;
    }

    void **sc_vtbl = *(void ***)swap_chain;
    void *present_target = sc_vtbl ? sc_vtbl[8] : NULL;
    void *resize_target = sc_vtbl ? sc_vtbl[13] : NULL;
    void *present1_target = NULL;

    if (sc_vtbl && sc_vtbl[0]) {
        GfxQueryInterfaceFn qi = (GfxQueryInterfaceFn)(uintptr_t)sc_vtbl[0];
        void *sc1 = NULL;
        if (qi(swap_chain, &kIidIdxgiSwapChain1, &sc1) >= 0 && sc1) {
            void **sc1_vtbl = *(void ***)sc1;
            if (sc1_vtbl) present1_target = sc1_vtbl[22];
            gfx_release_com(sc1);
        }
    }

    gfx_release_com(dctx);
    gfx_release_com(device);
    gfx_release_com(swap_chain);
    DestroyWindow(dummy);

    return gfx_install_dxgi_hooks(present_target, resize_target, present1_target);
}

static void gfx_default_detach(void *ctx) {
    (void)ctx;
    gfx_detach_wndproc();
    AcquireSRWLockExclusive(&g_gfx.wndproc_lock);
    gfx_atomic_store_ptr(&g_gfx.primary_swap_chain, NULL);
    gfx_atomic_store_ptr(&g_gfx.primary_hwnd, NULL);
    ReleaseSRWLockExclusive(&g_gfx.wndproc_lock);
    if (g_gfx_hook_target_present1) {
        (void)gfx_host_unhook(g_gfx_hook_target_present1);
        g_gfx_hook_target_present1 = NULL;
    }
    if (g_gfx_hook_target_resize) {
        (void)gfx_host_unhook(g_gfx_hook_target_resize);
        g_gfx_hook_target_resize = NULL;
    }
    if (g_gfx_hook_target_present) {
        (void)gfx_host_unhook(g_gfx_hook_target_present);
        g_gfx_hook_target_present = NULL;
    }
}

/* ---- Host lifecycle & diagnostics ---- */

void v3mf_gfx_start(const V3MF_API *api, V3mfGfxCaller caller,
                    V3mfGfxSwap swap, V3mfGfxFault fault) {
    if (InterlockedCompareExchange(&g_gfx.started, 0, 0)) {
        v3mf_gfx_stop();
    }
    memset(&g_gfx, 0, sizeof(g_gfx));
    InitializeSRWLock(&g_gfx.lifecycle_lock);
    InitializeSRWLock(&g_gfx.sub_lock);
    InitializeSRWLock(&g_gfx.wndproc_lock);
    g_gfx.api = api;
    g_gfx.caller = caller;
    g_gfx.swap = swap;
    g_gfx.fault = fault;
    InterlockedExchange(&g_gfx.started, 1);
}

void v3mf_gfx_set_backend(const V3mfGfxBackend *backend) {
    AcquireSRWLockExclusive(&g_gfx.lifecycle_lock);
    gfx_detach_locked();
    if (backend && backend->struct_size >= sizeof(V3mfGfxBackend)) {
        g_gfx.custom_backend = *backend;
        g_gfx.has_custom_backend = 1;
    } else {
        memset(&g_gfx.custom_backend, 0, sizeof(g_gfx.custom_backend));
        g_gfx.has_custom_backend = 0;
    }
    ReleaseSRWLockExclusive(&g_gfx.lifecycle_lock);
}

void v3mf_gfx_set_hook_ops(const V3mfGfxHookOps *ops) {
    AcquireSRWLockExclusive(&g_gfx.lifecycle_lock);
    if (ops && ops->struct_size >= sizeof(V3mfGfxHookOps) && ops->hook_raw) {
        g_gfx.hook_ops = *ops;
        g_gfx.has_hook_ops = 1;
    } else {
        memset(&g_gfx.hook_ops, 0, sizeof(g_gfx.hook_ops));
        g_gfx.has_hook_ops = 0;
    }
    ReleaseSRWLockExclusive(&g_gfx.lifecycle_lock);
}

void v3mf_gfx_set_device_lost_hook(V3mfGfxDeviceLostHookFn fn) {
    gfx_atomic_store_ptr(&g_gfx.device_lost_hook, (void *)(uintptr_t)fn);
}

void v3mf_gfx_disable(HMODULE owner) {
    if (!owner || !InterlockedCompareExchange(&g_gfx.started, 0, 0)) return;

    uint32_t remaining = 0;
    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    for (uint32_t i = 0; i < V3MF_GFX_MAX_SUBS; ++i) {
        if (g_gfx.present_subs[i].in_use && g_gfx.present_subs[i].owner == owner) {
            memset(&g_gfx.present_subs[i], 0, sizeof(g_gfx.present_subs[i]));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
        }
        if (g_gfx.resize_subs[i].in_use && g_gfx.resize_subs[i].owner == owner) {
            memset(&g_gfx.resize_subs[i], 0, sizeof(g_gfx.resize_subs[i]));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
        }
        if (g_gfx.device_subs[i].in_use && g_gfx.device_subs[i].owner == owner) {
            memset(&g_gfx.device_subs[i], 0, sizeof(g_gfx.device_subs[i]));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
        }
        if (g_gfx.wndproc_subs[i].in_use && g_gfx.wndproc_subs[i].owner == owner) {
            memset(&g_gfx.wndproc_subs[i], 0, sizeof(g_gfx.wndproc_subs[i]));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
        }
        if (g_gfx.hotkey_subs[i].in_use && g_gfx.hotkey_subs[i].owner == owner) {
            memset(&g_gfx.hotkey_subs[i], 0, sizeof(g_gfx.hotkey_subs[i]));
            if (g_gfx.total_subs > 0) --g_gfx.total_subs;
        }
    }
    remaining = g_gfx.total_subs;
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    if (remaining == 0u) {
        gfx_detach_if_empty();
    }
}

void v3mf_gfx_stop(void) {
    if (!InterlockedCompareExchange(&g_gfx.started, 0, 0)) return;
    InterlockedExchange(&g_gfx.stopped, 1);

    AcquireSRWLockExclusive(&g_gfx.lifecycle_lock);
    AcquireSRWLockExclusive(&g_gfx.sub_lock);
    memset(g_gfx.present_subs, 0, sizeof(g_gfx.present_subs));
    memset(g_gfx.resize_subs, 0, sizeof(g_gfx.resize_subs));
    memset(g_gfx.device_subs, 0, sizeof(g_gfx.device_subs));
    memset(g_gfx.wndproc_subs, 0, sizeof(g_gfx.wndproc_subs));
    memset(g_gfx.hotkey_subs, 0, sizeof(g_gfx.hotkey_subs));
    g_gfx.total_subs = 0;
    ReleaseSRWLockExclusive(&g_gfx.sub_lock);

    gfx_detach_locked();
    ReleaseSRWLockExclusive(&g_gfx.lifecycle_lock);
}

uint32_t v3mf_gfx_subscriber_count(void) {
    if (!InterlockedCompareExchange(&g_gfx.started, 0, 0)) return 0;
    AcquireSRWLockShared(&g_gfx.sub_lock);
    uint32_t n = g_gfx.total_subs;
    ReleaseSRWLockShared(&g_gfx.sub_lock);
    return n;
}

int v3mf_gfx_backend_attached(void) {
    return InterlockedCompareExchange(&g_gfx.backend_attached, 0, 0) ? 1 : 0;
}

const V3MF_Gfx *v3mf_gfx_service(void) {
    static const V3MF_Gfx service = {
        (uint32_t)sizeof(V3MF_Gfx),
        V3MF_GFX_VERSION,
        gfx_subscribe_present,
        gfx_unsubscribe_present,
        gfx_subscribe_resize,
        gfx_unsubscribe_resize,
        gfx_subscribe_device_reset,
        gfx_unsubscribe_device_reset,
        gfx_subscribe_wndproc,
        gfx_unsubscribe_wndproc,
        gfx_register_hotkey,
        gfx_unregister_hotkey,
        gfx_is_active
    };
    if (!InterlockedCompareExchange(&g_gfx.started, 0, 0) ||
        InterlockedCompareExchange(&g_gfx.stopped, 0, 0)) {
        return NULL;
    }
    return &service;
}
