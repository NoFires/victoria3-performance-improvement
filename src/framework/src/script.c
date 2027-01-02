/* SPDX-License-Identifier: MIT
 * Optional v3mf.script.v1 service. The game owns the script entries it accepts.
 * Their names and private vtables outlive every plugin callback, including faults.
 */
#include "script_engine.h"

enum { SC_MAX_KEYS = 128, SC_PER_PLUGIN = 32 };
typedef struct {
    char name[V3MF_SCRIPT_MAX_NAME + 1];
    HMODULE owner;
    void *user;
    v3mf_script_effect_fn effect;
    v3mf_script_trigger_fn trigger;
    uint32_t token;
    volatile LONG published, disabled;
} ScKeyword;

static struct {
    const V3MF_API *api;
    ScriptOwner caller;
    ScriptSwap swap;
    ScriptFault fault;
    ScEngine engine;
    ScKeyword keys[SC_MAX_KEYS];
    volatile LONG count, features, running;
    volatile LONG callback_depth; /* main-thread callbacks only */
} sc;

static uint32_t sc_features(void) {
    return (uint32_t)InterlockedCompareExchange(&sc.features, 0, 0);
}

static int sc_registered(const char *name) {
    if (!name) return 0;
    for (LONG i = 0; i < sc.count; ++i) {
        ScKeyword *k = &sc.keys[i];
        if (k->published && !k->disabled && !strcmp(k->name, name)) return 1;
    }
    return 0;
}

int v3mf_script_busy(void) { return sc.callback_depth || sc.running; }

void v3mf_script_disable(HMODULE owner) {
    if (!owner) return;
    LONG count = InterlockedCompareExchange(&sc.count, 0, 0);
    for (LONG i = 0; i < count; ++i)
        if (sc.keys[i].owner == owner) InterlockedExchange(&sc.keys[i].disabled, 1);
}

static int sc_main_thread(void) {
    return GetCurrentThreadId() == sc.api->main_thread_id();
}

static int sc_queue(const char *name, v3mf_script_effect_fn effect, v3mf_script_trigger_fn trigger, void *user) {
    if (!sc_main_thread()) return V3MF_SCRIPT_ETHREAD;
    if (!(sc_features() & V3MF_SCRIPT_REGISTERING)) return V3MF_SCRIPT_ELATE;
    HMODULE owner = sc.caller();
    if (!owner) return V3MF_EPERM;
    if (!name || (!effect && !trigger) || strncmp(name, "v3mf_", 5) || !name[5]) return V3MF_EARG;
    size_t n = 5;
    while (name[n]) {
        char c = name[n++];
        if (n > V3MF_SCRIPT_MAX_NAME || !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return V3MF_EARG;
    }
    HMODULE module = NULL;
    LPCWSTR addr = effect ? (LPCWSTR)(void *)effect : (LPCWSTR)(void *)trigger;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            addr, &module) || module != owner) return V3MF_EPERM;
    int used = 0;
    for (LONG i = 0; i < sc.count; ++i) {
        ScKeyword *k = &sc.keys[i];
        if (k->disabled) continue;
        if (!strcmp(name, k->name)) return V3MF_EEXIST;
        used += k->owner == owner;
    }
    if (sc.count == SC_MAX_KEYS || used == SC_PER_PLUGIN) return V3MF_EQUOTA;
    ScKeyword *k = &sc.keys[sc.count];
    memcpy(k->name, name, n + 1);
    k->owner = owner;
    k->user = user;
    k->effect = effect;
    k->trigger = trigger;
    InterlockedIncrement(&sc.count);
    return V3MF_OK;
}

static int sc_register_effect(const char *name, v3mf_script_effect_fn cb, void *user) {
    return sc_queue(name, cb, NULL, user);
}

static int sc_register_trigger(const char *name, v3mf_script_trigger_fn cb, void *user) {
    return sc_queue(name, NULL, cb, user);
}

/* Preserve the game's factory, parsing, assignment and deleting destructors.
 * Only objects created through our own entries get private execution slots. */
static void *sc_create(ScEntry *entry, int trigger) {
    void *obj = sc.engine.create[trigger](entry);
    if (obj) *(void ***)obj = &sc.engine.objects[trigger][1];
    return obj;
}
static void *sc_effect_create(ScEntry *entry) { return sc_create(entry, 0); }
static void *sc_trigger_create(ScEntry *entry) { return sc_create(entry, 1); }

