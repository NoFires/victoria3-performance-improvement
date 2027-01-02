/*
 * V3ModFramework Test 2: Safe Hook Win64 Thunk (16 int + 4 double), Onion Order,
 * Skip-Original Short-Circuit, and Real SEH Crash Auto-Rollback
 *
 * SPDX-License-Identifier: MIT
 *
 * 同时支持作为 Fixture DLL 源码编译（无需额外文件）：
 *   -DV3MF_FIXTURE_GOOD   -> 正常注册服务 "fixture.good.v1"
 *   -DV3MF_FIXTURE_FAIL   -> 安装 hook_safe / patch_bytes / register_service 后返回 V3MF_EFAIL
 *   -DV3MF_FIXTURE_CRASH  -> 安装 hook_safe / patch_bytes / register_service 后触发 0xC0000005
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

/* ---------------- Fixture DLL modes ---------------- */
#if defined(V3MF_FIXTURE_GOOD)

V3MF_PLUGIN_MANIFEST_EX("test.fixture.good", "1.0.0", "V3MF", "Good fixture", "*", NULL, "hook patch", 0u, 1u);

static const uint32_t kGoodSvcMagic = 0x600DCAFEu;

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!api) return V3MF_EFAIL;
    return api->register_service("fixture.good.v1", &kGoodSvcMagic);
}

#elif defined(V3MF_FIXTURE_FAIL) || defined(V3MF_FIXTURE_CRASH)

#if defined(V3MF_FIXTURE_FAIL)
V3MF_PLUGIN_MANIFEST_EX("test.fixture.fail", "1.0.0", "V3MF", "Fail return fixture", "*", NULL, "hook patch", 0u, 1u);
#define FIXTURE_SVC_NAME "fixture.fail.v1"
#else
V3MF_PLUGIN_MANIFEST_EX("test.fixture.crash", "1.0.0", "V3MF", "SEH crash fixture", "*", NULL, "hook patch", 0u, 1u);
#define FIXTURE_SVC_NAME "fixture.crash.v1"
#endif

static const uint32_t kBadSvcMagic = 0xBAD0DEADu;

static void bad_pre(V3MF_HookCall *call) {
    call->skip_original = 1;
    call->ret = 0xDEADu;
}

static void *read_ptr_from_env(const char *name) {
    char buf[64];
    DWORD n = GetEnvironmentVariableA(name, buf, (DWORD)sizeof(buf));
    if (n == 0 || n >= sizeof(buf)) {
        return NULL;
    }
    unsigned long long addr = 0;
    if (sscanf(buf, "%llx", &addr) != 1 || addr == 0) {
        return NULL;
    }
    return (void *)(uintptr_t)addr;
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!api) return V3MF_EFAIL;

    /* 依次安装服务、hook_safe 与 patch_bytes，随后失败或崩溃以验证 100% 回滚 */
    api->register_service(FIXTURE_SVC_NAME, &kBadSvcMagic);

    void *target_fn = read_ptr_from_env("V3MF_TEST_TARGET_FN");
    if (target_fn) {
        api->hook_safe(target_fn, bad_pre, NULL, NULL);
    }

    void *patch_buf = read_ptr_from_env("V3MF_TEST_PATCH_BUF");
    if (patch_buf) {
        const uint8_t overwrite[4] = { 0x90, 0x90, 0x90, 0x90 };
        api->patch_bytes(patch_buf, overwrite, sizeof(overwrite));
    }

#if defined(V3MF_FIXTURE_CRASH)
    volatile int *null_ptr = (volatile int *)0;
    *null_ptr = 123; /* 触发真实 0xC0000005 访问违例 */
#endif
    return V3MF_EFAIL;
}

#else /* ---------------- Main test harness ---------------- */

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

#if defined(__GNUC__) || defined(__clang__)
#define NOINLINE __attribute__((noinline))
#else
#define NOINLINE __declspec(noinline)
#endif

