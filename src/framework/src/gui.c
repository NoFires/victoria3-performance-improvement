/* SPDX-License-Identifier: MIT
 * Zero-argument game GUI bindings. Engine entries point only at permanent
 * host functions. A disabled slot is never reused for a different callback.
 */
#include "gui.h"
#include "startup.h"
#include "gui_menu.h"
#include <string.h>

#define GUI_TEXT_SITE GUI_SITE
#define GUI_SITE(name, rva, ...) GUI_##name = rva,
enum {
#include "gui_sites.inc"
#include "gui_text_sites.inc"
    GUI_READY = 0x5cf8aa4, GUI_PER_PLUGIN = 16
};
#undef GUI_SITE
#define GUI_SITE(name, rva, ...) {rva, {__VA_ARGS__}},
static const struct { uint32_t offset; unsigned char bytes[24]; } gui_sites[] = {
#include "gui_sites.inc"
#include "gui_text_sites.inc"
};
#undef GUI_SITE

#undef GUI_TEXT_SITE
_Static_assert(START_STATE == V3MF_GUI_PANEL_STATE && START_MARKET == V3MF_GUI_PANEL_MARKET, "panel ids");
typedef struct { const char *s; int length, flags; } GuiTextView;
typedef struct {
    union { char text[16]; const char *ptr; } data;
    size_t length, capacity;
} GuiString;
typedef struct { GuiString description; uintptr_t args[3]; } GuiDesc;
_Static_assert(sizeof(GuiString) == 32 && sizeof(GuiDesc) == 56, "1.15.3 GUI description ABI");
typedef uint8_t (*GuiExec)(void *, void *, void *);
typedef uint8_t (*GuiRegister)(const GuiString *, GuiExec, GuiExec, void *, void *, int, GuiDesc *);
typedef struct {
    char name[V3MF_GUI_MAX_NAME + 1];
    v3mf_gui_action_fn action;
    v3mf_gui_bool_fn query;
    v3mf_gui_text_fn text;
    char buffer[V3MF_GUI_TEXT_CAP];
    void *user;
    HMODULE owner;
    volatile LONG published, disabled;
} GuiSlot;

/* The game supplies no per-global userdata. Use a fixed family of ordinary
 * C callbacks for all three signatures, with no dynamic code or entry hooks. */
#define GUI_SLOTS(X) \
    X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) \
    X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) \
    X(16) X(17) X(18) X(19) X(20) X(21) X(22) X(23) \
    X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31) \
    X(32) X(33) X(34) X(35) X(36) X(37) X(38) X(39) \
    X(40) X(41) X(42) X(43) X(44) X(45) X(46) X(47) \
    X(48) X(49) X(50) X(51) X(52) X(53) X(54) X(55) \
    X(56) X(57) X(58) X(59) X(60) X(61) X(62) X(63) \
    X(64) X(65) X(66) X(67) X(68) X(69) X(70) X(71) \
    X(72) X(73) X(74) X(75) X(76) X(77) X(78) X(79) \
    X(80) X(81) X(82) X(83) X(84) X(85) X(86) X(87) \
    X(88) X(89) X(90) X(91) X(92) X(93) X(94) X(95) \
    X(96) X(97) X(98) X(99) X(100) X(101) X(102) X(103) \
    X(104) X(105) X(106) X(107) X(108) X(109) X(110) X(111) \
    X(112) X(113) X(114) X(115) X(116) X(117) X(118) X(119) \
    X(120) X(121) X(122) X(123) X(124) X(125) X(126) X(127) \
    X(128) X(129) X(130) X(131) X(132) X(133) X(134) X(135) \
    X(136) X(137) X(138) X(139) X(140) X(141) X(142) X(143) \
    X(144) X(145) X(146) X(147) X(148) X(149) X(150) X(151) \
    X(152) X(153) X(154) X(155) X(156) X(157) X(158) X(159) \
    X(160) X(161) X(162) X(163) X(164) X(165) X(166) X(167)
