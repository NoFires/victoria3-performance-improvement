/* SPDX-License-Identifier: MIT
 * Host-internal interface for v3mf.map_overlay.v1.
 */
#ifndef V3MF_HOST_MAP_OVERLAY_H
#define V3MF_HOST_MAP_OVERLAY_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "v3mf_map_overlay.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns active owner HMODULE when caller holds V3MF_CAP_GFX, else NULL. */
typedef HMODULE (*V3mfMapOverlayCaller)(void);

/* Injectable native renderer backend abstraction (zero Freight coupling).
 * Locking contract: all backend callbacks run synchronously under g_mo.lock;
 * backend implementations MUST NOT reenter any V3MF_MapOverlay or
 * v3mf_map_overlay_* entry points. */
typedef struct V3mfMapOverlayBackend {
    uint32_t struct_size;
    /* Called lazily on first allocation/batch submission. Return V3MF_OK on success. */
    int  (*attach)(void *ctx);
    /* Called on shutdown. Never frees permanently retired device-lost arrow storage. */
    void (*detach)(void *ctx);
    /* Upload or update a slot on the current live device.
     * *io_native_token starts NULL for a virgin slot and holds a borrowed/persistent
     * backend token once created. Return V3MF_OK on success, negative error on failure. */
    int  (*upload_arrow)(uint32_t slot_index, const V3MF_ArrowDesc *desc,
                         void **io_native_token, void *ctx);
    /* Hide/deactivate an active slot on the same live device without destroying
     * its native backing path object. Optional (may be NULL). */
    void (*hide_arrow)(uint32_t slot_index, void *native_token, void *ctx);
    /* Validate whether a same-device slot from a prior session generation is safe
     * to reuse without rebuilding. Return 1 if valid for reuse, 0 to permanently retire.
     * Optional (NULL = assume reusable on same device). */
    int  (*validate_lease)(uint32_t slot_index, void *native_token,
                           uint64_t new_session_gen, void *ctx);
    /* Monotonic microsecond clock for frame budgeting. Optional (NULL = QPC). */
    uint64_t (*now_us)(void *ctx);
    void *ctx;
} V3mfMapOverlayBackend;

void v3mf_map_overlay_start(const V3MF_API *api, V3mfMapOverlayCaller caller);
void v3mf_map_overlay_set_backend(const V3mfMapOverlayBackend *backend);
void v3mf_map_overlay_disable(HMODULE owner);
void v3mf_map_overlay_on_device_lost(void);
void v3mf_map_overlay_on_session_reset(uint64_t new_session_gen);
void v3mf_map_overlay_stop(void);
const V3MF_MapOverlay *v3mf_map_overlay_service(void);

/* Diagnostics helpers for host/tests (verify lazy zero-allocation guarantee). */
int v3mf_map_overlay_pool_allocated(void);
int v3mf_map_overlay_backend_attached(void);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_HOST_MAP_OVERLAY_H */