static uint64_t g_captured_args[16];
static volatile int g_int_target_calls = 0;

NOINLINE static uint64_t target_int16(
    uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
    uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
    uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11,
    uint64_t a12, uint64_t a13, uint64_t a14, uint64_t a15) {
    g_int_target_calls++;
    g_captured_args[0] = a0;  g_captured_args[1] = a1;  g_captured_args[2] = a2;  g_captured_args[3] = a3;
    g_captured_args[4] = a4;  g_captured_args[5] = a5;  g_captured_args[6] = a6;  g_captured_args[7] = a7;
    g_captured_args[8] = a8;  g_captured_args[9] = a9;  g_captured_args[10] = a10; g_captured_args[11] = a11;
    g_captured_args[12] = a12; g_captured_args[13] = a13; g_captured_args[14] = a14; g_captured_args[15] = a15;
    uint64_t sum = 0;
    for (int i = 0; i < 16; ++i) {
        sum += g_captured_args[i] * (uint64_t)(i + 1);
    }
    return sum + 0x10000ULL;
}

static double g_captured_fp[4];
static volatile int g_fp_target_calls = 0;

NOINLINE static double target_fp4(double d0, double d1, double d2, double d3) {
    g_fp_target_calls++;
    g_captured_fp[0] = d0;
    g_captured_fp[1] = d1;
    g_captured_fp[2] = d2;
    g_captured_fp[3] = d3;
    return d0 * 1.0 + d1 * 2.0 + d2 * 3.0 + d3 * 4.0;
}

static volatile int g_onion_target_calls = 0;
static char g_order_log[128];

static void append_order(const char *tag) {
    size_t cur = strlen(g_order_log);
    if (cur > 0 && cur + 1 < sizeof(g_order_log)) {
        g_order_log[cur++] = '>';
        g_order_log[cur] = '\0';
    }
    size_t rem = sizeof(g_order_log) - 1 - cur;
    strncat(g_order_log, tag, rem);
}

NOINLINE static uint64_t target_onion(uint64_t x, uint64_t y) {
    g_onion_target_calls++;
    append_order("target");
    return x + y;
}

static volatile int g_victim_calls = 0;
NOINLINE static uint64_t target_rollback_victim(uint64_t x) {
    g_victim_calls++;
#if defined(__GNUC__) || defined(__clang__)
    __asm__ volatile("" : "+r"(x) :: "memory");
#endif
    return x + 42ULL;
}

static uint64_t (*volatile g_call_victim)(uint64_t) = &target_rollback_victim;
static volatile int g_inflight_pre_entered = 0;
static volatile int g_inflight_post_ran = 0;
static void crashing_pre_cb(V3MF_HookCall *call) {
    (void)call;
    g_inflight_pre_entered++;
    volatile int *bad = (volatile int *)0;
    *bad = 0xDEAD; /* Faults IN-FLIGHT inside v3mf_safe_enter while trampoline is about to run! */
}
static void crashing_post_cb(V3MF_HookCall *call) {
    (void)call;
    g_inflight_post_ran++;
}
static void reuse_after_crash_pre(V3MF_HookCall *call) {
    call->args[0] += 1000ULL;
}

static uint64_t g_pre_seen_args[16];
static uint64_t g_post_seen_ret = 0;
static void int16_pre(V3MF_HookCall *call) {
    for (int i = 0; i < 16; ++i) {
        g_pre_seen_args[i] = call->args[i];
    }
    call->args[15] += 10ULL; /* 修改第 16 个栈参数，验证能透传到原函数 */
}
static void int16_post(V3MF_HookCall *call) {
    g_post_seen_ret = call->ret;
    call->ret += 5ULL; /* 修改返回值 */
}

static double g_pre_seen_fp[4];
static double g_post_seen_fp_ret = 0.0;
static void fp4_pre(V3MF_HookCall *call) {
    for (int i = 0; i < 4; ++i) {
        g_pre_seen_fp[i] = call->xmm[i].f64;
    }
    call->xmm[3].f64 = 10.5;
}
static void fp4_post(V3MF_HookCall *call) {
    g_post_seen_fp_ret = call->xmm_ret.f64;
    call->xmm_ret.f64 += 0.25;
}

