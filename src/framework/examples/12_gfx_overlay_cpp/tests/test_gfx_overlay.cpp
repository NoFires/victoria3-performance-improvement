/* SPDX-License-Identifier: MIT
 * Offline test suite for 12_gfx_overlay_cpp using v3mf_testkit.h and local
 * synthetic V3MF_Gfx / V3MF_MapOverlay service tables.
 * Compatible with -fno-exceptions -fno-rtti and MSVC /W4 /WX.
 */
#include "v3mf_testkit.h"
#include "v3mf_services.h"
#include "v3mf_gfx.h"
#include "v3mf_map_overlay.h"
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" int v3mf_plugin_load(const V3MF_API *);

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

namespace {
constexpr uint32_t kDemoOwner = 1u;
constexpr uint32_t kPeerOwner = 2u;

int early_phase = 1;
int opt_overlay_enabled = 1;
int opt_route_count = 2;
int labels_requested = 0;
int labels_mounted_flag = 1;
int defined_options = 0;
int neg_cache_invalidations = 0;
uint64_t session_gen_val = 10u;
uint64_t gui_dirty_epoch_val = 0u;
uint32_t active_owner = kDemoOwner;

// Log capture buffer.
struct LogRecord {
    int level;
    char msg[256];
};
LogRecord logs[128];
int log_count = 0;

void clear_logs() { log_count = 0; }

void capture_log(int level, const char *, const char *fmt, ...) {
    if (log_count >= 128) return;
    LogRecord &r = logs[log_count++];
    r.level = level;
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(r.msg, sizeof(r.msg), fmt ? fmt : "", ap);
    va_end(ap);
}

bool has_log(int level, const char *needle) {
    for (int i = 0; i < log_count; ++i) {
        if (logs[i].level == level && std::strstr(logs[i].msg, needle)) return true;
    }
    return false;
}

int count_log(int level, const char *needle) {
    int n = 0;
    for (int i = 0; i < log_count; ++i) {
        if (logs[i].level == level && std::strstr(logs[i].msg, needle)) ++n;
    }
    return n;
}

// Synthetic V3MF_Gfx service state supporting two independent plugin owners.
struct PresentSub {
    uint32_t owner;
    v3mf_gfx_present_fn fn;
    void *user;
    uint32_t phase;
    bool active;
};
struct ResizeSub {
    uint32_t owner;
    v3mf_gfx_resize_fn fn;
    void *user;
    bool active;
};
struct DeviceSub {
    uint32_t owner;
    v3mf_gfx_device_fn fn;
    void *user;
    bool active;
};
struct WndProcSub {
    uint32_t owner;
    v3mf_gfx_wndproc_fn fn;
    void *user;
    bool active;
};
struct HotkeySub {
    uint32_t owner;
    uint32_t vk;
    uint32_t modifiers;
    v3mf_gfx_hotkey_fn fn;
    void *user;
    bool active;
};

PresentSub g_present_subs[8]{};
ResizeSub  g_resize_subs[8]{};
DeviceSub  g_device_subs[8]{};
WndProcSub g_wndproc_subs[8]{};
HotkeySub  g_hotkey_subs[8]{};
int g_gfx_total_subs = 0;
int g_gfx_calls_after_withdraw = 0;
bool g_gfx_withdrawn = false;

void reset_gfx_mock() {
    std::memset(g_present_subs, 0, sizeof(g_present_subs));
    std::memset(g_resize_subs, 0, sizeof(g_resize_subs));
    std::memset(g_device_subs, 0, sizeof(g_device_subs));
    std::memset(g_wndproc_subs, 0, sizeof(g_wndproc_subs));
    std::memset(g_hotkey_subs, 0, sizeof(g_hotkey_subs));
    g_gfx_total_subs = 0;
    g_gfx_calls_after_withdraw = 0;
    g_gfx_withdrawn = false;
}

int gfx_sub_present(v3mf_gfx_present_fn fn, void *user, int32_t, uint32_t phase) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    if (!fn || (phase != V3MF_GFX_PHASE_PRE && phase != V3MF_GFX_PHASE_POST)) return V3MF_EARG;
    for (auto &s : g_present_subs) {
        if (!s.active) {
            s = {active_owner, fn, user, phase, true};
            ++g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_EQUOTA;
}
int gfx_unsub_present(v3mf_gfx_present_fn fn, void *user) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    int removed = 0;
    for (auto &s : g_present_subs) {
        if (s.active && s.owner == active_owner && s.fn == fn && s.user == user) {
            s.active = false;
            --g_gfx_total_subs;
            ++removed;
        }
    }
    return removed ? V3MF_OK : V3MF_ENOTFOUND;
}
int gfx_sub_resize(v3mf_gfx_resize_fn fn, void *user) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_resize_subs) {
        if (!s.active) {
            s = {active_owner, fn, user, true};
            ++g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_EQUOTA;
}
int gfx_unsub_resize(v3mf_gfx_resize_fn fn, void *user) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_resize_subs) {
        if (s.active && s.owner == active_owner && s.fn == fn && s.user == user) {
            s.active = false;
            --g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_ENOTFOUND;
}
int gfx_sub_device(v3mf_gfx_device_fn fn, void *user) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_device_subs) {
        if (!s.active) {
            s = {active_owner, fn, user, true};
            ++g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_EQUOTA;
}
int gfx_unsub_device(v3mf_gfx_device_fn fn, void *user) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_device_subs) {
        if (s.active && s.owner == active_owner && s.fn == fn && s.user == user) {
            s.active = false;
            --g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_ENOTFOUND;
}
int gfx_sub_wndproc(v3mf_gfx_wndproc_fn fn, void *user, int32_t) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_wndproc_subs) {
        if (!s.active) {
            s = {active_owner, fn, user, true};
            ++g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_EQUOTA;
}
int gfx_unsub_wndproc(v3mf_gfx_wndproc_fn fn, void *user) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_wndproc_subs) {
        if (s.active && s.owner == active_owner && s.fn == fn && s.user == user) {
            s.active = false;
            --g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_ENOTFOUND;
}
int gfx_reg_hotkey(uint32_t vk, uint32_t mods, v3mf_gfx_hotkey_fn fn, void *user) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_hotkey_subs) {
        if (!s.active) {
            s = {active_owner, vk, mods, fn, user, true};
            ++g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_EQUOTA;
}
int gfx_unreg_hotkey(uint32_t vk, uint32_t mods, v3mf_gfx_hotkey_fn fn, void *user) {
    if (g_gfx_withdrawn) { ++g_gfx_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_hotkey_subs) {
        if (s.active && s.owner == active_owner && s.vk == vk && s.modifiers == mods &&
            s.fn == fn && s.user == user) {
            s.active = false;
            --g_gfx_total_subs;
            return V3MF_OK;
        }
    }
    return V3MF_ENOTFOUND;
}
int gfx_is_active() { return g_gfx_total_subs > 0 ? 1 : 0; }

void gfx_disable_owner(uint32_t owner) {
    for (auto &s : g_present_subs) if (s.active && s.owner == owner) { s.active = false; --g_gfx_total_subs; }
    for (auto &s : g_resize_subs) if (s.active && s.owner == owner) { s.active = false; --g_gfx_total_subs; }
    for (auto &s : g_device_subs) if (s.active && s.owner == owner) { s.active = false; --g_gfx_total_subs; }
    for (auto &s : g_wndproc_subs) if (s.active && s.owner == owner) { s.active = false; --g_gfx_total_subs; }
    for (auto &s : g_hotkey_subs) if (s.active && s.owner == owner) { s.active = false; --g_gfx_total_subs; }
}

void fire_present(const V3MF_GfxFrame &frame) {
    for (const auto &s : g_present_subs) {
        if (s.active && s.phase == frame.phase) s.fn(&frame, s.user);
    }
}
void fire_resize(uint32_t w, uint32_t h, int is_before) {
    for (const auto &s : g_resize_subs) {
        if (s.active) s.fn(w, h, is_before, s.user);
    }
}
void fire_device_reset(int is_lost) {
    for (const auto &s : g_device_subs) {
        if (s.active) s.fn(is_lost, s.user);
    }
}
V3MF_GfxInputResult fire_wndproc(uint32_t msg, uintptr_t wp, intptr_t lp) {
    V3MF_GfxInputResult r{};
    for (const auto &s : g_wndproc_subs) {
        if (s.active) {
            s.fn(nullptr, msg, wp, lp, &r, s.user);
            if (r.consumed) break;
        }
    }
    return r;
}
int fire_hotkey(uint32_t vk, uint32_t mods, int is_down) {
    for (const auto &s : g_hotkey_subs) {
        if (s.active && s.vk == vk && s.modifiers == mods) {
            if (s.fn(vk, mods, is_down, s.user)) return 1;
        }
    }
    return 0;
}

// Synthetic V3MF_MapOverlay service state modeling 8,192 capacity, owner isolation,
// permanent RetiredArrowSlots on device loss, and progressive frame deferral.
struct ArrowSlot {
    bool active;
    uint32_t owner;
    uint32_t view_id;
    uint64_t handle;
    uint64_t session_gen;
    float width;
    uint32_t flags;
};

ArrowSlot g_slots[64]{};
uint32_t g_active_slots = 0;
uint32_t g_retired_slots = 0;
uint32_t g_next_handle_gen = 1;
uint64_t g_overlay_gen = 10;
int g_overlay_submit_calls = 0;
int g_overlay_update_calls = 0;
int g_overlay_clear_calls = 0;
int g_overlay_device_lost_calls = 0;
int g_overlay_session_reset_calls = 0;
int g_overlay_calls_after_withdraw = 0;
bool g_overlay_withdrawn = false;
bool g_defer_second_slot_once = false;

void reset_overlay_mock() {
    std::memset(g_slots, 0, sizeof(g_slots));
    g_active_slots = 0;
    g_retired_slots = 0;
    g_next_handle_gen = 1;
    g_overlay_gen = 10;
    g_overlay_submit_calls = 0;
    g_overlay_update_calls = 0;
    g_overlay_clear_calls = 0;
    g_overlay_device_lost_calls = 0;
    g_overlay_session_reset_calls = 0;
    g_overlay_calls_after_withdraw = 0;
    g_overlay_withdrawn = false;
    g_defer_second_slot_once = false;
}

uint32_t count_owner_slots(uint32_t owner) {
    uint32_t n = 0;
    for (const auto &s : g_slots) {
        if (s.active && s.owner == owner) ++n;
    }
    return n;
}

int overlay_acquire(const V3MF_ArrowDesc *desc, V3MF_ArrowHandle *out_handle) {
    if (g_overlay_withdrawn) { ++g_overlay_calls_after_withdraw; return V3MF_EPERM; }
    if (!desc || desc->struct_size < sizeof(*desc) || !desc->style_name || !*desc->style_name ||
        desc->point_count < 2 || !desc->points || !out_handle) return V3MF_EARG;
    if (g_retired_slots + g_active_slots >= V3MF_MAP_ARROW_POOL_CAPACITY) return V3MF_EQUOTA;
    for (uint32_t i = 0; i < 64u; ++i) {
        if (!g_slots[i].active) {
            const uint64_t h = (static_cast<uint64_t>(g_next_handle_gen++) << 32) | i;
            g_slots[i] = {true, active_owner, 0u, h, desc->session_gen ? desc->session_gen : g_overlay_gen,
                          desc->width, desc->flags};
            ++g_active_slots;
            *out_handle = h;
            return V3MF_OK;
        }
    }
    return V3MF_EQUOTA;
}

int overlay_update(V3MF_ArrowHandle handle, const V3MF_ArrowDesc *desc) {
    if (g_overlay_withdrawn) { ++g_overlay_calls_after_withdraw; return V3MF_EPERM; }
    if (!handle || !desc || desc->struct_size < sizeof(*desc)) return V3MF_EARG;
    for (auto &s : g_slots) {
        if (s.active && s.handle == handle) {
            if (s.owner != active_owner) return V3MF_EPERM;
            s.width = desc->width;
            s.flags = desc->flags;
            ++g_overlay_update_calls;
            return V3MF_OK;
        }
    }
    return V3MF_ENOTFOUND;
}

int overlay_release(V3MF_ArrowHandle handle) {
    if (g_overlay_withdrawn) { ++g_overlay_calls_after_withdraw; return V3MF_EPERM; }
    for (auto &s : g_slots) {
        if (s.active && s.handle == handle) {
            if (s.owner != active_owner) return V3MF_EPERM;
            s.active = false;
            --g_active_slots;
            return V3MF_OK;
        }
    }
    return V3MF_ENOTFOUND;
}

int overlay_submit_view_batch(const V3MF_ArrowViewBatch *batch, V3MF_ArrowHandle *out_handles) {
    if (g_overlay_withdrawn) { ++g_overlay_calls_after_withdraw; return V3MF_EPERM; }
    if (!batch || batch->struct_size < sizeof(*batch) || batch->reserved != 0u) return V3MF_EARG;
    ++g_overlay_submit_calls;

    // Release previous view slots belonging ONLY to active_owner.
    for (auto &s : g_slots) {
        if (s.active && s.owner == active_owner && s.view_id == batch->view_id) {
            s.active = false;
            --g_active_slots;
        }
    }

    if (g_retired_slots + g_active_slots + batch->count > V3MF_MAP_ARROW_POOL_CAPACITY) {
        return V3MF_EQUOTA;
    }

    for (uint32_t i = 0; i < batch->count; ++i) {
        if (g_defer_second_slot_once && i == 1u) {
            g_defer_second_slot_once = false;
            if (out_handles) out_handles[i] = 0u;
            continue;
        }
        V3MF_ArrowHandle h = 0u;
        const int rc = overlay_acquire(&batch->descs[i], &h);
        if (rc != V3MF_OK) return rc;
        g_slots[static_cast<uint32_t>(h & 0xFFFFFFFFu)].view_id = batch->view_id;
        if (out_handles) out_handles[i] = h;
    }
    return V3MF_OK;
}

int overlay_clear_owner() {
    if (g_overlay_withdrawn) { ++g_overlay_calls_after_withdraw; return V3MF_EPERM; }
    ++g_overlay_clear_calls;
    for (auto &s : g_slots) {
        if (s.active && s.owner == active_owner) {
            s.active = false;
            --g_active_slots;
        }
    }
    return V3MF_OK;
}

int overlay_notify_device_lost() {
    if (g_overlay_withdrawn) { ++g_overlay_calls_after_withdraw; return V3MF_EPERM; }
    ++g_overlay_device_lost_calls;
    // Permanently retire all currently active slots (never returned to quota).
    for (auto &s : g_slots) {
        if (s.active) {
            s.active = false;
            --g_active_slots;
            ++g_retired_slots;
        }
    }
    return V3MF_OK;
}

int overlay_notify_session_reset(uint64_t new_gen) {
    if (g_overlay_withdrawn) { ++g_overlay_calls_after_withdraw; return V3MF_EPERM; }
    ++g_overlay_session_reset_calls;
    g_overlay_gen = new_gen;
    return V3MF_OK;
}

int overlay_query_stats(V3MF_MapOverlayStats *out) {
    if (!out || out->struct_size < sizeof(*out)) return V3MF_EARG;
    out->capacity = V3MF_MAP_ARROW_POOL_CAPACITY;
    out->active_slots = g_active_slots;
    out->retired_slots = g_retired_slots;
    out->pending = 0;
    out->reserved = 0;
    out->hits = 0;
    out->failures = 0;
    out->dropped = 0;
    out->generation = g_overlay_gen;
    return V3MF_OK;
}

// Other mock service tables.
int mock_request_pack(const char *id) {
    if (!id || std::strcmp(id, "example.gfx_overlay.labels")) return V3MF_EARG;
    ++labels_requested;
    return V3MF_OK;
}
int mock_mounted_pack(const char *id) {
    return (id && !std::strcmp(id, "example.gfx_overlay.labels")) ? labels_mounted_flag : 0;
}
int mock_define_opt(const V3MF_Option *o) {
    if (!o || early_phase) return V3MF_EARG;
    ++defined_options;
    return V3MF_OK;
}
int mock_get_opt(const char *key, int32_t *val) {
    if (!key || !val) return V3MF_EARG;
    if (!std::strcmp(key, "overlay_enabled")) { *val = opt_overlay_enabled; return V3MF_OK; }
    if (!std::strcmp(key, "route_count")) { *val = opt_route_count; return V3MF_OK; }
    return V3MF_ENOTFOUND;
}
uint8_t mock_role() { return 0; }

const V3MF_Content kContent{sizeof(kContent), 1u, mock_request_pack, mock_mounted_pack};
const V3MF_Config kConfig{
    sizeof(kConfig), 1u, mock_define_opt, mock_get_opt, mock_get_opt,
    [](const char *, int32_t) { return V3MF_EPERM; },
    [](const char *) { return V3MF_EPERM; },
    [](const char *, const char *) { return V3MF_EPERM; },
    [] { return 0; }
};
const V3MF_Gfx kGfx{
    sizeof(kGfx), V3MF_GFX_VERSION,
    gfx_sub_present, gfx_unsub_present,
    gfx_sub_resize, gfx_unsub_resize,
    gfx_sub_device, gfx_unsub_device,
    gfx_sub_wndproc, gfx_unsub_wndproc,
    gfx_reg_hotkey, gfx_unreg_hotkey,
    gfx_is_active
};
const V3MF_MapOverlay kOverlay{
    sizeof(kOverlay), V3MF_MAP_OVERLAY_VERSION,
    overlay_acquire, overlay_update, overlay_release,
    overlay_submit_view_batch, overlay_clear_owner,
    overlay_notify_device_lost, overlay_notify_session_reset,
    overlay_query_stats
};
const V3PerfSessionV1 kSession{
    sizeof(kSession), 1u, [] { return session_gen_val; }, mock_role, mock_role, [] { return 1; }
};
const V3PerfGuiV1 kGui{
    sizeof(kGui), 1u, [] { ++gui_dirty_epoch_val; }, [] { return gui_dirty_epoch_val; }
};
const V3PerfGameV1 kGame{
    sizeof(kGame), 1u, &kSession, &kGui, [] { ++neg_cache_invalidations; }
};

V3MF_API open_mock_host(bool provide_gfx, bool provide_overlay) {
    V3MF_API api = *v3mf_testkit_open_mock(1);
    api.log = capture_log;
    api.is_early_init_phase = [] { return early_phase; };
    api.main_thread_id = [] { return early_phase ? 0u : static_cast<uint32_t>(GetCurrentThreadId()); };
    v3mf_testkit_provide(V3MF_CONTENT_SERVICE, &kContent);
    v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &kConfig);
    v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &kSession);
    v3mf_testkit_provide(V3PERF_GUI_SERVICE, &kGui);
    v3mf_testkit_provide(V3PERF_GAME_SERVICE, &kGame);
    if (provide_gfx) v3mf_testkit_provide(V3MF_GFX_SERVICE, &kGfx);
    if (provide_overlay) v3mf_testkit_provide(V3MF_MAP_OVERLAY_SERVICE, &kOverlay);
    return api;
}

