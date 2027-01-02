/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stddef.h>
#include <string.h>
#include "v3mf_services.h"
#include "v3mf_sdk.h"

_Static_assert(sizeof(V3SessionResetEventV1) == 16 &&
               offsetof(V3SessionResetEventV1, reason) == 4 &&
               offsetof(V3SessionResetEventV1, session_gen) == 8, "reset event ABI");
_Static_assert(sizeof(V3PerfSessionV1) == 40 &&
               offsetof(V3PerfSessionV1, session_gen) == 8 &&
               offsetof(V3PerfSessionV1, mp_role) == 16 &&
               offsetof(V3PerfSessionV1, mp_flag_alt) == 24 &&
               offsetof(V3PerfSessionV1, is_singleplayer) == 32, "session ABI");
_Static_assert(sizeof(V3PerfGuiV1) == 24 &&
               offsetof(V3PerfGuiV1, mark_gui_dirty) == 8 &&
               offsetof(V3PerfGuiV1, gui_dirty_epoch) == 16, "GUI ABI");
_Static_assert(sizeof(V3PerfGameV1) == 32 &&
               offsetof(V3PerfGameV1, session) == 8 &&
               offsetof(V3PerfGameV1, gui) == 16 &&
               offsetof(V3PerfGameV1, invalidate_vfs_neg_cache) == 24, "game ABI");

static uint64_t counter(void) { return 1; }
static uint8_t flag(void) { return 0; }
static int singleplayer(void) { return 1; }
static void invalidate(void) {}

static int stub_vfs_mem(const char *p, const void *b, size_t n, uint32_t f) { (void)p; (void)b; (void)n; (void)f; return V3MF_OK; }
static int stub_vfs_path(const char *id, const char *path, uint32_t f) { (void)id; (void)path; (void)f; return V3MF_OK; }
static int stub_vfs_unmount(void) { return V3MF_OK; }
static int stub_vfs_query(const char *k, V3MF_VfsMountInfo *o) { (void)k; (void)o; return V3MF_ENOTFOUND; }

static int stub_gv_set_t(const char *k, const char *v) { (void)k; (void)v; return V3MF_OK; }
static int stub_gv_get_t(const char *k, char *o, size_t c) { (void)k; (void)o; (void)c; return V3MF_ENOTFOUND; }
static int stub_gv_set_b(const char *k, int v) { (void)k; (void)v; return V3MF_OK; }
static int stub_gv_get_b(const char *k, int *o) { (void)k; (void)o; return V3MF_ENOTFOUND; }
static int stub_gv_set_i(const char *k, int64_t v) { (void)k; (void)v; return V3MF_OK; }
static int stub_gv_get_i(const char *k, int64_t *o) { (void)k; (void)o; return V3MF_ENOTFOUND; }
static int stub_gv_rem(const char *k) { (void)k; return V3MF_ENOTFOUND; }

static int stub_gfx_p(v3mf_gfx_present_fn f, void *u, int32_t o, uint32_t p) { (void)f; (void)u; (void)o; (void)p; return V3MF_OK; }
static int stub_gfx_up(v3mf_gfx_present_fn f, void *u) { (void)f; (void)u; return V3MF_OK; }
static int stub_gfx_r(v3mf_gfx_resize_fn f, void *u) { (void)f; (void)u; return V3MF_OK; }
static int stub_gfx_d(v3mf_gfx_device_fn f, void *u) { (void)f; (void)u; return V3MF_OK; }
static int stub_gfx_w(v3mf_gfx_wndproc_fn f, void *u, int32_t o) { (void)f; (void)u; (void)o; return V3MF_OK; }
static int stub_gfx_uw(v3mf_gfx_wndproc_fn f, void *u) { (void)f; (void)u; return V3MF_OK; }
static int stub_gfx_h(uint32_t vk, uint32_t m, v3mf_gfx_hotkey_fn f, void *u) { (void)vk; (void)m; (void)f; (void)u; return V3MF_OK; }
static int stub_gfx_active(void) { return 0; }

