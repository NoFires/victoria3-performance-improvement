/* SPDX-License-Identifier: MIT
 * Export structured, allowlisted fields only. No arbitrary strings from
 * logs, paths, playset names, usernames, or source snippets reach the file.
 */
#include "errors.h"
#include <wchar.h>

typedef struct {
    HANDLE handle;
    int failed;
    DWORD used;
    char buffer[16384];
} Writer;

static void flush_report(Writer *w) {
    DWORD sent = 0;
    if (!w->failed && w->used &&
        (!WriteFile(w->handle, w->buffer, w->used, &sent, NULL) || sent != w->used)) w->failed = 1;
    w->used = 0;
}

static void emit(Writer *w, const char *str) {
    size_t len = strlen(str);
    if (len > sizeof(w->buffer)) { w->failed = 1; return; }
    if (w->used + len > sizeof(w->buffer)) flush_report(w);
    memcpy(w->buffer + w->used, str, len);
    w->used += (DWORD)len;
}

static const char *version_number(const char *v) {
    if (!v) return "unknown";
    if (!strncmp(v, "release/", 8)) v += 8;
    unsigned int dots = 0, digits = 0;
    for (const char *p = v; *p; ++p) {
        if (*p == '.' && digits) { ++dots; digits = 0; }
        else if (*p >= '0' && *p <= '9' && digits < 4) ++digits;
        else return "unknown";
    }
    return dots == 2 && digits ? v : "unknown";
}

/* Replace both path and mod name with stable, report-local aliases. */
static void file_alias(char *out, size_t cap, const SeStore *s, uint32_t index) {
    if (!index) { strcpy(out, "-"); return; }
    const SeFile *f = &s->paths[index];
    int n = snprintf(out, cap, "F%u", index);
    if (!f->resolved || !f->hits) { strcat(out, f->resolved ? "/unknown" : "/pending"); return; }
    for (uint32_t i = 0; i < f->hits && i < SE_MATCHES; ++i) {
        if (f->matches[i]) n += snprintf(out+n, cap-n, "/M%u", f->matches[i]);
        else n += snprintf(out+n, cap-n, "/game");
    }
    if (f->hits > SE_MATCHES) snprintf(out+n, cap-n, "/+%u", f->hits-SE_MATCHES);
}

static const char *reason(const SeEntry *e) {
    if (strstr(e->text, "Duplicate localization key")) return "duplicate_localization_key";
    if (strstr(e->text, "invalid scope") || strstr(e->text, "Invalid scope")) return "invalid_scope";
    if (strstr(e->text, "Unknown trigger")) return "unknown_trigger";
    if (strstr(e->text, "Unknown effect")) return "unknown_effect";
    if (strstr(e->text, "Script system error!")) return "script_system_error";
    if (strstr(e->text, "Unexpected token")) return "unexpected_token";
    if (strstr(e->text, "Could not open file")) return "cannot_open_file";
    return "other";
}

/* Only expose an allowlisted root and suffix, never a user filename. */
static void virtual_alias(char out[64], const SeStore *s, uint32_t id) {
    if (!id) { strcpy(out, "-"); return; }
    const char *path = s->paths[id].name;
    const char *sep = strchr(path, '/'), *ext = strrchr(path, '.');
    if (!sep || !ext || sep-path > 20 || strlen(ext) > 8) { strcpy(out, "-"); return; }
    snprintf(out, 64, "%.*s/F%u%s", (int)(sep-path), path, id, ext);
}

