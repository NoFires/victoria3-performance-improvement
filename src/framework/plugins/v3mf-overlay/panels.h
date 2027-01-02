/* SPDX-License-Identifier: MIT */
#ifndef V3MF_OVERLAY_PANELS_H
#define V3MF_OVERLAY_PANELS_H

#include <windows.h>
#include "v3mf_gfx.h"
#include "v3mf_panel_clients.h"

#define PANEL_LIMIT 12
#define TEXT_CAP (V3MF_PANEL_MAX_TEXT + 1)
#define TITLE_HEIGHT 40
#define ROW_HEIGHT 30
#define FOOTER_HEIGHT 18
#define EDGE 10

typedef struct Row {
    uint32_t kind, id, checked;
    wchar_t label[TEXT_CAP], value[TEXT_CAP];
} Row;

/* Client coordinates are logical pixels at 96 DPI. All row data is owned. */
typedef struct PanelView {
    wchar_t title[TEXT_CAP];
    Row rows[V3MF_PANEL_MAX_ROWS];
    int count, scroll, lines, hover;
    int index[V3MF_PANEL_MAX_ROWS];
} PanelView;

typedef struct PanelDraw {
    V3MF_PanelHandle handle;
    uint64_t revision, layout_revision;
    int x, y, width, height;
} PanelDraw;

typedef struct PanelSnapshot {
    PanelDraw draw;
    PanelView view;
} PanelSnapshot;

/* The presenter owns one snapshot per slot. Only copy rows on revision changes.
 * 'order' contains slot indices from back to front. */
int panels_visible(void);
int panels_snapshot(PanelSnapshot *frames, int *order, int width, int height);
void panels_drawn(HWND hwnd, int width, int height, const PanelSnapshot *frames, const int *order, int count);
void panels_invalidate(void);
void panels_input(void *hwnd, uint32_t msg, uintptr_t wp, intptr_t lp,
                  V3MF_GfxInputResult *result, void *user);
int panels_hotkey(uint32_t vk, uint32_t modifiers, int down, void *user);
void panels_present(const V3MF_GfxFrame *frame, void *user);
void panels_reset(void);
#endif
