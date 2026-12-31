/*
 * V3ModFramework Test 4: Offline Real Victoria 3 1.15.3 Executable Verification
 *
 * SPDX-License-Identifier: MIT
 *
 * 使用 sdk/v3mf_testkit.h 只读映射本机真实 victoria3.exe（不执行任何游戏代码），
 * 强断言 version / build_id / 真实 .rdata 字符串 / RIP XREF / .pdata 函数起始 / V3mfAnchor，
 * 并加载编译好的 examples/01_hello_tick_c/hello_tick.dll 实测 v3mf_plugin_load(tk_api)。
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
#include "v3mf_testkit.h"

static int g_checks = 0;
static int g_failures = 0;

#define EXPECT(cond, msg)                                                              \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg));          \
        }                                                                              \
    } while (0)

static int file_exists_utf8(const char *path) {
    if (!path || path[0] == '\0') {
        return 0;
    }
    wchar_t wpath[2048];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 2048) <= 0) {
        return 0;
    }
    DWORD attr = GetFileAttributesW(wpath);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static const char *find_hello_tick_dll(void) {
    const char *env = getenv("V3MF_HELLO_TICK_DLL");
    if (env && file_exists_utf8(env)) {
        return env;
    }
    static const char *candidates[] = {
        "hello_tick.dll",
        ".local\\slice3\\hello_tick.dll",
        "..\\.local\\slice3\\hello_tick.dll",
        "examples\\01_hello_tick_c\\hello_tick.dll",
        "..\\examples\\01_hello_tick_c\\hello_tick.dll",
        "dist\\examples\\hello_tick.dll",
        "..\\dist\\examples\\hello_tick.dll",
        NULL
    };
    for (int i = 0; candidates[i]; ++i) {
        if (file_exists_utf8(candidates[i])) {
            return candidates[i];
        }
    }
    return NULL;
}

int main(void) {
    const char *exe_path = getenv("V3MF_VIC3_EXE");
    if (!exe_path || exe_path[0] == '\0') {
        exe_path = "D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries\\victoria3.exe";
    }

    if (!file_exists_utf8(exe_path)) {
        printf("SKIP: victoria3.exe not found at %s\n", exe_path);
        return 0;
    }

    printf("[test_vic3_1153_offline] mapping read-only: %s\n", exe_path);
    const V3MF_API *api = v3mf_testkit_open_exe(exe_path, 0);
    EXPECT(api != NULL, "v3mf_testkit_open_exe succeeded");
    if (!api) {
        return 1;
    }

    EXPECT(api->load_mode() == V3MF_MODE_OFFLINE_TESTKIT, "load_mode == OFFLINE_TESTKIT");
    EXPECT(strcmp(api->game_version(), "release/1.15.3") == 0, "game_version == release/1.15.3");
    EXPECT(strcmp(api->game_build_id(), "6b0d428d-612f000") == 0, "game_build_id == 6b0d428d-612f000");
    EXPECT(api->build_matches("release/1.15*") == 1, "build_matches release/1.15*");
    EXPECT(api->build_matches("release/1.14*") == 0, "build_matches rejects release/1.14*");

    /* 校验已实证存在于 1.15.3 .rdata 中的 4 个精确字符串 */
    static const char *known_strings[4] = {
        "No Console commands in ironman!",
        "Processing Tick: ",
        "content_load.json",
        "debug_log"
    };
    void *ironman_str = NULL;
    for (int i = 0; i < 4; ++i) {
        void *s = api->find_string(known_strings[i]);
        EXPECT(s != NULL, known_strings[i]);
        if (s) {
            unsigned long long rva = (unsigned long long)((uintptr_t)s - api->image_base());
            printf("  string \"%s\" -> exe+0x%llx\n", known_strings[i], rva);
        }
        if (i == 0) {
            ironman_str = s;
        }
    }

    /* 校验 RIP-relative XREF -> .pdata 函数起点完整链路 */
    V3mfPeSection text_sec;
    EXPECT(v3mf_find_pe_section(api->image_base(), api->image_size(), ".text", &text_sec) == 1, ".text section present");

    void *manual_fn = NULL;
    if (ironman_str) {
        void *xr0 = api->find_xref(ironman_str, 0);
        EXPECT(xr0 != NULL, "ironman string has at least 1 RIP-relative xref");
        if (xr0) {
            manual_fn = api->function_start(xr0);
            EXPECT(manual_fn != NULL, "xref lies inside a .pdata function");
            uintptr_t fn_u = (uintptr_t)manual_fn;
            EXPECT(fn_u >= (uintptr_t)text_sec.base && fn_u < (uintptr_t)(text_sec.base + text_sec.size),
                   "resolved function start lies inside .text");
            printf("  manual ironman xref -> exe+0x%llx, fn_start -> exe+0x%llx\n",
                   (unsigned long long)((uintptr_t)xr0 - api->image_base()),
                   (unsigned long long)(fn_u - api->image_base()));
        }
    }

    V3mfAnchor anchor = {
        "ironman_console_guard",
        "No Console commands in ironman!",
        NULL,
        0,
        0,
        NULL,
        NULL,
        NULL,
        {0}
    };
    int arc = v3mf_anchor_resolve(api, &anchor);
    EXPECT(arc == V3MF_OK, "v3mf_anchor_resolve succeeded");
    EXPECT(anchor.resolved != NULL && anchor.resolved == manual_fn,
           "V3mfAnchor matches manual find_string -> find_xref -> function_start");

    /* 加载示例 01 hello_tick.dll 并验证其 v3mf_plugin_load(tk_api) 返回 0 */
    const char *dll_path = find_hello_tick_dll();
    if (!dll_path) {
        fprintf(stderr, "FAIL: hello_tick.dll not found (set V3MF_HELLO_TICK_DLL or build into .local\\slice3\\)\n");
        ++g_checks;
        ++g_failures;
    } else {
        printf("  loading example plugin: %s\n", dll_path);
        wchar_t wdll[2048];
        MultiByteToWideChar(CP_UTF8, 0, dll_path, -1, wdll, 2048);
        HMODULE mod = LoadLibraryW(wdll);
        EXPECT(mod != NULL, "LoadLibraryW(hello_tick.dll) succeeded");
        if (mod) {
            const V3MF_PluginManifest *man = (const V3MF_PluginManifest *)GetProcAddress(mod, "v3mf_plugin_manifest");
            v3mf_plugin_load_fn load_fn = (v3mf_plugin_load_fn)GetProcAddress(mod, "v3mf_plugin_load");
            EXPECT(man != NULL, "v3mf_plugin_manifest exported");
            EXPECT(load_fn != NULL, "v3mf_plugin_load exported");
            if (man) {
                EXPECT(man->struct_size == sizeof(V3MF_PluginManifest), "manifest struct_size matches ABI");
                EXPECT(man->id != NULL && strcmp(man->id, "example.hello_tick") == 0, "manifest id matches");
                EXPECT(api->build_matches(man->game_builds) == 1, "manifest game_builds matches 1.15.3");
            }
            if (load_fn) {
                int prc = load_fn(api);
                EXPECT(prc == V3MF_OK, "hello_tick v3mf_plugin_load(tk_api) returned 0");
            }
            EXPECT(g_v3mf_tk_.frames_registered >= 1, "hello_tick registered on_frame");
            EXPECT(g_v3mf_tk_.commands_registered >= 1, "hello_tick registered hello_status command");
            FreeLibrary(mod);
        }
    }

    v3mf_testkit_close();

    if (g_failures > 0) {
        fprintf(stderr, "[test_vic3_1153_offline] FAILED: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("[test_vic3_1153_offline] PASS: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}
