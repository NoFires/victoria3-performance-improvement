/* SPDX-License-Identifier: MIT
 * Read-only inspector. Only display() and its helpers read game objects, in
 * the consumer's main-thread callback. Never retain a V3MF_ObjectRef.
 */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "v3mf_objects.h"
#include "v3mf_panel.h"
#include "v3mf_services.h"
#include "../diagnostic_link.h"

#define TAG "v3mf-inspector"
V3MF_PLUGIN_MANIFEST_EX(TAG, "1.1.0", "V3MF", "Read-only single-player object inspector",
                        "release/1.15.3", V3MF_PANEL_PROVIDER, "gui data", V3MF_FLAG_REQUIRE_BUILD, 2u);

static const struct Kind {
    uint16_t type;
    const char *key, *label, *getter;
} kinds[] = {
    {V3MF_SCRIPT_COUNTRY, "country", "国家", "Country.GetNameNoFormatting"},
    {V3MF_SCRIPT_STATE, "state", "州", "State.GetNameNoFormatting"},
    {V3MF_SCRIPT_BUILDING, "building", "建筑", "Building.GetNameNoFormatting"},
    {V3MF_SCRIPT_MARKET, "market", "市场", "Market.GetNameNoFormatting"},
    {V3MF_SCRIPT_CHARACTER, "character", "人物", "Character.GetFullName"},
    {V3MF_SCRIPT_INTEREST_GROUP, "interest_group", "利益集团", "InterestGroup.GetNameNoFormatting"},
    {V3MF_SCRIPT_POP, "pop", "人口群体", "Pop.GetNameNoIcon"}
};
enum { COUNTRY, STATE, KIND_COUNT = sizeof(kinds) / sizeof(*kinds), PAGE_SIZE = 4, HISTORY = 32 };
enum Screen { PLAYER, TYPES, LIST, DETAIL, INVALID };
enum Action {
    HOME = 1, BROWSE, OWNED, PREV, NEXT, FIRST, BACK, RELOAD, TRACK, COPY,
    ERRORS, TYPE_BASE = 20, PICK_BASE = 40
};

typedef struct Field {
    const char *label;
    char value[512];
} Field;
typedef struct Snapshot {
    V3MF_ScriptScope scope;
    Field fields[6];
    int count;
    uint32_t states;
} Snapshot;
typedef struct Browser {
    enum Screen screen;
    int kind, owned, from_list, tracking;
    uint32_t player, cursor, next, history[HISTORY], page, depth;
    int player_known, items, more;
    V3MF_ScriptScope list[PAGE_SIZE], selected;
    Snapshot last;
    char change[1100];
} Browser;

static const V3MF_API *host;
static V3MF_PanelHandle window;
static Browser browser;
static int visible;
static uint64_t generation;
static volatile LONG reset_serial;
static LONG seen_reset;
static uint32_t action_base;
static SRWLOCK request_lock = SRWLOCK_INIT;

typedef struct Request {
    int pending, kind; /* -1 returns to player overview */
    uint32_t id;
    uint64_t generation;
    LONG reset;
} Request;
static Request request;

static LONG epoch(void) {
    return InterlockedCompareExchange(&reset_serial, 0, 0);
}

static void invalidate(const char *name, void *data, void *user) {
    (void)user;
    if (!strcmp(name, V3MF_EVENT_SERVICE_REMOVED)) {
        const V3MF_ServiceRemoved *s = (const V3MF_ServiceRemoved *)data;
        if (!s || s->struct_size < sizeof(*s) ||
            (strcmp(s->name, V3MF_PANEL_SERVICE) && strcmp(s->name, V3MF_OBJECTS_SERVICE) &&
             strcmp(s->name, V3MF_DATA_SERVICE) && strcmp(s->name, V3PERF_SESSION_SERVICE))) return;
    }
    InterlockedIncrement(&reset_serial);
}

/* The console may run on a worker. Parse only named types and unsigned IDs.
 * Keep a single latest intent instead of queuing references or script text. */
