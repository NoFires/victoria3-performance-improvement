/* SPDX-License-Identifier: MIT
 * Standalone offline unit tests for v3mf.gfx.v1.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/gfx.c"

static const HMODULE kOwnerA = (HMODULE)(uintptr_t)0x1001u;
static const HMODULE kOwnerB = (HMODULE)(uintptr_t)0x2002u;
static const HMODULE kOwnerBad = (HMODULE)(uintptr_t)0x3003u;

static HMODULE g_test_caller = NULL;
static HMODULE g_test_tls_owner = NULL;
static int g_test_grant = 0;

static HMODULE test_caller(void) {
    return g_test_grant ? g_test_caller : NULL;
}

static HMODULE test_swap(HMODULE next) {
    HMODULE prev = g_test_tls_owner;
    g_test_tls_owner = next;
    return prev;
}

typedef struct FaultLog {
    int count;
    HMODULE last_owner;
    uint32_t last_code;
    char last_stage[64];
} FaultLog;

static FaultLog g_fault_log;

static void test_fault(HMODULE owner, uint32_t code, const char *stage) {
    ++g_fault_log.count;
    g_fault_log.last_owner = owner;
    g_fault_log.last_code = code;
    if (stage) {
        size_t len = strlen(stage);
        if (len >= sizeof(g_fault_log.last_stage)) len = sizeof(g_fault_log.last_stage) - 1;
        memcpy(g_fault_log.last_stage, stage, len);
        g_fault_log.last_stage[len] = '\0';
    } else {
        g_fault_log.last_stage[0] = '\0';
    }
}

typedef struct FakeBackendState {
    int attach_calls;
    int detach_calls;
    int fail_attach;
    int live;
} FakeBackendState;

static int fake_attach(void *ctx) {
    FakeBackendState *st = (FakeBackendState *)ctx;
    ++st->attach_calls;
    if (st->fail_attach) return V3MF_EFAIL;
    st->live = 1;
    return V3MF_OK;
}

static void fake_detach(void *ctx) {
    FakeBackendState *st = (FakeBackendState *)ctx;
    ++st->detach_calls;
    st->live = 0;
}

static int fake_is_live(void *ctx) {
    const FakeBackendState *st = (const FakeBackendState *)ctx;
    return st->live;
}

/* ---- ABI & getter tests ---- */

static V3MF_Gfx g_abi_table;

static const void *abi_lookup(const char *name) {
    return (name && strcmp(name, V3MF_GFX_SERVICE) == 0) ? &g_abi_table : NULL;
}

static void test_abi_and_getter(void) {
    V3MF_API api;
    memset(&api, 0, sizeof(api));
    assert(v3mf_gfx_get(NULL) == NULL);
    api.struct_size = (uint32_t)sizeof(api);
    assert(v3mf_gfx_get(&api) == NULL);

    v3mf_gfx_start(&api, test_caller, test_swap, test_fault);
    const V3MF_Gfx *real = v3mf_gfx_service();
    assert(real != NULL && v3mf_gfx_valid(real));
    g_abi_table = *real;
    api.get_service = abi_lookup;

    assert(v3mf_gfx_get(&api) == &g_abi_table);

    --g_abi_table.struct_size;
    assert(v3mf_gfx_get(&api) == NULL);
    g_abi_table.struct_size = (uint32_t)sizeof(g_abi_table) + 16u; /* forward-compatible tail */
    assert(v3mf_gfx_get(&api) == &g_abi_table);
    g_abi_table.struct_size = (uint32_t)sizeof(g_abi_table);

    g_abi_table.abi_version = 2u;
    assert(v3mf_gfx_get(&api) == NULL);
    g_abi_table.abi_version = V3MF_GFX_VERSION;

    g_abi_table.subscribe_wndproc = NULL;
    assert(v3mf_gfx_get(&api) == NULL);
    g_abi_table.subscribe_wndproc = real->subscribe_wndproc;
    assert(v3mf_gfx_get(&api) == &g_abi_table);

    v3mf_gfx_stop();
    assert(v3mf_gfx_service() == NULL);
}

/* ---- Callback helpers ---- */

typedef struct OrderTrace {
    int ids[32];
    uint32_t phases[32];
    int32_t hresults[32];
    uint64_t frames[32];
    uint32_t flags[32];
    int count;
} OrderTrace;

typedef struct PresentCtx {
    int id;
    HMODULE expected_owner;
    OrderTrace *trace;
    int crash;
} PresentCtx;

static void on_present(const V3MF_GfxFrame *frame, void *user) {
    PresentCtx *c = (PresentCtx *)user;
    assert(g_test_tls_owner == c->expected_owner);
    assert(frame && frame->struct_size == sizeof(V3MF_GfxFrame));
    if (c->crash) {
        RaiseException(0xE0424201u, 0, 0, NULL);
    }
    int idx = c->trace->count++;
    assert(idx < 32);
    c->trace->ids[idx] = c->id;
    c->trace->phases[idx] = frame->phase;
    c->trace->hresults[idx] = frame->last_hresult;
    c->trace->frames[idx] = frame->frame_index;
    c->trace->flags[idx] = frame->present_flags;
}

typedef struct ResizeLog {
    uint32_t w[8];
    uint32_t h[8];
    int before[8];
    int count;
} ResizeLog;

static void on_resize(uint32_t w, uint32_t h, int is_before, void *user) {
    ResizeLog *log = (ResizeLog *)user;
    int idx = log->count++;
    assert(idx < 8);
    log->w[idx] = w;
    log->h[idx] = h;
    log->before[idx] = is_before;
}

typedef struct DeviceLog {
    int lost_events[8];
    int count;
} DeviceLog;

static void on_device(int is_lost, void *user) {
    DeviceLog *log = (DeviceLog *)user;
    int idx = log->count++;
    assert(idx < 8);
    log->lost_events[idx] = is_lost;
}

typedef struct WndProcCtx {
    int id;
    int calls;
    int set_mouse;
    int set_kbd;
    int set_consumed;
    int saw_mouse_before;
    int crash;
} WndProcCtx;

static void on_wndproc(void *hwnd, uint32_t msg, uintptr_t wp, intptr_t lp,
                       V3MF_GfxInputResult *res, void *user) {
    (void)hwnd; (void)msg; (void)wp; (void)lp;
    WndProcCtx *c = (WndProcCtx *)user;
    ++c->calls;
    c->saw_mouse_before = res->want_capture_mouse;
    if (c->crash) {
        RaiseException(0xE0424202u, 0, 0, NULL);
    }
    if (c->set_mouse) res->want_capture_mouse = 1;
    if (c->set_kbd) res->want_capture_keyboard = 1;
    if (c->set_consumed) res->consumed = 1;
}

typedef struct HotkeyCtx {
    int calls;
    int last_down;
    uint32_t last_mods;
    int consume;
    int crash;
} HotkeyCtx;

