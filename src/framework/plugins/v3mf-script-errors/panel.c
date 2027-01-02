/* SPDX-License-Identifier: MIT */
#include "view.h"
#include <stdarg.h>
#include <stdlib.h>

void se_navigate(SeBrowser *b, SeInput in, SeStore *s) {
    b->notice[0] = 0;
    switch (in.action) {
    case SE_HOME:
        b->screen = SE_OVERVIEW;
        b->kind = b->mod = -1;
        break;
    case SE_MODS: b->screen = SE_PLAYSET; break;
    case SE_BY_KIND: case SE_BY_MOD:
        b->kind = in.action == SE_BY_KIND ? (int)in.arg : -1;
        b->mod = in.action == SE_BY_MOD ? (int)in.arg : -1;
        b->screen = SE_FILES;
        break;
    case SE_GROUP: b->group = in.arg; b->screen = SE_ITEMS; break;
    case SE_SELECT: b->entry = in.arg; b->screen = SE_DETAIL; break;
    case SE_BACK:
        if (b->screen == SE_FILES) b->screen = b->mod >= 0 ? SE_PLAYSET : SE_OVERVIEW;
        else if (b->screen != SE_OVERVIEW) --b->screen;
        return; /* retain the previous page */
    case SE_NEXT: case SE_MORE_TEXT: ++b->pages[b->screen]; return;
    case SE_PREV: case SE_LESS_TEXT:
        if (b->pages[b->screen]) --b->pages[b->screen];
        return;
    case SE_RECENT: b->recent = !!in.checked; break;
    case SE_UNREAD: b->unread = !!in.checked; break;
    case SE_MARK_ALL: case SE_MARK_KIND: case SE_MARK_ENTRY:
        se_mark(s, in.action == SE_MARK_KIND ? (int)in.arg : -1, in.action == SE_MARK_ENTRY ? in.arg : 0);
        strcpy(b->notice, "已标记本次操作前的记录");
        return;
    default: return;
    }
    b->pages[b->screen] = 0;
}

/* All panel data is copied. Cut at scalar boundaries; control characters
 * in the game's own text must not add controls or lines to our panel. */
static void copy_label(char *out, const char *input) {
    size_t n = strlen(input);
    int cut = n >= SE_WIDTH;
    if (cut) {
        n = SE_WIDTH-4;
        while (n && ((unsigned char)input[n] & 0xc0) == 0x80) --n;
    }
    for (size_t i=0; i<n; ++i) out[i] = (unsigned char)input[i] < 32 ? ' ' : input[i];
    if (cut) memcpy(out+n, "...", 4);
    else out[n] = 0;
    if (!*out || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, out, -1, NULL, 0)) strcpy(out, "-");
}

