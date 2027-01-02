/* SPDX-License-Identifier: MIT */
#include "errors.h"
#include <wchar.h>

int se_join(wchar_t out[SE_PATH], const wchar_t *dir, const wchar_t *name) {
    size_t n = wcslen(dir);
    if (!n || n + 2 + wcslen(name) > SE_PATH) return 0;
    memcpy(out, dir, n * sizeof(*dir));
    if (dir[n-1] != L'\\' && dir[n-1] != L'/') out[n++] = L'\\';
    wcscpy(out+n, name);
    for (wchar_t *p = out; *p; ++p) if (*p == L'/') *p = L'\\';
    return 1;
}

/* Check every component, including the playset root. No network shares,
 * drive-relative names, junctions, devices, alternate streams or traversal. */
int se_local_path(const wchar_t *path, int missing_leaf) {
    wchar_t part[SE_PATH];
    if (!path || !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path[1] != L':' || path[2] != L'\\' || wcslen(path) >= SE_PATH ||
        wcspbrk(path+2, L":/*?\"<>|")) return 0;
    wchar_t drive[] = {path[0], L':', L'\\', 0};
    if (GetDriveTypeW(drive) != DRIVE_FIXED) return 0;
    wcscpy(part, path);
    for (wchar_t *start = part+3; *start;) {
        wchar_t *end = wcschr(start, L'\\');
        if (end) *end = 0;
        size_t length = wcslen(start);
        if (!length || start[length-1] == '.' || start[length-1] == ' ') return 0;
        DWORD a = GetFileAttributesW(part);
        if (a == INVALID_FILE_ATTRIBUTES)
            return !end && missing_leaf && GetLastError() == ERROR_FILE_NOT_FOUND;
        if ((a & FILE_ATTRIBUTE_REPARSE_POINT) || (end && !(a & FILE_ATTRIBUTE_DIRECTORY))) return 0;
        if (!end) break;
        *end = L'\\';
        start = end + 1;
    }
    return 1;
}

typedef struct {
    SeIdentity id;
    HANDLE handle;
    uint64_t size;
    int number;
} Segment;

static int same_file(SeIdentity a, SeIdentity b) {
    return a.volume == b.volume && a.high == b.high && a.low == b.low &&
           !CompareFileTime(&a.created, &b.created);
}

/* Take a short-lived snapshot. Sharing DELETE is necessary even for a
 * closed segment, since it can be renamed again during the next rotation. */
static int snapshot(const wchar_t *user, Segment *files, int *count, int *hole) {
    int previous = -1;
    for (int i = SE_SEGMENTS-1; i >= 0; --i) {
        wchar_t name[48] = L"logs\\error.log", path[SE_PATH];
        if (i) swprintf(name, 48, L"logs\\error.%d.log", i);
        if (!se_join(path, user, name)) return 0;
        HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) continue;
            return 0;
        }
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(h, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) ||
            !(info.nFileIndexHigh || info.nFileIndexLow)) {
            CloseHandle(h);
            return 0;
        }
        Segment f = {{info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                      info.ftCreationTime}, h, ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow, i};
        files[(*count)++] = f;
        for (int j = 0; j+1 < *count; ++j) if (same_file(files[j].id, f.id)) return 0;
        if (previous > i+1) *hole = 1;
        previous = i;
    }
    return previous == 0;
}

static int read_at(HANDLE h, uint64_t pos, void *data, DWORD n) {
    LARGE_INTEGER offset;
    offset.QuadPart = (LONGLONG)pos;
    DWORD got = 0;
    return SetFilePointerEx(h, offset, NULL, FILE_BEGIN) && ReadFile(h, data, n, &got, NULL) && got == n;
}

static void resume_at(SeReader *r, const Segment *f) {
    r->started = 1;
    r->id = f->id;
    r->offset = 0;
    r->quiet = 0;
    memset(&r->parser, 0, sizeof(r->parser));
    if (!f->number) r->active_seen = 1;
    r->parser.historical = !r->active_seen;
}

static int advance(SeReader *r, SeStore *s, Segment *files, int count, int hole) {
    int i = 0;
    if (!r->started) {
        if (hole && !r->retry++) return 0;
        r->full_at_start = count == SE_SEGMENTS;
        resume_at(r, files);
    } else {
        while (i < count && !same_file(files[i].id, r->id)) ++i;
        if (i == count) {
            if (!r->retry++) return 0; /* rename window, try again before declaring loss */
            ++r->gaps;
            i = 0;
            resume_at(r, files);
        }
    }
    r->retry = 0;
    /* Truncate + regrow can leave both the identity and size looking valid. */
    unsigned char prev[sizeof(r->tail)];
    DWORD check = r->offset < sizeof(prev) ? (DWORD)r->offset : sizeof(prev);
    if (r->offset <= files[i].size && check &&
        !read_at(files[i].handle, r->offset - check, prev, check)) return 0;
    if (r->offset > files[i].size || (check && memcmp(prev, r->tail, check))) {
        ++r->gaps;
        resume_at(r, &files[i]);
    }
    DWORD left = SE_BUDGET;
    for (; i < count; ++i) {
        Segment *f = &files[i];
        if (!same_file(r->id, f->id)) {
            if (i && files[i-1].number > f->number + 1) ++r->gaps;
            resume_at(r, f);
        }
        uint64_t available = f->size - r->offset;
        DWORD n = available > left ? left : (DWORD)available;
        if (n) {
            if (!read_at(f->handle, r->offset, r->buffer, n)) return 0;
            r->quiet = 0;
            se_feed(&r->parser, s, r->buffer, n);
            size_t keep = n < sizeof(r->tail) ? sizeof(r->tail) - n : 0;
            if (keep > r->offset) keep = (size_t)r->offset;
            if (keep) {
                size_t used = r->offset < sizeof(r->tail) ? (size_t)r->offset : sizeof(r->tail);
                memmove(r->tail, r->tail + used - keep, keep);
            }
            DWORD take = n < sizeof(r->tail) ? n : (DWORD)sizeof(r->tail);
            memcpy(r->tail + keep, r->buffer + n - take, take);
            r->offset += n;
            left -= n;
        }
        if (r->offset < f->size) { r->backlog = 1; return 1; }
        if (f->number) se_flush(&r->parser, s);
        /* Defer the last record until a quiet poll, so an Error: and its
         * Script location: written separately can be joined. Never flush a
         * partial physical line from an active file. */
        else if (!n && r->parser.active && !r->parser.fill) {
            int incomplete = strstr(r->parser.record, "Script system error!") &&
                             !strstr(r->parser.record, "Script location:");
            if (!incomplete || ++r->quiet >= 4) se_flush(&r->parser, s);
        }
    }
    r->backlog = 0;
    return 1;
}

int se_poll(SeReader *r, SeStore *s, const wchar_t *user) {
    Segment files[SE_SEGMENTS];
    wchar_t folder[SE_PATH];
    int count = 0, hole = 0;
    int ok = se_join(folder, user, L"logs") && se_local_path(folder, 0) &&
             snapshot(user, files, &count, &hole) && advance(r, s, files, count, hole);
    for (int i = 0; i < count; ++i) CloseHandle(files[i].handle);
    r->waiting = !ok;
    return ok;
}