static uint8_t gui_invoke(unsigned index, void *result);
#define GUI_FN(i) static uint8_t gui_exec_##i(void *ctx, void *result, void *args) { \
    (void)ctx; (void)args; return gui_invoke(i, result); }
GUI_SLOTS(GUI_FN)
#undef GUI_FN
#define GUI_ADDR(i) gui_exec_##i,
static const GuiExec gui_functions[] = {GUI_SLOTS(GUI_ADDR)};
#undef GUI_ADDR
#undef GUI_SLOTS
enum { GUI_MAX = sizeof(gui_functions)/sizeof(gui_functions[0]) };

static struct {
    const V3MF_API *api;
    GuiOwner caller;
    GuiSwap swap;
    GuiFault fault;
    GuiSlot slots[GUI_MAX];
    volatile LONG count;
    DWORD main_id;
    int accepting, inside, internal;
    void *(*array_init)(void *);
    GuiRegister action, query, text;
    void (*set_text)(void *, const GuiTextView *);
    void (*set_bool)(void *, const uint8_t *);
} gui;

static int gui_layout(const V3MF_API *api) {
    if (api->image_size() != 0x612f000 || strcmp(api->game_build_id(), "6b0d428d-612f000") ||
        strcmp(api->game_version(), "release/1.15.3")) return 0;
    const unsigned char *image = (const unsigned char *)api->image_base();
    if (!image) return 0;
    for (size_t i = 0; i < sizeof(gui_sites)/sizeof(gui_sites[0]); ++i)
        if (memcmp(image + gui_sites[i].offset, gui_sites[i].bytes, 24)) return 0;
    return 1;
}

static int gui_window(const V3MF_API *api) {
    return api->load_mode() != V3MF_MODE_OFFLINE_TESTKIT && gui_layout(api) &&
           !*(const volatile uint8_t *)(api->image_base() + GUI_READY);
}

static int gui_name(const char *name) {
    if (!name || strncmp(name, "V3MF", 4) || !name[4]) return 0;
    for (size_t i = 4; name[i]; ++i) {
        char c = name[i];
        if (i >= V3MF_GUI_MAX_NAME || !(('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z') ||
            ('0' <= c && c <= '9') || c == '_')) return 0;
    }
    return 1;
}

static int gui_plugin_name(const char *name) {
    return gui_name(name) && _strnicmp(name, "V3MFSettings", 12) != 0;
}

static int gui_queue(const char *name, v3mf_gui_action_fn action, v3mf_gui_bool_fn query,
                     v3mf_gui_text_fn text, void *user) {
    if (GetCurrentThreadId() != gui.main_id) return V3MF_EPERM;
    if (!gui.accepting) return V3MF_EBUSY;
    HMODULE owner = gui.caller(), module = NULL;
    if (!owner) return V3MF_EPERM;
    if (!gui_plugin_name(name) || (!action && !query && !text)) return V3MF_EARG;
    LPCWSTR addr = action ? (LPCWSTR)(void *)action : query ? (LPCWSTR)(void *)query : (LPCWSTR)(void *)text;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            addr, &module) || module != owner) return V3MF_EPERM;
    int used = 0;
    for (LONG i = 0; i < gui.count; ++i) {
        GuiSlot *s = &gui.slots[i];
        if (s->disabled) continue;
        if (!_stricmp(name, s->name)) return V3MF_EEXIST;
        used += s->owner == owner;
    }
    if (gui.count - gui.internal >= 64 || gui.count >= GUI_MAX || used >= GUI_PER_PLUGIN) return V3MF_EQUOTA;
    GuiSlot *s = &gui.slots[gui.count];
    memcpy(s->name, name, strlen(name) + 1);
    s->action = action;
    s->query = query;
    s->text = text;
    s->owner = owner;
    s->user = user;
    InterlockedIncrement(&gui.count);
    return V3MF_OK;
}

