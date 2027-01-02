/* SPDX-License-Identifier: MIT
 * Main-thread, plugin-scoped configuration and menu transactions.
 */
#include "config.h"
#include "data.h"
#include "config_file.h"
#include "gui.h"
#include "startup.h"
#include "v3mf_services.h"
#include <errno.h>
#include <limits.h>

enum { CFG_PLUGINS = 128, CFG_ROWS = 4, CFG_PER_PLUGIN = 32, CFG_OPTIONS = 1024 };
typedef struct {
    char key[49], label[96], choices[V3MF_CONFIG_MAX_CHOICES][96];
    uint32_t kind, flags, decimals;
    int32_t initial, low, high, step;
    int32_t active, saved, draft;
} CfgOption;

typedef struct {
    HMODULE owner;
    char id[128], version[64], author[128], description[256], dependencies[384], section[128];
    char page[64], blocked_by[128];
    const char *failure;
    int count, editable, default_enabled, initial, saved, draft, notify;
    volatile LONG fault;
    CfgOption *options[CFG_PER_PLUGIN];
} CfgPlugin;

static struct {
    const V3MF_API *api;
    ConfigCaller caller;
    ConfigNotify notify;
    ConfigBusy busy;
    CfgFile file;
    DWORD thread;
    int accepting, menu, used, notifying, notifications;
    volatile LONG count;
    struct { char key[96], label[512]; } labels[96];
    unsigned queued, ready;
    CfgPlugin plugins[CFG_PLUGINS];
    CfgOption options[CFG_OPTIONS];
    struct {
        int open, selected, first, offset, pending, custom;
        CfgOption *dropdown;
        const char *status;
    } ui;
} cfg;

static int cfg_token(const char *s, size_t max, int dots) {
    if (!s || !s[0]) return 0;
    for (size_t i = 0; s[i]; ++i) {
        char c = s[i];
        if (i >= max || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || (dots && c == '.'))) return 0;
    }
    return 1;
}

static CfgPlugin *cfg_owner(void) {
    if (!cfg.api || GetCurrentThreadId() != cfg.thread) return NULL;
    HMODULE owner = cfg.caller();
    if (!owner) return NULL;
    for (int i = 0; i < cfg.count; ++i)
        if (cfg.plugins[i].owner == owner && !cfg.plugins[i].fault) return cfg.plugins+i;
    return NULL;
}

static CfgOption *cfg_find(CfgPlugin *p, const char *key) {
    if (!p || !key) return NULL;
    for (int i = 0; i < p->count; ++i)
        if (v3mf_ascii_ieq(p->options[i]->key, key)) return p->options[i];
    return NULL;
}

static int cfg_valid(const CfgOption *o, int32_t v) {
    return v >= o->low && v <= o->high && ((int64_t)v-o->low) % o->step == 0;
}

