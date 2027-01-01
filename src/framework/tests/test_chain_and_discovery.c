/*
 * V3ModFramework Test 3: V3Performance Chain-Load Compatibility, Dual Discovery,
 * Chinese UTF-8 content_load.json Paths, DAG Dependency Ordering & Cycle Rejection
 *
 * SPDX-License-Identifier: MIT
 *
 * 同时支持作为 Fixture DLL 编译：
 *   -DV3MF_FIXTURE_DEP_A    -> 插件 test.dep.a（无依赖）
 *   -DV3MF_FIXTURE_DEP_B    -> 插件 test.dep.b（依赖 test.dep.a，位于中文 Mod 的 native/ 目录）
 *   -DV3MF_FIXTURE_CYCLE_X  -> 循环依赖插件 test.cycle.x（依赖 test.cycle.y）
 *   -DV3MF_FIXTURE_CYCLE_Y  -> 循环依赖插件 test.cycle.y（依赖 test.cycle.x）
 *   -DV3MF_FIXTURE_DISABLED -> 被 framework.ini [plugins] disabled = ... 禁用的插件
 *   -DV3MF_FIXTURE_V3NL     -> 仅导出 DWORD WINAPI V3NL_PluginInit(LPVOID) 的兼容插件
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

#if defined(V3MF_FIXTURE_V3NL)

__declspec(dllexport) DWORD WINAPI V3NL_PluginInit(LPVOID reserved) {
    char trace_path[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("V3MF_TEST_TRACE_FILE", trace_path, (DWORD)sizeof(trace_path));
    if (n > 0 && n < sizeof(trace_path)) {
        HANDLE hf = CreateFileA(trace_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hf != INVALID_HANDLE_VALUE) {
            const char *msg = (reserved == NULL) ? "v3nl_compat|NULL\n" : "v3nl_compat|NON_NULL\n";
            DWORD written = 0;
            WriteFile(hf, msg, (DWORD)strlen(msg), &written, NULL);
            CloseHandle(hf);
        }
    }
    return (reserved == NULL && !getenv("V3MF_TEST_FAIL_LEGACY")) ? 0u : 1u;
}

#elif defined(V3MF_FIXTURE_DEP_A) || defined(V3MF_FIXTURE_DEP_B) || \
      defined(V3MF_FIXTURE_CYCLE_X) || defined(V3MF_FIXTURE_CYCLE_Y) || \
      defined(V3MF_FIXTURE_DEP_C) || defined(V3MF_FIXTURE_DISABLED)

static void append_trace_line(const char *id, const char *plugin_dir_utf8) {
    char trace_path[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("V3MF_TEST_TRACE_FILE", trace_path, (DWORD)sizeof(trace_path));
    if (n == 0 || n >= sizeof(trace_path)) {
        return;
    }
    HANDLE hf = CreateFileA(trace_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) {
        return;
    }
    char line[2048];
    int len = snprintf(line, sizeof(line), "%s|%s\n", id, plugin_dir_utf8 ? plugin_dir_utf8 : "");
    if (len > 0) {
        DWORD written = 0;
        WriteFile(hf, line, (DWORD)len, &written, NULL);
    }
    CloseHandle(hf);
}

#if defined(V3MF_FIXTURE_DEP_A)
V3MF_PLUGIN_MANIFEST_EX("test.dep.a", "1.0.0", "V3MF", "DAG root A", "*", NULL, NULL,
                        V3MF_FLAG_EARLY_INIT, 2u);
#define THIS_ID "test.dep.a"
#elif defined(V3MF_FIXTURE_DEP_B)
/* Opt in, but the mandatory legacy dependency from plugin.json defers B. */
V3MF_PLUGIN_MANIFEST_EX("test.dep.b", "1.0.0", "V3MF", "DAG child B", "*", "test.dep.a", NULL,
                        V3MF_FLAG_EARLY_INIT, 2u);
#define THIS_ID "test.dep.b"
#elif defined(V3MF_FIXTURE_DEP_C)
V3MF_PLUGIN_MANIFEST_EX("test.dep.c", "1.0.0", "V3MF", "DAG child C", "*", "TEST.DEP.B", NULL, 0u, 1u);
#define THIS_ID "test.dep.c"
#elif defined(V3MF_FIXTURE_CYCLE_X)
V3MF_PLUGIN_MANIFEST_EX("test.cycle.x", "1.0.0", "V3MF", "Cycle X", "*", "test.cycle.y", NULL, 0u, 1u);
#define THIS_ID "test.cycle.x"
#elif defined(V3MF_FIXTURE_CYCLE_Y)
V3MF_PLUGIN_MANIFEST_EX("test.cycle.y", "1.0.0", "V3MF", "Cycle Y", "*", "test.cycle.x", NULL, 0u, 1u);
#define THIS_ID "test.cycle.y"
#elif defined(V3MF_FIXTURE_DISABLED)
V3MF_PLUGIN_MANIFEST_EX("test.disabled.one", "1.0.0", "V3MF", "Disabled by INI list", "*", NULL, NULL, 0u, 1u);
#define THIS_ID "test.disabled.one"
#endif

