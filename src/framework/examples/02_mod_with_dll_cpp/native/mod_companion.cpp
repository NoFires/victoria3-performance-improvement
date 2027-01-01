/*
 * V3ModFramework Example 02 (Modern C++20): Paradox Script Mod + Native Companion DLL
 *
 * SPDX-License-Identifier: MIT
 *
 * 演示功能：
 * 1. 使用 header-only C++20 封装 v3mf::Context 与稳定 C11 ABI 交互；
 * 2. 注册跨插件共享服务 "example.companion.v1"；
 * 3. 监听 V3MF_EVENT_PLUGINS_LOADED 事件并在回调中通过 get_service 自检服务注册表；
 * 4. 探测所在 Mod 目录（ctx.plugin_dir() 上一级）中的 Paradox 脚本资源
 *    common/scripted_effects/v3mf_demo_effects.txt，演示脚本 Mod 与原生 DLL 一体化联动。
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <string>
#include <string_view>

#include "v3mf.hpp"

namespace {

constexpr const char *kPluginId = "example.mod_companion";
constexpr const char *kServiceName = "example.companion.v1";

struct CompanionServiceV1 {
    uint32_t version;
    uint32_t (*get_status_code)();
    int (*is_script_linked)();
};

struct CompanionState {
    v3mf::Context ctx{};
    bool          script_linked = false;
    bool          service_self_check_ok = false;
    std::string   mod_root_utf8{};
    std::string   effect_file_utf8{};
};

CompanionState g_state{};

uint32_t svc_get_status_code() {
    return g_state.script_linked ? 200u : 206u;
}

int svc_is_script_linked() {
    return g_state.script_linked ? 1 : 0;
}

constexpr CompanionServiceV1 kCompanionService = {
    1u,
    &svc_get_status_code,
    &svc_is_script_linked
};

bool utf8_file_exists(std::string_view utf8_path) {
    if (utf8_path.empty()) {
        return false;
    }
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8_path.data(), static_cast<int>(utf8_path.size()), nullptr, 0);
    if (wlen <= 0) {
        return false;
    }
    std::wstring wpath(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8_path.data(), static_cast<int>(utf8_path.size()), wpath.data(), wlen);
    DWORD attr = GetFileAttributesW(wpath.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

std::string parent_directory(std::string_view dir) {
    std::string out(dir);
    while (!out.empty() && (out.back() == '\\' || out.back() == '/')) {
        out.pop_back();
    }
    size_t pos = out.find_last_of("\\/");
    if (pos == std::string::npos) {
        return {};
    }
    return out.substr(0, pos + 1);
}

void on_plugins_loaded(const char *event_name, void *data, void *user) {
    (void)event_name;
    (void)data;
    auto *st = static_cast<CompanionState *>(user);
    if (!st || !st->ctx.valid()) {
        return;
    }

    const auto *svc = st->ctx.get_service<CompanionServiceV1>(kServiceName);
    if (svc && svc->version == 1u && svc->get_status_code && svc->is_script_linked) {
        st->service_self_check_ok = true;
        st->ctx.info("service self-check OK: name=%s status=%u script_linked=%d",
                     kServiceName, svc->get_status_code(), svc->is_script_linked());
    } else {
        st->service_self_check_ok = false;
        st->ctx.warn("service self-check FAILED: '%s' not found or invalid", kServiceName);
    }
}

void cmd_companion_status(const char *args, void *user) {
    (void)args;
    auto *st = static_cast<CompanionState *>(user);
    if (!st || !st->ctx.valid()) {
        return;
    }
    st->ctx.print("[%s] mod_root=%s script_linked=%d self_check=%d",
                  kPluginId,
                  st->mod_root_utf8.empty() ? "(none)" : st->mod_root_utf8.c_str(),
                  st->script_linked ? 1 : 0,
                  st->service_self_check_ok ? 1 : 0);
}

} // namespace

V3MF_PLUGIN_MANIFEST_EX(
    kPluginId,
    "1.0.0",
    "V3MF",
    "Companion C++20 DLL demonstrating Paradox script mod linkage and shared service bus",
    "release/1.15*",
    nullptr,
    "script",
    V3MF_FLAG_MULTIPLAYER_SAFE,
    1u
);

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!api || api->api_version < v3mf_plugin_manifest.min_api_version) {
        return V3MF_EFAIL;
    }

    g_state = CompanionState{};
    g_state.ctx = v3mf::Context(api, kPluginId);

    std::string_view pdir = g_state.ctx.plugin_dir();
    g_state.mod_root_utf8 = parent_directory(pdir);
    if (!g_state.mod_root_utf8.empty()) {
        g_state.effect_file_utf8 = g_state.mod_root_utf8 + "common\\scripted_effects\\v3mf_demo_effects.txt";
        g_state.script_linked = utf8_file_exists(g_state.effect_file_utf8);
    }

    if (g_state.script_linked) {
        g_state.ctx.info("linked Paradox script effect: %s", g_state.effect_file_utf8.c_str());
    } else {
        g_state.ctx.warn("companion script effect not found at '%s' (expected when running outside mod folder)",
                         g_state.effect_file_utf8.c_str());
    }

    int src = g_state.ctx.register_service(kServiceName, &kCompanionService);
    if (src != V3MF_OK) {
        g_state.ctx.warn("register_service('%s') returned %d", kServiceName, src);
    }

    int erc = g_state.ctx.on_event(V3MF_EVENT_PLUGINS_LOADED, &on_plugins_loaded, &g_state);
    if (erc != V3MF_OK) {
        g_state.ctx.warn("on_event('%s') returned %d", V3MF_EVENT_PLUGINS_LOADED, erc);
    }

    int crc = g_state.ctx.register_command(
        "companion_status",
        "Print companion DLL mod linkage and service self-check status",
        &cmd_companion_status,
        &g_state
    );
    if (crc != V3MF_OK) {
        g_state.ctx.warn("register_command('companion_status') returned %d", crc);
    }

    return V3MF_OK;
}
