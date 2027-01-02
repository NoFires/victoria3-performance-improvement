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
    unsigned shown = 0;
    for (uint32_t i = 0; i < SE_ROOTS && shown < 4; ++i) {
        if (!se_matches(f,i)) continue;
        ++shown;
        if (i) n += snprintf(out+n, cap-n, "/M%u", i);
        else n += snprintf(out+n, cap-n, "/game");
    }
    if (f->hits > shown) snprintf(out+n, cap-n, "/+%u", f->hits-shown);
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
                   const char *game, const char *host, int json, const V3PerfLogFilterV1 *filter) {
    char buf[1280];
    snprintf(buf, sizeof(buf), json ?
        "{\"schema\":1,\"game\":\"%s\",\"framework\":\"%s\",\"source\":\"disk\","
        "\"records\":%llu,\"distinct\":%u,\"untracked\":%llu,\"filter_summaries\":%llu,"
        "\"gaps\":%llu,\"invalid\":%llu,\"repaired\":%llu,\"full_at_start\":%d,"
        "\"waiting\":%d,\"catching_up\":%d,\"playset_partial\":%d,\"resets\":%llu,\"last_reset_at\":%llu," :
        "# V3MF 游戏脚本错误报告\n\n游戏 %s · 框架 %s · 来源为已读取的日志\n\n"
        "记录 %llu 次，归为 %u 条。超出容量 %llu 次，过滤摘要 %llu 条。\n\n"
        "历史缺口 %llu，异常 %llu，编码修复 %llu。以下状态以 1 表示是，0 表示否。\n\n"
        "初始轮转已满 %d，等待读取 %d，正在追赶 %d，播放集不完整 %d。\n\n"
        "战局重置信号 %llu 次，最近分界位于第 %llu 条落盘记录后。\n\n",
        version_number(game), version_number(host), s->total, s->count, s->dropped, s->summaries,
        r->gaps, s->invalid, s->repaired, r->full_at_start, r->waiting, r->backlog, mods->partial,
        s->boundaries, s->last_reset);
    emit(w, buf);
    const V3PerfLogCounts *v = &r->live;
    if (v->struct_size) {
        snprintf(buf,sizeof(buf),json ?
            "\"log_filter\":{\"errors\":%llu,\"suppressed\":%llu,\"exempt\":%llu,\"critical\":%llu,\"untracked\":%llu}," :
            "本进程过滤前 err %llu 次，其中抑制 %llu 次、豁免 %llu 次。另计严重 %llu 次。未分组 %llu 次。\n\n",
            v->errors,v->suppressed,v->exempt,v->critical,v->untracked);
        emit(w,buf);
    } else emit(w,json ? "\"log_filter\":null," : "过滤前计数不可用。\n\n");
    emit(w,json ? "\"entries\":[\n" :
        "F 表示文件，M 表示启用的 Mod。编号仅用于本次诊断。各行独立采样，过滤匹配不含豁免项，未匹配以 - 表示。\n\n"
        "| 编号 | 分类 | 诊断 | 脱敏路径与候选 | 第二路径与候选 | 行号 | 落盘 | 未读 | 首次 | 最近 | 过滤前 | 抑制 |\n"
        "|---|---|---|---|---|---:|---:|---:|---|---|---:|---:|\n");
    for (uint32_t i = 1; i <= s->count && !w->failed; ++i) {
        const SeEntry *e = &s->entries[i];
        const SeGroup *g = &s->buckets[e->group];
        char file[80], other[80], path[64], second[64];
        int swap = e->line_file && e->line_file == g->second;
        uint32_t a = swap ? g->second : g->file, b = swap ? g->file : g->second;
        file_alias(file, sizeof(file), s, a);
        file_alias(other, sizeof(other), s, b);
        virtual_alias(path, s, a);
        virtual_alias(second, s, b);
        if (json && i > 1) emit(w, ",\n");
        V3PerfLogCounts row = {0};
        char counts[96];
        if (v->struct_size && e->current && !se_read_counts(filter,e,&row) && row.matches)
            snprintf(counts,sizeof(counts),json ? "\"before_filter\":%llu,\"suppressed\":%llu" : "%llu | %llu",
                     row.matches,row.matches_suppressed);
        else strcpy(counts,json ? "\"before_filter\":null,\"suppressed\":null" : "- | -");
        snprintf(buf, sizeof(buf), json ?
            "{\"id\":%u,\"type\":\"%s\",\"reason\":\"%s\",\"path\":\"%s\",\"file\":\"%s\",\"other_path\":\"%s\",\"second\":\"%s\","
            "\"line\":%u,\"count\":%llu,\"unread\":%llu,\"first\":\"%s\",\"last\":\"%s\",%s}" :
            "| E%u | %s | %s | %s (%s) | %s (%s) | %u | %llu | %llu | %s | %s | %s |\n",
            i, se_labels[g->kind], se_reason(e), path, file, second, other, e->line, e->total, e->total-e->seen, e->first, e->last,counts);
        emit(w, buf);
    }
    if (json) emit(w, "\n]}\n");
    flush_report(w);
}

int se_export(const wchar_t *framework, const SeStore *s, const SeReader *r,
              const SeMods *mods, const char *game, const char *host, int json,
              char *filename, size_t cap, const V3PerfLogFilterV1 *filter) {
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
    report(&w, s, r, mods, game, host, json, filter);
    if (w.failed || !FlushFileBuffers(w.handle)) {
        FILE_DISPOSITION_INFO disposition = {TRUE};
        SetFileInformationByHandle(w.handle, FileDispositionInfo, &disposition, sizeof(disposition));
        w.failed = 1;
    }
    CloseHandle(w.handle);
    return !w.failed;
}
