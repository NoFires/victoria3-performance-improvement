/* SPDX-License-Identifier: MIT
 * Offline unit tests for v3mf.vfs.v1 (memory files, directories, read-only ZIP archives,
 * path safety, capability/phase gating, per-owner quotas, negative-cache bridge and fault cleanup).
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

#include "../src/vfs.c"

_Static_assert(sizeof(V3MF_VfsMountInfo) == 32u, "V3MF_VfsMountInfo ABI size");
_Static_assert(offsetof(V3MF_VfsMountInfo, struct_size) == 0u, "V3MF_VfsMountInfo.struct_size");
_Static_assert(offsetof(V3MF_VfsMountInfo, byte_size) == 24u, "V3MF_VfsMountInfo.byte_size");
_Static_assert(offsetof(V3MF_Vfs, struct_size) == 0u, "V3MF_Vfs.struct_size");
_Static_assert(offsetof(V3MF_Vfs, abi_version) == 4u, "V3MF_Vfs.abi_version");

static V3MF_API g_api;
static HMODULE  g_owner = NULL;
static int      g_early_phase = 1;
static int      g_game_service_present = 1;
static uint32_t g_perf_neg_invalidations = 0;
static int      g_backend_result = 1;
static uint32_t g_backend_calls = 0;
static uint32_t g_backend_last_kind = 0;
static char     g_backend_last_path[512];

static uint64_t stub_gen(void) { return 1u; }
static uint8_t  stub_flag(void) { return 0u; }
static int      stub_sp(void) { return 1; }
static void     stub_dirty(void) {}
static uint64_t stub_dirty_epoch(void) { return 0u; }
static void     stub_invalidate_neg(void) { ++g_perf_neg_invalidations; }

static const V3PerfSessionV1 g_perf_session = {
    (uint32_t)sizeof(V3PerfSessionV1), 1u, stub_gen, stub_flag, stub_flag, stub_sp
};
static const V3PerfGuiV1 g_perf_gui = {
    (uint32_t)sizeof(V3PerfGuiV1), 1u, stub_dirty, stub_dirty_epoch
};
static const V3PerfGameV1 g_perf_game = {
    (uint32_t)sizeof(V3PerfGameV1), 1u, &g_perf_session, &g_perf_gui, stub_invalidate_neg
};

static int stub_is_early(void) { return g_early_phase; }
static HMODULE stub_caller(void) { return g_owner; }

static const void *stub_get_service(const char *name) {
    if (!name) return NULL;
    if (!strcmp(name, V3MF_VFS_SERVICE)) return v3mf_vfs_service();
    if (g_game_service_present && !strcmp(name, V3PERF_GAME_SERVICE)) return &g_perf_game;
    return NULL;
}

static int mock_backend(const char *normalized_path, uint32_t kind, uint32_t flags, void *user) {
    (void)flags;
    assert(user == &g_api);
    ++g_backend_calls;
    g_backend_last_kind = kind;
    snprintf(g_backend_last_path, sizeof(g_backend_last_path), "%s", normalized_path ? normalized_path : "");
    return g_backend_result;
}

/* Synchronized concurrent OVERRIDE test harness (verifies zero UAF / double-free). */
typedef struct RaceCtx {
    const V3MF_Vfs *svc;
    HANDLE          ev_t1_in_backend;
    HANDLE          ev_release_t1;
    volatile LONG   calls;
    int             t1_rc;
    const char     *dir_a;
    const char     *dir_b;
    int             dir_mode;
} RaceCtx;

static int race_backend(const char *normalized_path, uint32_t kind, uint32_t flags, void *user) {
    (void)normalized_path; (void)kind; (void)flags;
    RaceCtx *ctx = (RaceCtx *)user;
    LONG seq = InterlockedIncrement(&ctx->calls);
    if (seq == 1) {
        /* Thread 1 blocks inside backend while Thread 2 commits a concurrent OVERRIDE,
         * then Thread 1 fails and rolls back its own independent slot. */
        SetEvent(ctx->ev_t1_in_backend);
        assert(WaitForSingleObject(ctx->ev_release_t1, 5000) == WAIT_OBJECT_0);
        return 0; /* fail Thread 1 */
    }
    return 1; /* succeed Thread 2 */
}

