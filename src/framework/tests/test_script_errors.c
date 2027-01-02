/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "script_errors_fixture.h"
#include "../plugins/v3mf-script-errors/error_parser.c"
#include "../plugins/v3mf-script-errors/log_reader.c"
#include "../plugins/v3mf-script-errors/mod_resolver.c"
#include "../plugins/v3mf-script-errors/source.c"
#include "../plugins/v3mf-script-errors/diagnosis.c"
#include "../plugins/v3mf-script-errors/baseline.c"
#include "../plugins/v3mf-script-errors/report.c"

static SeStore store;
static SeReader reader;
static wchar_t root[SE_PATH], logs[SE_PATH], active[SE_PATH], rotated[SE_PATH];
static const char event[] =
    "[12:34:56][jomini_script_system.cpp:301]: Script system error!\r\n"
    "  Error: invalid scope for 甲\r\n  Script location: events/含 空格.txt:128\r\n";

static void write_text(const wchar_t *path, const char *text, int append) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD n = 0;
    assert(h != INVALID_HANDLE_VALUE);
    if (append) assert(SetFilePointer(h, 0, NULL, FILE_END) != INVALID_SET_FILE_POINTER);
    assert(WriteFile(h, text, (DWORD)strlen(text), &n, NULL) && n == strlen(text));
    CloseHandle(h);
}

static void fixture(void) {
    wchar_t tmp[SE_PATH], leaf[96];
    se_test_temp_dir(tmp);
    swprintf(leaf, 96, L"V3MF 错误 %lu-%llu", GetCurrentProcessId(), GetTickCount64());
    assert(se_join(root, tmp, leaf) && CreateDirectoryW(root, NULL));
    assert(se_join(logs, root, L"logs") && CreateDirectoryW(logs, NULL));
    assert(se_join(active, logs, L"error.log") && se_join(rotated, logs, L"error.1.log"));
}

static void parse(SeParser *p, const char *str) { se_feed(p, &store, str, strlen(str)); }

static void test_parse(void) {
    SeParser p = {0};
    for (size_t i = 0; i < strlen(event); ++i) se_feed(&p, &store, event+i, 1);
    for (int n = 1; n < 10000; ++n) parse(&p, event);
    se_flush(&p, &store);
    const SeEntry *e = &store.entries[1];
    assert(store.count == 1 && e->total == 10000 && store.total == 10000);
    assert(store.buckets[e->group].kind == SE_SCOPE && e->line == 128);
    assert(!strcmp(store.paths[1].name, "events/含 空格.txt"));
    se_mark(&store, -1, 0);
    for (int i = 0; i < 3; ++i) parse(&p, event);
    parse(&p, "[13:25:57][lexer.cpp:30]: File 'common/x.txt', near line: 15\n"
              "[13:25:58][lexer.cpp:30]: File 'common/x.txt', near line: 16\n"
              "[13:25:59][lexer.cpp:30]: File 'common/../secret.txt', near line: 1\n"
              "[13:26:00][pdx_localize.cpp:4]: Duplicate localization key 'aa' in both "
              "'localization/a's file.yml' and 'localization/b.yml'.\n"
              "[13:26:01][pdx_localize.cpp:4]: Duplicate localization key 'bb' in both "
              "'localization/b.yml' and 'localization/a's file.yml'.\n"
              "[13:26:02][other.cpp:4]: [v3perf log_filter] suppressed=500 dup(s) (text)\n"
              "[13:26:03][other.cpp:4]: file 'unknown.txt'\n");
    se_flush(&p, &store);
    assert(store.count == 7 && e->total - e->seen == 3 && store.summaries == 1);
    assert(store.entries[2].line == 15 && store.entries[3].line == 16);
    assert(!store.buckets[store.entries[4].group].file);
    assert(store.entries[5].group == store.entries[6].group && store.buckets[store.entries[5].group].second);
    se_mark(&store, SE_SYNTAX, 0);
    assert(store.entries[3].seen == 1 && !store.entries[5].seen && store.entries[1].seen == 10000);
    se_mark(&store, -1, 5);
    assert(store.entries[5].seen == 1 && !store.entries[6].seen);
    parse(&p, "[00:01:01][other.cpp:5]: \xff\n[00:01:02][other.cpp:5]: long ");
    for (int i = 0; i < SE_RECORD; ++i) parse(&p, "x");
    parse(&p, "\n");
    se_flush(&p, &store);
    assert(store.invalid == 1 && store.repaired == 1 && store.count == 8);
}

