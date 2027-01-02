/* SPDX-License-Identifier: MIT
 * Offline tests for:
 *   1. Two-phase startup timeout race (main thread enters hooked_peek_message_w while
 *      worker is still in HOST_STARTING, yields without blocking, then binds on next poll
 *      after worker finishes HOST_EARLY, with Local\V3PerfTasksReady_<pid> event coverage).
 *   2. session_host.c fallback provider (service-table precheck, offline fail-closed,
 *      1.15.3 24B signature check, v3mf_hook_raw_add + static out_orig + full rollback,
 *      all 5 reset detours including SEH unwind 'U', and dual MP flag checks).
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "v3mf.h"
#include "v3mf_services.h"

/* Compile real host_core.c state machine without exporting DLL symbols or starting DllMain. */
#undef V3MF_EXPORT
#define V3MF_EXPORT static __attribute__((unused))
static BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) __attribute__((unused));
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-function-type"
#endif
#include "../src/host_core.c"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include "../src/session_host.c"

/* ---- Controlled hooks & stubs for host_core.c + session_host.c ---- */
static HANDLE g_ev_in_starting = NULL;
static HANDLE g_ev_release_starting = NULL;
static int    g_hold_in_starting = 0;
static volatile LONG g_orig_peek_calls = 0;
static volatile LONG g_startup_poll_calls = 0;
static volatile LONG g_plugins_loaded_calls = 0;

static BOOL WINAPI mock_orig_peek_message_w(LPMSG lpMsg, HWND hWnd, UINT wMin, UINT wMax, UINT wRemove) {
    (void)lpMsg; (void)hWnd; (void)wMin; (void)wMax; (void)wRemove;
    InterlockedIncrement(&g_orig_peek_calls);
    return FALSE;
}

/* Hook mock capturing v3mf_hook_raw_add / v3mf_hook_remove calls from both host_core and session_host. */
typedef struct RawHookRec {
    int    active;
    void  *target;
    void  *detour;
    void **out_orig;
    void  *fake_orig;
} RawHookRec;

static RawHookRec g_raw_hooks[16];
static uint32_t   g_raw_add_calls = 0;
static uint32_t   g_raw_remove_calls = 0;
static int        g_raw_fail_at_index = -1;
static void      *g_raw_fake_origs[5];

MH_STATUS WINAPI MH_Initialize(VOID) { return MH_OK; }
const char *WINAPI MH_StatusToString(MH_STATUS status) { (void)status; return "OK"; }

int v3mf_hook_subsystem_init(v3mf_owner_swap_fn owner_swap, v3mf_hook_fault_fn fault_cb,
                             int (*running)(HMODULE)) {
    (void)owner_swap; (void)fault_cb; (void)running;
    return V3MF_OK;
}
int v3mf_hook_safe_add(HMODULE owner, void *target, v3mf_hook_fn pre, v3mf_hook_fn post, void *user) {
    (void)owner; (void)target; (void)pre; (void)post; (void)user;
    return V3MF_OK;
}
int v3mf_hook_raw_add(HMODULE owner, void *target, void *detour, void **out_original) {
    (void)owner;
    ++g_raw_add_calls;
    if (g_raw_fail_at_index >= 0 && (int)(g_raw_add_calls - 1u) == g_raw_fail_at_index) {
        return V3MF_EHOOK_CONFLICT;
    }
    for (uint32_t i = 0; i < 16u; ++i) {
        if (!g_raw_hooks[i].active) {
            g_raw_hooks[i].active = 1;
            g_raw_hooks[i].target = target;
            g_raw_hooks[i].detour = detour;
            g_raw_hooks[i].out_orig = out_original;
            uint32_t idx = g_raw_add_calls - 1u;
            g_raw_hooks[i].fake_orig = (idx < 5u && g_raw_fake_origs[idx]) ? g_raw_fake_origs[idx] : target;
            if (out_original) *out_original = g_raw_hooks[i].fake_orig;
            return V3MF_OK;
        }
    }
    return V3MF_EQUOTA;
}
int v3mf_hook_remove(HMODULE owner, void *target) {
    (void)owner;
    ++g_raw_remove_calls;
    for (uint32_t i = 0; i < 16u; ++i) {
        if (g_raw_hooks[i].active && g_raw_hooks[i].target == target) {
            g_raw_hooks[i].active = 0;
            return V3MF_OK;
        }
    }
    return V3MF_ENOTFOUND;
}
int v3mf_patch_bytes_apply(HMODULE owner, void *addr, const void *data, size_t len) {
    (void)owner; (void)addr; (void)data; (void)len;
    return V3MF_OK;
}
void v3mf_hook_rollback_owner(HMODULE owner) { (void)owner; }
int v3_hook_query(const void *target, V3MF_HookInfo *info) { (void)target; (void)info; return V3MF_ENOTFOUND; }
int v3_hook_enum(v3mf_enum_hook_fn fn, void *user) { (void)fn; (void)user; return 0; }

