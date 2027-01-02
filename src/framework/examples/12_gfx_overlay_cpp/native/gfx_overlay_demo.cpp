/* SPDX-License-Identifier: MIT
 * Synthetic graphics debug overlay & map arrow routes built exclusively on
 * public V3MF v2 services (v3mf.gfx.v1 + v3mf.map_overlay.v1).
 *
 * Zero static graphics imports (no d3d11/dxgi/d3dcompiler/dwmapi linkage),
 * compatible with -fno-exceptions -fno-rtti and MSVC /W4 /WX.
 */
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "v3mf_sdk.h"
#include "v3mf_services.h"
#include "v3mf_gfx.h"
#include "v3mf_map_overlay.h"

#define DEMO_ID     "example.gfx_overlay"
#define DEMO_LABELS DEMO_ID ".labels"
#define DEMO_VIEW   1u

V3MF_PLUGIN_MANIFEST_EX(DEMO_ID, "1.0.0", "V3MF",
                        "Synthetic graphics debug overlay and map route arrows",
                        "release/1.15.3", nullptr, "content gui config gfx",
                        V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT, 2u);

namespace {
constexpr uint32_t kMaxRoutes = 4u;
constexpr uint32_t kDxgiPresentTest = 0x1u;
constexpr int32_t  kDxgiErrorDeviceRemoved = static_cast<int32_t>(0x887A0005u);
constexpr int32_t  kDxgiErrorDeviceReset   = static_cast<int32_t>(0x887A0007u);
constexpr uint32_t kToggleVk = VK_F8;
constexpr int32_t  kPanelMinX = 24;
constexpr int32_t  kPanelMinY = 24;
constexpr int32_t  kPanelMaxX = 344;
constexpr int32_t  kPanelMaxY = 204;

const V3MF_API *host;
bool labels_queued;
bool overlay_enabled;
bool gfx_subscribed;
bool panel_visible;
bool device_lost;
bool rtv_ready;
bool routes_dirty;
bool route_style_updated;
bool quota_degraded;
bool self_faulted;
uint32_t route_count;
uint32_t surface_width;
uint32_t surface_height;
uint64_t current_session_gen;
uint64_t rendered_panel_frames;
void *last_device;
V3MF_ArrowHandle route_handles[kMaxRoutes];

// Four deterministic synthetic polylines (3 vertices each).
const V3MF_MapPoint kSyntheticPaths[kMaxRoutes][3] = {
    {{120.0f, 0.0f, 210.0f}, {150.0f, 2.0f, 225.0f}, {182.0f, 0.0f, 240.0f}},
    {{182.0f, 0.0f, 240.0f}, {205.0f, 2.0f, 215.0f}, {236.0f, 0.0f, 198.0f}},
    {{236.0f, 0.0f, 198.0f}, {198.0f, 2.0f, 175.0f}, {160.0f, 0.0f, 165.0f}},
    {{160.0f, 0.0f, 165.0f}, {138.0f, 2.0f, 188.0f}, {120.0f, 0.0f, 210.0f}},
};

const uint32_t kRouteColors[kMaxRoutes] = {
    0xFFE5A93Cu, 0xFF4CA8E0u, 0xFF66C27Au, 0xFFE06D53u
};

void reset_state() {
    labels_queued = false;
    overlay_enabled = true;
    gfx_subscribed = false;
    panel_visible = false;
    device_lost = false;
    rtv_ready = false;
    routes_dirty = false;
    route_style_updated = false;
    quota_degraded = false;
    self_faulted = false;
    route_count = 2u;
    surface_width = 0u;
    surface_height = 0u;
    current_session_gen = 0u;
    rendered_panel_frames = 0u;
    last_device = nullptr;
    std::memset(route_handles, 0, sizeof(route_handles));
}

void mark_gui_dirty_if_available() {
    if (const V3PerfGuiV1 *gui = v3perf_gui_get(host)) {
        gui->mark_gui_dirty();
    }
}

uint64_t query_session_gen() {
    if (const V3PerfSessionV1 *session = v3perf_session_get(host)) {
        return session->session_gen();
    }
    return current_session_gen;
}

void clear_local_handles() {
    std::memset(route_handles, 0, sizeof(route_handles));
    route_style_updated = false;
}

void release_map_routes() {
    if (const V3MF_MapOverlay *overlay = v3mf_map_overlay_get(host)) {
        int rc = overlay->clear_owner();
        if (rc != V3MF_OK) {
            host->log(V3MF_LOG_WARN, DEMO_ID, "clear_owner rc=%d", rc);
        }
    }
    clear_local_handles();
    routes_dirty = false;
    quota_degraded = false;
}

void sync_map_routes() {
    if (self_faulted || device_lost || !overlay_enabled) return;
    const V3MF_MapOverlay *overlay = v3mf_map_overlay_get(host);
    if (!overlay) {
        routes_dirty = false;
        return;
    }

    const uint32_t count = (route_count >= 1u && route_count <= kMaxRoutes) ? route_count : 2u;
    const uint64_t gen = query_session_gen();

    V3MF_ArrowDesc descs[kMaxRoutes]{};
    for (uint32_t i = 0; i < count; ++i) {
        descs[i].struct_size = sizeof(V3MF_ArrowDesc);
        descs[i].flags = V3MF_ARROW_FLAG_VISIBLE | V3MF_ARROW_FLAG_ANIMATED;
        descs[i].style_name = "v3mf_demo_route";
        descs[i].rgba = kRouteColors[i];
        descs[i].width = 2.5f + 0.25f * static_cast<float>(i);
        descs[i].move_length = 12.0f;
        descs[i].animation_length = 4.0f;
        descs[i].clip_length = 1.5f;
        descs[i].point_count = 3u;
        descs[i].points = kSyntheticPaths[i];
        descs[i].session_gen = gen;
    }

    V3MF_ArrowViewBatch batch{};
    batch.struct_size = sizeof(V3MF_ArrowViewBatch);
    batch.view_id = DEMO_VIEW;
    batch.count = count;
    batch.max_cold_builds = V3MF_MAP_DEFAULT_COLD_BUILDS_PER_FRAME;
    batch.frame_budget_us = V3MF_MAP_DEFAULT_FRAME_BUDGET_US;
    batch.reserved = 0u;
    batch.descs = descs;
    batch.session_gen = gen;

    V3MF_ArrowHandle out_handles[kMaxRoutes]{};
    const int rc = overlay->submit_view_batch(&batch, out_handles);
    if (rc == V3MF_EQUOTA) {
        quota_degraded = true;
        routes_dirty = false;
        host->log(V3MF_LOG_WARN, DEMO_ID,
                  "map overlay quota exhausted (V3MF_EQUOTA); degrading without overwriting slots");
        return;
    }
    if (rc != V3MF_OK) {
        routes_dirty = false;
        host->log(V3MF_LOG_WARN, DEMO_ID, "submit_view_batch rc=%d", rc);
        return;
    }

    quota_degraded = false;
    bool has_deferred = false;
    std::memset(route_handles, 0, sizeof(route_handles));
    for (uint32_t i = 0; i < count; ++i) {
        route_handles[i] = out_handles[i];
        if (out_handles[i] == 0u) has_deferred = true;
    }
    routes_dirty = has_deferred;

    // Demonstrate incremental update on the primary handle once materialized.
    if (!route_style_updated && route_handles[0] != 0u) {
        V3MF_ArrowDesc updated = descs[0];
        updated.flags |= V3MF_ARROW_FLAG_CLIPPED;
        updated.width = 3.25f;
        const int urc = overlay->update_arrow(route_handles[0], &updated);
        if (urc == V3MF_OK) {
            route_style_updated = true;
        } else {
            host->log(V3MF_LOG_WARN, DEMO_ID, "update_arrow rc=%d", urc);
        }
    }
}

void on_present(const V3MF_GfxFrame *frame, void *) {
    if (self_faulted || !overlay_enabled || !frame || frame->struct_size < sizeof(V3MF_GfxFrame)) return;
    if ((frame->present_flags & kDxgiPresentTest) != 0u) return;

    if (frame->phase == V3MF_GFX_PHASE_POST) {
        if (frame->last_hresult == kDxgiErrorDeviceRemoved ||
            frame->last_hresult == kDxgiErrorDeviceReset) {
            if (!device_lost) {
                device_lost = true;
                rtv_ready = false;
                clear_local_handles();
                host->log(V3MF_LOG_WARN, DEMO_ID,
                          "post-present device lost hr=0x%08x; awaiting rebuild",
                          static_cast<unsigned>(frame->last_hresult));
                if (const V3MF_MapOverlay *overlay = v3mf_map_overlay_get(host)) {
                    overlay->notify_device_lost();
                }
            }
        }
        return;
    }

    if (frame->phase != V3MF_GFX_PHASE_PRE) return;
    if (device_lost || !frame->device || !frame->device_context) return;

    if (last_device != nullptr && last_device != frame->device) {
        rtv_ready = false;
        clear_local_handles();
        routes_dirty = true;
        host->log(V3MF_LOG_INFO, DEMO_ID, "device pointer changed; rebuilding overlay target");
    }
    last_device = frame->device;

    if (!rtv_ready) {
        surface_width = frame->width;
        surface_height = frame->height;
        rtv_ready = true;
        host->log(V3MF_LOG_INFO, DEMO_ID, "overlay rtv built %ux%u", surface_width, surface_height);
    }

    if (panel_visible) {
        ++rendered_panel_frames;
        host->log(V3MF_LOG_DEBUG, DEMO_ID, "panel frame=%llu",
                  static_cast<unsigned long long>(rendered_panel_frames));
    }

    if (routes_dirty) {
        sync_map_routes();
    }
}

void on_resize(uint32_t width, uint32_t height, int is_before, void *) {
    if (self_faulted) return;
    if (is_before) {
        if (rtv_ready) {
            rtv_ready = false;
            host->log(V3MF_LOG_INFO, DEMO_ID, "overlay rtv released before resize");
        }
    } else {
        surface_width = width;
        surface_height = height;
    }
}

void on_device_reset(int is_lost, void *) {
    if (self_faulted) return;
    if (is_lost) {
        device_lost = true;
        rtv_ready = false;
        clear_local_handles();
        host->log(V3MF_LOG_WARN, DEMO_ID, "device lost; releasing overlay target and retiring live slots");
        if (const V3MF_MapOverlay *overlay = v3mf_map_overlay_get(host)) {
            overlay->notify_device_lost();
        }
    } else {
        device_lost = false;
        rtv_ready = false;
        routes_dirty = overlay_enabled;
        host->log(V3MF_LOG_INFO, DEMO_ID, "device rebuilt; scheduling overlay and route rebuild");
    }
}

void on_wndproc(void *, uint32_t msg, uintptr_t, intptr_t lparam, V3MF_GfxInputResult *result, void *) {
    if (self_faulted || !result || !panel_visible || device_lost) return;

    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MOUSEMOVE) {
        const int32_t x = static_cast<int32_t>(static_cast<int16_t>(lparam & 0xFFFF));
        const int32_t y = static_cast<int32_t>(static_cast<int16_t>((lparam >> 16) & 0xFFFF));
        if (x >= kPanelMinX && x <= kPanelMaxX && y >= kPanelMinY && y <= kPanelMaxY) {
            result->want_capture_mouse = 1;
            if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
                result->consumed = 1;
            }
        }
    } else if (msg == WM_KEYDOWN || msg == WM_CHAR) {
        result->want_capture_keyboard = 1;
    }
}

