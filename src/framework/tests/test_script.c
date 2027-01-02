/* SPDX-License-Identifier: MIT
 * Test the real bridge against a fake engine. No game code is executed.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "../src/script.c"
#include "v3mf_testkit.h"

static V3MF_API host;
static uint8_t *image;
static DWORD main_id;
static HMODULE active;
static int reported;
static V3MF_ScriptScope expected = {.type=V3MF_SCRIPT_COUNTRY, .id=27};
static void report_fault(HMODULE plugin, uint32_t code, const char *stage) {
    assert(plugin == GetModuleHandleW(NULL) && code == 0xe0012346);
    assert(!strcmp(stage, "script_trigger"));
    ++reported;
}
static uint32_t next_id;
static int num_entries, deletes, top_frees, string_frees, calls, throws, inject;
static ScEntry entries[SC_MAX_KEYS];
static struct { void **vt; uint32_t token; uint8_t rest[84]; } test_obj;
static uint64_t app[0x620/8], logic[0x110/8];
static void quiet(int level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
static uintptr_t base(void) { return (uintptr_t)image; }
static size_t img_size(void) { return SC_IMAGE_SIZE; }
static const char *build(void) { return "6b0d428d-612f000"; }
static const char *version(void) { return "release/1.15.3"; }
static int mode(void) { return V3MF_MODE_STANDALONE_PROXY; }
static uint32_t thread(void) { return main_id; }
static HMODULE owner(void) { return active; }
static HMODULE swap(HMODULE next) { HMODULE was = active; active = next; return was; }
static const void *service(const char *name) {
    assert(!strcmp(name, V3MF_SCRIPT_SERVICE));
    return v3mf_script_service();
}

static void mock_image(void) {
    host.image_base = base; host.image_size = img_size;
    host.game_version = version; host.game_build_id = build;
    host.main_thread_id = thread; host.load_mode = mode;
    host.log = quiet; host.get_service = service;
    host.struct_size = sizeof(host);
    image = VirtualAlloc(NULL, SC_IMAGE_SIZE, MEM_COMMIT|MEM_RESERVE, PAGE_READWRITE);
    assert(image);
    for (size_t i=0; i<sizeof(sc_checks)/sizeof(*sc_checks); ++i)
        memcpy(image + sc_checks[i].offset, sc_checks[i].bytes, 24);
    for (int t=0; t<2; ++t) {
        uintptr_t *ev = (uintptr_t *)(image + (t ? SC_TRIGGER_ENTRY : SC_EFFECT_ENTRY));
        uintptr_t *ov = (uintptr_t *)(image + (t ? SC_TRIGGER_TABLE : SC_EFFECT_TABLE));
        for (int i=0; i<2+t; ++i) ev[i] = base() + 0x2000;
        for (int i=0; i<26; ++i) ov[i] = base() + 0x2000;
        ev[1] = base() + (t ? SC_TRG_CREATE : SC_EFF_CREATE);
        ov[t ? 24 : 22] = base() + (t ? SC_TRG_EVAL_SLOT : SC_EFF_EXEC_SLOT);
        ov[t ? 3 : 25] = base() + (t ? SC_TRG_SET : SC_EFF_SET) - 0x15;
    }
    *(void **)(image+SC_KEY_TABLE) = &entries;
    main_id = GetCurrentThreadId();
    active = GetModuleHandleW(NULL);
}

static uint32_t intern(void *registry, const ScName *name) {
    assert(registry == &entries && strlen(name->text) == name->length && !name->flags);
    return ++next_id;
}
static void *allocate(size_t n) { assert(n==sizeof(ScEntry)); return &entries[num_entries]; }
static void add(uint32_t tok, ScEntry *entry) {
    assert(tok==entry->token && entry==&entries[num_entries]);
    ++num_entries;
}
static void dispose(void *obj, unsigned how) { assert(obj==&test_obj && how==1); ++deletes; }
static void *create(ScEntry *entry) {
    memset(&test_obj, 0, sizeof(test_obj));
    test_obj.token = entry->token;
    return &test_obj;
}
static void *parse(int trigger, const ScString *text, uint32_t type) {
    assert(type==expected.type && text->length==strlen(sc_chars(text)));
    assert(*(DWORD *)(image+SC_RNG+16) == GetCurrentThreadId());
    assert(*(void **)(image+SC_RNG_RECORD));
    if (inject) RaiseException(0xe0012345, 0, 0, NULL);
    ScEntry *entry=&entries[trigger];
    void *o=((ScFactory)entry->vt[1])(entry);
    ScString *arg=(ScString *)((uint8_t *)o + (trigger ? 0x38 : 0x40));
    memcpy(arg->data.small, "ok", 3); arg->length=2; arg->capacity=15;
    return o;
}
static void bad(ScString *msg) {
    memcpy(msg->data.small, "bad input", 10);
    msg->length=9; msg->capacity=15;
}
static void *parse_effect(void **out, const ScString *text, uint32_t t, ScString *msg) {
    if (!strcmp(sc_chars(text), "bad")) bad(msg);
    else *out=parse(0,text,t);
    return out;
}
static void *parse_trigger(ScParsedTrigger *out, const ScString *text, uint32_t t) {
    if (!strcmp(sc_chars(text), "bad")) { bad(&out->value.message); out->failed=1; }
    else out->value.object=parse(1,text,t);
    return out;
}
static void *execute(void *obj, void *top, const V3MF_ScriptScope *root, ScInitializer *init) {
    assert(*(void **)obj==&test_obj && init->self==init && init->vt[2]);
    uint64_t type;
    memcpy(&type, (const uint8_t *)obj + sizeof(void *), sizeof(type));
    assert(type==expected.type && root->type==expected.type);
    const void *ctx=root;
    ((void (*)(void *, const void *const *))test_obj.vt[22])(&test_obj, &ctx);
    return top;
}
static uint8_t evaluate(void *obj, const V3MF_ScriptScope *root, ScInitializer *init) {
    assert(*(void **)obj==&test_obj && init->self==init);
    uint16_t type;
    memcpy(&type, (const uint8_t *)obj + sizeof(void *), sizeof(type));
    assert(type==expected.type && root->type==expected.type);
    const void *ctx=root;
    return ((uint8_t (*)(void *, const void *const *))test_obj.vt[24])(&test_obj, &ctx);
}
static void free_top(void *top) { assert(top); ++top_frees; }
static void free_string(ScString *s) { assert(s); ++string_frees; }

static void note(const V3MF_ScriptScope *scope, const char *value, void *user) {
    assert(!memcmp(scope,&expected,sizeof(expected)) && !strcmp(value, "ok") && user==app);
    assert(sc_run_effect("x",NULL,0)==V3MF_EBUSY);
    ++calls;
}

static int check(const V3MF_ScriptScope *scope, const char *value, void *user) {
    note(scope, value, user);
    if (throws) RaiseException(0xe0012346,0,0,NULL);
    return 1;
}

static void mock_methods(void) {
    ScEngine *e=&sc.engine;
    e->parse_effect=parse_effect; e->parse_trigger=parse_trigger;
    e->execute=execute; e->evaluate=evaluate;
    e->destroy_top=free_top; e->destroy_string=free_string;
    e->intern=intern; e->allocate=allocate;
    for (int t=0;t<2;++t) {
        e->add[t]=add; e->create[t]=create;
        e->objects[t][1+(t?2:0)]=(void *)dispose;
    }
}

int main(void) {
    const char *exe=getenv("V3MF_VIC3_EXE");
    if (exe && *exe) {
        const V3MF_API *offline = v3mf_testkit_open_exe(exe, 1);
        assert(offline && sc_layout(offline));
        v3mf_script_start(offline,owner,swap,NULL);
        assert(!v3mf_script_service());
        v3mf_testkit_close();
        puts("[script] 1.15.3 real image: signatures and vtables verified");
    }
    mock_image();
    assert(!v3mf_script_get(NULL) && !v3mf_script_get(&host));
    host.game_build_id = version;
    assert(!sc_layout(&host));
    host.game_build_id = build;
    host.game_version = build;
    assert(!sc_layout(&host));
    host.game_version = version;
    assert(sc_layout(&host));
    for(size_t i=0;i<sizeof(sc_checks)/sizeof(sc_checks[0]);++i) {
        image[sc_checks[i].offset] ^= 1;
        assert(!sc_layout(&host));
        image[sc_checks[i].offset] ^= 1;
    }
    image[SC_EFFECT_TABLE + 22*8] ^= 1;
    v3mf_script_start(&host,owner,swap,report_fault);
    assert(!v3mf_script_get(&host));
    image[SC_EFFECT_TABLE + 22*8] ^= 1;
    v3mf_script_start(&host,owner,swap,report_fault);
    mock_methods();
    const V3MF_Script *s=v3mf_script_get(&host);
    assert(s && (s->features()&V3MF_SCRIPT_REGISTERING));
    HMODULE plugin=swap(NULL);
    assert(!v3mf_script_get(&host) && s->run_effect_text("x",NULL,0)==V3MF_EPERM);
    assert(s->register_trigger("v3mf_test",check,app)==V3MF_EPERM);
    swap(plugin);
    assert(s->register_effect("debug_log",note,app)==V3MF_EARG);
    assert(s->register_effect("v3mf_",note,app)==V3MF_EARG);
    assert(s->register_effect("v3mf_1-",note,app)==V3MF_EARG);
    assert(s->register_effect("v3mf_note",NULL,app)==V3MF_EARG);
    assert(s->register_effect("v3mf_lost",note,app)==0);
    v3mf_script_disable(plugin);
    assert(s->register_effect("v3mf_note",note,app)==0);
    assert(s->register_trigger("v3mf_note",check,app)==V3MF_EEXIST);
    assert(s->register_trigger("v3mf_test",check,app)==0);
    assert(!s->is_registered("v3mf_note"));
    v3mf_script_publish(); v3mf_script_publish();
    assert(num_entries==2 && s->is_registered("v3mf_note") && !s->is_registered("v3mf_lost"));
    assert(s->features()==(V3MF_SCRIPT_RUNTIME|V3MF_SCRIPT_REGISTERED));
    assert(s->register_trigger("v3mf_late",check,app)==V3MF_SCRIPT_ELATE);
    int v=42;
    char err[8];
    assert(s->eval_trigger_text(NULL,&v,err,sizeof(err))==V3MF_EARG && !v && err[0]);
    assert(s->eval_trigger_text("test",NULL,NULL,0)==V3MF_EARG);
    assert(s->run_effect_text("",NULL,0)==V3MF_EARG);
    assert(s->run_effect_text("if = {",err,sizeof(err))==V3MF_SCRIPT_EPARSE && err[0]);
    assert(s->eval_trigger_text("} {",&v,NULL,0)==V3MF_SCRIPT_EPARSE && !v);
    assert(!sc_complete("x = \"",5));
    const char sample[]="if = { # }\r\n value = \"# \\\" {\" }";
    assert(sc_complete(sample,strlen(sample)));
    static char big[V3MF_SCRIPT_MAX_TEXT+2];
    memset(big,'x',sizeof(big)-1);
    assert(s->run_effect_text(big,NULL,0)==V3MF_EARG);
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_ESTATE);
    ++main_id;
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_ETHREAD);
    --main_id;
    *(void **)(image+SC_APP)=app;
    app[0x608/8]=(uintptr_t)logic;
    image[SC_READY]=1;
    assert(!sc_registration_open(&sc.engine));
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_ESTATE);
    app[0x588/8]=0x600000004ull;
    logic[0xf8/8]=UINT32_MAX;
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_ESTATE);
    logic[0xf8/8]=27;
    image[SC_ROLE]=1;
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_EMP);
    image[SC_ROLE]=0;
    /* Dual MP check on 0x5c9d6d0 (32-bit nonzero, including upper bytes). */
    *(uint32_t *)(image+SC_MP_ALT)=1u;
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_EMP);
    *(uint32_t *)(image+SC_MP_ALT)=0x00010000u;
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_EMP);
    assert(!sc_registration_open(&sc.engine));
    *(uint32_t *)(image+SC_MP_ALT)=0u;
    LONG *tid=(LONG *)(image+SC_RNG+16);
    void **slot=(void **)(image+SC_RNG_RECORD);
    *tid=42;
    assert(s->run_effect_text("x",NULL,0)==V3MF_EBUSY && *tid==42);
    *tid=0; *slot=app;
    assert(s->run_effect_text("x",NULL,0)==V3MF_EBUSY && !*tid && *slot==app);
    *slot=NULL;
    assert(s->run_effect_text("bad",err,sizeof(err))==V3MF_SCRIPT_EPARSE && !strcmp(err,"bad inp"));
    assert(s->eval_trigger_text("bad",&v,NULL,0)==V3MF_SCRIPT_EPARSE && !v);
    assert(s->run_effect_text("hello",err,1)==0 && !err[0]);
    assert(s->eval_trigger_text("long string of script text",&v,NULL,0)==0 && v==1);
    assert(calls==2 && top_frees==1 && string_frees==3 && deletes==2 && !*tid && !*slot);
    expected=(V3MF_ScriptScope){.type=V3MF_SCRIPT_STATE,.id=0x01000005};
    assert(v3mf_script_at(NULL,"x",&v,NULL,0)==V3MF_EARG && !v);
    image[SC_ROLE]=1;
    assert(v3mf_script_at(&expected,"x",&v,NULL,0)==V3MF_SCRIPT_EMP && !v);
    image[SC_ROLE]=0;
    *(uint32_t *)(image+SC_MP_ALT)=0x80000000u;
    assert(v3mf_script_at(&expected,"x",&v,NULL,0)==V3MF_SCRIPT_EMP && !v);
    *(uint32_t *)(image+SC_MP_ALT)=0u;
    assert(v3mf_script_at(&expected,"x",&v,NULL,0)==0 && v);
    assert(v3mf_script_at(&expected,"x",NULL,NULL,0)==0);
    assert(calls==4 && top_frees==2 && deletes==4 && !*tid && !*slot);
    expected=(V3MF_ScriptScope){.type=V3MF_SCRIPT_COUNTRY,.id=27};
    throws=1;
    assert(s->eval_trigger_text("x",&v,NULL,0)==0 && !v && !s->is_registered("v3mf_test"));
    assert(s->eval_trigger_text("x",&v,NULL,0)==0 && !v && calls==5 && active==plugin);
    assert(reported == 1);
    v3mf_script_disable(plugin);
    assert(!s->is_registered("v3mf_note") && s->run_effect_text("x",NULL,0)==0 && calls==5);
    inject=1;
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_EFAULT && !*tid && !*slot);
    assert(s->run_effect_text("x",NULL,0)==V3MF_SCRIPT_EOFF);
    assert(!(s->features()&V3MF_SCRIPT_RUNTIME));
    VirtualFree(image,0,MEM_RELEASE);
    puts("[script] PASS: registration, execution, permissions, game state, rollback, fault cleanup");
    return 0;
}