int v3mf_pe_inspect_file(const wchar_t *path, V3mfPeInspectResult *out) {
    (void)path;
    if (out) memset(out, 0, sizeof(*out));
    return -1;
}
void v3mf_pe_inspect_close(V3mfPeInspectResult *res) { (void)res; }
void v3mf_sha256_bytes(const void *data, size_t len, char out_hex[65]) {
    (void)data; (void)len;
    if (out_hex) out_hex[0] = '\0';
}
int v3mf_sha256_file_w(const wchar_t *path, uint64_t *out_size, char out_hex[65]) {
    (void)path;
    if (out_size) *out_size = 0;
    if (out_hex) out_hex[0] = '\0';
    return 0;
}
void *v3mf_img_pattern_scan(uintptr_t image_base, size_t image_size, const char *ida_pattern) {
    (void)image_base; (void)image_size; (void)ida_pattern;
    return NULL;
}
void *v3mf_img_find_string(uintptr_t image_base, size_t image_size, const char *exact_ascii) {
    (void)image_base; (void)image_size; (void)exact_ascii;
    return NULL;
}
void *v3mf_img_find_xref(uintptr_t image_base, size_t image_size, const void *target, int index) {
    (void)image_base; (void)image_size; (void)target; (void)index;
    return NULL;
}
void *v3mf_img_function_start(uintptr_t image_base, size_t image_size, const void *code_addr) {
    (void)image_base; (void)image_size; (void)code_addr;
    return NULL;
}
int v3mf_img_build_info(uintptr_t image_base, size_t image_size, uint32_t *out_timestamp, uint32_t *out_size_of_image) {
    (void)image_base; (void)image_size;
    if (out_timestamp) *out_timestamp = 0;
    if (out_size_of_image) *out_size_of_image = 0;
    return 0;
}

void v3mf_policy_key(V3mfPolicy *policy, const wchar_t *file) { (void)policy; (void)file; }
const char *v3mf_policy_check(V3mfPolicy *policy, const wchar_t *dir, const char *source,
                              const char *id, const char *sha, const char *build) {
    (void)policy; (void)dir; (void)source; (void)id; (void)sha; (void)build;
    return NULL;
}
HANDLE v3mf_policy_begin(const wchar_t *dir, const char *key, const char *sha) {
    (void)dir; (void)key; (void)sha;
    return NULL;
}
void v3mf_policy_end(HANDLE guard) { (void)guard; }
int v3mf_policy_fault(const wchar_t *dir, const char *key, const char *sha,
                      const char *stage, uint32_t code) {
    (void)dir; (void)key; (void)sha; (void)stage; (void)code;
    return 1;
}

void v3mf_startup_init(const V3MF_API *api, StartupOwner caller, const char *ini, size_t len,
                       int content_default) {
    (void)api; (void)caller; (void)ini; (void)len; (void)content_default;
    if (g_hold_in_starting && g_ev_in_starting && g_ev_release_starting) {
        g_hold_in_starting = 0;
        SetEvent(g_ev_in_starting);
        assert(WaitForSingleObject(g_ev_release_starting, 5000) == WAIT_OBJECT_0);
    }
}
void v3mf_startup_poll(StartupDeliver deliver) {
    (void)deliver;
    InterlockedIncrement(&g_startup_poll_calls);
}
void v3mf_startup_cancel(HMODULE owner) { (void)owner; }
int v3mf_startup_reserved(const char *name) { (void)name; return 0; }
const V3MF_Content *v3mf_content_service(void) { return NULL; }

