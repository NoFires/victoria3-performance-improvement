/* SPDX-License-Identifier: MIT
 * Private ABI for the 1.15.3 Script Runner. Only included by script.c and its tests.
 * See docs/ENGINE_RE_NOTES.md for the call sites and scope ownership checks.
 */
#ifndef V3MF_SCRIPT_ENGINE_H
#define V3MF_SCRIPT_ENGINE_H
#include "script.h"
#include <stdio.h>
#include <string.h>

#define SC_SITE(name, rva, ...) SC_##name = rva,
enum {
#include "script_sites.inc"
    SC_EFFECT_ENTRY = 0x4aa2200, SC_TRIGGER_ENTRY = 0x4aa1b68,
    SC_EFFECT_TABLE = 0x4aa9378, SC_TRIGGER_TABLE = 0x4a9f348,
    SC_KEY_TABLE = 0x5c72830, SC_APP = 0x5c70d70, SC_READY = 0x5c9d6db,
    SC_ROLE = 0x5c9d578, SC_MP_ALT = 0x5c9d6d0, SC_RNG = 0x5439e60, SC_RNG_RECORD = 0x5439e80,
    SC_IMAGE_SIZE = 0x612f000
};
#undef SC_SITE

static const struct { uint32_t offset; uint8_t bytes[24]; } sc_checks[] = {
#define SC_SITE(name, rva, ...) {rva, {__VA_ARGS__}},
#include "script_sites.inc"
#undef SC_SITE
};

typedef struct {
    union { const char *ptr; char small[16]; } data;
    size_t length, capacity;
} ScString;
typedef struct {
    union { void *object; ScString message; } value;
    uint8_t failed;
} ScParsedTrigger;
typedef struct { const char *text; uint32_t length; uint32_t flags; } ScName;
typedef struct { void **vt; const char *description; uint32_t token, reserved; } ScEntry;
typedef struct { void **vt; uintptr_t storage[6]; void *self; } ScInitializer;
typedef struct { void *owner; uint8_t acquired; uint8_t padding[7]; void *slot, *saved; uint8_t active; } ScRandom;
typedef void *(*ScFactory)(ScEntry *);
typedef void (*ScDelete)(void *, unsigned);
typedef void (*ScRegister)(uint32_t, ScEntry *);
typedef struct {
    unsigned char *base;
    void *(*parse_effect)(void **, const ScString *, uint32_t, ScString *);
    void *(*parse_trigger)(ScParsedTrigger *, const ScString *, uint32_t);
    void *(*execute)(void *, void *, const V3MF_ScriptScope *, ScInitializer *);
    uint8_t (*evaluate)(void *, const V3MF_ScriptScope *, ScInitializer *);
    void (*destroy_top)(void *);
    void (*destroy_string)(ScString *);
    uint32_t (*intern)(void *, const ScName *);
    void *(*allocate)(size_t);
    ScRegister add[2];
    ScFactory create[2];
    void *entries[2][4]; /* include the original RTTI locator at index zero */
    void *objects[2][27];
} ScEngine;

_Static_assert(sizeof(ScString) == 32 && sizeof(ScParsedTrigger) == 40, "script string/result ABI");
_Static_assert(sizeof(ScEntry) == 24 && sizeof(ScName) == 16, "script factory ABI");
_Static_assert(sizeof(V3MF_ScriptScope) == 16 && offsetof(V3MF_ScriptScope, id) == 8, "scope ABI");
_Static_assert(offsetof(ScInitializer, self) == 56, "MSVC function ABI");

/* The test kit maps without applying relocations. Validate stored game pointers
 * relative to the preferred base in that case, never execute an offline image. */