int on_hotkey(uint32_t vk, uint32_t modifiers, int is_down, void *) {
    if (self_faulted || !overlay_enabled) return 0;
    if (vk == kToggleVk && modifiers == V3MF_GFX_MOD_NONE && is_down) {
        panel_visible = !panel_visible;
        host->log(V3MF_LOG_INFO, DEMO_ID, "panel toggled visible=%d", int(panel_visible));
        mark_gui_dirty_if_available();
        return 1;
    }
    return 0;
}

void unsubscribe_gfx_callbacks() {
    if (!gfx_subscribed) return;
    if (const V3MF_Gfx *gfx = v3mf_gfx_get(host)) {
        gfx->unregister_hotkey(kToggleVk, V3MF_GFX_MOD_NONE, on_hotkey, nullptr);
        gfx->unsubscribe_wndproc(on_wndproc, nullptr);
        gfx->unsubscribe_device_reset(on_device_reset, nullptr);
        gfx->unsubscribe_resize(on_resize, nullptr);
        gfx->unsubscribe_present(on_present, nullptr);
    }
    gfx_subscribed = false;
    panel_visible = false;
    rtv_ready = false;
}

void subscribe_gfx_callbacks() {
    if (gfx_subscribed || !overlay_enabled || self_faulted) return;
    const V3MF_Gfx *gfx = v3mf_gfx_get(host);
    if (!gfx) {
        host->log(V3MF_LOG_WARN, DEMO_ID, "v3mf.gfx.v1 unavailable or incompatible; overlay inactive");
        return;
    }

    if (gfx->subscribe_present(on_present, nullptr, 10, V3MF_GFX_PHASE_PRE) != V3MF_OK ||
        gfx->subscribe_present(on_present, nullptr, 10, V3MF_GFX_PHASE_POST) != V3MF_OK ||
        gfx->subscribe_resize(on_resize, nullptr) != V3MF_OK ||
        gfx->subscribe_device_reset(on_device_reset, nullptr) != V3MF_OK ||
        gfx->subscribe_wndproc(on_wndproc, nullptr, 10) != V3MF_OK ||
        gfx->register_hotkey(kToggleVk, V3MF_GFX_MOD_NONE, on_hotkey, nullptr) != V3MF_OK) {
        gfx->unregister_hotkey(kToggleVk, V3MF_GFX_MOD_NONE, on_hotkey, nullptr);
        gfx->unsubscribe_wndproc(on_wndproc, nullptr);
        gfx->unsubscribe_device_reset(on_device_reset, nullptr);
        gfx->unsubscribe_resize(on_resize, nullptr);
        gfx->unsubscribe_present(on_present, nullptr);
        host->log(V3MF_LOG_WARN, DEMO_ID, "v3mf.gfx.v1 subscription failed; rolled back");
        return;
    }

    gfx_subscribed = true;
    routes_dirty = true;
    host->log(V3MF_LOG_INFO, DEMO_ID, "subscribed to v3mf.gfx.v1 (hotkey=F8)");
}

