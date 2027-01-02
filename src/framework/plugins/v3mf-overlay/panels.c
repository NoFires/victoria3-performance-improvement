/* SPDX-License-Identifier: MIT
 * Optional overlay. Service calls run as the consumer. Graphics subscription
 * changes run only in the provider's own host callback, outside the model lock.
 */
#include "panels.h"
#include <string.h>

V3MF_PLUGIN_MANIFEST_EX(V3MF_PANEL_PROVIDER, "1.0.0", "V3MF", "Shared D3D11 panels",
                        NULL, NULL, "gfx", V3MF_FLAG_NONE, 2u);

#define ACTION_LIMIT 32
typedef struct Panel {
    PanelDraw draw;
    PanelView view;
    uint32_t owner, interval;
    ULONGLONG next_refresh;
    int visible, reopen, visibility_dirty, unavailable, drawn;
    V3MF_PanelEvent actions[ACTION_LIMIT];
    unsigned head, pending;
} Panel;

static const V3MF_API *host;
static const V3MF_PanelClients *clients;
static const V3MF_Gfx *gfx;
static const V3MF_Panel service;
static SRWLOCK model_lock = SRWLOCK_INIT;
static Panel slots[PANEL_LIMIT];
static int order[PANEL_LIMIT], used, shown;
static uint64_t serial;
static HWND target;
static int view_width, view_height;
static int subscribed;
static volatile LONG stopping;
enum { DRAG_TITLE = -1, DRAG_EMPTY = -2, DRAG_CLOSE = -3 };
static struct {
    V3MF_PanelHandle handle;
    int x, y, resize, row;
    uint64_t layout_revision;
} drag;

static int clamp(int value, int lo, int hi) {
    return value > hi ? hi : value < lo ? lo : value;
}

static int copy_text(wchar_t *dest, const char *src) {
    if (!src || strnlen(src, TEXT_CAP) >= TEXT_CAP) return 0;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, dest, TEXT_CAP) > 0;
}

static uint32_t caller(void) {
    if (InterlockedCompareExchange(&stopping, 0, 0) || !clients ||
        v3mf_panel_get(host) != &service) return 0;
    return clients->current();
}

static Panel *find(V3MF_PanelHandle h) {
    unsigned i = (unsigned)(h & 255u);
    return h && i < PANEL_LIMIT && slots[i].draw.handle == h ? &slots[i] : NULL;
}

static Panel *lock_panel(V3MF_PanelHandle h) {
    uint32_t owner = caller();
    if (!owner) return NULL;
    AcquireSRWLockExclusive(&model_lock);
    Panel *p = find(h);
    if (p && p->owner == owner) return p;
    ReleaseSRWLockExclusive(&model_lock);
    return NULL;
}

static int capacity(const Panel *p) {
    return (p->draw.height - TITLE_HEIGHT - FOOTER_HEIGHT) / ROW_HEIGHT;
}

static void layout(Panel *p) {
    PanelView *v = &p->view;
    int expanded = 1;
    v->lines = 0;
    for (int i = 0; i < v->count; ++i) {
        if (v->rows[i].kind == V3MF_PANEL_GROUP) expanded = v->rows[i].checked != 0;
        else if (!expanded) continue;
        v->index[v->lines++] = i;
    }
    v->scroll = clamp(v->scroll, 0, max(0, v->lines - capacity(p)));
    ++p->draw.layout_revision;
    ++p->draw.revision;
}

static void erase(int index) {
    Panel *p = &slots[order[index]];
    if (drag.handle == p->draw.handle) drag.handle = 0;
    shown -= p->visible;
    memset(p, 0, sizeof(*p));
    --used;
    memmove(&order[index], &order[index + 1], (size_t)(used - index) * sizeof(int));
}