static DWORD WINAPI race_override_worker(void *param) {
    RaceCtx *ctx = (RaceCtx *)param;
    if (ctx->dir_mode) {
        ctx->t1_rc = ctx->svc->mount_directory("race_dir", ctx->dir_a, V3MF_VFS_FLAG_OVERRIDE);
    } else {
        ctx->t1_rc = ctx->svc->mount_memory_file("race/item.txt", "FAIL_D1_BUFFER", 14u, V3MF_VFS_FLAG_OVERRIDE);
    }
    return 0;
}

static int create_junction_w(const wchar_t *link_path, const wchar_t *target_path) {
    wchar_t cmd[1024];
    swprintf(cmd, 1024, L"cmd.exe /c mklink /J \"%ls\" \"%ls\" >NUL 2>&1", link_path, target_path);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return 0;
    DWORD wait = WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    DWORD attr = GetFileAttributesW(link_path);
    return code == 0 && attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

static void write_file_bytes_w(const wchar_t *path, const void *bytes, size_t len) {
    HANDLE hf = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(hf != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    assert(WriteFile(hf, bytes, (DWORD)len, &written, NULL) && written == (DWORD)len);
    CloseHandle(hf);
}

static void to_utf8(const wchar_t *w, char *out, size_t cap) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
    assert(n > 1);
}

int main(void) {
    const HMODULE owner_a = (HMODULE)(uintptr_t)0xA001u;
    const HMODULE owner_b = (HMODULE)(uintptr_t)0xB002u;

    memset(&g_api, 0, sizeof(g_api));
    g_api.struct_size = (uint32_t)sizeof(g_api);
    g_api.get_service = stub_get_service;
    g_api.is_early_init_phase = stub_is_early;

    /* Before init, service is unavailable. */
    assert(v3mf_vfs_get(&g_api) == NULL);

    /* ABI validation helper rejects truncated or bad-version tables. */
    {
        V3MF_Vfs bad = { (uint32_t)sizeof(V3MF_Vfs) - 1u, V3MF_VFS_VERSION, NULL, NULL, NULL, NULL, NULL, NULL };
        assert(!v3mf_vfs_valid(&bad));
        bad.struct_size = (uint32_t)sizeof(V3MF_Vfs);
        bad.abi_version = 2u;
        assert(!v3mf_vfs_valid(&bad));
    }

    v3mf_vfs_init(&g_api, stub_caller);
    const V3MF_Vfs *svc = v3mf_vfs_get(&g_api);
    assert(svc != NULL && svc->struct_size == sizeof(V3MF_Vfs) && svc->abi_version == V3MF_VFS_VERSION);

    /* Prepare temp directory and test ZIP files. */
    wchar_t tmp_root[MAX_PATH], base_dir[MAX_PATH], sub_dir[MAX_PATH], sub_dir2[MAX_PATH];
    wchar_t valid_zip[MAX_PATH], empty_zip[MAX_PATH], bad_zip[MAX_PATH], txt_file[MAX_PATH];
    DWORD tn = GetTempPathW(MAX_PATH, tmp_root);
    assert(tn > 0 && tn < MAX_PATH);
    swprintf(base_dir, MAX_PATH, L"%lsv3mf-vfs-%lu-%llu",
             tmp_root, (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    swprintf(sub_dir, MAX_PATH, L"%ls\\pack_alpha", base_dir);
    swprintf(sub_dir2, MAX_PATH, L"%ls\\pack_beta", base_dir);
    swprintf(valid_zip, MAX_PATH, L"%ls\\assets-1234.zip", base_dir);
    swprintf(empty_zip, MAX_PATH, L"%ls\\empty.zip", base_dir);
    swprintf(bad_zip, MAX_PATH, L"%ls\\fake.zip", base_dir);
    swprintf(txt_file, MAX_PATH, L"%ls\\plain.txt", base_dir);

    assert(CreateDirectoryW(base_dir, NULL));
    assert(CreateDirectoryW(sub_dir, NULL));
    assert(CreateDirectoryW(sub_dir2, NULL));
    {
        /* Minimal valid ZIP local file header + EOCD (>= 22 bytes). */
        uint8_t zip_local[32] = { 'P', 'K', 0x03, 0x04 };
        uint8_t zip_eocd[22]  = { 'P', 'K', 0x05, 0x06 };
        uint8_t not_zip[32]   = { 'N', 'O', 'P', 'E' };
        write_file_bytes_w(valid_zip, zip_local, sizeof(zip_local));
        write_file_bytes_w(empty_zip, zip_eocd, sizeof(zip_eocd));
        write_file_bytes_w(bad_zip, not_zip, sizeof(not_zip));
        write_file_bytes_w(txt_file, not_zip, sizeof(not_zip));
    }

    char sub_dir_u8[512], sub_dir2_u8[512], valid_zip_u8[512], empty_zip_u8[512], bad_zip_u8[512], txt_u8[512];
    to_utf8(sub_dir, sub_dir_u8, sizeof(sub_dir_u8));
    to_utf8(sub_dir2, sub_dir2_u8, sizeof(sub_dir2_u8));
    to_utf8(valid_zip, valid_zip_u8, sizeof(valid_zip_u8));
    to_utf8(empty_zip, empty_zip_u8, sizeof(empty_zip_u8));
    to_utf8(bad_zip, bad_zip_u8, sizeof(bad_zip_u8));
    to_utf8(txt_file, txt_u8, sizeof(txt_u8));

    /* 1. Capability gating: missing V3MF_CAP_CONTENT (caller() == NULL) always returns V3MF_EPERM. */
    g_owner = NULL;
    assert(svc->mount_memory_file("gui/test.gui", "abc", 3u, 0u) == V3MF_EPERM);
    assert(svc->mount_directory("alpha", sub_dir_u8, 0u) == V3MF_EPERM);
    assert(svc->mount_archive_path("zip_a", valid_zip_u8, 0u) == V3MF_EPERM);
    assert(svc->mount_directory("alpha", "C:\\definitely_missing_xyz", 0u) == V3MF_EPERM);
    assert(svc->unmount_owner() == V3MF_EPERM);
    assert(g_perf_neg_invalidations == 0u);

    /* 2. Path validation and rejection of unsafe paths / reserved IDs / unknown flags. */
    g_owner = owner_a;
    assert(svc->mount_memory_file(NULL, "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("/abs/file.txt", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("C:\\abs\\file.txt", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("../escape.txt", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("gui/../escape.txt", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("gui/./cur.txt", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("gui//double.txt", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("gui/trail/", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("gui/ads.txt:stream", "x", 1u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("gui/bad.txt", NULL, 4u, 0u) == V3MF_EARG);
    assert(svc->mount_memory_file("gui/ok.txt", "x", 1u, 0x8000u) == V3MF_EARG);

    assert(svc->mount_directory("v3mf.settings", sub_dir_u8, 0u) == V3MF_EPERM);
    assert(svc->mount_directory(".bad", sub_dir_u8, 0u) == V3MF_EARG);
    assert(svc->mount_directory("alpha", "\\\\server\\share\\pack", 0u) == V3MF_EARG);
    assert(svc->mount_directory("alpha", "\\\\?\\C:\\pack", 0u) == V3MF_EARG);
    assert(svc->mount_directory("alpha", "C:\\", 0u) == V3MF_EARG);
    assert(svc->mount_directory("alpha", "relative\\path", 0u) == V3MF_EARG);
    assert(svc->mount_directory("alpha", txt_u8, 0u) == V3MF_EARG);
    assert(svc->mount_archive_path("bad_ext", txt_u8, 0u) == V3MF_EARG);
    assert(svc->mount_archive_path("bad_magic", bad_zip_u8, 0u) == V3MF_EARG);
    assert(svc->mount_archive_path("missing_zip", "Z:\\no_such_dir\\missing.zip", 0u) == V3MF_ENOTFOUND);
    assert(g_perf_neg_invalidations == 0u);

    /* 3. Memory file deep copy, case-insensitive dedup, override priority, and empty file support. */
    char mutable_buf[16] = "hello_v1";
    assert(svc->mount_memory_file("gui\\custom.gui", mutable_buf, 8u, V3MF_VFS_FLAG_EARLY_ONLY) == V3MF_OK);
    assert(g_perf_neg_invalidations == 1u);
    memcpy(mutable_buf, "MUTATED!", 8u);

    char read_back[32] = {0};
    size_t read_sz = 0;
    assert(v3mf_vfs_read_memory_file("GUI/CUSTOM.GUI", read_back, sizeof(read_back), &read_sz) == V3MF_OK);
    assert(read_sz == 8u && memcmp(read_back, "hello_v1", 8u) == 0);

    /* Duplicate without OVERRIDE fails with V3MF_EEXIST. */
    assert(svc->mount_memory_file("gui/custom.gui", "v2", 2u, 0u) == V3MF_EEXIST);

    /* Empty file allowed with NULL pointer. */
    assert(svc->mount_memory_file("gui/empty.gui", NULL, 0u, 0u) == V3MF_OK);
    assert(v3mf_vfs_read_memory_file("gui/empty.gui", NULL, 0u, &read_sz) == V3MF_OK && read_sz == 0u);

    /* Cross-owner override raises priority; unmounting owner_b falls back to owner_a. */
    g_owner = owner_b;
    assert(svc->mount_memory_file("gui/custom.gui", "v2_b", 4u, 0u) == V3MF_EEXIST);
    assert(svc->mount_memory_file("gui/custom.gui", "v2_b", 4u, V3MF_VFS_FLAG_OVERRIDE) == V3MF_OK);
    V3MF_VfsMountInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    assert(svc->query_mount("gui/custom.gui", &info) == V3MF_OK);
    assert(info.mounted == 1u && info.kind == V3MF_VFS_KIND_MEMORY && info.priority == 2u && info.byte_size == 4u);
    assert(v3mf_vfs_read_memory_file("gui/custom.gui", read_back, sizeof(read_back), &read_sz) == V3MF_OK);
    assert(read_sz == 4u && memcmp(read_back, "v2_b", 4u) == 0);

    assert(svc->unmount_owner() == V3MF_OK);
    assert(svc->query_mount("gui/custom.gui", &info) == V3MF_OK);
    assert(info.priority == 1u && info.byte_size == 8u);
    assert(v3mf_vfs_read_memory_file("gui/custom.gui", read_back, sizeof(read_back), &read_sz) == V3MF_OK);
    assert(read_sz == 8u && memcmp(read_back, "hello_v1", 8u) == 0);

    /* 4. Directory and read-only ZIP archive mounting + registered root lookup + backend rollback. */
    g_owner = owner_a;
    v3mf_vfs_set_backend(mock_backend, &g_api);
    g_backend_result = 0;
    uint32_t neg_before = g_perf_neg_invalidations;
    assert(svc->mount_directory("pack_alpha", sub_dir_u8, 0u) == V3MF_EFAIL);
    assert(g_backend_calls == 1u && g_perf_neg_invalidations == neg_before);
    assert(!v3mf_vfs_is_registered_root_w(sub_dir));
    assert(svc->query_mount("pack_alpha", &info) == V3MF_ENOTFOUND);

    g_backend_result = 1;
    assert(svc->mount_directory("pack_alpha", sub_dir_u8, V3MF_VFS_FLAG_EARLY_ONLY) == V3MF_OK);
    assert(g_backend_last_kind == V3MF_VFS_KIND_DIRECTORY);
    assert(v3mf_vfs_is_registered_root_w(sub_dir) == 1);
    assert(v3mf_vfs_has_mount_id("PACK_ALPHA") == 1);
    assert(svc->query_mount("pack_alpha", &info) == V3MF_OK);
    assert(info.kind == V3MF_VFS_KIND_DIRECTORY && info.mounted == 1u && info.byte_size == 0u);

    assert(svc->mount_archive_path("assets_zip", valid_zip_u8, V3MF_VFS_FLAG_EARLY_ONLY) == V3MF_OK);
    assert(g_backend_last_kind == V3MF_VFS_KIND_ARCHIVE);
    assert(v3mf_vfs_is_registered_root_w(valid_zip) == 1);
    assert(svc->query_mount("assets_zip", &info) == V3MF_OK);
    assert(info.kind == V3MF_VFS_KIND_ARCHIVE && (info.flags & V3MF_VFS_FLAG_READONLY) != 0u && info.byte_size == 32u);

    /* mount_archive_path also accepts an early directory and empty ZIP EOCD. */
    assert(svc->mount_archive_path("pack_beta_dir", sub_dir2_u8, V3MF_VFS_FLAG_EARLY_ONLY) == V3MF_OK);
    assert(v3mf_vfs_is_registered_root_w(sub_dir2) == 1);
    assert(svc->mount_archive_path("empty_zip", empty_zip_u8, 0u) == V3MF_OK);
    assert(v3mf_vfs_is_registered_root_w(empty_zip) == 1);
    v3mf_vfs_set_backend(NULL, NULL);

    /* 4b. Multi-level ancestor reparse-point (junction) rejection. */
    {
        wchar_t real_anc[MAX_PATH], deep_dir[MAX_PATH], leaf_dir[MAX_PATH], junc_anc[MAX_PATH];
        wchar_t via_junc[MAX_PATH];
        swprintf(real_anc, MAX_PATH, L"%ls\\real_anc", base_dir);
        swprintf(deep_dir, MAX_PATH, L"%ls\\deep", real_anc);
        swprintf(leaf_dir, MAX_PATH, L"%ls\\leaf", deep_dir);
        swprintf(junc_anc, MAX_PATH, L"%ls\\junc_anc", base_dir);
        swprintf(via_junc, MAX_PATH, L"%ls\\deep\\leaf", junc_anc);
        assert(CreateDirectoryW(real_anc, NULL) && CreateDirectoryW(deep_dir, NULL) && CreateDirectoryW(leaf_dir, NULL));
        assert(create_junction_w(junc_anc, real_anc));
        char via_junc_u8[512];
        to_utf8(via_junc, via_junc_u8, sizeof(via_junc_u8));
        assert(svc->mount_directory("via_junc", via_junc_u8, 0u) == V3MF_EPERM);
        assert(svc->mount_archive_path("via_junc_arch", via_junc_u8, 0u) == V3MF_EPERM);
        assert(RemoveDirectoryW(junc_anc));
        assert(RemoveDirectoryW(leaf_dir) && RemoveDirectoryW(deep_dir) && RemoveDirectoryW(real_anc));
    }

    /* 4c. Concurrent same-owner OVERRIDE race: failing T1 rollback must never free T2's committed buffer. */
    {
        assert(svc->mount_memory_file("race/item.txt", "INIT_D0", 7u, 0u) == V3MF_OK);
        RaceCtx rctx;
        memset(&rctx, 0, sizeof(rctx));
        rctx.svc = svc;
        rctx.ev_t1_in_backend = CreateEventW(NULL, TRUE, FALSE, NULL);
        rctx.ev_release_t1 = CreateEventW(NULL, TRUE, FALSE, NULL);
        assert(rctx.ev_t1_in_backend && rctx.ev_release_t1);
        v3mf_vfs_set_backend(race_backend, &rctx);

        HANDLE t1 = CreateThread(NULL, 0, race_override_worker, &rctx, 0, NULL);
        assert(t1 != NULL);
        assert(WaitForSingleObject(rctx.ev_t1_in_backend, 5000) == WAIT_OBJECT_0);
        /* Thread 2 commits WIN_D2 while Thread 1 is parked in backend. */
        assert(svc->mount_memory_file("race/item.txt", "WIN_D2", 6u, V3MF_VFS_FLAG_OVERRIDE) == V3MF_OK);
        /* Release Thread 1 to fail & roll back its own slot. */
        SetEvent(rctx.ev_release_t1);
        assert(WaitForSingleObject(t1, 5000) == WAIT_OBJECT_0);
        CloseHandle(t1);
        assert(rctx.t1_rc == V3MF_EFAIL);

        /* Verify WIN_D2 remains completely intact and readable (no UAF/double-free). */
        char rb[32] = {0};
        size_t rsz = 0;
        assert(v3mf_vfs_read_memory_file("race/item.txt", rb, sizeof(rb), &rsz) == V3MF_OK);
        assert(rsz == 6u && memcmp(rb, "WIN_D2", 6u) == 0);

        /* Same concurrent OVERRIDE verification for mount_directory. */
        v3mf_vfs_set_backend(NULL, NULL);
        assert(svc->mount_directory("race_dir", sub_dir_u8, V3MF_VFS_FLAG_OVERRIDE) == V3MF_OK);
        ResetEvent(rctx.ev_t1_in_backend);
        ResetEvent(rctx.ev_release_t1);
        rctx.calls = 0;
        rctx.dir_mode = 1;
        rctx.dir_a = sub_dir_u8;
        rctx.dir_b = sub_dir2_u8;
        v3mf_vfs_set_backend(race_backend, &rctx);

        t1 = CreateThread(NULL, 0, race_override_worker, &rctx, 0, NULL);
        assert(t1 != NULL);
        assert(WaitForSingleObject(rctx.ev_t1_in_backend, 5000) == WAIT_OBJECT_0);
        assert(svc->mount_directory("race_dir", sub_dir2_u8, V3MF_VFS_FLAG_OVERRIDE) == V3MF_OK);
        SetEvent(rctx.ev_release_t1);
        assert(WaitForSingleObject(t1, 5000) == WAIT_OBJECT_0);
        CloseHandle(t1);
        assert(rctx.t1_rc == V3MF_EFAIL);
        assert(v3mf_vfs_is_registered_root_w(sub_dir2) == 1);

        v3mf_vfs_set_backend(NULL, NULL);
        CloseHandle(rctx.ev_t1_in_backend);
        CloseHandle(rctx.ev_release_t1);
    }

    /* 5. EARLY_ONLY phase gating and registration sealing. */
    g_early_phase = 0;
    assert(svc->mount_memory_file("gui/late_early.gui", "x", 1u, V3MF_VFS_FLAG_EARLY_ONLY) == V3MF_EBUSY);
    assert(svc->mount_memory_file("gui/non_early.gui", "x", 1u, 0u) == V3MF_OK);

    /* 6. Per-owner quotas (256 memory files, 16 MiB total bytes, 32 dir/archive mounts). */
    g_owner = owner_b;
    for (uint32_t i = 0; i < V3MF_VFS_QUOTA_FILES; ++i) {
        char path[64];
        snprintf(path, sizeof(path), "quota/f_%u.txt", i);
        assert(svc->mount_memory_file(path, "a", 1u, 0u) == V3MF_OK);
    }
    assert(svc->mount_memory_file("quota/overflow.txt", "a", 1u, 0u) == V3MF_EQUOTA);
    assert(svc->unmount_owner() == V3MF_OK);

    /* Byte quota: 16 MiB max per owner. */
    uint8_t *chunk = (uint8_t *)calloc(1u, 8u * 1024u * 1024u);
    assert(chunk != NULL);
    assert(svc->mount_memory_file("big/part1.bin", chunk, 8u * 1024u * 1024u, 0u) == V3MF_OK);
    assert(svc->mount_memory_file("big/part2.bin", chunk, 8u * 1024u * 1024u, 0u) == V3MF_OK);
    assert(svc->mount_memory_file("big/over.bin", "1", 1u, 0u) == V3MF_EQUOTA);
    free(chunk);

    /* 7. Fault auto-cleanup revokes only the faulted owner and invalidates negative cache. */
    neg_before = g_perf_neg_invalidations;
    v3mf_vfs_disable(owner_a);
    assert(g_perf_neg_invalidations == neg_before + 1u);
    assert(!v3mf_vfs_is_registered_root_w(sub_dir));
    assert(!v3mf_vfs_is_registered_root_w(valid_zip));
    assert(svc->query_mount("gui/custom.gui", &info) == V3MF_ENOTFOUND);
    /* owner_b mounts remain intact. */
    assert(svc->query_mount("big/part1.bin", &info) == V3MF_OK);

    /* 8. Negative-cache invalidation fallback when v3perf.game.v1 is absent. */
    g_game_service_present = 0;
    uint64_t ep1 = svc->invalidate_neg_cache();
    uint64_t ep2 = svc->invalidate_neg_cache();
    assert(ep2 == ep1 + 1u);

    /* 9. Sealing blocks further mounts while queries remain valid. */
    v3mf_vfs_seal_registration();
    assert(svc->mount_memory_file("after/seal.txt", "x", 1u, 0u) == V3MF_EBUSY);
    assert(svc->mount_directory("after_seal", sub_dir_u8, 0u) == V3MF_EBUSY);
    assert(svc->query_mount("big/part1.bin", &info) == V3MF_OK);

    /* Query rejects undersized output struct. */
    info.struct_size = 8u;
    assert(svc->query_mount("big/part1.bin", &info) == V3MF_EARG);

    v3mf_vfs_shutdown();
    assert(v3mf_vfs_service() == NULL);

    /* Clean up temporary fixtures. */
    assert(DeleteFileW(valid_zip));
    assert(DeleteFileW(empty_zip));
    assert(DeleteFileW(bad_zip));
    assert(DeleteFileW(txt_file));
    assert(RemoveDirectoryW(sub_dir));
    assert(RemoveDirectoryW(sub_dir2));
    assert(RemoveDirectoryW(base_dir));

    puts("[vfs] PASS: memory files, dir/ZIP archives, safety, quotas, neg-cache bridge and fault cleanup");
    return 0;
}
