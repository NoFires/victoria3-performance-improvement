/* SPDX-License-Identifier: MIT
 * Standalone host fallback for v3perf.{session,gui,game}.v1 (Steam Win64 1.15.3).
 *
 * Contract:
 *   - Always check host service table first; never double-hook when V3TaskQueue.dll
 *     already published v3perf.session.v1.
 *   - Never hold internal locks while calling api->get_service, v3mf_hook_raw_add,
 *     v3mf_hook_remove, publish, or api->log.
 *   - All 5 session-reset hooks use v3mf_hook_raw_add + static persistent out_orig slots
 *     read atomically via InterlockedCompareExchangePointer after 24-byte signature
 *     precheck, with full rollback on any hook failure.
 *   - Offline testkit mode and unverified images install 0 hooks and fail closed
 *     (mp_role() == UINT8_MAX, mp_flag_alt() == UINT8_MAX, is_singleplayer() == 0).
 */
#include "session_host.h"
#include "safe_hook.h"
#include <string.h>

enum {
    SH_IMAGE_SIZE  = 0x612f000u,
    SH_RVA_MP_ROLE = 0x5c9d578u,
    SH_RVA_MP_ALT  = 0x5c9d6d0u,
    SH_HOOK_COUNT  = 5u
};

enum {
    SH_STATE_IDLE     = 0,
    SH_STATE_STARTING = 1,
    SH_STATE_STARTED  = 2,
    SH_STATE_STOPPING = 3
};

/* Steam Win64 1.15.3 session-reset sites matching src/performance/scheduling/session_reset.hpp */
static const struct {
    uintptr_t rva;
    uint8_t   bytes[24];
} sh_sites[SH_HOOK_COUNT] = {
    { 0x36af7a0u, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x65, 0x48, 0x8b, 0x04, 0x25, 0x58, 0x00, 0x00, 0x00, 0xbb, 0x70, 0x5b, 0x00, 0x00, 0x48, 0x03, 0x18, 0x80 } },
    { 0x36af6f0u, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x65, 0x48, 0x8b, 0x04, 0x25, 0x58, 0x00, 0x00, 0x00, 0xbb, 0x70, 0x5b, 0x00, 0x00, 0x48, 0x03, 0x18, 0x80 } },
    { 0x3689710u, { 0x48, 0x89, 0x5c, 0x24, 0x10, 0x4c, 0x89, 0x44, 0x24, 0x18, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0xf0, 0x00, 0x00 } },
    { 0x2ddf700u, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0x6c, 0x24, 0xd9, 0x48, 0x81, 0xec } },
    { 0x2ddd900u, { 0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x5b, 0x08, 0x49, 0x89, 0x6b, 0x18, 0x49, 0x89, 0x73, 0x20, 0x57, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00, 0x48 } }
};

typedef void (WINAPI *ShAccessFn)(void);
typedef unsigned char (WINAPI *ShLoadFn)(void *mgr, const void *path, void *cb);
typedef void (WINAPI *ShCommandFn)(void *cmd);

/* Static persistent trampoline slots (never stack or freed heap memory, read atomically). */
static void *g_sh_orig_slots[SH_HOOK_COUNT];
static void *g_sh_hook_targets[SH_HOOK_COUNT];

static volatile LONG   g_sh_state = SH_STATE_IDLE;
static volatile LONG   g_sh_active = 0;
static volatile LONG   g_sh_hooks_installed = 0;
static volatile LONG64 g_sh_session_gen = 1;
static volatile LONG64 g_sh_gui_dirty_epoch = 0;
static volatile LONG64 g_sh_vfs_neg_epoch = 0;
static PVOID volatile  g_sh_post_fn = NULL;
static PVOID volatile  g_sh_game_image = NULL;

static PVOID sh_load_orig_slot(uint32_t idx) {
    return InterlockedCompareExchangePointer((PVOID volatile *)&g_sh_orig_slots[idx], NULL, NULL);
}

static void sh_emit_reset(uint32_t reason) {
    uint64_t gen = (uint64_t)InterlockedIncrement64(&g_sh_session_gen);
    PVOID raw_post = InterlockedCompareExchangePointer(&g_sh_post_fn, NULL, NULL);
    if (raw_post) {
        SessionHostPostEvent post;
        memcpy(&post, &raw_post, sizeof(post));
        V3SessionResetEventV1 ev;
        ev.struct_size = (uint32_t)sizeof(ev);
        ev.reason = reason;
        ev.session_gen = gen;
        post(V3MF_EVENT_SESSION_RESET, &ev, sizeof(ev));
    }
}

