/*
 * V3ModFramework Test 1: ABI Layout Stability & Header-Only SDK Security Helpers
 *
 * SPDX-License-Identifier: MIT
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "v3mf.h"
#include "v3mf_ini.h"
#include "v3mf_safe.h"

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

static void dummy_log(int level, const char *tag, const char *fmt, ...) {
    (void)level;
    (void)tag;
    (void)fmt;
}

typedef struct IniRecord {
    char section[64];
    char key[64];
    char value[128];
} IniRecord;

typedef struct IniCollectCtx {
    IniRecord items[16];
    int       count;
} IniCollectCtx;

static void collect_ini_cb(const char *sec, const char *key, const char *val, void *user) {
    IniCollectCtx *ctx = (IniCollectCtx *)user;
    if (!ctx || ctx->count >= 16) {
        return;
    }
    IniRecord *r = &ctx->items[ctx->count++];
    snprintf(r->section, sizeof(r->section), "%s", sec ? sec : "");
    snprintf(r->key, sizeof(r->key), "%s", key ? key : "");
    snprintf(r->value, sizeof(r->value), "%s", val ? val : "");
}

static void test_abi_layout(void) {
    EXPECT(sizeof(V3MF_Xmm) == 16, "V3MF_Xmm size must be 16");
    EXPECT(offsetof(V3MF_HookCall, args) == 0x00, "V3MF_HookCall.args offset == 0x00");
    EXPECT(offsetof(V3MF_HookCall, xmm) == 0x80, "V3MF_HookCall.xmm offset == 0x80");
    EXPECT(offsetof(V3MF_HookCall, ret) == 0xC0, "V3MF_HookCall.ret offset == 0xC0");
    EXPECT(offsetof(V3MF_HookCall, skip_original) == 0xC8, "V3MF_HookCall.skip_original offset == 0xC8");
    EXPECT(offsetof(V3MF_HookCall, reserved_pad) == 0xCC, "V3MF_HookCall.reserved_pad offset == 0xCC");
    EXPECT(offsetof(V3MF_HookCall, xmm_ret) == 0xD0, "V3MF_HookCall.xmm_ret offset == 0xD0");
    EXPECT(offsetof(V3MF_HookCall, user) == 0xE0, "V3MF_HookCall.user offset == 0xE0");
    EXPECT(offsetof(V3MF_HookCall, target) == 0xE8, "V3MF_HookCall.target offset == 0xE8");
    EXPECT(offsetof(V3MF_HookCall, original) == 0xF0, "V3MF_HookCall.original offset == 0xF0");
    EXPECT(offsetof(V3MF_HookCall, return_address) == 0xF8, "V3MF_HookCall.return_address offset == 0xF8");
    EXPECT(offsetof(V3MF_HookCall, scratch) == 0x100, "V3MF_HookCall.scratch offset == 0x100");
    EXPECT(sizeof(V3MF_HookCall) == 0x110, "V3MF_HookCall total size == 0x110");

    EXPECT(offsetof(V3MF_PluginManifest, struct_size) == 0, "manifest.struct_size at 0");
    EXPECT(offsetof(V3MF_PluginManifest, flags) == 4, "manifest.flags at 4");
    EXPECT(offsetof(V3MF_PluginManifest, min_api_version) == 8, "manifest.min_api_version at 8");
    EXPECT(offsetof(V3MF_PluginManifest, reserved) == 12, "manifest.reserved at 12");
    EXPECT(offsetof(V3MF_PluginManifest, id) == 16, "manifest.id at 16");
    EXPECT(sizeof(V3MF_PluginManifest) == 72, "V3MF_PluginManifest size == 72 on x64");
}

static int dummy_query(const void *target, V3MF_HookInfo *info) {
    (void)target;
    (void)info;
    return V3MF_ENOTFOUND;
}

static void test_v3mf_has_boundaries(void) {
    V3MF_API api;
    memset(&api, 0, sizeof(api));
    api.api_version = V3MF_API_VERSION;
    api.struct_size = (uint32_t)sizeof(V3MF_API);
    api.log = dummy_log;

    EXPECT(!V3MF_HAS((const V3MF_API *)NULL, log), "V3MF_HAS(NULL, ...) must be false");
    EXPECT(V3MF_HAS(&api, log), "V3MF_HAS must be true for present non-null field");
    EXPECT(!V3MF_HAS(&api, hook_safe), "V3MF_HAS must be false for NULL field");

    EXPECT(offsetof(V3MF_API, query_hook) == 320, "preserve all 39 legacy v1 functions on x64");
    EXPECT(offsetof(V3MF_API, unsubscribe_hook) == 344, "preserve final v1 observer on x64");
    EXPECT(offsetof(V3MF_API, exe_sha256) == 352, "first v2 field follows the complete v1 table");
    EXPECT(offsetof(V3MF_API, exe_size) == 360, "v2 executable file length");
    EXPECT(offsetof(V3MF_API, is_early_init_phase) == 368, "v2 startup phase");
    EXPECT(offsetof(V3MF_API, get_service_from) == 376, "provider lookup follows the v2 bootstrap fields");
    EXPECT(V3MF_API_VERSION == 2u && V3MF_FLAG_EARLY_INIT == 4u && V3MF_MODE_BUNDLED_HOST == 5u,
           "v2 bootstrap constants");
    EXPECT(sizeof(V3MF_HookInfo) == 96, "hook snapshot layout on x64");
    api.query_hook = dummy_query;
    api.struct_size = 320;
    EXPECT(!V3MF_HAS(&api, query_hook), "old host has no hook query");
    api.struct_size += sizeof(api.query_hook);
    EXPECT(V3MF_HAS(&api, query_hook), "query available at exact size boundary");

    /* 模拟旧版宿主提供的较小 struct_size */
    api.struct_size = (uint32_t)offsetof(V3MF_API, log);
    EXPECT(!V3MF_HAS(&api, log), "V3MF_HAS must reject field outside struct_size");

    api.struct_size = (uint32_t)(offsetof(V3MF_API, log) + sizeof(api.log) - 1);
    EXPECT(!V3MF_HAS(&api, log), "V3MF_HAS must reject partially covered field");

    api.struct_size = (uint32_t)(offsetof(V3MF_API, log) + sizeof(api.log));
    EXPECT(V3MF_HAS(&api, log), "V3MF_HAS must accept exact boundary struct_size");
}