static int on_hotkey(uint32_t vk, uint32_t mods, int is_down, void *user) {
    (void)vk;
    HotkeyCtx *c = (HotkeyCtx *)user;
    ++c->calls;
    c->last_down = is_down;
    c->last_mods = mods;
    if (c->crash) {
        RaiseException(0xE0424203u, 0, 0, NULL);
    }
    return c->consume;
}

static int32_t g_fake_present_hr = 0;

static int32_t fake_orig_present(void *swap_chain, uint32_t sync_interval, uint32_t flags, void *ctx) {
    (void)swap_chain; (void)sync_interval; (void)flags; (void)ctx;
    return g_fake_present_hr;
}

/* ---- Core scenarios ---- */

static void test_lazy_attach_and_permissions(void) {
    FakeBackendState bst;
    memset(&bst, 0, sizeof(bst));
    memset(&g_fault_log, 0, sizeof(g_fault_log));

    V3mfGfxBackend backend = {
        (uint32_t)sizeof(V3mfGfxBackend),
        fake_attach,
        fake_detach,
        fake_is_live,
        &bst
    };

    v3mf_gfx_start(NULL, test_caller, test_swap, test_fault);
    v3mf_gfx_set_backend(&backend);
    const V3MF_Gfx *gfx = v3mf_gfx_service();
    assert(gfx != NULL);

    /* Zero subscriptions: 0 attach, inactive. */
    assert(v3mf_gfx_subscriber_count() == 0);
    assert(v3mf_gfx_backend_attached() == 0);
    assert(gfx->is_active() == 0);
    assert(bst.attach_calls == 0 && bst.detach_calls == 0);

    /* Permission gate (no V3MF_CAP_GFX). */
    g_test_grant = 0;
    g_test_caller = kOwnerA;
    OrderTrace trace;
    memset(&trace, 0, sizeof(trace));
    PresentCtx ctx = {1, kOwnerA, &trace, 0};
    assert(gfx->subscribe_present(on_present, &ctx, 0, V3MF_GFX_PHASE_PRE) == V3MF_EPERM);
    assert(bst.attach_calls == 0 && v3mf_gfx_subscriber_count() == 0);

    /* Attach failure rolls back subscription cleanly. */
    g_test_grant = 1;
    bst.fail_attach = 1;
    assert(gfx->subscribe_present(on_present, &ctx, 0, V3MF_GFX_PHASE_PRE) == V3MF_EFAIL);
    assert(bst.attach_calls == 1 && v3mf_gfx_subscriber_count() == 0 && gfx->is_active() == 0);

    /* Successful lazy attach on first subscription. */
    bst.fail_attach = 0;
    assert(gfx->subscribe_present(on_present, &ctx, 0, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    assert(bst.attach_calls == 2 && v3mf_gfx_backend_attached() == 1 && gfx->is_active() == 1);

    /* Duplicate registration rejected. */
    assert(gfx->subscribe_present(on_present, &ctx, 0, V3MF_GFX_PHASE_PRE) == V3MF_EEXIST);
    /* Invalid phase rejected. */
    assert(gfx->subscribe_present(on_present, &ctx, 0, 99u) == V3MF_EARG);

    /* Unsubscribe last subscriber detaches backend cleanly. */
    assert(gfx->unsubscribe_present(on_present, &ctx) == V3MF_OK);
    assert(v3mf_gfx_subscriber_count() == 0 && v3mf_gfx_backend_attached() == 0 && gfx->is_active() == 0);
    assert(bst.detach_calls == 1);
    assert(gfx->unsubscribe_present(on_present, &ctx) == V3MF_ENOTFOUND);

    v3mf_gfx_stop();
}

static void test_present_resize_device_reset(void) {
    FakeBackendState bst;
    memset(&bst, 0, sizeof(bst));
    V3mfGfxBackend backend = {
        (uint32_t)sizeof(V3mfGfxBackend),
        fake_attach, fake_detach, fake_is_live, &bst
    };

    v3mf_gfx_start(NULL, test_caller, test_swap, test_fault);
    v3mf_gfx_set_backend(&backend);
    const V3MF_Gfx *gfx = v3mf_gfx_service();

    OrderTrace trace;
    memset(&trace, 0, sizeof(trace));
    PresentCtx pre_hi = {20, kOwnerB, &trace, 0};
    PresentCtx pre_lo = {10, kOwnerA, &trace, 0};
    PresentCtx pre_tie = {11, kOwnerB, &trace, 0};
    PresentCtx post_a = {30, kOwnerA, &trace, 0};

    g_test_grant = 1;
    g_test_caller = kOwnerB;
    assert(gfx->subscribe_present(on_present, &pre_hi, 20, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    g_test_caller = kOwnerA;
    assert(gfx->subscribe_present(on_present, &pre_lo, 5, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    assert(gfx->subscribe_present(on_present, &post_a, 0, V3MF_GFX_PHASE_POST) == V3MF_OK);
    g_test_caller = kOwnerB;
    assert(gfx->subscribe_present(on_present, &pre_tie, 5, V3MF_GFX_PHASE_PRE) == V3MF_OK);

    ResizeLog rlog;
    memset(&rlog, 0, sizeof(rlog));
    DeviceLog dlog;
    memset(&dlog, 0, sizeof(dlog));
    g_test_caller = kOwnerA;
    assert(gfx->subscribe_resize(on_resize, &rlog) == V3MF_OK);
    assert(gfx->subscribe_device_reset(on_device, &dlog) == V3MF_OK);

    /* Present pair: PRE sorted (5 seq1 -> 5 seq2 -> 20), then POST with actual HRESULT. */
    V3MF_GfxFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.struct_size = (uint32_t)sizeof(frame);
    frame.width = 1920u;
    frame.height = 1080u;
    frame.present_flags = 1u; /* DXGI_PRESENT_TEST */
    frame.hwnd = (void *)(uintptr_t)0xABCDu;
    frame.swap_chain = (void *)(uintptr_t)0x1111u;
    frame.device = (void *)(uintptr_t)0x2222u;
    frame.device_context = (void *)(uintptr_t)0x3333u;

    g_fake_present_hr = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 1u, NULL) == 0);
    assert(trace.count == 4);
    assert(trace.ids[0] == 10 && trace.phases[0] == V3MF_GFX_PHASE_PRE && trace.hresults[0] == 0);
    assert(trace.ids[1] == 11 && trace.phases[1] == V3MF_GFX_PHASE_PRE);
    assert(trace.ids[2] == 20 && trace.phases[2] == V3MF_GFX_PHASE_PRE);
    assert(trace.ids[3] == 30 && trace.phases[3] == V3MF_GFX_PHASE_POST && trace.hresults[3] == 0);
    assert(trace.flags[0] == 1u && trace.frames[0] == 1u);

    /* Device lost triggered once on DXGI_ERROR_DEVICE_REMOVED, then rebuilt on S_OK. */
    g_fake_present_hr = V3MF_DXGI_ERR_DEVICE_REMOVED;
    frame.frame_index = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 0u, NULL) == V3MF_DXGI_ERR_DEVICE_REMOVED);
    assert(dlog.count == 1 && dlog.lost_events[0] == 1);
    assert(trace.hresults[trace.count - 1] == V3MF_DXGI_ERR_DEVICE_REMOVED);

    /* Repeated device removed does not spam duplicate lost callbacks. */
    frame.frame_index = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 0u, NULL) == V3MF_DXGI_ERR_DEVICE_REMOVED);
    assert(dlog.count == 1);

    /* Device recreated with a new ID3D11Device* and S_OK. */
    g_fake_present_hr = 0;
    frame.device = (void *)(uintptr_t)0x9999u;
    frame.frame_index = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 0u, NULL) == 0);
    assert(dlog.count == 2 && dlog.lost_events[1] == 0);

    /* Resize before & after. */
    v3mf_gfx_pump_resize(2560u, 1440u, 1);
    v3mf_gfx_pump_resize(2560u, 1440u, 0);
    assert(rlog.count == 2);
    assert(rlog.w[0] == 2560u && rlog.h[0] == 1440u && rlog.before[0] == 1);
    assert(rlog.w[1] == 2560u && rlog.h[1] == 1440u && rlog.before[1] == 0);

    v3mf_gfx_stop();
}