static void WINAPI sh_on_destroyed(void) {
    sh_emit_reset((uint32_t)'D');
    PVOID raw = sh_load_orig_slot(0u);
    ShAccessFn orig = NULL;
    memcpy(&orig, &raw, sizeof(orig));
    if (orig) orig();
}

static void WINAPI sh_on_initialized(void) {
    PVOID raw = sh_load_orig_slot(1u);
    ShAccessFn orig = NULL;
    memcpy(&orig, &raw, sizeof(orig));
    if (orig) orig();
    sh_emit_reset((uint32_t)'I');
}

static unsigned char WINAPI sh_on_load(void *mgr, const void *path, void *cb) {
    sh_emit_reset((uint32_t)'L');
    volatile uint32_t end_reason = (uint32_t)'U';
    unsigned char ok = 0;
    PVOID raw = sh_load_orig_slot(2u);
    ShLoadFn orig = NULL;
    memcpy(&orig, &raw, sizeof(orig));
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        if (orig) ok = orig(mgr, path, cb);
        end_reason = ok ? (uint32_t)'l' : (uint32_t)'F';
    } __finally {
        sh_emit_reset(end_reason);
    }
#else
    if (orig) ok = orig(mgr, path, cb);
    end_reason = ok ? (uint32_t)'l' : (uint32_t)'F';
    sh_emit_reset(end_reason);
#endif
    return ok;
}

static void WINAPI sh_on_resync(void *cmd) {
    sh_emit_reset((uint32_t)'R');
    PVOID raw = sh_load_orig_slot(3u);
    ShCommandFn orig = NULL;
    memcpy(&orig, &raw, sizeof(orig));
    if (orig) orig(cmd);
}

static void WINAPI sh_on_hotjoin(void *cmd) {
    sh_emit_reset((uint32_t)'H');
    volatile uint32_t end_reason = (uint32_t)'U';
    PVOID raw = sh_load_orig_slot(4u);
    ShCommandFn orig = NULL;
    memcpy(&orig, &raw, sizeof(orig));
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        if (orig) orig(cmd);
        end_reason = (uint32_t)'h';
    } __finally {
        sh_emit_reset(end_reason);
    }
#else
    if (orig) orig(cmd);
    end_reason = (uint32_t)'h';
    sh_emit_reset(end_reason);
#endif
}

static uint64_t sh_session_gen(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_sh_session_gen, 0, 0);
}

static uint8_t sh_mp_role(void) {
    const uint8_t *img = (const uint8_t *)InterlockedCompareExchangePointer(&g_sh_game_image, NULL, NULL);
    return img ? *(const volatile uint8_t *)(img + SH_RVA_MP_ROLE) : UINT8_MAX;
}

static uint8_t sh_mp_flag_alt(void) {
    const uint8_t *img = (const uint8_t *)InterlockedCompareExchangePointer(&g_sh_game_image, NULL, NULL);
    return img ? (uint8_t)(*(const volatile uint32_t *)(img + SH_RVA_MP_ALT) != 0u) : UINT8_MAX;
}

static int sh_is_singleplayer(void) {
    return sh_mp_role() == 0u && sh_mp_flag_alt() == 0u;
}

static void sh_mark_gui_dirty(void) {
    InterlockedIncrement64(&g_sh_gui_dirty_epoch);
}

static uint64_t sh_gui_dirty_epoch(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_sh_gui_dirty_epoch, 0, 0);
}

static void sh_invalidate_vfs_neg_cache(void) {
    InterlockedIncrement64(&g_sh_vfs_neg_epoch);
}

static const V3PerfSessionV1 g_sh_session_table = {
    (uint32_t)sizeof(V3PerfSessionV1),
    1u,
    sh_session_gen,
    sh_mp_role,
    sh_mp_flag_alt,
    sh_is_singleplayer
};

static const V3PerfGuiV1 g_sh_gui_table = {
    (uint32_t)sizeof(V3PerfGuiV1),
    1u,
    sh_mark_gui_dirty,
    sh_gui_dirty_epoch
};

