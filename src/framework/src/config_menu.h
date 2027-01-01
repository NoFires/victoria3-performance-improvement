/* SPDX-License-Identifier: MIT
 * A fixed number of bindings covers arbitrarily many pages. All access is
 * through the GUI main-thread guard. Only the frame pump writes files.
 */
#ifndef V3MF_CONFIG_MENU_H
#define V3MF_CONFIG_MENU_H

#define CFG_BINDINGS(X) \
    X(Open,A,1) X(Cancel,A,1) X(Apply,A,1) X(Defaults,A,1) X(Toggle,A,1) \
    X(Back,A,1) X(Forward,A,1) X(Up,A,1) X(Down,A,1) X(Custom,A,1) X(Dismiss,A,1) \
    X(Visible,B,1) X(Details,B,1) X(More,B,1) X(Extra,B,1) X(List,B,1) X(Editable,B,1) \
    X(Title,T,1) X(Author,T,1) X(Info,T,1) X(Deps,T,1) X(Status,T,1) X(Load,T,1) \
    X(Enabled,T,1) X(Index,T,1) X(Pages,T,1) X(Tabs,T,1) X(Empty,B,1) \
    X(Name,T,4) X(Pick,A,4) X(Exists,B,4) X(Label,T,4) X(Row,B,4) X(Restart,B,4) \
    X(Number,B,4) X(Value,T,4) X(Word,T,4) X(Plus,A,4) X(Minus,A,4) X(Edit,A,4) \
    X(Choice,T,8) X(Select,A,8) X(Available,B,8)
#define CFG_ENUM(name,type,n) UI_##name,
enum { CFG_BINDINGS(CFG_ENUM) UI_END };
#undef CFG_ENUM

static CfgPlugin *cfg_current(void) {
    return cfg.ui.selected >= 0 && cfg.ui.selected < cfg.count ? cfg.plugins+cfg.ui.selected : NULL;
}
static CfgOption *cfg_row(CfgPlugin *p, int i) {
    int n = cfg.ui.offset + i;
    return p && !p->fault && n >= 0 && n < p->count ? p->options[n] : NULL;
}
static int cfg_more(CfgPlugin *p) {
    const V3MF_Content *content = v3mf_content_service();
    return p && !p->fault && p->page[0] && content && content->mounted(p->page) == 1;
}

static const char *cfg_status(void) {
    if (cfg.ui.pending) return "V3MF_CFG_WRITING";
    if (cfg.ui.status) return cfg.ui.status;
    return "V3MF_CFG_HINT";
}

static int cfg_changes(void) {
    int result = 0;
    for (int i = 0; i < cfg.count; ++i) {
        CfgPlugin *p = cfg.plugins+i;
        if (p->draft != p->saved) return 2;
        if (p->saved != p->initial) result = 1;
        for (int j = 0; j < p->count; ++j) {
            CfgOption *o = p->options[j];
            if (o->draft != o->saved) return 2;
            if (o->active != o->saved) result = 1;
        }
    }
    return result;
}

static void cfg_feedback(void) {
    int pending = cfg_changes();
    cfg.ui.status = pending == 2 ? "V3MF_CFG_DIRTY" : pending ? "V3MF_CFG_RESTARTING" : NULL;
}

/* Localize accepts literal keys. Passing another text getter into it can
 * fail every frame. Request a bounded per-page cache from the frame pump. */
static const char *cfg_translate(const char *key) {
    if (!cfg.ui.open || !strcmp(key, "V3MF_CFG_BLANK")) return "";
    for (unsigned i = 0; i < cfg.queued; ++i)
        if (!strcmp(cfg.labels[i].key, key)) return i < cfg.ready ? cfg.labels[i].label : "";
    if (cfg.queued == sizeof(cfg.labels)/sizeof(cfg.labels[0])) return key;
    strcpy(cfg.labels[cfg.queued++].key, key);
    return "";
}

