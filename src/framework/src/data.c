/* SPDX-License-Identifier: MIT
 * Steam Win64 1.15.3. The game owns every parsed object. Keep model values
 * alive through row evaluation, then tear them down inside Interface access.
 */
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "data.h"

#define DB_SITE(name, rva, ...) DB_##name = rva,
enum {
#include "data_sites.inc"
    DB_FACTORY = 0x5c727f8, DB_ROLE = 0x5c9d578, DB_MP_ALT = 0x5c9d6d0,
    DB_APP = 0x5c70d70, DB_READY = 0x5c9d6db,
    DB_SIZE = 0x612f000, DB_SLOTS = 64, DB_MAX_ROWS = 65536
};
#undef DB_SITE
#define DB_SITE(name, rva, ...) {rva, {__VA_ARGS__}},
static const struct { uint32_t offset; uint8_t bytes[24]; } db_sites[] = {
#include "data_sites.inc"
};
#undef DB_SITE

typedef struct { void *items; int capacity, count; void ***allocator; } DbArray;
typedef struct { const char *s; int length; int terminated; } DbView;
typedef struct { void *object; int type; uint8_t readonly, pad[3]; } DbContext;
typedef struct { uintptr_t tag; uint8_t payload[32]; } DbValue;
typedef struct { uint8_t bytes[0x138]; } DbStatement;
typedef struct { union { char small[16]; const char *heap; }; size_t length, capacity; } DbString;
typedef struct { DbString prefix; DbStatement stmt; DbString format; } DbSegment;
typedef struct { DbString text; uint8_t error; uint8_t pad[31]; } DbResult;
typedef struct {
    void *object;
    uint8_t rest[32];
    void (*convert)(void *, DbContext *);
    int8_t kind;
    uint8_t reserved[7];
    int type;
    uint8_t pad[4];
} DbRow;
typedef struct { void **vtable; } DbModel;
typedef struct { DbModel *model; void *storage; uint32_t count; } DbList;
_Static_assert(sizeof(DbArray) == 24 && sizeof(DbValue) == 40 && sizeof(DbContext) == 16, "PdxData arrays");
_Static_assert(sizeof(DbSegment) == 0x178 && offsetof(DbSegment, format) == 0x158, "localized statement");
_Static_assert(sizeof(DbRow) == 64 && offsetof(DbRow, type) == 0x38, "datamodel context");

static struct {
    const V3MF_API *api;
    DataAccess permitted;
    DWORD thread;
    uint8_t *image;
    int busy, failed;
    void *(*enter)(void *, int, int, const char *);
    void (*leave)(void *);
    void *(*init_array)(DbArray *);
    void (*free_string)(DbString *);
    uint8_t (*parse)(const DbView *, DbArray *, void *, int, void *);
    void *(*fetch)(DbResult *, const DbArray *, DbArray *, DbArray *);
    void *(*init)(DbStatement *);
    void (*destroy)(DbStatement *);
    uint8_t (*compile)(void *, const DbView *, DbStatement *, uint8_t, void *);
    uint8_t (*eval)(DbStatement *, DbArray *, DbArray *, DbValue *);
    uintptr_t (*empty)(void);
    void (*reset)(DbValue *);
    void (*deallocate)(void *);
    const int *(*default_id)(void);
    uint8_t (*resolve)(DbStatement *, DbArray *, DbArray *, void *, int *);
    uint8_t (*invoke)(void *, void *, DbValue *, DbArray *);
} db;

static SRWLOCK db_precheck_lock = SRWLOCK_INIT;
static struct {
    int checked;
    int valid;
    uintptr_t image_base;
    size_t image_size;
} db_precheck;

static int db_layout_match(const V3MF_API *api, int allow_patched_access_hooks) {
    if (!api || api->image_size() != DB_SIZE || strcmp(api->game_version(), "release/1.15.3") ||
        strcmp(api->game_build_id(), "6b0d428d-612f000")) return 0;
    const uint8_t *base = (const uint8_t *)api->image_base();
    if (!base) return 0;
    for (size_t i = 0; i < sizeof(db_sites)/sizeof(db_sites[0]); ++i) {
        if (allow_patched_access_hooks &&
            (db_sites[i].offset == DB_ENTER || db_sites[i].offset == DB_LEAVE)) continue;
        if (memcmp(base + db_sites[i].offset, db_sites[i].bytes, 24)) return 0;
    }
    return 1;
}

static int db_layout(const V3MF_API *api) {
    return db_layout_match(api, 0);
}