static V3PerfGameV1 g_sh_game_table = {
    (uint32_t)sizeof(V3PerfGameV1),
    1u,
    &g_sh_session_table,
    &g_sh_gui_table,
    sh_invalidate_vfs_neg_cache
};

static int sh_verify_image(const V3MF_API *api) {
    if (!api || !api->load_mode || !api->image_base || !api->image_size ||
        !api->game_version || !api->game_build_id) {
        return 0;
    }
    if (api->load_mode() == V3MF_MODE_OFFLINE_TESTKIT) return 0;
    if (api->image_size() != SH_IMAGE_SIZE ||
        strcmp(api->game_version(), "release/1.15.3") != 0 ||
        strcmp(api->game_build_id(), "6b0d428d-612f000") != 0) {
        return 0;
    }
    const uint8_t *base = (const uint8_t *)api->image_base();
    if (!base) return 0;
    for (uint32_t i = 0; i < SH_HOOK_COUNT; ++i) {
        if (memcmp(base + sh_sites[i].rva, sh_sites[i].bytes, sizeof(sh_sites[i].bytes)) != 0) {
            return 0;
        }
    }
    return 1;
}

static void sh_remove_installed_hooks(uint32_t count) {
    for (uint32_t j = count; j > 0; --j) {
        if (g_sh_hook_targets[j - 1]) {
            v3mf_hook_remove(NULL, g_sh_hook_targets[j - 1]);
            g_sh_hook_targets[j - 1] = NULL;
        }
    }
}

static int sh_install_hooks(uint8_t *base) {
    void *const detours[SH_HOOK_COUNT] = {
        (void *)&sh_on_destroyed,
        (void *)&sh_on_initialized,
        (void *)&sh_on_load,
        (void *)&sh_on_resync,
        (void *)&sh_on_hotjoin
    };

    for (uint32_t i = 0; i < SH_HOOK_COUNT; ++i) {
        void *target = (void *)(base + sh_sites[i].rva);
        int rc = v3mf_hook_raw_add(NULL, target, detours[i], &g_sh_orig_slots[i]);
        if (rc != V3MF_OK) {
            sh_remove_installed_hooks(i);
            return rc;
        }
        /* Publish trampoline visibility across cores via full barrier. */
        InterlockedCompareExchangePointer((PVOID volatile *)&g_sh_orig_slots[i], NULL, NULL);
        g_sh_hook_targets[i] = target;
    }
    return V3MF_OK;
}