static void test_v3mf_str(void) {
    char buf[10];
    V3mfStr s;
    v3mf_str_init(&s, buf, sizeof(buf));
    EXPECT(strcmp(v3mf_str_cstr(&s), "") == 0, "empty init string");
    EXPECT(s.truncated == 0, "not truncated initially");

    EXPECT(v3mf_str_append(&s, "hello") == V3MF_OK, "append hello succeeds");
    EXPECT(strcmp(v3mf_str_cstr(&s), "hello") == 0, "content is hello");
    EXPECT(s.len == 5 && s.truncated == 0, "len == 5");

    EXPECT(v3mf_str_append(&s, "_world_123") == V3MF_EQUOTA, "overflow returns V3MF_EQUOTA");
    EXPECT(s.truncated == 1, "truncated flag set");
    EXPECT(strlen(buf) == 9 && buf[9] == '\0', "strictly NUL-terminated at cap-1");
    EXPECT(strcmp(buf, "hello_wor") == 0, "exact bounded prefix");

    v3mf_str_init(&s, buf, sizeof(buf));
    EXPECT(v3mf_str_appendf(&s, "v%d.%d", 1, 15) == V3MF_OK, "appendf fits");
    EXPECT(strcmp(buf, "v1.15") == 0, "appendf content");
    EXPECT(v3mf_str_appendf(&s, "-%s", "overflow") == V3MF_EQUOTA, "appendf truncation detected");
    EXPECT(buf[9] == '\0' && s.truncated == 1, "appendf keeps NUL termination");

    char clean[32];
    v3mf_sanitize_line(clean, sizeof(clean), "a\rb\nc\t\x01" "d");
    EXPECT(strcmp(clean, "a b c  d") == 0, "sanitize_line replaces control chars with spaces");
}

static void test_path_and_overflow(void) {
    EXPECT(v3mf_path_is_safe_rel("common/scripted_effects/demo.txt") == 1, "normal relative path allowed");
    EXPECT(v3mf_path_is_safe_rel("native\\plugin.dll") == 1, "backslash relative path allowed");
    EXPECT(v3mf_path_is_safe_rel("") == 0, "empty path rejected");
    EXPECT(v3mf_path_is_safe_rel(NULL) == 0, "NULL path rejected");
    EXPECT(v3mf_path_is_safe_rel("../secret.txt") == 0, "parent traversal rejected");
    EXPECT(v3mf_path_is_safe_rel("a/../../b") == 0, "nested parent traversal rejected");
    EXPECT(v3mf_path_is_safe_rel("./a") == 0, "dot segment rejected");
    EXPECT(v3mf_path_is_safe_rel("/etc/passwd") == 0, "unix absolute path rejected");
    EXPECT(v3mf_path_is_safe_rel("\\windows\\system32") == 0, "root backslash path rejected");
    EXPECT(v3mf_path_is_safe_rel("C:\\Windows\\notepad.exe") == 0, "drive letter path rejected");
    EXPECT(v3mf_path_is_safe_rel("bad*name?.txt") == 0, "wildcard characters rejected");

    size_t out = 0;
    EXPECT(v3mf_mul_size_ok(16, 1024, &out) == 1 && out == 16384, "normal multiplication ok");
    EXPECT(v3mf_mul_size_ok((size_t)-1, 2, &out) == 0 && out == 0, "overflow multiplication rejected");
    EXPECT(v3mf_mul_size_ok(0, (size_t)-1, &out) == 1 && out == 0, "zero multiplication ok");
}

