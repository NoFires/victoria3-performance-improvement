/* SPDX-License-Identifier: MIT */
#include "errors.h"
#include <stdlib.h>

const char *const se_labels[SE_KINDS] = {
    "脚本系统", "条件 Trigger", "效果 Effect", "作用域 Scope", "语法",
    "数据库", "界面与数据绑定", "本地化", "文件与资源", "其他"
};

static const char *find_ci(const char *s, const char *needle) {
    size_t n = strlen(needle);
    for (; *s; ++s) if (!_strnicmp(s, needle, n)) return s;
    return NULL;
}

static SeKind classify(const char *src, const char *body) {
    if (strstr(src, "localiz") || strstr(src, "localis") || find_ci(body, "duplicate localization key"))
        return SE_LOCALIZATION;
    if (strstr(src, "lexer.") || strstr(src, "persistent_reader.") || find_ci(body, "unexpected token"))
        return SE_SYNTAX;
    if (strstr(src, "gui_") || strstr(src, "pdx_data_") || find_ci(body, ".gui:")) return SE_GUI;
    if (strstr(src, "gfx_") || find_ci(body, "could not open file") || find_ci(body, "missing texture"))
        return SE_RESOURCE;
    if (find_ci(body, "scope") || find_ci(body, "event target")) return SE_SCOPE;
    if (strstr(src, "script_system") && find_ci(body, "script system error")) return SE_SCRIPT;
    if (strstr(src, "trigger") || find_ci(body, "trigger")) return SE_TRIGGER;
    if (strstr(src, "effect") || find_ci(body, "effect")) return SE_EFFECT;
    if (strstr(src, "database") || find_ci(body, "database") || find_ci(body, "duplicate definition"))
        return SE_DATABASE;
    if (strstr(src, "script") || find_ci(body, "script error")) return SE_SCRIPT;
    return SE_OTHER;
}

/* Only infer paths under known game directories. Quoted filenames may
 * themselves contain spaces, apostrophes and non-ASCII characters. */
static const char *const dirs[] = {
    "common", "events", "decisions", "history", "localization", "gui", "gfx",
    "map_data", "map", "music", "sound", "interface", "input", "scripted_effects"
};
static const char *const suffixes[] = {
    ".txt", ".gui", ".yml", ".gfx", ".asset", ".lua", ".dds", ".png", ".json", ".tga"
};

static int valid_relative(const char *s) {
    if (!*s || strpbrk(s, ":*?\"<>|")) return 0;
    for (const char *a = s; a; ) {
        const char *slash = strchr(a, '/');
        size_t n = slash ? (size_t)(slash - a) : strlen(a);
        if (!n || a[n-1] == ' ' || a[n-1] == '.' || a[0] == ' ') return 0;
        size_t stem = strcspn(a, "./");
        if (stem == 3 && (!_strnicmp(a,"con",3) || !_strnicmp(a,"prn",3) ||
                          !_strnicmp(a,"aux",3) || !_strnicmp(a,"nul",3))) return 0;
        if (stem == 4 && (!_strnicmp(a,"com",3) || !_strnicmp(a,"lpt",3))) return 0;
        a = slash ? slash + 1 : NULL;
    }
    return 1;
}

int se_text_file(const char *path) {
    if (!path || !valid_relative(path) || strchr(path,'\\')) return 0;
    const char *sep = strchr(path, '/'), *ext = strrchr(path, '.');
    if (!sep || !ext || ext <= sep) return 0;
    for (size_t i=0; i<sizeof(dirs)/sizeof(*dirs); ++i) {
        if (strlen(dirs[i]) != (size_t)(sep-path) || _strnicmp(path,dirs[i],sep-path)) continue;
        return !_stricmp(ext, ".txt") || !_stricmp(ext, ".gui") || !_stricmp(ext, ".yml") ||
               !_stricmp(ext, ".gfx") || !_stricmp(ext, ".asset") || !_stricmp(ext, ".lua") ||
               !_stricmp(ext, ".json");
    }
    return 0;
}

static uint32_t line_number(const char *s) {
    while (*s == ' ' || *s == '\t') ++s;
    if (*s < '0' || *s > '9') return 0;
    unsigned long long line = strtoull(s, NULL, 10);
    return line <= INT32_MAX ? (uint32_t)line : 0;
}