V3MF_GfxFrame make_frame(uint32_t phase, void *dev, uint64_t idx, uint32_t flags = 0u, int32_t hr = 0) {
    V3MF_GfxFrame f{};
    f.struct_size = sizeof(f);
    f.width = 1920u;
    f.height = 1080u;
    f.present_flags = flags;
    f.hwnd = reinterpret_cast<void *>(static_cast<uintptr_t>(0x1000));
    f.swap_chain = reinterpret_cast<void *>(static_cast<uintptr_t>(0x2000));
    f.device = dev;
    f.device_context = reinterpret_cast<void *>(static_cast<uintptr_t>(0x4000));
    f.last_hresult = hr;
    f.phase = phase;
    f.frame_index = idx;
    return f;
}

int peer_present_count = 0;
void peer_on_present(const V3MF_GfxFrame *, void *) { ++peer_present_count; }

int test_api_guards_and_zero_hook_when_disabled() {
    reset_gfx_mock();
    reset_overlay_mock();
    clear_logs();
    early_phase = 1;
    opt_overlay_enabled = 0;
    opt_route_count = 2;
    labels_requested = 0;
    defined_options = 0;
    active_owner = kDemoOwner;

    V3MF_API api = open_mock_host(true, true);
    api.api_version = 1u;
    CHECK(v3mf_plugin_load(&api) == V3MF_EARG);
    api.api_version = 2u;
    api.struct_size = offsetof(V3MF_API, is_early_init_phase);
    CHECK(v3mf_plugin_load(&api) == V3MF_EARG);
    api.struct_size = sizeof(api);

    // Disabled at startup: must register ZERO gfx callbacks and ZERO map overlay allocations.
    CHECK(v3mf_plugin_load(&api) == V3MF_OK);
    CHECK(labels_requested == 1 && defined_options == 0);
    early_phase = 0;
    CHECK(v3mf_testkit_emit(V3MF_EVENT_MAIN_READY, nullptr) == V3MF_OK);
    CHECK(defined_options == 2);
    CHECK(g_gfx_total_subs == 0 && kGfx.is_active() == 0);
    CHECK(g_overlay_submit_calls == 0 && g_active_slots == 0 && g_retired_slots == 0);
    CHECK(has_log(V3MF_LOG_INFO, "zero v3mf.gfx.v1 / v3mf.map_overlay.v1 subscriptions"));

    // Turning overlay_enabled on via CONFIG_CHANGED subscribes on demand.
    opt_overlay_enabled = 1;
    CHECK(v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr) == V3MF_OK);
    CHECK(g_gfx_total_subs == 6 && kGfx.is_active() == 1);

    // Turning it back off unsubscribes completely and returns to zero-hook state.
    opt_overlay_enabled = 0;
    CHECK(v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr) == V3MF_OK);
    CHECK(g_gfx_total_subs == 0 && kGfx.is_active() == 0 && g_overlay_clear_calls == 1);

    v3mf_testkit_close();
    return 0;
}

