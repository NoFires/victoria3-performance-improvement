/* SPDX-License-Identifier: MIT */
#include "view.h"
#include <stdarg.h>
#include <stdlib.h>

void se_navigate(SeBrowser *b, SeInput in, SeStore *s) {
    b->notice[0] = 0;
    if (b->screen == SE_RESULTS_PAGE && (in.action == SE_BACK || in.action == SE_HOME))
        se_search_cancel(&b->search);
    if (b->screen == SE_EDITOR_CONFIRM && in.action != SE_LAUNCH)
        memset(&b->editor,0,sizeof(b->editor));
    if (b->screen == SE_CODE && (in.action == SE_BACK || in.action == SE_LAYERS || in.action == SE_HOME)) {
        memset(&b->source,0,sizeof(b->source));
        memset(&b->reference,0,sizeof(b->reference));
    }
    switch (in.action) {
    case SE_HOME:
        b->screen = SE_OVERVIEW;
        b->from_search = b->from_detail = 0;
        b->kind = b->mod = -1;
        break;
    case SE_MODS: b->screen = SE_PLAYSET; break;
    case SE_BY_KIND: case SE_BY_MOD:
        b->kind = in.action == SE_BY_KIND ? (int)in.arg : -1;
        b->mod = in.action == SE_BY_MOD ? (int)in.arg : -1;
        b->screen = SE_FILES;
        break;
    case SE_GROUP: b->group = in.arg; b->screen = SE_ITEMS; break;
    case SE_SELECT:
        b->from_diff = b->screen == SE_DIFF;
        b->entry = in.arg;
        b->screen = SE_DETAIL;
        break;
    case SE_LAYERS: b->file = in.arg; b->screen = SE_COPIES; break;
    case SE_PREVIEW: case SE_OPEN_COPY:
        b->from_search = 0;
        b->from_copies = b->screen == SE_COPIES;
        if (in.action == SE_PREVIEW) {
            b->file = in.arg;
            b->root = se_preferred(&s->paths[b->file]);
        } else b->root = in.arg;
        b->screen = SE_CODE;
        break;
    case SE_RELOAD: break;
    case SE_SEARCH: case SE_SUGGEST: case SE_QUERY:
        b->from_detail = in.action != SE_QUERY && b->screen == SE_DETAIL;
        b->screen = SE_RESULTS_PAGE;
        break;
    case SE_PASTE: case SE_RESCAN: break;
    case SE_HIT: {
        if (b->screen != SE_RESULTS_PAGE || b->search.running || in.arg >= b->search.count) return;
        const SeSymbol *h = &b->search.hits[in.arg];
        b->from_search = 1;
        b->hit = in.arg;
        b->root = h->root;
        b->symbol_file = (SeFile){.name=h->path,.hits=1,.resolved=1};
        b->symbol_file.matches[b->root/32] = 1u << (b->root%32);
        b->screen = SE_CODE;
        break;
    }
    case SE_EDITOR: case SE_LAUNCH: return; /* validation decides the next screen */
    case SE_COMPARE: b->screen = SE_DIFF; break;
    case SE_SAVE: b->screen = SE_CONFIRM; break;
    case SE_WRITE: b->screen = SE_OVERVIEW; break;
    case SE_BACK:
        if (b->screen == SE_EDITOR_CONFIRM) b->screen = SE_CODE;
        else if (b->screen == SE_RESULTS_PAGE) b->screen = b->from_detail ? SE_DETAIL : SE_OVERVIEW;
        else if (b->screen == SE_CODE) {
            b->screen = b->from_search ? SE_RESULTS_PAGE : b->from_copies ? SE_COPIES : SE_DETAIL;
        } else if (b->screen == SE_CONFIRM) b->screen = SE_DIFF;
        else if (b->screen == SE_DIFF) b->screen = SE_OVERVIEW;
        else if (b->screen == SE_DETAIL && b->from_diff) b->screen = SE_DIFF;
        else if (b->screen == SE_FILES) b->screen = b->mod >= 0 ? SE_PLAYSET : SE_OVERVIEW;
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
            /* Union the two paths, so a mod providing both counts once. */
            const SeFile *a = &s->paths[g->file], *c = &s->paths[g->second];
            int known = (a->resolved && a->hits) || (c->resolved && c->hits);
            for (unsigned j=known ? 0 : SE_UNKNOWN; j <= SE_UNKNOWN; ++j) {
                if (j == SE_UNKNOWN ? known : !((a->resolved && se_matches(a,j)) ||
                                                 (c->resolved && se_matches(c,j)))) continue;
                if (b->screen == SE_PLAYSET) accumulate(&b->ranks[j], e, b->recent);
                else if (j == (unsigned)b->mod) accumulate(&b->ranks[e->group], e, b->recent);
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
    uint32_t mod = se_preferred(f);
    char label[64];
    snprintf(label, sizeof(label), "%s  %s%u", f->hits == 1 ? "唯一匹配" : "优先候选", mod ? "M" : "#", mod);
    add(p, SE_NONE, 0, label, "%s", mod_label(m,mod));
}

static void file_actions(SeView *p, const SeStore *s, const SeEntry *e, unsigned file) {
    const SeFile *f = &s->paths[file];
    if (!file || !f->resolved || !f->hits) return;
    if (se_text_file(f->name)) {
        if (e->line_file == file) add(p,SE_PREVIEW,file,NULL,"预览源码  ·  F%u 第 %u 行",file,e->line);
        else add(p,SE_PREVIEW,file,NULL,"预览文件开头  ·  F%u 无行号",file);
    }
    add(p,SE_LAYERS,file,NULL,"覆盖关系  ·  F%u  共 %u 个来源",file,f->hits);
}

static const char *se_target(const SeStore *s, unsigned index, uint32_t *type, uint32_t *id) {
    *type = *id = 0;
    if (!index || index > s->count) return NULL;
    const SeEntry *e = &s->entries[index];
    return e->current && e->last_seq > s->last_reset ? se_object(e->text,type,id) : NULL;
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

static void wrapped(SeView *p, const char *text) {
    char line[SE_WIDTH];
    for (int i=0; *text && i<16; ++i) {
        text = wrap_line(text,line);
        add(p,SE_NONE,0,NULL,"%s",line);
    }
    if (*text) add(p,SE_NONE,0,NULL,"…");
}

static void copies(SeView *p, const SeBrowser *b, const SeStore *s, const SeMods *m) {
    const SeFile *f = &s->paths[b->file];
    const uint32_t top = se_preferred(f), page = b->pages[SE_COPIES];
    add(p,SE_NONE,0,"同路径来源","%u 份  ·  第 %u / %u 页",f->hits,page+1,(f->hits+SE_PAGE-1)/SE_PAGE);
    wrapped(p,f->name);
    add(p,SE_NONE,0,NULL,"按播放集从后往前推断，未核实实际挂载");
    if (m->partial) add(p,SE_NONE,0,NULL,"播放集不完整，可能遗漏其他来源");
    if (m->replacement) add(p,SE_NONE,0,NULL,"播放集含目录替换声明，请核对作用范围");
    if (page) add(p,SE_PREV,0,NULL,"上一页");
    unsigned n = 0;
    int text = se_text_file(f->name);
    for (uint32_t i=m->count; i && n<(page+1)*SE_PAGE; --i) {
        unsigned root = i-1;
        if (!se_matches(f,root) || n++ < page*SE_PAGE) continue;
        const char *status = f->hits == 1 ? "唯一匹配" : root == top ? "优先候选" : "可能被覆盖";
        add(p,text ? SE_OPEN_COPY : SE_NONE,root,NULL,"%s  %s%u  %s",status,root?"M":"#",root,mod_label(m,root));
        if (m->roots[root].uncertain) add(p,SE_NONE,0,NULL,"此 Mod 的元数据缺失或无法解析");
    }
    if ((page+1)*SE_PAGE < f->hits) add(p,SE_NEXT,0,NULL,"下一页");
    add(p,SE_NONE,0,NULL,"%s",text ? "选择来源可查看该副本的同一行" : "该资源类型不支持文本预览");
}

static void code(SeView *p, const SeBrowser *b, const SeStore *s, const SeMods *m) {
    const SeSource *v = &b->source;
    uint32_t part = b->pages[SE_CODE], start = part*10, n = 0;
    add(p,SE_NONE,0,"本地源码  ·  只读","%s%u  %s",b->root?"M":"#",b->root,mod_label(m,b->root));
    if (b->from_search) wrapped(p,b->search.hits[b->hit].name);
    wrapped(p,b->from_search ? b->symbol_file.name : s->paths[b->file].name);
    if (v->error) wrapped(p,v->error);
    else {
        int located = b->from_search || s->entries[b->entry].line_file == b->file;
        if (!located) add(p,SE_NONE,0,NULL,"日志未指明该文件行号，显示开头");
        if (part) add(p,SE_LESS_TEXT,0,NULL,"上一段");
        for (uint32_t i=0; i<v->count; ++i) {
            const char *src = v->text[i];
            int first = 1;
            do {
                char segment[SE_WIDTH];
                src = wrap_line(src,segment);
                if (n >= start && n < start+10) {
                    uint32_t line = v->first+i;
                    if (first) add(p,SE_NONE,0,NULL,"%s %u   %s",located && line==v->target ? "▶" : " ",line,segment);
                    else add(p,SE_NONE,0,NULL,"     ↳  %s",segment);
                }
                ++n;
                first = 0;
            } while (*src);
        }
        if (n > start+10) add(p,SE_MORE_TEXT,0,NULL,"下一段");
        if (v->clipped) add(p,SE_NONE,0,NULL,"超长内容已截断");
        const SeSource *ref = &b->reference;
        if (ref->error) add(p,SE_NONE,0,NULL,"优先候选无法对照 · %s",ref->error);
        else if (ref->count) {
            const char *top = ref->text[ref->target-ref->first];
            const char *local = v->text[v->target-v->first];
            unsigned root = se_preferred(&s->paths[b->file]);
            add(p,SE_NONE,0,NULL,"对照优先候选 M%u  ·  第 %u 行",root,v->target);
            if (ref->clipped || v->clipped) add(p,SE_NONE,0,NULL,"预览存在截断，仅供手动核对");
            else add(p,SE_NONE,0,NULL,"目标行显示文本%s",strcmp(local,top) ? "不同" : "相同");
            wrapped(p,*top ? top : "（空行）");
        }
    }
    add(p,SE_RELOAD,0,NULL,"重新读取当前副本");
    if (!v->error) add(p,SE_EDITOR,0,NULL,"用 VS Code 定位第 %u 行…",v->target);
    if (!b->from_search && !b->from_copies && s->paths[b->file].hits > 1)
        add(p,SE_LAYERS,b->file,NULL,"切换来源  ·  查看覆盖关系");
    add(p,SE_NONE,0,NULL,"当前磁盘内容可能与报错时不同");
}

static void comparison(SeView *p, const SeBrowser *b, const SeStore *s) {
    const SeComparison *d = &b->diff;
    const SYSTEMTIME *t = &d->saved;
    if (b->diff_error) wrapped(p,b->diff_error);
    else {
        add(p,SE_NONE,0,"基线时间","%04u-%02u-%02u %02u:%02u",t->wYear,t->wMonth,t->wDay,t->wHour,t->wMinute);
        add(p,SE_NONE,0,"活动日志  ·  次数","%llu → %llu",d->before,d->now);
        add(p,SE_NONE,0,NULL,"新增 %u 条   复现 %u 条   未再见 %u 条",d->added,d->recurring,d->absent);
        add(p,SE_NONE,0,NULL,"仅比较已采集部分，未再见不代表已修复");
    }
    add(p,SE_COMPARE,0,NULL,"刷新对比");
    if (!b->diff_error) {
        uint32_t page = b->pages[SE_DIFF];
        if (page) add(p,SE_PREV,0,NULL,"上一页");
        for (uint32_t i=page*SE_PAGE; i<d->count && i<(page+1)*SE_PAGE; ++i) {
            const SeChange *c = &d->items[i];
            const SeEntry *e = &s->entries[c->id];
            add(p,SE_SELECT,c->id,NULL,"%s %llu→%llu   E%u  %s",c->before ? "复现" : "新增",
                c->before,c->now,c->id,basename_of(s,s->buckets[e->group].file));
        }
        if ((page+1)*SE_PAGE < d->count) add(p,SE_NEXT,0,NULL,"下一页");
        for (int i=0; i<SE_KINDS; ++i) if (d->missing[i])
            add(p,SE_NONE,0,se_labels[i],"本次未见 %u 条",d->missing[i]);
    }
    add(p,SE_SAVE,0,NULL,"将本次活动日志设为基线…");
}

static void detail(SeView *p, SeBrowser *b, const SeStore *s, const SeMods *m, const V3PerfLogCounts *live) {
    const SeEntry *e = &s->entries[b->entry];
    const SeGroup *g = &s->buckets[e->group];
    add(p, SE_NONE, 0, se_labels[g->kind], "E%u  ·  落盘 %llu 次  +%llu", b->entry, e->total, e->total-e->seen);
    if (live->matches)
        add(p,SE_NONE,0,"本次过滤前","%llu 次 · 抑制 %llu",live->matches,live->matches_suppressed);
    if (e->line) add(p, SE_NONE, 0, "脚本行号", "%u", e->line);
    file_info(p, s, m, g->file);
    file_actions(p,s,e,g->file);
    file_info(p, s, m, g->second);
    file_actions(p,s,e,g->second);
    if (live->matches) {
        add(p,SE_NONE,0,NULL,"按引擎来源和正文匹配 · 不含豁免项");
    } else if (live->struct_size) add(p,SE_NONE,0,NULL,"无本次过滤匹配 · 仅显示落盘次数");
    add(p,SE_NONE,0,NULL,"排查建议  ·  %s",se_reason(e));
    wrapped(p,se_advice(e,g->kind));
    if (b->inspector) {
        const char *name = se_target(s,b->entry,&p->target_type,&p->target_id);
        if (name) add(p,SE_INSPECT,0,NULL,"查看当前战局  ·  %s 0x%08X",name,p->target_id);
        else add(p,SE_INSPECT,0,NULL,"打开对象检查器  ·  玩家概览");
    }
    add(p, SE_NONE, 0, "首次 / 最近", "%s / %s", e->first, e->last);
    add(p, SE_MARK_ENTRY, b->entry, NULL, "标记此条已读");
    char symbol[SE_TERM];
    if (se_suggestion(symbol,e->text)) add(p,SE_SUGGEST,0,NULL,"查找定义  ·  %s",symbol);
    add(p,SE_SEARCH,0,NULL,"搜索事件和脚本符号");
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

static void search_page(SeView *p, SeBrowser *b, const SeMods *m) {
    const SeSearch *s = &b->search;
    add(p,SE_PASTE,0,NULL,"读取剪贴板中的单个符号并搜索");
    add(p,SE_NONE,0,NULL,"或输入命令  v3errors find <名称或片段>");
    if (!*s->query) {
        add(p,SE_NONE,0,NULL,"例如  v3errors find 1848.1");
        add(p,SE_NONE,0,NULL,"查找当前播放集中的顶层定义");
        return;
    }
    add(p,SE_NONE,0,"搜索", "%s",s->query);
    add(p,SE_NONE,0,s->running ? "正在查找…" : "查找完成","%u 个文件 · %u 处",s->files,s->found);
    if (s->running) { add(p,SE_BACK,0,NULL,"取消搜索"); return; }
    if (s->limited || s->skipped || m->partial)
        add(p,SE_NONE,0,NULL,"搜索范围不完整 · 跳过 %u 项",s->skipped);
    if (s->found > s->count) add(p,SE_NONE,0,NULL,"展示 %u 处，请缩小搜索范围",s->count);
    unsigned page = b->pages[SE_RESULTS_PAGE], start = page*SE_PAGE;
    if (s->count > SE_PAGE) add(p,SE_NONE,0,"页码","%u / %u",page+1,(s->count+SE_PAGE-1)/SE_PAGE);
    if (page) add(p,SE_PREV,0,NULL,"上一页");
    for (unsigned i=start; i<start+SE_PAGE && i<s->count; ++i) {
        const SeSymbol *h = &s->hits[i];
        add(p,SE_HIT,i,NULL,"%s  ·  %s",se_symbol_kind(h->kind),h->name);
        add(p,SE_NONE,0,NULL,"%s%u  ·  %s  ·  第 %u 行",h->root?"M":"#",h->root,mod_label(m,h->root),h->line);
        add(p,SE_NONE,0,NULL,"%s",h->path);
    }
    if (start+SE_PAGE < s->count) add(p,SE_NEXT,0,NULL,"下一页");
    if (!s->count) add(p,SE_NONE,0,NULL,"未找到定义，请核对名称与播放集");
    add(p,SE_RESCAN,0,NULL,"重新搜索当前磁盘副本");
}

static void editor_confirmation(SeView *p, const SeEditor *ed) {
    char path[SE_PATH*4];
    add(p,SE_NONE,0,NULL,"即将启动本机 VS Code，请核对程序和文件");
    const wchar_t *paths[] = {ed->exe,ed->file};
    for (unsigned i=0; i<2; ++i) {
        if (!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,paths[i],-1,path,sizeof(path),NULL,NULL)) return;
        add(p,SE_NONE,0,NULL,"%s",i ? "脚本" : "程序");
        const char *text = path;
        while (*text) {
            if (p->count >= V3MF_PANEL_MAX_ROWS-2) {
                add(p,SE_NONE,0,NULL,"路径过长，无法完整确认，请返回");
                return;
            }
            char line[SE_WIDTH];
            text = wrap_line(text,line);
            add(p,SE_NONE,0,NULL,"%s",line);
        }
    }
    add(p,SE_LAUNCH,0,NULL,"确认打开  ·  第 %u 行",ed->line);
    add(p,SE_BACK,0,NULL,"取消");
}

void se_render(SeView *p, SeBrowser *b, const SeStore *s, const SeReader *r, const SeMods *m) {
    memset(p, 0, sizeof(*p));
    int home = b->screen == SE_OVERVIEW;
    if (!home) add(p, SE_BACK, 0, NULL, "‹  返回上一级");
    int report_notice = home && (strstr(b->notice, "reports/") || strstr(b->notice, "导出失败"));
    if (*b->notice && !report_notice) add(p, SE_NONE, 0, NULL, "%s", b->notice);
    if (b->screen == SE_RESULTS_PAGE) { search_page(p,b,m); return; }
    if (b->screen == SE_EDITOR_CONFIRM) { editor_confirmation(p,&b->editor); return; }
    if (b->screen == SE_DETAIL) {
        detail(p, b, s, m, &r->live);
        return;
    }
    if (b->screen == SE_COPIES) { copies(p,b,s,m); return; }
    if (b->screen == SE_CODE) { code(p,b,s,m); return; }
    if (b->screen == SE_DIFF) { comparison(p,b,s); return; }
    if (b->screen == SE_CONFIRM) {
        add(p,SE_NONE,0,NULL,"保存后将替换上一次本地基线");
        add(p,SE_NONE,0,NULL,"仅记录活动日志的摘要、分类和次数");
        add(p,SE_NONE,0,NULL,"不写入原文、源码、路径或 Mod 名称");
        add(p,SE_WRITE,0,NULL,"确认保存基线");
        add(p,SE_BACK,0,NULL,"取消");
        return;
    }
    unsigned n = ranking(b, s);
    if (home) {
        uint64_t fresh = 0;
        for (unsigned i = 0; i < n; ++i) fresh += b->ranks[i].unread;
        add(p, SE_NONE, 0, "日志记录", "%llu 次 · %u 条", s->total, s->count);
        if (r->live.struct_size)
            add(p,SE_NONE,0,"本次过滤前 · err","%llu 次 · 抑制 %llu",r->live.errors,r->live.suppressed);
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
    add(p, SE_COMPARE, 0, NULL, "跨启动对比  ·  管理基线");
    add(p, SE_SEARCH, 0, NULL, "搜索事件和脚本符号");
    if (r->live.struct_size) {
        const V3PerfLogCounts *v = &r->live;
        add(p,SE_NONE,0,"含豁免 / 另计严重","%llu / %llu",v->exempt,v->critical);
        if (v->untracked) add(p,SE_NONE,0,"未分组的触发","%llu 次",v->untracked);
    } else add(p,SE_NONE,0,NULL,"过滤前计数不可用 · 仅统计日志");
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