static void test_wndproc_arbitration_and_hotkeys(void) {
    FakeBackendState bst;
    memset(&bst, 0, sizeof(bst));
    V3mfGfxBackend backend = {
        (uint32_t)sizeof(V3mfGfxBackend),
        fake_attach, fake_detach, fake_is_live, &bst
    };

    v3mf_gfx_start(NULL, test_caller, test_swap, test_fault);
    v3mf_gfx_set_backend(&backend);
    const V3MF_Gfx *gfx = v3mf_gfx_service();

    WndProcCtx w1 = {1, 0, 1, 0, 0, 0, 0}; /* captures mouse, does not consume */
    WndProcCtx w2 = {2, 0, 0, 1, 0, 0, 0}; /* sees mouse capture, captures keyboard */
    WndProcCtx w3 = {3, 0, 0, 0, 1, 0, 0}; /* consumes */
    WndProcCtx w4 = {4, 0, 0, 0, 0, 0, 0}; /* lower priority than w3 -> skipped when consumed */

    g_test_grant = 1;
    g_test_caller = kOwnerA;
    assert(gfx->subscribe_wndproc(on_wndproc, &w1, 10) == V3MF_OK);
    g_test_caller = kOwnerB;
    assert(gfx->subscribe_wndproc(on_wndproc, &w2, 20) == V3MF_OK);

    /* Mouse message blocked by aggregated want_capture_mouse, both handlers ran. */
    V3MF_GfxInputResult res;
    int blocked = v3mf_gfx_pump_wndproc(NULL, WM_LBUTTONDOWN, 0, 0, &res);
    assert(blocked == 1);
    assert(res.want_capture_mouse == 1 && res.want_capture_keyboard == 1 && res.consumed == 0);
    assert(w1.calls == 1 && w2.calls == 1 && w2.saw_mouse_before == 1);

    /* Unrelated message (WM_SIZE) not blocked by mouse/kbd capture when consumed == 0. */
    blocked = v3mf_gfx_pump_wndproc(NULL, WM_SIZE, 0, 0, &res);
    assert(blocked == 0 && res.consumed == 0);

    /* Consumed stops propagation to lower-priority subscribers. */
    g_test_caller = kOwnerA;
    assert(gfx->subscribe_wndproc(on_wndproc, &w3, 15) == V3MF_OK);
    g_test_caller = kOwnerB;
    assert(gfx->subscribe_wndproc(on_wndproc, &w4, 30) == V3MF_OK);
    w2.calls = 0;
    blocked = v3mf_gfx_pump_wndproc(NULL, WM_MOUSEMOVE, 0, 0, &res);
    assert(blocked == 1 && res.consumed == 1);
    assert(w3.calls == 1 && w2.calls == 0 && w4.calls == 0);

    /* Hotkey routing with distinct modifiers and invalid argument checks. */
    HotkeyCtx hk_insert = {0, -1, 0, 1, 0};
    HotkeyCtx hk_ctrl_f9 = {0, -1, 0, 1, 0};
    g_test_caller = kOwnerA;
    assert(gfx->register_hotkey(0, 0, on_hotkey, &hk_insert) == V3MF_EARG);
    assert(gfx->register_hotkey(VK_INSERT, 0x100u, on_hotkey, &hk_insert) == V3MF_EARG);
    assert(gfx->register_hotkey(VK_INSERT, V3MF_GFX_MOD_NONE, on_hotkey, &hk_insert) == V3MF_OK);
    assert(gfx->register_hotkey(VK_INSERT, V3MF_GFX_MOD_NONE, on_hotkey, &hk_insert) == V3MF_EEXIST);
    assert(gfx->register_hotkey(VK_F9, V3MF_GFX_MOD_CTRL, on_hotkey, &hk_ctrl_f9) == V3MF_OK);

    assert(v3mf_gfx_pump_hotkey(VK_INSERT, V3MF_GFX_MOD_NONE, 1) == 1);
    assert(hk_insert.calls == 1 && hk_insert.last_down == 1 && hk_ctrl_f9.calls == 0);
    assert(v3mf_gfx_pump_hotkey(VK_F9, V3MF_GFX_MOD_NONE, 1) == 0);
    assert(v3mf_gfx_pump_hotkey(VK_F9, V3MF_GFX_MOD_CTRL, 1) == 1);
    assert(hk_ctrl_f9.calls == 1 && hk_ctrl_f9.last_mods == V3MF_GFX_MOD_CTRL);

    /* Auto-repeat WM_KEYDOWN (bit 30 set) must NOT re-trigger hotkey, while normal keydown does (when no modifiers held). */
    int before_repeat = hk_insert.calls;
    assert(v3mf_gfx_pump_wndproc(NULL, WM_KEYDOWN, (uintptr_t)VK_INSERT, ((intptr_t)1 << 30), &res) == 1);
    assert(hk_insert.calls == before_repeat);

    assert(gfx->unregister_hotkey(VK_INSERT, V3MF_GFX_MOD_NONE, on_hotkey, &hk_insert) == V3MF_OK);
    assert(v3mf_gfx_pump_hotkey(VK_INSERT, V3MF_GFX_MOD_NONE, 1) == 0);

    v3mf_gfx_stop();
}

