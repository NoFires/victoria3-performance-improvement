/* SPDX-License-Identifier: MIT */
#ifndef V3MF_SCRIPT_ERRORS_SYMBOLS_H
#define V3MF_SCRIPT_ERRORS_SYMBOLS_H
#include "errors.h"

enum { SE_TERM=97, SE_RESULTS=240, SE_DEPTH=8 };
typedef struct {
    char name[SE_TERM], path[SE_PATH];
    uint32_t root, line, kind;
    int exact;
} SeSymbol;

typedef struct {
    char query[SE_TERM];
    SeSymbol hits[SE_RESULTS];
    unsigned count, found, files, skipped, root, kind, depth, probes;
    uint64_t bytes;
    int running, limited;
    HANDLE iter[SE_DEPTH];
    wchar_t rel[SE_DEPTH][SE_PATH];
} SeSearch;

int se_query(char out[SE_TERM], const char *text);
int se_clipboard_query(char out[SE_TERM]);
int se_suggestion(char out[SE_TERM], const char *text);
void se_search_start(SeSearch *search, const SeMods *mods, const char *query);
void se_search_cancel(SeSearch *search);
void se_search_step(SeSearch *search, const SeMods *mods);
const char *se_symbol_kind(unsigned kind);
#endif
