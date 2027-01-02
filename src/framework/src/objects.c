/* SPDX-License-Identifier: MIT
 * Steam x64 1.15.3. Resolve live, generation-checked values inside the data
 * service's Interface guard. No native object survives an API call.
 */
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "objects.h"
#include "data.h"

enum { OBJ_INDEX = 0xffffff, OBJ_LIMIT = 0x1000000,
       OBJ_STATES = 0xd90, OBJ_STATE_COUNT = 0xd9c, OBJ_OWNER = 0xeb0 };

typedef struct {
    uint16_t type, id_offset;
    uint32_t resolver, database;
    const char *root, *anchor;
    uint32_t cache, lookup, site, call_offset, vtable, signature;
} ObjKind;

enum { OBJ_COUNTRY_CACHE, OBJ_COMMON_CACHE, OBJ_SMALL_CACHE, OBJ_GROUP_CACHE };
static const uint8_t obj_cache_signatures[][24] = {
    {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x83,0xec},
    {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x57,0x48,0x83,0xec,0x40,0x48,0x8b,0xfa,0x48,0x8b,0xf1,0x48,0x8d,0x59},
    {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x56,0x57,0x41,0x56,0x48,0x83,0xec,0x40,0x48,0x8b,0xfa,0x4c,0x8b,0xf1},
    {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xec,0x40,0x48,0x8b,0xfa,0x48,0x8b,0xf1,0x48,0x8d,0x59}
};


static const ObjKind obj_kinds[] = {
    {V3MF_SCRIPT_COUNTRY, 0x18, 0x735ba0, 0x5c3e220, "Country", "[Country.GetNameNoFormatting]",
     0x5cac780, 0x9a8de0, 0x895060, 14, 0x4849230, OBJ_COUNTRY_CACHE},
    {V3MF_SCRIPT_STATE, 0x08, 0x735760, 0x5c3fa90, "State", "[State.GetNameNoFormatting]",
     0x5cac138, 0x9a8c40, 0x8c981f, 11, 0x4856448, OBJ_COMMON_CACHE},
    {V3MF_SCRIPT_MARKET, 0x08, 0x98aa40, 0x5cac7b8, "Market", "[Market.GetNameNoFormatting]",
     0x5caca08, 0x9a9f00, 0x94a0cd, 14, 0x48533a8, OBJ_COMMON_CACHE},
    {V3MF_SCRIPT_BUILDING, 0x10, 0x98ba70, 0x5cac5b8, "Building", "[Building.GetNameNoFormatting]",
     0x5cac920, 0x9aada0, 0x8cfe1b, 11, 0x4851870, OBJ_COMMON_CACHE},
    {V3MF_SCRIPT_CHARACTER, 0x08, 0x989a80, 0x5cabd90, "Character", "[Character.GetFullName]",
     0x5cac5c8, 0x9aab30, 0x9674a7, 12, 0x481ddd8, OBJ_SMALL_CACHE},
    {V3MF_SCRIPT_INTEREST_GROUP, 0x08, 0x735340, 0x5caa2f8, "InterestGroup", "[InterestGroup.GetNameNoFormatting]",
     0x5cac0e0, 0x9ab800, 0xb7b2c7, 12, 0x4853950, OBJ_GROUP_CACHE},
    {V3MF_SCRIPT_POP, 0x08, 0x989c00, 0x5cac778, "Pop", "[Pop.GetNameNoIcon]",
     0x5cae538, 0xea6d50, 0xe8abfb, 14, 0x4857338, OBJ_SMALL_CACHE}
};

typedef struct { uint32_t unused, generation; uint8_t *value; } ObjSlot;
typedef struct { uint8_t pad[32]; const ObjSlot *slots; uint32_t capacity, count; } ObjTable;
_Static_assert(sizeof(ObjSlot) == 16 && offsetof(ObjSlot, value) == 8 &&
               offsetof(ObjTable, count) == 0x2c, "object database layout");
_Static_assert(sizeof(V3MF_ObjectRef) == 24, "object reference ABI");

static struct {
    const uint8_t *image;
    ObjectLifetime lifetime;
    ObjectScript script;
} objects;

static const ObjKind *obj_kind(uint16_t type) {
    for (size_t i = 0; i < sizeof(obj_kinds)/sizeof(obj_kinds[0]); ++i)
        if (obj_kinds[i].type == type) return &obj_kinds[i];
    return NULL;
}