int test_lifecycle_device_lost_reset_quota_and_isolation() {
    reset_gfx_mock();
    reset_overlay_mock();
    clear_logs();
    early_phase = 1;
    opt_overlay_enabled = 1;
    opt_route_count = 2;
    labels_requested = 0;
    defined_options = 0;
    neg_cache_invalidations = 0;
    session_gen_val = 20u;
    g_overlay_gen = 20u;
    active_owner = kDemoOwner;

    V3MF_API api = open_mock_host(true, true);
    CHECK(v3mf_plugin_load(&api) == V3MF_OK);
    early_phase = 0;
    CHECK(v3mf_testkit_emit(V3MF_EVENT_MAIN_READY, nullptr) == V3MF_OK);
    CHECK(v3mf_testkit_emit(V3MF_EVENT_CONTENT_READY, nullptr) == V3MF_OK);
    CHECK(neg_cache_invalidations == 1);
    CHECK(g_gfx_total_subs == 6 && kGfx.is_active() == 1);

    // Register a coexisting peer plugin with its own Present callback and arrow slot.
    peer_present_count = 0;
    active_owner = kPeerOwner;
    CHECK(kGfx.subscribe_present(peer_on_present, nullptr, 5, V3MF_GFX_PHASE_PRE) == V3MF_OK);
    const V3MF_MapPoint peer_pts[2] = {{1.0f, 0.0f, 1.0f}, {2.0f, 0.0f, 2.0f}};
    V3MF_ArrowDesc peer_desc{};
    peer_desc.struct_size = sizeof(peer_desc);
    peer_desc.flags = V3MF_ARROW_FLAG_VISIBLE;
    peer_desc.style_name = "peer_style";
    peer_desc.rgba = 0xFFFFFFFFu;
    peer_desc.width = 2.0f;
    peer_desc.point_count = 2u;
    peer_desc.points = peer_pts;
    V3MF_ArrowHandle peer_handle = 0u;
    CHECK(kOverlay.acquire_arrow(&peer_desc, &peer_handle) == V3MF_OK && peer_handle != 0u);
    active_owner = kDemoOwner;

    void *dev1 = reinterpret_cast<void *>(static_cast<uintptr_t>(0xD001));
    void *dev2 = reinterpret_cast<void *>(static_cast<uintptr_t>(0xD002));

    // Hidden panel: DXGI_PRESENT_TEST skipped, normal Present builds RTV + routes (with 1 deferred slot)
    // and renders 0 panel frames, 0 input capture.
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev1, 1u, 0x1u));
    CHECK(g_overlay_submit_calls == 0);

    g_defer_second_slot_once = true;
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev1, 2u));
    CHECK(peer_present_count == 2);
    CHECK(g_overlay_submit_calls == 1 && count_owner_slots(kDemoOwner) == 1 && g_overlay_update_calls == 1);
    CHECK(count_log(V3MF_LOG_DEBUG, "panel frame=") == 0);

    V3MF_GfxInputResult r_hidden = fire_wndproc(WM_LBUTTONDOWN, 0, (40 << 16) | 40);
    CHECK(!r_hidden.want_capture_mouse && !r_hidden.consumed);

    // Next frame finishes deferred slot via progressive frame budget.
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev1, 3u));
    CHECK(g_overlay_submit_calls == 2 && count_owner_slots(kDemoOwner) == 2);

    // Toggle panel with VK_F8 hotkey -> marks GUI dirty, renders panel frame, captures inside-rect click.
    const uint64_t dirty_before = gui_dirty_epoch_val;
    CHECK(fire_hotkey(VK_F8, V3MF_GFX_MOD_NONE, 1) == 1);
    CHECK(gui_dirty_epoch_val == dirty_before + 1u);
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev1, 4u));
    CHECK(count_log(V3MF_LOG_DEBUG, "panel frame=1") == 1);

    V3MF_GfxInputResult r_inside = fire_wndproc(WM_LBUTTONDOWN, 0, (60 << 16) | 60);
    CHECK(r_inside.want_capture_mouse == 1 && r_inside.consumed == 1);
    V3MF_GfxInputResult r_outside = fire_wndproc(WM_LBUTTONDOWN, 0, (500 << 16) | 500);
    CHECK(r_outside.want_capture_mouse == 0 && r_outside.consumed == 0);
    V3MF_GfxInputResult r_key = fire_wndproc(WM_KEYDOWN, 'A', 0);
    CHECK(r_key.want_capture_keyboard == 1);

    // Resize: before releases RTV, after schedules rebuild on next Present.
    fire_resize(2560u, 1440u, 1);
    CHECK(has_log(V3MF_LOG_INFO, "overlay rtv released before resize"));
    fire_resize(2560u, 1440u, 0);
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev1, 5u));
    CHECK(count_log(V3MF_LOG_INFO, "overlay rtv built") == 2);

    // Peer plugin fault isolation: peer is rolled back & plugin_faulted emitted -> demo continues unaffected.
    gfx_disable_owner(kPeerOwner);
    active_owner = kPeerOwner;
    CHECK(kOverlay.clear_owner() == V3MF_OK);
    active_owner = kDemoOwner;
    CHECK(count_owner_slots(kPeerOwner) == 0 && count_owner_slots(kDemoOwner) == 2);
    V3MF_PluginFaultInfo fault{};
    fault.struct_size = sizeof(fault);
    fault.exception_code = 0xC0000005u;
    fault.plugin_id = "peer.overlay";
    fault.stage = "present";
    CHECK(v3mf_testkit_emit(V3MF_EVENT_PLUGIN_FAULTED, &fault) == V3MF_OK);
    CHECK(has_log(V3MF_LOG_INFO, "peer plugin fault isolated: peer.overlay"));
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev1, 6u));
    CHECK(count_log(V3MF_LOG_DEBUG, "panel frame=3") == 1);

    // Session reset on same live device: notifies session reset without retiring live slots.
    const uint32_t retired_before_reset = g_retired_slots;
    session_gen_val = 21u;
    V3SessionResetEventV1 reset_ev{sizeof(reset_ev), 'L', session_gen_val};
    CHECK(v3mf_testkit_emit(V3MF_EVENT_SESSION_RESET, &reset_ev) == V3MF_OK);
    CHECK(g_overlay_session_reset_calls == 1 && g_retired_slots == retired_before_reset);
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev1, 7u));
    CHECK(g_overlay_submit_calls == 3 && count_owner_slots(kDemoOwner) == 2);

    // Device lost -> permanently retires active slots (never returned to 8,192 quota),
    // skips dead-device Present, then rebuilds on dev2.
    fire_device_reset(1);
    CHECK(g_overlay_device_lost_calls == 1 && g_retired_slots == 2u && g_active_slots == 0u);
    const int frames_before_lost = count_log(V3MF_LOG_DEBUG, "panel frame=");
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev1, 8u));
    CHECK(count_log(V3MF_LOG_DEBUG, "panel frame=") == frames_before_lost);
    V3MF_GfxInputResult r_lost = fire_wndproc(WM_LBUTTONDOWN, 0, (60 << 16) | 60);
    CHECK(!r_lost.want_capture_mouse && !r_lost.consumed);

    fire_device_reset(0);
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev2, 9u));
    CHECK(g_retired_slots == 2u && count_owner_slots(kDemoOwner) == 2u);
    CHECK(count_log(V3MF_LOG_DEBUG, "panel frame=") == frames_before_lost + 1);

    // Post-present DXGI_ERROR_DEVICE_REMOVED triggers device-lost fallback and retires slots.
    fire_present(make_frame(V3MF_GFX_PHASE_POST, dev2, 10u, 0u, static_cast<int32_t>(0x887A0005u)));
    CHECK(g_retired_slots == 4u && g_active_slots == 0u);
    CHECK(has_log(V3MF_LOG_WARN, "post-present device lost"));
    fire_device_reset(0);

    // Quota exhaustion (V3MF_EQUOTA): simulate 8,190 retired + 2 active (peer) = 8,192 full.
    g_retired_slots = V3MF_MAP_ARROW_POOL_CAPACITY - 1u;
    active_owner = kPeerOwner;
    V3MF_ArrowHandle peer_guard = 0u;
    CHECK(kOverlay.acquire_arrow(&peer_desc, &peer_guard) == V3MF_OK);
    active_owner = kDemoOwner;
    opt_route_count = 4;
    CHECK(v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr) == V3MF_OK);
    fire_present(make_frame(V3MF_GFX_PHASE_PRE, dev2, 11u));
    CHECK(has_log(V3MF_LOG_WARN, "V3MF_EQUOTA"));
    // Peer slot must remain untouched.
    CHECK(count_owner_slots(kPeerOwner) == 1u);

    // Service withdrawal: withdrawing both services must prevent any call into dead tables on exit.
    g_gfx_withdrawn = true;
    g_overlay_withdrawn = true;
    CHECK(v3mf_testkit_withdraw(V3MF_GFX_SERVICE) == V3MF_OK);
    CHECK(v3mf_testkit_withdraw(V3MF_MAP_OVERLAY_SERVICE) == V3MF_OK);
    CHECK(has_log(V3MF_LOG_WARN, "v3mf.gfx.v1 withdrawn"));
    CHECK(has_log(V3MF_LOG_WARN, "v3mf.map_overlay.v1 withdrawn"));
    CHECK(v3mf_testkit_emit(V3MF_EVENT_PROCESS_EXIT, nullptr) == V3MF_OK);
    CHECK(g_gfx_calls_after_withdraw == 0 && g_overlay_calls_after_withdraw == 0);

    v3mf_testkit_close();
    return 0;
}