static int create_panel(const char *title, V3MF_PanelHandle *out) {
    if (!out) return V3MF_EARG;
    *out = 0;
    uint32_t owner = caller();
    if (!owner) return V3MF_EPERM;
    wchar_t label[TEXT_CAP] = {0};
    if (!copy_text(label, title) || !label[0]) return V3MF_EARG;
    AcquireSRWLockExclusive(&model_lock);
    int index = -1, owned = 0;
    for (int i = 0; i < PANEL_LIMIT; ++i) {
        if (!slots[i].owner && index < 0) index = i;
        if (slots[i].owner == owner) ++owned;
    }
    if (index < 0 || owned >= (int)V3MF_PANEL_PER_OWNER) {
        ReleaseSRWLockExclusive(&model_lock);
        return V3MF_EQUOTA;
    }
    Panel *p = &slots[index];
    V3MF_PanelHandle h = (++serial << 8) | (unsigned)index;
    p->owner = owner;
    p->draw = (PanelDraw){h, 1, 1, 36 + 30 * index, 60 + 30 * index, 380, 268};
    p->view.hover = -1;
    memcpy(p->view.title, label, sizeof(label));
    order[used++] = index;
    ReleaseSRWLockExclusive(&model_lock);
    *out = h;
    return V3MF_OK;
}

static int destroy_panel(V3MF_PanelHandle h) {
    Panel *p = lock_panel(h);
    if (!p) return V3MF_EPERM;
    for (int i = 0; i < used; ++i) {
        if (&slots[order[i]] == p) { erase(i); break; }
    }
    ReleaseSRWLockExclusive(&model_lock);
    return V3MF_OK;
}

/* A refresh of plain text alone cannot change the target of a press.
 * Reusing an ID with a different button label or checked state can. */
static int text_only(const PanelView *v, const Row *next, int count) {
    if (count != v->count) return 0;
    for (int i = 0; i < count; ++i) {
        const Row *old = &v->rows[i];
        if (old->kind != next[i].kind) return 0;
        if (old->kind != V3MF_PANEL_TEXT && memcmp(old, &next[i], sizeof(*old))) return 0;
    }
    return 1;
}

static int set_rows(V3MF_PanelHandle h, const V3MF_PanelRow *rows, uint32_t count, uint32_t stride) {
    if (count > V3MF_PANEL_MAX_ROWS || (count && (!rows || stride < sizeof(*rows) || stride > 4096)))
        return V3MF_EARG;
    /* Never dereference caller-owned memory while holding the lock. */
    Row next[V3MF_PANEL_MAX_ROWS];
    for (uint32_t i = 0; i < count; ++i) {
        V3MF_PanelRow r;
        memcpy(&r, (const char *)rows + (size_t)stride * i, sizeof(r));
        if (r.struct_size < sizeof(r) || r.struct_size > stride ||
            r.kind < V3MF_PANEL_TEXT || r.kind > V3MF_PANEL_GROUP ||
            (r.kind == V3MF_PANEL_TEXT ? r.id != 0 : (!r.id || r.value)) ||
            r.checked > (uint32_t)(r.kind == V3MF_PANEL_CHECKBOX || r.kind == V3MF_PANEL_GROUP))
            return V3MF_EARG;
        for (uint32_t j = 0; r.id && j < i; ++j)
            if (r.id == next[j].id) return V3MF_EARG;
        next[i] = (Row){.kind = r.kind, .id = r.id, .checked = r.checked};
        if (!copy_text(next[i].label, r.label) || !next[i].label[0] ||
            (r.value && !copy_text(next[i].value, r.value))) return V3MF_EARG;
    }
    Panel *p = lock_panel(h);
    if (!p) return V3MF_EPERM;
    size_t bytes = sizeof(Row) * count;
    if ((int)count != p->view.count || memcmp(p->view.rows, next, bytes)) {
        if (!p->view.count && !p->visible)
            p->draw.height = TITLE_HEIGHT + ROW_HEIGHT * clamp((int)count, 2, 7) + FOOTER_HEIGHT;
        int refresh = text_only(&p->view, next, (int)count);
        memcpy(p->view.rows, next, bytes);
        p->view.count = (int)count;
        if (refresh) ++p->draw.revision;
        else {
            layout(p);
            p->drawn = 0; /* wait until the new controls are actually on screen */
        }
    }
    ReleaseSRWLockExclusive(&model_lock);
    return V3MF_OK;
}