static void poll_stable(void) {
    for (int i = 0; i < 3; ++i) se_poll(&reader, &store, root);
    assert(!reader.waiting);
}

static void test_rotation(void) {
    memset(&store, 0, sizeof(store));
    assert(!se_poll(&reader, &store, root) && reader.waiting);
    write_text(active, "[12:34:56][jomini_script_system.cpp:301]: Script system err", 0);
    poll_stable();
    assert(!store.count);
    write_text(active, event + reader.offset, 1);
    poll_stable();
    assert(store.count == 1 && store.entries[1].line == 128);
    write_text(active, event, 1);
    assert(MoveFileW(active, rotated));
    assert(!se_poll(&reader, &store, root));
    write_text(active, event, 0);
    poll_stable();
    assert(store.total == 3 && store.count == 1 && !reader.gaps);
    assert(DeleteFileW(rotated) && MoveFileW(active, rotated));
    write_text(active, event, 0);
    poll_stable();
    assert(store.total == 4 && !reader.gaps);
    write_text(active, "[00:00:00][x.cpp:1]: changed\n", 0);
    poll_stable();
    assert(reader.gaps == 1 && store.total == 5);
    assert(DeleteFileW(active) && DeleteFileW(rotated));
    write_text(active, event, 0);
    poll_stable();
    assert(reader.gaps == 2 && store.total == 6);
    assert(DeleteFileW(active));
    memset(&reader, 0, sizeof(reader));
    memset(&store, 0, sizeof(store));
    const int many = SE_BUDGET / (sizeof(event)-1) + 2;
    char *data = calloc(many+1, sizeof(event));
    assert(data);
    for (int i = 0; i < many; ++i) memcpy(data + i * (sizeof(event)-1), event, sizeof(event)-1);
    write_text(active, data, 0);
    free(data);
    assert(se_poll(&reader, &store, root) && reader.backlog && reader.offset == SE_BUDGET);
    poll_stable();
    assert(!reader.backlog && store.total == (unsigned)many && !store.invalid);
    assert(DeleteFileW(active));

    memset(&reader, 0, sizeof(reader));
    memset(&store, 0, sizeof(store));
    wchar_t earlier[SE_PATH];
    assert(se_join(earlier, logs, L"error.2.log"));
    write_text(earlier, event, 0);
    write_text(active, "[12:30:00][jomini_script_system.cpp:301]: Script system error!\n", 0);
    poll_stable();
    assert(reader.gaps == 1 && store.total == 1);
    write_text(active, " Error: invalid scope\n", 1);
    poll_stable();
    assert(store.total == 1);
    write_text(active, " Script location: events/new.txt:789\n", 1);
    poll_stable();
    assert(store.total == 2 && store.entries[2].line == 789 && !store.invalid && reader.gaps == 1);
    assert(DeleteFileW(earlier) && DeleteFileW(active));
}


static SeMods mods;

static int report_counts(const V3PerfLogKey *key, V3PerfLogCounts *out) {
    assert(out->struct_size == sizeof(*out));
    const char *text = store.entries[1].text;
    V3PerfLogKey expected = v3perf_log_key(store.entries[1].source,text,strlen(text));
    *out = (V3PerfLogCounts){.struct_size=sizeof(*out),.errors=531,.suppressed=500};
    if (key && key->a==expected.a && key->b==expected.b) {
        out->matches = 505;
        out->matches_suppressed = 500;
    }
    return V3MF_OK;
}