static int cfg_define(const V3MF_Option *def) {
    CfgPlugin *p = cfg_owner();
    if (!p || !p->section[0]) return V3MF_EPERM;
    if (!cfg.accepting) return V3MF_EBUSY;
    if (!def || def->struct_size < sizeof(*def) || (def->flags & ~V3MF_CONFIG_RESTART) ||
        !cfg_token(def->key, 48, 0) || !cfg_token(def->label, 95, 1)) return V3MF_EARG;
    if (cfg_find(p, def->key)) return V3MF_EEXIST;
    if (cfg.used == CFG_OPTIONS || p->count == CFG_PER_PLUGIN) return V3MF_EQUOTA;
    CfgOption item = {.kind=def->kind, .flags=def->flags, .initial=def->initial, .step=1};
    switch (item.kind) {
    case V3MF_CONFIG_BOOL:
        item.high = 1;
        break;
    case V3MF_CONFIG_NUMBER:
        if (def->decimals > 3 || def->minimum >= def->maximum || def->step <= 0) return V3MF_EARG;
        item.low = def->minimum;
        item.high = def->maximum;
        item.step = def->step;
        item.decimals = def->decimals;
        if (!cfg_valid(&item, item.high)) return V3MF_EARG;
        break;
    case V3MF_CONFIG_CHOICE:
        if (!def->choices || def->count < 2 || def->count > V3MF_CONFIG_MAX_CHOICES) return V3MF_EARG;
        item.high = (int32_t)def->count-1;
        for (uint32_t i = 0; i < def->count; ++i) {
            if (!cfg_token(def->choices[i], 95, 1)) return V3MF_EARG;
            strcpy(item.choices[i], def->choices[i]);
        }
        break;
    default: return V3MF_EARG;
    }
    if (!cfg_valid(&item, item.initial)) return V3MF_EARG;
    strcpy(item.key, def->key);
    strcpy(item.label, def->label);
    char text[512];
    int32_t v = item.initial;
    if (v3mf_ini_get_str(cfg.file.text, cfg.file.length, p->section, item.key, text, sizeof(text), NULL)) {
        char *end;
        errno = 0;
        long x = strtol(text, &end, 10);
        if (!errno && *text && !*end && strlen(text) < 511 && cfg_valid(&item, (int32_t)x)) v = (int32_t)x;
        else cfg.api->log(V3MF_LOG_WARN, "config", "%s.%s invalid, using default", p->id, item.key);
    }
    item.active = item.saved = item.draft = v;
    cfg.options[cfg.used] = item;
    p->options[p->count++] = &cfg.options[cfg.used++];
    return V3MF_OK;
}

static int cfg_read(const char *key, int32_t *value, int saved) {
    if (!value || !key) return V3MF_EARG;
    CfgPlugin *p = cfg_owner();
    if (!p) return V3MF_EPERM;
    CfgOption *o = cfg_find(p, key);
    if (!o) return V3MF_ENOTFOUND;
    *value = saved ? o->saved : o->active;
    return V3MF_OK;
}
static int cfg_get(const char *key, int32_t *v) { return cfg_read(key, v, 0); }
static int cfg_get_saved(const char *key, int32_t *v) { return cfg_read(key, v, 1); }

/* The manager supports both [plugins] id=0 and the disabled list. Preserve
 * all other list entries when an explicitly disabled DLL is turned back on. */
static int cfg_listed(CfgFile *file, const char *id, int remove) {
    char buf[512], result[512] = {0};
    if (!v3mf_ini_get_str(file->text, file->length, "plugins", "disabled", buf, sizeof(buf), NULL)) return 0;
    size_t used = 0;
    int found = 0;
    for (const char *s = buf; *s;) {
        s += strspn(s, ",; \t");
        size_t n = strcspn(s, ",; \t");
        if (!n) break;
        if (v3mf_ascii_ieq_n(s, n, id, strlen(id))) found = 1;
        else if (remove) {
            if (used) result[used++] = ',';
            memcpy(result+used, s, n);
            used += n;
        }
        s += n;
    }
    if (remove && found && (strlen(buf) == sizeof(buf)-1 || !cfg_edit(file, "plugins", "disabled", result)))
        return -1;
    return found;
}

static int cfg_enabled_default(CfgFile *f, const char *id, int default_enabled) {
    return !cfg_listed(f, id, 0) &&
           v3mf_ini_get_bool(f->text, f->length, "plugins", id, default_enabled ? 1 : 0);
}

static void cfg_discard(void) {
    for (int i = 0; i < cfg.count; ++i) {
        CfgPlugin *p = cfg.plugins+i;
        p->draft = p->saved;
        for (int j = 0; j < p->count; ++j) p->options[j]->draft = p->options[j]->saved;
    }
}