static int sc_layout(const V3MF_API *api) {
    if (api->image_size() != SC_IMAGE_SIZE || strcmp(api->game_build_id(), "6b0d428d-612f000") ||
        strcmp(api->game_version(), "release/1.15.3")) return 0;
    const uint8_t *image = (const uint8_t *)api->image_base();
    if (!image) return 0;
    for (size_t i = 0; i < sizeof(sc_checks)/sizeof(sc_checks[0]); ++i) {
        if (memcmp(image + sc_checks[i].offset, sc_checks[i].bytes, sizeof(sc_checks[i].bytes))) return 0;
    }
    uintptr_t origin = api->load_mode() == V3MF_MODE_OFFLINE_TESTKIT ? 0x140000000ull : (uintptr_t)image;
    const unsigned tables[] = { SC_EFFECT_ENTRY, SC_TRIGGER_ENTRY, SC_EFFECT_TABLE, SC_TRIGGER_TABLE };
    const unsigned count[] = { 2, 3, 26, 26 };
    for (int i = 0; i < 4; ++i) {
        const uintptr_t *vt = (const uintptr_t *)(image + tables[i]);
        for (unsigned j = 0; j <= count[i]; ++j) {
            uintptr_t rva = vt[j] - origin;
            int code = rva >= 0x1000 && rva < 0x456e230;
            if (code != (j < count[i])) return 0;
        }
    }
    const uintptr_t *ptrs = (const uintptr_t *)image;
    return ptrs[SC_EFFECT_ENTRY/8+1] == origin + SC_EFF_CREATE &&
           ptrs[SC_TRIGGER_ENTRY/8+1] == origin + SC_TRG_CREATE &&
           ptrs[SC_EFFECT_TABLE/8+22] == origin + SC_EFF_EXEC_SLOT &&
           ptrs[SC_TRIGGER_TABLE/8+24] == origin + SC_TRG_EVAL_SLOT &&
           ptrs[SC_EFFECT_TABLE/8+25] == origin + SC_EFF_SET - 0x15 &&
           ptrs[SC_TRIGGER_TABLE/8+3] == origin + SC_TRG_SET - 0x15;
}

static void sc_bind(ScEngine *e, uint8_t *image) {
    e->base = image;
    e->parse_effect = (void *)(image + SC_EFF_PARSE);
    e->parse_trigger = (void *)(image + SC_TRG_PARSE);
    e->execute = (void *)(image + SC_EFF_EXEC);
    e->evaluate = (void *)(image + SC_TRG_EVAL);
    e->destroy_top = (void *)(image + SC_TOP_DTOR);
    e->destroy_string = (void *)(image + SC_STR_DTOR);
    e->intern = (void *)(image + SC_TOKEN);
    e->allocate = (void *)(image + SC_ALLOC);
    e->add[0] = (ScRegister)(image + SC_EFF_ADD);
    e->add[1] = (ScRegister)(image + SC_TRG_ADD);
    for (int t = 0; t < 2; ++t) {
        void **entry = (void **)(image + (t ? SC_TRIGGER_ENTRY : SC_EFFECT_ENTRY));
        void **object = (void **)(image + (t ? SC_TRIGGER_TABLE : SC_EFFECT_TABLE));
        memcpy(e->entries[t], entry - 1, (3 + t) * sizeof(void *));
        memcpy(e->objects[t], object - 1, sizeof(e->objects[t]));
        e->create[t] = (ScFactory)entry[1];
    }
}

static const char *sc_chars(const ScString *s) {
    return s->capacity < 16 ? s->data.small : s->data.ptr;
}

static int sc_multiplayer(const ScEngine *e) {
    return *(volatile uint8_t *)(e->base + SC_ROLE) != 0 ||
           *(volatile uint32_t *)(e->base + SC_MP_ALT) != 0;
}

static int sc_registration_open(const ScEngine *e) {
    uint8_t *app = *(uint8_t *volatile *)(e->base + SC_APP);
    return !sc_multiplayer(e) && !*(volatile uint8_t *)(e->base + SC_READY) &&
           (!app || !*(volatile uint64_t *)(app + 0x588)) &&
           *(void *volatile *)(e->base + SC_KEY_TABLE) != NULL;
}

