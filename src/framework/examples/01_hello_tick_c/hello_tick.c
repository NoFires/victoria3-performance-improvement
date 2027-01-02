/*
 * V3ModFramework Example 01 (Pure C11): Hello Tick & Real Engine Anchor Observer
 *
 * SPDX-License-Identifier: MIT
 *
 * 演示功能：
 * 1. 使用 V3MF_PLUGIN_MANIFEST_EX 导出零加载预检清单；
 * 2. 通过 V3mfAnchor 解析真实 Victoria 3 1.15.3 引擎字符串锚点
 *    （.rdata -> RIP-relative XREF -> .pdata 函数起始地址）；
 * 3. 安全读取插件目录下可选的 hello_tick.ini（v3mf_ini_get_bool）；
 * 4. 使用原子计数器注册 on_frame 主线程每帧回调；
 * 5. 注册控制台命令 hello_status 输出版本、帧数与锚点 RVA。
 *
 * 安全说明：本示例默认仅做只读观察与日志打印，不修改原版铁人模式或任何游戏逻辑。
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "v3mf.h"
#include "v3mf_anchor.h"
#include "v3mf_ini.h"
#include "v3mf_safe.h"

#define HELLO_PLUGIN_ID "example.hello_tick"

V3MF_PLUGIN_MANIFEST_EX(
    HELLO_PLUGIN_ID,
    "1.0.0",
    "V3MF",
    "Counts frames and resolves real Victoria 3 1.15.3 engine anchors",
    "release/1.15*",
    NULL,
    "hook",
    V3MF_FLAG_MULTIPLAYER_SAFE,
    1u
);

typedef struct HelloTickState {
    const V3MF_API   *api;
    volatile LONG64   frame_count;
    uintptr_t         ironman_fn_rva;
    int               anchor_resolved;
    int               verbose;
    char              ini_path[1024];
} HelloTickState;

static HelloTickState g_state = {0};

static void hello_load_config(const V3MF_API *api) {
    g_state.verbose = 1;
    g_state.ini_path[0] = '\0';
    if (!V3MF_HAS(api, plugin_dir_utf8)) {
        return;
    }

    const char *pdir = api->plugin_dir_utf8();
    if (!pdir || pdir[0] == '\0') {
        return;
    }

    V3mfStr path;
    v3mf_str_init(&path, g_state.ini_path, sizeof(g_state.ini_path));
    v3mf_str_append(&path, pdir);
    size_t len = strlen(g_state.ini_path);
    if (len > 0 && g_state.ini_path[len - 1] != '\\' && g_state.ini_path[len - 1] != '/') {
        v3mf_str_append(&path, "\\");
    }
    v3mf_str_append(&path, "hello_tick.ini");
    if (path.truncated) {
        return;
    }

    wchar_t wpath[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, g_state.ini_path, -1, wpath, 1024) <= 0) {
        return;
    }

    HANDLE hf = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) {
        /* 可选配置文件不存在时保持默认值 */
        return;
    }

    LARGE_INTEGER fsz;
    if (GetFileSizeEx(hf, &fsz) && fsz.QuadPart > 0 && fsz.QuadPart <= 65536) {
        size_t n = (size_t)fsz.QuadPart;
        char *buf = (char *)malloc(n + 1);
        if (buf) {
            DWORD got = 0;
            if (ReadFile(hf, buf, (DWORD)n, &got, NULL)) {
                buf[got] = '\0';
                g_state.verbose = v3mf_ini_get_bool(buf, (size_t)got, "general", "verbose", 1);
            }
            free(buf);
        }
    }
    CloseHandle(hf);
}

static void hello_on_frame(void *user) {
    HelloTickState *st = (HelloTickState *)user;
    if (!st) {
        return;
    }
    LONG64 n = InterlockedIncrement64(&st->frame_count);
    if (st->verbose && n == 1 && st->api && V3MF_HAS(st->api, log)) {
        st->api->log(V3MF_LOG_INFO, HELLO_PLUGIN_ID, "first frame observed on main thread (anchor_rva=0x%llx)",
                     (unsigned long long)st->ironman_fn_rva);
    }
}

