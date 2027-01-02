/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include "../src/host_log.h"

static void check_log(const wchar_t *path, DWORD length, const char *prefix) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(f != INVALID_HANDLE_VALUE && GetFileSize(f, NULL) == length);
    char buf[64];
    DWORD n;
    assert(ReadFile(f, buf, sizeof(buf), &n, NULL));
    assert(n >= strlen(prefix) && !memcmp(buf, prefix, strlen(prefix)));
    CloseHandle(f);
}

static void fill_log(size_t used) {
    char line[2048];
    memset(line, 'x', sizeof(line));
    while (used < HOST_LOG_LIMIT) {
        size_t n = HOST_LOG_LIMIT - used;
        if (n > sizeof(line)) n = sizeof(line);
        v3mf_host_log_write(line, n, 0);
        used += n;
    }
}

int main(void) {
    wchar_t tmp[MAX_PATH], dir[MAX_PATH], current[MAX_PATH], previous[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    assert(n && n + 64 < MAX_PATH);
    assert(swprintf(dir, MAX_PATH, L"%lsv3mf-log-%lu-%llu", tmp,
                    (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64()) > 0);
    assert(CreateDirectoryW(dir, NULL));
    swprintf(current, MAX_PATH, L"%ls\\v3mf.log", dir);
    swprintf(previous, MAX_PATH, L"%ls\\v3mf.prev.log", dir);
    v3mf_host_log_write("off", 3, 1);
    assert(!v3mf_host_log_open(L""));
    assert(v3mf_host_log_open(dir));
    assert(!v3mf_host_log_open(dir));
    v3mf_host_log_write("init", 4, 0);
    v3mf_host_log_flush();
    check_log(current, 4, "init");
    v3mf_host_log_write("info", 4, 0);
    v3mf_host_log_write("warn", 4, 1);
    check_log(current, 12, "initinfowarn");
    v3mf_host_log_write("exit", 4, 0);
    v3mf_host_log_close();
    check_log(current, 16, "initinfowarnexit");

    wcscat(dir, L"\\");
    assert(v3mf_host_log_open(dir));
    fill_log(16);
    assert(GetFileAttributesW(previous) == INVALID_FILE_ATTRIBUTES);
    v3mf_host_log_write("new", 3, 1);
    check_log(previous, HOST_LOG_LIMIT, "initinfowarnexit");
    check_log(current, 3, "new");

    /* A log viewer without delete sharing must not cause either file to be lost. */
    HANDLE viewer = CreateFileW(previous, GENERIC_READ, FILE_SHARE_READ, NULL,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(viewer != INVALID_HANDLE_VALUE);
    fill_log(3);
    v3mf_host_log_write("blocked", 7, 1);
    v3mf_host_log_close();
    CloseHandle(viewer);
    check_log(previous, HOST_LOG_LIMIT, "initinfowarnexit");
    check_log(current, HOST_LOG_LIMIT, "new");
    assert(v3mf_host_log_open(dir));
    v3mf_host_log_write("retry", 5, 0);
    v3mf_host_log_close();
    check_log(previous, HOST_LOG_LIMIT, "new");
    check_log(current, 5, "retry");
    assert(DeleteFileW(current) && DeleteFileW(previous));
    dir[wcslen(dir) - 1] = 0;
    assert(RemoveDirectoryW(dir));
    puts("[host log] PASS: append, flush, 4 MiB rotation, locked archive and restart");
    return 0;
}