static int sc_country(const ScEngine *e, V3MF_ScriptScope *scope) {
    if (sc_multiplayer(e)) return V3MF_SCRIPT_EMP;
    if (!*(volatile uint8_t *)(e->base + SC_READY)) return V3MF_SCRIPT_ESTATE;
    uint8_t *app = *(uint8_t *volatile *)(e->base + SC_APP);
    /* Match live_logic() and settled_game_phase() in the performance module. */
    if (!app || *(volatile uint64_t *)(app + 0x588) != 0x600000004ull) return V3MF_SCRIPT_ESTATE;
    uint8_t *logic = *(uint8_t *volatile *)(app + 0x608);
    if (!logic) return V3MF_SCRIPT_ESTATE;
    uint32_t id = *(volatile uint32_t *)(logic + 0xf8);
    if (id == UINT32_MAX) return V3MF_SCRIPT_ESTATE;
    scope->type = V3MF_SCRIPT_COUNTRY;
    scope->id = id;
    return V3MF_OK;
}

/* Reserve only an idle random scope. Native acquire asserts on contention.
 * Never replace another thread's record or advance the random sequence. */
static int sc_enter(const ScEngine *e, ScRandom *r) {
    volatile LONG *tid = (volatile LONG *)(e->base + SC_RNG + 16);
    void *volatile *slot = (void *volatile *)(e->base + SC_RNG_RECORD);
    LONG me = (LONG)GetCurrentThreadId();
    if (InterlockedCompareExchange(tid, me, 0) != 0) return V3MF_EBUSY;
    r->owner = e->base + SC_RNG;
    r->acquired = 1;
    r->slot = (void *)slot;
    r->active = 1;
    if (InterlockedCompareExchangePointer(slot, r, NULL)) {
        InterlockedCompareExchange(tid, 0, me);
        return V3MF_EBUSY;
    }
    return V3MF_OK;
}

static int sc_leave(ScRandom *r) {
    void *prev = InterlockedCompareExchangePointer((void *volatile *)r->slot, NULL, r);
    LONG me = (LONG)GetCurrentThreadId();
    LONG tid = InterlockedCompareExchange((volatile LONG *)((uint8_t *)r->owner + 16), 0, me);
    return prev == r && tid == me;
}

/* The runner calls the borrowed top-scope initializer via MSVC function slot 2.
 * The game UI's history callback is unnecessary for an in-process plugin. */
static void sc_init_scope(void *self, void *scope) { (void)self; (void)scope; }

static int sc_error(ScEngine *e, ScString *s, char *err, size_t n) {
    if (err && n && s->length) {
        size_t len = s->length < n - 1 ? s->length : n - 1;
        memcpy(err, sc_chars(s), len);
        err[len] = 0;
    }
    e->destroy_string(s);
    return V3MF_SCRIPT_EPARSE;
}

static int sc_execute(ScEngine *e, const V3MF_ScriptScope *root, const char *text,
                      size_t len, int *result, char *err, size_t n) {
    ScString input = {0};
    input.capacity = len > 15 ? len : 15;
    input.length = len;
    if (len > 15) input.data.ptr = text; /* const argument, borrowed for parse only */
    else memcpy(input.data.small, text, len);
    static void *init_vt[] = {NULL, NULL, (void *)sc_init_scope};
    ScInitializer init = {0};
    init.vt = init_vt;
    init.self = &init;
    void *object = NULL;
    if (result) {
        ScParsedTrigger parsed = {0};
        e->parse_trigger(&parsed, &input, root->type);
        if (parsed.failed) return sc_error(e, &parsed.value.message, err, n);
        object = parsed.value.object;
        if (!object) return V3MF_SCRIPT_EPARSE;
        struct { void *object; uint16_t type; } holder = {object, root->type};
        *result = e->evaluate(&holder, root, &init) != 0;
    } else {
        ScString message = {0};
        message.capacity = 15;
        e->parse_effect(&object, &input, root->type, &message);
        if (!object) return sc_error(e, &message, err, n);
        e->destroy_string(&message);
        _Alignas(16) uint8_t top[0x140] = {0};
        struct { void *object; uint64_t type; uint64_t owned; } holder = {object, root->type, 1};
        e->execute(&holder, top, root, &init);
        e->destroy_top(top);
    }
    ScDelete dispose = (ScDelete)(*(void ***)object)[result ? 2 : 0];
    dispose(object, 1);
    return V3MF_OK;
}
#endif
