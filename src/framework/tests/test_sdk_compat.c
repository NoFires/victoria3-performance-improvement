/*
 * V3ModFramework SDK & Legacy ABI Compatibility Offline Regression Test
 *
 * SPDX-License-Identifier: MIT
 *
 * Clean-room offline test verifying:
 * 1. Frozen V3MF_API / V3MF_PluginManifest / V3MF_HookCall layouts across API generations.
 * 2. V3MF_HAS() boundary behavior for older hosts exposing a smaller struct_size and NULL slots.
 * 3. Legacy 48-byte V3MF_PluginManifest (without game_builds/dependencies/capabilities) compatibility.
 * 4. Legacy V3NL_PluginInit(void*) entry contract (0 = ok, non-zero = rollback).
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "v3mf.h"
#include "v3mf_testkit.h"

typedef uint32_t (*v3nl_plugin_init_fn)(void *);

typedef struct LegacyManifestV0 {
    uint32_t    struct_size;
    uint32_t    flags;
    uint32_t    min_api_version;
    uint32_t    reserved;
    const char *id;
    const char *version;
    const char *author;
    const char *description;
} LegacyManifestV0;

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

static const char *stub_loader_version(void) { return V3MF_LOADER_SEMVER; }
static int stub_load_mode(void) { return V3MF_MODE_OFFLINE_TESTKIT; }
static uintptr_t stub_image_base(void) { return 0x140000000ULL; }
static size_t stub_image_size(void) { return 0x1000u; }
static const char *stub_game_version(void) { return "release/1.15.3"; }
static const char *stub_game_build_id(void) { return "test-build"; }
static const char *stub_exe_sha256(void) { return ""; }
static uint64_t stub_exe_size(void) { return UINT64_C(0x100000001); }
static int stub_early(void) { return 1; }
static int stub_build_matches(const char *s) { return (s && strcmp(s, "*") == 0) ? 1 : 0; }
static uint32_t stub_main_tid(void) { return 1u; }
static const char *stub_dir(void) { return "C:\\game\\"; }
static const wchar_t *stub_dir_w(void) { return L"C:\\game\\"; }
static void stub_log(int lvl, const char *tag, const char *fmt, ...) {
    (void)lvl; (void)tag; (void)fmt;
}
static int stub_log_level(const char *tag) { (void)tag; return V3MF_LOG_INFO; }
static int stub_print(const char *fmt, ...) { (void)fmt; return 0; }
static int stub_reg_cmd(const char *n, const char *h, v3mf_command_fn fn, void *u) {
    (void)n; (void)h; (void)fn; (void)u; return V3MF_OK;
}
static int stub_unreg_cmd(const char *n) { (void)n; return V3MF_OK; }
static int stub_enum_cmd(v3mf_enum_cmd_fn fn, void *u) { (void)fn; (void)u; return V3MF_OK; }
static int stub_exec(const char *line) { (void)line; return V3MF_OK; }
static int stub_exec_cap(const char *line, v3mf_capture_fn s, void *u) {
    (void)line; (void)s; (void)u; return V3MF_OK;
}
static void *stub_find_str(const char *s) { (void)s; return NULL; }
static void *stub_find_xref(const void *p, int i) { (void)p; (void)i; return NULL; }
static void *stub_fn_start(const void *p) { (void)p; return NULL; }
static int stub_hook_safe(void *t, v3mf_hook_fn pre, v3mf_hook_fn post, void *u) {
    (void)t; (void)pre; (void)post; (void)u; return V3MF_OK;
}
static int stub_hook_raw(void *t, void *d, void **o) {
    (void)t; (void)d; (void)o; return V3MF_OK;
}
static int stub_unhook(void *t) { (void)t; return V3MF_OK; }
static int stub_patch(void *a, const void *d, size_t n) {
    (void)a; (void)d; (void)n; return V3MF_OK;
}
static int stub_frame(v3mf_frame_fn fn, void *u) { (void)fn; (void)u; return V3MF_OK; }
static int stub_event(const char *e, v3mf_event_fn fn, void *u) {
    (void)e; (void)fn; (void)u; return V3MF_OK;
}
static int stub_emit(const char *e, void *d) { (void)e; (void)d; return 0; }
static int stub_reg_svc(const char *n, const void *t) { (void)n; (void)t; return V3MF_OK; }
static int stub_unreg_svc(const char *n) { (void)n; return V3MF_OK; }
static const void *stub_get_svc_from(const char *id, const char *n) { (void)id; (void)n; return NULL; }
static const void *stub_get_svc(const char *n) { (void)n; return NULL; }
static int stub_query_hook(const void *target, V3MF_HookInfo *info) {
    (void)target; (void)info; return V3MF_ENOTFOUND;
}
static int stub_enum_hooks(v3mf_enum_hook_fn fn, void *u) {
    (void)fn; (void)u; return V3MF_OK;
}
static int stub_hook_subscription(const void *target, v3mf_event_fn fn, void *u) {
    (void)target; (void)fn; (void)u; return V3MF_ENOTFOUND;
}

static uint32_t g_v3nl_calls = 0;
static uint32_t legacy_v3nl_ok(void *ctx) {
    if (ctx != NULL) return 1u;
    ++g_v3nl_calls;
    return 0u;
}

static uint32_t legacy_v3nl_fail(void *ctx) {
    (void)ctx;
    return 7u;
}

static V3MF_API make_full_api(void) {
    V3MF_API api;
    memset(&api, 0, sizeof(api));
    api.api_version        = V3MF_API_VERSION;
    api.struct_size        = (uint32_t)sizeof(V3MF_API);
    api.loader_version     = stub_loader_version;
    api.load_mode          = stub_load_mode;
    api.image_base         = stub_image_base;
    api.image_size         = stub_image_size;
    api.game_version       = stub_game_version;
    api.game_build_id      = stub_game_build_id;
    api.build_matches      = stub_build_matches;
    api.main_thread_id     = stub_main_tid;
    api.game_dir_utf8      = stub_dir;
    api.framework_dir_utf8 = stub_dir;
    api.user_dir_utf8      = stub_dir;
    api.plugin_dir_utf8    = stub_dir;
    api.game_dir_w         = stub_dir_w;
    api.framework_dir_w    = stub_dir_w;
    api.log                = stub_log;
    api.log_level          = stub_log_level;
    api.print              = stub_print;
    api.register_command   = stub_reg_cmd;
    api.unregister_command = stub_unreg_cmd;
    api.enum_commands      = stub_enum_cmd;
    api.exec_command       = stub_exec;
    api.exec_capture       = stub_exec_cap;
    api.pattern_scan       = stub_find_str;
    api.find_string        = stub_find_str;
    api.find_xref          = stub_find_xref;
    api.function_start     = stub_fn_start;
    api.hook_safe          = stub_hook_safe;
    api.hook_raw           = stub_hook_raw;
    api.unhook             = stub_unhook;
    api.patch_bytes        = stub_patch;
    api.on_frame           = stub_frame;
    api.off_frame          = stub_frame;
    api.run_on_main        = stub_frame;
    api.on_event           = stub_event;
    api.off_event          = stub_event;
    api.emit_event         = stub_emit;
    api.register_service   = stub_reg_svc;
    api.unregister_service = stub_unreg_svc;
    api.get_service        = stub_get_svc;
    api.query_hook         = stub_query_hook;
    api.enum_hooks         = stub_enum_hooks;
    api.subscribe_hook     = stub_hook_subscription;
    api.unsubscribe_hook   = stub_hook_subscription;
    api.exe_sha256         = stub_exe_sha256;
    api.exe_size           = stub_exe_size;
    api.is_early_init_phase = stub_early;
    api.get_service_from   = stub_get_svc_from;
    return api;
}

static void test_manifest_backcompat(void) {
    EXPECT(sizeof(LegacyManifestV0) == 48, "LegacyManifestV0 must be 48 bytes on x64");
    EXPECT(sizeof(V3MF_PluginManifest) == 72, "V3MF_PluginManifest must stay 72 bytes on x64");
    EXPECT(offsetof(LegacyManifestV0, struct_size) == offsetof(V3MF_PluginManifest, struct_size), "struct_size offset");
    EXPECT(offsetof(LegacyManifestV0, flags) == offsetof(V3MF_PluginManifest, flags), "flags offset");
    EXPECT(offsetof(LegacyManifestV0, min_api_version) == offsetof(V3MF_PluginManifest, min_api_version), "min_api_version offset");
    EXPECT(offsetof(LegacyManifestV0, id) == offsetof(V3MF_PluginManifest, id), "id offset");
    EXPECT(offsetof(LegacyManifestV0, version) == offsetof(V3MF_PluginManifest, version), "version offset");
    EXPECT(offsetof(LegacyManifestV0, author) == offsetof(V3MF_PluginManifest, author), "author offset");
    EXPECT(offsetof(LegacyManifestV0, description) == offsetof(V3MF_PluginManifest, description), "description offset");
    EXPECT(offsetof(V3MF_PluginManifest, game_builds) == 48, "game_builds starts at 48");
    EXPECT(offsetof(V3MF_PluginManifest, dependencies) == 56, "dependencies starts at 56");
    EXPECT(offsetof(V3MF_PluginManifest, capabilities) == 64, "capabilities starts at 64");
}

static void test_api_forward_and_backward_compat(void) {
    V3MF_API full = make_full_api();
    const void *const *ptrs = (const void *const *)((const char *)&full + 8);
    const size_t n_ptrs = (sizeof(V3MF_API) - 8) / sizeof(void *);
    size_t nulls = 0;
    for (size_t i = 0; i < n_ptrs; ++i) {
        if (ptrs[i] == NULL) ++nulls;
    }
    EXPECT(nulls == 0, "all V3MF_API function pointers must be non-NULL");

    /* Simulate older host truncating at register_command, hook_safe, and register_service. */
    V3MF_API truncated = full;
    truncated.struct_size = (uint32_t)offsetof(V3MF_API, register_command);
    EXPECT(V3MF_HAS(&truncated, print), "print present before register_command");
    EXPECT(!V3MF_HAS(&truncated, register_command), "register_command absent on truncated table");
    EXPECT(!V3MF_HAS(&truncated, get_service), "get_service absent on truncated table");

    truncated.struct_size = (uint32_t)offsetof(V3MF_API, hook_safe);
    EXPECT(V3MF_HAS(&truncated, function_start), "function_start present before hook_safe");
    EXPECT(!V3MF_HAS(&truncated, hook_safe), "hook_safe absent on truncated table");
    EXPECT(!V3MF_HAS(&truncated, patch_bytes), "patch_bytes absent on truncated table");

    truncated.struct_size = (uint32_t)offsetof(V3MF_API, get_service);
    EXPECT(V3MF_HAS(&truncated, unregister_service), "unregister_service present before get_service");
    EXPECT(!V3MF_HAS(&truncated, get_service), "get_service absent at exact offset");

    truncated.struct_size = (uint32_t)(offsetof(V3MF_API, get_service) + sizeof(void *) - 1);
    EXPECT(!V3MF_HAS(&truncated, get_service), "get_service absent when partially covered");

    truncated.struct_size = (uint32_t)offsetof(V3MF_API, query_hook);
    EXPECT(V3MF_HAS(&truncated, get_service), "last original v1 slot remains available");
    EXPECT(!V3MF_HAS(&truncated, query_hook), "original v1 host has no observer API");
    truncated.struct_size = (uint32_t)offsetof(V3MF_API, exe_sha256) - 1;
    EXPECT(V3MF_HAS(&truncated, subscribe_hook), "fully covered observer slot available");
    EXPECT(!V3MF_HAS(&truncated, unsubscribe_hook), "partial final observer slot rejected");
    truncated.api_version = 1;
    ++truncated.struct_size;
    EXPECT(V3MF_HAS(&truncated, unsubscribe_hook), "full observer table available on v1");
    EXPECT(!V3MF_HAS(&truncated, exe_sha256), "v1 table ends before first v2 field");
    truncated.api_version = 2;
    truncated.struct_size = (uint32_t)offsetof(V3MF_API, exe_size) - 1;
    EXPECT(!V3MF_HAS(&truncated, exe_sha256), "partial digest slot rejected");
    truncated.struct_size = (uint32_t)offsetof(V3MF_API, is_early_init_phase) - 1;
    EXPECT(!V3MF_HAS(&truncated, exe_size), "partial file size slot rejected");
    truncated.struct_size = (uint32_t)offsetof(V3MF_API, get_service_from) - 1;
    EXPECT(V3MF_HAS(&truncated, exe_size) && truncated.exe_size() > UINT32_MAX, "64-bit file size");
    EXPECT(!V3MF_HAS(&truncated, is_early_init_phase), "partial early phase slot rejected");
    truncated.struct_size = (uint32_t)offsetof(V3MF_API, get_service_from);
    EXPECT(!V3MF_HAS(&truncated, get_service_from), "older v2 host has no provider lookup");
    EXPECT(V3MF_HAS(&full, is_early_init_phase) && full.is_early_init_phase(), "full v2 table available");

    truncated = full;
    truncated.hook_safe = NULL;
    EXPECT(!V3MF_HAS(&truncated, hook_safe), "NULL slot inside struct_size rejected by V3MF_HAS");

    const V3MF_API *mock = v3mf_testkit_open_mock(1);
    EXPECT(mock->api_version == 2u && !mock->is_early_init_phase(), "mock host starts after early init");
    EXPECT(!mock->exe_size() && !mock->exe_sha256()[0], "mock host has no file identity");
    EXPECT(V3MF_HAS(mock, get_service_from), "mock host exposes get_service_from");
    EXPECT(mock->emit_event(V3MF_EVENT_MAIN_READY, NULL) == V3MF_EPERM &&
           mock->emit_event(V3MF_EVENT_SESSION_RESET, NULL) == V3MF_EPERM, "v2 host events are reserved");
    v3mf_testkit_set_early_phase(1);
    EXPECT(mock->is_early_init_phase() == 1, "testkit early_phase toggle on");
    v3mf_testkit_set_early_phase(0);
    EXPECT(mock->is_early_init_phase() == 0, "testkit early_phase toggle off");
    const char *sample_sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    v3mf_testkit_set_exe_sha256(sample_sha);
    EXPECT(strcmp(mock->exe_sha256(), sample_sha) == 0, "testkit exe_sha256 override");
    v3mf_testkit_set_exe_sha256(NULL);
    EXPECT(mock->exe_sha256()[0] == '\0', "testkit exe_sha256 clear");

    /* Built-in reservation & provider-scoped service lookup */
    static const struct { uint32_t struct_size; uint32_t abi_version; } dummy_svc = {8u, 1u};
    EXPECT(mock->register_service(V3MF_VFS_SERVICE, &dummy_svc) == V3MF_EPERM, "v3mf.vfs.v1 reserved");
    EXPECT(mock->register_service(V3MF_GUI_VARS_SERVICE, &dummy_svc) == V3MF_EPERM, "v3mf.gui_vars.v1 reserved");
    EXPECT(mock->register_service(V3MF_GFX_SERVICE, &dummy_svc) == V3MF_EPERM, "v3mf.gfx.v1 reserved");
    EXPECT(mock->register_service(V3MF_MAP_OVERLAY_SERVICE, &dummy_svc) == V3MF_EPERM, "v3mf.map_overlay.v1 reserved");
    EXPECT(mock->register_service(V3MF_TASK_SERVICE, &dummy_svc) == V3MF_EPERM, "v3mf.task.v1 reserved");
    EXPECT(mock->register_service(V3MF_MEMORY_SERVICE, &dummy_svc) == V3MF_EPERM, "v3mf.memory.v1 reserved");
    EXPECT(v3mf_testkit_provide_from("Provider.A", "custom.svc.v1", &dummy_svc) == V3MF_OK, "provide_from registers");
    EXPECT(mock->get_service_from("provider.a", "CUSTOM.SVC.V1") == &dummy_svc, "get_service_from matches provider");
    EXPECT(mock->get_service_from("provider.b", "custom.svc.v1") == NULL, "get_service_from rejects wrong provider");
    EXPECT(v3mf_service_checked_from(mock, "provider.a", "custom.svc.v1", 1u, sizeof(dummy_svc)) == &dummy_svc,
           "v3mf_service_checked_from validates size and version");
    EXPECT(v3mf_testkit_provide_default_services() == V3MF_OK, "default stub services register cleanly");
    EXPECT(v3mf_vfs_get(mock) != NULL && v3mf_gui_vars_get(mock) != NULL &&
           v3mf_gfx_get(mock) != NULL && v3mf_map_overlay_get(mock) != NULL &&
           v3mf_task_get(mock) != NULL && v3mf_memory_get(mock) != NULL,
           "all 6 default stub services pass SDK validators");
    v3mf_testkit_close();
}