#if defined(V3MF_FIXTURE_DEP_A)
static void trace_phase(const char *event, void *data, void *user) {
    const V3MF_API *api = user;
    int valid = !data && !api->is_early_init_phase() && api->main_thread_id() == GetCurrentThreadId();
    append_trace_line(event, valid ? "main" : "wrong phase");
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    return reason != DLL_PROCESS_ATTACH || !GetEnvironmentVariableA("V3MF_TEST_FAIL_MAP", NULL, 0);
}
#endif

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!api) return V3MF_EFAIL;
    const char *pdir = V3MF_HAS(api, plugin_dir_utf8) ? api->plugin_dir_utf8() : "";
    append_trace_line(THIS_ID, pdir);
#if defined(V3MF_FIXTURE_DEP_A)
    if (getenv("V3MF_TEST_EARLY")) {
        if (api->main_thread_id() || !api->is_early_init_phase() ||
            api->on_event(V3MF_EVENT_MAIN_READY, trace_phase, (void *)api) ||
            api->on_event(V3MF_EVENT_PLUGINS_LOADED, trace_phase, (void *)api))
            return V3MF_EFAIL;
    }
    if (getenv("V3MF_TEST_FAIL_INIT")) return V3MF_EFAIL;
    if (getenv("V3MF_TEST_FAULT")) RaiseException(0xE00000A1u, 0, 0, NULL);
#endif
    return V3MF_OK;
}

#else /* ---------------- Main test harness ---------------- */

#include "v3mf_gui.h"
#include "v3mf_data.h"
#include "v3mf_objects.h"
#include "v3mf_config.h"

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

static int file_exists_a(const char *p) {
    DWORD a = GetFileAttributesA(p);
    return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static const char *find_host_dll(void) {
    const char *env = getenv("V3MF_HOST_DLL");
    if (env && file_exists_a(env)) return env;
    static const char *cands[] = {
        "dist\\v3mod_framework.dll",
        "..\\dist\\v3mod_framework.dll",
        "v3mod_framework.dll",
        NULL
    };
    for (int i = 0; cands[i]; ++i) {
        if (file_exists_a(cands[i])) return cands[i];
    }
    return NULL;
}

static int dir_has_v3mf_header(const wchar_t *dir) {
    if (!dir || dir[0] == L'\0') return 0;
    wchar_t probe[MAX_PATH];
    int n = swprintf(probe, MAX_PATH, L"%s\\include\\v3mf.h", dir);
    if (n <= 0 || n >= MAX_PATH) return 0;
    DWORD attr = GetFileAttributesW(probe);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static int find_v3mf_root_from(const wchar_t *start, wchar_t *out_root, DWORD cap) {
    if (!start || start[0] == L'\0' || !out_root || cap == 0) return 0;
    wchar_t cur[MAX_PATH];
    DWORD len = GetFullPathNameW(start, MAX_PATH, cur, NULL);
    if (len == 0 || len >= MAX_PATH) return 0;
    while (len > 3 && (cur[len - 1] == L'\\' || cur[len - 1] == L'/')) {
        cur[--len] = L'\0';
    }
    for (;;) {
        if (dir_has_v3mf_header(cur)) {
            size_t out_len = wcslen(cur);
            if (out_len + 1 > (size_t)cap) return 0;
            memcpy(out_root, cur, (out_len + 1) * sizeof(wchar_t));
            return 1;
        }
        wchar_t *sep = wcsrchr(cur, L'\\');
        if (!sep) sep = wcsrchr(cur, L'/');
        if (!sep || sep == cur) break;
        if (sep - cur == 2 && cur[1] == L':') {
            if (sep[1] == L'\0') break;
            sep[1] = L'\0';
        } else {
            *sep = L'\0';
        }
    }
    return 0;
}

static int find_v3mf_root(wchar_t *out_root, DWORD cap) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"V3MF_ROOT", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH && dir_has_v3mf_header(buf)) {
        DWORD full_len = GetFullPathNameW(buf, cap, out_root, NULL);
        if (full_len > 0 && full_len < cap) {
            while (full_len > 3 && (out_root[full_len - 1] == L'\\' || out_root[full_len - 1] == L'/')) {
                out_root[--full_len] = L'\0';
            }
            return 1;
        }
    }
    n = GetModuleFileNameW(NULL, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        wchar_t *sep = wcsrchr(buf, L'\\');
        if (!sep) sep = wcsrchr(buf, L'/');
        if (sep) {
            *sep = L'\0';
            if (find_v3mf_root_from(buf, out_root, cap)) return 1;
        }
    }
    n = GetCurrentDirectoryW(MAX_PATH, buf);
    if (n > 0 && n < MAX_PATH) {
        if (find_v3mf_root_from(buf, out_root, cap)) return 1;
    }
    return 0;
}

static void delete_dll_sidecars_w(const wchar_t *dll_path) {
    static const wchar_t *exts[] = { L".pdb", L".ilk", L".exp", L".lib", NULL };
    size_t len = wcslen(dll_path);
    if (len < 4) return;
    wchar_t buf[MAX_PATH];
    for (int i = 0; exts[i]; ++i) {
        if (len - 4 + wcslen(exts[i]) + 1 >= MAX_PATH) continue;
        memcpy(buf, dll_path, (len - 4) * sizeof(wchar_t));
        memcpy(buf + (len - 4), exts[i], (wcslen(exts[i]) + 1) * sizeof(wchar_t));
        DeleteFileW(buf);
    }
}