static void hello_cmd_status(const char *args, void *user) {
    (void)args;
    HelloTickState *st = (HelloTickState *)user;
    if (!st || !st->api || !V3MF_HAS(st->api, print)) {
        return;
    }

    const char *ver = V3MF_HAS(st->api, game_version) ? st->api->game_version() : "unknown";
    const char *bid = V3MF_HAS(st->api, game_build_id) ? st->api->game_build_id() : "unknown";
    LONG64 frames = InterlockedCompareExchange64(&st->frame_count, 0, 0);

    st->api->print("[%s] version=%s build=%s frames=%lld verbose=%d anchor_ok=%d ironman_fn_rva=0x%llx",
                   HELLO_PLUGIN_ID,
                   ver ? ver : "unknown",
                   bid ? bid : "unknown",
                   (long long)frames,
                   st->verbose,
                   st->anchor_resolved,
                   (unsigned long long)st->ironman_fn_rva);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!api || api->api_version < v3mf_plugin_manifest.min_api_version) {
        return V3MF_EFAIL;
    }

    memset(&g_state, 0, sizeof(g_state));
    g_state.api = api;
    hello_load_config(api);

    int mode = V3MF_HAS(api, load_mode) ? api->load_mode() : 0;
    const char *ver = V3MF_HAS(api, game_version) ? api->game_version() : "unknown";
    if (V3MF_HAS(api, log)) {
        api->log(V3MF_LOG_INFO, HELLO_PLUGIN_ID, "loading (mode=%d, game_version=%s, verbose=%d)",
                 mode, ver ? ver : "unknown", g_state.verbose);
    }

    /* 通过完整字符串 -> RIP XREF -> .pdata 函数起点链路解析真实 1.15.3 锚点 */
    V3mfAnchor anchors[1] = {
        {
            "ironman_console_guard",
            "No Console commands in ironman!",
            NULL,
            0,
            0,
            NULL,
            NULL,
            NULL,
            {0}
        }
    };

    int failed = v3mf_anchor_resolve_all(api, HELLO_PLUGIN_ID, anchors, 1);
    if (failed == 0 && anchors[0].resolved && V3MF_HAS(api, image_base)) {
        g_state.ironman_fn_rva = (uintptr_t)anchors[0].resolved - api->image_base();
        g_state.anchor_resolved = 1;
    } else {
        g_state.ironman_fn_rva = 0;
        g_state.anchor_resolved = 0;
        /* 在离线 testkit 模式下要求真实 1.15.3 锚点解析必须成功；其他测试宿主可容忍无匹配字符串 */
        if (mode == V3MF_MODE_OFFLINE_TESTKIT) {
            return V3MF_ENOTFOUND;
        }
    }

    if (V3MF_HAS(api, on_frame)) {
        int frc = api->on_frame(hello_on_frame, &g_state);
        if (frc != V3MF_OK && V3MF_HAS(api, log)) {
            api->log(V3MF_LOG_WARN, HELLO_PLUGIN_ID, "on_frame registration returned %d", frc);
        }
    }

    if (V3MF_HAS(api, register_command)) {
        int crc = api->register_command(
            "hello_status",
            "Print Victoria 3 version, frame counter, and resolved anchor RVA",
            hello_cmd_status,
            &g_state
        );
        if (crc != V3MF_OK && V3MF_HAS(api, log)) {
            api->log(V3MF_LOG_WARN, HELLO_PLUGIN_ID, "register_command failed: %d", crc);
        }
    }

    if (mode == V3MF_MODE_OFFLINE_TESTKIT && V3MF_HAS(api, log)) {
        api->log(V3MF_LOG_INFO, HELLO_PLUGIN_ID, "offline testkit validation passed (rva=0x%llx)",
                 (unsigned long long)g_state.ironman_fn_rva);
    }

    return V3MF_OK;
}
