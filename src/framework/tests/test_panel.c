/* SPDX-License-Identifier: MIT
 * No game, DLL injection or DXGI hooks. Exercise the public table through the
 * real host input router and an injectable backend. Optional WARP smoke test.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include "../src/gfx.c"
#include "../plugins/v3mf-overlay/panels.c"
#include "../plugins/v3mf-overlay/render.c"

static uint32_t client = 1, dead;
static int attachments, fail_attach;
static const V3MF_Panel *published;
static v3mf_frame_fn tick;
static uint32_t current(void) { return client == dead ? 0 : client; }
static int alive(uint32_t token) { return token != dead; }
static V3MF_PanelClients bridge = {sizeof(bridge), 1, current, alive};
static const void *lookup(const char *name) {
    if (!strcmp(name, V3MF_GFX_SERVICE)) return v3mf_gfx_service();
    if (!strcmp(name, V3MF_PANEL_CLIENTS_SERVICE)) return &bridge;
    return NULL;
}
static const void *lookup_from(const char *id, const char *name) {
    assert(!strcmp(id, V3MF_PANEL_PROVIDER) && !strcmp(name, V3MF_PANEL_SERVICE));
    return published;
}
static int publish(const char *name, const void *table) {
    assert(!strcmp(name, V3MF_PANEL_SERVICE));
    published = table;
    return V3MF_OK;
}
static void log_msg(int level, const char *tag, const char *fmt, ...) {
    (void)level; (void)tag; (void)fmt;
}
static int add_frame(v3mf_frame_fn fn, void *user) {
    assert(!user);
    tick = fn;
    return 0;
}
static int event(const char *name, v3mf_event_fn fn, void *user) {
    assert(!strcmp(name, V3MF_EVENT_PROCESS_EXIT) && fn && !user);
    return 0;
}

static V3MF_API api = {
    .api_version = 2, .struct_size = sizeof(api), .log = log_msg, .on_frame = add_frame,
    .on_event = event, .register_service = publish, .get_service = lookup, .get_service_from = lookup_from
};
static HMODULE gfx_owner(void) { return (HMODULE)(uintptr_t)42; }
static int connect(void *ctx) {
    (void)ctx;
    if (fail_attach) return V3MF_EFAIL;
    ++attachments;
    return V3MF_OK;
}
static void disconnect(void *ctx) { (void)ctx; --attachments; }
static int reject_hotkey(uint32_t vk, uint32_t mods, v3mf_gfx_hotkey_fn fn, void *user) {
    (void)vk; (void)mods; (void)fn; (void)user;
    return V3MF_EQUOTA;
}

static V3MF_PanelEvent next_event(V3MF_PanelHandle h, uint32_t kind) {
    V3MF_PanelEvent e = {.struct_size = sizeof(e)};
    assert(published->poll(h, &e) == V3MF_OK && e.kind == kind);
    return e;
}

static void click_at(int x, int y) {
    assert(mouse(WM_LBUTTONDOWN, x, y, 0));
    assert(mouse(WM_LBUTTONUP, x, y, 0));
}

static void test_refresh_and_hide(const V3MF_Panel *p, V3MF_PanelHandle h, V3MF_PanelRow *rows) {
    int z[PANEL_LIMIT];
    V3MF_PanelEvent e = {.struct_size = sizeof(e)};
    assert(panels_snapshot(snapshots, z, 800, 600) == 1);
    panels_drawn(NULL, 800, 600, snapshots, z, 1);
    assert(mouse(WM_LBUTTONDOWN, 60, 200, 0));
    rows[1].value = "Updated";
    assert(!p->set_rows(h, rows, 4, sizeof(*rows)));
    /* A present that began before the text refresh still has valid controls. */
    panels_drawn(NULL, 800, 600, snapshots, z, 1);
    assert(find(h)->drawn && find(h)->draw.revision != snapshots[z[0]].draw.revision);
    assert(mouse(WM_LBUTTONUP, 60, 200, 0));
    assert(next_event(h, V3MF_PANEL_CLICKED).id == 3);

    assert(mouse(WM_LBUTTONDOWN, 60, 200, 0));
    rows[3].id = 4;
    assert(!p->set_rows(h, rows, 4, sizeof(*rows)));
    rows[3].id = 3; /* even changing back must not revive the old press */
    assert(!p->set_rows(h, rows, 4, sizeof(*rows)));
    panels_drawn(NULL, 800, 600, snapshots, z, 1);
    assert(!find(h)->drawn && mouse(WM_LBUTTONUP, 60, 200, 0));
    assert(p->poll(h, &e) == V3MF_ENOTFOUND);

    for (int mode = 0; mode < 3; ++mode) {
        assert(panels_snapshot(snapshots, z, 800, 600) == 1);
        panels_drawn(NULL, 800, 600, snapshots, z, 1);
        click_at(60, 200);
        click_at(60, 170);
        assert(find(h)->pending == 2);
        if (mode == 0) assert(!p->show(h, 0));
        else if (mode == 1) click_at(399, 75);
        else assert(v3mf_gfx_pump_hotkey(VK_F8, V3MF_GFX_MOD_CTRL, 1));
        if (mode != 2) next_event(h, V3MF_PANEL_HIDDEN);
        assert(!p->show(h, 1));
        next_event(h, V3MF_PANEL_SHOWN);
        assert(p->poll(h, &e) == V3MF_ENOTFOUND);
        assert(!p->set_rows(h, rows, 4, sizeof(*rows)));
    }
}