static int gui_action(const char *name, v3mf_gui_action_fn fn, void *user) {
    return gui_queue(name, fn, NULL, NULL, user);
}
static int gui_bool(const char *name, v3mf_gui_bool_fn fn, void *user) {
    return gui_queue(name, NULL, fn, NULL, user);
}
static int gui_text(const char *name, v3mf_gui_text_fn fn, void *user) {
    return gui_queue(name, NULL, NULL, fn, user);
}

int v3mf_gui_internal(const char *name, v3mf_gui_action_fn action, v3mf_gui_bool_fn query,
                      v3mf_gui_text_fn text, void *user) {
    if (!gui.accepting || GetCurrentThreadId() != gui.main_id || !gui_name(name) ||
        strncmp(name, "V3MFSettings", 12) || gui.internal >= GUI_MAX-64 || gui.count >= GUI_MAX) return V3MF_EBUSY;
    for (LONG i = 0; i < gui.count; ++i)
        if (!_stricmp(gui.slots[i].name, name)) return V3MF_EEXIST;
    GuiSlot *slot = &gui.slots[gui.count];
    strcpy(slot->name, name);
    slot->action = action;
    slot->query = query;
    slot->text = text;
    slot->user = user;
    ++gui.internal;
    InterlockedIncrement(&gui.count);
    return V3MF_OK;
}

static int gui_registered(const char *name) {
    if (!name) return 0;
    for (LONG i = 0; i < gui.count; ++i) {
        GuiSlot *s = &gui.slots[i];
        if (s->published && !s->disabled && !strcmp(name, s->name)) return 1;
    }
    return 0;
}

static uint8_t gui_invoke(unsigned index, void *result) {
    GuiSlot *s = &gui.slots[index];
    volatile uint8_t value = 0;
    if ((s->query || s->text) && !result) return 0;
    GuiTextView view = {"", 0, 0};
    if (GetCurrentThreadId() == gui.main_id && !gui.inside && s->published && !s->disabled) {
        gui.inside = 1;
        HMODULE prev = gui.swap(s->owner);
        DWORD fault = 0;
        __try {
            if (s->query) value = s->query(s->user) != 0;
            else if (s->text) {
                s->buffer[0] = 0;
                s->buffer[sizeof(s->buffer)-1] = 0;
                s->text(s->buffer, sizeof(s->buffer), s->user);
                size_t n = strnlen(s->buffer, sizeof(s->buffer));
                if (n && n < sizeof(s->buffer) &&
                    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s->buffer, (int)n, NULL, 0))
                    view = (GuiTextView){s->buffer, (int)n, 0};
            } else s->action(s->user);
        } __except (fault = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
            value = 0;
        }
        gui.swap(prev);
        if (fault) gui.fault(s->owner, fault, s->query ? "gui_bool" : s->text ? "gui_text" : "gui_action");
        gui.inside = 0;
    }
    if (s->query) {
        const uint8_t v = value;
        gui.set_bool(result, &v);
    } else if (s->text) gui.set_text(result, &view);
    return 1;
}

int v3mf_gui_busy(void) { return gui.inside; }

void v3mf_gui_disable(HMODULE owner) {
    if (!owner) return;
    LONG count = InterlockedCompareExchange(&gui.count, 0, 0);
    for (LONG i = 0; i < count; ++i)
        if (gui.slots[i].owner == owner) InterlockedExchange(&gui.slots[i].disabled, 1);
}