static int stub_mo_acq(const V3MF_ArrowDesc *d, V3MF_ArrowHandle *h) { (void)d; (void)h; return V3MF_OK; }
static int stub_mo_upd(V3MF_ArrowHandle h, const V3MF_ArrowDesc *d) { (void)h; (void)d; return V3MF_OK; }
static int stub_mo_rel(V3MF_ArrowHandle h) { (void)h; return V3MF_OK; }
static int stub_mo_sub(const V3MF_ArrowViewBatch *b, V3MF_ArrowHandle *h) { (void)b; (void)h; return V3MF_OK; }
static int stub_mo_clr(void) { return V3MF_OK; }
static int stub_mo_rst(uint64_t g) { (void)g; return V3MF_OK; }
static int stub_mo_st(V3MF_MapOverlayStats *o) { (void)o; return V3MF_OK; }

static int stub_tk_sub(v3mf_task_fn f, void *u, uint64_t *id) { (void)f; (void)u; (void)id; return V3MF_OK; }
static int stub_tk_wait(uint64_t id, uint32_t ms) { (void)id; (void)ms; return V3MF_OK; }
static int stub_tk_can(uint64_t id) { (void)id; return V3MF_OK; }
static uint32_t stub_tk_cnt(void) { return 0u; }

static int stub_mem_q(V3MF_MemoryStats *o) { (void)o; return V3MF_OK; }

static V3PerfSessionV1 session = {sizeof(session), 1, counter, flag, flag, singleplayer};
static V3PerfGuiV1 gui = {sizeof(gui), 1, invalidate, counter};
static V3PerfGameV1 game = {sizeof(game), 1, &session, &gui, invalidate};
static V3MF_Vfs vfs_tbl = {sizeof(vfs_tbl), 1, stub_vfs_mem, stub_vfs_path, stub_vfs_path, stub_vfs_unmount, stub_vfs_query, counter};
static V3MF_GuiVars gv_tbl = {sizeof(gv_tbl), 1, stub_gv_set_t, stub_gv_get_t, stub_gv_set_b, stub_gv_get_b, stub_gv_set_i, stub_gv_get_i, stub_gv_rem, invalidate, counter};
static V3MF_Gfx gfx_tbl = {sizeof(gfx_tbl), 1, stub_gfx_p, stub_gfx_up, stub_gfx_r, stub_gfx_r, stub_gfx_d, stub_gfx_d, stub_gfx_w, stub_gfx_uw, stub_gfx_h, stub_gfx_h, stub_gfx_active};
static V3MF_MapOverlay mo_tbl = {sizeof(mo_tbl), 1, stub_mo_acq, stub_mo_upd, stub_mo_rel, stub_mo_sub, stub_mo_clr, stub_mo_clr, stub_mo_rst, stub_mo_st};
static V3MF_Task task_tbl = {sizeof(task_tbl), 1, stub_tk_sub, stub_tk_wait, stub_tk_can, stub_tk_cnt};
static V3MF_Memory mem_tbl = {sizeof(mem_tbl), 1, stub_mem_q};
static int withdrawn;
static unsigned queries;

static const void *lookup(const char *name) {
    ++queries;
    if (withdrawn) return NULL;
    if (!strcmp(name, "v3perf.session.v1")) return &session;
    if (!strcmp(name, "v3perf.gui.v1")) return &gui;
    if (!strcmp(name, "v3perf.game.v1")) return &game;
    if (!strcmp(name, V3MF_VFS_SERVICE)) return &vfs_tbl;
    if (!strcmp(name, V3MF_GUI_VARS_SERVICE)) return &gv_tbl;
    if (!strcmp(name, V3MF_GFX_SERVICE)) return &gfx_tbl;
    if (!strcmp(name, V3MF_MAP_OVERLAY_SERVICE)) return &mo_tbl;
    if (!strcmp(name, V3MF_TASK_SERVICE)) return &task_tbl;
    if (!strcmp(name, V3MF_MEMORY_SERVICE)) return &mem_tbl;
    return NULL;
}

