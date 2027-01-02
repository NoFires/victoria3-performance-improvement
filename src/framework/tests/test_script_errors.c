/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "../plugins/v3mf-script-errors/error_parser.c"
#include "../plugins/v3mf-script-errors/log_reader.c"
#include "../plugins/v3mf-script-errors/mod_resolver.c"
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
    assert(GetTempPathW(SE_PATH, tmp));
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
    for (int json = 0; json < 2; ++json) {
        char name[96], text[4096] = {0};
        assert(se_export(root, &store, &reader, &mods, "release/1.15.3", "PrivateName", json, name, sizeof(name)));
        assert(MultiByteToWideChar(CP_UTF8, 0, name, -1, leaf, 96) && se_join(output, reports, leaf));
        HANDLE h = CreateFileW(output, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD got = 0;
        assert(h != INVALID_HANDLE_VALUE && ReadFile(h, text, sizeof(text)-1, &got, NULL) && got);
        CloseHandle(h);
        assert(strstr(text, "1.15.3") && strstr(text, "F1/game/M1") && strstr(text, "128"));
        assert(strstr(text, "events/F1.txt") && strstr(text,"invalid_scope"));
        assert(!strstr(text, "Private") && !strstr(text, "secret") && !strstr(text, "含 空格"));
        assert(!strstr(text, "76561198") && !strstr(text, "192.0") && !strstr(text, "invalid.test"));
        if (json) {
            wchar_t *raw = read_json(reports, leaf, 4096);
            assert(document(raw) && member(document(raw), L"entries"));
            free(raw);
        }
        assert(DeleteFileW(output));
    }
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

int main(void) {
    fixture();
    test_parse();
    test_rotation();
    test_sources_and_reports();
    test_capacity();
    assert(RemoveDirectoryW(logs) && RemoveDirectoryW(root));
    puts("PASS script errors: parsing, read marks, rotation, playset, reports, overflow and capacity");
    return 0;
}