static int compile_fixture_w(const wchar_t *py_zig, const wchar_t *src, const wchar_t *inc,
                             const wchar_t *macro, const wchar_t *out_dll) {
    wchar_t old_pp[4096];
    DWORD old_pp_len = 0;
    int changed_pp = 0;
    if (py_zig && py_zig[0] != L'\0') {
        old_pp_len = GetEnvironmentVariableW(L"PYTHONPATH", old_pp, 4096);
        wchar_t new_pp[4096];
        if (old_pp_len > 0 && old_pp_len < 4096) {
            swprintf(new_pp, 4096, L"%s;%s", py_zig, old_pp);
        } else {
            swprintf(new_pp, 4096, L"%s", py_zig);
        }
        SetEnvironmentVariableW(L"PYTHONPATH", new_pp);
        changed_pp = 1;
    }

    wchar_t cmd[2048];
    swprintf(cmd, 2048,
             L"python -m ziglang cc -shared -O2 -std=c11 -target x86_64-windows-gnu -I\"%s\" -D%s \"%s\" -o \"%s\"",
             inc, macro, src, out_dll);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);

    if (changed_pp) {
        SetEnvironmentVariableW(L"PYTHONPATH", (old_pp_len > 0 && old_pp_len < 4096) ? old_pp : NULL);
    }

    if (!ok) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, 60000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code == 0) {
        delete_dll_sidecars_w(out_dll);
    }
    return (code == 0) ? 0 : -1;
}