static void test_sources_and_reports(void) {
    memset(&store, 0, sizeof(store));
    wchar_t game[SE_PATH], events[SE_PATH], a[SE_PATH], mod[SE_PATH], b[SE_PATH];
    wchar_t info[SE_PATH], manifest[SE_PATH], meta[SE_PATH], sub[SE_PATH], binaries[SE_PATH];
    assert(se_join(game, root, L"game") && CreateDirectoryW(game, NULL));
    assert(se_join(binaries, root, L"binaries") && CreateDirectoryW(binaries, NULL));
    assert(se_join(events, game, L"events") && CreateDirectoryW(events, NULL));
    assert(se_join(a, events, L"含 空格.txt"));
    assert(se_join(mod, root, L"模组") && CreateDirectoryW(mod, NULL));
    assert(se_join(sub, mod, L"events") && CreateDirectoryW(sub, NULL));
    assert(se_join(b, sub, L"含 空格.txt"));
    assert(se_join(info, mod, L".metadata") && CreateDirectoryW(info, NULL));
    assert(se_join(meta, info, L"metadata.json"));
    assert(se_join(manifest, root, L"content_load.json"));
    write_text(a, "", 0);
    write_text(b, "", 0);
    write_text(meta, "{\"name\":\"PrivateMod 甲\"}", 0);
    write_text(manifest, "{\"other\":[{\"enabledMods\":[\"wrong\"]}],\"enabledMods\":["
        "{\"path\":\"disabled\",\"enabled\":false}, {\"path\":\"\\u6a21组\"},\"模组\"]}", 0);
    se_load_mods(&mods, root, binaries);
    assert(!mods.partial && mods.count == 2 && !strcmp(mods.roots[1].label, "PrivateMod 甲"));
    SeParser p = {0};
    parse(&p, event);
    parse(&p, "[13:00:00][secret.cpp:123]: C:\\Users\\PrivateName\\save.v3 76561198" "000000000 "
              "example@invalid.test https://private.invalid/ 192.0.2.2\n");
    parse(&p, "[13:00:01][x.cpp:12]: events/PrivateName.txt:77\n");
    se_flush(&p, &store);
    se_resolve(&mods, &store, 1);
    assert(!store.paths[1].resolved && store.paths[1].hits == 1);
    se_resolve(&mods, &store, 100);
    assert(store.paths[1].resolved && store.paths[1].hits == 2 && store.paths[2].hits == 0);
    assert(!se_local_path(L"\\\\server\\share\\evil", 0));
    wchar_t reports[SE_PATH], output[SE_PATH], leaf[96];
    assert(se_join(reports, root, L"reports"));
    const V3PerfLogFilterV1 provider = {sizeof(provider),1,report_counts};
    for (int pass = 0; pass < 4; ++pass) {
        const V3PerfLogFilterV1 *filter = pass>=2 ? &provider : NULL;
        int json = pass%2;
        reader.live = (V3PerfLogCounts){0};
        if (filter) assert(!se_read_counts(filter,NULL,&reader.live));
        char name[96], text[4096] = {0};
        assert(se_export(root, &store, &reader, &mods, "release/1.15.3", "PrivateName", json, name, sizeof(name), filter));
        assert(MultiByteToWideChar(CP_UTF8, 0, name, -1, leaf, 96) && se_join(output, reports, leaf));
        HANDLE h = CreateFileW(output, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD got = 0;
        assert(h != INVALID_HANDLE_VALUE && ReadFile(h, text, sizeof(text)-1, &got, NULL) && got);
        CloseHandle(h);
        assert(strstr(text, "1.15.3") && strstr(text, "F1/game/M1") && strstr(text, "128"));
        assert(strstr(text, "events/F1.txt") && strstr(text,"invalid_scope"));
        if (json) {
            assert(strstr(text,filter ? "\"errors\":531" : "\"log_filter\":null"));
            if (filter) assert(strstr(text,"\"before_filter\":505,\"suppressed\":500"));
            assert(strstr(text,"\"before_filter\":null,\"suppressed\":null"));
        } else assert(strstr(text,filter ? "| 505 | 500 |" : "过滤前计数不可用"));
        assert(!strstr(text, "Private") && !strstr(text, "secret") && !strstr(text, "含 空格"));
        assert(!strstr(text, "76561198") && !strstr(text, "192.0") && !strstr(text, "invalid.test"));
        if (json) {
            wchar_t *raw = read_json(reports, leaf, 4096);
            assert(document(raw) && member(document(raw), L"entries"));
            free(raw);
        }
        assert(DeleteFileW(output));
    }
    reader.live = (V3PerfLogCounts){0};
    assert(RemoveDirectoryW(reports));
    write_text(manifest, "{\"enabledMods\":[{\"path\":\"..\\\\outside\"}]}", 0);
    se_load_mods(&mods, root, binaries);
    assert(mods.count == 1 && mods.partial);
    write_text(manifest, "{\"enabledMods\":[\"模组\",", 0);
    se_load_mods(&mods, root, binaries);
    assert(mods.count == 1 && mods.partial);
    assert(DeleteFileW(meta) && DeleteFileW(manifest) && DeleteFileW(a) && DeleteFileW(b));
    assert(RemoveDirectoryW(info) && RemoveDirectoryW(sub) && RemoveDirectoryW(mod));
    assert(RemoveDirectoryW(events) && RemoveDirectoryW(game) && RemoveDirectoryW(binaries));
}

static void test_capacity(void) {
    memset(&store, 0, sizeof(store));
    SeParser p = {0};
    char line[128];
    for (int i = 0; i < SE_MAX+2; ++i) {
        snprintf(line, sizeof(line), "[10:00:00][lexer.cpp:9]: events/item.txt:%d\n", i+1);
        parse(&p, line);
    }
    parse(&p, "[10:00:01][lexer.cpp:9]: events/item.txt:1\n");
    se_flush(&p, &store);
    assert(store.total == SE_MAX+3 && store.count == SE_MAX && store.dropped == 2);
    assert(store.entries[1].total == 2);
}

static void test_layers(void) {
    memset(&store,0,sizeof(store));
    wchar_t game[SE_PATH], base[SE_PATH], manifest[SE_PATH], mod[SE_PATH], dir[SE_PATH];
    wchar_t bin[SE_PATH], src[SE_PATH], other[SE_PATH], meta[SE_PATH], info[SE_PATH];
    assert(se_join(game,root,L"game") && CreateDirectoryW(game,NULL) && se_join(bin,root,L"binaries"));
    assert(CreateDirectoryW(bin,NULL) && se_join(manifest,root,L"content_load.json"));
    assert(se_join(base,game,L"events") && CreateDirectoryW(base,NULL));
    assert(se_join(src,base,L"脚本.txt"));
    write_text(src,"game\nsecond\n",0);
    for (int i=1; i<=6; ++i) {
        wchar_t name[] = {L'M',(wchar_t)(L'0'+i),0};
        assert(se_join(mod,root,name) && CreateDirectoryW(mod,NULL));
        assert(se_join(dir,mod,L"events") && CreateDirectoryW(dir,NULL));
        assert(se_join(src,dir,L"脚本.txt"));
        write_text(src,"earlier\n",0);
    }
    assert(se_join(meta,mod,L".metadata") && CreateDirectoryW(meta,NULL));
    assert(se_join(info,meta,L"metadata.json"));
    write_text(info,"{\"name\":\"演示\",\"game_custom_data\":{\"replace_paths\":[\"events\"]}}",0);
    write_text(manifest,"{\"enabledMods\":[\"M1\",\"M2\",\"M3\",\"M4\",\"M5\",\"M6\"]}",0);
    se_load_mods(&mods,root,bin);
    assert(mods.count == 7 && !mods.partial && mods.replacement);
    SeParser parser = {0};
    parse(&parser,"[09:24:00][lexer.cpp:2]: Unexpected token events/脚本.txt:5\n"
                  "[09:24:01][pdx_localize.cpp:3]: localization/a.yml:2 and localization/b.yml\n"
                  "[09:24:02][pdx_localize.cpp:3]: localization/b.yml:7 and localization/a.yml\n");
    se_flush(&parser,&store);
    assert(store.entries[2].group == store.entries[3].group);
    assert(store.entries[3].line_file == 3 && store.entries[3].line == 7);
    assert(strstr(se_advice(&store.entries[1],SE_SYNTAX),"花括号"));
    for (int n=0; n<30; ++n) se_resolve(&mods,&store,1);
    SeFile *f = &store.paths[1];
    assert(f->hits == 7 && se_preferred(f) == 6);
    for (int i=0; i<7; ++i) assert(se_matches(f,i));
    assert(!se_matches(f,7) && !se_matches(f,SE_ROOTS));
    SeSource page;
    se_preview(&page,&mods,f,0,1);
    assert(!page.error && page.count == 2 && !strcmp(page.text[0],"game"));
    write_text(src,"\xef\xbb\xbf" "first\r\n二\n\r\n\tthird\r目标行\n6\n7\n8\n9",0);
    se_preview(&page,&mods,f,6,5);
    assert(!page.error && page.first == 2 && page.count == 7 && !strcmp(page.text[3],"目标行"));
    assert(!page.text[1][0] && !strcmp(page.text[2]," third") && !strcmp(page.text[6],"8"));
    se_preview(&page,&mods,f,6,1);
    assert(!page.error && !strcmp(page.text[0],"first"));
    se_preview(&page,&mods,f,6,9);
    assert(!page.error && page.count == 4 && !strcmp(page.text[3],"9"));
    se_preview(&page,&mods,f,6,10);
    assert(page.error && !page.count && !page.text[0][0]);
    se_preview(&page,&mods,f,7,1);
    assert(page.error);
    char big[16400];
    memset(big,'a',sizeof(big));
    memcpy(big+506,"文字",6);
    strcpy(big+16383,"\r\n下一行");
    write_text(src,big,0);
    se_preview(&page,&mods,f,6,2);
    assert(page.clipped && !page.error && !strcmp(page.text[1],"下一行"));
    assert(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,page.text[0],-1,NULL,0));
    write_text(src,"\xff",0);
    se_preview(&page,&mods,f,6,1);
    assert(page.error && !page.count);
    assert(!se_text_file("events/../outside.txt") && !se_text_file("events/a.txt:stream") &&
           !se_text_file("gfx/a.dds") && !se_text_file("events/aux.txt") &&
           !se_text_file("private/hidden.txt") && se_text_file("gui/示例.gui"));
    assert(se_join(other,dir,L"alias.txt") && CreateHardLinkW(other,src,NULL));
    se_preview(&page,&mods,f,6,1);
    assert(page.error && DeleteFileW(other));
    assert(DeleteFileW(info) && RemoveDirectoryW(meta) && DeleteFileW(manifest));
    for (int i=1; i<=6; ++i) {
        wchar_t name[] = {L'M',(wchar_t)(L'0'+i),0};
        assert(se_join(mod,root,name) && se_join(dir,mod,L"events") && se_join(src,dir,L"脚本.txt"));
        assert(DeleteFileW(src) && RemoveDirectoryW(dir) && RemoveDirectoryW(mod));
    }
    se_preview(&page,&mods,f,6,1);
    assert(page.error && !page.count);
    assert(se_join(src,base,L"脚本.txt") && DeleteFileW(src) && RemoveDirectoryW(base));
    assert(RemoveDirectoryW(game) && RemoveDirectoryW(bin));
}

