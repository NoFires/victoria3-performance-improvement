/* SPDX-License-Identifier: MIT
 * Shared map arrow overlay service (v3mf.map_overlay.v1).
 *
 * Guarantees:
 * - Zero Freight source coupling and zero guessed 1.15.3 engine RVAs.
 * - Strictly lazy: zero hooks and zero 8,192-slot allocation until first
 *   acquire_arrow or non-empty submit_view_batch.
 * - RetiredArrowSlots iron law: once notify_device_lost() fires, every slot
 *   that has ever materialized a native object on that device is permanently
 *   retired, its backing native_token is kept alive forever without teardown
 *   or overwrite, and its quota out of 8,192 is permanently deducted.
 * - Same-device cross-session resets mark slots reusable subject to backend
 *   validate_lease(); failed lease validation also permanently retires slots.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "map_overlay.h"

#define V3MF_MO_MAX_VIEWS   64u
#define V3MF_MO_MANUAL_VIEW UINT32_MAX

typedef enum MapSlotState {
    MAP_SLOT_FREE = 0,
    MAP_SLOT_ACTIVE = 1,
    MAP_SLOT_REUSABLE = 2,
    MAP_SLOT_RETIRED_PERMANENT = 3
} MapSlotState;

typedef struct MapArrowSlot {
    MapSlotState state;
    int          has_native_object;
    int          needs_lease_validation;
    int          keep_mark;
    uint32_t     generation;
    uint32_t     view_id;
    uint64_t     content_hash;
    uint64_t     session_gen;
    HMODULE      owner;
    void        *native_token; /* Preserved forever once retired on device loss */
    char         style_name[V3MF_MAP_MAX_STYLE_NAME];
    uint32_t     flags;
    uint32_t     rgba;
    float        width;
    float        move_length;
    float        animation_length;
    float        clip_length;
    uint32_t     point_count;
} MapArrowSlot;

typedef struct MapViewPending {
    int      in_use;
    HMODULE  owner;
    uint32_t view_id;
    uint32_t pending_count;
} MapViewPending;

static struct {
    const V3MF_API       *api;
    V3mfMapOverlayCaller  caller;
    SRWLOCK               lock;
    LARGE_INTEGER         qpc_freq;

    volatile LONG         started;
    volatile LONG         stopped;
    volatile LONG         pool_allocated;
    volatile LONG         backend_attached;

    int                   has_backend;
    V3mfMapOverlayBackend backend;

    MapArrowSlot         *slots; /* Lazily calloc(8192) on first real use */
    uint32_t              active_slots;
    uint32_t              retired_slots;
    uint32_t              pending_total;
    uint64_t              hits;
    uint64_t              failures;
    uint64_t              dropped;
    uint64_t              session_gen;
    uint64_t              overlay_gen;

    MapViewPending        views[V3MF_MO_MAX_VIEWS];
} g_mo;

static uint64_t mo_now_us_locked(void) {
    if (g_mo.has_backend && g_mo.backend.now_us) {
        return g_mo.backend.now_us(g_mo.backend.ctx);
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    uint64_t hz = (uint64_t)(g_mo.qpc_freq.QuadPart > 0 ? g_mo.qpc_freq.QuadPart : 1);
    uint64_t ticks = (uint64_t)now.QuadPart;
    return (ticks / hz) * 1000000ull + ((ticks % hz) * 1000000ull) / hz;
}

static int mo_float_is_finite(float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7F800000u) != 0x7F800000u;
}

static uint32_t mo_canon_float_bits(float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    /* Normalize -0.0f to +0.0f for deterministic content hashing. */
    if (bits == 0x80000000u) bits = 0u;
    return bits;
}