static int gui_bind(GuiSlot *s, GuiExec exec) {
    GuiString name = {0};
    name.length = strlen(s->name);
    if (name.length < sizeof(name.data.text)) {
        name.capacity = 15;
        memcpy(name.data.text, s->name, name.length + 1);
    } else {
        name.capacity = name.length;
        name.data.ptr = s->name;
    }
    /* The registrar copies the name and consumes an empty description. */
    GuiDesc desc = {0};
    desc.description.capacity = 15;
    gui.array_init(desc.args);
    if (s->text) return gui.text(&name, exec, NULL, NULL, NULL, 0, &desc);
    if (s->query) return gui.query(&name, exec, NULL, NULL, NULL, 0, &desc);
    return gui.action(&name, NULL, exec, NULL, NULL, 0, &desc);
}

void v3mf_gui_publish(void) {
    if (!gui.accepting || GetCurrentThreadId() != gui.main_id) return;
    gui.accepting = 0;
    if (!gui_window(gui.api)) {
        gui.api->log(V3MF_LOG_WARN, "gui", "registration window closed");
        return;
    }
    int published = 0;
    for (LONG i = 0; i < gui.count; ++i) {
        GuiSlot *s = &gui.slots[i];
        if (s->disabled) continue;
        if (gui_bind(s, gui_functions[i])) {
            InterlockedExchange(&s->published, 1);
            ++published;
        } else {
            gui.api->log(V3MF_LOG_WARN, "gui", "registration failed for %s", s->name);
        }
    }
    gui.api->log(V3MF_LOG_INFO, "gui", "queued %d native GUI bindings for engine initialization", published);
}

static int gui_menu_pack(const char *id, const char *widget) {
    if (GetCurrentThreadId() != gui.main_id || !gui.caller()) return V3MF_EPERM;
    if (!gui_plugin_name(widget)) return V3MF_EARG;
    return v3mf_startup_menu_pack(id, widget, gui_build_menu);
}

int v3mf_gui_settings(void) {
    if (!gui.internal || gui.accepting) return V3MF_EBUSY;
    for (LONG i = 0; i < gui.count; ++i)
        if (!gui.slots[i].owner && !gui.slots[i].published) return V3MF_EFAIL;
    return v3mf_startup_settings(gui_build_menu);
}

int v3mf_gui_page(const char *id, const char *widget) {
    if (GetCurrentThreadId() != gui.main_id || !gui.caller()) return V3MF_EPERM;
    if (!gui_plugin_name(widget)) return V3MF_EARG;
    return v3mf_startup_page(id, widget);
}

static int gui_panel_pack(const char *id, const char *market, const char *state) {
    if (GetCurrentThreadId() != gui.main_id || !gui.caller()) return V3MF_EPERM;
    if ((market && !gui_plugin_name(market)) || (state && !gui_plugin_name(state))) return V3MF_EARG;
    return v3mf_startup_panel_pack(id, market, state, gui_build_menu);
}

const V3MF_Gui *v3mf_gui_service(void) {
    static const V3MF_Gui service = {
        sizeof(V3MF_Gui), V3MF_GUI_VERSION, gui_action, gui_bool, gui_registered,
        gui_menu_pack, v3mf_startup_menu_mounted,
        gui_text, gui_panel_pack, v3mf_startup_panel_mounted
    };
    return gui.api ? &service : NULL;
}

void v3mf_gui_start(const V3MF_API *api, GuiOwner owner, GuiSwap swap, GuiFault fault) {
    if (!gui_window(api)) {
        api->log(V3MF_LOG_WARN, "gui", "unsupported image or late GUI registration, service unavailable");
        return;
    }
    gui.caller = owner;
    gui.swap = swap;
    gui.fault = fault;
    gui.main_id = api->main_thread_id();
    uintptr_t base = api->image_base();
    gui.array_init = (void *)(base + GUI_ARRAY);
    gui.action = (GuiRegister)(base + GUI_ACTION);
    gui.text = (GuiRegister)(base + GUI_TEXT);
    gui.set_text = (void *)(base + GUI_TEXT_ASSIGN);
    gui.query = (GuiRegister)(base + GUI_QUERY);
    gui.set_bool = (void *)(base + GUI_BOOL);
    gui.accepting = 1;
    gui.api = api;
}