static int cfg_commit(void) {
    CfgFile next = {0};
    if (!cfg_clone(&next, cfg.file.text, cfg.file.length)) return V3MF_CONFIG_EIO;
    int changed = 0, rc = V3MF_CONFIG_EIO;
    for (int i = 0; i < cfg.count; ++i) {
        CfgPlugin *p = cfg.plugins+i;
        if (p->draft != p->saved) {
            if (!p->editable || (p->draft && cfg_listed(&next, p->id, 1) < 0) ||
                !cfg_edit(&next, "plugins", p->id, p->draft ? "1" : "0") ||
                cfg_enabled_default(&next, p->id, p->default_enabled) != p->draft) goto failed;
            changed = 1;
        }
        for (int j = 0; j < p->count; ++j) {
            CfgOption *o = p->options[j];
            if (o->draft == o->saved) continue;
            char value[32], check[32];
            snprintf(value, sizeof(value), "%d", (int)o->draft);
            if (p->fault || !cfg_valid(o, o->draft) || !cfg_edit(&next, p->section, o->key, value) ||
                !v3mf_ini_get_str(next.text, next.length, p->section, o->key, check, sizeof(check), NULL) ||
                strcmp(value, check)) goto failed;
            changed = 1;
        }
    }
    if (!changed) { free(next.text); return V3MF_OK; }
    rc = cfg_store(cfg.api->framework_dir_w(), &cfg.file, &next);
    if (rc) goto failed;
    free(cfg.file.text);
    cfg.file = next;
    for (int i = 0; i < cfg.count; ++i) {
        CfgPlugin *p = cfg.plugins+i;
        p->saved = p->draft;
        for (int j = 0; j < p->count; ++j) {
            CfgOption *o = p->options[j];
            o->saved = o->draft;
            if (!(o->flags & V3MF_CONFIG_RESTART) && o->active != o->saved) {
                o->active = o->saved;
                p->notify = cfg.notifications = 1;
            }
        }
    }
    return V3MF_OK;
failed:
    free(next.text);
    return rc;
}

static int cfg_write(const char *key, int32_t value, int reset) {
    CfgPlugin *p = cfg_owner();
    if (!p) return V3MF_EPERM;
    if (cfg.accepting || cfg.notifying || cfg.ui.open || cfg.busy()) return V3MF_EBUSY;
    CfgOption *o = cfg_find(p, key);
    if (!o) return V3MF_ENOTFOUND;
    if (reset) value = o->initial;
    if (!cfg_valid(o, value)) return V3MF_EARG;
    o->draft = value;
    int rc = cfg_commit();
    if (rc) o->draft = o->saved;
    return rc;
}
static int cfg_set(const char *key, int32_t v) { return cfg_write(key, v, 0); }
static int cfg_reset(const char *key) { return cfg_write(key, 0, 1); }

static int cfg_page(const char *pack, const char *widget) {
    CfgPlugin *p = cfg_owner();
    if (!p || !cfg.menu) return V3MF_EPERM;
    if (p->page[0]) return V3MF_EEXIST;
    int rc = v3mf_gui_page(pack, widget);
    if (!rc) strcpy(p->page, pack);
    return rc;
}

static int cfg_page_active(void) {
    CfgPlugin *p = cfg_owner();
    return p && cfg.ui.open && cfg.ui.custom && p == &cfg.plugins[cfg.ui.selected] && p->page[0];
}

#include "config_menu.h"

const V3MF_Config *v3mf_config_service(void) {
    static const V3MF_Config service = {
        sizeof(V3MF_Config), V3MF_CONFIG_VERSION, cfg_define, cfg_get, cfg_get_saved,
        cfg_set, cfg_reset, cfg_page, cfg_page_active
    };
    return cfg_owner() ? &service : NULL;
}

int v3mf_config_menu_enabled(const char *ini, size_t length, int third_party) {
    return third_party && v3mf_ini_get_bool(ini, length, "config", "enabled", 1) &&
           v3mf_ini_get_bool(ini, length, "config", "menu", 1) &&
           v3mf_ini_get_bool(ini, length, "gui", "enabled", 1) &&
           v3mf_ini_get_bool(ini, length, "content", "enabled", 1);
}