static uint32_t obj_u32(const uint8_t *p) {
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static int obj_layout(const V3MF_API *api) {
    static const uint8_t load[] = {0x48,0x83,0xec,0x58,0x48,0x8b,0x05};
    static const uint8_t lookup[] = {
        0x8b,0xca,0x81,0xe1,0xff,0xff,0xff,0x00,0x3b,0x48,0x2c,0x73,0x20,0x44,0x8b,0xc1,
        0x49,0xc1,0xe0,0x04,0x4c,0x03,0x40,0x20,0x49,0x8b,0x40,0x08,0x48,0x85,0xc0,0x74,
        0x0c,0x81,0xe2,0x00,0x00,0x00,0xff,0x41,0x39,0x50,0x04,0x74,0x07
    };
    const uint8_t *base = (const uint8_t *)api->image_base();
    if (!base || api->image_size() != 0x612f000 || strcmp(api->game_version(), "release/1.15.3") ||
        strcmp(api->game_build_id(), "6b0d428d-612f000")) return 0;
    static const uint8_t building_key[] = {
        0x41,0x8b,0x8c,0x24,0xe4,0x00,0x00,0x00,0x89,0x4d,0x90,0x49,
        0x8b,0x8c,0x24,0xf0,0x00,0x00,0x00,0x48,0x89,0x4d,0x98,0x48
    };
    if (memcmp(base+0x8cfdcb, building_key, sizeof(building_key))) return 0;
    for (size_t i = 0; i < sizeof(obj_kinds)/sizeof(obj_kinds[0]); ++i) {
        const ObjKind *k = &obj_kinds[i];
        const uint8_t *code = base + k->resolver, *site = base + k->site;
        uint32_t call = k->site + k->call_offset;
        if (memcmp(base+k->lookup, obj_cache_signatures[k->signature], 24) ||
            memcmp(site, "\x48\x8b\x0d", 3) || k->site + 7 + obj_u32(site+3) != k->cache ||
            base[call] != 0xe8 || call + 5 + obj_u32(base+call+1) != k->lookup) return 0;
        /* Verify both the database pointer and class name used by the
         * game's resolver, not merely its common indexing instructions. */
        uint32_t name = k->resolver + 0x29 + obj_u32(code + 0x25) + 8;
        char expected[64];
        snprintf(expected, sizeof(expected), ".?AVC%s@@", k->root);
        if (memcmp(code, load, sizeof(load)) || k->resolver + 11 + obj_u32(code+7) != k->database ||
            memcmp(code+0x79, lookup, sizeof(lookup)) || name > api->image_size() - sizeof(expected) ||
            memcmp(base + name, expected, strlen(expected) + 1)) return 0;
    }
    return 1;
}

static const ObjTable *obj_table(const ObjKind *kind) {
    const ObjTable *t = *(const ObjTable *const *)(objects.image + kind->database);
    if (!t || t->count > OBJ_LIMIT || (t->count && !t->slots)) return NULL;
    return t;
}

static const uint8_t *obj_find(const ObjKind *kind, const ObjTable *table, uint32_t id) {
    uint32_t index = id & OBJ_INDEX;
    if (id == UINT32_MAX || index >= table->count) return NULL;
    const ObjSlot *slot = table->slots + index;
    if (slot->generation != (id & ~OBJ_INDEX) || !slot->value) return NULL;
    return obj_u32(slot->value + kind->id_offset) == id ? slot->value : NULL;
}

typedef enum { OBJ_PLAYER, OBJ_RESOLVE, OBJ_NEXT, OBJ_COUNT, OBJ_AT, OBJ_COUNTRY,
               OBJ_READ, OBJ_SCRIPT } ObjOp;
typedef struct {
    ObjOp op;
    V3MF_ObjectRef ref;
    uint32_t row;
    const char *expr;
    char *text;
    size_t capacity;
} ObjRequest;

/* GUI getters take a borrowed CData* from the game's per-type cache,
 * never the simulation object. Buildings are keyed by (state, type). */
typedef struct { uint32_t id, pad; const void *building_type; } ObjKey;
typedef const uint8_t *(*ObjLookup)(void *cache, const ObjKey *key);

static int obj_field(const ObjKind *kind, const uint8_t *value, ObjRequest *q) {
    void *cache = *(void *const *)(objects.image + kind->cache);
    if (!cache) return V3MF_DATA_ECONTEXT;
    ObjKey key = {.id=(uint32_t)q->ref.scope.id};
    if (kind->type == V3MF_SCRIPT_BUILDING) {
        key.id = obj_u32(value + 0xe4);
        key.building_type = *(const void *const *)(value + 0xf0);
        if (key.id == UINT32_MAX || !key.building_type) return V3MF_DATA_ECONTEXT;
    }
    ObjLookup lookup = (ObjLookup)(objects.image + kind->lookup);
    const uint8_t *view = lookup(cache, &key);
    if (!view || *(const void *const *)view != objects.image + kind->vtable ||
        obj_u32(view+0x10) != key.id ||
        (key.building_type && *(const void *const *)(view+0x18) != key.building_type))
        return V3MF_DATA_ECONTEXT;
    return v3mf_data_read_object((void *)view, kind->root, kind->anchor, q->expr, q->text, q->capacity);
}

static int obj_visit(void *arg, uint32_t player) {
    ObjRequest *q = arg;
    V3MF_ScriptScope *scope = &q->ref.scope;
    if (q->op == OBJ_PLAYER) {
        scope->type = V3MF_SCRIPT_COUNTRY;
        scope->id = player;
    }
    const ObjKind *kind = obj_kind(scope->type);
    if (!kind || scope->reserved[0] || scope->reserved[1] || scope->reserved[2] ||
        scope->id >= UINT32_MAX) return V3MF_EARG;
    const ObjTable *table = obj_table(kind);
    if (!table) return V3MF_DATA_ESTATE;
    if (q->op == OBJ_NEXT) {
        while (q->row < table->count) {
            uint32_t index = q->row++;
            const ObjSlot *s = table->slots + index;
            if (!s->value || (s->generation & OBJ_INDEX)) continue;
            uint32_t id = s->generation | index;
            if (!obj_find(kind, table, id)) continue;
            scope->id = id;
            return V3MF_OK;
        }
        return V3MF_ENOTFOUND;
    }
    const uint8_t *value = obj_find(kind, table, (uint32_t)scope->id);
    if (!value) return q->op == OBJ_RESOLVE ? V3MF_ENOTFOUND : V3MF_OBJECT_ESTALE;
    if (q->op == OBJ_READ) return obj_field(kind, value, q);
    if (q->op == OBJ_COUNT || q->op == OBJ_AT) {
        if (scope->type != V3MF_SCRIPT_COUNTRY) return V3MF_EARG;
        uint32_t count = obj_u32(value + OBJ_STATE_COUNT);
        const uint32_t *ids = *(const uint32_t *const *)(value + OBJ_STATES);
        if (count > 65536 || (count && !ids)) return V3MF_DATA_ECONTEXT;
        if (q->op == OBJ_COUNT) { q->row = count; return V3MF_OK; }
        if (q->row >= count) return V3MF_ENOTFOUND;
        const ObjKind *state = obj_kind(V3MF_SCRIPT_STATE);
        const ObjTable *states = obj_table(state);
        uint32_t id = ids[q->row];
        const uint8_t *item = states ? obj_find(state, states, id) : NULL;
        if (!item || obj_u32(item + OBJ_OWNER) != scope->id) return V3MF_OBJECT_ESTALE;
        scope->type = V3MF_SCRIPT_STATE;
        scope->id = id;
    } else if (q->op == OBJ_COUNTRY) {
        if (scope->type != V3MF_SCRIPT_STATE) return V3MF_EARG;
        const ObjKind *country = obj_kind(V3MF_SCRIPT_COUNTRY);
        const ObjTable *countries = obj_table(country);
        uint32_t id = obj_u32(value + OBJ_OWNER);
        if (!countries || !obj_find(country, countries, id)) return V3MF_ENOTFOUND;
        scope->type = V3MF_SCRIPT_COUNTRY;
        scope->id = id;
    }
    return V3MF_OK;
}

static int obj_call(ObjRequest *q, const V3MF_ObjectRef *ref) {
    uint64_t id = objects.lifetime(q->op == OBJ_SCRIPT);
    if (!id) return V3MF_EPERM;
    if (ref) {
        if (ref->lifetime != id) return V3MF_OBJECT_ESTALE;
        q->ref = *ref;
    }
    q->ref.lifetime = id;
    return v3mf_data_visit(obj_visit, q);
}

static int obj_get(ObjRequest *q, const V3MF_ObjectRef *ref, V3MF_ObjectRef *out) {
    if (!out) return V3MF_EARG;
    int rc = obj_call(q, ref);
    *out = rc ? (V3MF_ObjectRef){0} : q->ref;
    return rc;
}

static int obj_player(V3MF_ObjectRef *out) {
    return obj_get(&(ObjRequest){.op=OBJ_PLAYER}, NULL, out);
}

static int obj_resolve(const V3MF_ScriptScope *scope, V3MF_ObjectRef *out) {
    if (!scope) {
        if (out) *out = (V3MF_ObjectRef){0};
        return V3MF_EARG;
    }
    return obj_get(&(ObjRequest){.op=OBJ_RESOLVE,.ref.scope=*scope}, NULL, out);
}

static int obj_next(uint16_t type, uint32_t *cursor, V3MF_ObjectRef *out) {
    if (!cursor) {
        if (out) *out = (V3MF_ObjectRef){0};
        return V3MF_EARG;
    }
    ObjRequest q = {.op=OBJ_NEXT,.ref.scope.type=type,.row=*cursor};
    int rc = obj_get(&q, NULL, out);
    if (!rc || rc == V3MF_ENOTFOUND) *cursor = q.row;
    return rc;
}

static int obj_count(const V3MF_ObjectRef *ref, uint32_t *count) {
    if (!count) return V3MF_EARG;
    ObjRequest q = {.op=OBJ_COUNT};
    int rc = ref ? obj_call(&q, ref) : V3MF_EARG;
    *count = rc ? 0 : q.row;
    return rc;
}

static int obj_state(const V3MF_ObjectRef *country, uint32_t row, V3MF_ObjectRef *out) {
    return obj_get(&(ObjRequest){.op=OBJ_AT,.row=row}, country, out);
}

static int obj_owner(const V3MF_ObjectRef *state, V3MF_ObjectRef *out) {
    return obj_get(&(ObjRequest){.op=OBJ_COUNTRY}, state, out);
}

static int obj_read(const V3MF_ObjectRef *ref, const char *expr, char *out, size_t cap) {
    if (!out || !cap) return V3MF_EARG;
    *out = 0;
    if (!ref || !expr) return V3MF_EARG;
    ObjRequest q = {.op=OBJ_READ,.expr=expr,.text=out,.capacity=cap};
    int rc = obj_call(&q, ref);
    if (rc) *out = 0;
    return rc;
}

static int obj_script(const V3MF_ObjectRef *ref, const char *text, int *result, char *err, size_t cap) {
    if (err && cap) *err = 0;
    if (result) *result = 0;
    if (!ref || !text) return V3MF_EARG;
    ObjRequest q = {.op=OBJ_SCRIPT};
    int rc = obj_call(&q, ref);
    if (rc) return rc;
    /* Interface access must be released before the engine parses or runs
     * a script. Only the checked type and full ID cross that boundary. */
    return objects.script(&q.ref.scope, text, result, err, cap);
}

static int obj_eval(const V3MF_ObjectRef *ref, const char *text, int *result, char *err, size_t cap) {
    if (!result) {
        if (err && cap) *err = 0;
        return V3MF_EARG;
    }
    return obj_script(ref, text, result, err, cap);
}

static int obj_effect(const V3MF_ObjectRef *ref, const char *text, char *err, size_t cap) {
    return obj_script(ref, text, NULL, err, cap);
}

const V3MF_Objects *v3mf_objects_service(void) {
    static const V3MF_Objects service = {
        sizeof(V3MF_Objects), V3MF_OBJECTS_VERSION, obj_player, obj_resolve, obj_next,
        obj_count, obj_state, obj_owner, obj_read, obj_eval, obj_effect
    };
    return objects.image && v3mf_data_service() ? &service : NULL;
}

void v3mf_objects_start(const V3MF_API *api, ObjectLifetime lifetime, ObjectScript script) {
    if (!lifetime || !script || api->load_mode() == V3MF_MODE_OFFLINE_TESTKIT || !obj_layout(api)) {
        api->log(V3MF_LOG_WARN, "objects", "unverified object database layout, service unavailable");
        return;
    }
    objects.lifetime = lifetime;
    objects.script = script;
    objects.image = (const uint8_t *)api->image_base();
}