void read_config_values() {
    const V3MF_Config *config = v3mf_config_get(host);
    if (!config) return;
    int32_t enabled_val = overlay_enabled ? 1 : 0;
    if (config->get("overlay_enabled", &enabled_val) == V3MF_OK) {
        overlay_enabled = enabled_val != 0;
    }
    int32_t routes_val = static_cast<int32_t>(route_count);
    if (config->get("route_count", &routes_val) == V3MF_OK &&
        routes_val >= 1 && routes_val <= static_cast<int32_t>(kMaxRoutes)) {
        route_count = static_cast<uint32_t>(routes_val);
    }
}

void on_config_changed(const char *, void *, void *) {
    if (self_faulted) return;
    const bool was_enabled = overlay_enabled;
    const uint32_t prev_routes = route_count;
    read_config_values();

    if (!overlay_enabled) {
        if (was_enabled) {
            unsubscribe_gfx_callbacks();
            release_map_routes();
            host->log(V3MF_LOG_INFO, DEMO_ID, "overlay disabled; unsubscribed and cleared routes");
        }
        return;
    }

    if (!was_enabled) {
        subscribe_gfx_callbacks();
    }
    if (prev_routes != route_count || !was_enabled) {
        route_style_updated = false;
        routes_dirty = true;
    }
}

