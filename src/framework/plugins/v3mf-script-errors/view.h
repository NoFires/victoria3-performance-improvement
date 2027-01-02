/* SPDX-License-Identifier: MIT */
#ifndef V3MF_SCRIPT_ERRORS_VIEW_H
#define V3MF_SCRIPT_ERRORS_VIEW_H
#include "errors.h"
#include "v3mf_panel.h"

enum { SE_PAGE = 6, SE_WIDTH = V3MF_PANEL_MAX_TEXT+1, SE_UNKNOWN = SE_ROOTS };
typedef enum {
    SE_NONE, SE_HOME, SE_BACK, SE_BY_KIND, SE_MODS, SE_BY_MOD, SE_GROUP, SE_SELECT,
    SE_NEXT, SE_PREV, SE_UNREAD, SE_RECENT, SE_MARK_ALL, SE_MARK_KIND, SE_MARK_ENTRY,
    SE_MD, SE_JSON, SE_MORE_TEXT, SE_LESS_TEXT
} SeAction;

typedef struct {
    SeAction action;
    uint32_t arg, checked;
} SeInput;
typedef struct {
    SeInput input;
    char label[SE_WIDTH], value[SE_WIDTH];
} SeRow;
typedef struct {
    uint32_t count;
    SeRow rows[V3MF_PANEL_MAX_ROWS];
} SeView;
typedef struct {
    uint32_t id, distinct;
    uint64_t total, unread, score;
} SeRank;

typedef enum { SE_OVERVIEW, SE_PLAYSET, SE_FILES, SE_ITEMS, SE_DETAIL } SeScreen;

typedef struct {
    SeScreen screen;
    uint32_t pages[5], group, entry;
    int kind, mod, unread, recent;
    char notice[SE_WIDTH];
    SeRank ranks[SE_MAX+1];
} SeBrowser;

void se_navigate(SeBrowser *b, SeInput in, SeStore *s);
void se_render(SeView *page, SeBrowser *b, const SeStore *s, const SeReader *r, const SeMods *mods);
#endif
