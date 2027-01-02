/* SPDX-License-Identifier: MIT
 * Host implementation of v3mf.gui_vars.v1:
 *   - Host-memory typed KV store (text / bool / int64) isolated by owner HMODULE
 *   - Shared-lock reads with zero engine polling
 *   - Immediate mark_gui_dirty() bridge to v3perf.gui.v1 with safe fallback when absent
 *   - Automatic per-owner cleanup on plugin fault or rollback
 */
#include "gui_vars.h"
#include "v3mf_ini.h"
#include "v3mf_services.h"
#include <string.h>

#define GV_MAX_ENTRIES   512u
#define GV_MAX_PER_OWNER 128u

enum {
    GV_TYPE_NONE = 0,
    GV_TYPE_TEXT = 1,
    GV_TYPE_BOOL = 2,
    GV_TYPE_I64  = 3
};

typedef struct GvEntry {
    int       in_use;
    HMODULE   owner;
    uint32_t  type;
    char      key[V3MF_GUI_VAR_MAX_KEY + 1u];
    char      text[V3MF_GUI_VAR_MAX_VAL + 1u];
    size_t    text_len;
    int       bval;
    int64_t   ival;
} GvEntry;

static SRWLOCK gv_lock = SRWLOCK_INIT;
static volatile LONG64 gv_local_epoch = 0;
static volatile LONG64 gv_monotonic_epoch = 0;

static struct {
    const V3MF_API *api;
    GuiVarsCaller   caller;
    int             initialized;
    GvEntry         entries[GV_MAX_ENTRIES];
} gv;

static int gv_valid_key(const char *key) {
    if (!key || !key[0]) return 0;
    unsigned char c0 = (unsigned char)key[0];
    if (!((c0 >= 'a' && c0 <= 'z') || (c0 >= 'A' && c0 <= 'Z') || (c0 >= '0' && c0 <= '9'))) {
        return 0;
    }
    for (size_t i = 0; i <= V3MF_GUI_VAR_MAX_KEY; ++i) {
        unsigned char c = (unsigned char)key[i];
        if (!c) return i > 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-')) {
            return 0;
        }
    }
    return 0;
}

static uint64_t gv_advance_monotonic(uint64_t candidate) {
    for (;;) {
        LONG64 prev = InterlockedCompareExchange64(&gv_monotonic_epoch, 0, 0);
        uint64_t prev_u = (uint64_t)prev;
        if (candidate <= prev_u) return prev_u;
        if (InterlockedCompareExchange64(&gv_monotonic_epoch, (LONG64)candidate, prev) == prev) {
            return candidate;
        }
    }
}

static void gv_mark_dirty(void) {
    const V3MF_API *api = NULL;
    AcquireSRWLockShared(&gv_lock);
    api = gv.api;
    ReleaseSRWLockShared(&gv_lock);

    uint64_t local_ep = (uint64_t)InterlockedIncrement64(&gv_local_epoch);
    uint64_t ext_ep = 0;
    if (api) {
        /* Always look up dynamically so withdrawn v3perf.gui.v1 tables never dangle. */
        const V3PerfGuiV1 *perf_gui = v3perf_gui_get(api);
        if (perf_gui) {
            perf_gui->mark_gui_dirty();
            ext_ep = perf_gui->gui_dirty_epoch();
        }
    }
    gv_advance_monotonic(local_ep + ext_ep);
}

static uint64_t gv_dirty_epoch(void) {
    const V3MF_API *api = NULL;
    AcquireSRWLockShared(&gv_lock);
    api = gv.api;
    ReleaseSRWLockShared(&gv_lock);

    uint64_t local_ep = (uint64_t)InterlockedCompareExchange64(&gv_local_epoch, 0, 0);
    uint64_t ext_ep = 0;
    if (api) {
        const V3PerfGuiV1 *perf_gui = v3perf_gui_get(api);
        if (perf_gui) ext_ep = perf_gui->gui_dirty_epoch();
    }
    return gv_advance_monotonic(local_ep + ext_ep);
}

static int gv_find_key_locked(const char *key) {
    for (uint32_t i = 0; i < GV_MAX_ENTRIES; ++i) {
        if (gv.entries[i].in_use && v3mf_ascii_ieq(gv.entries[i].key, key)) {
            return (int)i;
        }
    }
    return -1;
}