static void visibility(Panel *p, int visible) {
    if (p->visible == visible) return;
    shown += visible - p->visible;
    p->visible = visible;
    p->view.hover = -1;
    ++p->draw.layout_revision;
    ++p->draw.revision;
    p->drawn = 0;
    p->visibility_dirty = 1;
    p->next_refresh = GetTickCount64() + p->interval;
    if (!visible) {
        p->head = p->pending = 0;
        if (drag.handle == p->draw.handle) drag.handle = 0;
    }
}

static void raise_panel(int n) {
    int index = order[n];
    memmove(&order[n], &order[n + 1], (size_t)(used - n - 1) * sizeof(int));
    order[used - 1] = index;
}

static int show_panel(V3MF_PanelHandle h, int visible) {
    if (visible != 0 && visible != 1) return V3MF_EARG;
    Panel *p = lock_panel(h);
    if (!p) return V3MF_EPERM;
    p->reopen = visible;
    if (visible) {
        for (int i = 0; i < used; ++i)
            if (&slots[order[i]] == p) { raise_panel(i); break; }
    }
    visibility(p, visible);
    ReleaseSRWLockExclusive(&model_lock);
    return V3MF_OK;
}

static int interval_panel(V3MF_PanelHandle h, uint32_t ms) {
    if (ms && (ms < 50 || ms > 60000)) return V3MF_EARG;
    Panel *p = lock_panel(h);
    if (!p) return V3MF_EPERM;
    p->interval = ms;
    p->next_refresh = GetTickCount64() + ms;
    ReleaseSRWLockExclusive(&model_lock);
    return V3MF_OK;
}

static int poll_panel(V3MF_PanelHandle h, V3MF_PanelEvent *out) {
    if (!out || out->struct_size < sizeof(*out)) return V3MF_EARG;
    Panel *p = lock_panel(h);
    if (!p) return V3MF_EPERM;
    V3MF_PanelEvent e = {.struct_size = sizeof(e)};
    ULONGLONG now = GetTickCount64();
    if (p->unavailable) {
        e.kind = V3MF_PANEL_UNAVAILABLE;
        p->unavailable = 0;
    } else if (p->visibility_dirty) {
        e.kind = p->visible ? V3MF_PANEL_SHOWN : V3MF_PANEL_HIDDEN;
        p->visibility_dirty = 0;
    } else if (p->pending) {
        e = p->actions[p->head++ % ACTION_LIMIT];
        --p->pending;
    } else if (p->visible && p->interval && now >= p->next_refresh) {
        e.kind = V3MF_PANEL_REFRESH;
        p->next_refresh = now + p->interval;
    }
    ReleaseSRWLockExclusive(&model_lock);
    *out = e;
    return e.kind ? V3MF_OK : V3MF_ENOTFOUND;
}

static const V3MF_Panel service = {
    sizeof(service), V3MF_PANEL_VERSION, create_panel, destroy_panel, set_rows,
    show_panel, interval_panel, poll_panel
};

/* A snapshot has no references back to plugin storage. DXGI and GDI calls
 * run without model_lock, including potentially reentrant window operations. */
int panels_visible(void) {
    AcquireSRWLockShared(&model_lock);
    int any = shown != 0;
    ReleaseSRWLockShared(&model_lock);
    return any;
}