int v3mf_session_host_start(const V3MF_API *api, SessionHostRegister publish, SessionHostPostEvent post) {
    if (!api || !publish || !post) return V3MF_EARG;

    LONG prev = InterlockedCompareExchange(&g_sh_state, SH_STATE_STARTING, SH_STATE_IDLE);
    if (prev == SH_STATE_STARTED) return V3MF_OK;
    if (prev != SH_STATE_IDLE) return V3MF_EBUSY;

    /* All external lookups, hooks, logs and publishes run lock-free (serialized by SH_STATE_STARTING). */
    const void *raw_session = V3MF_HAS(api, get_service) ? api->get_service(V3PERF_SESSION_SERVICE) : NULL;
    const void *raw_gui     = V3MF_HAS(api, get_service) ? api->get_service(V3PERF_GUI_SERVICE) : NULL;
    const void *raw_game    = V3MF_HAS(api, get_service) ? api->get_service(V3PERF_GAME_SERVICE) : NULL;

    const V3PerfSessionV1 *valid_session = v3perf_session_get(api);
    const V3PerfGuiV1     *valid_gui     = v3perf_gui_get(api);

    if (raw_session && raw_gui && raw_game) {
        InterlockedExchange(&g_sh_active, 0);
        InterlockedExchange(&g_sh_hooks_installed, 0);
        InterlockedExchange(&g_sh_state, SH_STATE_STARTED);
        return V3MF_OK;
    }

    PVOID post_ptr = NULL;
    memcpy(&post_ptr, &post, sizeof(post_ptr));
    InterlockedExchangePointer(&g_sh_post_fn, post_ptr);

    int hooks_ok = 0;
    if (!raw_session) {
        if (sh_verify_image(api)) {
            uint8_t *base = (uint8_t *)api->image_base();
            int hrc = sh_install_hooks(base);
            if (hrc == V3MF_OK) {
                InterlockedExchangePointer(&g_sh_game_image, (PVOID)base);
                hooks_ok = 1;
            } else {
                InterlockedExchangePointer(&g_sh_game_image, NULL);
                if (api->log) {
                    api->log(V3MF_LOG_WARN, "session",
                             "fallback session hooks rolled back (rc=%d); failing closed", hrc);
                }
            }
        } else {
            InterlockedExchangePointer(&g_sh_game_image, NULL);
        }
    }

    int rc = V3MF_OK;
    int published_session = 0;
    int published_gui = 0;
    int published_game = 0;

    if (!raw_session) {
        rc = publish(V3PERF_SESSION_SERVICE, &g_sh_session_table);
        if (rc == V3MF_OK) published_session = 1;
    }
    if (rc == V3MF_OK && !raw_gui) {
        rc = publish(V3PERF_GUI_SERVICE, &g_sh_gui_table);
        if (rc == V3MF_OK) published_gui = 1;
    }
    if (rc == V3MF_OK && !raw_game) {
        /* Never splice an unhooked fallback table next to an invalid external table. */
        const V3PerfSessionV1 *game_session = published_session ? &g_sh_session_table : valid_session;
        const V3PerfGuiV1     *game_gui     = published_gui ? &g_sh_gui_table : valid_gui;
        if (game_session && game_gui) {
            g_sh_game_table.session = game_session;
            g_sh_game_table.gui = game_gui;
            rc = publish(V3PERF_GAME_SERVICE, &g_sh_game_table);
            if (rc == V3MF_OK) published_game = 1;
        } else if (api->log) {
            api->log(V3MF_LOG_WARN, "session",
                     "skipping v3perf.game.v1 splice because external session/gui table failed ABI validation");
        }
    }

    int published_any = published_session || published_gui || published_game;
    if (rc != V3MF_OK) {
        if (!published_session) {
            /* Nothing session-facing was exposed: fully roll back hooks & image pointer. */
            InterlockedExchangePointer(&g_sh_post_fn, NULL);
            InterlockedExchangePointer(&g_sh_game_image, NULL);
            if (hooks_ok) {
                sh_remove_installed_hooks(SH_HOOK_COUNT);
                hooks_ok = 0;
            }
            InterlockedExchange(&g_sh_active, published_any ? 1 : 0);
            InterlockedExchange(&g_sh_hooks_installed, 0);
            InterlockedExchange(&g_sh_state, published_any ? SH_STATE_STARTED : SH_STATE_IDLE);
            return rc;
        }
        /* v3perf.session.v1 is already visible in the host table: keep hooks/state consistent
         * rather than leaving a live published session table with detached hooks. */
        if (api->log) {
            api->log(V3MF_LOG_ERROR, "session",
                     "partial fallback publish failed (rc=%d); keeping published session service consistent", rc);
        }
        InterlockedExchange(&g_sh_active, 1);
        InterlockedExchange(&g_sh_hooks_installed, hooks_ok);
        InterlockedExchange(&g_sh_state, SH_STATE_STARTED);
        return rc;
    }

    InterlockedExchange(&g_sh_active, published_any ? 1 : 0);
    InterlockedExchange(&g_sh_hooks_installed, hooks_ok);
    InterlockedExchange(&g_sh_state, SH_STATE_STARTED);
    return V3MF_OK;
}

void v3mf_session_host_stop(void) {
    LONG prev = InterlockedCompareExchange(&g_sh_state, SH_STATE_STOPPING, SH_STATE_STARTED);
    if (prev != SH_STATE_STARTED) return;

    InterlockedExchangePointer(&g_sh_post_fn, NULL);
    InterlockedExchangePointer(&g_sh_game_image, NULL);
    if (InterlockedExchange(&g_sh_hooks_installed, 0)) {
        sh_remove_installed_hooks(SH_HOOK_COUNT);
    }
    InterlockedExchange(&g_sh_active, 0);
    InterlockedExchange(&g_sh_state, SH_STATE_IDLE);
}

int v3mf_session_host_active(void) {
    return (int)InterlockedCompareExchange(&g_sh_active, 0, 0);
}

int v3mf_session_host_hooks_installed(void) {
    return (int)InterlockedCompareExchange(&g_sh_hooks_installed, 0, 0);
}