void on_session_reset(const char *, void *data, void *) {
    if (self_faulted) return;
    uint64_t next_gen = current_session_gen + 1u;
    if (data) {
        const auto *ev = static_cast<const V3SessionResetEventV1 *>(data);
        if (ev->struct_size >= sizeof(V3SessionResetEventV1)) {
            next_gen = ev->session_gen;
        }
    }
    current_session_gen = next_gen;
    route_style_updated = false;
    if (overlay_enabled) {
        if (const V3MF_MapOverlay *overlay = v3mf_map_overlay_get(host)) {
            overlay->notify_session_reset(next_gen);
        }
        routes_dirty = true;
    }
    host->log(V3MF_LOG_INFO, DEMO_ID, "session reset gen=%llu",
              static_cast<unsigned long long>(next_gen));
}

void on_service_removed(const char *, void *data, void *) {
    if (!data) return;
    const auto *removed = static_cast<const V3MF_ServiceRemoved *>(data);
    if (removed->struct_size < sizeof(V3MF_ServiceRemoved) || !removed->name[0]) return;

    if (!_stricmp(removed->name, V3MF_GFX_SERVICE)) {
        // Service table is already withdrawn; drop state without calling into it.
        gfx_subscribed = false;
        panel_visible = false;
        rtv_ready = false;
        host->log(V3MF_LOG_WARN, DEMO_ID, "v3mf.gfx.v1 withdrawn; overlay suspended");
    } else if (!_stricmp(removed->name, V3MF_MAP_OVERLAY_SERVICE)) {
        clear_local_handles();
        routes_dirty = false;
        quota_degraded = false;
        host->log(V3MF_LOG_WARN, DEMO_ID, "v3mf.map_overlay.v1 withdrawn; route handles cleared");
    }
}

