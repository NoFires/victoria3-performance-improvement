/* SPDX-License-Identifier: MIT
 * Private model for the script errors plugin. Only the single background
 * job owns these structures. Zero-initialize before use. IDs start at 1.
 */
#ifndef V3MF_SCRIPT_ERRORS_H
#define V3MF_SCRIPT_ERRORS_H
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "v3mf_log_filter.h"

enum {
    SE_MAX = 32768, SE_SLOTS = 2 * SE_MAX, SE_RECORD = 16384,
    SE_PATH = 1024, SE_ROOTS = 128, SE_BUDGET = 256 * 1024,
    SE_SEGMENTS = 6, SE_ARENA = 24 * 1024 * 1024
};
typedef enum {
    SE_SCRIPT, SE_TRIGGER, SE_EFFECT, SE_SCOPE, SE_SYNTAX, SE_DATABASE,
    SE_GUI, SE_LOCALIZATION, SE_RESOURCE, SE_OTHER, SE_KINDS
} SeKind;

typedef struct {
    const char *name;                  /* validated game-relative path */
    uint32_t matches[SE_ROOTS / 32], hits;
    int resolved;
} SeFile;

static inline int se_matches(const SeFile *f, unsigned root) {
    return root < SE_ROOTS && (f->matches[root/32] & (1u << (root%32))) != 0;
}

/* Playset order predicts the search order, not actual mounted files. */
static inline unsigned se_preferred(const SeFile *f) {
    for (unsigned i = SE_ROOTS; i; --i) if (se_matches(f, i-1)) return i-1;
    return SE_ROOTS;
}

typedef struct {
    SeKind kind;
    uint32_t file, second;
} SeGroup;

typedef struct {
    const char *source, *text; /* engine source and local diagnostic text */
    uint64_t total, seen, last_seq, current;
    uint32_t group, line, line_file;
    char first[9], last[9];
} SeEntry;

typedef struct {
    uint64_t total, dropped, summaries, invalid, repaired, boundaries, last_reset;
    uint32_t count, files, groups, used;
    SeEntry entries[SE_MAX + 1];
    SeFile paths[SE_MAX + 1];
    SeGroup buckets[SE_MAX + 1];
    uint32_t by_text[SE_SLOTS], by_path[SE_SLOTS], by_group[SE_SLOTS];
    char arena[SE_ARENA];
} SeStore;

_Static_assert(sizeof(SeStore) <= 32u * 1024u * 1024u, "error storage budget");

typedef struct {
    char line[SE_RECORD], record[SE_RECORD], source[128], time[9];
    size_t fill, length;
    int active, malformed, bad_line, historical;
} SeParser;

typedef struct {
    DWORD volume, high, low;
    FILETIME created;
} SeIdentity;

typedef struct {
    SeIdentity id;
    uint64_t offset;
    unsigned char tail[64];
    SeParser parser;
    uint64_t gaps;
    int started, full_at_start, waiting, backlog, retry, quiet, active_seen;
    V3PerfLogCounts live; /* separate from the rotating file counters */
    unsigned char buffer[SE_BUDGET];
} SeReader;

typedef struct {
    wchar_t dir[SE_PATH];
    char label[192];
    int uncertain;
} SeRoot;

typedef struct {
    SeRoot roots[SE_ROOTS]; /* zero is reserved for the base game */
    uint32_t count, next_file, next_root;
    int partial, replacement;
} SeMods;

enum { SE_RADIUS = 3, SE_LINES = 2*SE_RADIUS+1, SE_COLUMNS = 512, SE_SCAN_LIMIT = 8*1024*1024 };
typedef struct {
    uint32_t first, target, count;
    char text[SE_LINES][SE_COLUMNS];
    const char *error;
    int clipped;
    BY_HANDLE_FILE_INFORMATION stamp;
} SeSource;

typedef struct {
    wchar_t exe[SE_PATH], file[SE_PATH];
    BY_HANDLE_FILE_INFORMATION program, script;
    uint32_t line;
} SeEditor;

typedef struct {
    uint64_t before, now;
    uint32_t id;
} SeChange;
typedef struct {
    SeChange items[SE_MAX];
    uint32_t count, added, recurring, missing[SE_KINDS], absent;
    uint64_t before, now;
    SYSTEMTIME saved;
} SeComparison;

extern const char *const se_labels[SE_KINDS];
void se_feed(SeParser *p, SeStore *s, const void *bytes, size_t n);
void se_flush(SeParser *p, SeStore *s);
void se_mark(SeStore *s, int kind, uint32_t entry);
int se_poll(SeReader *r, SeStore *s, const wchar_t *user);
int se_join(wchar_t out[SE_PATH], const wchar_t *dir, const wchar_t *name);
int se_local_path(const wchar_t *path, int missing_leaf);
void se_load_mods(SeMods *m, const wchar_t *user, const wchar_t *binaries);
void se_resolve(SeMods *m, SeStore *s, unsigned probes);
int se_text_file(const char *path);
int se_source_handle(HANDLE h, const wchar_t *expected);
int se_script_path(wchar_t path[SE_PATH], const SeMods *mods, const SeFile *file, uint32_t root);
void se_preview(SeSource *out, const SeMods *mods, const SeFile *file, uint32_t root, uint32_t line);
const char *se_editor_prepare(SeEditor *ed, const SeMods *mods, const SeFile *file,
                              uint32_t root, const SeSource *preview);
const char *se_editor_launch(SeEditor *ed);
const char *se_baseline(const wchar_t *framework, const SeStore *s, const SeReader *r,
                        SeComparison *out, int create);
const char *se_reason(const SeEntry *entry);
const char *se_advice(const SeEntry *entry, SeKind kind);
const char *se_object(const char *text, uint32_t *type, uint32_t *id);
int se_publish_stats(const SeStore *s, const SeReader *r, int marked);
static inline int se_read_counts(const V3PerfLogFilterV1 *filter, const SeEntry *e, V3PerfLogCounts *out) {
    if (!filter) return V3MF_ENOTFOUND;
    V3PerfLogKey key;
    int eligible = e && e->current && e->text && e->source;
    if (eligible) key = v3perf_log_key(e->source,e->text,strlen(e->text));
    out->struct_size = sizeof(*out);
    return filter->read(eligible ? &key : NULL,out);
}
int se_export(const wchar_t *framework, const SeStore *s, const SeReader *r,
              const SeMods *mods, const char *game, const char *host, int json,
              char *filename, size_t cap, const V3PerfLogFilterV1 *filter);
#endif