void v3mf_config_start(const V3MF_API *api, ConfigCaller caller, ConfigNotify notify, ConfigBusy busy,
                       const char *ini, size_t length, int third_party) {
    if (!v3mf_ini_get_bool(ini, length, "config", "enabled", third_party)) return;
    if (!cfg_clone(&cfg.file, ini, length)) {
        api->log(V3MF_LOG_WARN, "config", "cannot read framework.ini, settings unavailable");
        return;
    }
    cfg.api = api;
    cfg.thread = api->main_thread_id();
    cfg.caller = caller;
    cfg.notify = notify;
    cfg.busy = busy;
    cfg.accepting = 1;
    if (v3mf_config_menu_enabled(ini, length, third_party)) {
        cfg.menu = v3mf_content_service() && v3mf_gui_service() && cfg_register_menu();
        if (!cfg.menu) api->log(V3MF_LOG_WARN, "config", "menu unavailable, check gui and content");
    }
}

static void cfg_failure(CfgPlugin *p, const char *reason, const char *blocked_by) {
    static const struct { const char *reason, *label; } failures[] = {
        {"disabled", "V3MF_CFG_DISABLED"},
        {"missing_dependency", "V3MF_CFG_MISSING"},
        {"dependency_failed", "V3MF_CFG_BLOCKED"},
        {"dependency_limit", "V3MF_CFG_LIMIT"},
        {"cycle", "V3MF_CFG_CYCLE"},
        {"api_version", "V3MF_CFG_API"},
        {"build", "V3MF_CFG_BUILD"},
        {"load_library", "V3MF_CFG_DLL"},
        {"init", "V3MF_CFG_INIT"},
        {"exception", "V3MF_CFG_FAULT"},
        {"crash_guard", "V3MF_CFG_CRASH"},
        {"guard_unavailable", "V3MF_CFG_GUARD"},
        {"quarantined", "V3MF_CFG_QUARANTINED"},
        {"untrusted", "V3MF_CFG_UNTRUSTED"},
        {"trust_changed", "V3MF_CFG_CHANGED"},
        {"trust_invalid", "V3MF_CFG_INVALID"},
        {"gfx_not_granted", "V3MF_CFG_GFX"},
        {"bundle_mismatch", "V3MF_CFG_BUNDLE"},
        {"framework_disabled", "V3MF_CFG_FW_OFF"},
        {"invalid_capabilities", "V3MF_CFG_BAD_CAPS"},
        {"unknown_build", "V3MF_CFG_NO_BUILD"}
    };
    if (!reason || !*reason) return;
    p->failure = "V3MF_CFG_SKIPPED";
    for (size_t i = 0; i < sizeof(failures)/sizeof(*failures); ++i)
        if (!strcmp(reason, failures[i].reason)) { p->failure = failures[i].label; break; }
    snprintf(p->blocked_by, sizeof(p->blocked_by), "%s", blocked_by ? blocked_by : "");
    if (p->owner) InterlockedExchange(&p->fault, 1);
}

/* Initialization may fail after the plugin registered settings. Update the
 * original entry before publication and hide callbacks from faulted owners. */
void v3mf_config_status(const char *id, const char *reason, const char *blocked_by) {
    if (!cfg.accepting || !id || !reason || !*reason) return;
    for (int i = 0; i < cfg.count; ++i)
        if (v3mf_ascii_ieq(id, cfg.plugins[i].id)) {
            cfg_failure(&cfg.plugins[i], reason, blocked_by);
            return;
        }
}