static void unavailable(const V3MF_API *api) {
    assert(!v3perf_session_get(api) && !v3perf_gui_get(api) && !v3perf_game_get(api));
    assert(!v3mf_vfs_get(api) && !v3mf_gui_vars_get(api) && !v3mf_gfx_get(api));
    assert(!v3mf_map_overlay_get(api) && !v3mf_task_get(api) && !v3mf_memory_get(api));
    assert(v3mf_sdk_services(api) == 0u);
}

int main(void) {
    V3MF_API api = {0};
    unavailable(NULL);
    api.struct_size = sizeof(api);
    unavailable(&api);
    api.get_service = lookup;
    api.struct_size = offsetof(V3MF_API, get_service) + sizeof(api.get_service) - 1;
    unavailable(&api);
    assert(!queries);
    ++api.struct_size;
    assert(v3perf_session_get(&api) == &session && v3perf_gui_get(&api) == &gui);
    assert(v3perf_game_get(&api) == &game);

    --session.struct_size;
    assert(!v3perf_session_get(&api) && !v3perf_game_get(&api));
    ++session.struct_size;
    gui.abi_version = 2;
    assert(!v3perf_gui_get(&api) && !v3perf_game_get(&api));
    gui.abi_version = 1;
    session.mp_flag_alt = NULL;
    assert(!v3perf_session_get(&api) && !v3perf_game_get(&api));
    session.mp_flag_alt = flag;
    gui.mark_gui_dirty = NULL;
    assert(!v3perf_gui_get(&api) && !v3perf_game_get(&api));
    gui.mark_gui_dirty = invalidate;
    game.invalidate_vfs_neg_cache = NULL;
    assert(!v3perf_game_get(&api));
    game.invalidate_vfs_neg_cache = invalidate;
    game.abi_version = 2;
    assert(!v3perf_game_get(&api));
    game.abi_version = 1;
    --game.struct_size;
    assert(!v3perf_game_get(&api));
    game.struct_size = sizeof(game) + 8; /* An appended tail is compatible. */
    assert(v3perf_game_get(&api) == &game);

    /* Validate all 6 new PR #33 framework services and v3mf_sdk_services() bitmask. */
    const uint32_t expected_bits = V3MF_SDK_VFS | V3MF_SDK_GUI_VARS | V3MF_SDK_GFX |
                                   V3MF_SDK_MAP_OVERLAY | V3MF_SDK_TASK | V3MF_SDK_MEMORY;
    assert(v3mf_vfs_get(&api) == &vfs_tbl && v3mf_gui_vars_get(&api) == &gv_tbl);
    assert(v3mf_gfx_get(&api) == &gfx_tbl && v3mf_map_overlay_get(&api) == &mo_tbl);
    assert(v3mf_task_get(&api) == &task_tbl && v3mf_memory_get(&api) == &mem_tbl);
    assert(v3mf_sdk_services(&api) == expected_bits);

    --vfs_tbl.struct_size;
    assert(!v3mf_vfs_get(&api));
    vfs_tbl.struct_size = sizeof(vfs_tbl) + 8;
    assert(v3mf_vfs_get(&api) == &vfs_tbl);
    vfs_tbl.abi_version = 2u;
    assert(!v3mf_vfs_get(&api));
    vfs_tbl.abi_version = 1u;

    gv_tbl.mark_dirty = NULL;
    assert(!v3mf_gui_vars_get(&api));
    gv_tbl.mark_dirty = invalidate;

    gfx_tbl.is_active = NULL;
    assert(!v3mf_gfx_get(&api));
    gfx_tbl.is_active = stub_gfx_active;

    mo_tbl.query_stats = NULL;
    assert(!v3mf_map_overlay_get(&api));
    mo_tbl.query_stats = stub_mo_st;

    task_tbl.worker_count = NULL;
    assert(!v3mf_task_get(&api));
    task_tbl.worker_count = stub_tk_cnt;

    --mem_tbl.struct_size;
    assert(!v3mf_memory_get(&api));
    mem_tbl.struct_size = sizeof(mem_tbl) + 8;
    assert(v3mf_memory_get(&api) == &mem_tbl);

    withdrawn = 1;
    unavailable(&api);
    return 0;
}