static void test_multi_plugin_fault_isolation(void) {
    FakeBackendState bst;
    memset(&bst, 0, sizeof(bst));
    memset(&g_fault_log, 0, sizeof(g_fault_log));

    V3mfGfxBackend backend = {
        (uint32_t)sizeof(V3mfGfxBackend),
        fake_attach, fake_detach, fake_is_live, &bst
    };

    v3mf_gfx_start(NULL, test_caller, test_swap, test_fault);
    v3mf_gfx_set_backend(&backend);
    const V3MF_Gfx *gfx = v3mf_gfx_service();

    OrderTrace trace;
    memset(&trace, 0, sizeof(trace));
    PresentCtx bad_pre1 = {100, kOwnerBad, &trace, 1};
    PresentCtx bad_pre2 = {101, kOwnerBad, &trace, 0};
    PresentCtx good_pre = {200, kOwnerB, &trace, 0};
    ResizeLog bad_resize;
    memset(&bad_resize, 0, sizeof(bad_resize));
    ResizeLog good_resize;
    memset(&good_resize, 0, sizeof(good_resize));

    g_test_grant = 1;
    g_test_caller = kOwnerBad;
    assert(gfx->subscribe_present(on_present, &bad_pre1, 1, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    assert(gfx->subscribe_present(on_present, &bad_pre2, 2, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    assert(gfx->subscribe_resize(on_resize, &bad_resize) == V3MF_OK);

    g_test_caller = kOwnerB;
    assert(gfx->subscribe_present(on_present, &good_pre, 3, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    assert(gfx->subscribe_resize(on_resize, &good_resize) == V3MF_OK);

    V3MF_GfxFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.struct_size = (uint32_t)sizeof(frame);
    frame.phase = V3MF_GFX_PHASE_PRE;
    frame.frame_index = 1u;

    /* Bad plugin crashes in first callback -> auto-unsubscribed from all gfx callbacks;
     * bad_pre2 is skipped; good_pre still executes in the same frame! */
    v3mf_gfx_pump_present(&frame);
    assert(g_fault_log.count == 1);
    assert(g_fault_log.last_owner == kOwnerBad);
    assert(g_fault_log.last_code == 0xE0424201u);
    assert(strcmp(g_fault_log.last_stage, "gfx_present_pre") == 0);
    assert(trace.count == 1 && trace.ids[0] == 200);
    assert(gfx->is_active() == 1);

    /* Subsequent resize only hits healthy plugin B. */
    v3mf_gfx_pump_resize(1280u, 720u, 1);
    assert(bad_resize.count == 0 && good_resize.count == 1);

    /* WndProc SEH isolation: crashing owner is unsubscribed while healthy owner B still runs. */
    WndProcCtx bad_wp = {1, 0, 0, 0, 0, 0, 1};
    WndProcCtx good_wp = {2, 0, 1, 0, 0, 0, 0};
    g_test_caller = kOwnerBad;
    assert(gfx->subscribe_wndproc(on_wndproc, &bad_wp, 1) == V3MF_OK);
    g_test_caller = kOwnerB;
    assert(gfx->subscribe_wndproc(on_wndproc, &good_wp, 2) == V3MF_OK);
    V3MF_GfxInputResult wp_res;
    assert(v3mf_gfx_pump_wndproc(NULL, WM_LBUTTONDOWN, 0, 0, &wp_res) == 1);
    assert(g_fault_log.count == 2 && g_fault_log.last_owner == kOwnerBad &&
           g_fault_log.last_code == 0xE0424202u && strcmp(g_fault_log.last_stage, "gfx_wndproc") == 0);
    assert(good_wp.calls == 1 && wp_res.want_capture_mouse == 1);

    /* Hotkey SEH isolation: crashing owner is unsubscribed while healthy owner B still handles hotkey. */
    HotkeyCtx bad_hk = {0, -1, 0, 1, 1};
    HotkeyCtx good_hk = {0, -1, 0, 1, 0};
    g_test_caller = kOwnerBad;
    assert(gfx->register_hotkey(VK_F8, V3MF_GFX_MOD_NONE, on_hotkey, &bad_hk) == V3MF_OK);
    g_test_caller = kOwnerB;
    assert(gfx->register_hotkey(VK_F8, V3MF_GFX_MOD_NONE, on_hotkey, &good_hk) == V3MF_OK);
    assert(v3mf_gfx_pump_hotkey(VK_F8, V3MF_GFX_MOD_NONE, 1) == 1);
    assert(g_fault_log.count == 3 && g_fault_log.last_owner == kOwnerBad &&
           g_fault_log.last_code == 0xE0424203u && strcmp(g_fault_log.last_stage, "gfx_hotkey") == 0);
    assert(good_hk.calls == 1);

    /* Disabling last healthy plugin detaches backend. */
    v3mf_gfx_disable(kOwnerB);
    assert(v3mf_gfx_subscriber_count() == 0 && v3mf_gfx_backend_attached() == 0 && bst.detach_calls == 1);

    v3mf_gfx_stop();
}

/* ---- Host-owned hook ops, rollback, and atomic orig_wndproc persistence ---- */

typedef struct FakeHookOpsState {
    int hook_calls;
    int unhook_calls;
    int fail_on_call;
    void *hooked_targets[4];
    void **out_orig_slots[4];
} FakeHookOpsState;

static int fake_api_hook_forbidden(void *target, void *detour, void **out_orig) {
    (void)target; (void)detour; (void)out_orig;
    assert(0 && "default gfx backend must NEVER call plugin api->hook_raw");
    return V3MF_EPERM;
}

static int fake_api_unhook_forbidden(void *target) {
    (void)target;
    assert(0 && "default gfx backend must NEVER call plugin api->unhook");
    return V3MF_EPERM;
}

static int fake_host_hook_raw(void *target, void *detour, void **out_orig, void *ctx) {
    (void)detour;
    FakeHookOpsState *st = (FakeHookOpsState *)ctx;
    int idx = st->hook_calls++;
    if (idx < 4) st->out_orig_slots[idx] = out_orig;
    if (st->fail_on_call > 0 && st->hook_calls == st->fail_on_call) {
        return V3MF_EHOOK_CONFLICT;
    }
    if (idx < 4) st->hooked_targets[idx] = target;
    *out_orig = (void *)((uintptr_t)target ^ 0x55AAu);
    return V3MF_OK;
}

static int fake_host_unhook(void *target, void *ctx) {
    (void)target;
    FakeHookOpsState *st = (FakeHookOpsState *)ctx;
    ++st->unhook_calls;
    return V3MF_OK;
}

static void test_host_hook_ops_and_wndproc_persistence(void) {
    V3MF_API api;
    memset(&api, 0, sizeof(api));
    api.struct_size = (uint32_t)sizeof(api);
    api.hook_raw = fake_api_hook_forbidden;
    api.unhook = fake_api_unhook_forbidden;

    v3mf_gfx_start(&api, test_caller, test_swap, test_fault);

    FakeHookOpsState hst;
    memset(&hst, 0, sizeof(hst));
    hst.fail_on_call = 2; /* ResizeBuffers hook fails -> Present hook must roll back */
    V3mfGfxHookOps ops = {
        (uint32_t)sizeof(V3mfGfxHookOps),
        fake_host_hook_raw,
        fake_host_unhook,
        &hst
    };
    v3mf_gfx_set_hook_ops(&ops);

    void *t_present = (void *)(uintptr_t)0x10001000u;
    void *t_resize = (void *)(uintptr_t)0x10002000u;
    void *t_present1 = (void *)(uintptr_t)0x10003000u;

    assert(gfx_install_dxgi_hooks(t_present, t_resize, t_present1) == V3MF_EHOOK_CONFLICT);
    assert(hst.hook_calls == 2 && hst.unhook_calls == 1);
    assert(g_gfx_hook_target_present == NULL && g_gfx_hook_target_resize == NULL);

    /* Full install + detach: out_orig pointers MUST be the static persistent slots
     * directly (zero stack-local window before MH_EnableHook) and stay non-NULL after detach. */
    memset(&hst, 0, sizeof(hst));
    assert(gfx_install_dxgi_hooks(t_present, t_resize, t_present1) == V3MF_OK);
    assert(hst.hook_calls == 3);
    assert(hst.out_orig_slots[0] == &g_gfx_orig_present);
    assert(hst.out_orig_slots[1] == &g_gfx_orig_resize);
    assert(hst.out_orig_slots[2] == &g_gfx_orig_present1);
    assert(gfx_atomic_load_static_ptr(&g_gfx_orig_present) == (void *)((uintptr_t)t_present ^ 0x55AAu));
    assert(gfx_atomic_load_static_ptr(&g_gfx_orig_resize) == (void *)((uintptr_t)t_resize ^ 0x55AAu));
    assert(gfx_atomic_load_static_ptr(&g_gfx_orig_present1) == (void *)((uintptr_t)t_present1 ^ 0x55AAu));

    /* Real hidden window subclass + detach: orig_wndproc stays non-NULL for in-flight safety. */
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"V3MFGfxTestWnd", WS_OVERLAPPEDWINDOW,
                                0, 0, 16, 16, NULL, NULL, NULL, NULL);
    assert(hwnd != NULL);
    LONG_PTR original_proc = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    gfx_ensure_wndproc_attached(hwnd);
    assert(GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == (LONG_PTR)(uintptr_t)gfx_shared_wndproc);
    assert((LONG_PTR)(uintptr_t)gfx_atomic_load_ptr(&g_gfx.orig_wndproc) == original_proc);

    gfx_default_detach(NULL);
    assert(hst.unhook_calls == 3);
    assert(GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == original_proc);
    assert(gfx_atomic_load_ptr(&g_gfx.subclassed_hwnd) == NULL);
    assert((LONG_PTR)(uintptr_t)gfx_atomic_load_ptr(&g_gfx.orig_wndproc) == original_proc);
    assert(gfx_atomic_load_static_ptr(&g_gfx_orig_present) != NULL);
    assert(gfx_atomic_load_static_ptr(&g_gfx_orig_resize) != NULL);

    DestroyWindow(hwnd);
    v3mf_gfx_stop();
}

/* ---- Concurrent 0<->1 attach/unsubscribe TOCTOU race regression ---- */

typedef struct RaceBackendState {
    HANDLE entered_attach_ev;
    HANDLE proceed_attach_ev;
    volatile LONG attach_calls;
    volatile LONG detach_calls;
} RaceBackendState;

static int race_attach(void *ctx) {
    RaceBackendState *r = (RaceBackendState *)ctx;
    InterlockedIncrement(&r->attach_calls);
    SetEvent(r->entered_attach_ev);
    assert(WaitForSingleObject(r->proceed_attach_ev, 5000) == WAIT_OBJECT_0);
    return V3MF_OK;
}

static void race_detach(void *ctx) {
    RaceBackendState *r = (RaceBackendState *)ctx;
    InterlockedIncrement(&r->detach_calls);
}

typedef struct DisableThreadArg {
    HANDLE entered_attach_ev;
    HANDLE proceed_attach_ev;
    HMODULE owner;
} DisableThreadArg;

static DWORD WINAPI race_disable_thread(LPVOID param) {
    DisableThreadArg *arg = (DisableThreadArg *)param;
    assert(WaitForSingleObject(arg->entered_attach_ev, 5000) == WAIT_OBJECT_0);
    v3mf_gfx_disable(arg->owner);
    return 0;
}

static DWORD WINAPI race_release_timer_thread(LPVOID param) {
    RaceBackendState *r = (RaceBackendState *)param;
    assert(WaitForSingleObject(r->entered_attach_ev, 5000) == WAIT_OBJECT_0);
    /* Poll until concurrent disable thread empties total_subs to 0 under sub_lock. */
    for (int i = 0; i < 500; ++i) {
        if (v3mf_gfx_subscriber_count() == 0u) break;
        Sleep(2);
    }
    assert(v3mf_gfx_subscriber_count() == 0u);
    SetEvent(r->proceed_attach_ev);
    return 0;
}

static void test_concurrent_zero_one_attach_toctou(void) {
    RaceBackendState r;
    memset(&r, 0, sizeof(r));
    r.entered_attach_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    r.proceed_attach_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    assert(r.entered_attach_ev && r.proceed_attach_ev);

    V3mfGfxBackend backend = {
        (uint32_t)sizeof(V3mfGfxBackend),
        race_attach, race_detach, NULL, &r
    };
    v3mf_gfx_start(NULL, test_caller, test_swap, test_fault);
    v3mf_gfx_set_backend(&backend);
    const V3MF_Gfx *gfx = v3mf_gfx_service();

    DisableThreadArg darg = {r.entered_attach_ev, r.proceed_attach_ev, kOwnerA};
    HANDLE t_dis = CreateThread(NULL, 0, race_disable_thread, &darg, 0, NULL);
    HANDLE t_rel = CreateThread(NULL, 0, race_release_timer_thread, &r, 0, NULL);
    assert(t_dis && t_rel);

    OrderTrace trace;
    memset(&trace, 0, sizeof(trace));
    PresentCtx pctx = {1, kOwnerA, &trace, 0};
    g_test_grant = 1;
    g_test_caller = kOwnerA;
    assert(gfx->subscribe_present(on_present, &pctx, 0, V3MF_GFX_PHASE_PRE) == V3MF_OK);

    assert(WaitForSingleObject(t_dis, 5000) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(t_rel, 5000) == WAIT_OBJECT_0);
    CloseHandle(t_dis);
    CloseHandle(t_rel);
    CloseHandle(r.entered_attach_ev);
    CloseHandle(r.proceed_attach_ev);

    /* Must NEVER leave backend attached with 0 subscribers! */
    assert(v3mf_gfx_subscriber_count() == 0u);
    assert(v3mf_gfx_backend_attached() == 0);
    assert(gfx->is_active() == 0);
    assert(r.attach_calls == 1 && r.detach_calls == 1);

    v3mf_gfx_stop();
}

typedef struct NestedPresentCtx {
    int inner_orig_calls;
} NestedPresentCtx;

static int32_t nested_inner_orig_present(void *swap_chain, uint32_t sync_interval, uint32_t flags, void *ctx) {
    (void)swap_chain; (void)sync_interval; (void)flags;
    NestedPresentCtx *nc = (NestedPresentCtx *)ctx;
    ++nc->inner_orig_calls;
    return 0;
}

static int32_t nested_outer_orig_present(void *swap_chain, uint32_t sync_interval, uint32_t flags, void *ctx) {
    V3MF_GfxFrame inner;
    memset(&inner, 0, sizeof(inner));
    inner.struct_size = (uint32_t)sizeof(inner);
    inner.swap_chain = swap_chain;
    inner.present_flags = flags;
    return v3mf_gfx_pump_present_pair(&inner, nested_inner_orig_present, sync_interval, ctx);
}

static void test_nested_present_reentrancy_guard(void) {
    FakeBackendState bst;
    memset(&bst, 0, sizeof(bst));
    V3mfGfxBackend backend = {
        (uint32_t)sizeof(V3mfGfxBackend),
        fake_attach, fake_detach, fake_is_live, &bst
    };
    v3mf_gfx_start(NULL, test_caller, test_swap, test_fault);
    v3mf_gfx_set_backend(&backend);
    const V3MF_Gfx *gfx = v3mf_gfx_service();

    OrderTrace trace;
    memset(&trace, 0, sizeof(trace));
    PresentCtx pre = {1, kOwnerA, &trace, 0};
    PresentCtx post = {2, kOwnerA, &trace, 0};
    g_test_grant = 1;
    g_test_caller = kOwnerA;
    assert(gfx->subscribe_present(on_present, &pre, 0, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    assert(gfx->subscribe_present(on_present, &post, 0, V3MF_GFX_PHASE_POST) == V3MF_OK);

    NestedPresentCtx nc = {0};
    V3MF_GfxFrame outer;
    memset(&outer, 0, sizeof(outer));
    outer.struct_size = (uint32_t)sizeof(outer);
    outer.swap_chain = (void *)(uintptr_t)0x5555u;
    outer.device = (void *)(uintptr_t)0x6666u;
    assert(v3mf_gfx_pump_present_pair(&outer, nested_outer_orig_present, 1u, &nc) == 0);
    assert(nc.inner_orig_calls == 1);
    assert(trace.count == 2);
    assert(trace.ids[0] == 1 && trace.phases[0] == V3MF_GFX_PHASE_PRE && trace.frames[0] == 1u);
    assert(trace.ids[1] == 2 && trace.phases[1] == V3MF_GFX_PHASE_POST && trace.frames[1] == 1u);

    /* Next frame still pumps normally after guard unwinds. */
    outer.frame_index = 0;
    assert(v3mf_gfx_pump_present_pair(&outer, nested_outer_orig_present, 1u, &nc) == 0);
    assert(nc.inner_orig_calls == 2);
    assert(trace.count == 4 && trace.frames[2] == 2u && trace.frames[3] == 2u);

    v3mf_gfx_stop();
}

/* ---- Primary swap-chain filter & silent device replacement / lost hook ---- */

typedef struct FakeComDevice {
    void **vtbl;
    void *ctx;
    int release_calls;
} FakeComDevice;

typedef struct FakeComSwapChain {
    void **vtbl;
    GfxDxgiSwapChainDesc desc;
    FakeComDevice *device;
    int get_desc_calls;
    int get_device_calls;
    int release_calls;
} FakeComSwapChain;

static uint32_t WINAPI fake_com_release_sc(void *self) {
    FakeComSwapChain *sc = (FakeComSwapChain *)self;
    ++sc->release_calls;
    return 1u;
}

static uint32_t WINAPI fake_com_release_dev(void *self) {
    FakeComDevice *dev = (FakeComDevice *)self;
    ++dev->release_calls;
    return 1u;
}

static int32_t WINAPI fake_sc_get_device(void *self, const GfxGuid *riid, void **ppv) {
    (void)riid;
    FakeComSwapChain *sc = (FakeComSwapChain *)self;
    ++sc->get_device_calls;
    *ppv = sc->device;
    return sc->device ? 0 : (int32_t)0x80004005L;
}

static int32_t WINAPI fake_sc_get_desc(void *self, GfxDxgiSwapChainDesc *desc) {
    FakeComSwapChain *sc = (FakeComSwapChain *)self;
    ++sc->get_desc_calls;
    *desc = sc->desc;
    return 0;
}

static void WINAPI fake_dev_get_imm_ctx(void *self, void **ppctx) {
    FakeComDevice *dev = (FakeComDevice *)self;
    *ppctx = dev->ctx;
}

static int g_fake_orig_present_calls = 0;
static int g_fake_orig_present1_calls = 0;
static int g_fake_orig_resize_calls = 0;
static int32_t g_fake_orig_hook_hr = 0;

static int32_t WINAPI fake_hook_orig_present(void *sc, uint32_t sync, uint32_t flags) {
    (void)sc; (void)sync; (void)flags;
    ++g_fake_orig_present_calls;
    return g_fake_orig_hook_hr;
}

static int32_t WINAPI fake_hook_orig_present1(void *sc, uint32_t sync, uint32_t flags, const void *params) {
    (void)sc; (void)sync; (void)flags; (void)params;
    ++g_fake_orig_present1_calls;
    return g_fake_orig_hook_hr;
}

static int32_t WINAPI fake_hook_orig_resize(void *sc, uint32_t count, uint32_t w, uint32_t h,
                                            uint32_t fmt, uint32_t flags) {
    (void)sc; (void)count; (void)w; (void)h; (void)fmt; (void)flags;
    ++g_fake_orig_resize_calls;
    return 0;
}

static int g_test_lost_hook_calls = 0;

static void test_lost_hook(void) {
    ++g_test_lost_hook_calls;
}

typedef struct OrderedDeviceLog {
    DeviceLog base;
    int hook_calls_on_lost[16];
} OrderedDeviceLog;

static void on_device_ordered(int is_lost, void *user) {
    OrderedDeviceLog *log = (OrderedDeviceLog *)user;
    if (log->base.count < 16) {
        log->hook_calls_on_lost[log->base.count] = g_test_lost_hook_calls;
    }
    on_device(is_lost, &log->base);
}

static void init_fake_swapchain(FakeComSwapChain *sc, void **vtbl, FakeComDevice *dev,
                                HWND hwnd, uint32_t w, uint32_t h) {
    memset(sc, 0, sizeof(*sc));
    memset(vtbl, 0, sizeof(void *) * 24u);
    vtbl[2] = (void *)(uintptr_t)fake_com_release_sc;
    vtbl[7] = (void *)(uintptr_t)fake_sc_get_device;
    vtbl[12] = (void *)(uintptr_t)fake_sc_get_desc;
    sc->vtbl = vtbl;
    sc->device = dev;
    sc->desc.BufferDesc.Width = w;
    sc->desc.BufferDesc.Height = h;
    sc->desc.OutputWindow = hwnd;
    sc->desc.Windowed = TRUE;
}

static void init_fake_device(FakeComDevice *dev, void **vtbl, void *ctx) {
    memset(dev, 0, sizeof(*dev));
    memset(vtbl, 0, sizeof(void *) * 44u);
    vtbl[2] = (void *)(uintptr_t)fake_com_release_dev;
    vtbl[40] = (void *)(uintptr_t)fake_dev_get_imm_ctx;
    dev->vtbl = vtbl;
    dev->ctx = ctx;
}

static void test_primary_swapchain_filter(void) {
    FakeBackendState bst;
    memset(&bst, 0, sizeof(bst));
    V3mfGfxBackend backend = {
        (uint32_t)sizeof(V3mfGfxBackend),
        fake_attach, fake_detach, fake_is_live, &bst
    };
    v3mf_gfx_start(NULL, test_caller, test_swap, test_fault);
    v3mf_gfx_set_backend(&backend);
    g_test_lost_hook_calls = 0;
    v3mf_gfx_set_device_lost_hook(test_lost_hook);

    g_gfx_orig_present = (void *)(uintptr_t)fake_hook_orig_present;
    g_gfx_orig_present1 = (void *)(uintptr_t)fake_hook_orig_present1;
    g_gfx_orig_resize = (void *)(uintptr_t)fake_hook_orig_resize;
    g_fake_orig_present_calls = 0;
    g_fake_orig_present1_calls = 0;
    g_fake_orig_resize_calls = 0;
    g_fake_orig_hook_hr = 0;

    const V3MF_Gfx *gfx = v3mf_gfx_service();
    OrderTrace trace;
    memset(&trace, 0, sizeof(trace));
    PresentCtx ppre = {1, kOwnerA, &trace, 0};
    PresentCtx ppost = {2, kOwnerA, &trace, 0};
    ResizeLog rlog;
    memset(&rlog, 0, sizeof(rlog));
    DeviceLog dlog;
    memset(&dlog, 0, sizeof(dlog));

    g_test_grant = 1;
    g_test_caller = kOwnerA;
    assert(gfx->subscribe_present(on_present, &ppre, 0, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    assert(gfx->subscribe_present(on_present, &ppost, 0, V3MF_GFX_PHASE_POST) == V3MF_OK);
    assert(gfx->subscribe_resize(on_resize, &rlog) == V3MF_OK);
    assert(gfx->subscribe_device_reset(on_device, &dlog) == V3MF_OK);

    HWND hidden_hwnd = CreateWindowExW(0, L"STATIC", L"V3MFHiddenProbe", WS_OVERLAPPEDWINDOW,
                                       0, 0, 8, 8, NULL, NULL, NULL, NULL);
    HWND main_hwnd = CreateWindowExW(0, L"STATIC", L"V3MFMainWnd", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                     0, 0, 64, 64, NULL, NULL, NULL, NULL);
    HWND aux_hwnd = CreateWindowExW(0, L"STATIC", L"V3MFAuxWnd", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    0, 0, 32, 32, NULL, NULL, NULL, NULL);
    assert(hidden_hwnd && main_hwnd && aux_hwnd);
    assert(!IsWindowVisible(hidden_hwnd));
    assert(IsWindowVisible(main_hwnd) && IsWindowVisible(aux_hwnd));

    LONG_PTR hidden_proc = GetWindowLongPtrW(hidden_hwnd, GWLP_WNDPROC);
    LONG_PTR aux_proc = GetWindowLongPtrW(aux_hwnd, GWLP_WNDPROC);

    void *dev_vtbl_1[44], *dev_vtbl_2[44], *dev_vtbl_3[44];
    void *sc_vtbl_1[24], *sc_vtbl_2[24], *sc_vtbl_3[24], *sc_vtbl_4[24];
    FakeComDevice ctx_hidden, ctx_main, ctx_aux, ctx_recreated;
    init_fake_device(&ctx_hidden, dev_vtbl_1, NULL);
    init_fake_device(&ctx_main, dev_vtbl_2, NULL);
    init_fake_device(&ctx_aux, dev_vtbl_3, NULL);
    init_fake_device(&ctx_recreated, dev_vtbl_3, NULL);
    FakeComDevice dev_hidden, dev_main, dev_aux, dev_recreated;
    init_fake_device(&dev_hidden, dev_vtbl_1, &ctx_hidden);
    init_fake_device(&dev_main, dev_vtbl_2, &ctx_main);
    init_fake_device(&dev_aux, dev_vtbl_3, &ctx_aux);
    init_fake_device(&dev_recreated, dev_vtbl_3, &ctx_recreated);

    FakeComSwapChain sc_hidden, sc_main, sc_aux, sc_recreated;
    init_fake_swapchain(&sc_hidden, sc_vtbl_1, &dev_hidden, hidden_hwnd, 8u, 8u);
    init_fake_swapchain(&sc_main, sc_vtbl_2, &dev_main, main_hwnd, 1280u, 720u);
    init_fake_swapchain(&sc_aux, sc_vtbl_3, &dev_aux, aux_hwnd, 640u, 480u);
    init_fake_swapchain(&sc_recreated, sc_vtbl_4, &dev_recreated, main_hwnd, 1920u, 1080u);

    /* 1. Hidden 8x8 probe swap chain is bypassed completely. */
    assert(gfx_hook_present(&sc_hidden, 1u, 0u) == 0);
    assert(g_fake_orig_present_calls == 1);
    assert(trace.count == 0 && dlog.count == 0 && g_test_lost_hook_calls == 0);
    assert(sc_hidden.get_desc_calls == 1 && sc_hidden.get_device_calls == 0);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_swap_chain) == NULL);
    assert(gfx_atomic_load_ptr(&g_gfx.last_device) == NULL);
    assert(GetWindowLongPtrW(hidden_hwnd, GWLP_WNDPROC) == hidden_proc);
    assert(gfx_hook_resize(&sc_hidden, 1u, 8u, 8u, 28u, 0u) == 0);
    assert(rlog.count == 0 && g_fake_orig_resize_calls == 1);

    /* 2. Visible main swap chain latches with a single GetDesc call. */
    assert(gfx_hook_present(&sc_main, 1u, 0u) == 0);
    assert(g_fake_orig_present_calls == 2);
    assert(sc_main.get_desc_calls == 1 && sc_main.get_device_calls == 1);
    assert(trace.count == 2 && trace.phases[0] == V3MF_GFX_PHASE_PRE && trace.phases[1] == V3MF_GFX_PHASE_POST);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_swap_chain) == &sc_main);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_hwnd) == (void *)main_hwnd);
    assert(gfx_atomic_load_ptr(&g_gfx.last_device) == &dev_main);
    assert(dev_main.release_calls == 1 && ctx_main.release_calls == 1);
    assert(GetWindowLongPtrW(main_hwnd, GWLP_WNDPROC) == (LONG_PTR)(uintptr_t)gfx_shared_wndproc);

    /* 3. Visible aux swap chain (different HWND & device) is bypassed on Present1 & ResizeBuffers. */
    assert(gfx_hook_present1(&sc_aux, 1u, 0u, NULL) == 0);
    assert(g_fake_orig_present1_calls == 1);
    assert(sc_aux.get_desc_calls == 1 && sc_aux.get_device_calls == 0);
    assert(trace.count == 2 && dlog.count == 0 && g_test_lost_hook_calls == 0);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_swap_chain) == &sc_main);
    assert(gfx_atomic_load_ptr(&g_gfx.last_device) == &dev_main);
    assert(GetWindowLongPtrW(aux_hwnd, GWLP_WNDPROC) == aux_proc);
    assert(gfx_hook_resize(&sc_aux, 1u, 640u, 480u, 28u, 0u) == 0);
    assert(rlog.count == 0 && g_fake_orig_resize_calls == 2);

    /* 4. Resize on primary swap chain pumps before & after. */
    assert(gfx_hook_resize(&sc_main, 1u, 1280u, 720u, 28u, 0u) == 0);
    assert(rlog.count == 2 && rlog.before[0] == 1 && rlog.before[1] == 0);

    /* 5. Recreated swap chain on the same primary HWND auto-takes over on ResizeBuffers before Present. */
    assert(gfx_hook_resize(&sc_recreated, 1u, 1920u, 1080u, 28u, 0u) == 0);
    assert(sc_recreated.get_desc_calls == 1 && sc_recreated.get_device_calls == 0);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_swap_chain) == &sc_recreated);
    assert(rlog.count == 4 && rlog.w[2] == 1920u && rlog.h[2] == 1080u);
    assert(gfx_hook_present(&sc_recreated, 1u, 0u) == 0);
    assert(sc_recreated.get_desc_calls == 2 && sc_recreated.get_device_calls == 1);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_swap_chain) == &sc_recreated);
    assert(gfx_atomic_load_ptr(&g_gfx.last_device) == &dev_recreated);
    assert(dev_recreated.release_calls == 1 && ctx_recreated.release_calls == 1);
    assert(dlog.count == 2 && dlog.lost_events[0] == 1 && dlog.lost_events[1] == 0);
    assert(g_test_lost_hook_calls == 1);

    /* 6. Destroyed primary HWND is handled safely and allows re-latching onto a live visible window. */
    DestroyWindow(main_hwnd);
    assert(gfx_hook_present(&sc_aux, 1u, 0u) == 0);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_swap_chain) == &sc_aux);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_hwnd) == (void *)aux_hwnd);
    assert(GetWindowLongPtrW(aux_hwnd, GWLP_WNDPROC) == (LONG_PTR)(uintptr_t)gfx_shared_wndproc);

    /* 7. gfx_default_detach clears primary swap chain & HWND and detaches live WndProc. */
    gfx_default_detach(NULL);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_swap_chain) == NULL);
    assert(gfx_atomic_load_ptr(&g_gfx.primary_hwnd) == NULL);
    assert(GetWindowLongPtrW(aux_hwnd, GWLP_WNDPROC) == aux_proc);

    /* Detach on an already-destroyed HWND must remain a safe no-op. */
    DestroyWindow(aux_hwnd);
    DestroyWindow(hidden_hwnd);
    gfx_atomic_store_ptr(&g_gfx.subclassed_hwnd, (void *)aux_hwnd);
    gfx_detach_wndproc();
    assert(gfx_atomic_load_ptr(&g_gfx.subclassed_hwnd) == NULL);

    g_gfx_orig_present = NULL;
    g_gfx_orig_present1 = NULL;
    g_gfx_orig_resize = NULL;
    v3mf_gfx_stop();
}