int panels_snapshot(PanelSnapshot *frames, int *visible, int width, int height) {
    int count = 0;
    AcquireSRWLockExclusive(&model_lock);
    view_width = width;
    view_height = height;
    for (int i = 0; i < used; ++i) {
        int index = order[i];
        Panel *p = &slots[index];
        if (!p->visible) continue;
        PanelDraw *d = &p->draw;
        if (d->width > width || d->height > height) {
            d->width = min(width, d->width);
            d->height = min(height, d->height);
            layout(p);
        }
        d->x = clamp(d->x, 0, width - d->width);
        d->y = clamp(d->y, 0, height - d->height);
        PanelSnapshot *f = &frames[index];
        if (f->draw.handle != d->handle || f->draw.revision != d->revision) f->view = p->view;
        f->draw = *d;
        visible[count++] = index;
    }
    ReleaseSRWLockExclusive(&model_lock);
    return count;
}

void panels_drawn(HWND hwnd, int width, int height, const PanelSnapshot *frames, const int *visible, int count) {
    AcquireSRWLockExclusive(&model_lock);
    target = hwnd;
    view_width = width;
    view_height = height;
    for (int i = 0; i < used; ++i) slots[order[i]].drawn = 0;
    for (int i = 0; i < count; ++i) {
        const PanelDraw *d = &frames[visible[i]].draw;
        Panel *p = find(d->handle);
        if (p && p->visible && d->layout_revision == p->draw.layout_revision) p->drawn = 1;
    }
    ReleaseSRWLockExclusive(&model_lock);
}

void panels_invalidate(void) {
    AcquireSRWLockExclusive(&model_lock);
    target = NULL;
    drag.handle = 0;
    for (int i = 0; i < used; ++i) slots[order[i]].drawn = 0;
    ReleaseSRWLockExclusive(&model_lock);
}

static int row_at(const Panel *p, int x, int y) {
    if (x < EDGE || x >= p->draw.width - EDGE || y < TITLE_HEIGHT) return -1;
    int line = (y - TITLE_HEIGHT) / ROW_HEIGHT;
    if (line >= capacity(p) || line + p->view.scroll >= p->view.lines) return -1;
    return p->view.index[line + p->view.scroll];
}

static void activate(Panel *p, int index) {
    if (p->pending == ACTION_LIMIT) return; /* no silent state change if the client fell behind */
    Row *r = &p->view.rows[index];
    if (r->kind == V3MF_PANEL_TEXT) return;
    unsigned pos = (p->head + p->pending++) % ACTION_LIMIT;
    uint32_t kind = V3MF_PANEL_CLICKED;
    if (r->kind != V3MF_PANEL_BUTTON) {
        r->checked ^= 1;
        kind = V3MF_PANEL_CHANGED;
        layout(p);
    }
    p->actions[pos] = (V3MF_PanelEvent){sizeof(V3MF_PanelEvent), kind, r->id, r->checked};
}

static void hover(Panel *hit, int row) {
    for (int i = 0; i < used; ++i) {
        Panel *p = &slots[order[i]];
        int next = p == hit ? row : -1;
        if (next != p->view.hover) {
            p->view.hover = next;
            ++p->draw.revision;
        }
    }
}

