/* SPDX-License-Identifier: MIT
 * Only explicitly selected, resolved local files enter the viewer. Never
 * feed their contents to the parser, the game, logging or report writers.
 */
#include "errors.h"
#include <wchar.h>

int se_source_handle(HANDLE h, const wchar_t *expected) {
    BY_HANDLE_FILE_INFORMATION st;
    wchar_t actual[SE_PATH + 4];
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &st) ||
        (st.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        st.nNumberOfLinks != 1) return 0;
    DWORD n = GetFinalPathNameByHandleW(h, actual, SE_PATH+4, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    return n > 4 && n < SE_PATH+4 && !wcsncmp(actual, L"\\\\?\\", 4) && !_wcsicmp(actual+4, expected);
}

static int finish_line(SeSource *out, size_t n, int cropped) {
    char *line = out->text[out->count];
    if (cropped) {
        /* The extra retained byte lets us find the last complete scalar. */
        n = SE_COLUMNS - 4;
        while (n && ((unsigned char)line[n] & 0xc0) == 0x80) --n;
        memcpy(line+n, "...", 4);
        out->clipped = 1;
    } else line[n] = 0;
    if (!out->count && out->first == 1 && !strncmp(line, "\xef\xbb\xbf", 3))
        memmove(line, line+3, strlen(line+3)+1);
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, NULL, 0)) return 0;
    ++out->count;
    return 1;
}

static const char *scan(HANDLE h, SeSource *out) {
    unsigned char block[16384];
    uint32_t number = 1, end = out->target + SE_RADIUS;
    size_t n = 0;
    int cr = 0, cropped = 0;
    const char *encoding = "仅预览 UTF-8 文本，文件含异常编码";
    for (DWORD budget = SE_SCAN_LIMIT; budget; ) {
        DWORD got = 0;
        if (!ReadFile(h, block, budget < sizeof(block) ? budget : sizeof(block), &got, NULL))
            return "读取失败，请重新定位文件";
        budget -= got;
        if (!got) {
            if (n && !finish_line(out,n,cropped)) return encoding;
            return out->first + out->count > out->target ? NULL : "目标行超出当前文件，请核对版本";
        }
        for (DWORD i = 0; i < got; ++i) {
            unsigned char c = block[i];
            if (!c) return encoding;
            if (cr && c == '\n') { cr = 0; continue; }
            cr = c == '\r';
            if (cr || c == '\n') {
                if (number >= out->first && !finish_line(out,n,cropped)) return encoding;
                if (number++ >= end) return NULL;
                n = 0;
                cropped = 0;
            } else if (number >= out->first) {
                if (n < SE_COLUMNS-1) out->text[out->count][n++] = c < 32 ? ' ' : (char)c;
                else cropped = 1;
            }
        }
    }
    if (out->first + out->count > out->target) { out->clipped = 1; return NULL; }
    return "目标行位于扫描上限之外（8 MiB）";
}

int se_script_path(wchar_t path[SE_PATH], const SeMods *mods, const SeFile *file, uint32_t root) {
    wchar_t rel[SE_PATH];
    return file && file->resolved && root < mods->count && se_matches(file,root) &&
           se_text_file(file->name) &&
           MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, file->name, -1, rel, SE_PATH) &&
           se_join(path,mods->roots[root].dir,rel) && se_local_path(path,0);
}

void se_preview(SeSource *out, const SeMods *mods, const SeFile *file, uint32_t root, uint32_t line) {
    memset(out, 0, sizeof(*out));
    out->error = "来源不可用或不是可预览的脚本文件";
    wchar_t path[SE_PATH];
    if (line > INT32_MAX || !se_script_path(path,mods,file,root)) return;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    if (se_source_handle(h,path) && GetFileInformationByHandle(h,&out->stamp)) {
        out->target = line ? line : 1;
        out->first = line > SE_RADIUS ? line-SE_RADIUS : 1;
        out->error = scan(h,out);
    }
    CloseHandle(h);
    if (out->error) {
        out->count = 0;
        memset(out->text,0,sizeof(out->text));
    }
}