static void add(SeView *p, SeAction action, uint32_t arg, const char *label, const char *fmt, ...) {
    if (p->count >= V3MF_PANEL_MAX_ROWS) return;
    SeRow *row = &p->rows[p->count++];
    row->input = (SeInput){action, arg, action == SE_UNREAD || action == SE_RECENT ? arg : 0};
    char text[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    copy_label(row->label, label ? label : text);
    if (label) copy_label(row->value, text);
}

static int compare_rank(const void *a, const void *b) {
    const SeRank *x = a, *y = b;
    if (x->score != y->score) return x->score > y->score ? -1 : 1;
    return (int)x->id - (int)y->id;
}

/* At most eight distinct candidates for the two sides of a conflict. Count
 * one record once per candidate even when both files come from that mod. */
static int candidates(const SeStore *s, const SeGroup *g, unsigned ids[SE_MATCHES*2]) {
    int n = 0;
    const SeFile *files[] = {&s->paths[g->file], &s->paths[g->second]};
    for (int j = 0; j < 2; ++j) {
        const SeFile *f = files[j];
        for (unsigned a = 0; f->resolved && a < f->hits && a < SE_MATCHES; ++a) {
            int i = 0;
            while (i < n && ids[i] != f->matches[a]) ++i;
            if (i == n) ids[n++] = f->matches[a];
        }
    }
    if (!n) ids[n++] = SE_UNKNOWN;
    return n;
}

static void accumulate(SeRank *r, const SeEntry *e, int recent) {
    ++r->distinct;
    r->total += e->total;
    r->unread += e->total-e->seen;
    if (!recent) r->score = r->total;
    else if (r->score < e->last_seq) r->score = e->last_seq;
}

static unsigned ranking(SeBrowser *b, const SeStore *s) {
    unsigned bound = b->screen == SE_OVERVIEW ? SE_KINDS : b->screen == SE_PLAYSET ? SE_UNKNOWN+1 :
                     b->screen == SE_FILES ? s->groups+1 : s->count+1;
    memset(b->ranks, 0, bound * sizeof(*b->ranks));
    for (uint32_t i = 1; i <= s->count; ++i) {
        const SeEntry *e = &s->entries[i];
        const SeGroup *g = &s->buckets[e->group];
        if (b->unread && e->seen == e->total) continue;
        if (b->screen == SE_OVERVIEW) {
            accumulate(&b->ranks[g->kind], e, b->recent);
        } else if (b->screen == SE_ITEMS) {
            if (e->group == b->group) accumulate(&b->ranks[i], e, b->recent);
        } else if (b->screen == SE_FILES && b->kind >= 0) {
            if ((int)g->kind == b->kind) accumulate(&b->ranks[e->group], e, b->recent);
        } else {
            unsigned ids[SE_MATCHES*2];
            int count = candidates(s, g, ids);
            for (int j=0; j<count; ++j) {
                if (b->screen == SE_PLAYSET) accumulate(&b->ranks[ids[j]], e, b->recent);
                else if (ids[j] == (unsigned)b->mod) accumulate(&b->ranks[e->group], e, b->recent);
            }
        }
    }
    unsigned n = 0;
    for (unsigned i = 0; i < bound; ++i) if (b->ranks[i].distinct) {
        b->ranks[i].id = i;
        b->ranks[n++] = b->ranks[i];
    }
    /* Keep script categories above high-volume localization conflicts. */
    if (b->screen != SE_OVERVIEW) qsort(b->ranks, n, sizeof(*b->ranks), compare_rank);
    return n;
}

static const char *mod_label(const SeMods *m, uint32_t id) {
    return id < m->count ? m->roots[id].label : "未定位或正在匹配";
}

static const char *basename_of(const SeStore *s, uint32_t file) {
    if (!file) return "未提供文件位置";
    const char *name = s->paths[file].name;
    const char *sep = strrchr(name, '/');
    return sep ? sep+1 : name;
}

static void file_info(SeView *p, const SeStore *s, const SeMods *m, uint32_t id) {
    if (!id) return;
    const SeFile *f = &s->paths[id];
    add(p, SE_NONE, 0, NULL, "F%u    %s", id, f->name);
    if (!f->resolved || !f->hits) {
        add(p, SE_NONE, 0, "文件来源", "%s", f->resolved ? "未找到匹配" : "正在匹配");
        return;
    }
    for (unsigned i = 0; i < f->hits && i < SE_MATCHES; ++i) {
        uint32_t mod = f->matches[i];
        char label[64];
        snprintf(label, sizeof(label), "%s  %s%u", f->hits == 1 ? "唯一匹配" : "候选来源", mod ? "M" : "#", mod);
        add(p, SE_NONE, 0, label, "%s", mod_label(m, mod));
    }
    if (f->hits > SE_MATCHES) add(p, SE_NONE, 0, NULL, "另有 %u 个候选来源", f->hits - SE_MATCHES);
}

/* A very long message gets its own text pages. Prefer splitting a line
 * before a UTF-8 scalar to losing the end of a diagnostic. */
static const char *wrap_line(const char *s, char *line) {
    const char *p = s, *space = NULL;
    int width = 0;
    while (*p && *p != '\n' && width < 40) {
        if (*p == ' ' && width >= 10) space = p;
        width += (unsigned char)*p < 128 ? 1 : 2;
        ++p;
        while (((unsigned char)*p & 0xc0) == 0x80) ++p;
    }
    if (*p && *p != '\n' && *p != ' ' && space) p = space;
    memcpy(line, s, (size_t)(p-s));
    line[p-s] = 0;
    return p + (*p == '\n' || *p == ' ');
}

static void detail(SeView *p, SeBrowser *b, const SeStore *s, const SeMods *m) {
    const SeEntry *e = &s->entries[b->entry];
    const SeGroup *g = &s->buckets[e->group];
    add(p, SE_NONE, 0, se_labels[g->kind], "E%u  ·  %llu 次  +%llu", b->entry, e->total, e->total-e->seen);
    if (e->line) add(p, SE_NONE, 0, "脚本行号", "%u", e->line);
    file_info(p, s, m, g->file);
    file_info(p, s, m, g->second);
    add(p, SE_NONE, 0, "首次 / 最近", "%s / %s", e->first, e->last);
    add(p, SE_MARK_ENTRY, b->entry, NULL, "标记此条已读");
    add(p, SE_NONE, 0, NULL, "引擎来源    %s", *e->source ? e->source : "未知");
    const char *text = e->text;
    char line[SE_WIDTH];
    uint32_t part = b->pages[SE_DETAIL];
    if (part) add(p, SE_LESS_TEXT, 0, NULL, "上一段");
    for (unsigned i = 0; *text && i < (part+1)*10; ++i) {
        text = wrap_line(text, line);
        if (i >= part*10) add(p, SE_NONE, 0, NULL, "%s", line);
    }
    if (*text) add(p, SE_MORE_TEXT, 0, NULL, "下一段");
}

static void ranked_row(SeView *p, const SeRank *r, SeScreen screen, const SeStore *s, const SeMods *m) {
    uint32_t id = r->id;
    if (screen == SE_OVERVIEW || screen == SE_PLAYSET) {
        int cat = screen == SE_OVERVIEW;
        add(p, cat ? SE_BY_KIND : SE_BY_MOD, id, NULL, "%s   ·   %u 条 / %llu 次   +%llu",
            cat ? se_labels[id] : mod_label(m, id), r->distinct, r->total, r->unread);
    } else if (screen == SE_FILES) {
        const SeGroup *g = &s->buckets[id];
        add(p, SE_GROUP, id, NULL, "%llu 次 +%llu   %s%s%s", r->total, r->unread, basename_of(s, g->file),
            g->second ? " ↔ " : "", g->second ? basename_of(s, g->second) : "");
    } else {
        const SeEntry *e = &s->entries[id];
        char label[40];
        if (e->line) snprintf(label, sizeof(label), "行 %u", e->line);
        else snprintf(label, sizeof(label), "E%u", id);
        const char *text = e->text;
        const char *key = strstr(text, "Duplicate localization key.");
        if (key) text = key + strlen("Duplicate localization key.");
        else if ((key = strstr(text, "\nError: "))) text = key + strlen("\nError: ");
        add(p, SE_SELECT, id, NULL, "%s   %llu 次 +%llu   %s", label, r->total, r->unread, text);
    }
}

void se_render(SeView *p, SeBrowser *b, const SeStore *s, const SeReader *r, const SeMods *m) {
    memset(p, 0, sizeof(*p));
    int home = b->screen == SE_OVERVIEW;
    if (!home) add(p, SE_BACK, 0, NULL, "‹  返回上一级");
    int report_notice = home && (strstr(b->notice, "reports/") || strstr(b->notice, "导出失败"));
    if (*b->notice && !report_notice) add(p, SE_NONE, 0, NULL, "%s", b->notice);
    if (b->screen == SE_DETAIL) {
        detail(p, b, s, m);
        return;
    }
    unsigned n = ranking(b, s);
    if (home) {
        uint64_t fresh = 0;
        for (unsigned i = 0; i < n; ++i) fresh += b->ranks[i].unread;
        add(p, SE_NONE, 0, "日志记录", "%llu 次 · %u 条", s->total, s->count);
        add(p, SE_NONE, 0, "未读", "+%llu", fresh);
        if (r->waiting) add(p, SE_NONE, 0, NULL, "等待日志可读，将自动重试");
        else if (r->backlog) add(p, SE_NONE, 0, NULL, "正在读取历史日志…");
        add(p, SE_UNREAD, b->unread, NULL, "只显示新增错误");
        add(p, SE_MARK_ALL, 0, NULL, "全部标记已读");
    } else {
        if (b->screen == SE_PLAYSET) add(p, SE_NONE, 0, NULL, "按候选来源查看 · 不同来源可能重叠");
        if (b->screen == SE_FILES) {
            add(p, SE_NONE, 0, "按文件分组", "%s", b->kind >= 0 ? se_labels[b->kind] : mod_label(m, b->mod));
            if (b->kind >= 0) add(p, SE_MARK_KIND, (unsigned)b->kind, NULL, "标记此分类已读");
        }
        if (b->screen == SE_ITEMS) {
            const SeGroup *g = &s->buckets[b->group];
            add(p, SE_NONE, 0, "分类", "%s", se_labels[g->kind]);
            file_info(p, s, m, g->file);
            file_info(p, s, m, g->second);
        }
        add(p, SE_RECENT, b->recent, NULL, "按最近出现排序（关闭按次数）");
        add(p, SE_UNREAD, b->unread, NULL, "只显示新增错误");
    }
    unsigned limit = home ? SE_KINDS : SE_PAGE;
    uint32_t *page = &b->pages[b->screen];
    if (*page * limit >= n) *page = n ? (n-1)/limit : 0;
    if (n > limit) add(p, SE_NONE, 0, "页码", "%u / %u", *page+1, (n+limit-1)/limit);
    if (*page) add(p, SE_PREV, 0, NULL, "上一页");
    for (unsigned i = *page*limit; i<n && i<(*page+1)*limit; ++i) ranked_row(p, &b->ranks[i], b->screen, s, m);
    if ((*page+1)*limit < n) add(p, SE_NEXT, 0, NULL, "下一页");
    if (!n) add(p, SE_NONE, 0, NULL, "%s", b->unread ? "暂无新增错误" : "暂无记录");
    if (!home) {
        add(p, SE_HOME, 0, NULL, "返回错误概览");
        return;
    }
    add(p, SE_MODS, 0, NULL, "按 Mod 候选查看");
    add(p, SE_MD, 0, NULL, "导出全部 · 脱敏 Markdown");
    add(p, SE_JSON, 0, NULL, "导出全部 · 脱敏 JSON");
    if (report_notice) add(p, SE_NONE, 0, NULL, "%s", b->notice);
    add(p, SE_NONE, 0, NULL, "按落盘记录计数 · 含可用的历史分段");
    if (r->full_at_start) add(p, SE_NONE, 0, NULL, "开始时轮转已满，更早记录可能缺失");
    if (r->gaps) add(p, SE_NONE, 0, "日志不连续", "%llu 处", r->gaps);
    if (s->summaries) add(p, SE_NONE, 0, "另有过滤摘要", "%llu 条", s->summaries);
    if (s->invalid) add(p, SE_NONE, 0, "无法解析", "%llu 条", s->invalid);
    if (s->repaired) add(p, SE_NONE, 0, "编码已修复", "%llu 条", s->repaired);
    if (s->dropped) add(p, SE_NONE, 0, "超限未归类", "%llu 次", s->dropped);
    if (m->partial) add(p, SE_NONE, 0, NULL, "播放集信息不完整，来源仅供参考");
    if (m->next_file <= s->files) add(p, SE_NONE, 0, "正在匹配文件", "%u / %u", m->next_file-1, s->files);
    if (s->boundaries) add(p, SE_NONE, 0, "最近重置后读入", "%llu 次", s->total-s->last_reset);
}