int test_incompatible_abi_degrades_gracefully() {
    reset_gfx_mock();
    reset_overlay_mock();
    clear_logs();
    early_phase = 0;
    opt_overlay_enabled = 1;
    active_owner = kDemoOwner;

    V3MF_Gfx bad_gfx = kGfx;
    bad_gfx.abi_version = 2u;
    V3MF_MapOverlay bad_overlay = kOverlay;
    bad_overlay.abi_version = 2u;

    V3MF_API api = open_mock_host(false, false);
    CHECK(v3mf_testkit_provide(V3MF_GFX_SERVICE, &bad_gfx) == V3MF_OK);
    CHECK(v3mf_testkit_provide(V3MF_MAP_OVERLAY_SERVICE, &bad_overlay) == V3MF_OK);
    CHECK(v3mf_plugin_load(&api) == V3MF_OK);
    CHECK(g_gfx_total_subs == 0 && g_overlay_submit_calls == 0);
    CHECK(has_log(V3MF_LOG_WARN, "v3mf.gfx.v1 unavailable or incompatible"));
    v3mf_testkit_close();
    return 0;
}
} // namespace

int main() {
    if (test_api_guards_and_zero_hook_when_disabled() != 0) return 1;
    if (test_lifecycle_device_lost_reset_quota_and_isolation() != 0) return 1;
    if (test_incompatible_abi_degrades_gracefully() != 0) return 1;
    std::puts("PASS gfx_overlay: zero-hook opt-out, hotkey, WndProc arbitration, resize, device-lost retire, session reset, V3MF_EQUOTA, withdrawal and peer isolation");
    return 0;
}