static void test_offline_identity(void) {
    wchar_t path[1024];
    char utf8[4096];
    WIN32_FILE_ATTRIBUTE_DATA attr;
    DWORD len = GetModuleFileNameW(NULL, path, 1024);
    int ok = len && len < 1024 && GetFileAttributesExW(path, GetFileExInfoStandard, &attr) &&
             WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, sizeof(utf8), NULL, NULL);
    const V3MF_API *offline = ok ? v3mf_testkit_open_exe(utf8, 1) : NULL;
    EXPECT(offline && offline->exe_size() == (((uint64_t)attr.nFileSizeHigh << 32) | attr.nFileSizeLow),
           "offline identity reports file length, independent of mapped image size");
    EXPECT(offline && !offline->exe_sha256()[0], "offline testkit does not synthesize a digest");
    v3mf_testkit_close();
}

static void test_v3nl_legacy_entry(void) {
    v3nl_plugin_init_fn ok_fn = legacy_v3nl_ok;
    v3nl_plugin_init_fn fail_fn = legacy_v3nl_fail;
    EXPECT(ok_fn(NULL) == 0u && g_v3nl_calls == 1u, "V3NL_PluginInit(NULL) == 0 succeeds");
    EXPECT(fail_fn(NULL) != 0u, "V3NL_PluginInit non-zero signals rollback");
}

int main(void) {
    test_manifest_backcompat();
    test_api_forward_and_backward_compat();
    test_offline_identity();
    test_v3nl_legacy_entry();
    if (g_failures > 0) {
        fprintf(stderr, "[test_sdk_compat] FAILED: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("[test_sdk_compat] PASS: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}