static void test_silent_device_replace_and_lost_hook(void) {
    FakeBackendState bst;
    memset(&bst, 0, sizeof(bst));
    V3mfGfxBackend backend = {
        (uint32_t)sizeof(V3mfGfxBackend),
        fake_attach, fake_detach, fake_is_live, &bst
    };
    v3mf_gfx_start(NULL, test_caller, test_swap, test_fault);
    v3mf_gfx_set_backend(&backend);
    g_test_lost_hook_calls = 0;
    v3mf_gfx_set_device_lost_hook(test_lost_hook);

    const V3MF_Gfx *gfx = v3mf_gfx_service();
    OrderedDeviceLog dlog;
    memset(&dlog, 0, sizeof(dlog));
    g_test_grant = 1;
    g_test_caller = kOwnerA;
    assert(gfx->subscribe_device_reset(on_device_ordered, &dlog) == V3MF_OK);

    V3MF_GfxFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.struct_size = (uint32_t)sizeof(frame);
    frame.swap_chain = (void *)(uintptr_t)0x7001u;
    frame.device = (void *)(uintptr_t)0xD001u;

    /* 1. Initial frame records device without reset events. */
    g_fake_present_hr = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 1u, NULL) == 0);
    assert(dlog.base.count == 0 && g_test_lost_hook_calls == 0);

    /* 2. Silent device swap (no prior DEVICE_REMOVED) emits [1, 0] and runs hook before device_subs. */
    frame.device = (void *)(uintptr_t)0xD002u;
    frame.frame_index = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 1u, NULL) == 0);
    assert(dlog.base.count == 2);
    assert(dlog.base.lost_events[0] == 1 && dlog.hook_calls_on_lost[0] == 1);
    assert(dlog.base.lost_events[1] == 0 && dlog.hook_calls_on_lost[1] == 1);
    assert(g_test_lost_hook_calls == 1);

    /* 3. Explicit DEVICE_REMOVED increments hook to 2 and emits [1]. */
    g_fake_present_hr = V3MF_DXGI_ERR_DEVICE_REMOVED;
    frame.frame_index = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 0u, NULL) == V3MF_DXGI_ERR_DEVICE_REMOVED);
    assert(dlog.base.count == 3 && dlog.base.lost_events[2] == 1);
    assert(dlog.hook_calls_on_lost[2] == 2 && g_test_lost_hook_calls == 2);

    /* 4. Duplicate DEVICE_REMOVED is suppressed. */
    frame.frame_index = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 0u, NULL) == V3MF_DXGI_ERR_DEVICE_REMOVED);
    assert(dlog.base.count == 3 && g_test_lost_hook_calls == 2);

    /* 5. Recovery with a new device emits [0] only and leaves hook at 2. */
    g_fake_present_hr = 0;
    frame.device = (void *)(uintptr_t)0xD003u;
    frame.frame_index = 0;
    assert(v3mf_gfx_pump_present_pair(&frame, fake_orig_present, 1u, NULL) == 0);
    assert(dlog.base.count == 4 && dlog.base.lost_events[3] == 0);
    assert(dlog.hook_calls_on_lost[3] == 2 && g_test_lost_hook_calls == 2);

    /* 6. Clearing the hook is safe. */
    v3mf_gfx_set_device_lost_hook(NULL);
    v3mf_gfx_pump_device_reset(1);
    assert(dlog.base.count == 5 && dlog.base.lost_events[4] == 1);
    assert(g_test_lost_hook_calls == 2);

    v3mf_gfx_stop();
}

int main(void) {
    test_abi_and_getter();
    test_lazy_attach_and_permissions();
    test_present_resize_device_reset();
    test_wndproc_arbitration_and_hotkeys();
    test_multi_plugin_fault_isolation();
    test_host_hook_ops_and_wndproc_persistence();
    test_concurrent_zero_one_attach_toctou();
    test_nested_present_reentrancy_guard();
    test_primary_swapchain_filter();
    test_silent_device_replace_and_lost_hook();
    printf("test_gfx: ALL PASSED\n");
    return 0;
}