static int gv_prepare_slot_locked(const char *key, HMODULE *out_owner, int *out_idx) {
    if (!gv.initialized || !gv.caller) return V3MF_EPERM;
    HMODULE owner = gv.caller();
    if (!owner) return V3MF_EPERM;

    int idx = gv_find_key_locked(key);
    if (idx >= 0) {
        if (gv.entries[idx].owner != owner) return V3MF_EPERM;
        *out_owner = owner;
        *out_idx = idx;
        return V3MF_OK;
    }

    uint32_t owned = 0;
    int free_idx = -1;
    for (uint32_t i = 0; i < GV_MAX_ENTRIES; ++i) {
        if (gv.entries[i].in_use) {
            if (gv.entries[i].owner == owner) ++owned;
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (owned >= GV_MAX_PER_OWNER || free_idx < 0) return V3MF_EQUOTA;
    *out_owner = owner;
    *out_idx = free_idx;
    return V3MF_OK;
}

static int gv_set_text(const char *key, const char *utf8_value) {
    if (!gv_valid_key(key) || !utf8_value) return V3MF_EARG;
    size_t len = strnlen(utf8_value, V3MF_GUI_VAR_MAX_VAL + 1u);
    if (len > V3MF_GUI_VAR_MAX_VAL) return V3MF_EARG;

    HMODULE owner = NULL;
    int idx = -1;
    AcquireSRWLockExclusive(&gv_lock);
    int rc = gv_prepare_slot_locked(key, &owner, &idx);
    if (rc == V3MF_OK) {
        GvEntry *e = &gv.entries[idx];
        memset(e, 0, sizeof(*e));
        e->in_use = 1;
        e->owner = owner;
        e->type = GV_TYPE_TEXT;
        memcpy(e->key, key, strlen(key) + 1u);
        if (len > 0) memcpy(e->text, utf8_value, len);
        e->text[len] = '\0';
        e->text_len = len;
    }
    ReleaseSRWLockExclusive(&gv_lock);

    if (rc == V3MF_OK) gv_mark_dirty();
    return rc;
}

static int gv_get_text(const char *key, char *out, size_t capacity) {
    if (out && capacity > 0) out[0] = '\0';
    if (!gv_valid_key(key) || !out || capacity == 0) return V3MF_EARG;

    int rc = V3MF_ENOTFOUND;
    AcquireSRWLockShared(&gv_lock);
    if (gv.initialized) {
        int idx = gv_find_key_locked(key);
        if (idx >= 0) {
            const GvEntry *e = &gv.entries[idx];
            if (e->type != GV_TYPE_TEXT) {
                rc = V3MF_EARG;
            } else if (e->text_len >= capacity) {
                /* Avoid returning truncated multi-byte UTF-8. */
                out[0] = '\0';
                rc = V3MF_EQUOTA;
            } else {
                if (e->text_len > 0) memcpy(out, e->text, e->text_len);
                out[e->text_len] = '\0';
                rc = V3MF_OK;
            }
        }
    }
    ReleaseSRWLockShared(&gv_lock);
    return rc;
}

static int gv_set_bool(const char *key, int value) {
    if (!gv_valid_key(key)) return V3MF_EARG;

    HMODULE owner = NULL;
    int idx = -1;
    AcquireSRWLockExclusive(&gv_lock);
    int rc = gv_prepare_slot_locked(key, &owner, &idx);
    if (rc == V3MF_OK) {
        GvEntry *e = &gv.entries[idx];
        memset(e, 0, sizeof(*e));
        e->in_use = 1;
        e->owner = owner;
        e->type = GV_TYPE_BOOL;
        memcpy(e->key, key, strlen(key) + 1u);
        e->bval = value ? 1 : 0;
    }
    ReleaseSRWLockExclusive(&gv_lock);

    if (rc == V3MF_OK) gv_mark_dirty();
    return rc;
}

static int gv_get_bool(const char *key, int *out) {
    if (!gv_valid_key(key) || !out) return V3MF_EARG;

    int rc = V3MF_ENOTFOUND;
    AcquireSRWLockShared(&gv_lock);
    if (gv.initialized) {
        int idx = gv_find_key_locked(key);
        if (idx >= 0) {
            const GvEntry *e = &gv.entries[idx];
            if (e->type != GV_TYPE_BOOL) {
                rc = V3MF_EARG;
            } else {
                *out = e->bval;
                rc = V3MF_OK;
            }
        }
    }
    ReleaseSRWLockShared(&gv_lock);
    return rc;
}

static int gv_set_i64(const char *key, int64_t value) {
    if (!gv_valid_key(key)) return V3MF_EARG;

    HMODULE owner = NULL;
    int idx = -1;
    AcquireSRWLockExclusive(&gv_lock);
    int rc = gv_prepare_slot_locked(key, &owner, &idx);
    if (rc == V3MF_OK) {
        GvEntry *e = &gv.entries[idx];
        memset(e, 0, sizeof(*e));
        e->in_use = 1;
        e->owner = owner;
        e->type = GV_TYPE_I64;
        memcpy(e->key, key, strlen(key) + 1u);
        e->ival = value;
    }
    ReleaseSRWLockExclusive(&gv_lock);

    if (rc == V3MF_OK) gv_mark_dirty();
    return rc;
}

static int gv_get_i64(const char *key, int64_t *out) {
    if (!gv_valid_key(key) || !out) return V3MF_EARG;

    int rc = V3MF_ENOTFOUND;
    AcquireSRWLockShared(&gv_lock);
    if (gv.initialized) {
        int idx = gv_find_key_locked(key);
        if (idx >= 0) {
            const GvEntry *e = &gv.entries[idx];
            if (e->type != GV_TYPE_I64) {
                rc = V3MF_EARG;
            } else {
                *out = e->ival;
                rc = V3MF_OK;
            }
        }
    }
    ReleaseSRWLockShared(&gv_lock);
    return rc;
}

static int gv_remove_var(const char *key) {
    if (!gv_valid_key(key)) return V3MF_EARG;

    AcquireSRWLockExclusive(&gv_lock);
    int rc = V3MF_EPERM;
    if (gv.initialized && gv.caller) {
        HMODULE owner = gv.caller();
        if (owner) {
            int idx = gv_find_key_locked(key);
            if (idx < 0) {
                rc = V3MF_ENOTFOUND;
            } else if (gv.entries[idx].owner != owner) {
                rc = V3MF_EPERM;
            } else {
                memset(&gv.entries[idx], 0, sizeof(gv.entries[idx]));
                rc = V3MF_OK;
            }
        }
    }
    ReleaseSRWLockExclusive(&gv_lock);

    if (rc == V3MF_OK) gv_mark_dirty();
    return rc;
}

void v3mf_gui_vars_init(const V3MF_API *api, GuiVarsCaller caller) {
    if (!api || !caller) return;
    AcquireSRWLockExclusive(&gv_lock);
    if (!gv.initialized) {
        gv.api = api;
        gv.caller = caller;
        gv.initialized = 1;
    }
    ReleaseSRWLockExclusive(&gv_lock);
}

void v3mf_gui_vars_disable(HMODULE owner) {
    if (!owner) return;
    int removed = 0;
    AcquireSRWLockExclusive(&gv_lock);
    for (uint32_t i = 0; i < GV_MAX_ENTRIES; ++i) {
        if (gv.entries[i].in_use && gv.entries[i].owner == owner) {
            memset(&gv.entries[i], 0, sizeof(gv.entries[i]));
            ++removed;
        }
    }
    ReleaseSRWLockExclusive(&gv_lock);

    if (removed > 0) gv_mark_dirty();
}

void v3mf_gui_vars_shutdown(void) {
    AcquireSRWLockExclusive(&gv_lock);
    memset(&gv, 0, sizeof(gv));
    ReleaseSRWLockExclusive(&gv_lock);
}

const V3MF_GuiVars *v3mf_gui_vars_service(void) {
    static const V3MF_GuiVars service = {
        (uint32_t)sizeof(V3MF_GuiVars),
        V3MF_GUI_VARS_VERSION,
        gv_set_text,
        gv_get_text,
        gv_set_bool,
        gv_get_bool,
        gv_set_i64,
        gv_get_i64,
        gv_remove_var,
        gv_mark_dirty,
        gv_dirty_epoch
    };
    int ready = 0;
    AcquireSRWLockShared(&gv_lock);
    ready = gv.initialized;
    ReleaseSRWLockShared(&gv_lock);
    return ready ? &service : NULL;
}