static void test_api(void) {
    bridge.abi_version = 2;
    assert(v3mf_plugin_load(&api) == V3MF_ENOTFOUND && !published);
    bridge.abi_version = 1;
    assert(!v3mf_plugin_load(&api) && tick && !attachments);
    V3MF_API old = api;
    --old.struct_size;
    assert(!v3mf_panel_get(&old));
    V3MF_Panel bad = *published;
    published = &bad;
    bad.poll = NULL;
    assert(!v3mf_panel_get(&api));
    bad = service;
    bad.struct_size--;
    assert(!v3mf_panel_get(&api));
    bad = service;
    ++bad.abi_version;
    assert(!v3mf_panel_get(&api));
    published = &service;
    const V3MF_Panel *p = v3mf_panel_get(&api);
    assert(p && !attachments);
    V3MF_PanelHandle h, b, extras[V3MF_PANEL_PER_OWNER];
    assert(p->create("\xc0\x80", &h) == V3MF_EARG && !h);
    assert(!p->create("Economy", &h));
    for (uint32_t i = 1; i < V3MF_PANEL_PER_OWNER; ++i) assert(!p->create("Test", &extras[i]));
    assert(p->create("Too many", &b) == V3MF_EQUOTA && !b);
    for (uint32_t i = 1; i < V3MF_PANEL_PER_OWNER; ++i) assert(!p->destroy(extras[i]));
    assert(p->set_refresh_interval(h, 49) == V3MF_EARG && !p->set_refresh_interval(h, 500));
    tick(NULL);
    assert(!attachments && !subscribed);
    char text[16] = "Player";
    V3MF_PanelRow rows[] = {
        {sizeof(*rows), V3MF_PANEL_GROUP, 1, 1, "Options", NULL},
        {sizeof(*rows), V3MF_PANEL_TEXT, 0, 0, text, "China"},
        {sizeof(*rows), V3MF_PANEL_CHECKBOX, 2, 0, "Watch", NULL},
        {sizeof(*rows), V3MF_PANEL_BUTTON, 3, 0, "Refresh", NULL}
    };
    assert(!p->set_rows(h, rows, 4, sizeof(*rows)));
    text[0] = 'X';
    assert(find(h)->view.rows[1].label[0] == L'P');
    rows[3].id = 2;
    assert(p->set_rows(h, rows, 4, sizeof(*rows)) == V3MF_EARG);
    assert(p->set_rows(h, rows, 4, sizeof(*rows)-1) == V3MF_EARG);
    assert(p->set_rows(h, rows, 65, sizeof(*rows)) == V3MF_EARG);
    assert(find(h)->view.rows[3].id == 3);
    V3MF_PanelRow extended = rows[0];
    extended.struct_size--;
    assert(p->set_rows(h, &extended, 1, sizeof(extended)) == V3MF_EARG);
    assert(p->set_rows(h, NULL, 1, sizeof(extended)) == V3MF_EARG);
    V3MF_PanelEvent short_event = {.struct_size = sizeof(short_event) - 1};
    assert(p->poll(h, &short_event) == V3MF_EARG);
    client = 2;
    assert(p->destroy(h) == V3MF_EPERM && p->show(h, 1) == V3MF_EPERM);
    assert(!p->create("Other mod", &b));
    client = 1;
    fail_attach = 1;
    assert(!p->show(h, 1));
    tick(NULL);
    next_event(h, V3MF_PANEL_UNAVAILABLE);
    next_event(h, V3MF_PANEL_HIDDEN);
    assert(!attachments && !subscribed && !v3mf_gfx_subscriber_count());
    fail_attach = 0;
    V3MF_Gfx partial = *gfx;
    partial.register_hotkey = reject_hotkey;
    gfx = &partial;
    assert(!p->show(h, 1));
    tick(NULL);
    next_event(h, V3MF_PANEL_UNAVAILABLE);
    assert(!attachments && !subscribed && !v3mf_gfx_subscriber_count());
    gfx = v3mf_gfx_get(&api);
    assert(!p->show(h, 1));
    tick(NULL);
    assert(attachments == 1 && v3mf_gfx_subscriber_count() == 5);
    next_event(h, V3MF_PANEL_SHOWN);
    find(h)->next_refresh = 0;
    next_event(h, V3MF_PANEL_REFRESH);
    V3MF_PanelEvent e = {.struct_size = sizeof(e)};
    assert(p->poll(h, &e) == V3MF_ENOTFOUND);
    rows[3].id = 3;
    test_refresh_and_hide(p, h, rows);
    int z[PANEL_LIMIT];
    assert(panels_snapshot(snapshots, z, 800, 600) == 1);
    panels_drawn(NULL, 800, 600, snapshots, z, 1);
    assert(!mouse(WM_MOUSEMOVE, 0, 0, 0));
    click_at(60, 170);
    click_at(60, 200);
    click_at(60, 110);
    e = next_event(h, V3MF_PANEL_CHANGED);
    assert(e.id == 2 && e.checked == 1);
    assert(next_event(h, V3MF_PANEL_CLICKED).id == 3);
    assert(next_event(h, V3MF_PANEL_CHANGED).id == 1 && find(h)->view.lines == 1);
    click_at(60, 110);
    assert(next_event(h, V3MF_PANEL_CHANGED).checked == 1);
    for (int i = 0; i < ACTION_LIMIT; ++i) click_at(60, 200);
    click_at(60, 170);
    assert(find(h)->view.rows[2].checked == 1);
    for (int i = 0; i < ACTION_LIMIT; ++i) next_event(h, V3MF_PANEL_CLICKED);
    assert(mouse(WM_LBUTTONDOWN, 50, 70, 0) && mouse(WM_MOUSEMOVE, 90, 80, 0));
    assert(mouse(WM_LBUTTONUP, 90, 80, 0));
    assert(find(h)->draw.x == 76 && find(h)->draw.y == 70);
    assert(mouse(WM_LBUTTONDOWN, 455, 247, 0) && mouse(WM_MOUSEMOVE, 410, 190, 0));
    assert(mouse(WM_LBUTTONUP, 410, 190, 0) && find(h)->draw.width == 335);
    assert(mouse(WM_MOUSEWHEEL, 120, 120, -120) && find(h)->view.scroll == 1);
    assert(v3mf_gfx_pump_hotkey(VK_F8, V3MF_GFX_MOD_CTRL, 1));
    next_event(h, V3MF_PANEL_HIDDEN);
    assert(!panels_visible());
    find(h)->next_refresh = 0;
    assert(p->poll(h, &e) == V3MF_ENOTFOUND && !mouse(WM_MOUSEMOVE, 120, 120, 0));
    assert(v3mf_gfx_pump_hotkey(VK_F8, V3MF_GFX_MOD_CTRL, 1));
    next_event(h, V3MF_PANEL_SHOWN);
    client = 2;
    assert(!p->show(b, 1));
    assert(panels_snapshot(snapshots, z, 800, 600) == 2 && z[1] == 1);
    panels_drawn(NULL, 800, 600, snapshots, z, 2);
    click_at(100, 75);
    assert(order[1] == 0);
    dead = 1;
    tick(NULL);
    assert(!find(h) && find(b) && attachments == 1);
    assert(!p->destroy(b));
    tick(NULL);
    assert(!attachments && !v3mf_gfx_subscriber_count());
    assert(!p->create("Replacement", &b) && b != h && p->show(h, 1) == V3MF_EPERM);
    published = NULL;
    assert(p->show(b, 1) == V3MF_EPERM);
    published = p;
    assert(!p->destroy(b));
    puts("PASS panel ABI, identity, copy, quota, events, mouse, hide, fault and detach");
}