static int parse_request(const char *args, Request *r) {
    char key[32], number[32], extra;
    r->kind = -1;
    if (!args || !args[strspn(args, " \t\r\n")]) return 1;
    if (sscanf(args, "%31s %31s %c", key, number, &extra) != 2) return 0;
    for (int i = 0; i < KIND_COUNT; ++i) if (!_stricmp(key, kinds[i].key)) r->kind = i;
    if (r->kind < 0 || number[0] < '0' || number[0] > '9') return 0;
    int base = !_strnicmp(number, "0x", 2) ? 16 : 10;
    char *end = NULL;
    unsigned long long id = strtoull(number, &end, base);
    if (*end || id >= UINT32_MAX) return 0;
    r->id = (uint32_t)id;
    return 1;
}

static int enqueue_request(Request r) {
    if (r.kind >= 0) {
        const V3PerfSessionV1 *s = v3perf_session_get(host);
        if (!s || !s->is_singleplayer()) return V3MF_EPERM;
        r.generation = s->session_gen();
    }
    AcquireSRWLockExclusive(&request_lock);
    request = r;
    ReleaseSRWLockExclusive(&request_lock);
    return V3MF_OK;
}

static int open_inspector(uint32_t type, uint32_t id) {
    Request r = {.pending=1, .kind=-1, .id=id, .reset=epoch()};
    if (type) {
        for (int i=0; i<KIND_COUNT; ++i) if (kinds[i].type == type) r.kind = i;
        if (r.kind < 0 || id == UINT32_MAX) return V3MF_EARG;
    } else if (id) return V3MF_EARG;
    return enqueue_request(r);
}
static const DiagnosticLink inspector_link = {sizeof(DiagnosticLink),1,open_inspector};

static void inspect_command(const char *args, void *user) {
    (void)user;
    Request r = {.pending = 1, .reset = epoch()};
    if (!parse_request(args, &r))
        host->print("v3inspect [country|state|building|market|character|interest_group|pop <id>]\n");
    else if (enqueue_request(r))
        host->print("Inspector requires a single-player session.\n");
}

static int copy_unicode(const char *text) {
    HWND owner = GetActiveWindow();
    if (!owner) owner = GetForegroundWindow();
    DWORD pid = 0;
    if (!owner || !GetWindowThreadProcessId(owner, &pid) || pid != GetCurrentProcessId()) return 0;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (!n) return 0;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (size_t)n * sizeof(wchar_t));
    if (!mem) return 0;
    wchar_t *dst = (wchar_t *)GlobalLock(mem);
    int ready = dst && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, dst, n) == n;
    if (dst) GlobalUnlock(mem);
    if (ready && OpenClipboard(owner)) {
        int ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
        CloseClipboard();
        if (ok) return 1; /* clipboard owns the allocation */
    }
    GlobalFree(mem);
    return 0;
}

static int format_copy(const Snapshot *s, char *out, size_t cap) {
    int written = snprintf(out, cap, "v3inspect %s 0x%08X\r\nscope=%u id=%u\r\n",
                           kinds[browser.kind].key, (unsigned)s->scope.id,
                           (unsigned)s->scope.type, (unsigned)s->scope.id);
    if (written < 0 || (size_t)written >= cap) return 0;
    for (int i = 0; i < s->count; ++i) {
        int n = snprintf(out + written, cap - written, "%s\t%s\r\n",
                         s->fields[i].label, s->fields[i].value);
        if (n < 0 || (size_t)n >= cap - written) return 0;
        written += n;
    }
    return 1;
}

/* Label strings are copied once more by the panel service before returning.
 * Preserve UTF-8 boundaries even for long localized character or pop names. */
enum { MAX_ROWS = 20, BYTES = V3MF_PANEL_MAX_TEXT + 1 };
typedef struct Page {
    V3MF_PanelRow rows[MAX_ROWS];
    char strings[MAX_ROWS][2][BYTES];
    uint32_t count;
} Page;

