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

enum {
    SE_MAX = 32768, SE_SLOTS = 2 * SE_MAX, SE_RECORD = 16384,
    SE_PATH = 1024, SE_ROOTS = 128, SE_MATCHES = 4, SE_BUDGET = 256 * 1024,
    SE_SEGMENTS = 6, SE_ARENA = 24 * 1024 * 1024
};
typedef enum {
    SE_SCRIPT, SE_TRIGGER, SE_EFFECT, SE_SCOPE, SE_SYNTAX, SE_DATABASE,
    SE_GUI, SE_LOCALIZATION, SE_RESOURCE, SE_OTHER, SE_KINDS
} SeKind;

typedef struct {
    const char *name;                  /* validated game-relative path */
    uint16_t hits, matches[SE_MATCHES]; /* indexes into the playset */
    int resolved;
} SeFile;

typedef struct {
    SeKind kind;
    uint32_t file, second;
} SeGroup;

typedef struct {
    const char *source, *text; /* engine source and local diagnostic text */
    uint64_t total, seen, last_seq;
    uint32_t group, line;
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
    int active, malformed, bad_line;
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
    int started, full_at_start, waiting, backlog, retry, quiet;
    unsigned char buffer[SE_BUDGET];
} SeReader;

typedef struct {
    wchar_t dir[SE_PATH];
    char label[192];
} SeRoot;

typedef struct {
    SeRoot roots[SE_ROOTS]; /* zero is reserved for the base game */
    uint32_t count, next_file, next_root;
    int partial;
} SeMods;

extern const char *const se_labels[SE_KINDS];
void se_feed(SeParser *p, SeStore *s, const void *bytes, size_t n);
void se_flush(SeParser *p, SeStore *s);
void se_mark(SeStore *s, int kind, uint32_t entry);
int se_poll(SeReader *r, SeStore *s, const wchar_t *user);
int se_join(wchar_t out[SE_PATH], const wchar_t *dir, const wchar_t *name);
int se_local_path(const wchar_t *path, int missing_leaf);
void se_load_mods(SeMods *m, const wchar_t *user, const wchar_t *binaries);
void se_resolve(SeMods *m, SeStore *s, unsigned probes);
int se_export(const wchar_t *framework, const SeStore *s, const SeReader *r,
              const SeMods *mods, const char *game, const char *host, int json,
              char *filename, size_t cap);
#endif
