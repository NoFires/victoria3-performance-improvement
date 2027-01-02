/* SPDX-License-Identifier: MIT
 * Offline mapping, parser boundaries and the engine-call contract.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/data.c"
#include "v3mf_testkit.h"

static V3MF_API api;
static uint8_t *image, app[0x620], logic[0x100];
static const V3MF_Data *svc;
static int grant, allow_nav, entered, left, exception, faults;
static uintptr_t base(void) { return (uintptr_t)image; }
static size_t size(void) { return DB_SIZE; }
static uint32_t thread(void) { return GetCurrentThreadId(); }
static int mode(void) { return V3MF_MODE_STANDALONE_PROXY; }
static const char *version(void) { return "release/1.15.3"; }
static const char *build(void) { return "6b0d428d-612f000"; }
static void logger(int level, const char *tag, const char *fmt, ...) {
    (void)fmt;
    assert(!strcmp(tag,"data"));
    if (level == V3MF_LOG_ERROR) ++faults;
}
static int permit(int nav) { return grant && (!nav || allow_nav) ? 0 : V3MF_EPERM; }
static void *enter(void *scope, int kind, int sub, const char *tag) {
    assert(kind == 1 && !sub && !strcmp(tag, "V3MF"));
    ++entered;
    char text[10];
    assert(svc->read("GetPlayer.GetGDP", text, sizeof(text)) == V3MF_EBUSY);
    return scope;
}
static void leave(void *scope) { (void)scope; ++left; }
static void *init_array(DbArray *a) { return a; }
static uint8_t parse(const DbView *view, DbArray *parts, void *x, int y, void *z) {
    assert(!x && !y && !z && !parts->count && !strcmp(view->s, "[GetPlayer.GetGDP]"));
    if (exception) RaiseException(0xe0424142, 0, 0, NULL);
    return 0;
}

static void test_expression(void) {
    char out[V3MF_DATA_MAX_EXPR + 3];
    assert(db_expression("GetPlayer.GetGDP", 0, out) && !strcmp(out, "[GetPlayer.GetGDP]"));
    assert(db_expression("[TimeKeeper.GetCurrentDate.GetString]", 0, out));
    assert(db_expression("GetMetaPlayer.GetPlayedOrObservedCountry.GetGDP|0", 0, out));
    assert(db_expression("State.GetNameNoFormatting", V3MF_DATA_STATES, out));
    assert(db_chain("State.GetNameNoFormatting", 0, "State", out));
    assert(!db_chain("Country.GetNameNoFormatting", 0, "State", out));
    assert(!db_chain("State.SetPopulation", 0, "State", out));
    assert(db_expression("Goods.GetMarketPrice|2", V3MF_DATA_MARKET_GOODS, out));
    assert(!db_expression("State.GetID", V3MF_DATA_MARKET_GOODS, out));
    const char *bad[] = {NULL, "", "GetPlayer", "GetPlayer.GetGDP|7", "GetPlayer.GetGDP|",
        "GetPlayer..GetGDP", "GetPlayer.GetGDP.", "GetPlayer.SetGDP", "GetPlayer.GetGDP(1)",
        "GetPlayer.AccessStates", "[GetPlayer.GetGDP][GetPlayer.GetGDP]", "State.GetName",
        "InformationPanelBar.OpenMarketPanel", "GetPlayer.GetName|1X", "GetPlayer.GetName\n",
        "GetPlayer.GetA.GetB.GetC.GetD.GetE.GetF.GetG.GetH.GetI.GetJ"};
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i)
        assert(!db_expression(bad[i], 0, out));
    char big[512];
    memset(big,'a',sizeof(big));
    memcpy(big, "GetPlayer.Get", 13);
    assert(!db_expression(big, 0, out));
}

static void test_value(void) {
    DbResult r = {.text={.small="GDP", .length=3, .capacity=15}};
    char out[32] = {0};
    assert(db_copy(&r, out, 3) == V3MF_DATA_ESIZE && !*out);
    assert(db_copy(&r, out, 4) == 0 && !strcmp(out, "GDP"));
    r.text = (DbString){.heap="0123456789abcdef", .length=16, .capacity=31};
    assert(db_copy(&r, out, 17) == 0 && !strcmp(out, "0123456789abcdef"));
    r.error = 1;
    assert(db_copy(&r, out, sizeof(out)) == V3MF_DATA_EPARSE);
    DbStatement stmt = {0};
    DbContext row = {&r, 12, 1, {0}};
    DbArray ctx = {0};
    assert(!db_context(&stmt, NULL, &ctx) && !ctx.count);
    assert(db_context(&stmt, &row, &ctx) == V3MF_DATA_ECONTEXT);
    int type[2] = {11};
    DbArray *req = (DbArray *)(stmt.bytes + 0xb8);
    *req = (DbArray){type, 1, 1, NULL};
    assert(db_context(&stmt, NULL, &ctx) == V3MF_DATA_ECONTEXT);
    assert(db_context(&stmt, &row, &ctx) == V3MF_DATA_ECONTEXT);
    type[0] = 12;
    assert(!db_context(&stmt, &row, &ctx) && ctx.items == &row && ctx.count == 1);
    ++req->count;
    assert(db_context(&stmt, &row, &ctx) == V3MF_DATA_ECONTEXT);
    DbList empty = {0};
    assert(db_item(&empty, 0, NULL, NULL) == V3MF_ENOTFOUND);
}

static DWORD WINAPI worker(void *u) {
    (void)u;
    char buf[8] = "stale";
    assert(svc->read("GetPlayer.GetGDP", buf, sizeof(buf)) == V3MF_EPERM && !*buf);
    return 0;
}
static void test_guard(void) {
    char out[64] = "old";
    uint32_t n = 999;
    assert(svc->read("GetPlayer.GetGDP", out, sizeof(out)) == V3MF_EPERM && !out[0]);
    assert(svc->list_size(V3MF_DATA_STATES, &n) == V3MF_EPERM && !n);
    grant = 1;
    assert(svc->open_panel(V3MF_DATA_OPEN_MARKET, 0) == V3MF_EPERM);
    allow_nav = 1;
    assert(svc->open_panel(V3MF_DATA_OPEN_MARKET, 1) == V3MF_EARG);
    assert(svc->open_panel(999, 0) == V3MF_EARG);
    assert(svc->list_size(99, &n) == V3MF_EARG);
    assert(svc->list_size(V3MF_DATA_STATES, NULL) == V3MF_EARG);
    assert(svc->read_item(V3MF_DATA_STATES, 0, "Goods.GetKey", out, 64) == V3MF_EARG);
    assert(svc->read("GetPlayer.GetGDP", out, 0) == V3MF_EARG);
    assert(svc->read("GetPlayer.GetGDP", out, sizeof(out)) == V3MF_DATA_ESTATE);
    image[DB_READY] = 1;
    *(void **)(image+DB_FACTORY) = &api;
    *(void **)(image+DB_APP) = app;
    *(void **)(app+0x608) = logic;
    assert(svc->list_size(V3MF_DATA_MARKET_GOODS, &n) == V3MF_DATA_ESTATE);
    *(uint64_t *)(app+0x588) = 0x600000004ull;
    *(uint32_t *)(logic+0xf8) = UINT32_MAX;
    assert(svc->open_panel(V3MF_DATA_OPEN_STATE, 0) == V3MF_DATA_ESTATE);
    *(uint32_t *)(logic+0xf8) = 1;
    image[DB_ROLE] = 1;
    assert(svc->read("GetPlayer.GetGDP", out, sizeof(out)) == V3MF_DATA_EMP);
    assert(svc->open_panel(V3MF_DATA_OPEN_STATE, 0) == V3MF_DATA_EMP);
    image[DB_ROLE] = 0;
    /* Dual MP check on 0x5c9d6d0 (32-bit nonzero, including upper bytes). */
    *(uint32_t *)(image + DB_MP_ALT) = 1u;
    assert(svc->read("GetPlayer.GetGDP", out, sizeof(out)) == V3MF_DATA_EMP);
    assert(svc->open_panel(V3MF_DATA_OPEN_STATE, 0) == V3MF_DATA_EMP);
    *(uint32_t *)(image + DB_MP_ALT) = 0x01000000u;
    assert(svc->read("GetPlayer.GetGDP", out, sizeof(out)) == V3MF_DATA_EMP);
    *(uint32_t *)(image + DB_MP_ALT) = 0u;
    HANDLE t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    assert(t && WaitForSingleObject(t, 5000) == WAIT_OBJECT_0);
    CloseHandle(t);
    assert(!entered && !left && !faults);
    db.enter = enter; db.leave = leave; db.init_array = init_array; db.parse = parse;
    assert(svc->read("GetPlayer.GetGDP", out, sizeof(out)) == V3MF_DATA_EPARSE);
    assert(entered == 1 && left == 1 && !db.busy && !faults);
    exception = 1;
    assert(svc->read("GetPlayer.GetGDP", out, sizeof(out)) == V3MF_DATA_EFAULT);
    assert(!v3mf_data_service() && !out[0]);
    assert(svc->read("GetPlayer.GetGDP", out, sizeof(out)) == V3MF_DATA_EFAULT);
    assert(entered == 2 && left == 2 && !db.busy && faults == 1);
}