static void shorten(char out[BYTES], const char *text) {
    size_t n = strlen(text);
    int cut = n >= BYTES;
    if (cut) {
        n = BYTES - 4;
        while (n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
    }
    for (size_t i = 0; i < n; ++i) out[i] = (unsigned char)text[i] < 32 ? ' ' : text[i];
    out[n] = 0;
    if (cut) memcpy(out + n, "...", 4);
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, out, -1, NULL, 0)) strcpy(out, "?");
}

static void row(Page *p, unsigned id, const char *label, const char *value) {
    if (p->count >= MAX_ROWS) return;
    uint32_t i = p->count++;
    uint32_t kind = !id ? V3MF_PANEL_TEXT : id == TRACK ? V3MF_PANEL_CHECKBOX : V3MF_PANEL_BUTTON;
    shorten(p->strings[i][0], label);
    if (value) shorten(p->strings[i][1], value);
    p->rows[i] = (V3MF_PanelRow){sizeof(V3MF_PanelRow), kind, id ? action_base + id : 0,
                                 id == TRACK && browser.tracking, p->strings[i][0],
                                 value ? p->strings[i][1] : NULL};
}

static void publish(const V3MF_Panel *p, const Page *page) {
    int rc = p->set_rows(window, page->rows, page->count, sizeof(page->rows[0]));
    if (rc) {
        p->set_rows(window, NULL, 0, sizeof(V3MF_PanelRow));
        host->log(V3MF_LOG_WARN, TAG, "panel update failed rc=%d", rc);
    }
}

static void clear_browser(void) {
    memset(&browser, 0, sizeof(browser));
    action_base += 256u; /* invalidate queued actions from the previous view */
}

static void message(const V3MF_Panel *p, const char *why, int rc) {
    /* Keep the retry button stable while waiting for a world to load. */
    if (browser.player_known || browser.screen != PLAYER) clear_browser();
    Page page = {0};
    row(&page, 0, why, NULL);
    if (rc) {
        char code[32];
        snprintf(code, sizeof(code), "%d", rc);
        row(&page, 0, "返回码", code);
    }
    row(&page, HOME, "重新读取玩家国家", NULL);
    if (tool_link(host,0)) row(&page,ERRORS,"返回脚本错误分析",NULL);
    publish(p, &page);
}

static int displayable(int rc) {
    return rc == V3MF_DATA_ESIZE || rc == V3MF_DATA_ECONTEXT || rc == V3MF_DATA_EPARSE;
}

static int read_name(const V3MF_Objects *o, const V3MF_ObjectRef *ref, int kind, char *out, size_t cap) {
    int rc = o->read(ref, kinds[kind].getter, out, cap);
    if (!rc && !*out) snprintf(out, cap, "未命名");
    if (displayable(rc)) {
        snprintf(out, cap, "名称不可用 (%d)", rc);
        return V3MF_OK;
    }
    return rc;
}

static Field *field(Snapshot *s, const char *label) {
    if (s->count < 0 || (size_t)s->count >= sizeof(s->fields) / sizeof(s->fields[0])) return NULL;
    Field *f = &s->fields[s->count++];
    f->label = label;
    return f;
}

static int resolve_selection(const V3MF_Objects *o, const V3MF_ObjectRef *player,
                             V3MF_ObjectRef *ref, V3MF_ObjectRef *owner) {
    int rc = o->resolve(&browser.selected, ref);
    if (rc || browser.kind != STATE) return rc;
    rc = o->state_owner(ref, owner);
    if (rc && rc != V3MF_ENOTFOUND) return rc;
    if (browser.owned && (rc || owner->scope.id != player->scope.id)) return V3MF_OBJECT_ESTALE;
    if (rc) *owner = (V3MF_ObjectRef){0};
    return V3MF_OK;
}