static void test_safe_mem_read(void) {
    uint64_t stack_val = 0x1122334455667788ULL;
    uint64_t out = 0;

    EXPECT(v3mf_safe_mem_read(&stack_val, &out, sizeof(out)) == V3MF_OK, "read stack variable succeeds");
    EXPECT(out == stack_val, "stack variable value matches");

    uint8_t *heap_buf = (uint8_t *)malloc(64);
    EXPECT(heap_buf != NULL, "heap alloc succeeded");
    if (heap_buf) {
        memset(heap_buf, 0xA5, 64);
        uint8_t copy[64];
        memset(copy, 0, sizeof(copy));
        EXPECT(v3mf_safe_mem_read(heap_buf, copy, sizeof(copy)) == V3MF_OK, "read heap buffer succeeds");
        EXPECT(copy[0] == 0xA5 && copy[63] == 0xA5, "heap buffer content matches");
        free(heap_buf);
    }

    EXPECT(v3mf_safe_mem_read(NULL, &out, sizeof(out)) == V3MF_EFAIL, "NULL rejected");
    EXPECT(v3mf_safe_mem_read((const void *)(uintptr_t)0x1234, &out, sizeof(out)) == V3MF_EFAIL, "low bogus pointer rejected");
    EXPECT(v3mf_safe_mem_read((const void *)(uintptr_t)0x00007FFFFFFFFFF0ULL, &out, sizeof(out)) == V3MF_EFAIL, "unmapped high pointer rejected");

    void *reserved = VirtualAlloc(NULL, 4096, MEM_RESERVE, PAGE_NOACCESS);
    EXPECT(reserved != NULL, "reserve page ok");
    if (reserved) {
        EXPECT(v3mf_safe_mem_read(reserved, &out, sizeof(out)) == V3MF_EFAIL, "reserved uncommitted page rejected");
        VirtualFree(reserved, 0, MEM_RELEASE);
    }
}

static void test_ini_parser(void) {
    /* 含 UTF-8 BOM、CRLF、# 和 ; 注释、行内注释、单双引号值与大小写混合键 */
    const char ini_text[] =
        "\xEF\xBB\xBF"
        "# leading hash comment\r\n"
        "; leading semicolon comment\r\n"
        "global_key = root_val ; inline comment\r\n"
        "[General]\r\n"
        "Verbose = true # inline hash\r\n"
        "Disabled = off\r\n"
        "Port = 4242\r\n"
        "HexVal = 0x2A\r\n"
        "Quoted = \"hello ; # world\"\r\n"
        "SingleQ = 'keep spaces '\r\n";

    size_t len = strlen(ini_text);
    IniCollectCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    v3mf_ini_parse(ini_text, len, collect_ini_cb, &ctx);
    EXPECT(ctx.count == 7, "parsed exactly 7 INI entries");
    EXPECT(strcmp(ctx.items[0].section, "") == 0 && strcmp(ctx.items[0].key, "global_key") == 0 &&
           strcmp(ctx.items[0].value, "root_val") == 0, "global entry with inline comment");

    char out[128];
    EXPECT(v3mf_ini_get_str(ini_text, len, "general", "quoted", out, sizeof(out), "") == 1 &&
           strcmp(out, "hello ; # world") == 0, "double-quoted value preserves delimiters");
    EXPECT(v3mf_ini_get_str(ini_text, len, "GENERAL", "singleq", out, sizeof(out), "") == 1 &&
           strcmp(out, "keep spaces ") == 0, "single-quoted value preserves trailing space");
    EXPECT(v3mf_ini_get_str(ini_text, len, "general", "missing", out, sizeof(out), "fallback") == 0 &&
           strcmp(out, "fallback") == 0, "missing key returns default");

    EXPECT(v3mf_ini_get_bool(ini_text, len, "general", "verbose", 0) == 1, "bool true");
    EXPECT(v3mf_ini_get_bool(ini_text, len, "general", "disabled", 1) == 0, "bool off");
    EXPECT(v3mf_ini_get_bool(ini_text, len, "general", "missing_bool", 1) == 1, "bool default");
    EXPECT(v3mf_ini_get_int(ini_text, len, "general", "port", -1) == 4242, "decimal int");
    EXPECT(v3mf_ini_get_int(ini_text, len, "general", "hexval", -1) == 42, "hex int");
    EXPECT(v3mf_ini_get_int(ini_text, len, "general", "missing_int", 99) == 99, "int default");
}

int main(void) {
    test_abi_layout();
    test_v3mf_has_boundaries();
    test_v3mf_str();
    test_path_and_overflow();
    test_safe_mem_read();
    test_ini_parser();

    if (g_failures > 0) {
        fprintf(stderr, "[test_abi_and_sdk] FAILED: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("[test_abi_and_sdk] PASS: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}
