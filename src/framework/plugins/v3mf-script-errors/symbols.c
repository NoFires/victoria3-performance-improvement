/* SPDX-License-Identifier: MIT
 * On-demand local definitions. No execution, expansion or persistent index.
 */
#include "symbols.h"
#include <stdlib.h>
#include <wchar.h>

static const struct { const wchar_t *dir; const char *label; } folders[] = {
    {L"events","事件"}, {L"common\\scripted_triggers","条件"},
    {L"common\\scripted_effects","效果"}, {L"common\\script_values","数值"},
    {L"common\\on_actions","动作"}, {L"common\\scripted_lists","列表"},
    {L"common\\scripted_modifiers","修正"}, {L"common\\scripted_guis","界面"},
    {L"common\\scripted_buttons","按钮"}, {L"common\\scripted_rules","规则"},
    {L"common\\scripted_progress_bars","进度条"}
};
enum { FOLDERS = sizeof(folders)/sizeof(*folders), MAX_PROBES = 65536, MAX_FILES = 16384 };

const char *se_symbol_kind(unsigned kind) { return kind < FOLDERS ? folders[kind].label : "符号"; }

static int identifier(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '.' || c == '-' || c == '@';
}

int se_query(char out[SE_TERM], const char *text) {
    *out = 0;
    if (!text) return 0;
    text += strspn(text," \t\r\n");
    size_t n = 0;
    while (identifier((unsigned char)text[n]) && n < SE_TERM) ++n;
    if (!n || n >= SE_TERM || text[n+strspn(text+n," \t\r\n")] || text[0]=='.' ||
        text[0]=='-' || strstr(text,"..")) return 0;
    memcpy(out,text,n);
    out[n] = 0;
    return 1;
}

/* Only invoked by the explicit "search clipboard" button. Reject anything
 * except one short identifier and keep rejected text out of state and logs. */
int se_clipboard_query(char out[SE_TERM]) {
    if (!OpenClipboard(NULL)) return 0;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    size_t cap = h ? GlobalSize(h)/sizeof(wchar_t) : 0;
    const wchar_t *s = cap ? (const wchar_t *)GlobalLock(h) : NULL;
    int ok = 0;
    if (s) {
        char text[SE_TERM+8];
        size_t i=0;
        while (i < cap && i < sizeof(text)-1 && s[i] && s[i] < 128) {
            text[i] = (char)s[i];
            ++i;
        }
        text[i] = 0;
        if (i < cap && !s[i]) ok = se_query(out,text);
        GlobalUnlock(h);
    }
    CloseClipboard();
    return ok;
}

int se_suggestion(char out[SE_TERM], const char *text) {
    static const char *const prefixes[] = {"unknown trigger","unknown effect","scripted_trigger",
        "scripted_effect","script_value","event id","event:"};
    for (const char *p=text; *p; ++p) {
        for (unsigned i=0; i<sizeof(prefixes)/sizeof(*prefixes); ++i) {
            size_t n = strlen(prefixes[i]);
            if (_strnicmp(p,prefixes[i],n)) continue;
            const char *a = p+n;
            a += strspn(a," \t:='\"[");
            const char *end = a;
            while (identifier((unsigned char)*end)) ++end;
            if (end>a && end-a < SE_TERM && *a!='.' && *a!='-') {
                memcpy(out,a,(size_t)(end-a));
                out[end-a] = 0;
                return 1;
            }
        }
    }
    *out = 0;
    return 0;
}

static int symbol_order(const void *x, const void *y) {
    const SeSymbol *a = x, *b = y;
    if (a->exact != b->exact) return b->exact-a->exact;
    int by_name = _stricmp(a->name,b->name);
    if (by_name) return by_name;
    if (a->root != b->root) return (int)b->root-(int)a->root;
    int by_file = strcmp(a->path,b->path);
    if (by_file) return by_file;
    return (int)a->line-(int)b->line;
}

static void remember(SeSearch *s, const char *path, const char *name, size_t len, unsigned line) {
    size_t n = strlen(s->query);
    if (!n || len >= SE_TERM || len < n || (len==9 && !_strnicmp(name,"namespace",9))) return;
    if (!s->kind && !memchr(name,'.',len)) return;
    size_t i = 0;
    while (i+n <= len && _strnicmp(name+i,s->query,n)) ++i;
    if (i+n > len) return;
    ++s->found;
    unsigned index = s->count;
    if (index == SE_RESULTS) {
        if (n != len) return;
        do { --index; } while (index && s->hits[index].exact);
        if (s->hits[index].exact) return;
    } else ++s->count;
    SeSymbol *h = &s->hits[index];
    memcpy(h->name,name,len);
    h->name[len] = 0;
    h->exact = n==len;
    strcpy(h->path,path);
    h->line = line;
    h->root = s->root;
    h->kind = s->kind;
}

/* Victoria 3 event IDs and named definitions are top-level assignments.
 * Quotes, escapes, comments and nested blocks must not create definitions. */