static int g_skip_mode = 0;
static uint64_t g_sub1_post_scratch = 0;
static uint64_t g_sub2_post_scratch = 0;

static void sub1_pre(V3MF_HookCall *call) {
    append_order("pre1");
    call->scratch[0] = 0x1111ULL;
    call->scratch[1] = 0x2222ULL;
    if (g_skip_mode == 1) {
        call->skip_original = 1;
        call->ret = 9999ULL;
    }
}
static void sub1_post(V3MF_HookCall *call) {
    append_order("post1");
    g_sub1_post_scratch = call->scratch[0] ^ call->scratch[1];
}
static void sub2_pre(V3MF_HookCall *call) {
    append_order("pre2");
    call->scratch[0] = 0xAAAAULL;
    call->scratch[1] = 0xBBBBULL;
    if (g_skip_mode == 2) {
        call->skip_original = 1;
        call->ret = 7777ULL;
    }
}
static void sub2_post(V3MF_HookCall *call) {
    append_order("post2");
    g_sub2_post_scratch = call->scratch[0] ^ call->scratch[1];
}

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

static int compile_fixture_dll(const char *flag_macro, const char *out_dll) {
    char cmd[2048];
    snprintf(cmd, sizeof(cmd),
             "python -m ziglang cc -shared -O2 -std=c11 -target x86_64-windows-gnu -Iinclude -D%s "
             "tests\\test_safe_hook_and_rollback.c -o \"%s\"", flag_macro, out_dll);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "%s: compiler launch failed (error=%lu)\n", flag_macro, GetLastError());
        return -1;
    }
    DWORD wait = WaitForSingleObject(pi.hProcess, 60000);
    DWORD code = 1;
    if (wait == WAIT_TIMEOUT) {
        fprintf(stderr, "%s: fixture build timed out after 60s\n", flag_macro);
    } else if (wait != WAIT_OBJECT_0 || !GetExitCodeProcess(pi.hProcess, &code)) {
        fprintf(stderr, "%s: compiler status failed (error=%lu)\n", flag_macro, GetLastError());
    } else if (code != 0) {
        fprintf(stderr, "%s: compiler exited with %lu\n", flag_macro, code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (code == 0) ? 0 : -1;
}

static int run_child_rollback_test(const char *host_dll) {
    SetEnvironmentVariableA("V3MF_ALLOW_HOST", "1");

    static uint8_t patch_victim[4] = { 0x11, 0x22, 0x33, 0x44 };
    char addr_buf[64];
    snprintf(addr_buf, sizeof(addr_buf), "%llx", (unsigned long long)(uintptr_t)&target_rollback_victim);
    SetEnvironmentVariableA("V3MF_TEST_TARGET_FN", addr_buf);
    snprintf(addr_buf, sizeof(addr_buf), "%llx", (unsigned long long)(uintptr_t)patch_victim);
    SetEnvironmentVariableA("V3MF_TEST_PATCH_BUF", addr_buf);

    HMODULE h = LoadLibraryA(host_dll);
    EXPECT(h != NULL, "child: LoadLibraryA(host_dll) succeeded");
    if (!h) return 1;

    v3mf_host_init_sync_fn init_fn = (v3mf_host_init_sync_fn)GetProcAddress(h, "v3mf_host_init_sync");
    v3mf_get_api_fn get_api_fn = (v3mf_get_api_fn)GetProcAddress(h, "v3mf_get_api");
    EXPECT(init_fn != NULL && get_api_fn != NULL, "child: host exports init and get_api");
    if (!init_fn || !get_api_fn) return 1;

    int irc = init_fn();
    EXPECT(irc == V3MF_OK, "child: v3mf_host_init_sync survived crashing/failing plugins");

    const V3MF_API *api = get_api_fn();
    EXPECT(api != NULL, "child: v3mf_get_api returned valid table");
    if (api) {
        V3MF_HookInfo info = {0};
        info.struct_size = sizeof(info);
        EXPECT(V3MF_HAS(api, query_hook) &&
               api->query_hook((const void *)&target_rollback_victim, &info) == V3MF_ENOTFOUND,
               "child: failed hook relinquished ownership");
        EXPECT(V3MF_HAS(api, query_hook) && api->query_hook(patch_victim, &info) == V3MF_ENOTFOUND,
               "child: restored patch relinquished ownership");
        EXPECT(api->get_service("fixture.good.v1") != NULL, "child: good fixture stayed loaded");
        EXPECT(api->get_service("fixture.fail.v1") == NULL, "child: fail fixture service rolled back");
        EXPECT(api->get_service("fixture.crash.v1") == NULL, "child: crash fixture service rolled back");
    }

    EXPECT(g_call_victim(100ULL) == 142ULL, "child: hook_safe from bad/crash plugins rolled back");
    EXPECT(patch_victim[0] == 0x11 && patch_victim[1] == 0x22 &&
           patch_victim[2] == 0x33 && patch_victim[3] == 0x44,
           "child: patch_bytes from bad/crash plugins rolled back");

    if (g_failures > 0) {
        fprintf(stderr, "[child-rollback] FAILED: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("[child-rollback] PASS: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}

static void test_seh_rollback_subprocess(const char *self_exe, const char *host_dll) {
    char tmp_root[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp_root);
    char sandbox[MAX_PATH];
    char plugins_dir[MAX_PATH];
    snprintf(sandbox, sizeof(sandbox), "%sv3mf_seh_%lu", tmp_root, (unsigned long)GetCurrentProcessId());
    snprintf(plugins_dir, sizeof(plugins_dir), "%s\\plugins", sandbox);
    CreateDirectoryA(sandbox, NULL);
    CreateDirectoryA(plugins_dir, NULL);

    char dll_good[MAX_PATH], dll_fail[MAX_PATH], dll_crash[MAX_PATH];
    snprintf(dll_good, sizeof(dll_good), "%s\\01_good.dll", plugins_dir);
    snprintf(dll_fail, sizeof(dll_fail), "%s\\02_fail.dll", plugins_dir);
    snprintf(dll_crash, sizeof(dll_crash), "%s\\03_crash.dll", plugins_dir);

    int c1 = compile_fixture_dll("V3MF_FIXTURE_GOOD", dll_good);
    int c2 = compile_fixture_dll("V3MF_FIXTURE_FAIL", dll_fail);
    int c3 = compile_fixture_dll("V3MF_FIXTURE_CRASH", dll_crash);
    EXPECT(c1 == 0 && c2 == 0 && c3 == 0, "compiled SEH rollback fixture DLLs");

    if (c1 == 0 && c2 == 0 && c3 == 0) {
        SetEnvironmentVariableA("V3MF_FRAMEWORK_DIR", sandbox);
        EXPECT(system("python -B -X utf8 tests/fixture_grants.py rollback") == 0,
               "authorize only the test rollback DLLs");
        SetEnvironmentVariableA("V3MF_HOST_DLL", host_dll);

        char cmd[1024];
        snprintf(cmd, sizeof(cmd), "\"%s\" --child-rollback", self_exe);
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        memset(&pi, 0, sizeof(pi));
        si.cb = sizeof(si);
        BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
        EXPECT(ok == TRUE, "spawned child rollback process");
        if (ok) {
            WaitForSingleObject(pi.hProcess, 30000);
            DWORD code = 999;
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            EXPECT(code == 0, "child SEH rollback process exited 0 without crashing");
        }
        EXPECT(system("python -B -X utf8 tests/fixture_grants.py rollback --cleanup") == 0,
               "handled rollback leaves no pending startup guards");
    }

    DeleteFileA(dll_good);
    DeleteFileA(dll_fail);
    DeleteFileA(dll_crash);
    RemoveDirectoryA(plugins_dir);
    RemoveDirectoryA(sandbox);
}

int main(int argc, char **argv) {
    const char *host_dll = find_host_dll();
    if (!host_dll) {
        printf("SKIP: dist/v3mod_framework.dll not found (set V3MF_HOST_DLL after building src/)\n");
        return 0;
    }

    if (argc > 1 && strcmp(argv[1], "--child-rollback") == 0) {
        return run_child_rollback_test(host_dll);
    }

    SetEnvironmentVariableA("V3MF_ALLOW_HOST", "1");
    SetEnvironmentVariableA("V3MF_USER_DIR", ".local\\isolated_empty_userdir");
    HMODULE h = LoadLibraryA(host_dll);
    EXPECT(h != NULL, "LoadLibraryA(v3mod_framework.dll) succeeded");
    if (!h) {
        return 1;
    }

    v3mf_host_init_sync_fn init_fn = (v3mf_host_init_sync_fn)GetProcAddress(h, "v3mf_host_init_sync");
    v3mf_get_api_fn get_api_fn = (v3mf_get_api_fn)GetProcAddress(h, "v3mf_get_api");
    EXPECT(init_fn != NULL && get_api_fn != NULL, "host exports v3mf_host_init_sync & v3mf_get_api");
    if (!init_fn || !get_api_fn) {
        return 1;
    }

    EXPECT(init_fn() == V3MF_OK, "v3mf_host_init_sync() returned V3MF_OK");
    const V3MF_API *api = get_api_fn();
    EXPECT(api != NULL, "v3mf_get_api() non-null");
    if (!api) {
        return 1;
    }

    /* 1. 测试 16 个整数参数 + 返回值通过 hook_safe Thunk 转发 */
    EXPECT(api->hook_safe((void *)&target_int16, int16_pre, int16_post, NULL) == V3MF_OK,
           "hook_safe on target_int16 succeeded");
    uint64_t r16 = target_int16(10, 20, 30, 40, 50, 60, 70, 80,
                                90, 100, 110, 120, 130, 140, 150, 160);
    EXPECT(g_int_target_calls == 1, "target_int16 called once");
    for (int i = 0; i < 16; ++i) {
        EXPECT(g_pre_seen_args[i] == (uint64_t)((i + 1) * 10), "pre saw exact integer arg");
    }
    EXPECT(g_captured_args[15] == 170ULL, "modified stack arg #15 forwarded to target");
    uint64_t expected_sum = 0;
    for (int i = 0; i < 16; ++i) {
        uint64_t v = (uint64_t)((i + 1) * 10) + ((i == 15) ? 10ULL : 0ULL);
        expected_sum += v * (uint64_t)(i + 1);
    }
    EXPECT(g_post_seen_ret == expected_sum + 0x10000ULL, "post saw exact integer return");
    EXPECT(r16 == expected_sum + 0x10000ULL + 5ULL, "post return rewrite delivered to caller");
    EXPECT(api->unhook((void *)&target_int16) == V3MF_OK, "unhook target_int16 succeeded");

    /* 2. 测试 4 个 double (XMM0..XMM3) 参数 + 浮点返回值 */
    EXPECT(api->hook_safe((void *)&target_fp4, fp4_pre, fp4_post, NULL) == V3MF_OK,
           "hook_safe on target_fp4 succeeded");
    double rfp = target_fp4(1.5, 2.5, 3.5, 4.5);
    EXPECT(g_fp_target_calls == 1, "target_fp4 called once");
    EXPECT(g_pre_seen_fp[0] == 1.5 && g_pre_seen_fp[1] == 2.5 &&
           g_pre_seen_fp[2] == 3.5 && g_pre_seen_fp[3] == 4.5, "pre saw exact XMM0..XMM3");
    EXPECT(g_captured_fp[3] == 10.5, "modified XMM3 forwarded to target");
    double expected_fp = 1.5 * 1.0 + 2.5 * 2.0 + 3.5 * 3.0 + 10.5 * 4.0;
    EXPECT(g_post_seen_fp_ret == expected_fp, "post saw exact XMM0 return");
    EXPECT(rfp == expected_fp + 0.25, "post XMM0 return rewrite delivered to caller");
    EXPECT(api->unhook((void *)&target_fp4) == V3MF_OK, "unhook target_fp4 succeeded");

    /* 3. 测试双订阅者洋葱顺序 + scratch 隔离 + skip_original 短路 */
    EXPECT(api->hook_safe((void *)&target_onion, sub1_pre, sub1_post, NULL) == V3MF_OK, "sub1 hooked");
    EXPECT(api->hook_safe((void *)&target_onion, sub2_pre, sub2_post, NULL) == V3MF_OK, "sub2 hooked");

    g_skip_mode = 0;
    g_order_log[0] = '\0';
    g_onion_target_calls = 0;
    uint64_t ro = target_onion(30ULL, 12ULL);
    EXPECT(ro == 42ULL, "onion original result == 42");
    EXPECT(strcmp(g_order_log, "pre1>pre2>target>post2>post1") == 0, "exact onion order pre1->pre2->target->post2->post1");
    EXPECT(g_sub1_post_scratch == (0x1111ULL ^ 0x2222ULL), "sub1 scratch isolated");
    EXPECT(g_sub2_post_scratch == (0xAAAAULL ^ 0xBBBBULL), "sub2 scratch isolated");

    g_skip_mode = 2;
    g_order_log[0] = '\0';
    g_onion_target_calls = 0;
    uint64_t rs = target_onion(1ULL, 2ULL);
    EXPECT(rs == 7777ULL, "sub2 skip_original returned overridden value");
    EXPECT(g_onion_target_calls == 0, "target bypassed when skip_original=1");
    EXPECT(strcmp(g_order_log, "pre1>pre2>post2>post1") == 0, "skip_original order pre1->pre2->post2->post1");
    EXPECT(api->unhook((void *)&target_onion) == V3MF_OK, "unhook target_onion succeeded");

    /* 4. 在途 hook_pre 内部触发 0xC0000005：验证 trampoline 永不释放 (no MH_RemoveHook UAF) 且可复用 */
    g_inflight_pre_entered = 0;
    g_inflight_post_ran = 0;
    EXPECT(api->hook_safe((void *)&target_rollback_victim, crashing_pre_cb, crashing_post_cb, NULL) == V3MF_OK,
           "installed in-flight crashing hook_pre on target_rollback_victim");
    uint64_t r_inflight = g_call_victim(100ULL);
    EXPECT(g_inflight_pre_entered == 1, "crashing_pre_cb actually entered and faulted");
    EXPECT(r_inflight == 142ULL, "in-flight crashing pre survived via kept trampoline and returned 142");
    EXPECT(g_inflight_post_ran == 0, "post callback of crashing pre was suppressed");
    EXPECT(g_call_victim(58ULL) == 100ULL, "subsequent call runs disabled hook cleanly");
    EXPECT(api->hook_safe((void *)&target_rollback_victim, reuse_after_crash_pre, NULL, NULL) == V3MF_OK,
           "re-hooking same target reuses persistent trampoline slot");
    EXPECT(g_call_victim(58ULL) == 1100ULL, "re-hooked persistent slot works");
    EXPECT(api->unhook((void *)&target_rollback_victim) == V3MF_OK, "unhook reused slot succeeded");

    /* 5. 子进程真实 SEH 0xC0000005 崩溃与回滚测试 */
    test_seh_rollback_subprocess(argv[0], host_dll);

    if (g_failures > 0) {
        fprintf(stderr, "[test_safe_hook_and_rollback] FAILED: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("[test_safe_hook_and_rollback] PASS: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}

#endif /* fixture selector */