static void test_precheck(void) {
    /* 1. Failed precheck blocks v3mf_data_start even if called later. */
    memset(&db, 0, sizeof(db));
    image[DB_ENTER] ^= 1;
    v3mf_data_precheck(&api);
    image[DB_ENTER] ^= 1;
    v3mf_data_start(&api, permit);
    assert(!v3mf_data_service());

    /* 2. Passing precheck allows V3_PROFILE hooks on DB_ENTER (0x36af840) & DB_LEAVE (0x36af950). */
    v3mf_data_precheck(&api);
    uint8_t saved_enter[5], saved_leave[5];
    memcpy(saved_enter, image + DB_ENTER, sizeof(saved_enter));
    memcpy(saved_leave, image + DB_LEAVE, sizeof(saved_leave));
    image[DB_ENTER] = 0xE9u;
    image[DB_ENTER + 1] = 0x11u;
    image[DB_LEAVE] = 0xE9u;
    image[DB_LEAVE + 1] = 0x22u;
    assert(!db_layout(&api)); /* Live 24B check sees JMP patches */
    v3mf_data_start(&api, permit);
    assert(v3mf_data_service() != NULL);

    /* 3. Tampering with a non-access site still fails even after a passing precheck. */
    memset(&db, 0, sizeof(db));
    image[DB_BUILD] ^= 1;
    v3mf_data_start(&api, permit);
    assert(!v3mf_data_service());
    image[DB_BUILD] ^= 1;

    /* Restore bytes and clear precheck state for subsequent tests. */
    memcpy(image + DB_ENTER, saved_enter, sizeof(saved_enter));
    memcpy(image + DB_LEAVE, saved_leave, sizeof(saved_leave));
    v3mf_data_precheck(NULL);
    memset(&db, 0, sizeof(db));
}

