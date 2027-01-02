/* SPDX-License-Identifier: MIT
 * Only the explicit confirmation button can launch an editor. No shell,
 * URL handler, command scripts, PATH search or arguments from error text.
 */
#include "errors.h"
#include <wchar.h>

static int same_stamp(const BY_HANDLE_FILE_INFORMATION *a, const BY_HANDLE_FILE_INFORMATION *b) {
    return a->dwVolumeSerialNumber == b->dwVolumeSerialNumber &&
           a->nFileIndexHigh == b->nFileIndexHigh && a->nFileIndexLow == b->nFileIndexLow &&
           a->nFileSizeHigh == b->nFileSizeHigh && a->nFileSizeLow == b->nFileSizeLow &&
           !CompareFileTime(&a->ftCreationTime,&b->ftCreationTime) &&
           !CompareFileTime(&a->ftLastWriteTime,&b->ftLastWriteTime);
}

static HANDLE checked_file(const wchar_t *path, BY_HANDLE_FILE_INFORMATION *info) {
    if (!se_local_path(path,0)) return INVALID_HANDLE_VALUE;
    HANDLE h = CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if (h != INVALID_HANDLE_VALUE && (!se_source_handle(h,path) || !GetFileInformationByHandle(h,info))) {
        CloseHandle(h);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

static int check_code(SeEditor *ed) {
    const wchar_t *name = wcsrchr(ed->exe,L'\\');
    if (!name || _wcsicmp(name+1,L"Code.exe")) return 0;
    HANDLE h = checked_file(ed->exe,&ed->program);
    if (h == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(h);
    return 1;
}

static int find_code(SeEditor *ed) {
    DWORD n = GetEnvironmentVariableW(L"V3MF_VSCODE_EXE",ed->exe,SE_PATH);
    if (n) return n < SE_PATH && check_code(ed);
    wchar_t dir[SE_PATH];
    DWORD size = sizeof(dir);
    /* VS Code's Windows user installer can use a non-default drive. */
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{771FD6B0-FA20-440A-A002-3B3BAC16DC50}_is1",
            L"InstallLocation",RRF_RT_REG_SZ,NULL,dir,&size) == ERROR_SUCCESS &&
        se_join(ed->exe,dir,L"Code.exe") && check_code(ed)) return 1;
    n = GetEnvironmentVariableW(L"LOCALAPPDATA",dir,SE_PATH);
    if (n && n < SE_PATH && se_join(ed->exe,dir,L"Programs\\Microsoft VS Code\\Code.exe") && check_code(ed))
        return 1;
    n = GetEnvironmentVariableW(L"ProgramFiles",dir,SE_PATH);
    return n && n < SE_PATH && se_join(ed->exe,dir,L"Microsoft VS Code\\Code.exe") && check_code(ed);
}

const char *se_editor_prepare(SeEditor *ed, const SeMods *mods, const SeFile *file,
                              uint32_t root, const SeSource *preview) {
    memset(ed,0,sizeof(*ed));
    if (preview->error || !preview->target || preview->target < preview->first ||
        preview->target >= preview->first + preview->count || !se_script_path(ed->file,mods,file,root))
        return "请先预览有效的脚本行";
    if (!find_code(ed)) return "找不到 VS Code，请设置 V3MF_VSCODE_EXE 后重启";
    HANDLE h = checked_file(ed->file,&ed->script);
    if (h == INVALID_HANDLE_VALUE) return "文件不可用，请重新读取";
    CloseHandle(h);
    if (!same_stamp(&ed->script,&preview->stamp)) return "文件已更改，请重新读取后定位";
    ed->line = preview->target;
    return NULL;
}

const char *se_editor_launch(SeEditor *ed) {
    uint32_t line = ed->line;
    ed->line = 0; /* one confirmation, at most one request */
    if (!line || line > INT32_MAX) return "请重新确认定位";
    BY_HANDLE_FILE_INFORMATION script, program;
    HANDLE input = checked_file(ed->file,&script);
    HANDLE binary = checked_file(ed->exe,&program);
    const char *result = "文件或编辑器已变更，请重新预览";
    if (input != INVALID_HANDLE_VALUE && binary != INVALID_HANDLE_VALUE &&
        same_stamp(&script,&ed->script) && same_stamp(&program,&ed->program)) {
        wchar_t args[SE_PATH*2+80], cwd[SE_PATH];
        wcscpy(cwd,ed->exe);
        wchar_t *leaf = wcsrchr(cwd,L'\\');
        int n = swprintf(args,SE_PATH*2+80,L"\"%ls\" --reuse-window --goto \"%ls:%u:1\"",
                         ed->exe,ed->file,line);
        if (leaf && !_wcsicmp(leaf+1,L"Code.exe") && n>0) {
            *leaf = 0;
            PROCESS_INFORMATION pi = {0};
            STARTUPINFOW si = {.cb=sizeof(si)};
            if (CreateProcessW(ed->exe,args,NULL,NULL,FALSE,0,NULL,cwd,&si,&pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                result = "定位请求已发送至 VS Code";
            } else result = "无法启动 VS Code，请检查安装和权限";
        }
    }
    if (binary != INVALID_HANDLE_VALUE) CloseHandle(binary);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    return result;
}
