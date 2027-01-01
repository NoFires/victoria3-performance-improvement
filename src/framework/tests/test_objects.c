/* SPDX-License-Identifier: MIT
 * No game code is executed. The actual image, if provided, verifies all
 * seven lookup paths. Simulated tables exercise the public service.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdlib.h>
#include "../src/objects.c"
#include "../src/data.c"
#include "v3mf_testkit.h"

static V3MF_API host;
static uint8_t *image, app[0x620], logic[0x100];
static uintptr_t copied_image(void) { return (uintptr_t)image; }
static uint64_t epoch = 17;
static int script_grant, data_grant, entered, invoked;
static const V3MF_Objects *service;
static const void *lookup_service(const char *name) {
    assert(!strcmp(name, V3MF_OBJECTS_SERVICE));
    return service;
}
static uint64_t window(int script) {
    return !script || script_grant ? epoch : 0;
}
static int permitted(int navigate) {
    assert(!navigate);
    return data_grant ? V3MF_OK : V3MF_EPERM;
}
static void *enter(void *scope, int kind, int sub, const char *tag) {
    assert(!entered && kind == 1 && !sub && !strcmp(tag, "V3MF"));
    entered = 1;
    return scope;
}
static void leave(void *scope) {
    assert(scope && entered);
    entered = 0;
}
static int run(const V3MF_ScriptScope *s, const char *text, int *value, char *err, size_t cap) {
    (void)err; (void)cap;
    assert(!entered && !db.busy && !strcmp(text,"test"));
    assert(s->id == 0x02000002 && s->type == V3MF_SCRIPT_STATE);
    if (value) *value = 1;
    ++invoked;
    return V3MF_OK;
}
static void link_table(uint16_t type, ObjTable *table) {
    *(ObjTable **)(image + obj_kind(type)->database) = table;
}
static DWORD WINAPI worker(void *arg) {
    V3MF_ObjectRef value;
    (void)arg;
    assert(service->player(&value) == V3MF_EPERM && !value.lifetime);
    return 0;
}
static void test_objects(void) {
    uint8_t country[0xe00] = {0}, state[0xf00] = {0};
    ObjSlot cs[] = {{.value=country}}, ss[4] = {0};
    ss[2] = (ObjSlot){.generation=0x02000000,.value=state};
    ObjTable countries = {.slots=cs,.count=1}, states = {.slots=ss,.count=4};
    uint32_t ids[] = {0x02000002};
    *(uint32_t *)(state+8) = ids[0];
    *(uint32_t *)(country+OBJ_STATE_COUNT) = 1;
    *(uint32_t **)(country+OBJ_STATES) = ids;
    link_table(V3MF_SCRIPT_COUNTRY, &countries);
    link_table(V3MF_SCRIPT_STATE, &states);
    V3MF_ObjectRef me, first, parent;
    const V3MF_Objects *o = service;
    assert(o->player(&me) == V3MF_EPERM && !me.lifetime);
    data_grant = 1;
    assert(o->player(&me) == V3MF_DATA_ESTATE && !me.lifetime);
    *(void **)(image+DB_FACTORY) = &host;
    *(void **)(image+DB_APP) = app;
    *(void **)(app+0x608) = logic;
    *(uint64_t *)(app+0x588) = 0x600000004ull;
    image[DB_READY] = 1;
    image[DB_ROLE] = 1;
    assert(o->player(&me) == V3MF_DATA_EMP);
    image[DB_ROLE] = 0;
    assert(o->player(&me) == 0 && !me.scope.id && me.scope.type == V3MF_SCRIPT_COUNTRY);
    uint32_t n = 0, cursor = 0;
    assert(!o->state_count(&me,&n) && n == 1);
    assert(o->state_at(&me,1,&first) == V3MF_ENOTFOUND && !first.lifetime);
    assert(!o->state_at(&me,0,&first) && first.scope.id == ids[0]);
    assert(!o->state_owner(&first,&parent) && !memcmp(&parent,&me,sizeof(me)));
    assert(o->state_count(&first,&n) == V3MF_EARG && !n);
    assert(o->state_owner(&me,&parent) == V3MF_EARG && !parent.lifetime);
    assert(!o->next(V3MF_SCRIPT_STATE,&cursor,&parent) && cursor == 3 && parent.scope.id == ids[0]);
    assert(o->next(V3MF_SCRIPT_STATE,&cursor,&parent) == V3MF_ENOTFOUND && !parent.lifetime);
    assert(o->next(0,&cursor,&parent) == V3MF_EARG);
    assert(!o->resolve(&first.scope,&parent) && !memcmp(&parent,&first,sizeof(first)));
    V3MF_ScriptScope bad = first.scope;
    bad.id = UINT64_C(0x100000002);
    assert(o->resolve(&bad,&parent) == V3MF_EARG);
    bad = first.scope; bad.reserved[2] = 1;
    assert(o->resolve(&bad,&parent) == V3MF_EARG);
    bad = first.scope; bad.id = 2;
    assert(o->resolve(&bad,&parent) == V3MF_ENOTFOUND);
    bad.id = UINT32_MAX;
    assert(o->resolve(&bad,&parent) == V3MF_EARG);
    assert(o->resolve(NULL,&parent) == V3MF_EARG && !parent.lifetime);
    int value = 1;
    char out[32] = "old";
    assert(o->eval_trigger(&first,"test",&value,out,sizeof(out)) == V3MF_EPERM && !value && !*out);
    script_grant = 1;
    assert(o->eval_trigger(&first,"test",NULL,NULL,0) == V3MF_EARG);
    assert(!o->eval_trigger(&first,"test",&value,NULL,0) && value);
    assert(!o->run_effect(&first,"test",NULL,0) && invoked == 2);
    db.busy = 1;
    assert(o->run_effect(&first,"test",NULL,0) == V3MF_EBUSY);
    db.busy = 0;
    data_grant = 0;
    assert(o->run_effect(&first,"test",NULL,0) == V3MF_EPERM);
    data_grant = 1;
    image[DB_READY] = 0;
    assert(o->run_effect(&first,"test",NULL,0) == V3MF_DATA_ESTATE);
    image[DB_READY] = 1;
    ss[2].generation = 0x03000000;
    assert(o->run_effect(&first,"test",NULL,0) == V3MF_OBJECT_ESTALE);
    ss[2].generation = 0x02000000;
    state[8] ^= 1;
    assert(o->state_at(&me,0,&parent) == V3MF_OBJECT_ESTALE);
    state[8] ^= 1;
    state[OBJ_OWNER] = 1;
    assert(o->state_at(&me,0,&parent) == V3MF_OBJECT_ESTALE);
    state[OBJ_OWNER] = 0;
    states.count = OBJ_LIMIT + 1;
    assert(o->state_owner(&first,&parent) == V3MF_DATA_ESTATE);
    states.count = 4;
    ++epoch;
    assert(o->eval_trigger(&first,"test",&value,NULL,0) == V3MF_OBJECT_ESTALE && !value);
    assert(o->read(&first,"State.GetID",out,sizeof(out)) == V3MF_OBJECT_ESTALE && !*out);
    assert(!o->resolve(&first.scope,&parent) && parent.lifetime == epoch);
    assert(invoked == 2 && !entered);
    HANDLE t = CreateThread(NULL,0,worker,NULL,0,NULL);
    assert(t && WaitForSingleObject(t,5000) == WAIT_OBJECT_0);
    CloseHandle(t);
}

int main(void) {
    const char *exe = getenv("V3MF_VIC3_EXE");
    if (exe && *exe) {
        const V3MF_API *offline = v3mf_testkit_open_exe(exe,1);
        assert(offline && obj_layout(offline));
        /* A changed resolver, call target or cache implementation must disable
         * the whole service, even with an unchanged build string. */
        V3MF_API changed = *offline;
        changed.image_base = copied_image;
        image = malloc(DB_SIZE);
        assert(image);
        memcpy(image, (const void *)offline->image_base(), DB_SIZE);
        assert(obj_layout(&changed));
        for (size_t i = 0; i < sizeof(obj_kinds)/sizeof(obj_kinds[0]); ++i) {
            const ObjKind *k = &obj_kinds[i];
            uint32_t offsets[] = {k->resolver + 7, k->site + k->call_offset + 1, k->lookup};
            for (size_t j = 0; j < sizeof(offsets)/sizeof(offsets[0]); ++j) {
                image[offsets[j]] ^= 1;
                assert(!obj_layout(&changed));
                image[offsets[j]] ^= 1;
            }
        }
        free(image);
        image = NULL;
        v3mf_testkit_close();
        puts("[objects] 1.15.3 verified seven object databases and GUI caches");
    }
    host.struct_size = sizeof(host);
    host.get_service = lookup_service;
    assert(!v3mf_objects_get(NULL) && !v3mf_objects_get(&host));
    V3MF_Objects truncated = {.struct_size=sizeof(V3MF_Objects)-1,.version=1};
    service = &truncated;
    assert(!v3mf_objects_get(&host));
    image = calloc(1, DB_SIZE);
    assert(image);
    objects.image = image; objects.lifetime = window; objects.script = run;
    db.image = image; db.api = &host; db.permitted = permitted;
    db.thread = GetCurrentThreadId(); db.enter = enter; db.leave = leave;
    service = v3mf_objects_service();
    assert(service && service == v3mf_objects_get(&host));
    test_objects();
    free(image);
    puts("[objects] PASS: ID generations, callbacks, relationships, permissions and scope dispatch");
    return 0;
}