static int read_detail(const V3MF_Objects *o, const V3MF_ObjectRef *player, Snapshot *s) {
    V3MF_ObjectRef ref = *player, owner = {0};
    int rc = 0;
    if (browser.screen == DETAIL) {
        rc = resolve_selection(o, player, &ref, &owner);
        if (rc) return rc;
    }
    s->scope = ref.scope;
    Field *f = field(s, browser.screen == PLAYER ? "玩家国家" : kinds[browser.kind].label);
    if (!f) return V3MF_EQUOTA;
    rc = read_name(o, &ref, browser.kind, f->value, sizeof(f->value));
    if (rc) return rc;
    f = field(s, "完整 ID");
    if (!f) return V3MF_EQUOTA;
    snprintf(f->value, sizeof(f->value), "0x%08X", (unsigned)ref.scope.id);
    if (browser.kind == COUNTRY) {
        rc = o->state_count(&ref, &s->states);
        if (rc) return rc;
        f = field(s, "所属州");
        if (!f) return V3MF_EQUOTA;
        snprintf(f->value, sizeof(f->value), "%u", s->states);
        if (ref.scope.id == player->scope.id) {
            const V3MF_Data *data = v3mf_data_get(host);
            if (data) {
                static const char *const labels[] = {"国内生产总值", "总人口"};
                static const char *const getters[] = {"GetPlayer.GetGDP|0",
                    "GetMetaPlayer.GetPlayedOrObservedCountry.GetTotalPopulation"};
                for (int i = 0; i < 2; ++i) {
                    f = field(s, labels[i]);
                    if (!f) return V3MF_EQUOTA;
                    rc = data->read(getters[i], f->value, sizeof(f->value));
                    if (rc && !displayable(rc)) return rc;
                    if (rc) snprintf(f->value, sizeof(f->value), "不可用 (%d)", rc);
                }
            }
        }
    } else if (browser.kind == STATE) {
        f = field(s, "所属国家");
        if (!f) return V3MF_EQUOTA;
        if (!owner.scope.type) strcpy(f->value, "无");
        else {
            rc = read_name(o, &owner, COUNTRY, f->value, sizeof(f->value));
            if (rc) return rc;
            f = field(s, "所属国 ID");
            if (!f) return V3MF_EQUOTA;
            snprintf(f->value, sizeof(f->value), "0x%08X", (unsigned)owner.scope.id);
        }
        f = field(s, "基础设施");
        if (!f) return V3MF_EQUOTA;
        rc = o->read(&ref, "State.GetInfrastructure|1", f->value, sizeof(f->value));
        if (rc && !displayable(rc)) return rc;
        if (rc) snprintf(f->value, sizeof(f->value), "不可用 (%d)", rc);
    }
    if (browser.screen == DETAIL) {
        f = field(s, "作用域");
        if (!f) return V3MF_EQUOTA;
        snprintf(f->value, sizeof(f->value), "%s / %u", kinds[browser.kind].key, (unsigned)s->scope.type);
    }
    return V3MF_OK;
}

/* Track formatted game values. No inference about numeric economic deltas. */
static void compare_detail(const Snapshot *s) {
    const Snapshot *old = &browser.last;
    if (!browser.tracking || !old->count || s->scope.type != old->scope.type || s->scope.id != old->scope.id) {
        browser.change[0] = 0;
        return;
    }
    for (int i = 0; i < s->count; ++i) {
        for (int j = 0; j < old->count; ++j) {
            const Field *before = &old->fields[j], *now = &s->fields[i];
            if (!strcmp(before->label, now->label) && strcmp(before->value, now->value)) {
                snprintf(browser.change, sizeof(browser.change), "%s  %s → %s",
                         now->label, before->value, now->value);
                return;
            }
        }
    }
}