void v3mf_lifecycle_start(const V3MF_API *api, V3mfDeliverEvent deliver) { (void)api; (void)deliver; }
void v3mf_lifecycle_drain(void) {}
void v3mf_lifecycle_stop(void) {}
int v3mf_lifecycle_reserved(const char *name) { (void)name; return 0; }
const V3MF_Lifecycle *v3mf_lifecycle_service(void) { return NULL; }

void v3mf_script_start(const V3MF_API *api, ScriptOwner owner, ScriptSwap swap, ScriptFault fault) {
    (void)api; (void)owner; (void)swap; (void)fault;
}
void v3mf_script_publish(void) {}
void v3mf_script_disable(HMODULE owner) { (void)owner; }
int v3mf_script_busy(void) { return 0; }
int v3mf_script_at(const V3MF_ScriptScope *scope, const char *text, int *result, char *err, size_t cap) {
    (void)scope; (void)text; (void)result; (void)err; (void)cap;
    return V3MF_EPERM;
}
const V3MF_Script *v3mf_script_service(void) { return NULL; }

void v3mf_gui_start(const V3MF_API *api, GuiOwner owner, GuiSwap swap, GuiFault fault) {
    (void)api; (void)owner; (void)swap; (void)fault;
}
void v3mf_gui_publish(void) {}
void v3mf_gui_disable(HMODULE owner) { (void)owner; }
int v3mf_gui_busy(void) { return 0; }
const V3MF_Gui *v3mf_gui_service(void) { return NULL; }

void v3mf_data_start(const V3MF_API *api, DataAccess permitted) { (void)api; (void)permitted; }
const V3MF_Data *v3mf_data_service(void) { return NULL; }

void v3mf_objects_start(const V3MF_API *api, ObjectLifetime live, ObjectScript run) {
    (void)api; (void)live; (void)run;
}
const V3MF_Objects *v3mf_objects_service(void) { return NULL; }

int v3mf_config_menu_enabled(const char *ini, size_t length, int third_party) {
    (void)ini; (void)length; (void)third_party;
    return 0;
}
void v3mf_config_start(const V3MF_API *api, ConfigCaller c, ConfigNotify n, ConfigBusy b,
                       const char *ini, size_t len, int tp) {
    (void)api; (void)c; (void)n; (void)b; (void)ini; (void)len; (void)tp;
}
void v3mf_config_track(HMODULE m, const char *a, const char *b, const char *c, const char *d,
                       const char (*e)[128], int f, const char *g, const char *h) {
    (void)m; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h;
}
void v3mf_config_status(const char *id, const char *reason, const char *blocked_by) {
    (void)id; (void)reason; (void)blocked_by;
}
void v3mf_config_disable(HMODULE owner) { (void)owner; }
void v3mf_config_publish(void) {}
void v3mf_config_frame(void) {}
const V3MF_Config *v3mf_config_service(void) { return NULL; }

/* ---- Part A: HOST_STARTING early-timeout & late main-thread binding test ---- */
static void on_plugins_loaded_cb(const char *event_name, void *data, void *user) {
    (void)data; (void)user;
    assert(!strcmp(event_name, V3MF_EVENT_PLUGINS_LOADED));
    assert(GetCurrentThreadId() == g_main_thread_id);
    InterlockedIncrement(&g_plugins_loaded_calls);
}

typedef struct EarlyWorkerArgs {
    HANDLE tasks_ready_event;
    int    rc;
} EarlyWorkerArgs;

static DWORD WINAPI early_init_worker(void *param) {
    EarlyWorkerArgs *args = (EarlyWorkerArgs *)param;
    args->rc = v3mf_host_init_early_sync();
    SetEvent(args->tasks_ready_event);
    return 0;
}