static void definitions(SeSearch *s, const char *path, const char *text) {
    const char *word = NULL;
    size_t length = 0;
    unsigned depth = 0, line = 1, at = 0;
    int quoted = 0, comment = 0;
    if (!strncmp(text,"\xef\xbb\xbf",3)) text += 3;
    while (*text) {
        unsigned char c = (unsigned char)*text++;
        if (c == '\n' || c == '\r') {
            if (c=='\r' && *text=='\n') ++text;
            ++line;
            comment = 0;
        } else if (comment) continue;
        else if (quoted) {
            if (c=='\\' && *text && *text!='\n' && *text!='\r') ++text;
            else if (c=='"') quoted = 0;
        } else if (c=='#') comment = 1;
        else if (c==' ' || c=='\t') continue;
        else if (c=='"') { quoted = 1; word = NULL; }
        else if (c=='{') { ++depth; word = NULL; }
        else if (c=='}') { if (depth) --depth; word = NULL; }
        else if (!depth && identifier(c)) {
            word = text-1;
            at = line;
            while (identifier((unsigned char)*text)) ++text;
            length = (size_t)(text-word);
        } else {
            if (word && c=='=' && *text!='=') remember(s,path,word,length,at);
            word = NULL;
        }
    }
}

static void search_file(SeSearch *s, const wchar_t *rel, const wchar_t *path) {
    char name[SE_PATH];
    if (!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,rel,-1,name,SE_PATH,NULL,NULL)) {
        ++s->skipped;
        return;
    }
    for (char *p=name; *p; ++p) if (*p=='\\') *p='/';
    if (!se_text_file(name) || !se_local_path(path,0)) { ++s->skipped; return; }
    HANDLE h = CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if (h==INVALID_HANDLE_VALUE) { ++s->skipped; return; }
    LARGE_INTEGER size;
    int valid = se_source_handle(h,path) && GetFileSizeEx(h,&size) && size.QuadPart >= 0 &&
                size.QuadPart <= SE_SCAN_LIMIT;
    if (valid && s->bytes+size.LowPart > 256u*1024u*1024u) { valid=0; s->limited=1; }
    char *text = valid ? malloc((size_t)size.LowPart+1) : NULL;
    DWORD got = 0;
    if (text) {
        valid = ReadFile(h,text,size.LowPart,&got,NULL) && got==size.LowPart;
        s->bytes += got;
    }
    CloseHandle(h);
    if (valid && text && !memchr(text,0,got) &&
        (!got || MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text,(int)got,NULL,0))) {
        text[got] = 0;
        definitions(s,name,text);
    } else ++s->skipped;
    free(text);
}

void se_search_cancel(SeSearch *s) {
    while (s->depth) FindClose(s->iter[--s->depth]);
    s->running = 0;
}

void se_search_start(SeSearch *s, const SeMods *mods, const char *query) {
    char term[SE_TERM];
    int valid = se_query(term,query);
    se_search_cancel(s);
    memset(s,0,sizeof(*s));
    if (!valid || !mods->count) return;
    strcpy(s->query,term);
    s->root = mods->count-1;
    s->running = 1;
}

static void next_folder(SeSearch *s) {
    if (++s->kind < FOLDERS) return;
    s->kind = 0;
    if (s->root) --s->root;
    else s->running = 0;
}

/* Iterate depth-first. File handles never survive a step. At most SE_DEPTH
 * directory cursors are kept while the search page is open. */
void se_search_step(SeSearch *s, const SeMods *mods) {
    uint64_t start = s->bytes;
    for (unsigned batch=0; s->running && batch<96 && s->bytes-start<512*1024; ++batch) {
        if (++s->probes > MAX_PROBES || s->files >= MAX_FILES || s->limited) {
            s->limited = 1;
            se_search_cancel(s);
            break;
        }
        const wchar_t *base = mods->roots[s->root].dir;
        wchar_t path[SE_PATH], rel[SE_PATH], pattern[SE_PATH];
        WIN32_FIND_DATAW item;
        if (!s->depth) {
            wcscpy(s->rel[0],folders[s->kind].dir);
            if (!se_join(path,base,s->rel[0]) || !se_local_path(path,0) ||
                !se_join(pattern,path,L"*")) { next_folder(s); continue; }
            s->iter[0] = FindFirstFileW(pattern,&item);
            if (s->iter[0]==INVALID_HANDLE_VALUE) { next_folder(s); continue; }
            ++s->depth;
        } else if (!FindNextFileW(s->iter[s->depth-1],&item)) {
            if (GetLastError()!=ERROR_NO_MORE_FILES) ++s->skipped;
            FindClose(s->iter[--s->depth]);
            if (!s->depth) next_folder(s);
            continue;
        }
        for (;;) {
            const wchar_t *leaf = item.cFileName;
            if (!wcscmp(leaf,L".") || !wcscmp(leaf,L"..")) break;
            if ((item.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !se_join(rel,s->rel[s->depth-1],leaf) || !se_join(path,base,rel)) { ++s->skipped; break; }
            if (!(item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                const wchar_t *ext = wcsrchr(leaf,L'.');
                if (ext && !_wcsicmp(ext,L".txt")) { ++s->files; search_file(s,rel,path); }
                break;
            }
            if (s->depth>=SE_DEPTH || !se_local_path(path,0) || !se_join(pattern,path,L"*")) {
                ++s->skipped;
                break;
            }
            HANDLE dir = FindFirstFileW(pattern,&item);
            if (dir==INVALID_HANDLE_VALUE) { ++s->skipped; break; }
            wcscpy(s->rel[s->depth],rel);
            s->iter[s->depth++] = dir;
        }
    }
    if (!s->running) qsort(s->hits,s->count,sizeof(s->hits[0]),symbol_order);
}