/* Set V3MF_PANEL_WARP=1 on a Windows desktop. Use a hidden swap chain, then
 * map a staging copy to verify both the panel and an untouched outside pixel. */
static void test_warp(void) {
    HMODULE lib = LoadLibraryExW(L"d3d11.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    assert(lib);
    PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN create =
        (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)(uintptr_t)GetProcAddress(lib, "D3D11CreateDeviceAndSwapChain");
    assert(create);
    HWND wnd = CreateWindowExW(0, L"STATIC", L"V3MF panel test", WS_POPUP, 0, 0, 960, 720,
                              NULL, NULL, NULL, NULL);
    assert(wnd);
    DXGI_SWAP_CHAIN_DESC desc = {0};
    desc.BufferDesc.Width = 960;
    desc.BufferDesc.Height = 720;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 1;
    desc.SampleDesc.Count = 1;
    desc.OutputWindow = wnd;
    desc.Windowed = TRUE;
    IDXGISwapChain *swap = NULL;
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *dc = NULL;
    assert(SUCCEEDED(create(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &desc,
                            &swap, &dev, NULL, &dc)));
    V3MF_PanelHandle h;
    assert(!published->create("V3MF   /   面板示例", &h));
    V3MF_PanelRow rows[] = {
        {sizeof(*rows), V3MF_PANEL_TEXT, 0, 0, "切换窗口", "Ctrl + F8"},
        {sizeof(*rows), V3MF_PANEL_GROUP, 1, 1, "交互示例", NULL},
        {sizeof(*rows), V3MF_PANEL_TEXT, 0, 0, "刷新次数", "12"},
        {sizeof(*rows), V3MF_PANEL_CHECKBOX, 2, 1, "每秒刷新", NULL},
        {sizeof(*rows), V3MF_PANEL_BUTTON, 3, 0, "重置计数", NULL}
    };
    assert(!published->set_rows(h, rows, 5, sizeof(*rows)) && !published->show(h, 1));
    tick(NULL);
    V3MF_GfxFrame f = {.struct_size = sizeof(f), .hwnd = wnd, .swap_chain = swap,
                       .device = dev, .device_context = dc, .phase = V3MF_GFX_PHASE_PRE};
    f.present_flags = DXGI_PRESENT_TEST;
    v3mf_gfx_pump_present(&f);
    assert(!find(h)->drawn);
    f.present_flags = 0;
    for (int pass = 0; pass < 2; ++pass) {
        ID3D11Texture2D *back = NULL, *readback = NULL;
        assert(SUCCEEDED(IDXGISwapChain_GetBuffer(swap, 0, &texture_id, (void **)&back)));
        D3D11_TEXTURE2D_DESC td;
        ID3D11Texture2D_GetDesc(back, &td);
        ID3D11RenderTargetView *rtv = NULL;
        assert(SUCCEEDED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)back, NULL, &rtv)));
        const FLOAT clear[] = {0, 0, 0, 1};
        ID3D11DeviceContext_ClearRenderTargetView(dc, rtv, clear);
        ID3D11RenderTargetView_Release(rtv);
        v3mf_gfx_pump_present(&f);
        assert(find(h)->drawn && surfaces[0].bitmap);
        HBITMAP original = surfaces[0].bitmap;
        v3mf_gfx_pump_present(&f);
        assert(original == surfaces[0].bitmap);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = td.MiscFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        assert(SUCCEEDED(ID3D11Device_CreateTexture2D(dev, &td, NULL, &readback)));
        ID3D11DeviceContext_CopyResource(dc, (ID3D11Resource *)readback, (ID3D11Resource *)back);
        D3D11_MAPPED_SUBRESOURCE map;
        assert(SUCCEEDED(ID3D11DeviceContext_Map(dc, (ID3D11Resource *)readback, 0, D3D11_MAP_READ, 0, &map)));
        int dpi = surfaces[0].dpi;
        uint32_t *row = (uint32_t *)((char *)map.pData + (size_t)px(67, dpi)*map.RowPitch);
        uint32_t color = row[px(38, dpi)];
        printf("WARP %ux%u dpi=%d pixel=%08x outside=%08x\n", td.Width, td.Height, dpi, color, row[0]);
        assert(color == (pass ? 0xffefc67bu : 0xff7bc6efu) && row[0] == 0xff000000u);
        ID3D11DeviceContext_Unmap(dc, (ID3D11Resource *)readback, 0);
        ID3D11Texture2D_Release(readback);
        ID3D11Texture2D_Release(back);
        V3MF_GfxInputResult result;
        assert(!v3mf_gfx_pump_wndproc(wnd, WM_MOUSEMOVE, 0, MAKELPARAM(2, 2), &result));
        assert(v3mf_gfx_pump_wndproc(wnd, WM_MOUSEMOVE, 0, MAKELPARAM(160, 190), &result));
        assert(result.want_capture_mouse && !result.want_capture_keyboard);
        if (pass == 0) {
            v3mf_gfx_pump_resize(1024, 768, 1);
            assert(!find(h)->drawn && !surfaces[0].bitmap);
            assert(SUCCEEDED(IDXGISwapChain_ResizeBuffers(swap, 1, 1024, 768, DXGI_FORMAT_B8G8R8A8_UNORM, 0)));
            v3mf_gfx_pump_resize(1024, 768, 0);
        }
    }
    v3mf_gfx_pump_device_reset(1);
    assert(!surfaces[0].bitmap && !find(h)->drawn);
    v3mf_gfx_pump_device_reset(0);
    v3mf_gfx_pump_present(&f);
    assert(find(h)->drawn);
    int x = px(400, surfaces[0].dpi) * 960 / 1024;
    int y = px(75, surfaces[0].dpi) * 720 / 768;
    V3MF_GfxInputResult result;
    assert(v3mf_gfx_pump_wndproc(wnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y), &result));
    assert(v3mf_gfx_pump_wndproc(wnd, WM_LBUTTONUP, 0, MAKELPARAM(x, y), &result));
    assert(!panels_visible());
    assert(!v3mf_gfx_pump_wndproc(wnd, WM_MOUSEMOVE, 0, MAKELPARAM(x, y), &result));
    v3mf_gfx_pump_present(&f);
    assert(!surfaces[0].bitmap);
    assert(v3mf_gfx_pump_hotkey(VK_F8, V3MF_GFX_MOD_CTRL, 1));
    v3mf_gfx_pump_present(&f);
    assert(find(h)->drawn && surfaces[0].bitmap);
    assert(!published->destroy(h));
    tick(NULL);
    assert(!surfaces[0].bitmap && !attachments);
    IDXGISwapChain_Release(swap);
    ID3D11DeviceContext_Release(dc);
    ID3D11Device_Release(dev);
    DestroyWindow(wnd);
    FreeLibrary(lib);
}

int main(void) {
    v3mf_gfx_start(&api, gfx_owner, NULL, NULL);
    V3mfGfxBackend backend = {sizeof(backend), connect, disconnect, NULL, NULL};
    v3mf_gfx_set_backend(&backend);
    test_api();
    if (GetEnvironmentVariableW(L"V3MF_PANEL_WARP", NULL, 0) > 1) test_warp();
    v3mf_gfx_stop();
    puts("test_panel: ALL PASSED");
    return 0;
}