static int sc_dispatch(void *obj, const void *const *ctx, int trigger) {
    if (sc_multiplayer(&sc.engine)) return 0;
    uint32_t token;
    memcpy(&token, (const uint8_t *)obj + 8, sizeof(token));
    for (LONG i = 0; i < sc.count; ++i) {
        ScKeyword *k = &sc.keys[i];
        if (!k->published || k->disabled || k->token != token || !!k->trigger != trigger) continue;
        int main = sc_main_thread();
        if (main) ++sc.callback_depth;
        HMODULE previous = sc.swap(k->owner);
        volatile int value = 0;
        DWORD fault = 0;
        __try {
            V3MF_ScriptScope scope = {0};
            if (ctx && *ctx) {
                memcpy(&scope.type, *ctx, sizeof(scope.type));
                memcpy(&scope.id, (const uint8_t *)*ctx + 8, sizeof(scope.id));
            }
            const ScString *s = (const ScString *)((const uint8_t *)obj + (trigger ? 0x38 : 0x40));
            const char *arg = sc_chars(s);
            if (trigger) value = k->trigger(&scope, arg, k->user) != 0;
            else k->effect(&scope, arg, k->user);
        } __except (fault = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
            value = 0;
        }
        sc.swap(previous);
        if (main) --sc.callback_depth;
        if (fault && !InterlockedExchange(&k->disabled, 1)) {
            if (sc.fault) sc.fault(k->owner, fault, trigger ? "script_trigger" : "script_effect");
            sc.api->log(V3MF_LOG_ERROR, "script", "%s disabled after callback exception 0x%08lx", k->name, fault);
        }
        return value;
    }
    return 0;
}

static void sc_effect(void *obj, const void *const *ctx) { (void)sc_dispatch(obj, ctx, 0); }
static uint8_t sc_trigger(void *obj, const void *const *ctx) { return (uint8_t)sc_dispatch(obj, ctx, 1); }

static int sc_publish_one(ScKeyword *k) {
    ScEngine *e = &sc.engine;
    ScName name = {k->name, (uint32_t)strlen(k->name), 0};
    const int t = k->trigger != NULL;
    k->token = e->intern(*(void **)(e->base + SC_KEY_TABLE), &name);
    for (LONG i = 0; i < sc.count; ++i) {
        if (sc.keys[i].published && sc.keys[i].token == k->token) return 0;
    }
    ScEntry *entry = (ScEntry *)e->allocate(sizeof(*entry));
    if (!entry) return 0;
    *entry = (ScEntry){&e->entries[t][1], k->name, k->token, 0};
    e->add[t](k->token, entry);
    InterlockedExchange(&k->published, 1);
    return 1;
}

void v3mf_script_publish(void) {
    if (!(InterlockedAnd(&sc.features, ~(LONG)V3MF_SCRIPT_REGISTERING) & V3MF_SCRIPT_REGISTERING)) return;
    if (!sc_registration_open(&sc.engine)) {
        sc.api->log(V3MF_LOG_WARN, "script", "Registration window closed during plugin load");
        return;
    }
    for (LONG i = 0; i < sc.count; ++i) {
        ScKeyword *k = &sc.keys[i];
        if (k->disabled) continue;
        __try {
            if (sc_publish_one(k)) {
                InterlockedOr(&sc.features, V3MF_SCRIPT_REGISTERED);
                sc.api->log(V3MF_LOG_INFO, "script", "registered %s %s", k->trigger ? "trigger" : "effect", k->name);
            } else sc.api->log(V3MF_LOG_ERROR, "script", "cannot publish %s", k->name);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            sc.api->log(V3MF_LOG_ERROR, "script", "registration fault for %s, stopping", k->name);
            return;
        }
    }
}

static const char *sc_reason(int rc) {
    switch (rc) {
    case V3MF_SCRIPT_ETHREAD: return "main thread required";
    case V3MF_EPERM: return "script capability and active plugin callback required";
    case V3MF_SCRIPT_ESTATE: return "no settled game or no player country";
    case V3MF_SCRIPT_EMP: return "multiplayer is not supported";
    case V3MF_SCRIPT_EPARSE: return "script parser rejected input";
    case V3MF_SCRIPT_EFAULT: return "engine fault, runner disabled until restart";
    case V3MF_SCRIPT_EOFF: return "runner disabled";
    case V3MF_EBUSY: return "runner or random context busy";
    default: return "invalid argument";
    }
}

/* The game's effect reader accepts EOF in the middle of a block. Reject
 * truncated text before it can execute a prefix. Leave grammar to the game. */
static int sc_complete(const char *text, size_t len) {
    int braces = 0, quoted = 0;
    for (size_t i = 0; i < len; ++i) {
        char c = text[i];
        if (quoted && c == '\\') ++i;
        else if (c == '"') quoted = !quoted;
        else if (!quoted) {
            if (c == '#') {
                while (i < len && text[i] != '\n' && text[i] != '\r') ++i;
            } else if (c == '{') ++braces;
            else if (c == '}' && --braces < 0) return 0;
        }
    }
    return !quoted && braces == 0;
}