static uint64_t mo_fnv1a_bytes(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static uint64_t mo_fnv1a_u32(uint64_t h, uint32_t v) {
    return mo_fnv1a_bytes(h, &v, sizeof(v));
}

static int mo_validate_and_hash_desc(const V3MF_ArrowDesc *desc, uint64_t active_session_gen,
                                     uint64_t *out_hash, size_t *out_style_len) {
    if (!desc || desc->struct_size < sizeof(V3MF_ArrowDesc)) return V3MF_EARG;
    if (!desc->style_name || desc->style_name[0] == '\0') return V3MF_EARG;
    size_t slen = strlen(desc->style_name);
    if (slen == 0 || slen >= V3MF_MAP_MAX_STYLE_NAME) return V3MF_EARG;
    if (!desc->points || desc->point_count < 2u) return V3MF_EARG;
    if (!mo_float_is_finite(desc->width) || desc->width <= 0.0f) return V3MF_EARG;
    if (!mo_float_is_finite(desc->move_length) ||
        !mo_float_is_finite(desc->animation_length) ||
        !mo_float_is_finite(desc->clip_length)) {
        return V3MF_EARG;
    }
    if (desc->session_gen != 0 && desc->session_gen != active_session_gen) {
        return V3MF_EBUSY;
    }

    uint64_t h = 14695981039346656037ull;
    h = mo_fnv1a_u32(h, desc->flags);
    h = mo_fnv1a_bytes(h, desc->style_name, slen + 1);
    h = mo_fnv1a_u32(h, desc->rgba);
    h = mo_fnv1a_u32(h, mo_canon_float_bits(desc->width));
    h = mo_fnv1a_u32(h, mo_canon_float_bits(desc->move_length));
    h = mo_fnv1a_u32(h, mo_canon_float_bits(desc->animation_length));
    h = mo_fnv1a_u32(h, mo_canon_float_bits(desc->clip_length));
    h = mo_fnv1a_u32(h, desc->point_count);

    for (uint32_t i = 0; i < desc->point_count; ++i) {
        const V3MF_MapPoint *pt = &desc->points[i];
        if (!mo_float_is_finite(pt->x) || !mo_float_is_finite(pt->y) || !mo_float_is_finite(pt->z)) {
            return V3MF_EARG;
        }
        h = mo_fnv1a_u32(h, mo_canon_float_bits(pt->x));
        h = mo_fnv1a_u32(h, mo_canon_float_bits(pt->y));
        h = mo_fnv1a_u32(h, mo_canon_float_bits(pt->z));
    }

    if (out_hash) *out_hash = h;
    if (out_style_len) *out_style_len = slen;
    return V3MF_OK;
}

static V3MF_ArrowHandle mo_make_handle(uint32_t slot_index, uint32_t generation) {
    return (((uint64_t)generation) << 32) | (uint64_t)slot_index;
}

static uint32_t mo_next_gen(uint32_t cur) {
    uint32_t next = cur + 1u;
    return next == 0u ? 1u : next;
}

static int mo_ensure_pool_locked(void) {
    if (g_mo.slots) return V3MF_OK;

    MapArrowSlot *pool = (MapArrowSlot *)calloc(V3MF_MAP_ARROW_POOL_CAPACITY, sizeof(MapArrowSlot));
    if (!pool) return V3MF_EFAIL;

    if (g_mo.has_backend && g_mo.backend.attach) {
        int rc = g_mo.backend.attach(g_mo.backend.ctx);
        if (rc != V3MF_OK) {
            free(pool);
            return rc;
        }
    }

    g_mo.slots = pool;
    InterlockedExchange(&g_mo.pool_allocated, 1);
    InterlockedExchange(&g_mo.backend_attached, 1);
    return V3MF_OK;
}

static void mo_recompute_pending_locked(void) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < V3MF_MO_MAX_VIEWS; ++i) {
        if (g_mo.views[i].in_use) {
            sum += g_mo.views[i].pending_count;
        }
    }
    g_mo.pending_total = sum;
}

