/* SPDX-License-Identifier: MIT
 * Only loaded by a disposable test_chain_and_discovery child. A trace from
 * DllMain distinguishes a pre-load denial from skipping just the entry point. */
#include <windows.h>
#include <wchar.h>
#include <string.h>
#include "v3mf.h"

#ifdef TEST_GFX
V3MF_PLUGIN_MANIFEST_EX("test.a", "1.0.0", "test", "gfx", "*", NULL, "exec gfx", 0u, 1u);
#endif
static char id;
static wchar_t mode[16];

static void trace(char step) {
    HANDLE file = CreateFileW(L"policy_trace.txt", FILE_APPEND_DATA, FILE_SHARE_READ,
                              NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    const char line[] = {id, step, '\n'};
    DWORD n;
    WriteFile(file, line, sizeof(line), &n, NULL);
    CloseHandle(file);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        wchar_t path[1024];
        DWORD n = GetModuleFileNameW(module, path, 1024);
        if (!n || n >= 1024 || !wcsrchr(path, L'\\')) return FALSE;
        id = (char)wcsrchr(path, L'\\')[1];
        trace('M');
    }
    return TRUE;
}

static void capture(const char *line, void *user) {
    (void)line;
    const V3MF_API *api = user;
    if (api->patch_bytes(NULL, NULL, 0) != V3MF_EPERM) trace('!');
    if (id == 'a' && !wcscmp(mode, L"capture")) RaiseException(0xe0012346, 0, 0, NULL);
}

static unsigned removed;
static void observe(const char *event, void *data, void *user) {
    const V3MF_API *api = user;
    if (api->get_service("test.a.one") || api->get_service("test.a.two")) trace('!');
    if (!strcmp(event, V3MF_EVENT_SERVICE_REMOVED)) {
        const V3MF_ServiceRemoved *info = data;
        if (info->struct_size != sizeof(*info)) trace('!');
        if (!strcmp(info->name, "test.a.one")) removed |= 1;
        if (!strcmp(info->name, "test.a.two")) removed |= 2;
    } else {
        /* Names are still reserved throughout the fault notification. */
        if (removed != 3 || api->register_service("test.a.one", &removed) != V3MF_EEXIST)
            trace('!');
        else
            trace('R');
    }
}

static void on_loaded(const char *name, void *data, void *user) {
    (void)name; (void)data; (void)user;
    trace('E');
    if (id == 'a' && !wcscmp(mode, L"fault")) RaiseException(0xe0012345, 0, 0, NULL);
}
static void queued(void *user) { (void)user; trace('Q'); }
static void frame(void *user) { (void)user; trace('F'); }

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    DWORD len = GetEnvironmentVariableW(L"V3MF_TEST_POLICY", mode, 16);
    if (!len || len >= 16) return V3MF_EFAIL;
    if (id == 'a' && !wcscmp(mode, L"exit")) ExitProcess(73);
    if (id == 'a' && !wcscmp(mode, L"fail")) return V3MF_EFAIL;
    if (!wcscmp(mode, L"fault")) {
        if (id == 'a' && (api->register_service("test.a.one", &removed) ||
                          api->register_service("test.a.two", &removed))) return V3MF_EFAIL;
        if (id == 'd' && (api->on_event(V3MF_EVENT_SERVICE_REMOVED, observe, (void *)api) ||
                          api->on_event(V3MF_EVENT_PLUGIN_FAULTED, observe, (void *)api))) return V3MF_EFAIL;
    }
    int rc = api->exec_command("version");
    trace(rc == V3MF_OK ? '+' : rc == V3MF_EPERM ? '-' : '?');
    if (api->exec_capture("plugins", capture, (void *)api) != rc ||
        api->emit_event(V3MF_EVENT_PLUGINS_LOADED, NULL) != V3MF_EPERM ||
        api->emit_event(V3MF_EVENT_PROCESS_EXIT, NULL) != V3MF_EPERM ||
        api->emit_event(V3MF_EVENT_CONFIG_RELOAD, NULL) != V3MF_EPERM ||
        api->emit_event(V3MF_EVENT_HOOK_SAMPLE, NULL) != V3MF_EPERM ||
        api->patch_bytes(NULL, NULL, 0) != V3MF_EPERM ||
        api->emit_event(V3MF_EVENT_SERVICE_REMOVED, NULL) != V3MF_EPERM ||
        api->emit_event(V3MF_EVENT_PLUGIN_FAULTED, NULL) != V3MF_EPERM ||
        api->on_event(V3MF_EVENT_PLUGINS_LOADED, on_loaded, NULL) ||
        api->run_on_main(queued, NULL) || api->on_frame(frame, NULL)) return V3MF_EFAIL;
    return V3MF_OK;
}
