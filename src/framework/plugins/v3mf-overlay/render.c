/* SPDX-License-Identifier: MIT
 * Render opaque panels to top-down system-memory DIBs. A bounded copy into
 * the current back buffer leaves the game's entire graphics pipeline intact.
 * No retained COM references, shaders, RTVs, or cross-DLL allocator.
 */
#define COBJMACROS
#include "panels.h"
#include <d3d11.h>
#include <stdio.h>

typedef struct Surface {
    HBITMAP bitmap;
    uint32_t *pixels;
    V3MF_PanelHandle handle;
    uint64_t revision;
    int dpi, rgba;
} Surface;

static SRWLOCK paint_lock = SRWLOCK_INIT;
static PanelSnapshot snapshots[PANEL_LIMIT];
static Surface surfaces[PANEL_LIMIT];
static int painted;
static const GUID texture_id = {0x6f15aaf2, 0xd208, 0x4e89, {0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};

static void discard(Surface *s) {
    if (s->bitmap) DeleteObject(s->bitmap);
    *s = (Surface){0};
}

static void clear_surfaces(void) {
    for (int i = 0; i < PANEL_LIMIT; ++i) discard(&surfaces[i]);
    painted = 0;
    panels_invalidate();
}

void panels_reset(void) {
    AcquireSRWLockExclusive(&paint_lock);
    clear_surfaces();
    ReleaseSRWLockExclusive(&paint_lock);
}

typedef struct Canvas {
    HDC dc;
    int dpi;
} Canvas;

static int px(int logical, int dpi) {
    return MulDiv(logical, dpi, 96);
}

static RECT box(Canvas c, int x, int y, int w, int h) {
    return (RECT){px(x, c.dpi), px(y, c.dpi), px(x + w, c.dpi), px(y + h, c.dpi)};
}

static void fill(Canvas c, int x, int y, int w, int h, COLORREF color) {
    RECT r = box(c, x, y, w, h);
    SetDCBrushColor(c.dc, color);
    FillRect(c.dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}

static void label(Canvas c, const wchar_t *text, int x, int y, int w, int h, COLORREF color, UINT align) {
    RECT r = box(c, x, y, w, h);
    SetTextColor(c.dc, color);
    DrawTextW(c.dc, text, -1, &r, DT_NOPREFIX | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER | align);
}

static void paint(Canvas c, const PanelSnapshot *s) {
    const COLORREF paper = RGB(23, 33, 41), line = RGB(84, 102, 107);
    const COLORREF ink = RGB(239, 239, 226), brass = RGB(239, 198, 123), jade = RGB(110, 211, 189);
    const PanelView *v = &s->view;
    const int w = s->draw.width, h = s->draw.height;
    fill(c, 0, 0, w, h, line);
    fill(c, 1, 1, w - 2, h - 2, paper);
    fill(c, 1, 1, w - 2, TITLE_HEIGHT - 2, RGB(34, 52, 63));
    fill(c, 1, 1, 4, TITLE_HEIGHT - 2, brass);
    label(c, v->title, 16, 0, w - 60, TITLE_HEIGHT, brass, DT_LEFT);
    label(c, L"\u00d7", w - TITLE_HEIGHT, 0, TITLE_HEIGHT, TITLE_HEIGHT, ink, DT_CENTER);

    int fit = (h - TITLE_HEIGHT - FOOTER_HEIGHT) / ROW_HEIGHT;
    for (int n = 0; n < fit && v->scroll + n < v->lines; ++n) {
        int index = v->index[v->scroll + n];
        const Row *r = &v->rows[index];
        int hot = index == v->hover;
        int y = TITLE_HEIGHT + n * ROW_HEIGHT;
        switch (r->kind) {
        case V3MF_PANEL_GROUP:
            fill(c, EDGE, y + 2, w - EDGE * 2, ROW_HEIGHT - 4, hot ? RGB(51, 72, 78) : RGB(32, 47, 54));
            label(c, r->checked ? L"\u2212" : L"+", 12, y, 28, ROW_HEIGHT, brass, DT_CENTER);
            label(c, r->label, 42, y, w - 60, ROW_HEIGHT, brass, DT_LEFT);
            break;
        case V3MF_PANEL_CHECKBOX:
            fill(c, 18, y + 7, 16, 16, r->checked ? jade : line);
            fill(c, 20, y + 9, 12, 12, paper);
            if (r->checked) fill(c, 22, y + 11, 8, 8, jade);
            label(c, r->label, 42, y, w - 60, ROW_HEIGHT, hot ? jade : ink, DT_LEFT);
            break;
        case V3MF_PANEL_BUTTON:
            fill(c, EDGE, y + 2, w - EDGE * 2, ROW_HEIGHT - 4, hot ? RGB(47, 126, 122) : RGB(37, 98, 96));
            label(c, r->label, 18, y, w - 36, ROW_HEIGHT, ink, DT_CENTER);
            break;
        default:
            label(c, r->label, 18, y, (r->value[0] ? w / 2 - 4 : w - 18) - 18, ROW_HEIGHT, ink, DT_LEFT);
            if (r->value[0]) label(c, r->value, w / 2, y, w / 2 - 18, ROW_HEIGHT, jade, DT_RIGHT);
            break;
        }
    }
    if (v->lines > fit) {
        int track = fit * ROW_HEIGHT;
        fill(c, w - 7, TITLE_HEIGHT + track * v->scroll / v->lines, 3, track * fit / v->lines, jade);
    }
    for (int k = 0; k < 3; ++k) {
        for (int j = 0; j <= k; ++j) fill(c, w - 6 - 4*j, h - 6 - 4*(k-j), 2, 2, brass);
    }
}

static int rasterize(Surface *s, const PanelSnapshot *snap, int dpi, int rgba) {
    const PanelDraw *d = &snap->draw;
    if (s->bitmap && s->handle == d->handle && s->revision == d->revision &&
        s->dpi == dpi && s->rgba == rgba) return 1;
    discard(s);
    int w = px(d->width, dpi), h = px(d->height, dpi);
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) return 0;
    void *bits = NULL;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    HFONT font = CreateFontW(-px(15, dpi), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH, L"Microsoft YaHei UI");
    if (!bitmap || !bits || !font || !SelectObject(dc, bitmap) || !SelectObject(dc, font)) {
        DeleteDC(dc);
        if (font) DeleteObject(font);
        if (bitmap) DeleteObject(bitmap);
        return 0;
    }
    SetBkMode(dc, TRANSPARENT);
    paint((Canvas){dc, dpi}, snap);
    GdiFlush();
    DeleteDC(dc);
    DeleteObject(font);
    uint32_t *pixels = (uint32_t *)bits;
    for (int i = 0; i < w * h; ++i) {
        uint32_t bgr = pixels[i];
        if (rgba) bgr = ((bgr & 255) << 16) | (bgr & 0xff00) | ((bgr >> 16) & 255);
        pixels[i] = bgr | 0xff000000u;
    }
    *s = (Surface){bitmap, pixels, d->handle, d->revision, dpi, rgba};
    return 1;
}

static void present_to_texture(ID3D11Texture2D *buffer, ID3D11DeviceContext *dc, HWND hwnd, int dpi) {
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(buffer, &desc);
    int rgba = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    int bgra = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    int width = (int)desc.Width * 96 / dpi, height = (int)desc.Height * 96 / dpi;
    if ((!rgba && !bgra) || desc.SampleDesc.Count != 1 || desc.Usage != D3D11_USAGE_DEFAULT ||
        width < 240 || height < 118) {
        panels_invalidate();
        return;
    }
    int visible[PANEL_LIMIT], drawn = 0;
    int count = panels_snapshot(snapshots, visible, width, height);
    painted = count != 0;
    unsigned active = 0;
    for (int i = 0; i < count; ++i) {
        int index = visible[i];
        PanelDraw *d = &snapshots[index].draw;
        Surface *s = &surfaces[index];
        if (!rasterize(s, &snapshots[index], dpi, rgba)) continue;
        UINT w = px(d->width, dpi), h = px(d->height, dpi);
        UINT x = min((UINT)px(d->x, dpi), desc.Width - w);
        UINT y = min((UINT)px(d->y, dpi), desc.Height - h);
        D3D11_BOX dest = {x, y, 0, x + w, y + h, 1};
        ID3D11DeviceContext_UpdateSubresource(dc, (ID3D11Resource *)buffer, 0, &dest,
                                               s->pixels, w * 4u, 0);
        visible[drawn++] = index;
        active |= 1u << index;
    }
    for (int i = 0; i < PANEL_LIMIT; ++i)
        if (surfaces[i].bitmap && !(active & (1u << i))) discard(&surfaces[i]);
    panels_drawn(hwnd, width, height, snapshots, visible, drawn);
}

void panels_present(const V3MF_GfxFrame *frame, void *user) {
    (void)user;
    if (!frame || frame->struct_size < sizeof(*frame) || frame->phase != V3MF_GFX_PHASE_PRE ||
        (frame->present_flags & DXGI_PRESENT_TEST) || !frame->swap_chain ||
        !frame->device_context || !frame->hwnd) return;
    IDXGISwapChain *swap = (IDXGISwapChain *)frame->swap_chain;
    ID3D11Texture2D *buffer = NULL;
    if (!TryAcquireSRWLockExclusive(&paint_lock)) return;
    if (!panels_visible()) {
        if (painted) clear_surfaces();
        ReleaseSRWLockExclusive(&paint_lock);
        return;
    }
    if (SUCCEEDED(IDXGISwapChain_GetBuffer(swap, 0, &texture_id, (void **)&buffer)) && buffer) {
        UINT dpi = GetDpiForWindow((HWND)frame->hwnd);
        present_to_texture(buffer, (ID3D11DeviceContext *)frame->device_context, (HWND)frame->hwnd,
                           (int)max(96u, min(192u, dpi)));
        ID3D11Texture2D_Release(buffer);
    } else {
        panels_invalidate();
    }
    ReleaseSRWLockExclusive(&paint_lock);
}
