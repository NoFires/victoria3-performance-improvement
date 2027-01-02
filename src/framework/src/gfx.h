/* SPDX-License-Identifier: MIT
 * Host-internal interface for v3mf.gfx.v1.
 */
#ifndef V3MF_HOST_GFX_H
#define V3MF_HOST_GFX_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "v3mf_gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns active owner HMODULE when caller holds V3MF_CAP_GFX, else NULL. */
typedef HMODULE (*V3mfGfxCaller)(void);
typedef HMODULE (*V3mfGfxSwap)(HMODULE next_owner);
typedef void    (*V3mfGfxFault)(HMODULE owner, uint32_t exception_code, const char *stage);

/* Injectable graphics backend (default dynamically probes DXGI/D3D11 on first subscription). */
typedef struct V3mfGfxBackend {
    uint32_t struct_size;
    int  (*attach)(void *ctx);
    void (*detach)(void *ctx);
    int  (*is_live)(void *ctx); /* Optional; NULL means live iff attached */
    void *ctx;
} V3mfGfxBackend;

/* Optional host-owned raw hook operations (owner = NULL). In host builds
 * (V3MF_BUILDING_HOST=1) the default backend uses v3mf_hook_raw_add(NULL, ...)
 * and v3mf_hook_remove(NULL, ...) directly so plugins need only V3MF_CAP_GFX. */
typedef int (*V3mfGfxHookRawFn)(void *target, void *detour, void **out_original, void *ctx);
typedef int (*V3mfGfxUnhookFn)(void *target, void *ctx);

typedef struct V3mfGfxHookOps {
    uint32_t         struct_size;
    V3mfGfxHookRawFn hook_raw;
    V3mfGfxUnhookFn  unhook;
    void            *ctx;
} V3mfGfxHookOps;

typedef int32_t (*V3mfGfxOriginalPresentFn)(void *swap_chain, uint32_t sync_interval,
                                            uint32_t flags, void *ctx);
typedef void (*V3mfGfxDeviceLostHookFn)(void);

void v3mf_gfx_start(const V3MF_API *api, V3mfGfxCaller caller,
                    V3mfGfxSwap swap, V3mfGfxFault fault);
void v3mf_gfx_set_backend(const V3mfGfxBackend *backend);
void v3mf_gfx_set_hook_ops(const V3mfGfxHookOps *ops);
void v3mf_gfx_set_device_lost_hook(V3mfGfxDeviceLostHookFn fn);
void v3mf_gfx_disable(HMODULE owner);
void v3mf_gfx_stop(void);
const V3MF_Gfx *v3mf_gfx_service(void);

/* Event pumps driven by the live DXGI/WndProc hook backend or offline tests. */
void v3mf_gfx_pump_present(const V3MF_GfxFrame *frame);
int32_t v3mf_gfx_pump_present_pair(V3MF_GfxFrame *frame,
                                   V3mfGfxOriginalPresentFn original_present,
                                   uint32_t sync_interval, void *ctx);
void v3mf_gfx_pump_resize(uint32_t width, uint32_t height, int is_before);
void v3mf_gfx_pump_device_reset(int is_lost);
int  v3mf_gfx_pump_hotkey(uint32_t vk, uint32_t modifiers, int is_down);
int  v3mf_gfx_pump_wndproc(void *hwnd, uint32_t msg, uintptr_t wparam, intptr_t lparam,
                           V3MF_GfxInputResult *out_result);

/* Diagnostics helpers for host/tests. */
uint32_t v3mf_gfx_subscriber_count(void);
int      v3mf_gfx_backend_attached(void);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_HOST_GFX_H */