static void mo_set_view_pending_locked(HMODULE owner, uint32_t view_id, uint32_t pending) {
    int free_idx = -1;
    for (uint32_t i = 0; i < V3MF_MO_MAX_VIEWS; ++i) {
        if (g_mo.views[i].in_use) {
            if (g_mo.views[i].owner == owner && g_mo.views[i].view_id == view_id) {
                if (pending == 0) {
                    memset(&g_mo.views[i], 0, sizeof(g_mo.views[i]));
                } else {
                    g_mo.views[i].pending_count = pending;
                }
                mo_recompute_pending_locked();
                return;
            }
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (pending > 0 && free_idx >= 0) {
        g_mo.views[free_idx].in_use = 1;
        g_mo.views[free_idx].owner = owner;
        g_mo.views[free_idx].view_id = view_id;
        g_mo.views[free_idx].pending_count = pending;
        mo_recompute_pending_locked();
    }
}

static void mo_clear_owner_views_locked(HMODULE owner) {
    for (uint32_t i = 0; i < V3MF_MO_MAX_VIEWS; ++i) {
        if (g_mo.views[i].in_use && g_mo.views[i].owner == owner) {
            memset(&g_mo.views[i], 0, sizeof(g_mo.views[i]));
        }
    }
    mo_recompute_pending_locked();
}

static void mo_retire_slot_permanently_locked(MapArrowSlot *s) {
    if (s->state == MAP_SLOT_RETIRED_PERMANENT) return;
    if (s->state == MAP_SLOT_ACTIVE && g_mo.active_slots > 0) {
        --g_mo.active_slots;
    }
    /* Iron law: keep native_token intact forever; invalidate handle generation; never reclaim. */
    s->state = MAP_SLOT_RETIRED_PERMANENT;
    s->owner = NULL;
    s->view_id = V3MF_MO_MANUAL_VIEW;
    s->content_hash = 0;
    s->keep_mark = 0;
    s->needs_lease_validation = 0;
    s->generation = mo_next_gen(s->generation);
    ++g_mo.retired_slots;
}

static void mo_release_active_slot_same_device_locked(uint32_t idx) {
    MapArrowSlot *s = &g_mo.slots[idx];
    if (s->state != MAP_SLOT_ACTIVE) return;
    if (g_mo.has_backend && g_mo.backend.hide_arrow) {
        g_mo.backend.hide_arrow(idx, s->native_token, g_mo.backend.ctx);
    }
    s->state = s->has_native_object ? MAP_SLOT_REUSABLE : MAP_SLOT_FREE;
    s->owner = NULL;
    s->view_id = V3MF_MO_MANUAL_VIEW;
    s->content_hash = 0;
    s->keep_mark = 0;
    s->generation = mo_next_gen(s->generation);
    if (g_mo.active_slots > 0) --g_mo.active_slots;
}

/* Finds a live slot index: prefers validated same-device REUSABLE slots to
 * preserve zero-rebuild reuse, falling back to virgin FREE slots.
 * Never touches MAP_SLOT_RETIRED_PERMANENT. */
static int mo_find_available_slot_locked(uint32_t *out_idx) {
    /* Pass 1: same-device reusable slots. */
    for (uint32_t i = 0; i < V3MF_MAP_ARROW_POOL_CAPACITY; ++i) {
        MapArrowSlot *s = &g_mo.slots[i];
        if (s->state != MAP_SLOT_REUSABLE) continue;
        if (s->needs_lease_validation) {
            int ok = 1;
            if (g_mo.has_backend && g_mo.backend.validate_lease) {
                ok = g_mo.backend.validate_lease(i, s->native_token, g_mo.session_gen, g_mo.backend.ctx) ? 1 : 0;
            }
            if (!ok) {
                mo_retire_slot_permanently_locked(s);
                continue;
            }
            s->needs_lease_validation = 0;
        }
        *out_idx = i;
        return V3MF_OK;
    }

    /* Pass 2: virgin free slots. */
    for (uint32_t i = 0; i < V3MF_MAP_ARROW_POOL_CAPACITY; ++i) {
        if (g_mo.slots[i].state == MAP_SLOT_FREE) {
            *out_idx = i;
            return V3MF_OK;
        }
    }

    return V3MF_EQUOTA;
}

static int mo_populate_slot_locked(uint32_t idx, HMODULE owner, uint32_t view_id,
                                   const V3MF_ArrowDesc *desc, uint64_t hash, size_t style_len,
                                   V3MF_ArrowHandle *out_handle) {
    MapArrowSlot *s = &g_mo.slots[idx];
    int was_active = (s->state == MAP_SLOT_ACTIVE);
    void *token = s->native_token;

    if (g_mo.has_backend && g_mo.backend.upload_arrow) {
        int rc = g_mo.backend.upload_arrow(idx, desc, &token, g_mo.backend.ctx);
        if (rc != V3MF_OK) {
            ++g_mo.failures;
            return rc;
        }
        s->native_token = token;
        s->has_native_object = 1;
    } else {
        /* Default synthetic non-null token when no external renderer backend is attached. */
        if (!s->native_token) {
            s->native_token = (void *)(uintptr_t)(idx + 1u);
        }
        s->has_native_object = 1;
    }

    if (!was_active) {
        s->generation = mo_next_gen(s->generation);
        ++g_mo.active_slots;
    }
    s->state = MAP_SLOT_ACTIVE;
    s->needs_lease_validation = 0;
    s->keep_mark = 1;
    s->owner = owner;
    s->view_id = view_id;
    s->content_hash = hash;
    s->session_gen = g_mo.session_gen;
    memcpy(s->style_name, desc->style_name, style_len + 1);
    s->flags = desc->flags;
    s->rgba = desc->rgba;
    s->width = desc->width;
    s->move_length = desc->move_length;
    s->animation_length = desc->animation_length;
    s->clip_length = desc->clip_length;
    s->point_count = desc->point_count;

    if (out_handle) {
        *out_handle = mo_make_handle(idx, s->generation);
    }
    return V3MF_OK;
}

static HMODULE mo_require_caller(void) {
    if (!InterlockedCompareExchange(&g_mo.started, 0, 0) ||
        InterlockedCompareExchange(&g_mo.stopped, 0, 0)) {
        return NULL;
    }
    return g_mo.caller ? g_mo.caller() : NULL;
}

/* ---- Public V3MF_MapOverlay API methods ---- */

static int mo_acquire_arrow(const V3MF_ArrowDesc *desc, V3MF_ArrowHandle *out_handle) {
    HMODULE owner = mo_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!out_handle) return V3MF_EARG;
    *out_handle = 0;

    AcquireSRWLockExclusive(&g_mo.lock);
    uint64_t hash = 0;
    size_t style_len = 0;
    int rc = mo_validate_and_hash_desc(desc, g_mo.session_gen, &hash, &style_len);
    if (rc != V3MF_OK) {
        ++g_mo.dropped;
        ReleaseSRWLockExclusive(&g_mo.lock);
        return rc;
    }

    rc = mo_ensure_pool_locked();
    if (rc != V3MF_OK) {
        ++g_mo.failures;
        ReleaseSRWLockExclusive(&g_mo.lock);
        return rc;
    }

    uint32_t idx = 0;
    rc = mo_find_available_slot_locked(&idx);
    if (rc != V3MF_OK) {
        ++g_mo.dropped;
        ReleaseSRWLockExclusive(&g_mo.lock);
        return rc;
    }

    rc = mo_populate_slot_locked(idx, owner, V3MF_MO_MANUAL_VIEW, desc, hash, style_len, out_handle);
    ReleaseSRWLockExclusive(&g_mo.lock);
    return rc;
}

static int mo_update_arrow(V3MF_ArrowHandle handle, const V3MF_ArrowDesc *desc) {
    HMODULE owner = mo_require_caller();
    if (!owner) return V3MF_EPERM;
    if (handle == 0) return V3MF_EARG;

    uint32_t idx = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (idx >= V3MF_MAP_ARROW_POOL_CAPACITY || gen == 0) return V3MF_EARG;

    AcquireSRWLockExclusive(&g_mo.lock);
    if (!g_mo.slots) {
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_ENOTFOUND;
    }
    MapArrowSlot *s = &g_mo.slots[idx];
    if (s->state != MAP_SLOT_ACTIVE || s->generation != gen) {
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_ENOTFOUND;
    }
    if (s->owner != owner) {
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_EPERM;
    }

    uint64_t hash = 0;
    size_t style_len = 0;
    int rc = mo_validate_and_hash_desc(desc, g_mo.session_gen, &hash, &style_len);
    if (rc != V3MF_OK) {
        ++g_mo.dropped;
        ReleaseSRWLockExclusive(&g_mo.lock);
        return rc;
    }

    if (s->content_hash == hash && strcmp(s->style_name, desc->style_name) == 0) {
        ++g_mo.hits;
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_OK;
    }

    rc = mo_populate_slot_locked(idx, owner, s->view_id, desc, hash, style_len, NULL);
    ReleaseSRWLockExclusive(&g_mo.lock);
    return rc;
}

static int mo_release_arrow(V3MF_ArrowHandle handle) {
    HMODULE owner = mo_require_caller();
    if (!owner) return V3MF_EPERM;
    if (handle == 0) return V3MF_EARG;

    uint32_t idx = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (idx >= V3MF_MAP_ARROW_POOL_CAPACITY || gen == 0) return V3MF_EARG;

    AcquireSRWLockExclusive(&g_mo.lock);
    if (!g_mo.slots) {
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_ENOTFOUND;
    }
    MapArrowSlot *s = &g_mo.slots[idx];
    if (s->state != MAP_SLOT_ACTIVE || s->generation != gen) {
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_ENOTFOUND;
    }
    if (s->owner != owner) {
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_EPERM;
    }

    mo_release_active_slot_same_device_locked(idx);
    ReleaseSRWLockExclusive(&g_mo.lock);
    return V3MF_OK;
}

static int mo_submit_view_batch(const V3MF_ArrowViewBatch *batch, V3MF_ArrowHandle *out_handles) {
    HMODULE owner = mo_require_caller();
    if (!owner) return V3MF_EPERM;
    if (!batch || batch->struct_size < sizeof(V3MF_ArrowViewBatch) || batch->reserved != 0u ||
        batch->view_id == V3MF_MO_MANUAL_VIEW) {
        return V3MF_EARG;
    }
    if (batch->count > 0u && !batch->descs) return V3MF_EARG;

    AcquireSRWLockExclusive(&g_mo.lock);
    if (batch->session_gen != 0u && batch->session_gen != g_mo.session_gen) {
        g_mo.dropped += batch->count;
        if (out_handles && batch->count > 0u) {
            memset(out_handles, 0, sizeof(V3MF_ArrowHandle) * batch->count);
        }
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_EBUSY;
    }

    /* Empty batch clears this view without triggering lazy pool allocation. */
    if (batch->count == 0u) {
        if (g_mo.slots) {
            for (uint32_t i = 0; i < V3MF_MAP_ARROW_POOL_CAPACITY; ++i) {
                MapArrowSlot *s = &g_mo.slots[i];
                if (s->state == MAP_SLOT_ACTIVE && s->owner == owner && s->view_id == batch->view_id) {
                    mo_release_active_slot_same_device_locked(i);
                }
            }
        }
        mo_set_view_pending_locked(owner, batch->view_id, 0u);
        ReleaseSRWLockExclusive(&g_mo.lock);
        return V3MF_OK;
    }

    int rc = mo_ensure_pool_locked();
    if (rc != V3MF_OK) {
        g_mo.failures += batch->count;
        if (out_handles) memset(out_handles, 0, sizeof(V3MF_ArrowHandle) * batch->count);
        ReleaseSRWLockExclusive(&g_mo.lock);
        return rc;
    }

    if (out_handles) {
        memset(out_handles, 0, sizeof(V3MF_ArrowHandle) * batch->count);
    }

    /* Allocate small temporary per-item working arrays (stack fast path <= 64). */
    uint64_t stack_hashes[64];
    size_t   stack_slens[64];
    uint8_t  stack_status[64]; /* 0=need_build, 1=hit, 2=invalid, 3=stale */

    uint64_t *hashes = stack_hashes;
    size_t   *slens = stack_slens;
    uint8_t  *status = stack_status;
    int heap_tmp = 0;

    if (batch->count > 64u) {
        hashes = (uint64_t *)calloc(batch->count, sizeof(uint64_t));
        slens = (size_t *)calloc(batch->count, sizeof(size_t));
        status = (uint8_t *)calloc(batch->count, sizeof(uint8_t));
        if (!hashes || !slens || !status) {
            free(hashes);
            free(slens);
            free(status);
            ReleaseSRWLockExclusive(&g_mo.lock);
            return V3MF_EFAIL;
        }
        heap_tmp = 1;
    } else {
        memset(status, 0, batch->count);
    }

    int has_invalid = 0;
    int has_stale = 0;
    for (uint32_t i = 0; i < batch->count; ++i) {
        int vrc = mo_validate_and_hash_desc(&batch->descs[i], g_mo.session_gen, &hashes[i], &slens[i]);
        if (vrc == V3MF_OK) {
            status[i] = 0u;
        } else if (vrc == V3MF_EBUSY) {
            status[i] = 3u;
            has_stale = 1;
            ++g_mo.dropped;
        } else {
            status[i] = 2u;
            has_invalid = 1;
            ++g_mo.dropped;
        }
    }

    /* Clear keep marks for this (owner, view_id) and match content-hash hits. */
    for (uint32_t sidx = 0; sidx < V3MF_MAP_ARROW_POOL_CAPACITY; ++sidx) {
        MapArrowSlot *s = &g_mo.slots[sidx];
        if (s->state == MAP_SLOT_ACTIVE && s->owner == owner && s->view_id == batch->view_id) {
            s->keep_mark = 0;
            for (uint32_t i = 0; i < batch->count; ++i) {
                if (status[i] == 0u && s->content_hash == hashes[i] &&
                    strcmp(s->style_name, batch->descs[i].style_name) == 0) {
                    s->keep_mark = 1;
                    status[i] = 1u;
                    ++g_mo.hits;
                    if (out_handles) {
                        out_handles[i] = mo_make_handle(sidx, s->generation);
                    }
                    break;
                }
            }
        }
    }

    /* Release active arrows in this view that are no longer part of the batch. */
    for (uint32_t sidx = 0; sidx < V3MF_MAP_ARROW_POOL_CAPACITY; ++sidx) {
        MapArrowSlot *s = &g_mo.slots[sidx];
        if (s->state == MAP_SLOT_ACTIVE && s->owner == owner &&
            s->view_id == batch->view_id && !s->keep_mark) {
            mo_release_active_slot_same_device_locked(sidx);
        }
    }

    /* Progressive cold-build within frame count and time budgets.
     * Both successful and failed backend upload attempts consume budget so a
     * failing backend cannot trigger an unbounded per-frame retry storm. */
    uint32_t max_cold = batch->max_cold_builds ? batch->max_cold_builds : V3MF_MAP_DEFAULT_COLD_BUILDS_PER_FRAME;
    uint32_t budget_us = batch->frame_budget_us ? batch->frame_budget_us : V3MF_MAP_DEFAULT_FRAME_BUDGET_US;
    uint64_t start_us = mo_now_us_locked();
    uint32_t attempted_builds = 0;
    uint32_t deferred = 0;
    int hit_quota = 0;

    for (uint32_t i = 0; i < batch->count; ++i) {
        if (status[i] != 0u) continue;

        uint64_t elapsed = mo_now_us_locked() - start_us;
        if (attempted_builds >= max_cold || (attempted_builds > 0u && elapsed >= (uint64_t)budget_us)) {
            ++deferred;
            continue;
        }

        uint32_t slot_idx = 0;
        int arc = mo_find_available_slot_locked(&slot_idx);
        if (arc == V3MF_EQUOTA) {
            hit_quota = 1;
            ++g_mo.dropped;
            continue;
        }

        V3MF_ArrowHandle h = 0;
        int prc = mo_populate_slot_locked(slot_idx, owner, batch->view_id,
                                          &batch->descs[i], hashes[i], slens[i], &h);
        ++attempted_builds;
        if (prc == V3MF_OK) {
            if (out_handles) out_handles[i] = h;
        }
    }

    mo_set_view_pending_locked(owner, batch->view_id, deferred);

    if (heap_tmp) {
        free(hashes);
        free(slens);
        free(status);
    }

    ReleaseSRWLockExclusive(&g_mo.lock);
    if (hit_quota) return V3MF_EQUOTA;
    if (has_stale) return V3MF_EBUSY;
    if (has_invalid) return V3MF_EARG;
    return V3MF_OK;
}

static int mo_clear_owner(void) {
    HMODULE owner = mo_require_caller();
    if (!owner) return V3MF_EPERM;
    v3mf_map_overlay_disable(owner);
    return V3MF_OK;
}

static int mo_notify_device_lost(void) {
    HMODULE owner = mo_require_caller();
    if (!owner) return V3MF_EPERM;
    v3mf_map_overlay_on_device_lost();
    return V3MF_OK;
}

static int mo_session_reset_locked(uint64_t new_session_gen) {
    if (new_session_gen != 0u && new_session_gen < g_mo.session_gen) {
        return V3MF_EBUSY;
    }
    if (new_session_gen == 0u) {
        ++g_mo.session_gen;
    } else {
        g_mo.session_gen = new_session_gen;
    }
    ++g_mo.overlay_gen;

    if (g_mo.slots) {
        for (uint32_t i = 0; i < V3MF_MAP_ARROW_POOL_CAPACITY; ++i) {
            MapArrowSlot *s = &g_mo.slots[i];
            if (s->state == MAP_SLOT_RETIRED_PERMANENT) continue;
            if (s->state == MAP_SLOT_ACTIVE) {
                mo_release_active_slot_same_device_locked(i);
            }
            if (s->state == MAP_SLOT_REUSABLE && s->has_native_object) {
                s->needs_lease_validation = 1;
            }
        }
    }
    memset(g_mo.views, 0, sizeof(g_mo.views));
    g_mo.pending_total = 0u;
    return V3MF_OK;
}

static int mo_notify_session_reset(uint64_t new_session_gen) {
    HMODULE owner = mo_require_caller();
    if (!owner) return V3MF_EPERM;
    AcquireSRWLockExclusive(&g_mo.lock);
    int rc = mo_session_reset_locked(new_session_gen);
    ReleaseSRWLockExclusive(&g_mo.lock);
    return rc;
}

static int mo_query_stats(V3MF_MapOverlayStats *out) {
    if (!out || out->struct_size < sizeof(V3MF_MapOverlayStats)) return V3MF_EARG;
    if (!InterlockedCompareExchange(&g_mo.started, 0, 0) ||
        InterlockedCompareExchange(&g_mo.stopped, 0, 0)) {
        return V3MF_EBUSY;
    }

    AcquireSRWLockShared(&g_mo.lock);
    out->struct_size = (uint32_t)sizeof(V3MF_MapOverlayStats);
    out->capacity = V3MF_MAP_ARROW_POOL_CAPACITY;
    out->active_slots = g_mo.active_slots;
    out->retired_slots = g_mo.retired_slots;
    out->pending = g_mo.pending_total;
    out->reserved = 0u;
    out->hits = g_mo.hits;
    out->failures = g_mo.failures;
    out->dropped = g_mo.dropped;
    out->generation = g_mo.overlay_gen;
    ReleaseSRWLockShared(&g_mo.lock);
    return V3MF_OK;
}

/* ---- Host lifecycle & diagnostics ---- */

void v3mf_map_overlay_start(const V3MF_API *api, V3mfMapOverlayCaller caller) {
    if (InterlockedCompareExchange(&g_mo.started, 0, 0)) {
        v3mf_map_overlay_stop();
    }
    memset(&g_mo, 0, sizeof(g_mo));
    InitializeSRWLock(&g_mo.lock);
    QueryPerformanceFrequency(&g_mo.qpc_freq);
    g_mo.api = api;
    g_mo.caller = caller;
    g_mo.session_gen = 1u;
    g_mo.overlay_gen = 1u;
    InterlockedExchange(&g_mo.started, 1);
}

void v3mf_map_overlay_set_backend(const V3mfMapOverlayBackend *backend) {
    AcquireSRWLockExclusive(&g_mo.lock);
    if (backend && backend->struct_size >= sizeof(V3mfMapOverlayBackend)) {
        g_mo.backend = *backend;
        g_mo.has_backend = 1;
    } else {
        memset(&g_mo.backend, 0, sizeof(g_mo.backend));
        g_mo.has_backend = 0;
    }
    ReleaseSRWLockExclusive(&g_mo.lock);
}

void v3mf_map_overlay_disable(HMODULE owner) {
    if (!owner || !InterlockedCompareExchange(&g_mo.started, 0, 0)) return;

    AcquireSRWLockExclusive(&g_mo.lock);
    if (g_mo.slots) {
        for (uint32_t i = 0; i < V3MF_MAP_ARROW_POOL_CAPACITY; ++i) {
            if (g_mo.slots[i].state == MAP_SLOT_ACTIVE && g_mo.slots[i].owner == owner) {
                mo_release_active_slot_same_device_locked(i);
            }
        }
    }
    mo_clear_owner_views_locked(owner);
    ReleaseSRWLockExclusive(&g_mo.lock);
}

void v3mf_map_overlay_on_device_lost(void) {
    if (!InterlockedCompareExchange(&g_mo.started, 0, 0)) return;

    AcquireSRWLockExclusive(&g_mo.lock);
    ++g_mo.overlay_gen;
    if (g_mo.slots) {
        for (uint32_t i = 0; i < V3MF_MAP_ARROW_POOL_CAPACITY; ++i) {
            MapArrowSlot *s = &g_mo.slots[i];
            if (s->state == MAP_SLOT_RETIRED_PERMANENT) continue;
            if (s->state == MAP_SLOT_ACTIVE || s->state == MAP_SLOT_REUSABLE || s->has_native_object) {
                mo_retire_slot_permanently_locked(s);
            }
        }
    }
    memset(g_mo.views, 0, sizeof(g_mo.views));
    g_mo.pending_total = 0u;
    ReleaseSRWLockExclusive(&g_mo.lock);
}

void v3mf_map_overlay_on_session_reset(uint64_t new_session_gen) {
    if (!InterlockedCompareExchange(&g_mo.started, 0, 0)) return;

    AcquireSRWLockExclusive(&g_mo.lock);
    (void)mo_session_reset_locked(new_session_gen);
    ReleaseSRWLockExclusive(&g_mo.lock);
}

void v3mf_map_overlay_stop(void) {
    if (!InterlockedCompareExchange(&g_mo.started, 0, 0)) return;
    InterlockedExchange(&g_mo.stopped, 1);

    AcquireSRWLockExclusive(&g_mo.lock);
    if (InterlockedCompareExchange(&g_mo.backend_attached, 0, 0)) {
        InterlockedExchange(&g_mo.backend_attached, 0);
        if (g_mo.has_backend && g_mo.backend.detach) {
            g_mo.backend.detach(g_mo.backend.ctx);
        }
    }
    if (g_mo.slots) {
        free(g_mo.slots);
        g_mo.slots = NULL;
        InterlockedExchange(&g_mo.pool_allocated, 0);
    }
    g_mo.active_slots = 0u;
    g_mo.retired_slots = 0u;
    g_mo.pending_total = 0u;
    memset(g_mo.views, 0, sizeof(g_mo.views));
    ReleaseSRWLockExclusive(&g_mo.lock);
}

int v3mf_map_overlay_pool_allocated(void) {
    return InterlockedCompareExchange(&g_mo.pool_allocated, 0, 0) ? 1 : 0;
}

int v3mf_map_overlay_backend_attached(void) {
    return InterlockedCompareExchange(&g_mo.backend_attached, 0, 0) ? 1 : 0;
}

const V3MF_MapOverlay *v3mf_map_overlay_service(void) {
    static const V3MF_MapOverlay service = {
        (uint32_t)sizeof(V3MF_MapOverlay),
        V3MF_MAP_OVERLAY_VERSION,
        mo_acquire_arrow,
        mo_update_arrow,
        mo_release_arrow,
        mo_submit_view_batch,
        mo_clear_owner,
        mo_notify_device_lost,
        mo_notify_session_reset,
        mo_query_stats
    };
    if (!InterlockedCompareExchange(&g_mo.started, 0, 0) ||
        InterlockedCompareExchange(&g_mo.stopped, 0, 0)) {
        return NULL;
    }
    return &service;
}
