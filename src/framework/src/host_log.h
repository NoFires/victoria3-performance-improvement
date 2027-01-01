/* SPDX-License-Identifier: MIT
 * The host serializes these calls with its existing console/log lock.
 */
#ifndef V3MF_HOST_LOG_H
#define V3MF_HOST_LOG_H

#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

enum { HOST_LOG_LIMIT = 4 * 1024 * 1024 };

static struct {
    HANDLE file;
    wchar_t current[1024], previous[1024];
    uint64_t length; /* Includes the pending bytes. */
    ULONGLONG last_write;
    char buffer[8192];
    DWORD pending;
} host_log = {.file = INVALID_HANDLE_VALUE};

static int host_log_drain(void) {
    if (host_log.file == INVALID_HANDLE_VALUE) return 0;
    for (DWORD pos = 0; pos < host_log.pending;) {
        DWORD n;
        if (!WriteFile(host_log.file, host_log.buffer + pos, host_log.pending - pos, &n, NULL) || !n) {
            CloseHandle(host_log.file);
            host_log.file = INVALID_HANDLE_VALUE;
            return 0;
        }
        pos += n;
    }
    host_log.pending = 0;
    host_log.last_write = GetTickCount64();
    return 1;
}

static void v3mf_host_log_flush(void) {
    if (host_log_drain()) FlushFileBuffers(host_log.file);
}

static void v3mf_host_log_close(void) {
    v3mf_host_log_flush();
    if (host_log.file != INVALID_HANDLE_VALUE) CloseHandle(host_log.file);
    host_log.file = INVALID_HANDLE_VALUE;
}

static int v3mf_host_log_open(const wchar_t *dir) {
    if (!dir || !*dir || host_log.file != INVALID_HANDLE_VALUE) return 0;
    const size_t cap = sizeof(host_log.current) / sizeof(wchar_t);
    const wchar_t *sep = dir[wcslen(dir) - 1] == L'\\' ? L"" : L"\\";
    int n = swprintf(host_log.previous, cap, L"%ls%lsv3mf.prev.log", dir, sep);
    if (n < 0 || (size_t)n >= cap) return 0;
    n = swprintf(host_log.current, cap, L"%ls%lsv3mf.log", dir, sep);
    if (n < 0 || (size_t)n >= cap) return 0;
    HANDLE file = CreateFileW(host_log.current, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                              OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    LARGE_INTEGER end;
    if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !SetFilePointerEx(file, (LARGE_INTEGER){0}, &end, FILE_END)) {
        CloseHandle(file);
        return 0;
    }
    host_log.file = file;
    host_log.length = (uint64_t)end.QuadPart;
    host_log.pending = 0;
    host_log.last_write = GetTickCount64();
    return 1;
}

static void v3mf_host_log_write(const char *line, size_t size, int immediate) {
    if (host_log.file == INVALID_HANDLE_VALUE || !size || size > sizeof(host_log.buffer)) return;
    if (host_log.length + size > HOST_LOG_LIMIT) {
        /* Rotate between records. If the old log is locked, preserve it and
         * leave file logging disabled rather than truncate or grow forever. */
        if (!host_log_drain()) return;
        CloseHandle(host_log.file);
        host_log.file = INVALID_HANDLE_VALUE;
        if (!MoveFileExW(host_log.current, host_log.previous, MOVEFILE_REPLACE_EXISTING)) return;
        host_log.file = CreateFileW(host_log.current, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (host_log.file == INVALID_HANDLE_VALUE) return;
        host_log.length = 0;
    }
    if (host_log.pending + size > sizeof(host_log.buffer) && !host_log_drain()) return;
    memcpy(host_log.buffer + host_log.pending, line, size);
    host_log.pending += (DWORD)size;
    host_log.length += size;
    if (immediate) v3mf_host_log_flush();
    else if (GetTickCount64() - host_log.last_write >= 1000) host_log_drain();
}

#endif