void v3mf_config_track(HMODULE owner, const char *id, const char *version, const char *author,
                       const char *description, const char (*deps)[128], int count, const char *reason,
                       const char *blocked_by) {
    if (!cfg.accepting || cfg.count == CFG_PLUGINS) return;
    CfgPlugin *p = &cfg.plugins[cfg.count];
    p->owner = owner;
    snprintf(p->id, sizeof(p->id), "%s", id);
    snprintf(p->version, sizeof(p->version), "%s", version);
    snprintf(p->author, sizeof(p->author), "%s", author);
    snprintf(p->description, sizeof(p->description), "%s", description);
    cfg_failure(p, reason, blocked_by);
    for (int i = 0; i < count; ++i) {
        size_t used = strlen(p->dependencies);
        snprintf(p->dependencies+used, sizeof(p->dependencies)-used, "%s%s", i ? ", " : "", deps[i]);
    }
    p->editable = cfg_token(id, 127, 1) && !v3mf_ascii_ieq(id, "disabled");
    if (p->editable && strlen(id) < sizeof(p->section)-4)
        snprintf(p->section, sizeof(p->section), "cfg.%s", id);
    p->default_enabled = 1;
    p->initial = p->saved = p->draft = cfg_enabled_default(&cfg.file, id, p->default_enabled);
    InterlockedIncrement(&cfg.count);
}

void v3mf_config_set_default(const char *id, int default_enabled) {
    if (!cfg.accepting || !id || !*id) return;
    for (int i = 0; i < cfg.count; ++i) {
        if (v3mf_ascii_ieq(id, cfg.plugins[i].id)) {
            CfgPlugin *p = &cfg.plugins[i];
            p->default_enabled = default_enabled ? 1 : 0;
            p->initial = p->saved = p->draft = cfg_enabled_default(&cfg.file, p->id, p->default_enabled);
            return;
        }
    }
}

void v3mf_config_disable(HMODULE owner) {
    if (!owner) return;
    LONG count = InterlockedCompareExchange(&cfg.count, 0, 0);
    for (LONG i = 0; i < count; ++i)
        if (cfg.plugins[i].owner == owner) InterlockedExchange(&cfg.plugins[i].fault, 1);
}

void v3mf_config_publish(void) {
    if (!cfg.api) return;
    cfg.accepting = 0;
    if (cfg.menu && v3mf_gui_settings()) {
        cfg.menu = 0;
        cfg.api->log(V3MF_LOG_WARN, "config", "settings pack missing or registration incomplete");
    }
    cfg.api->log(V3MF_LOG_INFO, "config", "plugins=%ld options=%d menu=%d", cfg.count, cfg.used, cfg.menu);
}

void v3mf_config_frame(void) {
    if (!cfg.api || (!cfg.ui.pending && !cfg.notifications && cfg.queued == cfg.ready) || cfg.notifying ||
        GetCurrentThreadId() != cfg.thread || cfg.busy()) return;
    int dirty = 0;
    while (cfg.ready < cfg.queued) {
        unsigned i = cfg.ready++;
        char *label = cfg.labels[i].label;
        const char *key = cfg.labels[i].key;
        int rc = v3mf_localize_key(key, label, sizeof(cfg.labels[i].label));
        if (rc || !label[0]) {
            strcpy(label, key);
            cfg.api->log(V3MF_LOG_WARN, "config", "localization fallback %s rc=%d", key, rc);
        }
        dirty = 1;
    }
    if (cfg.ui.pending) {
        int rc = cfg_commit();
        cfg.ui.pending = 0;
        cfg.ui.status = rc == V3MF_CONFIG_ECONFLICT ? "V3MF_CFG_CONFLICT" :
                         rc ? "V3MF_CFG_ERROR" : cfg_changes() ? "V3MF_CFG_RESTARTING" : "V3MF_CFG_SAVED";
        cfg.api->log(rc ? V3MF_LOG_WARN : V3MF_LOG_INFO, "config", "apply rc=%d", rc);
        dirty = 1;
    }
    if (dirty) {
        const V3PerfGuiV1 *gui = v3perf_gui_get(cfg.api);
        if (gui) gui->mark_gui_dirty();
    }
    if (!cfg.notifications) return;
    cfg.notifying = 1;
    cfg.notifications = 0;
    for (int i = 0; i < cfg.count; ++i) {
        CfgPlugin *p = cfg.plugins+i;
        if (!p->notify) continue;
        p->notify = 0;
        if (p->owner && !p->fault) cfg.notify(p->owner);
    }
    cfg.notifying = 0;
}
