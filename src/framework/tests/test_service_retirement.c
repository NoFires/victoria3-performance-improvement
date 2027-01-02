/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <windows.h>
#include "v3mf.h"

/* Compile the real rollback and service query without exporting or starting the DLL. */
#undef V3MF_EXPORT
#define V3MF_EXPORT static __attribute__((unused))
static BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) __attribute__((unused));
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-function-type" /* GetProcAddress in the unused loader */
#endif
#include "../src/host_core.c"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

const V3MF_Config *v3mf_config_service(void) { return NULL; }
const V3MF_Objects *v3mf_objects_service(void) { return NULL; }
const V3MF_Data *v3mf_data_service(void) { return NULL; }
const V3MF_Gui *v3mf_gui_service(void) { return NULL; }
const V3MF_Content *v3mf_content_service(void) { return NULL; }
const V3MF_Script *v3mf_script_service(void) { return NULL; }
const V3MF_Lifecycle *v3mf_lifecycle_service(void) { return NULL; }

void v3mf_config_disable(HMODULE owner) { (void)owner; }
void v3mf_gui_disable(HMODULE owner) { (void)owner; }
void v3mf_script_disable(HMODULE owner) { (void)owner; }
void v3mf_startup_cancel(HMODULE owner) { (void)owner; }
void v3mf_hook_rollback_owner(HMODULE owner) { (void)owner; }
int v3mf_lifecycle_reserved(const char *name) { (void)name; return 0; }
int v3mf_startup_reserved(const char *name) { (void)name; return 0; }

static DWORD WINAPI read_services(void *expected) {
    assert(!panel_client_current());
    assert(api_get_service("test.a.one") == expected);
    assert(api_get_service_from("TEST.A", "test.a.one") == expected);
    assert(!api_get_service_from("test.b", "test.a.one"));
    assert(!api_get_service_from(NULL, "test.a.one"));
    assert(api_get_service("test.a.two") == expected);
    assert(api_get_service("test.b") == expected);
    assert(api_get_service("test.independent") == &g_plugins[2]);
    return 0;
}

static void check_worker(void *expected) {
    HANDLE worker = CreateThread(NULL, 0, read_services, expected, 0, NULL);
    assert(worker && WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0);
    CloseHandle(worker);
}

/* The host persists quarantine after revoking all owners, before cleaning slots.
 * Use that boundary to query on another thread without sleeps or a test hook. */
static int checked;
int v3mf_policy_fault(const wchar_t *dir, const char *key, const char *sha,
                      const char *stage, uint32_t code) {
    (void)dir; (void)key; (void)sha; (void)stage; (void)code;
    assert(g_plugins[0].state == V3MF_PLUGIN_FAULTED);
    assert(g_plugins[1].state == V3MF_PLUGIN_SKIPPED);
    assert(g_services[0].table && g_services[1].table && g_services[2].table);
    check_worker(NULL);
    ++checked;
    return 1;
}

static void queued(void *user) { (void)user; assert(0); }

int main(void) {
    for (int i = 0; i < 3; ++i) {
        g_plugins[i].module = (HMODULE)&g_plugins[i];
        g_plugins[i].in_use = 1;
        g_plugins[i].state = V3MF_PLUGIN_LOADED;
    }
    strcpy(g_plugins[0].id, "test.a");
    strcpy(g_plugins[1].id, "test.b");
    strcpy(g_plugins[2].id, "test.independent");
    strcpy(g_plugins[1].deps.ids[0], "test.a");
    g_plugins[1].deps.count = 1;

    HMODULE a = g_plugins[0].module;
    g_tls_owner = TlsAlloc();
    assert(g_tls_owner != TLS_OUT_OF_INDEXES);
    owner_swap_tls(a);
    g_main_thread_id = GetCurrentThreadId();
    ObjectWindow saved = object_enter(a);
    assert(!panel_client_current());
    assert(!api_get_service(V3MF_PANEL_CLIENTS_SERVICE));
    assert(api_register_service(V3MF_PANEL_CLIENTS_SERVICE, a) == V3MF_EPERM);
    assert(api_register_service(V3PERF_LOG_FILTER_SERVICE, a) == V3MF_EPERM);
    assert(api_register_service(V3MF_PANEL_SERVICE, a) == V3MF_EPERM);
    g_plugins[0].capabilities = V3MF_CAP_GUI;
    g_plugins[1].capabilities = V3MF_CAP_GUI;
    g_plugins[2].capabilities = V3MF_CAP_GUI;
    assert(panel_client_current() == 1 && panel_client_alive(1) && panel_client_alive(2));
    assert(!panel_client_alive(0) && !panel_client_alive(UINT32_MAX));
    object_leave(saved);
    assert(!panel_client_current());
    g_plugins[0].state = V3MF_PLUGIN_LOADING;
    assert(panel_client_current() == 1);
    g_plugins[0].state = V3MF_PLUGIN_LOADED;
    strcpy(g_plugins[2].id, V3MF_PANEL_PROVIDER);
    owner_swap_tls(g_plugins[2].module);
    assert(!api_get_service(V3MF_PANEL_CLIENTS_SERVICE));
    g_plugins[2].capabilities |= V3MF_CAP_GFX;
    assert(api_get_service(V3MF_PANEL_CLIENTS_SERVICE) == &g_panel_clients);
    assert(!api_register_service(V3MF_PANEL_SERVICE, a));
    assert(api_get_service_from(V3MF_PANEL_PROVIDER, V3MF_PANEL_SERVICE) == a);
    assert(!api_unregister_service(V3MF_PANEL_SERVICE));
    strcpy(g_plugins[2].id, "test.independent");
    owner_swap_tls(a);
    assert(!api_register_service("test.a.one", a));
    assert(!api_register_service("test.a.two", a));
    assert(!register_service(g_plugins[1].module, "test.b", a));
    assert(!register_service(g_plugins[2].module, "test.independent", &g_plugins[2]));
    check_worker(a);
    for (int i = 0; i < 512; ++i) assert(!api_run_on_main(queued, NULL));
    assert(api_run_on_main(queued, NULL) == V3MF_EQUOTA);

    host_rollback_and_fault(a, 1, "offline");
    assert(!panel_client_alive(1) && !panel_client_alive(2) && panel_client_alive(3));
    assert(checked == 1 && !g_main_q_count);
    assert(api_run_on_main(queued, NULL) == V3MF_EPERM);
    assert(!g_services[0].in_use && !g_services[1].in_use && !g_services[2].in_use);
    check_worker(NULL);
    TlsFree(g_tls_owner);
    return 0;
}