static const char *extract_path(const char *body, char *path, uint32_t *line) {
    for (const char *s = body; *s; ++s) {
        if (s != body && !strchr(" \t\n'\"([=", s[-1])) continue;
        size_t i = 0;
        for (; i < sizeof(dirs)/sizeof(*dirs); ++i) {
            size_t n = strlen(dirs[i]);
            if (!_strnicmp(s, dirs[i], n) && (s[n] == '/' || s[n] == '\\')) break;
        }
        if (i == sizeof(dirs)/sizeof(*dirs)) continue;
        for (const char *p = s; *p && p - s < SE_PATH-1; ++p) {
            if ((unsigned char)*p < 32 || strchr(":*?\"<>|", *p)) break;
            if (*p != '.') continue;
            for (size_t j = 0; j < sizeof(suffixes)/sizeof(*suffixes); ++j) {
                size_t n = strlen(suffixes[j]);
                if (_strnicmp(p, suffixes[j], n)) continue;
                const char *end = p + n;
                if (end - s >= SE_PATH || !strchr(" \t\r\n:'\",.)]}", *end)) continue;
                memcpy(path, s, (size_t)(end - s));
                path[end - s] = 0;
                for (char *q = path; *q; ++q) if (*q == '\\') *q = '/';
                if (!valid_relative(path)) { path[0] = 0; return NULL; }
                if (line) {
                    if (*end == ':') *line = line_number(end + 1);
                    else {
                        const char *q = end + strspn(end, " \t,'\"");
                        if (!_strnicmp(q, "near ", 5)) q += 5;
                        if (!_strnicmp(q, "line", 4)) *line = line_number(q + 4 + (q[4] == ':'));
                    }
                }
                return end;
            }
        }
    }
    return NULL;
}

static uint32_t hash_string(uint32_t h, const char *text) {
    for (; *text; ++text) h = (h ^ (unsigned char)*text) * 16777619u;
    return h;
}

static char *save(SeStore *s, const char *text) {
    size_t n = strlen(text) + 1;
    if (n > SE_ARENA - s->used) return NULL;
    char *dst = s->arena + s->used;
    memcpy(dst, text, n);
    s->used += (uint32_t)n;
    return dst;
}

static uint32_t path_id(SeStore *s, const char *name) {
    if (!*name) return 0;
    uint32_t pos = hash_string(2166136261u, name) % SE_SLOTS;
    while (s->by_path[pos]) {
        uint32_t i = s->by_path[pos];
        if (!strcmp(name, s->paths[i].name)) return i;
        pos = (pos + 1) % SE_SLOTS;
    }
    if (s->files >= SE_MAX) return 0;
    const char *key = save(s, name);
    if (!key) return 0;
    s->paths[++s->files].name = key;
    return s->by_path[pos] = s->files;
}

static uint32_t group_id(SeStore *s, SeKind kind, const char *body, SeEntry *entry) {
    char path[SE_PATH] = {0}, other[SE_PATH] = {0};
    const char *where = find_ci(body, "Script location:");
    entry->line = 0;
    uint32_t second_line = 0;
    const char *end = extract_path(where ? where : body, path, &entry->line);
    if (end && kind == SE_LOCALIZATION) extract_path(end, other, &second_line);
    uint32_t a = path_id(s, path), b = path_id(s, other);
    if ((*path && !a) || (*other && !b)) return 0;
    /* Sorting a pair for grouping must not transfer the line to its peer. */
    entry->line_file = entry->line ? a : second_line ? b : 0;
    if (!entry->line) entry->line = second_line;
    if (b && b < a) { uint32_t swap = a; a = b; b = swap; }
    uint32_t pos = (a * 2654435761u + b * 37u + kind) % SE_SLOTS;
    while (s->by_group[pos]) {
        uint32_t id = s->by_group[pos];
        const SeGroup *g = &s->buckets[id];
        if (g->kind == kind && g->file == a && g->second == b) return id;
        pos = (pos + 1) % SE_SLOTS;
    }
    if (s->groups == SE_MAX) return 0;
    s->buckets[++s->groups] = (SeGroup){kind, a, b};
    return s->by_group[pos] = s->groups;
}