static SeComparison changes;
static void test_comparison(void) {
    wchar_t path[SE_PATH];
    assert(se_join(path,root,L"script-errors-baseline.v1"));
    const char *a = "[12:20:00][lexer.cpp:9]: events/private-file.txt:42\n";
    const char *old = "[12:20:01][effect.cpp:5]: Unknown effect OldSecret\n";
    const char *extra = "[12:20:01][trigger.cpp:9]: Unknown trigger NewSecret\n";
    memset(&store,0,sizeof(store));
    memset(&reader,0,sizeof(reader));
    write_text(rotated,extra,0);
    write_text(active,a,0);
    write_text(active,old,1);
    poll_stable();
    assert(store.entries[1].current == 0 && store.entries[2].current == 1);
    assert(se_baseline(root,&store,&reader,&changes,0));
    assert(!se_baseline(root,&store,&reader,&changes,1));
    assert(!se_baseline(root,&store,&reader,&changes,1)); /* atomic replacement */
    HANDLE h = CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
    char raw[4096];
    DWORD got = 0;
    assert(h != INVALID_HANDLE_VALUE && ReadFile(h,raw,sizeof(raw),&got,NULL));
    CloseHandle(h);
    assert(got == sizeof(Baseline)+2*sizeof(Signature));
    for (DWORD i=0; i+7<=got; ++i) assert(memcmp(raw+i,"private",7) && memcmp(raw+i,"OldSecr",7));
    assert(DeleteFileW(rotated) && MoveFileW(active,rotated));
    write_text(active,"[15:00:00][lexer.cpp:9]: events/private-file.txt:42\n",0);
    write_text(active,extra,1);
    memset(&store,0,sizeof(store));
    memset(&reader,0,sizeof(reader));
    poll_stable();
    se_mark(&store,-1,0);
    assert(!se_baseline(root,&store,&reader,&changes,0));
    assert(changes.before == 2 && changes.now == 2 && changes.added == 1 && changes.recurring == 1);
    assert(changes.absent == 1 && changes.missing[SE_EFFECT] == 1 && !changes.items[0].before);
    assert(DeleteFileW(rotated) && MoveFileW(active,rotated));
    write_text(active,a,0);
    poll_stable();
    assert(!se_baseline(root,&store,&reader,&changes,0) && changes.now == 3);
    assert(changes.items[1].before == 1 && changes.items[1].now == 2);
    assert(store.entries[1].total == 3 && store.entries[1].current == 2);
    reader.backlog = 1;
    assert(se_baseline(root,&store,&reader,&changes,1));
    reader.backlog = 0;
    assert(!se_baseline(root,&store,&reader,&changes,0));
    write_text(path,"bad",1);
    assert(se_baseline(root,&store,&reader,&changes,0) && !changes.count);
    write_text(path,"bad",0);
    assert(se_baseline(root,&store,&reader,&changes,0));
    assert(DeleteFileW(path) && DeleteFileW(rotated) && DeleteFileW(active));
}

static void test_hints(void) {
    uint32_t type,id;
    assert(se_object("state id=0x01000007",&type,&id) && type == V3MF_SCRIPT_STATE && id == 0x01000007);
    assert(se_object("scope=5 id=12",&type,&id) && type == V3MF_SCRIPT_COUNTRY && id == 12);
    assert(se_object("interest_group_id: 111",&type,&id) && type == V3MF_SCRIPT_INTEREST_GROUP);
    assert(!se_object("events/character.txt:42 country=FRA id=123",&type,&id));
    assert(!se_object("pop id=-2",&type,&id));
    assert(!se_object("state id=4294967295",&type,&id));
    assert(!se_object("country id=1 market id=2",&type,&id) && !type && !id);
}

int main(void) {
    fixture();
    test_parse();
    test_rotation();
    test_sources_and_reports();
    test_layers();
    test_hints();
    test_comparison();
    test_capacity();
    assert(RemoveDirectoryW(logs) && RemoveDirectoryW(root));
    puts("PASS script errors: parsing, read marks, rotation, playset, reports, overflow and capacity");
    return 0;
}
