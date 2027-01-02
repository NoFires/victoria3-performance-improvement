/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "../src/host_cmdline.h"

static void expect_ok(const wchar_t *cmd, const wchar_t *expected) {
    wchar_t out[1024];
    wmemset(out, L'X', 1024);
    out[1023] = L'\0';
    int ok = v3mf_parse_userdir_cmdline_w(cmd, out, 1023);
    assert(ok == 1);
    assert(wcscmp(out, expected) == 0);
}

static void expect_none(const wchar_t *cmd) {
    wchar_t out[1024];
    wmemset(out, L'X', 1024);
    out[1023] = L'\0';
    int ok = v3mf_parse_userdir_cmdline_w(cmd, out, 1023);
    assert(ok == 0);
    assert(out[0] == L'\0');
}

static void verify_live_process_quoting(void) {
    wchar_t self[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH);
    assert(n > 0 && n < MAX_PATH);

    wchar_t cmd[1024];
    int len = swprintf(cmd, 1024,
                       L"\"%ls\" --child \"-userdir=Z:\\V3 Performance\\My Run Dir\" -noaudio",
                       self);
    assert(len > 0 && len < 1024);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);

    assert(CreateProcessW(self, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi));
    assert(WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0);
    DWORD code = 1;
    assert(GetExitCodeProcess(pi.hProcess, &code));
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    assert(code == 0);
}

int main(void) {
    const wchar_t *live_cmd = GetCommandLineW();
    if (live_cmd && wcsstr(live_cmd, L"--child")) {
        expect_ok(live_cmd, L"Z:\\V3 Performance\\My Run Dir");
        return 0;
    }

    /* Standard unquoted and inner-quoted forms. */
    expect_ok(L"victoria3.exe -userdir=Z:\\run\\profile -noaudio", L"Z:\\run\\profile");
    expect_ok(L"\"C:\\Program Files\\Victoria 3\\binaries\\victoria3.exe\" -userdir=\"Z:\\Run Dir\\Profile 1\" -debug_mode",
              L"Z:\\Run Dir\\Profile 1");

    /* Outer-quoted forms (Python subprocess.list2cmdline / ProcessStartInfo). */
    expect_ok(L"\"C:\\Game Dir\\victoria3.exe\" \"-userdir=Z:\\My Space Dir\\Run 01\" -noaudio",
              L"Z:\\My Space Dir\\Run 01");
    expect_ok(L"victoria3.exe \"-userdir=Z:\\NoSpaces\\Run02\" -noaudio",
              L"Z:\\NoSpaces\\Run02");
    expect_ok(L"victoria3.exe \"-userdir=Z:/Forward Space/Run 03\"",
              L"Z:/Forward Space/Run 03");
    /* Trailing escaped backslash before closing quote: CommandLineToArgvW rule. */
    expect_ok(L"victoria3.exe \"-userdir=Z:\\Trailing Slash\\\\\" -noaudio",
              L"Z:\\Trailing Slash\\");

    /* Separated flag + value forms, including mixed quoting and case-insensitivity. */
    expect_ok(L"victoria3.exe -userdir \"Z:\\Sep Dir\\Save Profile\"", L"Z:\\Sep Dir\\Save Profile");
    expect_ok(L"victoria3.exe \"-userdir\" \"Z:\\Both Quoted\\Profile\"", L"Z:\\Both Quoted\\Profile");
    expect_ok(L"victoria3.exe -USERDIR=Z:\\UpperCase", L"Z:\\UpperCase");
    expect_ok(L"victoria3.exe \"-userdir=Z:\\\u4e2d\u6587 \u8def\u5f84\\\u5b58\u6863\"",
              L"Z:\\\u4e2d\u6587 \u8def\u5f84\\\u5b58\u6863");

    /* Last valid -userdir wins. */
    expect_ok(L"victoria3.exe \"-userdir=Z:\\First Dir\" \"-userdir=Z:\\Second Dir\"",
              L"Z:\\Second Dir");

    /* argv[0] containing -userdir must never be misparsed as a flag. */
    expect_none(L"\"C:\\path-userdir=fake\\victoria3.exe\" -noaudio");
    expect_ok(L"\"C:\\path-userdir=fake\\victoria3.exe\" \"-userdir=Z:\\Real Dir\"", L"Z:\\Real Dir");

    /* Non-matching prefixes, empty values, and missing value before another flag. */
    expect_none(L"victoria3.exe -foo-userdir=Z:\\wrong -userdir2=Z:\\wrong2");
    expect_none(L"victoria3.exe -userdir= -noaudio");
    expect_none(L"victoria3.exe \"-userdir=\" -noaudio");
    expect_none(L"victoria3.exe -userdir");
    expect_none(L"victoria3.exe -userdir -noaudio");
    expect_ok(L"victoria3.exe -userdir -userdir=Z:\\Recovered", L"Z:\\Recovered");

    /* Null / tiny buffer and >2048-char token overflow must fail closed cleanly. */
    {
        wchar_t tiny[8];
        assert(v3mf_parse_userdir_cmdline_w(NULL, tiny, 8) == 0);
        assert(v3mf_parse_userdir_cmdline_w(L"v.exe -userdir=Z:\\ok", NULL, 8) == 0);
        assert(v3mf_parse_userdir_cmdline_w(L"v.exe -userdir=Z:\\ok", tiny, 1) == 0);
        assert(v3mf_parse_userdir_cmdline_w(L"v.exe \"-userdir=Z:\\too_long_path\"", tiny, 8) == 0);
        assert(tiny[0] == L'\0');

        wchar_t huge[2400];
        const wchar_t *prefix = L"v.exe -userdir=Z:\\ok -userdir=";
        size_t plen = wcslen(prefix);
        wmemcpy(huge, prefix, plen);
        wmemset(huge + plen, L'a', 2100);
        huge[plen + 2100] = L'\0';
        expect_none(huge);
    }

    /* Real CreateProcessW round-trip with outer-quoted -userdir containing spaces. */
    verify_live_process_quoting();

    puts("[host cmdline] PASS: outer-quoted, inner-quoted, separated, unicode and live CreateProcessW -userdir");
    return 0;
}
