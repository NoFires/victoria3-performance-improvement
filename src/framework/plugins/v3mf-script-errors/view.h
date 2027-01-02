/* SPDX-License-Identifier: MIT */
#ifndef V3MF_SCRIPT_ERRORS_VIEW_H
#define V3MF_SCRIPT_ERRORS_VIEW_H
#include "errors.h"
#include "symbols.h"
#include "v3mf_panel.h"

enum { SE_PAGE = 6, SE_WIDTH = V3MF_PANEL_MAX_TEXT+1, SE_UNKNOWN = SE_ROOTS };
typedef enum {
    SE_NONE, SE_HOME, SE_BACK, SE_BY_KIND, SE_MODS, SE_BY_MOD, SE_GROUP, SE_SELECT,
    SE_NEXT, SE_PREV, SE_UNREAD, SE_RECENT, SE_MARK_ALL, SE_MARK_KIND, SE_MARK_ENTRY,
    SE_MD, SE_JSON, SE_MORE_TEXT, SE_LESS_TEXT, SE_LAYERS, SE_PREVIEW, SE_OPEN_COPY,
    SE_RELOAD, SE_COMPARE, SE_SAVE, SE_WRITE, SE_INSPECT,
    SE_SEARCH, SE_QUERY, SE_SUGGEST, SE_PASTE, SE_RESCAN, SE_HIT, SE_EDITOR, SE_LAUNCH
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
    uint32_t target_type, target_id; /* validated while rendering the button */
    SeRow rows[V3MF_PANEL_MAX_ROWS];
} SeView;
typedef struct {
    uint32_t id, distinct;
    uint64_t total, unread, score;
} SeRank;

typedef enum {
    SE_OVERVIEW, SE_PLAYSET, SE_FILES, SE_ITEMS, SE_DETAIL, SE_COPIES, SE_CODE,
    SE_DIFF, SE_CONFIRM, SE_RESULTS_PAGE, SE_EDITOR_CONFIRM, SE_SCREENS
} SeScreen;

typedef struct {
    SeScreen screen;
    uint32_t pages[SE_SCREENS], group, entry, file, root;
    int kind, mod, unread, recent, from_diff, from_copies, inspector;
    char notice[SE_WIDTH];
    SeSource source, reference;
    SeEditor editor;
    SeSearch search;
    int from_search, from_detail;
    unsigned hit;
    SeFile symbol_file;
    const char *diff_error;
    SeComparison diff;
    SeRank ranks[SE_MAX+1];
} SeBrowser;

void se_navigate(SeBrowser *b, SeInput in, SeStore *s);
void se_render(SeView *page, SeBrowser *b, const SeStore *s, const SeReader *r, const SeMods *mods);
#endif