void v3mf_data_precheck(const V3MF_API *api) {
    int valid = 0;
    uintptr_t base = 0;
    size_t sz = 0;
    int checked = 0;
    if (api && api->load_mode && api->image_base && api->image_size &&
        api->game_version && api->game_build_id &&
        api->load_mode() != V3MF_MODE_OFFLINE_TESTKIT) {
        checked = 1;
        base = api->image_base();
        sz = api->image_size();
        valid = db_layout(api);
    }
    AcquireSRWLockExclusive(&db_precheck_lock);
    db_precheck.checked = checked;
    db_precheck.valid = valid;
    db_precheck.image_base = base;
    db_precheck.image_size = sz;
    ReleaseSRWLockExclusive(&db_precheck_lock);
}

static int db_game(uint32_t *player) {
    if (*(volatile uint8_t *)(db.image + DB_ROLE) ||
        *(volatile uint32_t *)(db.image + DB_MP_ALT)) return V3MF_DATA_EMP;
    if (!*(volatile uint8_t *)(db.image + DB_READY) || !*(void *volatile *)(db.image + DB_FACTORY))
        return V3MF_DATA_ESTATE;
    uint8_t *app = *(uint8_t *volatile *)(db.image + DB_APP);
    if (!app || *(volatile uint64_t *)(app + 0x588) != 0x600000004ull) return V3MF_DATA_ESTATE;
    uint8_t *logic = *(uint8_t *volatile *)(app + 0x608);
    if (!logic) return V3MF_DATA_ESTATE;
    *player = *(volatile uint32_t *)(logic + 0xf8);
    return *player == UINT32_MAX ? V3MF_DATA_ESTATE : V3MF_OK;
}

static int db_word(const char *s, size_t n, const char *word) {
    return strlen(word) == n && !memcmp(s, word, n);
}

/* A single getter chain only. No nested expressions, arguments, commands,
 * free-form localization markup or implicit conversion of a scalar to a list. */