int main(void) {
    const char *exe = getenv("V3MF_VIC3_EXE");
    if (exe && *exe) {
        const V3MF_API *offline = v3mf_testkit_open_exe(exe, 1);
        assert(offline && db_layout(offline));
        v3mf_testkit_close();
        puts("[data] verified game data sites against 1.15.3");
    }
    test_expression();
    test_value();
    image = calloc(1, DB_SIZE);
    assert(image);
    api.image_base = base; api.image_size = size; api.load_mode = mode;
    api.game_version = version; api.game_build_id = build;
    api.main_thread_id = thread; api.log = logger;
    for (size_t i = 0; i < sizeof(db_sites)/sizeof(db_sites[0]); ++i)
        memcpy(image + db_sites[i].offset, db_sites[i].bytes, 24);
    assert(db_layout(&api));
    image[DB_ENTER] ^= 1;
    v3mf_data_start(&api, permit);
    assert(!v3mf_data_service());
    image[DB_ENTER] ^= 1;
    v3mf_data_start(&api, NULL);
    assert(!v3mf_data_service());
    test_precheck();
    v3mf_data_start(&api, NULL);
    assert(!v3mf_data_service());
    char label[24];
    assert(v3mf_localize_key("x')][bad", label, sizeof(label)) == V3MF_EARG);
    assert(v3mf_localize_key("TEST_LABEL", label, sizeof(label)) == V3MF_DATA_ESTATE);
    v3mf_data_start(&api, permit);
    svc = v3mf_data_service();
    assert(svc && svc->version == V3MF_DATA_VERSION && svc->struct_size == sizeof(*svc));
    test_guard();
    free(image);
    puts("[data] PASS: expressions, context, copies, lifecycle, precheck, dual-MP, permissions, recursion and exception");
    return 0;
}