static void report(Writer *w, const SeStore *s, const SeReader *r, const SeMods *mods,
                   const char *game, const char *host, int json) {
    char buf[1280];
    snprintf(buf, sizeof(buf), json ?
        "{\"schema\":1,\"game\":\"%s\",\"framework\":\"%s\",\"source\":\"disk\","
        "\"records\":%llu,\"distinct\":%u,\"untracked\":%llu,\"filter_summaries\":%llu,"
        "\"gaps\":%llu,\"invalid\":%llu,\"repaired\":%llu,\"full_at_start\":%d,"
        "\"waiting\":%d,\"catching_up\":%d,\"playset_partial\":%d,\"resets\":%llu,\"last_reset_at\":%llu,\"entries\":[\n" :
        "# V3MF 游戏脚本错误报告\n\n游戏 %s · 框架 %s · 来源为已读取的日志\n\n"
        "记录 %llu 次，归为 %u 条。超出容量 %llu 次，过滤摘要 %llu 条。\n\n"
        "历史缺口 %llu，异常 %llu，编码修复 %llu。以下状态以 1 表示是，0 表示否。\n\n"
        "初始轮转已满 %d，等待读取 %d，正在追赶 %d，播放集不完整 %d。\n\n"
        "战局重置信号 %llu 次，最近分界位于第 %llu 条落盘记录后。\n\n"
        "F 表示文件，M 表示启用的 Mod。编号仅用于本次诊断。匹配结果仅供定位。\n\n"
        "| 编号 | 分类 | 诊断 | 脱敏路径与候选 | 第二路径与候选 | 行号 | 累计 | 未读 | 首次 | 最近 |\n"
        "|---|---|---|---|---|---:|---:|---:|---|---|\n",
        version_number(game), version_number(host), s->total, s->count, s->dropped, s->summaries,
        r->gaps, s->invalid, s->repaired, r->full_at_start, r->waiting, r->backlog, mods->partial,
        s->boundaries, s->last_reset);
    emit(w, buf);
    for (uint32_t i = 1; i <= s->count && !w->failed; ++i) {
        const SeEntry *e = &s->entries[i];
        const SeGroup *g = &s->buckets[e->group];
        char file[80], other[80], path[64], second[64];
        file_alias(file, sizeof(file), s, g->file);
        file_alias(other, sizeof(other), s, g->second);
        virtual_alias(path, s, g->file);
        virtual_alias(second, s, g->second);
        if (json && i > 1) emit(w, ",\n");
        snprintf(buf, sizeof(buf), json ?
            "{\"id\":%u,\"type\":\"%s\",\"reason\":\"%s\",\"path\":\"%s\",\"file\":\"%s\",\"other_path\":\"%s\",\"second\":\"%s\","
            "\"line\":%u,\"count\":%llu,\"unread\":%llu,\"first\":\"%s\",\"last\":\"%s\"}" :
            "| E%u | %s | %s | %s (%s) | %s (%s) | %u | %llu | %llu | %s | %s |\n",
            i, se_labels[g->kind], reason(e), path, file, second, other, e->line, e->total, e->total-e->seen, e->first, e->last);
        emit(w, buf);
    }
    if (json) emit(w, "\n]}\n");
    flush_report(w);
}

int se_export(const wchar_t *framework, const SeStore *s, const SeReader *r,
              const SeMods *mods, const char *game, const char *host, int json,
              char *filename, size_t cap) {
    wchar_t dir[SE_PATH], path[SE_PATH], name[96];
    if (!se_join(dir, framework, L"reports") || !se_local_path(dir, 1)) return 0;
    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    if (!se_local_path(dir, 0)) return 0;
    SYSTEMTIME t;
    GetLocalTime(&t);
    Writer w = {.handle=INVALID_HANDLE_VALUE};
    for (int i = 0; i < 100; ++i) {
        int n = snprintf(filename, cap, "script-errors-%04u%02u%02u-%02u%02u%02u-%02d.%s",
                         t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, i, json ? "json" : "md");
        if (n <= 0 || (size_t)n >= cap ||
            !MultiByteToWideChar(CP_UTF8, 0, filename, -1, name, 96) || !se_join(path, dir, name)) return 0;
        w.handle = CreateFileW(path, GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (w.handle != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_FILE_EXISTS) return 0;
    }
    if (w.handle == INVALID_HANDLE_VALUE) return 0;
    report(&w, s, r, mods, game, host, json);
    if (w.failed || !FlushFileBuffers(w.handle)) {
        FILE_DISPOSITION_INFO disposition = {TRUE};
        SetFileInformationByHandle(w.handle, FileDispositionInfo, &disposition, sizeof(disposition));
        w.failed = 1;
    }
    CloseHandle(w.handle);
    return !w.failed;
}