static void commit_record(SeParser *p, SeStore *s) {
    if (!p->active) return;
    p->active = 0;
    /* A localization diagnostic may itself quote a broken byte sequence.
     * Repair it with U+FFFD for display while preserving the event. */
    if (!p->malformed && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p->record, -1, NULL, 0)) {
        wchar_t wide[SE_RECORD];
        int n = MultiByteToWideChar(CP_UTF8, 0, p->record, -1, wide, SE_RECORD);
        int bytes = n ? WideCharToMultiByte(CP_UTF8, 0, wide, n, p->record, SE_RECORD, NULL, NULL) : 0;
        if (bytes) { p->length = (size_t)bytes - 1; ++s->repaired; }
        else p->malformed = 1;
    }
    if (p->malformed) {
        ++s->invalid;
        return;
    }
    /* Suppression summaries are cumulative, truncated and may span many
     * different originals. They never constitute another occurrence. */
    if (!strncmp(p->record, "[v3perf log_filter] suppressed=", sizeof("[v3perf log_filter] suppressed=")-1)) {
        ++s->summaries;
        return;
    }
    ++s->total;
    uint32_t pos = hash_string(hash_string(2166136261u, p->source), p->record) % SE_SLOTS;
    SeEntry *e;
    while (s->by_text[pos]) {
        e = &s->entries[s->by_text[pos]];
        if (!strcmp(e->source, p->source) && !strcmp(e->text, p->record)) goto found;
        pos = (pos + 1) % SE_SLOTS;
    }
    if (s->count >= SE_MAX || s->used + p->length + strlen(p->source) + 2 > SE_ARENA) {
        ++s->dropped;
        return;
    }
    e = &s->entries[s->count+1];
    e->group = group_id(s, classify(p->source, p->record), p->record, e);
    if (!e->group || s->used + p->length + strlen(p->source) + 2 > SE_ARENA) {
        ++s->dropped;
        return;
    }
    e->source = save(s, p->source);
    e->text = save(s, p->record);
    memcpy(e->first, p->time, sizeof(e->first));
    s->by_text[pos] = ++s->count;
found:
    ++e->total;
    if (!p->historical) ++e->current;
    e->last_seq = s->total;
    memcpy(e->last, p->time, sizeof(e->last));
}

void se_mark(SeStore *s, int kind, uint32_t entry) {
    for (uint32_t i = 1; i <= s->count; ++i) {
        SeEntry *e = &s->entries[i];
        if (entry && entry != i) continue;
        if (kind >= 0 && (int)s->buckets[e->group].kind != kind) continue;
        e->seen = e->total;
    }
}

/* Victoria writes one timestamp per event. Do not parse the engine's C++
 * line number as a mod location, or split continuation lines into errors. */
static const char *header(const char *s, char *source) {
    if (strlen(s) < 10 || s[0]!='[' || s[3]!=':' || s[6]!=':' || s[9]!=']') return NULL;
    for (int i = 1; i < 9; ++i) if (i%3 && (s[i] < '0' || s[i] > '9')) return NULL;
    s += 10;
    source[0] = 0;
    if (*s == '[') {
        const char *q = strchr(s, ']');
        if (q && q[1] == ':' && q-s < 128 && memchr(s, ':', (size_t)(q-s))) {
            memcpy(source, s+1, (size_t)(q-s-1));
            source[q-s-1] = 0;
            s = q + 2;
        }
    }
    return s + strspn(s, " \t");
}

static void complete_line(SeParser *p, SeStore *s) {
    while (p->fill && strchr("\r \t", p->line[p->fill-1])) --p->fill;
    p->line[p->fill] = 0;
    const char *line = p->line;
    if (!strncmp(line, "\xef\xbb\xbf", 3)) line += 3;
    char src[128];
    const char *body = header(line, src);
    if (body) {
        commit_record(p, s);
        p->active = 1;
        p->malformed = !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, NULL, 0);
        p->length = 0;
        p->record[0] = 0;
        strcpy(p->source, src);
        memcpy(p->time, line+1, 8);
        p->time[8] = 0;
    } else {
        body = line + strspn(line, " \t");
    }
    if (p->active) {
        size_t n = strlen(body);
        size_t newline = p->length && n;
        if (p->bad_line || p->length + newline + n >= sizeof(p->record)) p->malformed = 1;
        if (!p->malformed && n) {
            if (newline) p->record[p->length++] = '\n';
            memcpy(p->record + p->length, body, n+1);
            p->length += n;
        }
    } else if (*body || p->bad_line) ++s->invalid;
    p->fill = p->bad_line = 0;
}

void se_feed(SeParser *p, SeStore *s, const void *bytes, size_t n) {
    const unsigned char *data = bytes;
    for (size_t i = 0; i < n; ++i) {
        if (data[i] == '\n') complete_line(p, s);
        else if (p->fill >= sizeof(p->line)-1) p->bad_line = 1;
        else {
            if (!data[i]) p->bad_line = 1;
            p->line[p->fill++] = data[i] ? (char)data[i] : '?';
        }
    }
}

/* A final unterminated line is valid only after the segment is sealed. */
void se_flush(SeParser *p, SeStore *s) {
    if (p->fill || p->bad_line) complete_line(p, s);
    commit_record(p, s);
}