static void cfg_action(void *user) {
    int id = (int)(uintptr_t)user / 8, i = (int)(uintptr_t)user % 8;
    if (cfg.ui.pending) return;
    if (id == UI_Open) {
        if (!cfg.ui.open) {
            cfg_discard();
            cfg.ui.open = 1;
            cfg.queued = cfg.ready = 0;
            cfg_feedback();
            cfg.api->log(V3MF_LOG_INFO, "config", "menu opened");
        }
        return;
    }
    if (!cfg.ui.open) return;
    if (id == UI_Cancel) {
        cfg_discard();
        cfg.ui.open = cfg.ui.custom = 0;
        cfg.ui.dropdown = NULL;
        cfg.api->log(V3MF_LOG_INFO, "config", "draft discarded");
        return;
    }
    CfgPlugin *p = cfg_current();
    if (!p) return;
    if (cfg.ui.dropdown) {
        CfgOption *list = cfg.ui.dropdown;
        if (id == UI_Select && !p->fault && i <= list->high) list->draft = i;
        cfg.ui.dropdown = NULL;
        cfg_feedback();
        return;
    }
    CfgOption *o = cfg_row(p, i);
    switch (id) {
    case UI_Apply: cfg.ui.pending = 1; return;
    case UI_Toggle: if (p->editable) p->draft = !p->draft; break;
    case UI_Defaults:
        if (!p->fault) for (int j = 0; j < p->count; ++j) p->options[j]->draft = p->options[j]->initial;
        break;
    case UI_Custom:
        cfg.ui.custom = !cfg.ui.custom && cfg_more(p);
        return;
    case UI_Back:
    case UI_Forward:
    case UI_Pick: {
        int n = cfg.ui.first+i;
        if (id == UI_Back) n = cfg.ui.first ? cfg.ui.first-CFG_ROWS : ((cfg.count-1)/CFG_ROWS)*CFG_ROWS;
        if (id == UI_Forward) n = cfg.ui.first+CFG_ROWS < cfg.count ? cfg.ui.first+CFG_ROWS : 0;
        if (n >= cfg.count) return;
        cfg.queued = cfg.ready = 0;
        cfg.ui.selected = n;
        cfg.ui.first = n/CFG_ROWS*CFG_ROWS;
        cfg.ui.offset = cfg.ui.custom = 0;
        return;
    }
    case UI_Up:
        cfg.queued = cfg.ready = 0;
        cfg.ui.offset = cfg.ui.offset ? cfg.ui.offset-CFG_ROWS : (p->count ? (p->count-1)/CFG_ROWS*CFG_ROWS : 0);
        return;
    case UI_Down:
        cfg.queued = cfg.ready = 0;
        cfg.ui.offset = cfg.ui.offset+CFG_ROWS < p->count ? cfg.ui.offset+CFG_ROWS : 0;
        return;
    case UI_Edit:
    case UI_Plus:
    case UI_Minus:
        if (!o || cfg.ui.custom) return;
        if (o->kind == V3MF_CONFIG_BOOL) o->draft = !o->draft;
        else if (id == UI_Edit && o->kind == V3MF_CONFIG_CHOICE) cfg.ui.dropdown = o;
        else if (id == UI_Plus && o->draft < o->high) o->draft += o->step;
        else if (id == UI_Minus && o->draft > o->low) o->draft -= o->step;
        break;
    default: return;
    }
    cfg_feedback();
}

static int cfg_check(void *user) {
    int id = (int)(uintptr_t)user / 8, i = (int)(uintptr_t)user % 8;
    CfgPlugin *p = cfg_current();
    CfgOption *o = cfg_row(p, i);
    switch (id) {
    case UI_Visible: return cfg.ui.open;
    case UI_Exists: return cfg.ui.first+i < cfg.count;
    case UI_Editable: return p && p->editable;
    case UI_Details: return p != NULL;
    case UI_Extra: return cfg.ui.custom && p && !p->fault;
    case UI_More: return cfg.ui.open && cfg_more(p);
    case UI_Empty: return !p || p->fault || !p->count;
    case UI_Available: return cfg.ui.dropdown && i <= cfg.ui.dropdown->high;
    case UI_List: return cfg.ui.dropdown != NULL;
    case UI_Row: return o != NULL;
    case UI_Restart: return o && (o->flags & V3MF_CONFIG_RESTART);
    case UI_Number: return o && o->kind == V3MF_CONFIG_NUMBER;
    default: return 0;
    }
}

