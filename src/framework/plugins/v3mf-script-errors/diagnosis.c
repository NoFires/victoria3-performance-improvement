/* SPDX-License-Identifier: MIT */
#include "errors.h"
#include "v3mf_script.h"
#include <stdlib.h>

typedef struct {
    const char *phrase, *code, *hint;
} Rule;
static const Rule rules[] = {
    {"duplicate localization key","duplicate_localization_key",
     "同一键重复定义。核对两个文件中的语言段和键名，检查是否需要移除重复项或使用覆盖目录。"},
    {"invalid scope","invalid_scope",
     "此操作可能不支持当前作用域。核对调用者、作用域切换和目标类型，确认目标仍存在。"},
    {"event target","event_target",
     "核对事件目标的定义和引用是否同名，确认每条执行分支都先设置目标，再使用它。"},
    {"unknown trigger","unknown_trigger",
     "未识别条件。核对拼写、游戏版本和 scripted_triggers 定义，确认条件写在允许条件的区块。"},
    {"unknown effect","unknown_effect",
     "未识别效果。核对拼写及 scripted_effects 定义，检查是否误把条件写成效果。"},
    {"unexpected token","unexpected_token",
     "解析器在此处遇到意外符号。先看上一行的等号、引号和花括号，再检查当前区块。"},
    {"could not open file","cannot_open_file",
     "文件未能打开。核对相对路径、文件后缀和依赖 Mod，检查文件是否被替换或移走。"},
    {"duplicate definition","duplicate_definition",
     "同一对象有多处定义。检查标识符和加载顺序，确认补丁是否仍对应当前版本。"},
    {"script system error!","script_system_error",
     "脚本执行失败。先读 Error 行，再从 Script location 回溯调用链和传入的作用域。"}
};

static const Rule *rule_for(const SeEntry *entry) {
    for (size_t i=0; i<sizeof(rules)/sizeof(*rules); ++i) {
        size_t n = strlen(rules[i].phrase);
        for (const char *p=entry->text; *p; ++p)
            if (!_strnicmp(p,rules[i].phrase,n)) return &rules[i];
    }
    return NULL;
}

const char *se_reason(const SeEntry *entry) {
    const Rule *r = rule_for(entry);
    return r ? r->code : "other";
}

const char *se_advice(const SeEntry *entry, SeKind kind) {
    const Rule *r = rule_for(entry);
    if (r && (kind != SE_SCOPE || strcmp(r->code,"script_system_error"))) return r->hint;
    static const char *const hints[SE_KINDS] = {
        "从报错位置逐层检查调用链、参数类型及依赖脚本是否已加载。",
        "核对条件参数、适用的作用域和比较运算符。",
        "核对效果参数及目标类型，检查效果是否位于可执行区块。",
        "检查切换前后的作用域类型，确认目标存在且适用于当前条件或效果。",
        "从目标行向前检查引号、括号和等号是否成对或缺失。",
        "核对对象标识符、定义文件及其依赖，检查是否有同名定义。",
        "检查控件的数据上下文、绑定函数和对应界面文件是否来自同一版本。",
        "核对语言段、键名、引号和文件编码，再检查同名键。",
        "核对资源路径、扩展名和提供资源的 Mod 是否已启用。",
        "先定位同一时间附近的首条错误，再对照相关 Mod 的启用顺序复现。"
    };
    return hints[kind];
}

/* Only explicit object IDs, never generic numbers, paths, console strings,
 * country tags or the C++ line number. Ambiguous hints go to the overview. */
static int parse_number(const char *s, uint32_t *out, const char **end) {
    s += strspn(s," \t");
    if (*s != '=' && *s != ':') return 0;
    ++s;
    s += strspn(s," \t");
    if (*s < '0' || *s > '9') return 0;
    char *tail;
    unsigned long long x = strtoull(s, &tail, !_strnicmp(s,"0x",2) ? 16 : 10);
    if (x >= UINT32_MAX || !strchr(" \t\r\n,;)]}", *tail)) return 0;
    *out = (uint32_t)x;
    *end = tail;
    return 1;
}

const char *se_object(const char *text, uint32_t *type, uint32_t *id) {
    static const struct { const char *key; uint32_t code; } types[] = {
        {"country",V3MF_SCRIPT_COUNTRY}, {"state",V3MF_SCRIPT_STATE},
        {"building",V3MF_SCRIPT_BUILDING}, {"market",V3MF_SCRIPT_MARKET},
        {"character",V3MF_SCRIPT_CHARACTER}, {"interest_group",V3MF_SCRIPT_INTEREST_GROUP},
        {"pop",V3MF_SCRIPT_POP}
    };
    const char *found = NULL;
    uint32_t actual = 0, value = 0;
    *type = *id = 0;
    for (const char *p=text; *p; ++p) {
        if (p != text && !strchr(" \t\n([{,",p[-1])) continue;
        const char *q = p;
        uint32_t scope = 0;
        int numeric = !_strnicmp(p,"scope",5) && parse_number(p+5,&scope,&q);
        for (size_t i=0; i<sizeof(types)/sizeof(*types); ++i) {
            size_t n = strlen(types[i].key);
            if (numeric ? scope != types[i].code : _strnicmp(p,types[i].key,n) != 0) continue;
            const char *after = numeric ? q : p+n;
            if (!*after || !strchr("_ \t",*after)) continue;
            after += strspn(after,"_ \t");
            uint32_t number;
            if (_strnicmp(after,"id",2) || !parse_number(after+2,&number,&q)) continue;
            if (found && (actual != types[i].code || value != number)) return NULL;
            found = types[i].key;
            actual = types[i].code;
            value = number;
        }
    }
    *type = actual;
    *id = value;
    return found;
}