static int mouse(uint32_t msg, int x, int y, int wheel) {
    Panel *p = find(drag.handle);
    if (p && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP)) {
        PanelDraw *d = &p->draw;
        if (msg == WM_LBUTTONUP) {
            if (drag.row == DRAG_CLOSE && x >= d->x + d->width - TITLE_HEIGHT && x < d->x + d->width &&
                y >= d->y && y < d->y + TITLE_HEIGHT) visibility(p, 0);
            if (drag.row >= 0 && drag.layout_revision == d->layout_revision &&
                row_at(p, x - d->x, y - d->y) == drag.row) activate(p, drag.row);
            drag.handle = 0;
        } else if (drag.resize) {
            d->width = clamp(x - drag.x, 240, min(840, view_width - d->x));
            d->height = clamp(y - drag.y, 118, min(900, view_height - d->y));
            layout(p);
        } else if (drag.row == DRAG_TITLE) {
            d->x = clamp(x - drag.x, 0, view_width - d->width);
            d->y = clamp(y - drag.y, 0, view_height - d->height);
        }
        return 1;
    }
    for (int n = used - 1; n >= 0; --n) {
        int index = order[n];
        p = &slots[index];
        PanelDraw *d = &p->draw;
        int rx = x - d->x, ry = y - d->y;
        if (!p->visible || !p->drawn || rx < 0 || ry < 0 || rx >= d->width || ry >= d->height) continue;
        if (msg == WM_MOUSEMOVE) {
            hover(p, row_at(p, rx, ry));
        } else if (msg == WM_MOUSEWHEEL) {
            int last = max(0, p->view.lines - capacity(p));
            int scroll = clamp(p->view.scroll + (wheel < 0 ? 1 : -1), 0, last);
            if (scroll != p->view.scroll) ++d->layout_revision;
            p->view.scroll = scroll;
            p->view.hover = row_at(p, rx, ry);
            ++d->revision;
        } else if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            raise_panel(n);
            drag.handle = d->handle;
            drag.resize = rx >= d->width - FOOTER_HEIGHT && ry >= d->height - FOOTER_HEIGHT;
            drag.x = drag.resize ? x - d->width : rx;
            drag.y = drag.resize ? y - d->height : ry;
            drag.row = row_at(p, rx, ry);
            if (drag.row < 0) drag.row = DRAG_EMPTY;
            if (ry < TITLE_HEIGHT) drag.row = rx >= d->width - TITLE_HEIGHT ? DRAG_CLOSE : DRAG_TITLE;
            drag.layout_revision = d->layout_revision;
        }
        return 1;
    }
    if (msg == WM_MOUSEMOVE) hover(NULL, -1);
    return 0;
}

void panels_input(void *hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, V3MF_GfxInputResult *result, void *user) {
    (void)user;
    if (InterlockedCompareExchange(&stopping, 0, 0)) return;
    if (msg == WM_KILLFOCUS || msg == WM_CANCELMODE || msg == WM_CAPTURECHANGED || msg == WM_MOUSELEAVE) {
        AcquireSRWLockExclusive(&model_lock);
        if (target == hwnd) {
            drag.handle = 0;
            hover(NULL, -1);
        }
        ReleaseSRWLockExclusive(&model_lock);
        return;
    }
    if (!hwnd || !result || result->consumed || msg < WM_MOUSEFIRST || msg > WM_MOUSELAST) return;
    RECT r;
    POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)};
    if (!GetClientRect((HWND)hwnd, &r) || r.right <= 0 || r.bottom <= 0) return;
    if ((msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) && !ScreenToClient((HWND)hwnd, &pt)) return;
    AcquireSRWLockExclusive(&model_lock);
    if (target == hwnd && msg == WM_MOUSEMOVE && !(wp & MK_LBUTTON)) drag.handle = 0;
    if (target == hwnd && mouse(msg, MulDiv(pt.x, view_width, r.right),
                                MulDiv(pt.y, view_height, r.bottom), (short)HIWORD(wp))) {
        result->consumed = result->want_capture_mouse = 1;
    }
    ReleaseSRWLockExclusive(&model_lock);
}

int panels_hotkey(uint32_t vk, uint32_t modifiers, int down, void *user) {
    (void)vk; (void)modifiers; (void)user;
    if (InterlockedCompareExchange(&stopping, 0, 0)) return 0;
    AcquireSRWLockExclusive(&model_lock);
    int visible = 0, handled = 0;
    for (int i = 0; i < used; ++i) visible |= slots[order[i]].visible;
    for (int i = 0; i < used; ++i) {
        Panel *p = &slots[order[i]];
        if (!p->reopen) continue;
        if (down) visibility(p, !visible);
        handled = 1;
    }
    ReleaseSRWLockExclusive(&model_lock);
    return handled;
}