static int sc_run(const V3MF_ScriptScope *selected, const char *text, int *result, char *err, size_t n) {
    if (!sc_main_thread()) return V3MF_SCRIPT_ETHREAD;
    if (!sc.caller()) return V3MF_EPERM;
    if (!(sc_features() & V3MF_SCRIPT_RUNTIME)) return V3MF_SCRIPT_EOFF;
    size_t len = text ? strnlen(text, V3MF_SCRIPT_MAX_TEXT + 1) : 0;
    if (!len || len > V3MF_SCRIPT_MAX_TEXT) return V3MF_EARG;
    if (!sc_complete(text, len)) {
        if (err && n) snprintf(err, n, "unbalanced braces or quotes in script text");
        return V3MF_SCRIPT_EPARSE;
    }
    if (sc.callback_depth || InterlockedCompareExchange(&sc.running, 1, 0)) return V3MF_EBUSY;

    V3MF_ScriptScope root = {0};
    ScRandom record = {0};
    volatile int held = 0;
    int rc = V3MF_SCRIPT_EFAULT;
    DWORD code = 0;
    __try {
        rc = sc_country(&sc.engine, &root);
        if (!rc && selected) root = *selected;
        if (!rc) rc = sc_enter(&sc.engine, &record);
        if (!rc) {
            held = 1;
            rc = sc_execute(&sc.engine, &root, text, len, result, err, n);
        }
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        rc = V3MF_SCRIPT_EFAULT;
    }
    if (held && !sc_leave(&record)) rc = V3MF_SCRIPT_EFAULT;
    if (rc == V3MF_SCRIPT_EFAULT) {
        InterlockedAnd(&sc.features, ~(LONG)V3MF_SCRIPT_RUNTIME);
        sc.api->log(V3MF_LOG_ERROR, "script", "runner disabled after failure (0x%08lx)", code);
    }
    InterlockedExchange(&sc.running, 0);
    return rc;
}

static int sc_text(const V3MF_ScriptScope *selected, const char *text, int *result, int trigger,
                   char *err, size_t n) {
    if (err && n) *err = 0;
    int value = 0;
    int rc = trigger && !result ? V3MF_EARG : sc_run(selected, text, trigger ? &value : NULL, err, n);
    if (result) *result = rc ? 0 : value;
    if (rc && err && n && !*err) snprintf(err, n, "%s", sc_reason(rc));
    return rc;
}

static int sc_run_effect(const char *text, char *err, size_t n) {
    return sc_text(NULL, text, NULL, 0, err, n);
}

static int sc_eval_trigger(const char *text, int *result, char *err, size_t n) {
    return sc_text(NULL, text, result, 1, err, n);
}

int v3mf_script_at(const V3MF_ScriptScope *scope, const char *text, int *result, char *err, size_t n) {
    if (result) *result = 0;
    if (err && n) *err = 0;
    if (!scope) return V3MF_EARG;
    if (!sc.api || !sc.caller) return V3MF_SCRIPT_EOFF;
    return sc_text(scope, text, result, result != NULL, err, n);
}

const V3MF_Script *v3mf_script_service(void) {
    static const V3MF_Script service = {
        sizeof(V3MF_Script), V3MF_SCRIPT_VERSION, sc_features, sc_run_effect, sc_eval_trigger,
        sc_register_effect, sc_register_trigger, sc_registered
    };
    return sc.caller && sc.caller() ? &service : NULL;
}

void v3mf_script_start(const V3MF_API *api, ScriptOwner owner, ScriptSwap swap, ScriptFault fault) {
    if (api->load_mode() == V3MF_MODE_OFFLINE_TESTKIT || !sc_layout(api)) {
        api->log(V3MF_LOG_WARN, "script", "unsupported build or Script Runner signature mismatch");
        return;
    }
    sc.api = api;
    sc.swap = swap;
    sc.fault = fault;
    sc_bind(&sc.engine, (uint8_t *)api->image_base());
    sc.engine.entries[0][1 + 1] = (void *)sc_effect_create;
    sc.engine.entries[1][1 + 1] = (void *)sc_trigger_create;
    sc.engine.objects[0][1 + 22] = (void *)sc_effect;
    sc.engine.objects[1][1 + 24] = (void *)sc_trigger;
    sc.features = V3MF_SCRIPT_RUNTIME;
    if (sc_registration_open(&sc.engine)) sc.features |= V3MF_SCRIPT_REGISTERING;
    sc.caller = owner;
    api->log(V3MF_LOG_INFO, "script", "v1 ready, keyword registration %s",
             sc.features & V3MF_SCRIPT_REGISTERING ? "open" : "closed");
}