static void json_escape_utf8(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 2 < cap; ++i) {
        if (src[i] == '\\' || src[i] == '"') {
            dst[j++] = '\\';
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

static int resolve_full_wpath(const char *utf8_path, wchar_t *out_full, DWORD cap) {
    wchar_t wrel[2048];
    if (!utf8_path || MultiByteToWideChar(CP_UTF8, 0, utf8_path, -1, wrel, 2048) <= 0) {
        return 0;
    }
    DWORD n = GetFullPathNameW(wrel, cap, out_full, NULL);
    return (n > 0 && n < cap) ? 1 : 0;
}

static DWORD WINAPI early_worker(void *module) {
    v3mf_host_init_early_sync_fn early =
        (v3mf_host_init_early_sync_fn)GetProcAddress((HMODULE)module, "v3mf_host_init_early_sync");
    return early ? (DWORD)early() : (DWORD)V3MF_ENOTFOUND;
}

static int run_child_discovery(const char *host_dll) {
    SetEnvironmentVariableA("V3MF_ALLOW_HOST", "1");

    wchar_t whost[2048];
    if (!resolve_full_wpath(host_dll, whost, 2048)) return 1;

    /* 与 V3Performance v0.5.4 完全一致的链式加载旗标（要求完整绝对反斜杠路径） */
    HMODULE h = LoadLibraryExW(whost, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    EXPECT(h != NULL, "child: LoadLibraryExW(LOAD_LIBRARY_SEARCH_SYSTEM32) succeeded");
    if (!h) return 1;

    v3mf_get_api_fn get_api = (v3mf_get_api_fn)GetProcAddress(h, "v3mf_get_api");
    v3mf_host_init_sync_fn init_fn = (v3mf_host_init_sync_fn)GetProcAddress(h, "v3mf_host_init_sync");
    EXPECT(get_api != NULL && init_fn != NULL, "child: host exports v3mf_get_api and v3mf_host_init_sync");
    if (!get_api || !init_fn) return 1;

    int bundled = GetModuleHandleW(L"V3ModFramework.dll") == h;
    if (getenv("V3MF_TEST_EARLY")) {
        v3mf_set_exe_identity_fn set_identity =
            (v3mf_set_exe_identity_fn)GetProcAddress(h, "v3mf_set_exe_identity");
        const char *digest = "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789";
        EXPECT(set_identity && set_identity(0, digest) == V3MF_EARG &&
               set_identity(1, "bad") == V3MF_EARG, "child: malformed identity rejected");
        EXPECT(set_identity && set_identity(UINT64_C(0x100000001), digest) == V3MF_OK &&
               set_identity(UINT64_C(0x100000001), digest) == V3MF_OK &&
               set_identity(1, digest) == V3MF_EEXIST, "child: bootstrap identity is immutable");
        HANDLE worker = CreateThread(NULL, 0, early_worker, h, 0, NULL);
        DWORD result = 1;
        BOOL done = worker && WaitForSingleObject(worker, 10000) == WAIT_OBJECT_0 &&
                    GetExitCodeThread(worker, &result);
        if (worker) CloseHandle(worker);
        EXPECT(done && result == V3MF_OK, "child: worker completed early bootstrap");
        if (!done || result != V3MF_OK) return 1;
        const V3MF_API *early = get_api();
        EXPECT(V3MF_HAS(early, is_early_init_phase) && V3MF_HAS(early, exe_size) &&
               V3MF_HAS(early, exe_sha256), "child: all v2 fields available");
        if (g_failures) return 1;
        EXPECT(early->is_early_init_phase() &&
               early->main_thread_id() == 0, "child: worker did not claim the main thread");
        EXPECT(early->exe_size() == UINT64_C(0x100000001) &&
               !strcmp(early->exe_sha256(), "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"),
               "child: v2 identity is normalized, 64-bit and visible before main binding");
        if (!getenv("V3MF_TEST_FAIL_INIT"))
            EXPECT(GetModuleHandleW(L"plugin_a.dll"), "child: early dependency already loaded");
        EXPECT(!GetModuleHandleW(L"v3nl_legacy.dll") && !GetModuleHandleW(L"plugin_b.dll") &&
               !GetModuleHandleW(L"plugin_c.dll"), "child: non-early prerequisite defers B and C");
        EXPECT(init_fn() == V3MF_EBUSY && !early->main_thread_id(),
               "child: legacy init cannot finish a pending early start");
        MSG msg;
        PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
        EXPECT(!early->is_early_init_phase() && early->main_thread_id() == GetCurrentThreadId(),
               "child: first main poll binds this thread");
        PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    }

    int rc = init_fn();
    EXPECT(rc == V3MF_OK, "child: v3mf_host_init_sync succeeded with DAG + cycle plugins");

    if (getenv("V3MF_TEST_POLICY")) {
        MSG msg;
        PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    }
    if (getenv("V3MF_TEST_BLOCK_CHILDREN")) {
        EXPECT(!GetModuleHandleW(L"plugin_b.dll"), "direct dependent never mapped");
        EXPECT(!GetModuleHandleW(L"plugin_c.dll"), "transitive dependent never mapped");
    }
    const V3MF_API *api = get_api();
    EXPECT(api != NULL, "child: get_api non-null");
    if (api) {
        EXPECT(!api->get_service(V3MF_LIFECYCLE_SERVICE) &&
               api->register_service("V3MF.LIFECYCLE.V1", api) == V3MF_EPERM,
               "child: cannot publish a fake host lifecycle service when disabled");
        EXPECT(!v3mf_config_get(api) &&
               api->register_service("V3MF.CONFIG.V1", api) == V3MF_EPERM &&
               api->emit_event(V3MF_EVENT_CONFIG_CHANGED, NULL) == V3MF_EPERM,
               "child: reserved config service and change events cannot be spoofed");
        EXPECT(!v3mf_objects_get(api) &&
               api->register_service("V3MF.OBJECTS.V1", api) == V3MF_EPERM,
               "child: reserved object service cannot be spoofed");
        EXPECT(!v3mf_data_get(api) &&
               api->register_service("V3MF.DATA.V1", api) == V3MF_EPERM,
               "child: reserved data service cannot be spoofed");
        EXPECT(!v3mf_gui_get(api) &&
               api->register_service("V3MF.GUI.V1", api) == V3MF_EPERM,
               "child: reserved GUI service cannot be spoofed");
        EXPECT(!api->get_service(V3MF_CONTENT_SERVICE) &&
               api->register_service("V3MF.CONTENT.V1", api) == V3MF_EPERM,
               "child: reserved content service cannot be spoofed");
        EXPECT(api->emit_event("VfS_ReAdY", NULL) == V3MF_EPERM &&
               api->emit_event(V3MF_EVENT_CONTENT_READY, NULL) == V3MF_EPERM &&
               api->emit_event(V3MF_EVENT_FIRST_FRAME, NULL) == V3MF_EPERM,
               "child: startup events are host-only");
        EXPECT(api->emit_event("LoAd_Transition_begin", NULL) == V3MF_EPERM &&
               api->emit_event(V3MF_EVENT_LOAD_TRANSITION, NULL) == V3MF_EPERM &&
               api->emit_event(V3MF_EVENT_SAVE_BEGIN, NULL) == V3MF_EPERM &&
               api->emit_event(V3MF_EVENT_SAVE_END, NULL) == V3MF_EPERM,
               "child: lifecycle events are host-only, including case variants");
        EXPECT(api->load_mode() == (bundled ? V3MF_MODE_BUNDLED_HOST : V3MF_MODE_CHAINED_PARTNER),
               "child: bundled mode takes precedence over a chain marker");
        EXPECT(api->emit_event(V3MF_EVENT_MAIN_READY, NULL) == V3MF_EPERM &&
               api->emit_event(V3MF_EVENT_SESSION_RESET, NULL) == V3MF_EPERM,
               "child: v2 events are reserved");
        if (!bundled) {
            wchar_t path[MAX_PATH];
            WIN32_FILE_ATTRIBUTE_DATA attr;
            EXPECT(GetModuleFileNameW(NULL, path, MAX_PATH) &&
                   GetFileAttributesExW(path, GetFileExInfoStandard, &attr) &&
                   api->exe_size() == (((uint64_t)attr.nFileSizeHigh << 32) | attr.nFileSizeLow),
                   "child: fallback identity uses the file size");
            const char *hash = api->exe_sha256();
            EXPECT(hash && strlen(hash) == 64 && strspn(hash, "0123456789abcdef") == 64 &&
                   api->exe_sha256() == hash, "child: fallback digest cached");
        }
        EXPECT(strcmp(api->game_version(), "release/1.15.3") == 0,
               "child: read ..\\caligula_branch.txt game_version == release/1.15.3");
        const char *bid = api->game_build_id();
        EXPECT(bid != NULL && strchr(bid, '-') != NULL, "child: valid game_build_id format");
    }

    return (g_failures == 0) ? 0 : 1;
}

int main(int argc, char **argv) {
    const char *host_dll = find_host_dll();
    if (!host_dll) {
        printf("SKIP: dist/v3mod_framework.dll not found (set V3MF_HOST_DLL after building src/)\n");
        return 0;
    }

    if (argc > 1 && strcmp(argv[1], "--child-discovery") == 0) {
        return run_child_discovery(host_dll);
    }

    /* 1. 直接验证 V3Performance v0.5.4 链式 LoadLibraryExW 旗标 */
    wchar_t whost[2048];
    EXPECT(resolve_full_wpath(host_dll, whost, 2048) == 1, "resolved full path for host_dll");
    HMODULE h = LoadLibraryExW(whost, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    EXPECT(h != NULL, "LoadLibraryExW(host_dll, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32) succeeded");
    if (h) {
        EXPECT(GetProcAddress(h, "v3mf_get_api") != NULL, "v3mf_get_api exported under LOAD_LIBRARY_SEARCH_SYSTEM32");
        EXPECT(GetProcAddress(h, "v3mf_host_init_sync") != NULL, "v3mf_host_init_sync exported");
        FreeLibrary(h);
    }

    /* 2. 准备隔离临时沙盒：全局 plugins/ + 中文 UTF-8 Mod + content_load.json */
    wchar_t v3mf_root[MAX_PATH];
    wchar_t py_zig_buf[MAX_PATH];
    wchar_t inc_dir[MAX_PATH];
    wchar_t src_path[MAX_PATH];
    EXPECT(find_v3mf_root(v3mf_root, MAX_PATH) == 1, "located V3ModFramework root directory");
    if (!find_v3mf_root(v3mf_root, MAX_PATH)) {
        fprintf(stderr, "[test_chain_and_discovery] FAILED: could not locate V3ModFramework root\n");
        return 1;
    }
    swprintf(py_zig_buf, MAX_PATH, L"%s\\.local\\py_zig", v3mf_root);
    swprintf(inc_dir, MAX_PATH, L"%s\\include", v3mf_root);
    swprintf(src_path, MAX_PATH, L"%s\\tests\\test_chain_and_discovery.c", v3mf_root);
    EXPECT(GetFileAttributesW(src_path) != INVALID_FILE_ATTRIBUTES, "test_chain_and_discovery.c exists under V3MF root");
    if (GetFileAttributesW(src_path) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "[test_chain_and_discovery] FAILED: missing test source under V3MF root\n");
        return 1;
    }
    const wchar_t *py_zig = (GetFileAttributesW(py_zig_buf) != INVALID_FILE_ATTRIBUTES) ? py_zig_buf : NULL;

    wchar_t tmp_root[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp_root);
    wchar_t sandbox_root[MAX_PATH], sandbox[MAX_PATH], v3p_dir[MAX_PATH], fw_dir[MAX_PATH], plugins_dir[MAX_PATH];
    wchar_t user_dir[MAX_PATH], cn_mod_dir[MAX_PATH], cn_native_dir[MAX_PATH];
    swprintf(sandbox_root, MAX_PATH, L"%sv3mf_disc_%lu", tmp_root, (unsigned long)GetCurrentProcessId());
    swprintf(sandbox, MAX_PATH, L"%s\\binaries", sandbox_root);
    swprintf(v3p_dir, MAX_PATH, L"%s\\V3Performance", sandbox);
    swprintf(fw_dir, MAX_PATH, L"%s\\V3ModFramework", sandbox);
    swprintf(plugins_dir, MAX_PATH, L"%s\\plugins", fw_dir);
    swprintf(user_dir, MAX_PATH, L"%s\\userdir", sandbox_root);
    swprintf(cn_mod_dir, MAX_PATH, L"%s\\沙盒Mod_中文测试", user_dir);
    swprintf(cn_native_dir, MAX_PATH, L"%s\\native", cn_mod_dir);

    CreateDirectoryW(sandbox_root, NULL);
    CreateDirectoryW(sandbox, NULL);
    CreateDirectoryW(v3p_dir, NULL);
    CreateDirectoryW(fw_dir, NULL);
    CreateDirectoryW(plugins_dir, NULL);
    CreateDirectoryW(user_dir, NULL);
    CreateDirectoryW(cn_mod_dir, NULL);
    CreateDirectoryW(cn_native_dir, NULL);

    /* 写入真实的 ..\caligula_branch.txt、V3Performance\chain_dll.txt 与管理器格式的 framework.ini */
    wchar_t branch_file[MAX_PATH], chain_file[MAX_PATH], ini_file[MAX_PATH], child_exe[MAX_PATH];
    swprintf(branch_file, MAX_PATH, L"%s\\caligula_branch.txt", sandbox_root);
    swprintf(chain_file, MAX_PATH, L"%s\\chain_dll.txt", v3p_dir);
    swprintf(ini_file, MAX_PATH, L"%s\\framework.ini", fw_dir);
    swprintf(child_exe, MAX_PATH, L"%s\\child_host.exe", sandbox);
    {
        HANDLE hb = CreateFileW(branch_file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hb != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(hb, "release/1.15.3\r\n", 16, &w, NULL); CloseHandle(hb); }
        HANDLE hc = CreateFileW(chain_file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hc != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(hc, "v3mod_framework.dll\n", 20, &w, NULL); CloseHandle(hc); }
        const char *ini_txt = "[general]\nenabled = true\nlog_level = info\n\n[config]\nenabled = false\n"
                              "\n[plugins]\ndisabled = test.disabled.one\n";
        HANDLE hi = CreateFileW(ini_file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hi != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(hi, ini_txt, (DWORD)strlen(ini_txt), &w, NULL); CloseHandle(hi); }
        wchar_t self_exe_w[MAX_PATH];
        GetModuleFileNameW(NULL, self_exe_w, MAX_PATH);
        CopyFileW(self_exe_w, child_exe, FALSE);
    }

    wchar_t primary[MAX_PATH], dll_c[MAX_PATH], manifest[MAX_PATH], report[MAX_PATH];
    swprintf(primary, MAX_PATH, L"%s\\plugins", v3p_dir);
    CreateDirectoryW(primary, NULL);
    swprintf(dll_c, MAX_PATH, L"%s\\plugin_c.dll", primary);
    swprintf(report, MAX_PATH, L"%s\\plugins.last.tsv", fw_dir);
    swprintf(manifest, MAX_PATH, L"%s\\plugin.json", cn_native_dir);
    FILE *meta = _wfopen(manifest, L"wb");
    EXPECT(meta != NULL, "created JSON dependency on legacy plugin");
    if (meta) {
        fputs("{\"dll\":\"plugin_b.dll\",\"dependencies\":[\"v3nl_legacy\",\"TEST.DEP.A\"]}", meta);
        fclose(meta);
    }
    wchar_t dll_a[MAX_PATH], dll_b[MAX_PATH], dll_x[MAX_PATH], dll_y[MAX_PATH], dll_dis[MAX_PATH], dll_v3nl[MAX_PATH];
    swprintf(dll_a, MAX_PATH, L"%s\\plugin_a.dll", plugins_dir);
    swprintf(dll_b, MAX_PATH, L"%s\\plugin_b.dll", cn_native_dir);
    swprintf(dll_x, MAX_PATH, L"%s\\cycle_x.dll", plugins_dir);
    swprintf(dll_y, MAX_PATH, L"%s\\cycle_y.dll", plugins_dir);
    swprintf(dll_dis, MAX_PATH, L"%s\\disabled_one.dll", plugins_dir);
    swprintf(dll_v3nl, MAX_PATH, L"%s\\v3nl_legacy.dll", primary);
    /* A is discovered in the legacy directory before V3NL in the primary one. */
    wchar_t optional_a[MAX_PATH], optional_v3nl[MAX_PATH];
    swprintf(optional_a, MAX_PATH, L"%s\\plugin.json", plugins_dir);
    swprintf(optional_v3nl, MAX_PATH, L"%s\\plugin.json", primary);
    meta = _wfopen(optional_a, L"wb");
    EXPECT(meta != NULL, "created A optional dependencies");
    if (meta) {
        fputs("{\"dll\":\"plugin_a.dll\",\"optional_dependencies\":[\"V3NL_LEGACY\",\"missing\"]}", meta);
        fclose(meta);
    }

    int ca = compile_fixture_w(py_zig, src_path, inc_dir, L"V3MF_FIXTURE_DEP_A", dll_a);
    int cb = compile_fixture_w(py_zig, src_path, inc_dir, L"V3MF_FIXTURE_DEP_B", dll_b);
    int cc = compile_fixture_w(py_zig, src_path, inc_dir, L"V3MF_FIXTURE_DEP_C", dll_c);
    int cx = compile_fixture_w(py_zig, src_path, inc_dir, L"V3MF_FIXTURE_CYCLE_X", dll_x);
    int cy = compile_fixture_w(py_zig, src_path, inc_dir, L"V3MF_FIXTURE_CYCLE_Y", dll_y);
    int cd = compile_fixture_w(py_zig, src_path, inc_dir, L"V3MF_FIXTURE_DISABLED", dll_dis);
    int cv = compile_fixture_w(py_zig, src_path, inc_dir, L"V3MF_FIXTURE_V3NL", dll_v3nl);
    EXPECT(ca == 0 && cb == 0 && cc == 0 && cx == 0 && cy == 0 && cd == 0 && cv == 0,
           "compiled DAG, cycle, disabled, and V3NL fixture DLLs");

    /* 写入 UTF-8 content_load.json */
    char cn_mod_utf8[1024], cn_mod_escaped[2048];
    WideCharToMultiByte(CP_UTF8, 0, cn_mod_dir, -1, cn_mod_utf8, sizeof(cn_mod_utf8), NULL, NULL);
    json_escape_utf8(cn_mod_utf8, cn_mod_escaped, sizeof(cn_mod_escaped));

    wchar_t cl_path[MAX_PATH], trace_path[MAX_PATH];
    swprintf(cl_path, MAX_PATH, L"%s\\content_load.json", user_dir);
    swprintf(trace_path, MAX_PATH, L"%s\\trace.txt", sandbox);

    char json_buf[2560];
    int jlen = snprintf(json_buf, sizeof(json_buf),
                        "{\n  \"enabledMods\": [\n    { \"path\": \"%s\", \"enabled\": true }\n  ]\n}\n",
                        cn_mod_escaped);
    HANDLE hf = CreateFileW(cl_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    EXPECT(hf != INVALID_HANDLE_VALUE, "created content_load.json");
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hf, json_buf, (DWORD)jlen, &written, NULL);
        CloseHandle(hf);
    }

    if (ca == 0 && cb == 0 && cc == 0 && cx == 0 && cy == 0 && cd == 0 && cv == 0) {
        SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", fw_dir);
        SetEnvironmentVariableW(L"V3MF_USER_DIR", user_dir);
        SetEnvironmentVariableW(L"V3MF_TEST_TRACE_FILE", trace_path);
        wchar_t bundled[MAX_PATH];
        swprintf(bundled, MAX_PATH, L"%s\\V3ModFramework.dll", v3p_dir);
        EXPECT(CopyFileW(whost, bundled, TRUE), "copied bundled framework");
        /* Chain, bundled default, opt-in, init error, SEH, LoadLibrary failure, V3NL failure. */
        EXPECT(system("python -B -X utf8 tests/fixture_grants.py discovery") == 0,
               "authorize only the known discovery fixtures");
        const int modes[] = {0, 1, 2, 3, 5, 6, 4};
        for (size_t run = 0; run < sizeof(modes)/sizeof(modes[0]); ++run) {
            int mode = modes[run];
            SetEnvironmentVariableW(L"V3MF_TEST_EARLY", mode == 2 || mode == 3 ? L"1" : NULL);
            SetEnvironmentVariableW(L"V3MF_TEST_BLOCK_CHILDREN", mode == 1 || mode >= 3 ? L"1" : NULL);
            SetEnvironmentVariableW(L"V3MF_TEST_FAIL_INIT", mode == 3 ? L"1" : NULL);
            SetEnvironmentVariableW(L"V3MF_TEST_FAULT", mode == 4 ? L"1" : NULL);
            SetEnvironmentVariableW(L"V3MF_TEST_FAIL_MAP", mode == 5 ? L"1" : NULL);
            SetEnvironmentVariableW(L"V3MF_TEST_FAIL_LEGACY", mode == 6 ? L"1" : NULL);
            DeleteFileW(trace_path);
            SetEnvironmentVariableW(L"V3MF_HOST_DLL", mode == 0 ? whost : bundled);
            if (mode == 1) {
                meta = _wfopen(optional_v3nl, L"wb");
                EXPECT(meta != NULL, "created reciprocal optional dependency");
                if (meta) {
                    fputs("{\"dll\":\"v3nl_legacy.dll\",\"optional_dependencies\":[\"test.dep.a\"]}", meta);
                    fclose(meta);
                }
            }
            if (mode == 2) {
                EXPECT(WritePrivateProfileStringW(L"discovery", L"scan_enabled_mods", L"1", ini_file),
                       "opted into native code from enabled mods");
            }
            wchar_t cmd_w[1024];
            swprintf(cmd_w, 1024, L"\"%s\" --child-discovery", child_exe);
            STARTUPINFOW si;
            PROCESS_INFORMATION pi;
            memset(&si, 0, sizeof(si));
            memset(&pi, 0, sizeof(pi));
            si.cb = sizeof(si);
            BOOL ok = CreateProcessW(NULL, cmd_w, NULL, NULL, TRUE, 0, NULL, sandbox, &si, &pi);
            EXPECT(ok == TRUE, "spawned child discovery process inside simulated binaries/");
            if (ok) {
                WaitForSingleObject(pi.hProcess, 30000);
                DWORD code = 999;
                GetExitCodeProcess(pi.hProcess, &code);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                EXPECT(code == 0, "child discovery process exited 0");
            }

            /* 校验 trace.txt 中的加载顺序、plugin_dir_utf8 中文目录、disabled 列表、V3NL 兼容与循环依赖跳过 */
            HANDLE tf = CreateFileW(trace_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            EXPECT(tf != INVALID_HANDLE_VALUE, "trace.txt written by loaded plugins");
            if (tf != INVALID_HANDLE_VALUE) {
                char buf[4096];
                DWORD got = 0;
                ReadFile(tf, buf, sizeof(buf) - 1, &got, NULL);
                buf[got] = '\0';
                CloseHandle(tf);

                const char *pos_a = strstr(buf, "test.dep.a|");
                const char *pos_b = strstr(buf, "test.dep.b|");
                const char *pos_c = strstr(buf, "test.dep.c|");
                const char *legacy = strstr(buf, "v3nl_compat|NULL");
                if (mode == 0)
                    EXPECT(pos_a && legacy && legacy < pos_a, "ready optional dependency loads before A");
                if (mode == 1)
                    EXPECT(pos_a && legacy && pos_a < legacy, "optional cycle falls back to discovery order");
                EXPECT((pos_a != NULL) == (mode != 5), "A entry runs unless mapping failed");
                if (mode == 2) {
                    const char *ready = strstr(buf, V3MF_EVENT_MAIN_READY "|main");
                    const char *loaded = strstr(buf, V3MF_EVENT_PLUGINS_LOADED "|main");
                    EXPECT(pos_a && ready && pos_b && pos_c && loaded && pos_a < ready && ready < pos_b &&
                           pos_c < loaded, "early entry, main registration and loaded callbacks ordered");
                    EXPECT(pos_a && !strstr(pos_a + 1, "test.dep.a|") &&
                           ready && !strstr(ready + 1, V3MF_EVENT_MAIN_READY "|") &&
                           loaded && !strstr(loaded + 1, V3MF_EVENT_PLUGINS_LOADED "|"),
                           "repeated poll and sync do not replay startup");
                } else if (mode == 3) {
                    EXPECT(pos_a && !strstr(pos_a + 1, "test.dep.a|") &&
                           !strstr(buf, V3MF_EVENT_MAIN_READY "|") &&
                           !strstr(buf, V3MF_EVENT_PLUGINS_LOADED "|"),
                           "failed early plugin is not retried and its callbacks are rolled back");
                }
                if (mode == 1 || mode >= 3) {
                    EXPECT(!pos_b && !pos_c, "unavailable dependency blocks B and C");
                } else {
                    EXPECT(pos_c && pos_b && pos_a && pos_a < pos_b && pos_b < pos_c, "A, B, C in order");
                }
                EXPECT(strstr(buf, "test.cycle.x|") == NULL, "cycle_x skipped safely");
                EXPECT(strstr(buf, "test.cycle.y|") == NULL, "cycle_y skipped safely");
                EXPECT(strstr(buf, "test.disabled.one|") == NULL, "plugin in [plugins] disabled = ... skipped");
                EXPECT(legacy != NULL, "V3NL_PluginInit(NULL) loaded and received NULL");
                if (pos_b) {
                    EXPECT(strstr(pos_b, cn_mod_utf8) != NULL, "plugin_dir_utf8 returned Chinese UTF-8 mod directory");
                }
            }
            FILE *snapshot = _wfopen(report, L"rb");
            EXPECT(snapshot != NULL, "startup report exists");
            if (snapshot) {
                char buf[4096];
                size_t n = fread(buf, 1, sizeof(buf) - 1, snapshot);
                buf[n] = '\0';
                fclose(snapshot);
                const char *a = mode == 3 ? "\tFAILED\tinit\ttest.dep.a\t" :
                                mode == 4 ? "\tFAULTED\texception\ttest.dep.a\t" :
                                mode == 5 ? "\tFAILED\tload_library\ttest.dep.a\t" :
                                            "\tLOADED\t\ttest.dep.a\t";
                EXPECT(strstr(buf, a) != NULL, "A final state recorded");
                EXPECT(strstr(buf, mode == 6 ? "\tFAILED\tinit\tv3nl_legacy\t" :
                                              "\tLOADED\t\tv3nl_legacy\t") != NULL, "independent legacy entry result");
                if (mode >= 3) {
                    EXPECT(strstr(buf, mode == 6 ? "\tSKIPPED\tdependency_failed\ttest.dep.b\tv3nl_legacy\n" :
                                                  "\tSKIPPED\tdependency_failed\ttest.dep.b\ttest.dep.a\n") != NULL,
                           "direct dependency from JSON and PE checked");
                    EXPECT(strstr(buf, "\tSKIPPED\tdependency_failed\ttest.dep.c\tTEST.DEP.B\n") != NULL,
                           "C blocked by B with case-insensitive ID");
                }
            }
        }
        DeleteFileW(bundled);
        EXPECT(system("python -B -X utf8 tests/fixture_grants.py discovery --cleanup") == 0,
               "startup guards cleared after all normal and handled exits");
    }

    wchar_t log_w[MAX_PATH];
    swprintf(log_w, MAX_PATH, L"%s\\v3mf.log", fw_dir);
    DeleteFileW(log_w);
    DeleteFileW(trace_path);
    DeleteFileW(cl_path);
    DeleteFileW(report);
    DeleteFileW(manifest);
    DeleteFileW(optional_a);
    DeleteFileW(optional_v3nl);
    DeleteFileW(dll_c);
    DeleteFileW(dll_v3nl);
    RemoveDirectoryW(primary);
    DeleteFileW(dll_a);
    DeleteFileW(dll_b);
    DeleteFileW(dll_x);
    DeleteFileW(dll_y);
    DeleteFileW(dll_dis);
    DeleteFileW(ini_file);
    DeleteFileW(chain_file);
    DeleteFileW(branch_file);
    DeleteFileW(child_exe);
    RemoveDirectoryW(cn_native_dir);
    RemoveDirectoryW(cn_mod_dir);
    RemoveDirectoryW(user_dir);
    RemoveDirectoryW(plugins_dir);
    RemoveDirectoryW(fw_dir);
    RemoveDirectoryW(v3p_dir);
    RemoveDirectoryW(sandbox);
    RemoveDirectoryW(sandbox_root);

    if (g_failures > 0) {
        fprintf(stderr, "[test_chain_and_discovery] FAILED: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("[test_chain_and_discovery] PASS: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}

#endif /* fixture selector */