static void resize(uint32_t width, uint32_t height, int before, void *user) {
    (void)width; (void)height; (void)user;
    if (before) panels_reset();
}

static void device(int lost, void *user) {
    (void)user;
    if (lost) panels_reset();
}

static void detach(void) {
    if (subscribed >= 5) gfx->unregister_hotkey(VK_F8, V3MF_GFX_MOD_CTRL, panels_hotkey, NULL);
    if (subscribed >= 4) gfx->unsubscribe_wndproc(panels_input, NULL);
    if (subscribed >= 3) gfx->unsubscribe_device_reset(device, NULL);
    if (subscribed >= 2) gfx->unsubscribe_resize(resize, NULL);
    if (subscribed >= 1) gfx->unsubscribe_present(panels_present, NULL);
    subscribed = 0;
    panels_reset();
}

static int attach(void) {
    if (gfx->subscribe_present(panels_present, NULL, 100, V3MF_GFX_PHASE_PRE)) return 0;
    ++subscribed;
    if (gfx->subscribe_resize(resize, NULL)) goto fail;
    ++subscribed;
    if (gfx->subscribe_device_reset(device, NULL)) goto fail;
    ++subscribed;
    if (gfx->subscribe_wndproc(panels_input, NULL, 100)) goto fail;
    ++subscribed;
    if (gfx->register_hotkey(VK_F8, V3MF_GFX_MOD_CTRL, panels_hotkey, NULL)) goto fail;
    ++subscribed;
    return 1;
fail:
    detach();
    return 0;
}

static void maintain(void *user) {
    (void)user;
    if (InterlockedCompareExchange(&stopping, 0, 0)) return;
    int needed = 0;
    AcquireSRWLockExclusive(&model_lock);
    for (int i = used - 1; i >= 0; --i) {
        Panel *p = &slots[order[i]];
        if (!clients->alive(p->owner)) erase(i);
        else needed |= p->reopen;
    }
    ReleaseSRWLockExclusive(&model_lock);
    if (!needed && subscribed) detach();
    if (needed && !subscribed && !attach()) {
        AcquireSRWLockExclusive(&model_lock);
        for (int i = 0; i < used; ++i) {
            Panel *p = &slots[order[i]];
            if (!p->reopen) continue;
            p->reopen = 0;
            p->unavailable = 1;
            visibility(p, 0);
        }
        ReleaseSRWLockExclusive(&model_lock);
        host->log(V3MF_LOG_WARN, V3MF_PANEL_PROVIDER, "graphics unavailable, use show to retry");
    }
}

static void shutdown(const char *name, void *payload, void *user) {
    (void)name; (void)payload; (void)user;
    /* RtlExitUserProcess may interrupt a render thread. Never wait for it. */
    InterlockedExchange(&stopping, 1);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service_from) || !V3MF_HAS(api, get_service) || !V3MF_HAS(api, register_service) ||
        !V3MF_HAS(api, on_frame) || !V3MF_HAS(api, on_event) || !V3MF_HAS(api, log)) return V3MF_EARG;
    host = api;
    gfx = v3mf_gfx_get(api);
    clients = (const V3MF_PanelClients *)api->get_service(V3MF_PANEL_CLIENTS_SERVICE);
    if (!gfx || !clients || clients->struct_size < sizeof(*clients) || clients->abi_version != 1 ||
        !clients->current || !clients->alive) {
        host->log(V3MF_LOG_WARN, V3MF_PANEL_PROVIDER, "requires panel client attribution and gfx");
        return V3MF_ENOTFOUND;
    }
    int rc = host->on_frame(maintain, NULL);
    if (!rc) rc = host->on_event(V3MF_EVENT_PROCESS_EXIT, shutdown, NULL);
    if (!rc) rc = host->register_service(V3MF_PANEL_SERVICE, &service);
    return rc; /* the host rolls back every registration on failure */
}