void on_plugin_faulted(const char *, void *data, void *) {
    if (!data) return;
    const auto *info = static_cast<const V3MF_PluginFaultInfo *>(data);
    if (info->struct_size < sizeof(V3MF_PluginFaultInfo) || !info->plugin_id) return;
    if (!_stricmp(info->plugin_id, DEMO_ID)) {
        self_faulted = true;
        gfx_subscribed = false;
        panel_visible = false;
        rtv_ready = false;
        clear_local_handles();
    } else {
        host->log(V3MF_LOG_INFO, DEMO_ID, "peer plugin fault isolated: %s", info->plugin_id);
    }
}

void on_content_ready(const char *, void *, void *) {
    const V3MF_Content *content = v3mf_content_get(host);
    const bool mounted = labels_queued && content && content->mounted(DEMO_LABELS) == 1;
    host->log(mounted ? V3MF_LOG_INFO : V3MF_LOG_WARN, DEMO_ID,
              "labels mounted=%d", int(mounted));
    if (mounted) {
        if (const V3PerfGameV1 *game = v3perf_game_get(host)) {
            game->invalidate_vfs_neg_cache();
        }
    }
}

void on_process_exit(const char *, void *, void *) {
    unsubscribe_gfx_callbacks();
    release_map_routes();
}

void main_ready(const char *, void *, void *) {
    if (const V3MF_Config *config = v3mf_config_get(host); config && labels_queued) {
        V3MF_Option opt_enable{};
        opt_enable.struct_size = sizeof(opt_enable);
        opt_enable.kind = V3MF_CONFIG_BOOL;
        opt_enable.key = "overlay_enabled";
        opt_enable.label = "V3MF_GFX_OVERLAY_ENABLED";
        opt_enable.initial = 1;
        int rc1 = config->define(&opt_enable);
        if (rc1 != V3MF_OK) {
            host->log(V3MF_LOG_WARN, DEMO_ID, "define overlay_enabled rc=%d", rc1);
        }

        V3MF_Option opt_routes{};
        opt_routes.struct_size = sizeof(opt_routes);
        opt_routes.kind = V3MF_CONFIG_NUMBER;
        opt_routes.key = "route_count";
        opt_routes.label = "V3MF_GFX_OVERLAY_ROUTES";
        opt_routes.initial = 2;
        opt_routes.minimum = 1;
        opt_routes.maximum = static_cast<int32_t>(kMaxRoutes);
        opt_routes.step = 1;
        int rc2 = config->define(&opt_routes);
        if (rc2 != V3MF_OK) {
            host->log(V3MF_LOG_WARN, DEMO_ID, "define route_count rc=%d", rc2);
        }
    }

    read_config_values();
    if (!overlay_enabled) {
        host->log(V3MF_LOG_INFO, DEMO_ID,
                  "overlay_enabled=0 at startup; zero v3mf.gfx.v1 / v3mf.map_overlay.v1 subscriptions");
        return;
    }

    subscribe_gfx_callbacks();
}
} // namespace

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2u ||
        !V3MF_HAS(api, log) || !V3MF_HAS(api, get_service) || !V3MF_HAS(api, on_event) ||
        !V3MF_HAS(api, run_on_main)) {
        return V3MF_EARG;
    }

    host = api;
    reset_state();

    if (host->on_event(V3MF_EVENT_SESSION_RESET, on_session_reset, nullptr) != V3MF_OK ||
        host->on_event(V3MF_EVENT_SERVICE_REMOVED, on_service_removed, nullptr) != V3MF_OK ||
        host->on_event(V3MF_EVENT_CONFIG_CHANGED, on_config_changed, nullptr) != V3MF_OK ||
        host->on_event(V3MF_EVENT_PLUGIN_FAULTED, on_plugin_faulted, nullptr) != V3MF_OK ||
        host->on_event(V3MF_EVENT_CONTENT_READY, on_content_ready, nullptr) != V3MF_OK ||
        host->on_event(V3MF_EVENT_PROCESS_EXIT, on_process_exit, nullptr) != V3MF_OK) {
        return V3MF_EFAIL;
    }

    if (const V3MF_Content *content = v3mf_content_get(host)) {
        int rc = content->request_pack(DEMO_LABELS);
        labels_queued = (rc == V3MF_OK);
        if (rc != V3MF_OK) {
            host->log(V3MF_LOG_WARN, DEMO_ID, "label request rc=%d", rc);
        }
    }

    if (host->is_early_init_phase()) {
        return host->on_event(V3MF_EVENT_MAIN_READY, main_ready, nullptr);
    }
    main_ready(nullptr, nullptr, nullptr);
    return V3MF_OK;
}