static void draw_detail(Page *page, const Snapshot *s, int copied) {
    if (browser.screen == DETAIL) row(page, browser.from_list ? BACK : HOME,
        browser.from_list ? "‹  返回对象列表" : "‹  返回玩家概览", NULL);
    for (int i = 0; i < s->count; ++i) row(page, 0, s->fields[i].label, s->fields[i].value);
    if (browser.screen == PLAYER) {
        row(page, OWNED, "浏览所属州", NULL);
        row(page, BROWSE, "浏览全部对象类型", NULL);
    } else {
        row(page, 0, kinds[browser.kind].getter, NULL);
    }
    row(page, TRACK, "每秒跟踪变化", NULL);
    if (browser.tracking) row(page, 0, browser.change[0] ? browser.change : "等待字段变化", NULL);
    row(page, RELOAD, "立即刷新", NULL);
    row(page, COPY, copied > 0 ? "已复制快照" : copied < 0 ? "复制失败，点击重试" : "复制快照", NULL);
    if (tool_link(host,0)) row(page,ERRORS,"返回脚本错误分析",NULL);
}

static int draw_list(const V3MF_Objects *o, const V3MF_ObjectRef *player, Page *page) {
    uint32_t cursor = browser.cursor, count = 0;
    const struct Kind *k = &kinds[browser.kind];
    if (browser.owned) {
        int rc = o->state_count(player, &count);
        if (rc) return rc;
    }
    char title[128];
    snprintf(title, sizeof(title), "‹  %s   /   第 %u 页   ·   返回", browser.owned ? "所属州" : k->label,
             browser.page + 1);
    row(page, browser.owned ? HOME : BROWSE, title, NULL);
    browser.items = 0;
    browser.more = 0;
    for (int i = 0; i <= PAGE_SIZE; ++i) {
        V3MF_ObjectRef ref;
        if (browser.owned && cursor >= count) break;
        uint32_t before = cursor;
        int rc = browser.owned ? o->state_at(player, cursor++, &ref) : o->next(k->type, &cursor, &ref);
        if (rc == V3MF_ENOTFOUND) break;
        if (rc) return rc;
        if (cursor <= before || ref.scope.type != k->type) return V3MF_DATA_ECONTEXT;
        if (i == PAGE_SIZE) {
            browser.more = 1;
            browser.next = before; /* replay the lookahead on the next page */
            break;
        }
        char name[512], caption[560];
        rc = read_name(o, &ref, browser.kind, name, sizeof(name));
        if (rc) return rc;
        snprintf(caption, sizeof(caption), "0x%08X    %s", (unsigned)ref.scope.id, name);
        row(page, PICK_BASE + i, caption, NULL);
        browser.list[browser.items++] = ref.scope;
    }
    if (!browser.items) row(page, 0, "本页暂无对象", NULL);
    if (browser.depth) row(page, PREV, "上一页", NULL);
    if (browser.more) row(page, NEXT, "下一页", NULL);
    if (browser.page > 1) row(page, FIRST, "回到第一页", NULL);
    row(page, RELOAD, "重新读取本页", NULL);
    return 0;
}

static void navigate(unsigned action, unsigned checked) {
    if (action == HOME || action == BROWSE || action == OWNED ||
        (action >= TYPE_BASE && action < TYPE_BASE + KIND_COUNT)) {
        clear_browser();
        if (action == HOME) return;
        if (action == BROWSE) { browser.screen = TYPES; return; }
        browser.screen = LIST;
        browser.owned = action == OWNED;
        browser.kind = browser.owned ? STATE : (int)(action - TYPE_BASE);
    } else if (action == TRACK) {
        browser.tracking = checked != 0;
        browser.last.count = 0; /* establish a fresh baseline at opt-in */
        browser.change[0] = 0;
    } else if (action == BACK) {
        browser.screen = LIST;
        browser.tracking = 0;
        browser.last.count = 0;
    } else if (action >= PICK_BASE && action < PICK_BASE + (unsigned)browser.items) {
        browser.screen = DETAIL;
        browser.from_list = 1;
        browser.selected = browser.list[action - PICK_BASE];
    } else if (action == PREV && browser.depth) {
        browser.cursor = browser.history[--browser.depth];
        --browser.page;
    } else if (action == FIRST) {
        browser.cursor = browser.page = browser.depth = 0;
    } else if (action == NEXT && browser.more) {
        if (browser.depth == HISTORY) {
            memmove(browser.history, browser.history + 1, (HISTORY - 1) * sizeof(uint32_t));
            --browser.depth;
        }
        browser.history[browser.depth++] = browser.cursor;
        browser.cursor = browser.next;
        ++browser.page;
    }
    if (action && action != TRACK && action != COPY) action_base += 256u;
}