static void test_host_starting_early_timeout(void) {
    wchar_t tmp_root[MAX_PATH], fw_dir[MAX_PATH], user_dir[MAX_PATH], log_path[MAX_PATH], rep_path[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp_root);
    assert(n > 0 && n < MAX_PATH);
    swprintf(fw_dir, MAX_PATH, L"%lsv3mf-early-%lu-%llu",
             tmp_root, (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    swprintf(user_dir, MAX_PATH, L"%ls\\user", fw_dir);
    assert(CreateDirectoryW(fw_dir, NULL) && CreateDirectoryW(user_dir, NULL));
    SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", fw_dir);
    SetEnvironmentVariableW(L"V3MF_USER_DIR", user_dir);

    g_self_module = GetModuleHandleW(NULL);
    g_orig_peek_message_w = mock_orig_peek_message_w;
    g_ev_in_starting = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_ev_release_starting = CreateEventW(NULL, TRUE, FALSE, NULL);
    assert(g_ev_in_starting && g_ev_release_starting);
    g_hold_in_starting = 1;

    /* Mirror bootstrap Local\V3PerfTasksReady_<pid> named event timeout & signal flow. */
    wchar_t ev_name[96];
    swprintf(ev_name, 96, L"Local\\V3PerfTasksReady_%lu", (unsigned long)GetCurrentProcessId());
    HANDLE tasks_ready = CreateEventW(NULL, TRUE, FALSE, ev_name);
    assert(tasks_ready != NULL);

    /* Register listener on main-thread event table before finish_host(). */
    g_events[0].in_use = 1;
    g_events[0].owner = g_self_module;
    strcpy(g_events[0].name, V3MF_EVENT_PLUGINS_LOADED);
    g_events[0].fn = on_plugins_loaded_cb;

    EarlyWorkerArgs wargs = { tasks_ready, V3MF_EFAIL };
    HANDLE worker = CreateThread(NULL, 0, early_init_worker, &wargs, 0, NULL);
    assert(worker != NULL);

    /* Wait until worker is guaranteed inside prepare_host(1) with g_phase == HOST_STARTING. */
    assert(WaitForSingleObject(g_ev_in_starting, 5000) == WAIT_OBJECT_0);
    assert(g_phase == HOST_STARTING);
    assert(api_is_early_init_phase() == 1);

    /* Simulate 5000ms tasks-ready barrier timeout before early init completes. */
    assert(WaitForSingleObject(tasks_ready, 15) == WAIT_TIMEOUT);

    /* Main thread enters hooked_peek_message_w prematurely during HOST_STARTING. */
    MSG msg;
    memset(&msg, 0, sizeof(msg));
    assert(hooked_peek_message_w(&msg, NULL, 0, 0, PM_NOREMOVE) == FALSE);
    assert(hooked_peek_message_w(&msg, NULL, 0, 0, PM_NOREMOVE) == FALSE);
    assert(g_orig_peek_calls == 2);
    assert(g_phase == HOST_STARTING);
    assert(g_main_thread_id == 0);
    assert(g_initialized == 0);
    assert(g_startup_poll_calls == 0);
    assert(g_plugins_loaded_calls == 0);
    assert(v3mf_host_init_sync() == V3MF_EBUSY);

    /* Release worker to finish early init and transition HOST_STARTING -> HOST_EARLY. */
    SetEvent(g_ev_release_starting);
    assert(WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0);
    CloseHandle(worker);
    assert(wargs.rc == V3MF_OK);
    assert(g_phase == HOST_EARLY);
    assert(WaitForSingleObject(tasks_ready, 0) == WAIT_OBJECT_0);
    assert(api_is_early_init_phase() == 1);
    /* Non-poll legacy sync still refuses to hijack a pending early start. */
    assert(v3mf_host_init_sync() == V3MF_EBUSY);
    assert(g_phase == HOST_EARLY);

    /* Next main-thread PeekMessageW completes binding HOST_EARLY -> HOST_BINDING -> HOST_READY. */
    assert(hooked_peek_message_w(&msg, NULL, 0, 0, PM_NOREMOVE) == FALSE);
    assert(g_orig_peek_calls == 3);
    assert(g_phase == HOST_READY);
    assert(g_main_thread_id == GetCurrentThreadId());
    assert(g_initialized == 1);
    assert(api_is_early_init_phase() == 0);
    assert(g_startup_poll_calls == 1);
    assert(g_plugins_loaded_calls == 1);

    /* Subsequent polls and sync calls are idempotent (never replay startup or plugins_loaded). */
    assert(hooked_peek_message_w(&msg, NULL, 0, 0, PM_NOREMOVE) == FALSE);
    assert(v3mf_host_init_sync() == V3MF_OK);
    assert(g_startup_poll_calls == 1);
    assert(g_plugins_loaded_calls == 1);

    /* Close log handle before deleting temporary directory. */
    EnterCriticalSection(&g_log_cs);
    v3mf_host_log_close();
    LeaveCriticalSection(&g_log_cs);

    CloseHandle(tasks_ready);
    CloseHandle(g_ev_in_starting);
    CloseHandle(g_ev_release_starting);
    swprintf(log_path, MAX_PATH, L"%ls\\v3mf.log", fw_dir);
    swprintf(rep_path, MAX_PATH, L"%ls\\plugins.last.tsv", fw_dir);
    DeleteFileW(log_path);
    DeleteFileW(rep_path);
    RemoveDirectoryW(user_dir);
    RemoveDirectoryW(fw_dir);
    SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", NULL);
    SetEnvironmentVariableW(L"V3MF_USER_DIR", NULL);
}

/* ---- Part B: session_host.c fallback & rollback unit tests ---- */
static uint8_t *g_sh_image = NULL;
static int      g_sh_mode = V3MF_MODE_STANDALONE_PROXY;
static const V3PerfSessionV1 *g_pub_session = NULL;
static const V3PerfGuiV1     *g_pub_gui = NULL;
static const V3PerfGameV1    *g_pub_game = NULL;
static const char            *g_pub_fail_name = NULL;

typedef struct ResetLog {
    uint32_t reason;
    uint64_t gen;
} ResetLog;

static ResetLog g_reset_logs[16];
static uint32_t g_reset_count = 0;
static int      g_load_ret = 1;
static int      g_load_throw = 0;
static int      g_hotjoin_throw = 0;
static int      g_orig_called[5];

static uintptr_t sh_test_base(void) { return (uintptr_t)g_sh_image; }
static size_t    sh_test_size(void) { return SH_IMAGE_SIZE; }
static int       sh_test_mode(void) { return g_sh_mode; }
static const char *sh_test_ver(void) { return "release/1.15.3"; }
static const char *sh_test_bid(void) { return "6b0d428d-612f000"; }
static void      sh_test_log(int lvl, const char *tag, const char *fmt, ...) {
    (void)lvl; (void)tag; (void)fmt;
}

static const void *sh_test_get_service(const char *name) {
    if (!name) return NULL;
    if (!strcmp(name, V3PERF_SESSION_SERVICE)) return g_pub_session;
    if (!strcmp(name, V3PERF_GUI_SERVICE)) return g_pub_gui;
    if (!strcmp(name, V3PERF_GAME_SERVICE)) return g_pub_game;
    return NULL;
}

static int sh_test_publish(const char *name, const void *table) {
    if (g_pub_fail_name && !strcmp(name, g_pub_fail_name)) return V3MF_EQUOTA;
    if (!strcmp(name, V3PERF_SESSION_SERVICE)) { g_pub_session = (const V3PerfSessionV1 *)table; return V3MF_OK; }
    if (!strcmp(name, V3PERF_GUI_SERVICE)) { g_pub_gui = (const V3PerfGuiV1 *)table; return V3MF_OK; }
    if (!strcmp(name, V3PERF_GAME_SERVICE)) { g_pub_game = (const V3PerfGameV1 *)table; return V3MF_OK; }
    return V3MF_EARG;
}

static int sh_test_post(const char *name, const void *payload, size_t size) {
    assert(!strcmp(name, V3MF_EVENT_SESSION_RESET));
    assert(payload && size == sizeof(V3SessionResetEventV1));
    const V3SessionResetEventV1 *ev = (const V3SessionResetEventV1 *)payload;
    assert(ev->struct_size == sizeof(*ev));
    assert(g_reset_count < 16u);
    g_reset_logs[g_reset_count].reason = ev->reason;
    g_reset_logs[g_reset_count].gen = ev->session_gen;
    ++g_reset_count;
    return V3MF_OK;
}

static void WINAPI fake_orig_destroyed(void) { ++g_orig_called[0]; }
static void WINAPI fake_orig_initialized(void) { ++g_orig_called[1]; }
static unsigned char WINAPI fake_orig_load(void *mgr, const void *path, void *cb) {
    (void)mgr; (void)path; (void)cb;
    ++g_orig_called[2];
    if (g_load_throw) RaiseException(0xE0012340u, 0, 0, NULL);
    return (unsigned char)g_load_ret;
}
static void WINAPI fake_orig_resync(void *cmd) { (void)cmd; ++g_orig_called[3]; }
static void WINAPI fake_orig_hotjoin(void *cmd) {
    (void)cmd;
    ++g_orig_called[4];
    if (g_hotjoin_throw) RaiseException(0xE0012341u, 0, 0, NULL);
}

static uint64_t ext_gen(void) { return 77u; }
static uint8_t  ext_flag(void) { return 0u; }
static int      ext_sp(void) { return 1; }
static void     ext_dirty(void) {}
static uint64_t ext_epoch(void) { return 5u; }

static void reset_sh_harness(void) {
    v3mf_session_host_stop();
    g_pub_session = NULL;
    g_pub_gui = NULL;
    g_pub_game = NULL;
    g_pub_fail_name = NULL;
    memset(g_raw_hooks, 0, sizeof(g_raw_hooks));
    g_raw_add_calls = 0;
    g_raw_remove_calls = 0;
    g_raw_fail_at_index = -1;
    g_reset_count = 0;
    memset(g_orig_called, 0, sizeof(g_orig_called));
    InterlockedExchange64(&g_sh_session_gen, 1);
    InterlockedExchange64(&g_sh_gui_dirty_epoch, 0);
    InterlockedExchange64(&g_sh_vfs_neg_epoch, 0);
}

static void test_session_host_fallback(void) {
    g_sh_image = (uint8_t *)calloc(1u, SH_IMAGE_SIZE);
    assert(g_sh_image != NULL);
    for (uint32_t i = 0; i < SH_HOOK_COUNT; ++i) {
        memcpy(g_sh_image + sh_sites[i].rva, sh_sites[i].bytes, sizeof(sh_sites[i].bytes));
    }
    g_raw_fake_origs[0] = (void *)&fake_orig_destroyed;
    g_raw_fake_origs[1] = (void *)&fake_orig_initialized;
    g_raw_fake_origs[2] = (void *)&fake_orig_load;
    g_raw_fake_origs[3] = (void *)&fake_orig_resync;
    g_raw_fake_origs[4] = (void *)&fake_orig_hotjoin;

    V3MF_API sapi;
    memset(&sapi, 0, sizeof(sapi));
    sapi.struct_size = (uint32_t)sizeof(sapi);
    sapi.image_base = sh_test_base;
    sapi.image_size = sh_test_size;
    sapi.load_mode = sh_test_mode;
    sapi.game_version = sh_test_ver;
    sapi.game_build_id = sh_test_bid;
    sapi.log = sh_test_log;
    sapi.get_service = sh_test_get_service;

    /* 1. If V3TaskQueue already published v3perf.{session,gui,game}.v1, install 0 hooks and do not overwrite. */
    reset_sh_harness();
    static const V3PerfSessionV1 ext_s = { sizeof(V3PerfSessionV1), 1u, ext_gen, ext_flag, ext_flag, ext_sp };
    static const V3PerfGuiV1     ext_g = { sizeof(V3PerfGuiV1), 1u, ext_dirty, ext_epoch };
    static const V3PerfGameV1    ext_m = { sizeof(V3PerfGameV1), 1u, &ext_s, &ext_g, ext_dirty };
    g_pub_session = &ext_s;
    g_pub_gui = &ext_g;
    g_pub_game = &ext_m;
    assert(v3mf_session_host_start(&sapi, sh_test_publish, sh_test_post) == V3MF_OK);
    assert(g_raw_add_calls == 0u && !v3mf_session_host_active() && !v3mf_session_host_hooks_installed());
    assert(g_pub_session == &ext_s && g_pub_gui == &ext_g && g_pub_game == &ext_m);

    /* 1b. Invalid external session table must not be overwritten and must prevent spliced v3perf.game.v1. */
    reset_sh_harness();
    static const V3PerfSessionV1 bad_ext_s = { sizeof(V3PerfSessionV1), 99u, ext_gen, ext_flag, ext_flag, ext_sp };
    g_pub_session = &bad_ext_s;
    assert(v3mf_session_host_start(&sapi, sh_test_publish, sh_test_post) == V3MF_OK);
    assert(g_raw_add_calls == 0u && !v3mf_session_host_hooks_installed());
    assert(g_pub_session == &bad_ext_s && g_pub_gui != NULL && g_pub_game == NULL);

    /* 1c. First publish failure (v3perf.session.v1) rolls back all 5 hooks cleanly. */
    reset_sh_harness();
    g_sh_mode = V3MF_MODE_STANDALONE_PROXY;
    g_pub_fail_name = V3PERF_SESSION_SERVICE;
    assert(v3mf_session_host_start(&sapi, sh_test_publish, sh_test_post) == V3MF_EQUOTA);
    assert(g_raw_add_calls == 5u && g_raw_remove_calls == 5u);
    assert(!v3mf_session_host_active() && !v3mf_session_host_hooks_installed());
    assert(g_pub_session == NULL && g_pub_gui == NULL && g_pub_game == NULL);

    /* 1d. Partial publish failure after v3perf.session.v1 succeeded keeps session hooks consistent. */
    reset_sh_harness();
    g_sh_mode = V3MF_MODE_STANDALONE_PROXY;
    g_pub_fail_name = V3PERF_GAME_SERVICE;
    assert(v3mf_session_host_start(&sapi, sh_test_publish, sh_test_post) == V3MF_EQUOTA);
    assert(g_pub_session != NULL && g_pub_gui != NULL && g_pub_game == NULL);
    assert(v3mf_session_host_active() == 1 && v3mf_session_host_hooks_installed() == 1);
    assert(g_pub_session->is_singleplayer() == 1);

    /* 2. Offline testkit mode installs 0 hooks and fails closed with is_singleplayer() == 0. */
    reset_sh_harness();
    g_sh_mode = V3MF_MODE_OFFLINE_TESTKIT;
    assert(v3mf_session_host_start(&sapi, sh_test_publish, sh_test_post) == V3MF_OK);
    assert(g_raw_add_calls == 0u && v3mf_session_host_active() == 1 && !v3mf_session_host_hooks_installed());
    assert(v3perf_session_get(&sapi) != NULL && v3perf_gui_get(&sapi) != NULL && v3perf_game_get(&sapi) != NULL);
    assert(g_pub_session->session_gen() == 1u);
    assert(g_pub_session->mp_role() == UINT8_MAX && g_pub_session->mp_flag_alt() == UINT8_MAX);
    assert(g_pub_session->is_singleplayer() == 0);
    g_pub_gui->mark_gui_dirty();
    assert(g_pub_gui->gui_dirty_epoch() == 1u);
    g_pub_game->invalidate_vfs_neg_cache();

    /* 3. Tampered 24B signature installs 0 hooks and fails closed. */
    reset_sh_harness();
    g_sh_mode = V3MF_MODE_STANDALONE_PROXY;
    g_sh_image[sh_sites[2].rva] ^= 0xFFu;
    assert(v3mf_session_host_start(&sapi, sh_test_publish, sh_test_post) == V3MF_OK);
    assert(g_raw_add_calls == 0u && !v3mf_session_host_hooks_installed());
    assert(g_pub_session->is_singleplayer() == 0);
    g_sh_image[sh_sites[2].rva] ^= 0xFFu;

    /* 4. Hook conflict on 3rd site rolls back sites 0..1 completely and fails closed. */
    reset_sh_harness();
    g_raw_fail_at_index = 2;
    assert(v3mf_session_host_start(&sapi, sh_test_publish, sh_test_post) == V3MF_OK);
    assert(g_raw_add_calls == 3u && g_raw_remove_calls == 2u);
    assert(!v3mf_session_host_hooks_installed());
    assert(g_pub_session->is_singleplayer() == 0);
    for (uint32_t i = 0; i < 16u; ++i) assert(!g_raw_hooks[i].active);

    /* 5. Full standalone 1.15.3 activation: 5 raw hooks with static out_orig + dual MP + detours + SEH unwind. */
    reset_sh_harness();
    assert(v3mf_session_host_start(&sapi, sh_test_publish, sh_test_post) == V3MF_OK);
    assert(g_raw_add_calls == 5u && v3mf_session_host_active() == 1 && v3mf_session_host_hooks_installed() == 1);
    for (uint32_t i = 0; i < SH_HOOK_COUNT; ++i) {
        assert(g_raw_hooks[i].active && g_raw_hooks[i].out_orig == &g_sh_orig_slots[i]);
    }

    /* Dual MP check on 0x5c9d578 and 0x5c9d6d0 (32-bit nonzero). */
    assert(g_pub_session->is_singleplayer() == 1);
    g_sh_image[SH_RVA_MP_ROLE] = 2u;
    assert(g_pub_session->mp_role() == 2u && g_pub_session->is_singleplayer() == 0);
    g_sh_image[SH_RVA_MP_ROLE] = 0u;
    *(uint32_t *)(g_sh_image + SH_RVA_MP_ALT) = 0x00100000u;
    assert(g_pub_session->mp_flag_alt() == 1u && g_pub_session->is_singleplayer() == 0);
    *(uint32_t *)(g_sh_image + SH_RVA_MP_ALT) = 0u;
    assert(g_pub_session->is_singleplayer() == 1);

    /* Exercise all 5 reset detours including load failure and SEH unwind ('U'). */
    sh_on_destroyed();
    sh_on_initialized();
    g_load_ret = 1;
    g_load_throw = 0;
    assert(sh_on_load(NULL, NULL, NULL) == 1u);
    g_load_ret = 0;
    assert(sh_on_load(NULL, NULL, NULL) == 0u);
    sh_on_resync(NULL);
    g_hotjoin_throw = 0;
    sh_on_hotjoin(NULL);

#if defined(_MSC_VER) || defined(__clang__)
    g_load_throw = 1;
    __try { sh_on_load(NULL, NULL, NULL); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_load_throw = 0;

    g_hotjoin_throw = 1;
    __try { sh_on_hotjoin(NULL); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_hotjoin_throw = 0;
#endif

    static const uint32_t expected_reasons[] = {
        'D', 'I', 'L', 'l', 'L', 'F', 'R', 'H', 'h'
#if defined(_MSC_VER) || defined(__clang__)
        , 'L', 'U', 'H', 'U'
#endif
    };
    const uint32_t expected_n = (uint32_t)(sizeof(expected_reasons) / sizeof(expected_reasons[0]));
    assert(g_reset_count == expected_n);
    for (uint32_t i = 0; i < expected_n; ++i) {
        assert(g_reset_logs[i].reason == expected_reasons[i]);
        assert(g_reset_logs[i].gen == (uint64_t)(i + 2u));
    }
    assert(g_pub_session->session_gen() == (uint64_t)(expected_n + 1u));
    assert(g_orig_called[0] == 1 && g_orig_called[1] == 1 && g_orig_called[3] == 1);

    /* Stop unhooks all 5 sites and silences further posts. */
    v3mf_session_host_stop();
    assert(g_raw_remove_calls == 5u && !v3mf_session_host_hooks_installed() && !v3mf_session_host_active());
    assert(g_pub_session->is_singleplayer() == 0);
    uint32_t count_before = g_reset_count;
    sh_on_destroyed();
    assert(g_reset_count == count_before);

    free(g_sh_image);
    g_sh_image = NULL;
}

int main(void) {
    test_host_starting_early_timeout();
    test_session_host_fallback();
    puts("[early_timeout] PASS: HOST_STARTING timeout/bind race and session_host fallback/rollback");
    return 0;
}