static int db_chain(const char *expr, uint32_t list, const char *root, char *out) {
    if (!expr) return 0;
    size_t len = strnlen(expr, V3MF_DATA_MAX_EXPR + 3);
    if (len >= 2 && *expr == '[' && expr[len-1] == ']') { ++expr; len -= 2; }
    if (!len || len > V3MF_DATA_MAX_EXPR) return 0;
    size_t i = 0;
    unsigned parts = 0;
    while (i < len) {
        const char *name = expr + i;
        size_t begin = i;
        while (i < len) {
            char c = expr[i];
            if (!(('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_')) break;
            ++i;
        }
        size_t n = i - begin;
        if (!n || n > 80 || ++parts > 10) return 0;
        if (parts == 1) {
            if (root) { if (!db_word(name, n, root)) return 0; }
            else if (list == V3MF_DATA_STATES) { if (!db_word(name, n, "State")) return 0; }
            else if (list == V3MF_DATA_MARKET_GOODS) { if (!db_word(name, n, "Goods")) return 0; }
            else if (list || !(db_word(name, n, "GetPlayer") || db_word(name, n, "GetMetaPlayer") ||
                               db_word(name, n, "TimeKeeper"))) return 0;
        } else if (n < 3 || (strncmp(name, "Get", 3) && strncmp(name, "Is", 2) &&
                             strncmp(name, "Has", 3) && strncmp(name, "Calc", 4))) return 0;
        if (i == len) break;
        if (expr[i] == '|' && i + 2 == len && expr[i+1] >= '0' && expr[i+1] <= '6') break;
        if (expr[i++] != '.' || i == len) return 0;
    }
    if (parts < 2) return 0;
    out[0] = '[';
    memcpy(out + 1, expr, len);
    out[len+1] = ']';
    out[len+2] = 0;
    return 1;
}

static int db_expression(const char *expr, uint32_t list, char *out) {
    return db_chain(expr, list, NULL, out);
}

static int db_context(DbStatement *s, DbContext *row, DbArray *ctx) {
    /* The requirement table uses 8-byte entries. No wildcard contexts. */
    const DbArray *req = (const DbArray *)(s->bytes + 0xb8);
    if (req->count == 0) return row ? V3MF_DATA_ECONTEXT : V3MF_OK;
    if (req->count != 1 || !row || !row->object || !req->items ||
        *(const int *)req->items != row->type) return V3MF_DATA_ECONTEXT;
    *ctx = (DbArray){row, 1, 1, NULL};
    return V3MF_OK;
}

static void db_drop_segments(DbArray *array) {
    DbSegment *items = array->items;
    if (!items) return;
    for (int i = 0; i < array->count; ++i) {
        db.free_string(&items[i].format);
        db.destroy(&items[i].stmt);
        db.free_string(&items[i].prefix);
    }
    array->count = 0;
    typedef void (*FreeArray)(void *, void *);
    ((FreeArray)(*array->allocator)[2])(array->allocator, items);
}

static int db_copy(const DbResult *r, char *out, size_t cap) {
    if (r->error || r->text.length > r->text.capacity) return V3MF_DATA_EPARSE;
    if (r->text.length >= cap) return V3MF_DATA_ESIZE;
    const char *s = r->text.capacity > 15 ? r->text.heap : r->text.small;
    if (r->text.length) memcpy(out, s, r->text.length);
    out[r->text.length] = 0;
    return V3MF_OK;
}

static int db_read_field(const char *text, DbContext *row, DbArray *scratch, char *out, size_t cap) {
    DbView input = {text, (int)strlen(text), 1};
    DbArray parts = {0}, ctx = {0};
    db.init_array(&parts);
    int rc = V3MF_DATA_EPARSE;
    if (db.parse(&input, &parts, NULL, 0, NULL) && parts.count == 1) {
        DbSegment *segment = parts.items;
        rc = db_context(&segment->stmt, row, &ctx);
        if (!rc) {
            _Alignas(16) DbResult r = {0};
            db.fetch(&r, &parts, &ctx, scratch);
            rc = db_copy(&r, out, cap);
            db.free_string(&r.text);
        }
    }
    db_drop_segments(&parts);
    return rc;
}

/* Script types and PdxData type IDs are separate namespaces. Obtain the
 * latter from a host-selected, single-context getter, never from user text.
 * The requested getter must independently pass db_context with that ID. */
int v3mf_data_read_object(void *object, const char *root, const char *anchor,
                          const char *expression, char *out, size_t capacity) {
    char text[V3MF_DATA_MAX_EXPR + 3];
    if (!object || !root || !anchor || !out || !capacity || !db_chain(expression, 0, root, text))
        return V3MF_EARG;
    DbArray parts = {0};
    DbView input = {anchor, (int)strlen(anchor), 1};
    DbContext context = {.object=object, .readonly=1};
    int valid = 0;
    db.init_array(&parts);
    if (db.parse(&input, &parts, NULL, 0, NULL) && parts.count == 1 && parts.items) {
        const DbSegment *part = parts.items;
        const DbArray *req = (const DbArray *)(part->stmt.bytes + 0xb8);
        if (req->count == 1 && req->items) {
            context.type = *(const int *)req->items;
            valid = 1;
        }
    }
    db_drop_segments(&parts);
    if (!valid) return V3MF_DATA_ECONTEXT;
    _Alignas(16) uint8_t slots[DB_SLOTS * 40] = {0};
    DbArray scratch = {slots, DB_SLOTS, DB_SLOTS, NULL};
    return db_read_field(text, &context, &scratch, out, capacity);
}

static const char *db_model(uint32_t list) {
    switch (list) {
    case V3MF_DATA_STATES: return "AccessMetaPlayer.AccessPlayedOrObservedCountry.AccessStates";
    case V3MF_DATA_MARKET_GOODS:
        return "AccessMetaPlayer.AccessPlayedOrObservedCountry.AccessFirstMarket.GetGoodsSortedByBalance";
    default: return NULL;
    }
}

static int db_code(const void *address) {
    uintptr_t offset = (uintptr_t)address - (uintptr_t)db.image;
    return offset >= 0x1000 && offset < 0x456e230;
}

static void db_release(DbValue *value) {
    db.reset(value);
    if ((value->tag & 1) && *(void **)value->payload) db.deallocate(*(void **)value->payload);
}

static int db_statement(const char *s, DbContext *row, DbValue *value, DbArray *scratch, int navigate) {
    _Alignas(16) DbStatement stmt = {0};
    DbView input = {s, (int)strlen(s), 1};
    DbArray ctx = {0};
    int rc = V3MF_DATA_EPARSE;
    db.init(&stmt);
    if (db.compile(*(void **)(db.image + DB_FACTORY), &input, &stmt, 1, NULL)) {
        rc = db_context(&stmt, row, &ctx);
        if (!rc && navigate) {
            int type = *db.default_id();
            struct { void *object; uint64_t flags; } target = {0};
            if (!db.resolve(&stmt, &ctx, scratch, &target, &type) ||
                !db.invoke(stmt.bytes + 0x18, &target, value, scratch)) rc = V3MF_DATA_ECONTEXT;
        } else if (!rc && !db.eval(&stmt, &ctx, scratch, value)) rc = V3MF_DATA_ECONTEXT;
    }
    db.destroy(&stmt);
    return rc;
}

static int db_list(DbValue *value, DbList *list) {
    /* Only the two fixed expressions above can reach this path. */
    uint8_t *obj = (value->tag & 1) ? *(uint8_t **)value->payload : value->payload;
    if (!obj || (value->tag & ~(uintptr_t)1) == db.empty()) return V3MF_DATA_ECONTEXT;
    DbModel *model = *(DbModel **)obj;
    if (!model || !model->vtable || !db_code(model->vtable[0]) || !db_code(model->vtable[3]))
        return V3MF_DATA_ECONTEXT;
    typedef int (*Size)(void *, void *);
    list->model = model;
    list->storage = obj + 8;
    int n = ((Size)model->vtable[0])(model, list->storage);
    if (n < 0 || n > DB_MAX_ROWS) return V3MF_DATA_ECONTEXT;
    list->count = (uint32_t)n;
    return V3MF_OK;
}

static int db_item(const DbList *list, uint32_t i, DbRow *row, DbContext *ctx) {
    if (i >= list->count) return V3MF_ENOTFOUND;
    typedef void *(*At)(void *, void *, void *, int);
    ((At)list->model->vtable[3])(list->model, row, list->storage, (int)i);
    if (row->kind < 0 || row->kind > 3) return V3MF_DATA_ECONTEXT;
    ctx->type = row->type;
    ctx->readonly = !(row->kind & 1);
    if (row->kind < 2) ctx->object = row->object;
    else if (db_code((void *)row->convert)) row->convert(row, ctx);
    return ctx->object ? V3MF_OK : V3MF_DATA_ECONTEXT;
}

typedef struct {
    uint32_t list, row, panel;
    const char *expr;
    char *out;
    size_t cap;
    uint32_t *count;
    DataVisit visit;
    void *request;
} DbRequest;

static int db_run(const DbRequest *q, const char *text) {
    /* Resolve writes 40-byte borrowed descriptors, not owned CPdxAny objects. */
    _Alignas(16) uint8_t slots[DB_SLOTS * 40] = {0};
    DbArray scratch = {slots, DB_SLOTS, DB_SLOTS, NULL};
    _Alignas(16) DbValue model = {0};
    _Alignas(16) DbRow row = {0};
    DbContext context = {0};
    int rc = 0;
    if (q->list) {
        DbList list = {0};
        model.tag = db.empty();
        rc = db_statement(db_model(q->list), NULL, &model, &scratch, 0);
        if (!rc) rc = db_list(&model, &list);
        if (!rc && q->count) *q->count = list.count;
        if (!rc && !q->count) rc = db_item(&list, q->row, &row, &context);
        memset(slots, 0, sizeof(slots));
    }
    DbContext *ctx = q->list ? &context : NULL;
    if (!rc && q->panel) {
        _Alignas(16) DbValue arg = {0};
        arg.tag = db.empty();
        const char *command = q->panel == V3MF_DATA_OPEN_MARKET ?
            "InformationPanelBar.OpenMarketPanel(AccessPlayer.AccessFirstMarket.Self)" :
            "InformationPanelBar.OpenStatePanel(State.AccessSelf)";
        rc = db_statement(command, ctx, &arg, &scratch, 1);
        db_release(&arg);
    } else if (!rc && q->out) {
        rc = db_read_field(text, ctx, &scratch, q->out, q->cap);
    }
    if (q->list) db_release(&model);
    return rc;
}

static int db_call_impl(const DbRequest *q, const char *localization) {
    if (q->out && q->cap) q->out[0] = 0;
    if (q->count) *q->count = 0;
    if (GetCurrentThreadId() != db.thread) return V3MF_EPERM;
    if (db.failed) return V3MF_DATA_EFAULT;
    if (db.busy) return V3MF_EBUSY;
    int rc = localization ? V3MF_OK : db.permitted(q->panel != 0);
    if (rc) return rc;
    char text[V3MF_DATA_MAX_EXPR + 3];
    if (localization) snprintf(text, sizeof(text), "[Localize('%s')]", localization);
    else if (!q->visit && !q->count && !q->panel &&
             (!q->out || !q->cap || !db_expression(q->expr, q->list, text))) return V3MF_EARG;
    db.busy = 1;
    _Alignas(16) uint8_t scope[128] = {0};
    volatile int entered = 0;
    DWORD fault = 0;
    uint32_t player = UINT32_MAX;
    __try {
        if (localization) {
            if (!*(void *volatile *)(db.image + DB_FACTORY)) rc = V3MF_DATA_ESTATE;
        } else rc = db_game(&player);
        if (!rc) {
            db.enter(scope, 1, 0, "V3MF");
            entered = 1;
            rc = q->visit ? q->visit(q->request, player) : db_run(q, text);
        }
    } __except (fault = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        rc = V3MF_DATA_EFAULT;
    }
    if (entered) {
        __try { db.leave(scope); }
        __except (fault = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) { rc = V3MF_DATA_EFAULT; }
    }
    if (fault) {
        db.failed = 1;
        if (q->out && q->cap) q->out[0] = 0;
        if (q->count) *q->count = 0;
        db.api->log(V3MF_LOG_ERROR, "data", "data service disabled after exception 0x%08lx", fault);
    }
    db.busy = 0;
    return rc;
}

static int db_call(const DbRequest *q) { return db_call_impl(q, NULL); }

int v3mf_data_visit(DataVisit visit, void *request) {
    if (!visit || !db.api || !db.permitted) return V3MF_EPERM;
    return db_call(&(DbRequest){.visit=visit,.request=request});
}

int v3mf_localize_key(const char *key, char *out, size_t cap) {
    if (!db.api || !out || !cap || !key || !key[0] || strnlen(key, 96) == 96 ||
        strspn(key, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != strlen(key))
        return V3MF_EARG;
    return db_call_impl(&(DbRequest){.out=out,.cap=cap}, key);
}

static int db_read(const char *expr, char *out, size_t cap) {
    return db_call(&(DbRequest){.expr=expr, .out=out, .cap=cap});
}
static int db_count(uint32_t list, uint32_t *n) {
    if (n) *n = 0;
    if (!n || !db_model(list)) return V3MF_EARG;
    return db_call(&(DbRequest){.list=list, .count=n});
}
static int db_field(uint32_t list, uint32_t i, const char *expr, char *out, size_t cap) {
    if (!db_model(list)) {
        if (out && cap) *out = 0;
        return V3MF_EARG;
    }
    return db_call(&(DbRequest){.list=list, .row=i, .expr=expr, .out=out, .cap=cap});
}
static int db_open(uint32_t panel, uint32_t i) {
    if (panel == V3MF_DATA_OPEN_STATE) return db_call(&(DbRequest){.list=V3MF_DATA_STATES, .row=i, .panel=panel});
    if (panel == V3MF_DATA_OPEN_MARKET && !i) return db_call(&(DbRequest){.panel=panel});
    return V3MF_EARG;
}

const V3MF_Data *v3mf_data_service(void) {
    static const V3MF_Data service = {sizeof(V3MF_Data), V3MF_DATA_VERSION, db_read, db_count, db_field, db_open};
    return db.api && db.permitted && !db.failed ? &service : NULL;
}

void v3mf_data_start(const V3MF_API *api, DataAccess permitted) {
    if (!api) return;
    int layout_ok = 0;
    if (api->load_mode() != V3MF_MODE_OFFLINE_TESTKIT) {
        int prechecked = 0;
        int precheck_valid = 0;
        AcquireSRWLockShared(&db_precheck_lock);
        if (db_precheck.checked &&
            db_precheck.image_base == api->image_base() &&
            db_precheck.image_size == api->image_size()) {
            prechecked = 1;
            precheck_valid = db_precheck.valid;
        }
        ReleaseSRWLockShared(&db_precheck_lock);
        layout_ok = prechecked ? (precheck_valid && db_layout_match(api, 1)) : db_layout(api);
    }
    if (!layout_ok) {
        api->log(V3MF_LOG_WARN, "data", "unsupported game image, data service unavailable");
        return;
    }
    db.thread = api->main_thread_id();
    db.image = (uint8_t *)api->image_base();
    db.permitted = permitted;
    db.enter = (void *)(db.image + DB_ENTER);
    db.leave = (void *)(db.image + DB_LEAVE);
    db.init_array = (void *)(db.image + DB_ARRAY_INIT);
    db.free_string = (void *)(db.image + DB_STR_RELEASE);
    db.parse = (void *)(db.image + DB_BUILD);
    db.fetch = (void *)(db.image + DB_FETCH);
    db.init = (void *)(db.image + DB_STMT_INIT);
    db.destroy = (void *)(db.image + DB_STMT_RELEASE);
    db.compile = (void *)(db.image + DB_COMPILE);
    db.eval = (void *)(db.image + DB_EVAL);
    db.empty = (void *)(db.image + DB_EMPTY);
    db.reset = (void *)(db.image + DB_RESET);
    db.deallocate = (void *)(db.image + DB_FREE);
    db.default_id = (void *)(db.image + DB_TYPE_ID);
    db.resolve = (void *)(db.image + DB_RESOLVE);
    db.invoke = (void *)(db.image + DB_CALL_UI);
    db.api = api;
}