static void failure(const V3MF_Panel *p, int rc) {
    const char *why = "读取失败";
    if (rc == V3MF_OBJECT_ESTALE || rc == V3MF_ENOTFOUND) why = "对象已失效或归属已改变";
    if (rc == V3MF_DATA_ESTATE) why = "等待单机存档加载完成";
    if (rc == V3MF_DATA_EMP) why = "联机或状态未知，已停止读取";
    if (rc == V3MF_DATA_EFAULT) why = "数据服务已停用，请检查日志";
    if (rc == V3MF_EPERM) why = "请检查 data 权限和数据服务配置";
    message(p, why, rc);
    if (rc == V3MF_OBJECT_ESTALE || rc == V3MF_ENOTFOUND) browser.screen = INVALID;
}

static int current(const V3PerfSessionV1 *s) {
    return seen_reset == epoch() && generation == s->session_gen() && s->is_singleplayer();
}

/* Run at most one bounded operation per frame. A timer always checks the
 * player and selection, but only a watched detail re-reads localized fields. */
static void display(const V3MF_Panel *p, const V3PerfSessionV1 *s, unsigned action, unsigned checked, int timer) {
    if (timer && browser.screen == INVALID) return;
    const V3MF_Objects *o = v3mf_objects_get(host);
    if (!o) {
        message(p, "需要启用 [data] 并授权 data", 0);
        return;
    }
    V3MF_ObjectRef player;
    int rc = o->player(&player);
    if (rc) { failure(p, rc); return; }
    if (!current(s)) { message(p, "战局已切换，已清空选择", 0); return; }
    if (browser.player_known && browser.player != player.scope.id) {
        clear_browser();
        action = 0;
        timer = 0;
    }
    if (timer && browser.player_known && !browser.tracking) {
        if (browser.screen == DETAIL) {
            V3MF_ObjectRef ref, owner;
            rc = resolve_selection(o, &player, &ref, &owner);
            if (rc) failure(p, rc);
        }
        return;
    }

    navigate(action, checked);
    browser.player = (uint32_t)player.scope.id;
    browser.player_known = 1;
    Page page = {0};
    Snapshot snap = {0};
    if (browser.screen == TYPES) {
        row(&page, HOME, "‹  返回玩家概览", NULL);
        for (int i = 0; i < KIND_COUNT; ++i) row(&page, TYPE_BASE + i, kinds[i].label, NULL);
    } else if (browser.screen == LIST) {
        rc = draw_list(o, &player, &page);
    } else {
        rc = read_detail(o, &player, &snap);
    }
    if (!current(s)) { message(p, "战局已切换，已清空选择", 0); return; }
    if (rc) { failure(p, rc); return; }
    if (snap.count) {
        compare_detail(&snap);
        browser.last = snap;
        int copied = 0;
        if (action == COPY) {
            char text[4096];
            copied = format_copy(&snap, text, sizeof(text)) && copy_unicode(text) ? 1 : -1;
        }
        draw_detail(&page, &snap, copied);
    }
    publish(p, &page);
}

