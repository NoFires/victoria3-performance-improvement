/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <windows.h>
#include <shellapi.h>
#include "script_errors_fixture.h"
#include "../plugins/v3mf-script-errors/error_parser.c"
#include "../plugins/v3mf-script-errors/log_reader.c"
#include "../plugins/v3mf-script-errors/source.c"
#include "../plugins/v3mf-script-errors/symbols.c"

static SeSearch search;
static SeMods roots;
static wchar_t folder[SE_PATH], exe[SE_PATH], target[SE_PATH];
static int launches;

/* Exercise the real quoting/validation path without launching an installed editor. */
static BOOL WINAPI check_launch(LPCWSTR app, LPWSTR args, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
                                BOOL inherit, DWORD flags, LPVOID env, LPCWSTR cwd, LPSTARTUPINFOW si,
                                LPPROCESS_INFORMATION pi) {
    assert(!wcscmp(app,exe) && !wcscmp(cwd,folder));
    assert(!pa && !ta && !inherit && !flags && !env && si->cb==sizeof(*si));
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(args,&argc);
    assert(argv && argc==4 && !wcscmp(argv[0],exe) && !wcscmp(argv[1],L"--reuse-window"));
    assert(!wcscmp(argv[2],L"--goto") && !wcsncmp(argv[3],target,wcslen(target)));
    assert(!wcscmp(argv[3]+wcslen(target),L":4:1"));
    LocalFree(argv);
    pi->hThread = CreateEventW(NULL,FALSE,FALSE,NULL);
    pi->hProcess = CreateEventW(NULL,FALSE,FALSE,NULL);
    ++launches;
    return TRUE;
}
#define CreateProcessW check_launch
#include "../plugins/v3mf-script-errors/editor.c"
#undef CreateProcessW

static void write_sample(const wchar_t *name, const char *text) {
    FILE *f = _wfopen(name,L"wb");
    assert(f && fputs(text,f)>=0 && !fclose(f));
}

static void run(const char *term) {
    se_search_start(&search,&roots,term);
    for (int i=0; i<100 && search.running; ++i) se_search_step(&search,&roots);
    assert(!search.running && !search.depth);
}

static void parser_cases(void) {
    char term[SE_TERM];
    assert(se_query(term,"  demo.42 \n") && !strcmp(term,"demo.42"));
    assert(!se_query(term,"../path") && !se_query(term,"x && y") && !se_query(term,"--help"));
    assert(!se_query(term,"c:\\foo") && !se_query(term,"id\nid"));
    assert(se_suggestion(term,"Unknown trigger 'is_demo'") && !strcmp(term,"is_demo"));
    assert(se_suggestion(term,"Event ID: demo.42") && !strcmp(term,"demo.42"));
    assert(!se_suggestion(term,"Cannot open events/demo.txt"));
    search.kind = 2;
    strcpy(search.query,"demo");
    definitions(&search,"common/scripted_effects/a.txt",
                "# demo_comment = { \nbase = { nested_demo = {} }\nvalue = \"# } demo_quote = {}\"\n"
                "DEMO_work # note\n = { inner_demo = {} }\n");
    assert(search.count==1 && search.hits[0].line==4 && !strcmp(search.hits[0].name,"DEMO_work"));
    for (unsigned i=0; i<SE_RESULTS; ++i) definitions(&search,"common/scripted_effects/a.txt","demo_copy = {}\n");
    definitions(&search,"common/scripted_effects/a.txt","demo = {}\n");
    assert(search.count==SE_RESULTS && search.found==SE_RESULTS+2 && search.hits[SE_RESULTS-1].exact);
}

int main(void) {
    parser_cases();
    wchar_t tmp[SE_PATH], leaf[128], events[SE_PATH], inner[SE_PATH], second[SE_PATH], linked[SE_PATH];
    se_test_temp_dir(tmp);
    swprintf(leaf,128,L"V3MF 测试 %lu-%llu",GetCurrentProcessId(),GetTickCount64());
    assert(se_join(folder,tmp,leaf) && CreateDirectoryW(folder,NULL));
    wcscpy(roots.roots[0].dir,folder);
    roots.count=1;
    assert(se_join(events,folder,L"events") && CreateDirectoryW(events,NULL));
    assert(se_join(inner,events,L"nested") && CreateDirectoryW(inner,NULL));
    assert(se_join(target,inner,L"测试 & demo.txt") && se_join(second,events,L"two.txt"));
    assert(se_join(linked,events,L"link.txt") && se_join(exe,folder,L"Code.exe"));
    write_sample(target,"\xef\xbb\xbfnamespace = demo\r\n# demo.41 = {}\r\n\r\ndemo.42 = { nested = 1 }\n");
    write_sample(second,"demo.420 = {}\n");
    run("DEMO.42");
    assert(search.count==2 && search.hits[0].exact && search.hits[0].line==4 && !search.hits[1].exact);
    assert(!strcmp(search.hits[0].path,"events/nested/测试 & demo.txt"));
    assert(CreateHardLinkW(linked,second,NULL));
    run("demo.");
    assert(search.count==1 && search.skipped==2);
    assert(DeleteFileW(linked));
    write_sample(exe,"test stub");
    assert(SetEnvironmentVariableW(L"V3MF_VSCODE_EXE",exe));
    SeFile file = {.resolved=1,.name=search.hits[0].path,.matches={1},.hits=1};
    SeSource src;
    se_preview(&src,&roots,&file,0,4);
    assert(!src.error && src.target==4);
    SeEditor ed;
    assert(!se_editor_prepare(&ed,&roots,&file,0,&src) && !launches);
    assert(strstr(se_editor_launch(&ed),"已发送") && launches==1);
    assert(!strstr(se_editor_launch(&ed),"已发送") && launches==1);
    assert(!se_editor_prepare(&ed,&roots,&file,0,&src));
    write_sample(target,"replaced");
    assert(!strstr(se_editor_launch(&ed),"已发送") && launches==1);
    assert(se_editor_prepare(&ed,&roots,&file,0,&src));
    assert(SetEnvironmentVariableW(L"V3MF_VSCODE_EXE",L"Code.cmd"));
    assert(se_editor_prepare(&ed,&roots,&file,0,&src));
    se_preview(&src,&roots,&file,0,4);
    assert(src.error && se_editor_prepare(&ed,&roots,&file,0,&src));
    assert(DeleteFileW(target) && DeleteFileW(second) && DeleteFileW(exe));
    assert(RemoveDirectoryW(inner) && RemoveDirectoryW(events) && RemoveDirectoryW(folder));
    puts("PASS definitions: nested, comments, exact ranking, caps, verified VS Code arguments and replacement");
}