static void cfg_text(char *out, size_t n, void *user) {
    int id = (int)(uintptr_t)user / 8, i = (int)(uintptr_t)user % 8;
    CfgPlugin *p = cfg_current();
    CfgOption *o = cfg_row(p, i);
    const char *s = "V3MF_CFG_BLANK";
    switch (id) {
    case UI_Status: s = cfg_status(); break;
    case UI_Title: s = p ? p->id : ""; break;
    case UI_Author:
        if (p) snprintf(out, n, "%s    %s", p->version, p->author);
        return;
    case UI_Info: s = p ? p->description : ""; break;
    case UI_Deps: s = p && p->dependencies[0] ? p->dependencies : "-"; break;
    case UI_Tabs: s = cfg.ui.custom ? "V3MF_CFG_NORMAL" : "V3MF_CFG_CUSTOM"; break;
    case UI_Enabled: s = p && p->draft ? "V3MF_CFG_ON" : "V3MF_CFG_OFF"; break;
    case UI_Load:
        if (p) s = p->fault ? "V3MF_CFG_FAULT" : p->owner ? "V3MF_CFG_ACTIVE" :
                   !strcmp(p->reason, "disabled") ? "V3MF_CFG_DISABLED" :
                   !strcmp(p->reason, "quarantined") ? "V3MF_CFG_QUARANTINED" :
                   (!strcmp(p->reason, "untrusted") || !strcmp(p->reason, "trust_changed") ||
                    !strcmp(p->reason, "trust_invalid")) ? "V3MF_CFG_UNTRUSTED" : "V3MF_CFG_SKIPPED";
        break;
    case UI_Name:
        if (cfg.ui.first+i < cfg.count) {
            CfgPlugin *entry = &cfg.plugins[cfg.ui.first+i];
            snprintf(out, n, "%s%s", entry == p ? ">  " : "", entry->id);
        }
        return;
    case UI_Index:
        snprintf(out, n, "%d / %ld", p ? cfg.ui.selected+1 : 0, cfg.count);
        return;
    case UI_Pages:
        if (p && p->count) snprintf(out, n, "%d / %d", cfg.ui.offset/CFG_ROWS+1, (p->count-1)/CFG_ROWS+1);
        return;
    case UI_Label: if (o) s = o->label; break;
    case UI_Value:
        if (o && o->kind == V3MF_CONFIG_NUMBER) {
            int64_t raw = o->draft, v = raw < 0 ? -raw : raw;
            const int scale[] = {1,10,100,1000};
            if (!o->decimals) snprintf(out, n, "%d", (int)o->draft);
            else snprintf(out, n, "%s%lld.%0*lld", raw < 0 ? "-" : "",
                          (long long)(v/scale[o->decimals]), (int)o->decimals,
                          (long long)(v%scale[o->decimals]));
        }
        return;
    case UI_Word:
        if (o && o->kind == V3MF_CONFIG_BOOL) s = o->draft ? "V3MF_CFG_ON" : "V3MF_CFG_OFF";
        if (o && o->kind == V3MF_CONFIG_CHOICE) s = o->choices[o->draft];
        break;
    case UI_Choice:
        if (cfg.ui.dropdown && i <= cfg.ui.dropdown->high) s = cfg.ui.dropdown->choices[i];
        break;
    default: return;
    }
    if (id != UI_Title && id != UI_Info && id != UI_Deps) s = cfg_translate(s);
    snprintf(out, n, "%s", s);
}

static int cfg_register_menu(void) {
#define CFG_ADD(name,type,n) {#name, #type[0], n, UI_##name},
    static const struct { const char *name; char type; int count, id; } entries[] = {
        CFG_BINDINGS(CFG_ADD)
    };
#undef CFG_ADD
    for (size_t j = 0; j < sizeof(entries)/sizeof(entries[0]); ++j) {
        char type = entries[j].type;
        for (int i = 0; i < entries[j].count; ++i) {
            char name[64];
            snprintf(name, sizeof(name), "V3MFSettings%s%s", entries[j].name,
                     entries[j].count == 1 ? "" : (char[]){(char)('0'+i),0});
            if (v3mf_gui_internal(name, type == 'A' ? cfg_action : NULL, type == 'B' ? cfg_check : NULL,
                                  type == 'T' ? cfg_text : NULL, (void *)(uintptr_t)(entries[j].id*8+i)))
                return 0;
        }
    }
    return 1;
}
#undef CFG_BINDINGS
#endif