static void frame(void *user) {
    (void)user;
    const V3MF_Panel *p = v3mf_panel_get(host);
    Request r;
    AcquireSRWLockExclusive(&request_lock);
    r = request;
    request.pending = 0;
    ReleaseSRWLockExclusive(&request_lock);
    if (!p) {
        if (visible) clear_browser();
        visible = 0;
        return;
    }
    if (r.pending && p->show(window, 1)) return;

    int redraw = 0, timer = 0;
    unsigned action = 0, checked = 0;
    V3MF_PanelEvent ev = {.struct_size = sizeof(ev)};
    for (;;) {
        int rc = p->poll(window, &ev);
        if (rc == V3MF_ENOTFOUND) break;
        if (rc) {
            if (visible) clear_browser();
            visible = 0;
            return;
        }
        if (ev.kind == V3MF_PANEL_UNAVAILABLE) {
            host->log(V3MF_LOG_WARN, TAG, "Overlay unavailable");
            clear_browser();
            redraw = 1;
            visible = 0;
            break;
        }
        if (ev.kind == V3MF_PANEL_HIDDEN || ev.kind == V3MF_PANEL_SHOWN) {
            visible = ev.kind == V3MF_PANEL_SHOWN;
            redraw = 1;
            clear_browser();
        } else if (ev.kind == V3MF_PANEL_REFRESH) {
            timer = 1;
        } else if (visible && !r.pending && (ev.id & ~255u) == action_base &&
                   (ev.kind == V3MF_PANEL_CLICKED || ev.kind == V3MF_PANEL_CHANGED)) {
            action = ev.id & 255u;
            checked = ev.checked;
            redraw = 1;
            break; /* retain later FIFO events for the next frame */
        }
    }
    if (!visible) {
        if (redraw) p->set_rows(window, NULL, 0, sizeof(V3MF_PanelRow));
        return;
    }
    const V3PerfSessionV1 *s = v3perf_session_get(host);
    LONG serial = epoch();
    uint64_t gen = s ? s->session_gen() : 0;
    if (serial != seen_reset || gen != generation) {
        seen_reset = serial;
        generation = gen;
        clear_browser();
        action = 0;
        redraw = 1;
    }
    if (action == ERRORS) {
        const DiagnosticLink *link = tool_link(host,0);
        if (link && !link->open(0,0)) return;
        action = 0;
    }
    if (!s || !s->is_singleplayer()) {
        if (browser.player_known || redraw || r.pending || timer)
            message(p, s ? "联机或状态未知，已停止读取" : "等待战局服务", 0);
        return;
    }
    if (r.pending && r.reset == serial && (r.kind < 0 || r.generation == gen)) {
        clear_browser();
        if (r.kind >= 0) {
            browser.kind = r.kind;
            browser.screen = DETAIL;
            browser.selected = (V3MF_ScriptScope){.type = kinds[r.kind].type, .id = r.id};
        }
        redraw = 1;
    }
    if ((redraw || timer) && current(s)) display(p, s, action, checked, !redraw);
}

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    const V3MF_Panel *p = v3mf_panel_get(api);
    if (!p || !V3MF_HAS(api, on_frame) || !V3MF_HAS(api, on_event) ||
        !V3MF_HAS(api, register_command) || !V3MF_HAS(api, print) || !V3MF_HAS(api, log))
        return V3MF_ENOTFOUND;
    host = api;
    int rc = p->create("V3MF  /  对象检查器", &window);
    if (!rc) rc = p->set_refresh_interval(window, 1000);
    if (!rc) rc = p->show(window, 1);
    if (!rc) rc = api->on_event(V3MF_EVENT_SESSION_RESET, invalidate, NULL);
    if (!rc) rc = api->on_event(V3MF_EVENT_LOAD_TRANSITION_BEGIN, invalidate, NULL);
    if (!rc) rc = api->on_event(V3MF_EVENT_LOAD_TRANSITION, invalidate, NULL);
    if (!rc) rc = api->on_event(V3MF_EVENT_SERVICE_REMOVED, invalidate, NULL);
    if (!rc) rc = api->register_command("v3inspect", "Open inspector [type id]", inspect_command, NULL);
    if (!rc) rc = api->on_frame(frame, NULL);
    if (!rc && V3MF_HAS(api,register_service) && api->register_service(INSPECTOR_LINK,&inspector_link))
        api->log(V3MF_LOG_WARN,TAG,"Error panel link unavailable");
    if (rc && window) {
        p->destroy(window);
        window = 0;
    }
    return rc;
}
