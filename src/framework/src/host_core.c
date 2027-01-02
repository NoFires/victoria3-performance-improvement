/*
 * V3ModFramework - Native Host Core Engine (Windows x64 C11)
 *
 * SPDX-License-Identifier: MIT
 *
 * Clean-room implementation supporting:
 *   - Standalone version.dll proxy (V3MF_BUILD_VERSION_PROXY=1)
 *   - Chained partner v3mod_framework.dll (V3MF_BUILD_VERSION_PROXY=0, zero version exports)
 *   - Remote-injected or test-harness host loading (via v3mf_host_init_sync or PeekMessageW IAT hook)
 *   - Dual-channel discovery (plugins/ + enabledMods/native/) with plugin.json & SHA-256 verification
 *   - DAG dependency sorting (Kahn algorithm), capability enforcement, V3NL_PluginInit compatibility
 *   - SEH fault guards, per-owner rollback, crash guard marker, and built-in console commands
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/v3mf.h"
#include "../sdk/v3mf_ini.h"
#include "../sdk/v3mf_safe.h"
#include "../sdk/v3mf_panel_clients.h"
#include "../sdk/v3mf_log_filter.h"
#include "../third_party/minhook/include/MinHook.h"
#include "pe_inspect.h"
#include "plugin_policy.h"
#include "proxy_version.h"
#include "safe_hook.h"
#include "hook_registry.h"
#include "script.h"
#include "lifecycle.h"
#include "startup.h"
#include "gui.h"
#include "data.h"
#include "objects.h"
#include "config.h"
#include "vfs.h"
#include "gui_vars.h"
#include "session_host.h"
#include "gfx.h"
#include "map_overlay.h"
#include "task.h"
#include "memory_diag.h"
#include "host_identity.h"
#include "host_bundled.h"
#include "host_cmdline.h"
#include "host_events.h"
#include "host_log.h"

#if !defined(V3MF_BUILD_VERSION_PROXY)
#define V3MF_BUILD_VERSION_PROXY 0
#endif

/* ============================================================================
 * Constants & Internal Structures
 * ============================================================================ */

#define V3MF_MAX_PLUGINS    128
#define V3MF_MAX_DEPS       16
#define V3MF_MAX_CMDS       256
#define V3MF_MAX_FRAMES     256
#define V3MF_MAX_EVENTS     256
#define V3MF_MAX_SERVICES   128
#define V3MF_MAX_MAIN_QUEUE 512

#define V3MF_CAP_HOOK   (1u << 0)
#define V3MF_CAP_PATCH  (1u << 1)
#define V3MF_CAP_EXEC   (1u << 2)
#define V3MF_CAP_SCRIPT (1u << 3)
#define V3MF_CAP_CONTENT (1u << 4)
#define V3MF_CAP_GUI    (1u << 5)
#define V3MF_CAP_DATA   (1u << 6)
#define V3MF_CAP_CONFIG (1u << 7)
#define V3MF_CAP_ALL    (V3MF_CAP_HOOK | V3MF_CAP_PATCH | V3MF_CAP_EXEC | V3MF_CAP_SCRIPT | V3MF_CAP_CONTENT | V3MF_CAP_GUI | V3MF_CAP_DATA | V3MF_CAP_CONFIG)

#define V3MF_PLUGIN_LOADED   1
#define V3MF_PLUGIN_FAILED   2
#define V3MF_PLUGIN_FAULTED  3
#define V3MF_PLUGIN_SKIPPED  4
#define V3MF_PLUGIN_LOADING  5

typedef DWORD (WINAPI *v3nl_plugin_init_fn)(LPVOID param);
typedef BOOL  (WINAPI *peek_message_w_fn)(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg);
typedef VOID  (NTAPI  *rtl_exit_user_process_fn)(LONG ExitStatus);

typedef struct V3mfDeps {
    char ids[V3MF_MAX_DEPS][128];
    int count;
    int overflow;
} V3mfDeps;

typedef struct V3mfCandidate {
    int                active;
    const char        *source; /* primary, legacy, override or mod */
    int                order_index;
    V3mfPolicy         policy;
    int                bundle_mismatch;
    wchar_t            dll_path_w[1024];
    wchar_t            plugin_dir_w[1024];
    char               plugin_dir_utf8[1024];
    char               id[128];
    char               version[64];
    char               author[128];
    char               description[256];
    char               game_builds[512];
    V3mfDeps deps, optional;
    V3mfPeInspectResult pe;
} V3mfCandidate;

typedef struct V3mfPluginSlot {
    int      in_use;
    int      state;
    int      is_v3nl;
    const char *source;
    const char *reason;
    char     blocked_by[128];
    HMODULE  module;
    uint32_t capabilities;
    int      quota_frames;
    int      quota_events;
    int      quota_commands;
    int      quota_services;
    char     id[128];
    char     version[64];
    char     author[128];
    char     description[256];
    char     plugin_dir_utf8[1024]; /* Immutable after registration */
    char     sha256[65];
    char     path_key[65];
    V3mfDeps deps;
} V3mfPluginSlot;

typedef struct V3mfCmdEntry {
    int             in_use;
    HMODULE         owner;
    char            owner_id[128];
    char            name[64];
    char            help[192];
    v3mf_command_fn fn;
    void           *user;
} V3mfCmdEntry;

typedef struct V3mfFrameEntry {
    int           in_use;
    HMODULE       owner;
    v3mf_frame_fn fn;
    void         *user;
} V3mfFrameEntry;

typedef struct V3mfMainTask {
    HMODULE       owner;
    v3mf_frame_fn fn;
    void         *user;
} V3mfMainTask;

typedef struct V3mfEventEntry {
    int           in_use;
    HMODULE       owner;
    char          name[96];
    v3mf_event_fn fn;
    void         *user;
    const void   *sample_target;
    uint64_t      last_value;
    int           delivered;
} V3mfEventEntry;

typedef struct V3mfServiceEntry {
    int         in_use;
    HMODULE     owner;
    char        name[96];
    const void *table;
} V3mfServiceEntry;

/* ============================================================================
 * Global Host State
 * ============================================================================ */

static HMODULE                  g_self_module = NULL;
enum { HOST_IDLE, HOST_STARTING, HOST_EARLY, HOST_BINDING, HOST_READY };
static volatile LONG            g_phase;
static DWORD                    g_tls_owner = TLS_OUT_OF_INDEXES;
static DWORD                    g_tls_capture = TLS_OUT_OF_INDEXES;
static volatile LONG            g_initialized = 0;
static volatile LONG            g_exit_emitted = 0;

static int                      g_load_mode = V3MF_MODE_REMOTE_INJECTED;
static DWORD                    g_main_thread_id = 0;
static uintptr_t                g_image_base = 0;
static size_t                   g_image_size = 0;
static char                     g_game_version[128] = "unknown";
static char                     g_game_build_id[64] = "00000000-00000000";

static wchar_t                  g_game_dir_w[1024];
static wchar_t                  g_framework_dir_w[1024];
static wchar_t                  g_user_dir_w[1024];
static char                     g_game_dir_utf8[1024];
static char                     g_framework_dir_utf8[1024];
static char                     g_user_dir_utf8[1024];

static char                    *g_ini_text = NULL;
static size_t                   g_ini_len = 0;
static int                      g_default_log_level = V3MF_LOG_INFO;
static int                      g_console_enabled = 0;
static CRITICAL_SECTION         g_log_cs;
static int                      g_log_cs_ready = 0;

static SRWLOCK                  g_plugins_lock = SRWLOCK_INIT;
static V3mfPluginSlot           g_plugins[V3MF_MAX_PLUGINS];

static SRWLOCK                  g_cmd_lock = SRWLOCK_INIT;
static CRITICAL_SECTION         g_cmd_exec_cs;
static int                      g_cmd_exec_cs_ready = 0;
static V3mfCmdEntry             g_cmds[V3MF_MAX_CMDS];

static SRWLOCK                  g_frame_lock = SRWLOCK_INIT;
static V3mfFrameEntry           g_frames[V3MF_MAX_FRAMES];

static SRWLOCK                  g_queue_lock = SRWLOCK_INIT;
static V3mfMainTask             g_main_queue[V3MF_MAX_MAIN_QUEUE];
static uint32_t                 g_main_q_head = 0;
static uint32_t                 g_main_q_tail = 0;
static uint32_t                 g_main_q_count = 0;

static SRWLOCK                  g_event_lock = SRWLOCK_INIT;
static V3mfEventEntry           g_events[V3MF_MAX_EVENTS];
static volatile LONG            g_sample_watchers;

static SRWLOCK                  g_service_lock = SRWLOCK_INIT;
static V3mfServiceEntry         g_services[V3MF_MAX_SERVICES];

static peek_message_w_fn        g_orig_peek_message_w = NULL;
static rtl_exit_user_process_fn g_orig_rtl_exit = NULL;
static V3MF_API                 g_api;

typedef struct V3mfCaptureCtx {
    HMODULE owner;
    v3mf_capture_fn sink;
    void           *user;
} V3mfCaptureCtx;

/* ============================================================================
 * Small UTF-8 / UTF-16 / File Helpers
 * ============================================================================ */

static int w_to_utf8(const wchar_t *ws, char *out, size_t cap) {
    if (!out || cap == 0) return 0;
    out[0] = '\0';
    if (!ws || ws[0] == 0) return 0;
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, (int)cap, NULL, NULL);
    if (n <= 0) {
        out[cap - 1] = '\0';
        return 0;
    }
    return n - 1;
}

static int utf8_to_w(const char *s, wchar_t *out, size_t cap) {
    if (!out || cap == 0) return 0;
    out[0] = 0;
    if (!s || s[0] == '\0') return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, (int)cap);
    if (n <= 0) {
        out[cap - 1] = 0;
        return 0;
    }
    return n - 1;
}

static void ensure_trailing_slash_w(wchar_t *path, size_t cap) {
    size_t len = wcslen(path);
    if (len > 0 && path[len - 1] != L'\\' && path[len - 1] != L'/' && len + 1 < cap) {
        path[len] = L'\\';
        path[len + 1] = 0;
    }
}

static void ensure_trailing_slash_u8(char *path, size_t cap) {
    size_t len = strlen(path);
    if (len > 0 && path[len - 1] != '\\' && path[len - 1] != '/' && len + 1 < cap) {
        path[len] = '\\';
        path[len + 1] = '\0';
    }
}

static void normalize_slashes_w(wchar_t *path) {
    for (size_t i = 0; path[i] != 0; ++i) {
        if (path[i] == L'/') path[i] = L'\\';
    }
}

static void parent_dir_w(const wchar_t *file_path, wchar_t *out_dir, size_t cap) {
    if (!out_dir || cap == 0) return;
    out_dir[0] = 0;
    if (!file_path) return;
    wcsncpy(out_dir, file_path, cap - 1);
    out_dir[cap - 1] = 0;
    size_t len = wcslen(out_dir);
    while (len > 0 && out_dir[len - 1] != L'\\' && out_dir[len - 1] != L'/') {
        --len;
    }
    out_dir[len] = 0;
    ensure_trailing_slash_w(out_dir, cap);
}

static const wchar_t *basename_w(const wchar_t *path) {
    const wchar_t *last = path ? path : L"";
    if (!path) return last;
    for (size_t i = 0; path[i] != 0; ++i) {
        if (path[i] == L'\\' || path[i] == L'/') last = path + i + 1;
    }
    return last;
}

static int file_exists_w(const wchar_t *path) {
    DWORD attr = GetFileAttributesW(path);
    return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static int dir_exists_w(const wchar_t *path) {
    DWORD attr = GetFileAttributesW(path);
    return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

static char *read_entire_file_w(const wchar_t *path, size_t max_bytes, size_t *out_len) {
    if (out_len) *out_len = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < 0 || (uint64_t)fsz.QuadPart > max_bytes) {
        CloseHandle(h);
        return NULL;
    }
    size_t len = (size_t)fsz.QuadPart;
    char *buf = (char *)malloc(len + 1);
    if (!buf) {
        CloseHandle(h);
        return NULL;
    }
    size_t total = 0;
    while (total < len) {
        DWORD chunk = (len - total > 0x100000u) ? 0x100000u : (DWORD)(len - total);
        DWORD got = 0;
        if (!ReadFile(h, buf + total, chunk, &got, NULL) || got == 0) {
            free(buf);
            CloseHandle(h);
            return NULL;
        }
        total += got;
    }
    CloseHandle(h);
    buf[len] = '\0';
    if (out_len) *out_len = len;
    return buf;
}

/* ============================================================================
 * TLS Owner Attribution & SEH Guard
 * ============================================================================ */

static HMODULE owner_swap_tls(HMODULE next_owner) {
    if (g_tls_owner == TLS_OUT_OF_INDEXES) return NULL;
    HMODULE prev = (HMODULE)TlsGetValue(g_tls_owner);
    TlsSetValue(g_tls_owner, (LPVOID)next_owner);
    return prev;
}

static HMODULE resolve_caller_owner(void *retaddr) {
    if (g_tls_owner != TLS_OUT_OF_INDEXES) {
        HMODULE active = (HMODULE)TlsGetValue(g_tls_owner);
        if (active != NULL) return active;
    }
    if (!retaddr) return NULL;
    HMODULE mod = NULL;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)retaddr, &mod)) {
        return mod;
    }
    return NULL;
}

static V3mfPluginSlot *find_plugin_by_module_locked(HMODULE mod) {
    if (!mod) return NULL;
    for (int i = 0; i < V3MF_MAX_PLUGINS; ++i) {
        if (g_plugins[i].in_use && g_plugins[i].module == mod) {
            return &g_plugins[i];
        }
    }
    return NULL;
}

/* The executable is the offline harness (or the game itself). Unknown DLLs
 * and failed plugin owners have no authority to call protected functions. */
static int caller_has_cap(HMODULE owner, uint32_t cap_bit) {
    if (!owner) return 0;
    if (owner == g_self_module || owner == (HMODULE)g_image_base) return 1;
    AcquireSRWLockShared(&g_plugins_lock);
    V3mfPluginSlot *slot = find_plugin_by_module_locked(owner);
    int allowed = slot && !slot->is_v3nl &&
                  (slot->state == V3MF_PLUGIN_LOADING || slot->state == V3MF_PLUGIN_LOADED) &&
                  (!cap_bit || (slot->capabilities & cap_bit));
    ReleaseSRWLockShared(&g_plugins_lock);
    return allowed;
}

static int owner_running(HMODULE owner) {
    return !owner || caller_has_cap(owner, 0);
}

/* Only an active, attributed plugin callback may use privileged services.
 * A cached table, arbitrary worker thread or legacy DLL cannot grant permission. */
static HMODULE active_caller(uint32_t capability) {
    HMODULE owner = resolve_caller_owner(NULL);
    if (!owner) return NULL;
    AcquireSRWLockShared(&g_plugins_lock);
    V3mfPluginSlot *slot = find_plugin_by_module_locked(owner);
    int ok = slot && !slot->is_v3nl && (slot->state == V3MF_PLUGIN_LOADING || slot->state == V3MF_PLUGIN_LOADED) &&
             (slot->capabilities & capability);
    ReleaseSRWLockShared(&g_plugins_lock);
    return ok ? owner : NULL;
}

static HMODULE script_caller(void) { return active_caller(V3MF_CAP_SCRIPT); }
static int data_access(int navigate) {
    if (!active_caller(V3MF_CAP_DATA) || (navigate && (!active_caller(V3MF_CAP_GUI) || !v3mf_gui_service())))
        return V3MF_EPERM;
    return (!g_initialized || v3mf_gui_busy() || v3mf_script_busy()) ? V3MF_EBUSY : V3MF_OK;
}
/* Object references belong to one invocation, including nested dispatch.
 * Only the main thread reads or changes this window. */
typedef struct { HMODULE owner; uint64_t id; } ObjectWindow;
static ObjectWindow g_window;
static uint64_t g_window_serial;

static ObjectWindow object_enter(HMODULE owner) {
    if (GetCurrentThreadId() != g_main_thread_id) return (ObjectWindow){0};
    ObjectWindow saved = g_window;
    g_window = (ObjectWindow){owner, ++g_window_serial};
    return saved;
}

static void object_leave(ObjectWindow saved) {
    if (GetCurrentThreadId() == g_main_thread_id) g_window = saved;
}

static uint64_t object_lifetime(int scripted) {
    if (GetCurrentThreadId() != g_main_thread_id || !g_window.owner ||
        active_caller(V3MF_CAP_DATA) != g_window.owner ||
        (scripted && script_caller() != g_window.owner)) return 0;
    return g_window.id;
}

/* Only the overlay may publish the panel table. A call through it still runs
 * with the consumer's TLS owner. Do not trust a caller-supplied plugin ID. */
static int panel_provider(HMODULE owner) {
    if (!owner) return 0;
    AcquireSRWLockShared(&g_plugins_lock);
    const V3mfPluginSlot *slot = find_plugin_by_module_locked(owner);
    int ok = slot && (slot->capabilities & V3MF_CAP_GFX) && !slot->is_v3nl &&
             (slot->state == V3MF_PLUGIN_LOADING || slot->state == V3MF_PLUGIN_LOADED) &&
             v3mf_ascii_ieq(slot->id, V3MF_PANEL_PROVIDER);
    ReleaseSRWLockShared(&g_plugins_lock);
    return ok;
}

static int panel_client_valid(const V3mfPluginSlot *slot) {
    return slot && slot->in_use && !slot->is_v3nl && (slot->capabilities & V3MF_CAP_GUI) &&
           (slot->state == V3MF_PLUGIN_LOADING || slot->state == V3MF_PLUGIN_LOADED);
}

static uint32_t panel_client_current(void) {
    if (GetCurrentThreadId() != g_main_thread_id) return 0;
    HMODULE owner = resolve_caller_owner(NULL);
    if (!owner) return 0;
    AcquireSRWLockShared(&g_plugins_lock);
    const V3mfPluginSlot *slot = find_plugin_by_module_locked(owner);
    uint32_t token = 0;
    if (panel_client_valid(slot) && (slot->state == V3MF_PLUGIN_LOADING || g_window.owner == owner))
        token = 1u + (uint32_t)(slot - g_plugins);
    ReleaseSRWLockShared(&g_plugins_lock);
    return token;
}

static int panel_client_alive(uint32_t token) {
    if (!token || token > V3MF_MAX_PLUGINS) return 0;
    AcquireSRWLockShared(&g_plugins_lock);
    int ok = panel_client_valid(&g_plugins[token - 1]);
    ReleaseSRWLockShared(&g_plugins_lock);
    return ok;
}

static const V3MF_PanelClients g_panel_clients = {
    sizeof(V3MF_PanelClients), 1u, panel_client_current, panel_client_alive
};

static HMODULE config_caller(void) { return active_caller(V3MF_CAP_CONFIG); }
static int config_busy(void) { return !g_initialized || v3mf_gui_busy() || v3mf_script_busy(); }
static HMODULE gui_caller(void) { return active_caller(V3MF_CAP_GUI); }
static HMODULE content_caller(void) { return active_caller(V3MF_CAP_CONTENT); }
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
static HMODULE gfx_caller(void) { return active_caller(V3MF_CAP_GFX); }
static HMODULE task_caller(void) {
    HMODULE owner = resolve_caller_owner(NULL);
    return (owner && caller_has_cap(owner, 0)) ? owner : NULL;
}
static int is_diagnostics_default_off(const char *id) {
    return v3mf_has_bundle() && id && v3mf_ascii_ieq(id, "v3_diagnostics") &&
           !(GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", NULL, 0) > 1);
}
#endif

static void owner_id_str(HMODULE owner, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!owner) {
        snprintf(out, cap, "host");
        return;
    }
    AcquireSRWLockShared(&g_plugins_lock);
    V3mfPluginSlot *slot = find_plugin_by_module_locked(owner);
    if (slot) {
        snprintf(out, cap, "%s", slot->id);
    } else {
        snprintf(out, cap, "unknown");
    }
    ReleaseSRWLockShared(&g_plugins_lock);
}

/* Forward declaration */
static void write_plugin_report(void);
static void host_rollback_and_fault(HMODULE owner, uint32_t exc_code, const char *stage);
static int invoke_cmd_seh(HMODULE owner, v3mf_command_fn fn, const char *args, void *user, const char *stage);

/* ============================================================================
 * Logging & Console Output
 * ============================================================================ */

static const char *log_level_name(int lvl) {
    switch (lvl) {
        case V3MF_LOG_ERROR: return "ERROR";
        case V3MF_LOG_WARN:  return "WARN ";
        case V3MF_LOG_INFO:  return "INFO ";
        case V3MF_LOG_DEBUG: return "DEBUG";
        case V3MF_LOG_TRACE: return "TRACE";
        default:             return "INFO ";
    }
}

static int parse_log_level_str(const char *s, int fallback) {
    if (!s || s[0] == '\0') return fallback;
    if (v3mf_ascii_ieq(s, "error") || v3mf_ascii_ieq(s, "1")) return V3MF_LOG_ERROR;
    if (v3mf_ascii_ieq(s, "warn")  || v3mf_ascii_ieq(s, "warning") || v3mf_ascii_ieq(s, "2")) return V3MF_LOG_WARN;
    if (v3mf_ascii_ieq(s, "info")  || v3mf_ascii_ieq(s, "3")) return V3MF_LOG_INFO;
    if (v3mf_ascii_ieq(s, "debug") || v3mf_ascii_ieq(s, "4")) return V3MF_LOG_DEBUG;
    if (v3mf_ascii_ieq(s, "trace") || v3mf_ascii_ieq(s, "5")) return V3MF_LOG_TRACE;
    return fallback;
}

static int api_log_level(const char *tag) {
    if (tag && g_ini_text && g_ini_len > 0) {
        char val[32];
        if (v3mf_ini_get_str(g_ini_text, g_ini_len, "log.tags", tag, val, sizeof(val), NULL)) {
            return parse_log_level_str(val, g_default_log_level);
        }
    }
    return g_default_log_level;
}

static void flush_init_log(void) {
    EnterCriticalSection(&g_log_cs);
    v3mf_host_log_flush();
    LeaveCriticalSection(&g_log_cs);
}

static void host_log_v(int level, const char *tag, const char *fmt, va_list ap) {
    if (level > api_log_level(tag)) return;
    char msg[1536];
    vsnprintf(msg, sizeof(msg), fmt ? fmt : "", ap);
    char clean[1536];
    v3mf_sanitize_line(clean, sizeof(clean), msg);

    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[1792];
    int n = snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] [%s] [%s] %s\r\n",
                     (unsigned)st.wHour, (unsigned)st.wMinute,
                     (unsigned)st.wSecond, (unsigned)st.wMilliseconds,
                     log_level_name(level), tag ? tag : "v3mf", clean);
    if (n <= 0) return;
    if ((size_t)n >= sizeof(line)) n = (int)sizeof(line) - 1;

    if (g_log_cs_ready) EnterCriticalSection(&g_log_cs);
    v3mf_host_log_write(line, (size_t)n, level <= V3MF_LOG_WARN);
    if (g_console_enabled) {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut != NULL && hOut != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(hOut, line, (DWORD)n, &written, NULL);
        }
    }
    if (g_log_cs_ready) LeaveCriticalSection(&g_log_cs);
}

static void V3MF_PRINTF(3, 4) api_log(int level, const char *tag, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    host_log_v(level, tag, fmt, ap);
    va_end(ap);
}

static int V3MF_PRINTF(1, 2) api_print(const char *fmt, ...) {
    if (!fmt) return 0;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return -1;

    if (g_tls_capture != TLS_OUT_OF_INDEXES) {
        V3mfCaptureCtx *cap = (V3mfCaptureCtx *)TlsGetValue(g_tls_capture);
        if (cap && cap->sink) {
            /* A capture sink belongs to the requester, even when a built-in
             * command produced the text. Suppress recursive capture in the sink. */
            TlsSetValue(g_tls_capture, NULL);
            invoke_cmd_seh(cap->owner, cap->sink, buf, cap->user, "command_capture");
            TlsSetValue(g_tls_capture, cap);
            return n;
        }
    }

    if (g_log_cs_ready) EnterCriticalSection(&g_log_cs);
    v3mf_host_log_write(buf, strlen(buf), 0);
    if (g_console_enabled) {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut != NULL && hOut != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(hOut, buf, (DWORD)strlen(buf), &written, NULL);
        }
    }
    if (g_log_cs_ready) LeaveCriticalSection(&g_log_cs);
    return n;
}

/* ============================================================================
 * Wildcard Build Matcher & Capability/Dependency Parsers
 * ============================================================================ */

static int wildcard_match_i(const char *pat, const char *str) {
    while (*pat && *str) {
        if (*pat == '*') {
            while (*pat == '*') ++pat;
            if (*pat == '\0') return 1;
            while (*str) {
                if (wildcard_match_i(pat, str)) return 1;
                ++str;
            }
            return 0;
        }
        if (*pat == '?' || v3mf_ascii_tolower((unsigned char)*pat) == v3mf_ascii_tolower((unsigned char)*str)) {
            ++pat;
            ++str;
        } else {
            return 0;
        }
    }
    while (*pat == '*') ++pat;
    return (*pat == '\0' && *str == '\0');
}

static int api_build_matches(const char *build_list) {
    if (!build_list || build_list[0] == '\0') return 1;
    const char *p = build_list;
    while (*p) {
        while (*p == ';' || *p == ',' || *p == ' ' || *p == '\t') ++p;
        if (*p == '\0') break;
        char tok[128];
        size_t n = 0;
        while (*p && *p != ';' && *p != ',' && *p != ' ' && *p != '\t') {
            if (n + 1 < sizeof(tok)) tok[n++] = *p;
            ++p;
        }
        tok[n] = '\0';
        if (wildcard_match_i(tok, g_game_version) || wildcard_match_i(tok, g_game_build_id)) {
            return 1;
        }
    }
    return 0;
}

static uint32_t parse_capabilities(const char *caps) {
    if (!caps || !*caps || v3mf_ascii_ieq(caps, "none")) return 0;
    uint32_t mask = 0;
    const char *p = caps;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';') ++p;
        if (*p == '\0') break;
        char tok[32];
        size_t n = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != ',' && *p != ';') {
            if (n + 1 < sizeof(tok)) tok[n++] = *p;
            ++p;
        }
        tok[n] = '\0';
        if (v3mf_ascii_ieq(tok, "hook"))   mask |= V3MF_CAP_HOOK;
        else if (v3mf_ascii_ieq(tok, "patch"))  mask |= V3MF_CAP_PATCH;
        else if (v3mf_ascii_ieq(tok, "exec"))   mask |= V3MF_CAP_EXEC;
        else if (v3mf_ascii_ieq(tok, "script")) mask |= V3MF_CAP_SCRIPT;
        else if (v3mf_ascii_ieq(tok, "config")) mask |= V3MF_CAP_CONFIG;
        else if (v3mf_ascii_ieq(tok, "data")) mask |= V3MF_CAP_DATA;
        else if (v3mf_ascii_ieq(tok, "gui")) mask |= V3MF_CAP_GUI;
        else if (v3mf_ascii_ieq(tok, "gfx")) mask |= V3MF_CAP_GFX;
        else if (v3mf_ascii_ieq(tok, "content")) mask |= V3MF_CAP_CONTENT;
        else if (v3mf_ascii_ieq(tok, "all") || strcmp(tok, "*") == 0) mask |= V3MF_CAP_ALL;
        else return UINT32_MAX;
    }
    return mask ? mask : UINT32_MAX;
}

static void add_dep_unique(V3mfDeps *deps, const char *id) {
    if (!id || !*id) return;
    for (int i = 0; i < deps->count; ++i) {
        if (v3mf_ascii_ieq(deps->ids[i], id)) return;
    }
    if (deps->count >= V3MF_MAX_DEPS) {
        deps->overflow = 1; /* Never silently discard a required dependency. */
        return;
    }
    snprintf(deps->ids[deps->count++], sizeof(deps->ids[0]), "%s", id);
}

static void parse_dep_list_str(V3mfDeps *deps, const char *list) {
    if (!list || list[0] == '\0') return;
    const char *p = list;
    while (*p) {
        while (*p == ';' || *p == ',' || *p == ' ' || *p == '\t') ++p;
        if (*p == '\0') break;
        char tok[128];
        size_t n = 0;
        while (*p && *p != ';' && *p != ',' && *p != ' ' && *p != '\t') {
            if (n + 1 < sizeof(tok)) tok[n++] = *p;
            ++p;
        }
        tok[n] = '\0';
        add_dep_unique(deps, tok);
    }
}

/* ============================================================================
 * Bounded JSON Decoder (handles \\, \", \/, \uXXXX + UTF-16 surrogate pairs)
 * ============================================================================ */

static void json_skip_ws(const char **pp) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    *pp = p;
}

static int json_hex4(const char *p, uint32_t *out) {
    uint32_t val = 0;
    for (int i = 0; i < 4; ++i) {
        char c = p[i];
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if (d < 0) return 0;
        val = (val << 4) | (uint32_t)d;
    }
    *out = val;
    return 1;
}

static void emit_utf8_codepoint(uint32_t cp, char *out, size_t cap, size_t *pos) {
    if (cp <= 0x7Fu) {
        if (*pos + 1 < cap) out[(*pos)++] = (char)cp;
    } else if (cp <= 0x7FFu) {
        if (*pos + 2 < cap) {
            out[(*pos)++] = (char)(0xC0u | (cp >> 6));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0xFFFFu) {
        if (*pos + 3 < cap) {
            out[(*pos)++] = (char)(0xE0u | (cp >> 12));
            out[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0x10FFFFu) {
        if (*pos + 4 < cap) {
            out[(*pos)++] = (char)(0xF0u | (cp >> 18));
            out[(*pos)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

static int json_parse_string(const char **pp, char *out, size_t cap) {
    const char *p = *pp;
    json_skip_ws(&p);
    if (*p != '"') return 0;
    ++p;
    size_t pos = 0;
    while (*p && *p != '"') {
        if (*p == '\\') {
            ++p;
            char esc = *p++;
            if (esc == '\0') return 0;
            switch (esc) {
                case '"':  if (out && pos + 1 < cap) out[pos++] = '"'; break;
                case '\\': if (out && pos + 1 < cap) out[pos++] = '\\'; break;
                case '/':  if (out && pos + 1 < cap) out[pos++] = '/'; break;
                case 'b':  if (out && pos + 1 < cap) out[pos++] = '\b'; break;
                case 'f':  if (out && pos + 1 < cap) out[pos++] = '\f'; break;
                case 'n':  if (out && pos + 1 < cap) out[pos++] = '\n'; break;
                case 'r':  if (out && pos + 1 < cap) out[pos++] = '\r'; break;
                case 't':  if (out && pos + 1 < cap) out[pos++] = '\t'; break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!json_hex4(p, &cp)) return 0;
                    p += 4;
                    if (cp >= 0xD800u && cp <= 0xDBFFu && p[0] == '\\' && p[1] == 'u') {
                        uint32_t low = 0;
                        if (json_hex4(p + 2, &low) && low >= 0xDC00u && low <= 0xDFFFu) {
                            cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                            p += 6;
                        }
                    }
                    if (out) emit_utf8_codepoint(cp, out, cap, &pos);
                    break;
                }
                default:
                    if (out && pos + 1 < cap) out[pos++] = esc;
                    break;
            }
        } else {
            if (out && pos + 1 < cap) out[pos++] = *p;
            ++p;
        }
    }
    if (*p != '"') return 0;
    ++p;
    if (out && cap > 0) out[pos] = '\0';
    *pp = p;
    return 1;
}

static void json_skip_value(const char **pp, int depth) {
    if (depth > 32) return;
    const char *p = *pp;
    json_skip_ws(&p);
    if (*p == '"') {
        json_parse_string(&p, NULL, 0);
    } else if (*p == '{') {
        ++p;
        json_skip_ws(&p);
        if (*p == '}') { ++p; *pp = p; return; }
        while (*p) {
            if (!json_parse_string(&p, NULL, 0)) break;
            json_skip_ws(&p);
            if (*p != ':') break;
            ++p;
            json_skip_value(&p, depth + 1);
            json_skip_ws(&p);
            if (*p == ',') { ++p; continue; }
            if (*p == '}') { ++p; break; }
            break;
        }
    } else if (*p == '[') {
        ++p;
        json_skip_ws(&p);
        if (*p == ']') { ++p; *pp = p; return; }
        while (*p) {
            json_skip_value(&p, depth + 1);
            json_skip_ws(&p);
            if (*p == ',') { ++p; continue; }
            if (*p == ']') { ++p; break; }
            break;
        }
    } else {
        while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            ++p;
        }
    }
    *pp = p;
}

typedef struct V3mfPluginJson {
    int  valid;
    char id[128];
    char dll[256];
    char dll_sha256[65], json_sha256[65];
    char capabilities[256];
    V3mfDeps deps, optional;
} V3mfPluginJson;

static void parse_plugin_json(const wchar_t *dir_w, V3mfPluginJson *out) {
    memset(out, 0, sizeof(*out));
    wchar_t path_w[1024];
    _snwprintf(path_w, 1024, L"%splugin.json", dir_w);
    path_w[1023] = 0;
    size_t len = 0;
    char *text = read_entire_file_w(path_w, 256u * 1024u, &len);
    if (!text) return;
    if (v3mf_has_bundle()) v3mf_sha256_bytes(text, len, out->json_sha256);

    const char *p = text;
    if (len >= 3 && (unsigned char)p[0] == 0xEFu && (unsigned char)p[1] == 0xBBu && (unsigned char)p[2] == 0xBFu) {
        p += 3;
    }
    json_skip_ws(&p);
    if (*p != '{') { free(text); return; }
    ++p;
    out->valid = 1;

    while (*p) {
        json_skip_ws(&p);
        if (*p == '}') break;
        char key[64];
        if (!json_parse_string(&p, key, sizeof(key))) break;
        json_skip_ws(&p);
        if (*p != ':') break;
        ++p;
        json_skip_ws(&p);

        if (strcmp(key, "id") == 0 && *p == '"') {
            json_parse_string(&p, out->id, sizeof(out->id));
        } else if (strcmp(key, "dll") == 0 && *p == '"') {
            json_parse_string(&p, out->dll, sizeof(out->dll));
        } else if (strcmp(key, "dll_sha256") == 0 && *p == '"') {
            json_parse_string(&p, out->dll_sha256, sizeof(out->dll_sha256));
        } else if (strcmp(key, "capabilities") == 0) {
            if (*p == '"') {
                if (!json_parse_string(&p, out->capabilities, sizeof(out->capabilities))) break;
            } else if (*p == '[') {
                ++p;
                size_t used = 0;
                int bad = 0;
                json_skip_ws(&p);
                while (*p && *p != ']') {
                    char item[256];
                    if (*p != '"' || !json_parse_string(&p, item, sizeof(item))) { bad = 1; break; }
                    size_t n = strlen(item);
                    if (!n || used + n + 1 >= sizeof(out->capabilities)) { bad = 1; break; }
                    if (used) out->capabilities[used++] = ',';
                    memcpy(out->capabilities + used, item, n + 1);
                    used += n;
                    json_skip_ws(&p);
                    if (*p == ']') break;
                    if (*p != ',') { bad = 1; break; }
                    ++p;
                    json_skip_ws(&p);
                }
                if (bad || *p != ']') { strcpy(out->capabilities, "!"); break; }
                if (!used) strcpy(out->capabilities, "none");
                ++p;
            } else {
                strcpy(out->capabilities, "!");
                json_skip_value(&p, 1);
            }
        } else if (strcmp(key, "dependencies") == 0 || strcmp(key, "optional_dependencies") == 0) {
            V3mfDeps *dest = *key == 'o' ? &out->optional : &out->deps;
            if (*p == '[') {
                ++p;
                while (*p) {
                    json_skip_ws(&p);
                    if (*p == ']') { ++p; break; }
                    if (*p == '}') break;
                    if (*p == '"') {
                        char dep[128];
                        if (!json_parse_string(&p, dep, sizeof(dep))) break;
                        add_dep_unique(dest, dep);
                    } else {
                        json_skip_value(&p, 1);
                    }
                    json_skip_ws(&p);
                    if (*p == ',') ++p;
                }
            } else if (*p == '"') {
                char dep_str[512];
                if (json_parse_string(&p, dep_str, sizeof(dep_str))) {
                    parse_dep_list_str(dest, dep_str);
                }
            } else {
                json_skip_value(&p, 1);
            }
        } else {
            json_skip_value(&p, 1);
        }

        json_skip_ws(&p);
        if (*p == ',') ++p;
    }

    free(text);
}

/* ============================================================================
 * Event Bus, Frame Callbacks, Main Queue, Commands & Service Registry
 * ============================================================================ */

static int invoke_frame_seh(HMODULE owner, v3mf_frame_fn fn, void *user, const char *stage) {
    if (!fn || !owner_running(owner)) return 0;
    HMODULE prev = owner_swap_tls(owner);
    ObjectWindow saved = object_enter(owner);
    uint32_t code = 0;
    int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(user);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(user);
#endif
    object_leave(saved);
    owner_swap_tls(prev);
    if (faulted) host_rollback_and_fault(owner, code, stage);
    return faulted;
}

static int invoke_event_seh(HMODULE owner, v3mf_event_fn fn, const char *ev, void *data, void *user) {
    if (!fn || !owner_running(owner)) return 0;
    HMODULE prev = owner_swap_tls(owner);
    ObjectWindow saved = object_enter(owner);
    uint32_t code = 0;
    int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(ev, data, user);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(ev, data, user);
#endif
    object_leave(saved);
    owner_swap_tls(prev);
    if (faulted) host_rollback_and_fault(owner, code, "event_handler");
    return faulted;
}

static int invoke_cmd_seh(HMODULE owner, v3mf_command_fn fn, const char *args, void *user, const char *stage) {
    if (!fn || !owner_running(owner)) return 0;
    HMODULE prev = owner_swap_tls(owner);
    ObjectWindow saved = object_enter(owner);
    uint32_t code = 0;
    int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(args, user);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(args, user);
#endif
    object_leave(saved);
    owner_swap_tls(prev);
    if (faulted) host_rollback_and_fault(owner, code, stage);
    return faulted;
}

static void host_emit_selected(HMODULE target, const char *event_name, void *data) {
    if (!event_name || event_name[0] == '\0') return;
    V3mfEventEntry snap[V3MF_MAX_EVENTS];
    int count = 0;

    AcquireSRWLockShared(&g_event_lock);
    for (int i = 0; i < V3MF_MAX_EVENTS; ++i) {
        if (g_events[i].in_use && !g_events[i].sample_target && (!target || target == g_events[i].owner) &&
            v3mf_ascii_ieq(g_events[i].name, event_name)) {
            snap[count++] = g_events[i];
        }
    }
    ReleaseSRWLockShared(&g_event_lock);

    const int removed = v3mf_ascii_ieq(event_name, V3MF_EVENT_SERVICE_REMOVED);
    const int reset = v3mf_ascii_ieq(event_name, V3MF_EVENT_SESSION_RESET);
    const int lifecycle = v3mf_lifecycle_reserved(event_name);
    const int startup = v3mf_startup_reserved(event_name);
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
    if (reset && data) {
        V3SessionResetEventV1 reset_ev;
        memcpy(&reset_ev, data, sizeof(reset_ev));
        v3mf_map_overlay_on_session_reset(reset_ev.session_gen);
    }
#endif
    for (int i = 0; i < count; ++i) {
        if (!snap[i].fn) continue;
        V3MF_LifecycleEvent copy;
        V3MF_StartupEvent phase;
        V3MF_ServiceRemoved service;
        V3SessionResetEventV1 session;
        if (reset) memcpy(&session, data, sizeof(session));
        if (removed) service = *(const V3MF_ServiceRemoved *)data;
        if (startup) phase = *(const V3MF_StartupEvent *)data;
        if (lifecycle) copy = *(const V3MF_LifecycleEvent *)data;
        if (invoke_event_seh(snap[i].owner, snap[i].fn, event_name,
                             lifecycle ? (void *)&copy : startup ? (void *)&phase :
                             removed ? (void *)&service : reset ? (void *)&session : data, snap[i].user)) {
            /* This owner's registrations have just been rolled back. */
            for (int j = i + 1; j < count; ++j)
                if (snap[j].owner == snap[i].owner) snap[j].fn = NULL;
        }
    }
}

static void host_emit_event(const char *event_name, void *data) {
    host_emit_selected(NULL, event_name, data);
}
static void config_changed(HMODULE owner) {
    host_emit_selected(owner, V3MF_EVENT_CONFIG_CHANGED, NULL);
}

/* Keep names reserved through both notifications. A NULL table in an occupied
 * slot blocks new queries and nested removal, including a fault inside a listener.
 * Service tables are borrowed, not owned or freed by the registry. */
typedef struct {
    V3mfServiceEntry *slots[V3MF_MAX_SERVICES];
    unsigned count;
} ServiceRetirements;

static void retire_owner_services(HMODULE owner, ServiceRetirements *batch) {
    AcquireSRWLockExclusive(&g_service_lock);
    for (int i = 0; i < V3MF_MAX_SERVICES; ++i) {
        V3mfServiceEntry *s = &g_services[i];
        if (s->in_use && s->table && s->owner == owner) {
            s->table = NULL;
            batch->slots[batch->count++] = s;
        }
    }
    ReleaseSRWLockExclusive(&g_service_lock);
}

static void finish_retirements(ServiceRetirements *batch, V3MF_PluginFaultInfo *fault) {
    for (unsigned i = 0; i < batch->count; ++i) {
        V3MF_ServiceRemoved event = {sizeof(event), {0}};
        memcpy(event.name, batch->slots[i]->name, sizeof(event.name));
        host_emit_event(V3MF_EVENT_SERVICE_REMOVED, &event);
    }
    if (fault) host_emit_event(V3MF_EVENT_PLUGIN_FAULTED, fault);
    AcquireSRWLockExclusive(&g_service_lock);
    for (unsigned i = 0; i < batch->count; ++i)
        memset(batch->slots[i], 0, sizeof(*batch->slots[i]));
    ReleaseSRWLockExclusive(&g_service_lock);
}

static void unregister_all_host_resources_for_owner(HMODULE owner, ServiceRetirements *batch) {
    if (!owner) return;
    v3mf_startup_cancel(owner);
    v3mf_script_disable(owner);
    v3mf_gui_disable(owner);
    v3mf_config_disable(owner);
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
    v3mf_vfs_disable(owner);
    v3mf_gui_vars_disable(owner);
    v3mf_gfx_disable(owner);
    v3mf_map_overlay_disable(owner);
    v3mf_task_disable_owner(owner);
#endif

    AcquireSRWLockExclusive(&g_queue_lock);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < g_main_q_count; ++i) {
        V3mfMainTask task = g_main_queue[(g_main_q_head + i) % V3MF_MAX_MAIN_QUEUE];
        if (task.owner != owner) g_main_queue[(g_main_q_head + kept++) % V3MF_MAX_MAIN_QUEUE] = task;
    }
    g_main_q_count = kept;
    g_main_q_tail = (g_main_q_head + kept) % V3MF_MAX_MAIN_QUEUE;
    ReleaseSRWLockExclusive(&g_queue_lock);

    AcquireSRWLockExclusive(&g_cmd_lock);
    for (int i = 0; i < V3MF_MAX_CMDS; ++i) {
        if (g_cmds[i].in_use && g_cmds[i].owner == owner) {
            memset(&g_cmds[i], 0, sizeof(g_cmds[i]));
        }
    }
    ReleaseSRWLockExclusive(&g_cmd_lock);

    AcquireSRWLockExclusive(&g_frame_lock);
    for (int i = 0; i < V3MF_MAX_FRAMES; ++i) {
        if (g_frames[i].in_use && g_frames[i].owner == owner) {
            memset(&g_frames[i], 0, sizeof(g_frames[i]));
        }
    }
    ReleaseSRWLockExclusive(&g_frame_lock);

    AcquireSRWLockExclusive(&g_event_lock);
    for (int i = 0; i < V3MF_MAX_EVENTS; ++i) {
        if (g_events[i].in_use && g_events[i].owner == owner) {
            if (g_events[i].sample_target) InterlockedDecrement(&g_sample_watchers);
            memset(&g_events[i], 0, sizeof(g_events[i]));
        }
    }
    ReleaseSRWLockExclusive(&g_event_lock);

    retire_owner_services(owner, batch);

    AcquireSRWLockExclusive(&g_plugins_lock);
    V3mfPluginSlot *slot = find_plugin_by_module_locked(owner);
    if (slot) {
        slot->quota_frames = 0;
        slot->quota_events = 0;
        slot->quota_commands = 0;
        slot->quota_services = 0;
    }
    ReleaseSRWLockExclusive(&g_plugins_lock);
}

static void host_rollback_and_fault(HMODULE owner, uint32_t exc_code, const char *stage) {
    char pid[128];
    owner_id_str(owner, pid, sizeof(pid));
    api_log(V3MF_LOG_ERROR, "fault", "plugin '%s' faulted in %s (SEH=0x%08X); rolling back",
            pid, stage ? stage : "?", exc_code);

    /* Revoke the whole live dependency chain before releasing any callbacks.
     * Slots are process-lifetime records. Roll back leaves before providers,
     * never call plugin code or MinHook while holding the registry lock. */
    V3mfPluginSlot *failed[V3MF_MAX_PLUGINS];
    int count = 0;
    AcquireSRWLockExclusive(&g_plugins_lock);
    V3mfPluginSlot *slot = find_plugin_by_module_locked(owner);
    if (slot && (slot->state == V3MF_PLUGIN_LOADING || slot->state == V3MF_PLUGIN_LOADED)) {
        slot->state = V3MF_PLUGIN_FAULTED;
        slot->reason = "exception";
        failed[count++] = slot;
        for (int n = 0; n < count; ++n) {
            for (int i = 0; i < V3MF_MAX_PLUGINS; ++i) {
                V3mfPluginSlot *p = &g_plugins[i];
                if (!p->in_use || (p->state != V3MF_PLUGIN_LOADED && p->state != V3MF_PLUGIN_LOADING)) continue;
                for (int d = 0; d < p->deps.count; ++d) {
                    if (!v3mf_ascii_ieq(p->deps.ids[d], failed[n]->id)) continue;
                    p->state = V3MF_PLUGIN_SKIPPED;
                    p->reason = "dependency_failed";
                    memcpy(p->blocked_by, p->deps.ids[d], sizeof(p->blocked_by));
                    failed[count++] = p;
                    break;
                }
            }
        }
    }
    ReleaseSRWLockExclusive(&g_plugins_lock);
    if (slot && !count) return;
    if (slot && !v3mf_policy_fault(g_framework_dir_w, slot->path_key, slot->sha256,
                                   stage ? stage : "unknown", exc_code))
        api_log(V3MF_LOG_ERROR, "guard", "cannot persist quarantine for '%s'", pid);
    ServiceRetirements batch = {0};
    while (count > 1) {
        HMODULE dependent = failed[--count]->module;
        v3mf_hook_rollback_owner(dependent);
        unregister_all_host_resources_for_owner(dependent, &batch);
    }
    v3mf_hook_rollback_owner(owner);
    unregister_all_host_resources_for_owner(owner, &batch);
    if (slot && g_initialized) write_plugin_report();

    V3MF_PluginFaultInfo info;
    info.struct_size = (uint32_t)sizeof(info);
    info.exception_code = exc_code;
    info.plugin_id = pid;
    info.module_handle = (void *)owner;
    info.stage = stage ? stage : "unknown";
    finish_retirements(&batch, &info);
}

/* Sample existing counters only when requested. No plugin executes inside a
 * task detour. Re-check each registration after callbacks (including faults). */
static void deliver_hook_samples(void) {
    static ULONGLONG next_sample;
    static int delivering;
    if (!InterlockedCompareExchange(&g_sample_watchers, 0, 0) || delivering) return;
    ULONGLONG now = GetTickCount64();
    if (now < next_sample) return;
    next_sample = now + 250;
    delivering = 1;
    AcquireSRWLockExclusive(&g_event_lock);
    for (int i = 0; i < V3MF_MAX_EVENTS; ++i) {
        V3mfEventEntry *sub = &g_events[i];
        if (!sub->sample_target) continue;
        V3MF_HookInfo info;
        info.struct_size = sizeof(info);
        if (v3_hook_query(sub->sample_target, &info) != V3MF_OK ||
            info.state != V3MF_HOOK_ACTIVE || !info.counter[0] ||
            (sub->delivered && sub->last_value == info.value)) continue;
        sub->delivered = 1;
        sub->last_value = info.value;
        V3mfEventEntry call = *sub;
        ReleaseSRWLockExclusive(&g_event_lock);
        invoke_event_seh(call.owner, call.fn, V3MF_EVENT_HOOK_SAMPLE, &info, call.user);
        AcquireSRWLockExclusive(&g_event_lock);
    }
    ReleaseSRWLockExclusive(&g_event_lock);
    delivering = 0;
}

static void drain_main_queue_and_frames(void) {
    /* 1. Drain run_on_main tasks */
    for (;;) {
        V3mfMainTask task;
        int has = 0;
        AcquireSRWLockExclusive(&g_queue_lock);
        if (g_main_q_count > 0) {
            task = g_main_queue[g_main_q_head];
            g_main_q_head = (g_main_q_head + 1u) % V3MF_MAX_MAIN_QUEUE;
            g_main_q_count--;
            has = 1;
        }
        ReleaseSRWLockExclusive(&g_queue_lock);
        if (!has) break;
        invoke_frame_seh(task.owner, task.fn, task.user, "run_on_main");
    }

    deliver_hook_samples();

    /* 2. Run on_frame callbacks */
    V3mfFrameEntry snap[V3MF_MAX_FRAMES];
    int count = 0;
    AcquireSRWLockShared(&g_frame_lock);
    for (int i = 0; i < V3MF_MAX_FRAMES; ++i) {
        if (g_frames[i].in_use) {
            snap[count++] = g_frames[i];
        }
    }
    ReleaseSRWLockShared(&g_frame_lock);

    for (int i = 0; i < count; ++i) {
        invoke_frame_seh(snap[i].owner, snap[i].fn, snap[i].user, "on_frame");
    }
}

/* ============================================================================
 * V3MF_API Service Implementations
 * ============================================================================ */

static const char *api_loader_version(void)    { return V3MF_LOADER_SEMVER; }
static int         api_load_mode(void)         { return g_load_mode; }
static uintptr_t   api_image_base(void)        { return g_image_base; }
static size_t      api_image_size(void)        { return g_image_size; }
static const char *api_game_version(void)      { return g_game_version; }
static const char *api_game_build_id(void)     { return g_game_build_id; }
static uint32_t    api_main_thread_id(void)    { return (uint32_t)g_main_thread_id; }
static const char *api_game_dir_utf8(void)     { return g_game_dir_utf8; }
static const char *api_framework_dir_utf8(void){ return g_framework_dir_utf8; }
static const char *api_user_dir_utf8(void)     { return g_user_dir_utf8; }
static const wchar_t *api_game_dir_w(void)     { return g_game_dir_w; }
static const wchar_t *api_framework_dir_w(void){ return g_framework_dir_w; }

static const char *api_plugin_dir_utf8(void) {
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (owner) {
        AcquireSRWLockShared(&g_plugins_lock);
        V3mfPluginSlot *slot = find_plugin_by_module_locked(owner);
        const char *dir = slot ? slot->plugin_dir_utf8 : g_framework_dir_utf8;
        ReleaseSRWLockShared(&g_plugins_lock);
        return dir;
    }
    return g_framework_dir_utf8;
}

static int api_register_command(const char *name, const char *help, v3mf_command_fn fn, void *user) {
    if (!name || name[0] == '\0' || !fn) return V3MF_EARG;
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;

    if (owner) {
        AcquireSRWLockExclusive(&g_plugins_lock);
        V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
        if (ps && ps->quota_commands >= V3MF_QUOTA_COMMANDS) {
            ReleaseSRWLockExclusive(&g_plugins_lock);
            return V3MF_EQUOTA;
        }
        if (ps) ps->quota_commands++;
        ReleaseSRWLockExclusive(&g_plugins_lock);
    }

    AcquireSRWLockExclusive(&g_cmd_lock);
    for (int i = 0; i < V3MF_MAX_CMDS; ++i) {
        if (g_cmds[i].in_use && v3mf_ascii_ieq(g_cmds[i].name, name)) {
            ReleaseSRWLockExclusive(&g_cmd_lock);
            if (owner) {
                AcquireSRWLockExclusive(&g_plugins_lock);
                V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
                if (ps && ps->quota_commands > 0) ps->quota_commands--;
                ReleaseSRWLockExclusive(&g_plugins_lock);
            }
            return V3MF_EEXIST;
        }
    }
    int slot = -1;
    for (int i = 0; i < V3MF_MAX_CMDS; ++i) {
        if (!g_cmds[i].in_use) { slot = i; break; }
    }
    if (slot < 0) {
        ReleaseSRWLockExclusive(&g_cmd_lock);
        if (owner) {
            AcquireSRWLockExclusive(&g_plugins_lock);
            V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
            if (ps && ps->quota_commands > 0) ps->quota_commands--;
            ReleaseSRWLockExclusive(&g_plugins_lock);
        }
        return V3MF_EQUOTA;
    }
    g_cmds[slot].in_use = 1;
    g_cmds[slot].owner = owner;
    owner_id_str(owner, g_cmds[slot].owner_id, sizeof(g_cmds[slot].owner_id));
    snprintf(g_cmds[slot].name, sizeof(g_cmds[slot].name), "%s", name);
    snprintf(g_cmds[slot].help, sizeof(g_cmds[slot].help), "%s", help ? help : "");
    g_cmds[slot].fn = fn;
    g_cmds[slot].user = user;
    ReleaseSRWLockExclusive(&g_cmd_lock);
    return V3MF_OK;
}

static int api_unregister_command(const char *name) {
    if (!name || name[0] == '\0') return V3MF_EARG;
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;
    AcquireSRWLockExclusive(&g_cmd_lock);
    for (int i = 0; i < V3MF_MAX_CMDS; ++i) {
        if (g_cmds[i].in_use && v3mf_ascii_ieq(g_cmds[i].name, name)) {
            if (owner && g_cmds[i].owner != owner) {
                ReleaseSRWLockExclusive(&g_cmd_lock);
                return V3MF_EPERM;
            }
            memset(&g_cmds[i], 0, sizeof(g_cmds[i]));
            ReleaseSRWLockExclusive(&g_cmd_lock);
            if (owner) {
                AcquireSRWLockExclusive(&g_plugins_lock);
                V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
                if (ps && ps->quota_commands > 0) ps->quota_commands--;
                ReleaseSRWLockExclusive(&g_plugins_lock);
            }
            return V3MF_OK;
        }
    }
    ReleaseSRWLockExclusive(&g_cmd_lock);
    return V3MF_ENOTFOUND;
}

static int api_enum_commands(v3mf_enum_cmd_fn fn, void *user) {
    if (!fn) return V3MF_EARG;
    V3mfCmdEntry snap[V3MF_MAX_CMDS];
    int count = 0;
    AcquireSRWLockShared(&g_cmd_lock);
    for (int i = 0; i < V3MF_MAX_CMDS; ++i) {
        if (g_cmds[i].in_use) snap[count++] = g_cmds[i];
    }
    ReleaseSRWLockShared(&g_cmd_lock);
    for (int i = 0; i < count; ++i) {
        fn(snap[i].name, snap[i].help, snap[i].owner_id, user);
    }
    return V3MF_OK;
}

static int exec_command_internal(const char *line) {
    if (!line) return V3MF_EARG;
    while (*line == ' ' || *line == '\t') ++line;
    if (*line == '\0') return V3MF_OK;

    char name[64];
    size_t n = 0;
    while (*line && *line != ' ' && *line != '\t' && *line != '\r' && *line != '\n') {
        if (n + 1 < sizeof(name)) name[n++] = *line;
        ++line;
    }
    name[n] = '\0';
    while (*line == ' ' || *line == '\t') ++line;

    V3mfCmdEntry entry;
    int found = 0;
    AcquireSRWLockShared(&g_cmd_lock);
    for (int i = 0; i < V3MF_MAX_CMDS; ++i) {
        if (g_cmds[i].in_use && v3mf_ascii_ieq(g_cmds[i].name, name)) {
            entry = g_cmds[i];
            found = 1;
            break;
        }
    }
    ReleaseSRWLockShared(&g_cmd_lock);
    if (!found) {
        api_print("Unknown command: %s\n", name);
        return V3MF_ENOTFOUND;
    }

    if (g_cmd_exec_cs_ready) EnterCriticalSection(&g_cmd_exec_cs);
    invoke_cmd_seh(entry.owner, entry.fn, line, entry.user, "command_handler");
    if (g_cmd_exec_cs_ready) LeaveCriticalSection(&g_cmd_exec_cs);
    return V3MF_OK;
}

static int api_exec_command(const char *line) {
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, V3MF_CAP_EXEC)) return V3MF_EPERM;
    return exec_command_internal(line);
}

static int api_exec_capture(const char *line, v3mf_capture_fn sink, void *user) {
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, V3MF_CAP_EXEC)) return V3MF_EPERM;
    if (g_tls_capture == TLS_OUT_OF_INDEXES) return V3MF_EFAIL;
    V3mfCaptureCtx ctx;
    ctx.owner = owner;
    ctx.sink = sink;
    ctx.user = user;
    void *prev = TlsGetValue(g_tls_capture);
    TlsSetValue(g_tls_capture, (LPVOID)&ctx);
    int rc = exec_command_internal(line);
    TlsSetValue(g_tls_capture, prev);
    return rc;
}

static void *api_pattern_scan(const char *pat) { return v3mf_img_pattern_scan(g_image_base, g_image_size, pat); }
static void *api_find_string(const char *s)    { return v3mf_img_find_string(g_image_base, g_image_size, s); }
static void *api_find_xref(const void *t, int i){ return v3mf_img_find_xref(g_image_base, g_image_size, t, i); }
static void *api_function_start(const void *a) { return v3mf_img_function_start(g_image_base, g_image_size, a); }

static int api_hook_safe(void *target, v3mf_hook_fn pre, v3mf_hook_fn post, void *user) {
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, V3MF_CAP_HOOK)) return V3MF_EPERM;
    return v3mf_hook_safe_add(owner, target, pre, post, user);
}

static int api_hook_raw(void *target, void *detour, void **out_original) {
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, V3MF_CAP_HOOK)) return V3MF_EPERM;
    return v3mf_hook_raw_add(owner, target, detour, out_original);
}

static int api_unhook(void *target) {
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, V3MF_CAP_HOOK)) return V3MF_EPERM;
    return v3mf_hook_remove(owner, target);
}

static int api_patch_bytes(void *addr, const void *data, size_t len) {
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, V3MF_CAP_PATCH)) return V3MF_EPERM;
    return v3mf_patch_bytes_apply(owner, addr, data, len);
}

static int api_on_frame(v3mf_frame_fn fn, void *user) {
    if (!fn) return V3MF_EARG;
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;
    if (owner) {
        AcquireSRWLockExclusive(&g_plugins_lock);
        V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
        if (ps && ps->quota_frames >= V3MF_QUOTA_FRAMES) {
            ReleaseSRWLockExclusive(&g_plugins_lock);
            return V3MF_EQUOTA;
        }
        if (ps) ps->quota_frames++;
        ReleaseSRWLockExclusive(&g_plugins_lock);
    }
    AcquireSRWLockExclusive(&g_frame_lock);
    for (int i = 0; i < V3MF_MAX_FRAMES; ++i) {
        if (!g_frames[i].in_use) {
            g_frames[i].in_use = 1;
            g_frames[i].owner = owner;
            g_frames[i].fn = fn;
            g_frames[i].user = user;
            ReleaseSRWLockExclusive(&g_frame_lock);
            return V3MF_OK;
        }
    }
    ReleaseSRWLockExclusive(&g_frame_lock);
    if (owner) {
        AcquireSRWLockExclusive(&g_plugins_lock);
        V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
        if (ps && ps->quota_frames > 0) ps->quota_frames--;
        ReleaseSRWLockExclusive(&g_plugins_lock);
    }
    return V3MF_EQUOTA;
}

static int api_off_frame(v3mf_frame_fn fn, void *user) {
    if (!fn) return V3MF_EARG;
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;
    AcquireSRWLockExclusive(&g_frame_lock);
    for (int i = 0; i < V3MF_MAX_FRAMES; ++i) {
        if (g_frames[i].in_use && g_frames[i].fn == fn && g_frames[i].user == user &&
            (!owner || g_frames[i].owner == owner)) {
            memset(&g_frames[i], 0, sizeof(g_frames[i]));
            ReleaseSRWLockExclusive(&g_frame_lock);
            if (owner) {
                AcquireSRWLockExclusive(&g_plugins_lock);
                V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
                if (ps && ps->quota_frames > 0) ps->quota_frames--;
                ReleaseSRWLockExclusive(&g_plugins_lock);
            }
            return V3MF_OK;
        }
    }
    ReleaseSRWLockExclusive(&g_frame_lock);
    return V3MF_ENOTFOUND;
}

static int api_run_on_main(v3mf_frame_fn fn, void *user) {
    if (!fn) return V3MF_EARG;
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;
    AcquireSRWLockExclusive(&g_queue_lock);
    if (g_main_q_count >= V3MF_MAX_MAIN_QUEUE) {
        ReleaseSRWLockExclusive(&g_queue_lock);
        return V3MF_EQUOTA;
    }
    g_main_queue[g_main_q_tail].owner = owner;
    g_main_queue[g_main_q_tail].fn = fn;
    g_main_queue[g_main_q_tail].user = user;
    g_main_q_tail = (g_main_q_tail + 1u) % V3MF_MAX_MAIN_QUEUE;
    g_main_q_count++;
    ReleaseSRWLockExclusive(&g_queue_lock);
    return V3MF_OK;
}

static int register_event(HMODULE owner, const char *event_name, v3mf_event_fn fn,
                          void *user, const void *sample_target) {
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;
    if (!event_name || event_name[0] == '\0' || !fn) return V3MF_EARG;
    if (owner) {
        AcquireSRWLockExclusive(&g_plugins_lock);
        V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
        if (ps && ps->quota_events >= V3MF_QUOTA_EVENTS) {
            ReleaseSRWLockExclusive(&g_plugins_lock);
            return V3MF_EQUOTA;
        }
        if (ps) ps->quota_events++;
        ReleaseSRWLockExclusive(&g_plugins_lock);
    }
    AcquireSRWLockExclusive(&g_event_lock);
    for (int i = 0; i < V3MF_MAX_EVENTS; ++i) {
        if (!g_events[i].in_use) {
            g_events[i].in_use = 1;
            g_events[i].owner = owner;
            snprintf(g_events[i].name, sizeof(g_events[i].name), "%s", event_name);
            g_events[i].fn = fn;
            g_events[i].user = user;
            g_events[i].sample_target = sample_target;
            if (sample_target) InterlockedIncrement(&g_sample_watchers);
            ReleaseSRWLockExclusive(&g_event_lock);
            return V3MF_OK;
        }
    }
    ReleaseSRWLockExclusive(&g_event_lock);
    if (owner) {
        AcquireSRWLockExclusive(&g_plugins_lock);
        V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
        if (ps && ps->quota_events > 0) ps->quota_events--;
        ReleaseSRWLockExclusive(&g_plugins_lock);
    }
    return V3MF_EQUOTA;
}

static int unregister_event(HMODULE owner, const char *event_name, v3mf_event_fn fn,
                            void *user, const void *sample_target) {
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;
    if (!event_name || !fn) return V3MF_EARG;
    AcquireSRWLockExclusive(&g_event_lock);
    for (int i = 0; i < V3MF_MAX_EVENTS; ++i) {
        if (g_events[i].in_use && v3mf_ascii_ieq(g_events[i].name, event_name) &&
            g_events[i].fn == fn && g_events[i].user == user && g_events[i].sample_target == sample_target &&
            (!owner || g_events[i].owner == owner)) {
            if (sample_target) InterlockedDecrement(&g_sample_watchers);
            memset(&g_events[i], 0, sizeof(g_events[i]));
            ReleaseSRWLockExclusive(&g_event_lock);
            if (owner) {
                AcquireSRWLockExclusive(&g_plugins_lock);
                V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
                if (ps && ps->quota_events > 0) ps->quota_events--;
                ReleaseSRWLockExclusive(&g_plugins_lock);
            }
            return V3MF_OK;
        }
    }
    ReleaseSRWLockExclusive(&g_event_lock);
    return V3MF_ENOTFOUND;
}

static int api_on_event(const char *event_name, v3mf_event_fn fn, void *user) {
    return register_event(resolve_caller_owner(__builtin_return_address(0)), event_name, fn, user, NULL);
}

static int api_off_event(const char *event_name, v3mf_event_fn fn, void *user) {
    return unregister_event(resolve_caller_owner(__builtin_return_address(0)), event_name, fn, user, NULL);
}

static int api_subscribe_hook(const void *target, v3mf_event_fn fn, void *user) {
    V3MF_HookInfo info;
    info.struct_size = sizeof(info);
    int rc = v3_hook_query(target, &info);
    if (rc != V3MF_OK) return rc;
    if (!info.counter[0] || info.state != V3MF_HOOK_ACTIVE) return V3MF_EPERM;
    return register_event(resolve_caller_owner(__builtin_return_address(0)),
                          V3MF_EVENT_HOOK_SAMPLE, fn, user, target);
}

static int api_unsubscribe_hook(const void *target, v3mf_event_fn fn, void *user) {
    if (!target) return V3MF_EARG;
    return unregister_event(resolve_caller_owner(__builtin_return_address(0)),
                            V3MF_EVENT_HOOK_SAMPLE, fn, user, target);
}

static int api_emit_event(const char *event_name, void *data) {
    if (!event_name || event_name[0] == '\0') return V3MF_EARG;
    if (!caller_has_cap(resolve_caller_owner(__builtin_return_address(0)), 0)) return V3MF_EPERM;
    if (v3mf_host_event_reserved(event_name)) return V3MF_EPERM;
    host_emit_event(event_name, data);
    return V3MF_OK;
}

static int register_service(HMODULE owner, const char *service_name, const void *service_table) {
    if (!service_name || service_name[0] == '\0' || !service_table) return V3MF_EARG;
    if (strlen(service_name) >= sizeof(g_services[0].name)) return V3MF_EARG;
    if ((owner != g_self_module && v3mf_ascii_ieq(service_name, V3PERF_LOG_FILTER_SERVICE)) ||
        v3mf_ascii_ieq(service_name, V3MF_PANEL_CLIENTS_SERVICE) ||
        (v3mf_ascii_ieq(service_name, V3MF_PANEL_SERVICE) && !panel_provider(owner))) return V3MF_EPERM;
    if (v3mf_ascii_ieq(service_name, V3MF_SCRIPT_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_CONFIG_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_DATA_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_OBJECTS_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_GUI_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_CONTENT_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_LIFECYCLE_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_VFS_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_GUI_VARS_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_GFX_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_MAP_OVERLAY_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_TASK_SERVICE) ||
        v3mf_ascii_ieq(service_name, V3MF_MEMORY_SERVICE)) return V3MF_EPERM;
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;
    if (owner) {
        AcquireSRWLockExclusive(&g_plugins_lock);
        V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
        if (ps && ps->quota_services >= V3MF_QUOTA_SERVICES) {
            ReleaseSRWLockExclusive(&g_plugins_lock);
            return V3MF_EQUOTA;
        }
        if (ps) ps->quota_services++;
        ReleaseSRWLockExclusive(&g_plugins_lock);
    }
    AcquireSRWLockExclusive(&g_service_lock);
    /* No plugin lock is held when rollback takes the service lock. */
    if (!owner_running(owner)) {
        ReleaseSRWLockExclusive(&g_service_lock);
        return V3MF_EPERM;
    }
    for (int i = 0; i < V3MF_MAX_SERVICES; ++i) {
        if (g_services[i].in_use && v3mf_ascii_ieq(g_services[i].name, service_name)) {
            ReleaseSRWLockExclusive(&g_service_lock);
            if (owner) {
                AcquireSRWLockExclusive(&g_plugins_lock);
                V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
                if (ps && ps->quota_services > 0) ps->quota_services--;
                ReleaseSRWLockExclusive(&g_plugins_lock);
            }
            return V3MF_EEXIST;
        }
    }
    for (int i = 0; i < V3MF_MAX_SERVICES; ++i) {
        if (!g_services[i].in_use) {
            g_services[i].in_use = 1;
            g_services[i].owner = owner;
            snprintf(g_services[i].name, sizeof(g_services[i].name), "%s", service_name);
            g_services[i].table = service_table;
            ReleaseSRWLockExclusive(&g_service_lock);
            return V3MF_OK;
        }
    }
    ReleaseSRWLockExclusive(&g_service_lock);
    if (owner) {
        AcquireSRWLockExclusive(&g_plugins_lock);
        V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
        if (ps && ps->quota_services > 0) ps->quota_services--;
        ReleaseSRWLockExclusive(&g_plugins_lock);
    }
    return V3MF_EQUOTA;
}

static int api_register_service(const char *service_name, const void *service_table) {
    return register_service(resolve_caller_owner(__builtin_return_address(0)), service_name, service_table);
}

V3MF_EXPORT int v3mf_register_host_service(const char *service_name, const void *service_table) {
    if (g_phase != HOST_IDLE) return V3MF_EBUSY;
    return register_service(g_self_module, service_name, service_table);
}

#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
static int register_session_host_service(const char *service_name, const void *service_table) {
    return register_service(g_self_module, service_name, service_table);
}

static void startup_deliver_event(const char *event_name, void *data) {
    host_emit_event(event_name, data);
    if (event_name && v3mf_ascii_ieq(event_name, V3MF_EVENT_VFS_READY)) {
        v3mf_vfs_seal_registration();
    }
}
#endif

static int api_unregister_service(const char *service_name) {
    if (!service_name || service_name[0] == '\0') return V3MF_EARG;
    HMODULE owner = resolve_caller_owner(__builtin_return_address(0));
    if (!caller_has_cap(owner, 0)) return V3MF_EPERM;
    AcquireSRWLockExclusive(&g_service_lock);
    for (int i = 0; i < V3MF_MAX_SERVICES; ++i) {
        if (g_services[i].in_use && v3mf_ascii_ieq(g_services[i].name, service_name)) {
            if (owner && g_services[i].owner != owner) {
                ReleaseSRWLockExclusive(&g_service_lock);
                return V3MF_EPERM;
            }
            if (!g_services[i].table) {
                ReleaseSRWLockExclusive(&g_service_lock);
                return V3MF_EBUSY;
            }
            g_services[i].table = NULL;
            ServiceRetirements batch = {{&g_services[i]}, 1};
            ReleaseSRWLockExclusive(&g_service_lock);
            finish_retirements(&batch, NULL);
            if (owner) {
                AcquireSRWLockExclusive(&g_plugins_lock);
                V3mfPluginSlot *ps = find_plugin_by_module_locked(owner);
                if (ps && ps->quota_services > 0) ps->quota_services--;
                ReleaseSRWLockExclusive(&g_plugins_lock);
            }
            return V3MF_OK;
        }
    }
    ReleaseSRWLockExclusive(&g_service_lock);
    return V3MF_ENOTFOUND;
}

static const void *lookup_service(const char *id, const char *name) {
    const void *table = NULL;
    AcquireSRWLockShared(&g_service_lock);
    for (int i = 0; i < V3MF_MAX_SERVICES; ++i) {
        const V3mfServiceEntry *entry = &g_services[i];
        if (!entry->in_use || !v3mf_ascii_ieq(entry->name, name)) continue;
        /* A fault is visible before the retiring owner can reclaim the slot. */
        if (!id) {
            if (owner_running(entry->owner)) table = entry->table;
        } else {
            AcquireSRWLockShared(&g_plugins_lock);
            const V3mfPluginSlot *slot = find_plugin_by_module_locked(entry->owner);
            if (slot && slot->state == V3MF_PLUGIN_LOADED && v3mf_ascii_ieq(id, slot->id))
                table = entry->table;
            ReleaseSRWLockShared(&g_plugins_lock);
        }
        break;
    }
    ReleaseSRWLockShared(&g_service_lock);
    return table;
}

static const void *api_get_service_from(const char *id, const char *name) {
    return id && *id && name && *name ? lookup_service(id, name) : NULL;
}

static const void *api_get_service(const char *service_name) {
    if (!service_name || service_name[0] == '\0') return NULL;
    if (v3mf_ascii_ieq(service_name, V3MF_PANEL_CLIENTS_SERVICE))
        return panel_provider(resolve_caller_owner(NULL)) ? &g_panel_clients : NULL;
    if (v3mf_ascii_ieq(service_name, V3MF_CONFIG_SERVICE)) return v3mf_config_service();
    if (v3mf_ascii_ieq(service_name, V3MF_OBJECTS_SERVICE))
        return active_caller(V3MF_CAP_DATA) ? v3mf_objects_service() : NULL;
    if (v3mf_ascii_ieq(service_name, V3MF_DATA_SERVICE)) return active_caller(V3MF_CAP_DATA) ? v3mf_data_service() : NULL;
    if (v3mf_ascii_ieq(service_name, V3MF_GUI_SERVICE)) return gui_caller() ? v3mf_gui_service() : NULL;
    if (v3mf_ascii_ieq(service_name, V3MF_CONTENT_SERVICE)) return content_caller() ? v3mf_content_service() : NULL;
    if (v3mf_ascii_ieq(service_name, V3MF_SCRIPT_SERVICE)) return v3mf_script_service();
    if (v3mf_ascii_ieq(service_name, V3MF_LIFECYCLE_SERVICE)) return v3mf_lifecycle_service();
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
    if (v3mf_ascii_ieq(service_name, V3MF_VFS_SERVICE)) return v3mf_vfs_service();
    if (v3mf_ascii_ieq(service_name, V3MF_GUI_VARS_SERVICE)) return v3mf_gui_vars_service();
    if (v3mf_ascii_ieq(service_name, V3MF_GFX_SERVICE)) return v3mf_gfx_service();
    if (v3mf_ascii_ieq(service_name, V3MF_MAP_OVERLAY_SERVICE)) return v3mf_map_overlay_service();
    if (v3mf_ascii_ieq(service_name, V3MF_TASK_SERVICE)) return v3mf_task_service();
    if (v3mf_ascii_ieq(service_name, V3MF_MEMORY_SERVICE)) return v3mf_memory_service();
#endif
    return lookup_service(NULL, service_name);
}

static int api_is_early_init_phase(void) {
    return !g_main_thread_id && (g_phase == HOST_STARTING || g_phase == HOST_EARLY);
}

static void populate_api_table(void) {
    memset(&g_api, 0, sizeof(g_api));
    g_api.api_version        = V3MF_API_VERSION;
    g_api.struct_size        = (uint32_t)sizeof(V3MF_API);
    g_api.loader_version     = api_loader_version;
    g_api.load_mode          = api_load_mode;
    g_api.image_base         = api_image_base;
    g_api.image_size         = api_image_size;
    g_api.game_version       = api_game_version;
    g_api.game_build_id      = api_game_build_id;
    g_api.build_matches      = api_build_matches;
    g_api.main_thread_id     = api_main_thread_id;
    g_api.game_dir_utf8      = api_game_dir_utf8;
    g_api.framework_dir_utf8 = api_framework_dir_utf8;
    g_api.user_dir_utf8      = api_user_dir_utf8;
    g_api.plugin_dir_utf8    = api_plugin_dir_utf8;
    g_api.game_dir_w         = api_game_dir_w;
    g_api.framework_dir_w    = api_framework_dir_w;
    g_api.log                = api_log;
    g_api.log_level          = api_log_level;
    g_api.print              = api_print;
    g_api.register_command   = api_register_command;
    g_api.unregister_command = api_unregister_command;
    g_api.enum_commands      = api_enum_commands;
    g_api.exec_command       = api_exec_command;
    g_api.exec_capture       = api_exec_capture;
    g_api.pattern_scan       = api_pattern_scan;
    g_api.find_string        = api_find_string;
    g_api.find_xref          = api_find_xref;
    g_api.function_start     = api_function_start;
    g_api.hook_safe          = api_hook_safe;
    g_api.hook_raw           = api_hook_raw;
    g_api.unhook             = api_unhook;
    g_api.patch_bytes        = api_patch_bytes;
    g_api.on_frame           = api_on_frame;
    g_api.off_frame          = api_off_frame;
    g_api.run_on_main        = api_run_on_main;
    g_api.on_event           = api_on_event;
    g_api.off_event          = api_off_event;
    g_api.emit_event         = api_emit_event;
    g_api.register_service   = api_register_service;
    g_api.unregister_service = api_unregister_service;
    g_api.get_service        = api_get_service;
    g_api.query_hook         = v3_hook_query;
    g_api.enum_hooks         = v3_hook_enum;
    g_api.subscribe_hook     = api_subscribe_hook;
    g_api.unsubscribe_hook   = api_unsubscribe_hook;
    g_api.exe_sha256         = api_exe_sha256;
    g_api.exe_size           = api_exe_size;
    g_api.is_early_init_phase = api_is_early_init_phase;
    g_api.get_service_from    = api_get_service_from;
}

/* ============================================================================
 * Built-in Console Commands & Optional Console Thread
 * ============================================================================ */

static void help_enum_cb(const char *name, const char *help, const char *owner_id, void *user) {
    (void)user;
    api_print("  %-18s [%s] %s\n", name, owner_id ? owner_id : "host", help ? help : "");
}

static void cmd_help(const char *args, void *user) {
    (void)args; (void)user;
    api_print("V3ModFramework %s commands:\n", V3MF_LOADER_SEMVER);
    api_enum_commands(help_enum_cb, NULL);
}

static void cmd_version(const char *args, void *user) {
    (void)args; (void)user;
    api_print("V3ModFramework %s (API v%u, mode=%d, game=%s, build=%s)\n",
              V3MF_LOADER_SEMVER, V3MF_API_VERSION, g_load_mode, g_game_version, g_game_build_id);
}

static const char *plugin_state_name(int state) {
    switch (state) {
    case V3MF_PLUGIN_LOADED: return "LOADED";
    case V3MF_PLUGIN_FAILED: return "FAILED";
    case V3MF_PLUGIN_FAULTED: return "FAULTED";
    case V3MF_PLUGIN_SKIPPED: return "SKIPPED";
    default: return "LOADING";
    }
}

static void cmd_plugins(const char *args, void *user) {
    (void)args; (void)user;
    int n = 0;
    for (int i = 0; i < V3MF_MAX_PLUGINS; ++i) {
        char line[512];
        AcquireSRWLockShared(&g_plugins_lock);
        const V3mfPluginSlot *p = &g_plugins[i];
        int used = p->in_use;
        if (used) {
            snprintf(line, sizeof(line), "  %-28s v%-10s %-8s [%s]%s %s%s%s\n",
                     p->id, p->version[0] ? p->version : "?", plugin_state_name(p->state),
                     p->source, p->is_v3nl ? " [v3nl-compat]" : "", p->reason,
                     p->blocked_by[0] ? " " : "", p->blocked_by);
        }
        ReleaseSRWLockShared(&g_plugins_lock);
        /* api_print may call a plugin's capture sink and trigger rollback. */
        if (used) {
            ++n;
            api_print("%s", line);
        }
    }
    api_print("Total plugins tracked: %d\n", n);
}

static void cmd_loglevel(const char *args, void *user) {
    (void)user;
    if (!args || args[0] == '\0') {
        api_print("Current log level: %s (%d)\n", log_level_name(g_default_log_level), g_default_log_level);
        return;
    }
    g_default_log_level = parse_log_level_str(args, g_default_log_level);
    api_print("Log level set to: %s (%d)\n", log_level_name(g_default_log_level), g_default_log_level);
}

typedef struct V3mfReloadReq {
    char id[128];
    int  has_id;
} V3mfReloadReq;

static void reload_on_main_cb(void *user) {
    V3mfReloadReq *req = (V3mfReloadReq *)user;
    void *data = (req && req->has_id) ? (void *)req->id : NULL;
    host_emit_event(V3MF_EVENT_CONFIG_RELOAD, data);
    free(req);
}

static void cmd_reload(const char *args, void *user) {
    (void)user;
    if (GetCurrentThreadId() == g_main_thread_id) {
        void *data = (args && args[0] != '\0') ? (void *)args : NULL;
        host_emit_event(V3MF_EVENT_CONFIG_RELOAD, data);
        api_print("Emitted %s%s%s\n", V3MF_EVENT_CONFIG_RELOAD,
                  data ? " for " : "", data ? (const char *)data : "");
        return;
    }
    V3mfReloadReq *req = (V3mfReloadReq *)calloc(1, sizeof(V3mfReloadReq));
    if (req && args && args[0] != '\0') {
        snprintf(req->id, sizeof(req->id), "%s", args);
        req->has_id = 1;
    }
    if (api_run_on_main(reload_on_main_cb, req) != V3MF_OK) {
        free(req);
    } else {
        api_print("Queued %s on main thread\n", V3MF_EVENT_CONFIG_RELOAD);
    }
}

static DWORD WINAPI console_reader_thread(LPVOID param) {
    (void)param;
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    if (hIn == NULL || hIn == INVALID_HANDLE_VALUE) return 0;
    char line[512];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(hIn, line, (DWORD)(sizeof(line) - 1), &got, NULL) || got == 0) {
            break;
        }
        line[got] = '\0';
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) line[--len] = '\0';
        if (len > 0) exec_command_internal(line);
    }
    return 0;
}

/* ============================================================================
 * Dual-Channel Plugin Discovery, Inspection & DAG Topological Sort
 * ============================================================================ */

static void derive_id_from_dll_w(const wchar_t *dll_path_w, char out_id[128]) {
    char base[128];
    w_to_utf8(basename_w(dll_path_w), base, sizeof(base));
    size_t len = strlen(base);
    if (len > 4 && v3mf_ascii_ieq(base + len - 4, ".dll")) {
        base[len - 4] = '\0';
    }
    size_t j = 0;
    for (size_t i = 0; base[i] != '\0' && j + 1 < 128; ++i) {
        unsigned char c = (unsigned char)base[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') {
            out_id[j++] = (char)c;
        } else {
            out_id[j++] = '_';
        }
    }
    out_id[j] = '\0';
    if (out_id[0] == '\0') snprintf(out_id, 128, "unnamed_plugin");
}

static void register_candidate(V3mfCandidate *cands, int *cand_count, int *order_seq,
                               const wchar_t *dll_path_w, const wchar_t *dir_w,
                               const V3mfPluginJson *pj, const char *source) {
    char path_u8[1024];
    w_to_utf8(dll_path_w, path_u8, sizeof(path_u8));

    V3mfPeInspectResult pe;
    if (v3mf_pe_inspect_file(dll_path_w, &pe) != V3MF_OK) {
        api_log(V3MF_LOG_WARN, "discover", "rejected '%s': %s", path_u8, pe.error);
        return;
    }

    if (pj && pj->valid && pj->dll_sha256[0] != '\0') {
        if (!v3mf_ascii_ieq(pj->dll_sha256, pe.sha256)) {
            api_log(V3MF_LOG_ERROR, "discover", "SHA-256 mismatch for '%s' (expected %s, got %s)",
                    path_u8, pj->dll_sha256, pe.sha256);
            v3mf_pe_inspect_close(&pe);
            return;
        }
    }

    V3mfCandidate c;
    memset(&c, 0, sizeof(c));
    c.active = 1;
    c.source = source;
    c.order_index = (*order_seq)++;
    c.pe = pe;
    wcsncpy(c.dll_path_w, dll_path_w, 1023);
    wcsncpy(c.plugin_dir_w, dir_w, 1023);
    ensure_trailing_slash_w(c.plugin_dir_w, 1024);
    w_to_utf8(c.plugin_dir_w, c.plugin_dir_utf8, sizeof(c.plugin_dir_utf8));
    ensure_trailing_slash_u8(c.plugin_dir_utf8, sizeof(c.plugin_dir_utf8));

    if (pe.has_manifest && pe.id[0] != '\0') {
        snprintf(c.id, sizeof(c.id), "%s", pe.id);
    } else if (pj && pj->valid && pj->id[0] != '\0') {
        snprintf(c.id, sizeof(c.id), "%s", pj->id);
    } else {
        derive_id_from_dll_w(dll_path_w, c.id);
    }

    snprintf(c.version, sizeof(c.version), "%s", pe.version[0] ? pe.version : "0.0.0");
    snprintf(c.author, sizeof(c.author), "%s", pe.author);
    snprintf(c.description, sizeof(c.description), "%s", pe.description);
    snprintf(c.game_builds, sizeof(c.game_builds), "%s", pe.game_builds);
    v3mf_policy_key(&c.policy, c.dll_path_w);
    if (pe.has_v3mf_load) {
        uint32_t binary_caps = parse_capabilities(pe.has_manifest ? pe.capabilities : NULL);
        uint32_t file_caps = parse_capabilities(pj && pj->valid ? pj->capabilities : NULL);
        c.policy.requested = pe.has_manifest && pe.capabilities[0] ? binary_caps : file_caps;
        if (binary_caps == UINT32_MAX || file_caps == UINT32_MAX ||
            ((binary_caps ^ file_caps) & V3MF_CAP_GFX))
            c.policy.requested = UINT32_MAX;
    }

    if (pe.has_manifest && pe.dependencies[0] != '\0') {
        parse_dep_list_str(&c.deps, pe.dependencies);
    }
    if (pj && pj->valid) {
        c.optional = pj->optional;
        if (pj->deps.overflow) c.deps.overflow = 1;
        for (int i = 0; i < pj->deps.count; ++i) {
            add_dep_unique(&c.deps, pj->deps.ids[i]);
        }
    }

    if (v3mf_has_bundle() && g_load_mode == V3MF_MODE_BUNDLED_HOST) {
        char stem[128];
        derive_id_from_dll_w(dll_path_w, stem);
        int reserved = v3mf_bundle_id(c.id);
        const wchar_t *bundle_root = v3mf_bundle_root(g_game_dir_w);
        if (!reserved && !strcmp(source, "primary") && bundle_root && v3mf_bundle_id(stem)) {
            wchar_t expected[1024];
            int n = swprintf(expected, 1024, L"%ls%ls\\plugins\\%hs\\%hs.dll", g_game_dir_w, bundle_root, stem, stem);
            reserved = n > 0 && n < 1024 && !_wcsicmp(expected, dll_path_w);
        }
        if (reserved) {
            c.policy.bundled = !strcmp(source, "primary") && pj && pj->valid &&
                !strpbrk(pj->dll, "/\\") &&
                v3mf_bundled_plugin(g_game_dir_w, c.dll_path_w, &c.pe, pj->json_sha256);
            c.bundle_mismatch = !c.policy.bundled;
        }
    }

    /* Deduplication: global plugins/ > mod native/; later mod > earlier mod */
    for (int i = 0; i < *cand_count; ++i) {
        if (!cands[i].active) continue;
        if (v3mf_ascii_ieq(cands[i].id, c.id)) {
            if (cands[i].policy.bundled || (strcmp(cands[i].source, "mod") && !strcmp(c.source, "mod"))) {
                api_log(V3MF_LOG_INFO, "discover", "keeping global plugin '%s' over mod copy '%s'", c.id, path_u8);
                v3mf_pe_inspect_close(&c.pe);
                return;
            }
            api_log(V3MF_LOG_INFO, "discover", "overriding earlier '%s' with '%s'", c.id, path_u8);
            v3mf_pe_inspect_close(&cands[i].pe);
            cands[i] = c;
            return;
        }
    }

    if (*cand_count >= V3MF_MAX_PLUGINS) {
        api_log(V3MF_LOG_WARN, "discover", "plugin limit reached (%d), skipping '%s'", V3MF_MAX_PLUGINS, c.id);
        v3mf_pe_inspect_close(&c.pe);
        return;
    }
    cands[(*cand_count)++] = c;
}

static void scan_dir_for_plugins(V3mfCandidate *cands, int *cand_count, int *order_seq,
                                 const wchar_t *base_dir_w, const char *source, const wchar_t *already_seen) {
    if (!dir_exists_w(base_dir_w)) return;

    wchar_t dir_w[1024];
    wcsncpy(dir_w, base_dir_w, 1023);
    dir_w[1023] = 0;
    ensure_trailing_slash_w(dir_w, 1024);

    /* If plugin.json exists in this directory and names a safe relative DLL, inspect that first */
    wchar_t json_dll_w[1024];
    json_dll_w[0] = 0;
    V3mfPluginJson pj;
    parse_plugin_json(dir_w, &pj);
    if (pj.valid && pj.dll[0] != '\0') {
        if (!v3mf_path_is_safe_rel(pj.dll)) {
            api_log(V3MF_LOG_WARN, "discover", "unsafe plugin.json dll path rejected: %s", pj.dll);
        } else {
            wchar_t rel_w[512];
            utf8_to_w(pj.dll, rel_w, 512);
            normalize_slashes_w(rel_w);
            _snwprintf(json_dll_w, 1024, L"%s%s", dir_w, rel_w);
            json_dll_w[1023] = 0;
            const wchar_t *suffix = wcsrchr(json_dll_w, L'.');
            if (suffix && !_wcsicmp(suffix, L".dll") && file_exists_w(json_dll_w) &&
                (!already_seen || _wcsicmp(already_seen, json_dll_w))) {
                wchar_t actual_dir_w[1024];
                parent_dir_w(json_dll_w, actual_dir_w, 1024);
                register_candidate(cands, cand_count, order_seq, json_dll_w, actual_dir_w, &pj, source);
            }
        }
    }

    wchar_t pat_w[1024];
    _snwprintf(pat_w, 1024, L"%s*", dir_w);
    pat_w[1023] = 0;

    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pat_w, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        wchar_t full_w[1024];
        _snwprintf(full_w, 1024, L"%s%s", dir_w, fd.cFileName);
        full_w[1023] = 0;

        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (!already_seen) {
                /* The root manifest may name a DLL in this child. Never register
                 * it twice or drop its hash and dependencies on the second pass. */
                scan_dir_for_plugins(cands, cand_count, order_seq, full_w, source, json_dll_w);
            }
        } else {
            size_t fn_len = wcslen(fd.cFileName);
            if (fn_len > 4 && _wcsicmp(fd.cFileName + fn_len - 4, L".dll") == 0) {
                if ((json_dll_w[0] && !_wcsicmp(full_w, json_dll_w)) ||
                    (already_seen && !_wcsicmp(full_w, already_seen))) {
                    continue; /* Already processed via plugin.json */
                }
                const V3mfPluginJson *use_pj = (pj.valid && pj.dll[0] == '\0') ? &pj : NULL;
                register_candidate(cands, cand_count, order_seq, full_w, dir_w, use_pj, source);
            }
        }
    } while (FindNextFileW(hf, &fd));

    FindClose(hf);
}

static void scan_enabled_mods(V3mfCandidate *cands, int *cand_count, int *order_seq) {
    wchar_t cl_path_w[1024];
    _snwprintf(cl_path_w, 1024, L"%scontent_load.json", g_user_dir_w);
    cl_path_w[1023] = 0;

    size_t len = 0;
    char *text = read_entire_file_w(cl_path_w, 8u * 1024u * 1024u, &len);
    if (!text) {
        api_log(V3MF_LOG_DEBUG, "discover", "content_load.json not found; skipping mod native/ scan");
        return;
    }

    const char *p = text;
    if (len >= 3 && (unsigned char)p[0] == 0xEFu && (unsigned char)p[1] == 0xBBu && (unsigned char)p[2] == 0xBFu) {
        p += 3;
    }
    json_skip_ws(&p);
    if (*p != '{') { free(text); return; }
    ++p;

    while (*p) {
        json_skip_ws(&p);
        if (*p == '}') break;
        char key[64];
        if (!json_parse_string(&p, key, sizeof(key))) break;
        json_skip_ws(&p);
        if (*p != ':') break;
        ++p;
        json_skip_ws(&p);

        if (strcmp(key, "enabledMods") == 0 && *p == '[') {
            ++p;
            while (*p) {
                json_skip_ws(&p);
                if (*p == ']') { ++p; break; }
                if (*p == '}') break;
                int mod_enabled = 1;
                char mod_path_u8[1024];
                mod_path_u8[0] = '\0';

                if (*p == '{') {
                    ++p;
                    while (*p) {
                        json_skip_ws(&p);
                        if (*p == '}') { ++p; break; }
                        char mk[64];
                        if (!json_parse_string(&p, mk, sizeof(mk))) break;
                        json_skip_ws(&p);
                        if (*p != ':') break;
                        ++p;
                        json_skip_ws(&p);
                        if (strcmp(mk, "path") == 0 && *p == '"') {
                            json_parse_string(&p, mod_path_u8, sizeof(mod_path_u8));
                        } else if (strcmp(mk, "enabled") == 0) {
                            const char *value = p;
                            json_skip_value(&p, 2);
                            mod_enabled = (p - value == 4 && !strncmp(value, "true", 4)) ||
                                          (p - value == 1 && *value == '1');
                        } else {
                            json_skip_value(&p, 2);
                        }
                        json_skip_ws(&p);
                        if (*p == ',') ++p;
                    }
                } else if (*p == '"') {
                    json_parse_string(&p, mod_path_u8, sizeof(mod_path_u8));
                } else {
                    json_skip_value(&p, 1);
                }

                if (mod_enabled && mod_path_u8[0] != '\0') {
                    wchar_t mod_w[1024];
                    utf8_to_w(mod_path_u8, mod_w, 1024);
                    normalize_slashes_w(mod_w);
                    int is_abs = ((mod_w[0] != 0 && mod_w[1] == L':') ||
                                  (mod_w[0] == L'\\' && mod_w[1] == L'\\'));
                    wchar_t full_mod_w[1024];
                    if (is_abs) {
                        wcsncpy(full_mod_w, mod_w, 1023);
                        full_mod_w[1023] = 0;
                    } else {
                        _snwprintf(full_mod_w, 1024, L"%s%s", g_user_dir_w, mod_w);
                        full_mod_w[1023] = 0;
                    }
                    ensure_trailing_slash_w(full_mod_w, 1024);
                    wchar_t native_w[1024];
                    _snwprintf(native_w, 1024, L"%snative\\", full_mod_w);
                    native_w[1023] = 0;
                    scan_dir_for_plugins(cands, cand_count, order_seq, native_w, "mod", NULL);
                }

                json_skip_ws(&p);
                if (*p == ',') ++p;
            }
        } else {
            json_skip_value(&p, 1);
        }

        json_skip_ws(&p);
        if (*p == ',') ++p;
    }

    free(text);
}

static void record_plugin_slot(const V3mfCandidate *c, HMODULE mod, int state,
                               const char *reason, const char *blocked_by) {
    AcquireSRWLockExclusive(&g_plugins_lock);
    for (int i = 0; i < V3MF_MAX_PLUGINS; ++i) {
        if (!g_plugins[i].in_use) {
            g_plugins[i].in_use = 1;
            g_plugins[i].state = state;
            g_plugins[i].source = c->source;
            memcpy(g_plugins[i].path_key, c->policy.path_key, sizeof(c->policy.path_key));
            g_plugins[i].deps = c->deps;
            g_plugins[i].reason = reason;
            if (blocked_by) snprintf(g_plugins[i].blocked_by, sizeof(g_plugins[i].blocked_by), "%s", blocked_by);
            g_plugins[i].is_v3nl = (!c->pe.has_v3mf_load && c->pe.has_v3nl_init);
            g_plugins[i].module = mod;
            g_plugins[i].capabilities = c->policy.granted;
            snprintf(g_plugins[i].id, sizeof(g_plugins[i].id), "%s", c->id);
            snprintf(g_plugins[i].version, sizeof(g_plugins[i].version), "%s", c->version);
            snprintf(g_plugins[i].author, sizeof(g_plugins[i].author), "%s", c->author);
            snprintf(g_plugins[i].description, sizeof(g_plugins[i].description), "%s", c->description);
            snprintf(g_plugins[i].plugin_dir_utf8, sizeof(g_plugins[i].plugin_dir_utf8), "%s", c->plugin_dir_utf8);
            v3mf_config_track(mod, c->id, c->version, c->author, c->description,
                              c->deps.ids, c->deps.count, reason, blocked_by);
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
            if (is_diagnostics_default_off(c->id)) v3mf_config_set_default(c->id, 0);
#endif
            snprintf(g_plugins[i].sha256, sizeof(g_plugins[i].sha256), "%s", c->pe.sha256);
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_plugins_lock);
}

static void skip_plugin(V3mfCandidate *c, const char *reason, const char *blocked_by) {
    record_plugin_slot(c, NULL, V3MF_PLUGIN_SKIPPED, reason, blocked_by);
    v3mf_pe_inspect_close(&c->pe);
    c->active = 0;
}

/* The DAG only proves presence and ordering. Check actual entry-point results
 * before mapping a dependent DLL, including any fault raised during startup. */
static const char *unavailable_dependency(const V3mfCandidate *c) {
    if (!c->deps.count) return NULL;
    const char *missing = NULL;
    AcquireSRWLockShared(&g_plugins_lock);
    for (int i = 0; i < c->deps.count; ++i) {
        const char *dep = c->deps.ids[i];
        int ready = 0;
        for (int j = 0; j < V3MF_MAX_PLUGINS; ++j) {
            const V3mfPluginSlot *p = &g_plugins[j];
            if (p->in_use && v3mf_ascii_ieq(p->id, dep)) {
                ready = (p->state == V3MF_PLUGIN_LOADED);
                break;
            }
        }
        if (!ready) { missing = dep; break; }
    }
    ReleaseSRWLockShared(&g_plugins_lock);
    return missing;
}

static int finish_plugin_init(HMODULE mod, int success) {
    AcquireSRWLockExclusive(&g_plugins_lock);
    V3mfPluginSlot *p = find_plugin_by_module_locked(mod);
    /* A nested callback may already have faulted and rolled back this owner. */
    if (p && p->state == V3MF_PLUGIN_LOADING) {
        p->state = success ? V3MF_PLUGIN_LOADED : V3MF_PLUGIN_FAILED;
        p->reason = success ? "" : "init";
    }
    int loaded = p && p->state == V3MF_PLUGIN_LOADED;
    ReleaseSRWLockExclusive(&g_plugins_lock);
    if (!loaded) {
        v3mf_hook_rollback_owner(mod);
        ServiceRetirements batch = {0};
        unregister_all_host_resources_for_owner(mod, &batch);
        finish_retirements(&batch, NULL);
    }
    return loaded;
}

static int call_v3mf_load_seh(HMODULE mod, v3mf_plugin_load_fn fn, uint32_t *out_code, int *out_rc) {
    HMODULE prev = owner_swap_tls(mod);
    uint32_t code = 0;
    int faulted = 0;
    int rc = V3MF_EFAIL;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        rc = fn(&g_api);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    rc = fn(&g_api);
#endif
    owner_swap_tls(prev);
    if (out_code) *out_code = code;
    if (out_rc) *out_rc = rc;
    return faulted;
}

static int call_v3nl_init_seh(HMODULE mod, v3nl_plugin_init_fn fn, uint32_t *out_code, DWORD *out_rc) {
    HMODULE prev = owner_swap_tls(mod);
    uint32_t code = 0;
    int faulted = 0;
    DWORD rc = 1;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        rc = fn(NULL);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    rc = fn(NULL);
#endif
    owner_swap_tls(prev);
    if (out_code) *out_code = code;
    if (out_rc) *out_rc = rc;
    return faulted;
}

/* Bounded, path-free startup report for the offline manager. Publish only a
 * complete generation. Failure to write diagnostics must never affect loading. */
static void write_plugin_snapshot(void) {
    wchar_t path[1024], tmp[1024];
    if (wcslen(g_framework_dir_w) + 40 >= 1024) return;
    _snwprintf(path, 1024, L"%splugins.last.tsv", g_framework_dir_w);
    _snwprintf(tmp, 1024, L"%splugins.last.%lu.tmp", g_framework_dir_w, (unsigned long)GetCurrentProcessId());
    const size_t cap = 128 + V3MF_MAX_PLUGINS * 512u;
    char *buf = (char *)malloc(cap);
    if (!buf) return;
    size_t used = (size_t)snprintf(buf, cap, "source\tsha256\tpath_key\tstate\treason\tid\tblocked_by\n");
    AcquireSRWLockShared(&g_plugins_lock);
    for (int i = 0; i < V3MF_MAX_PLUGINS; ++i) {
        const V3mfPluginSlot *p = &g_plugins[i];
        if (!p->in_use) continue;
        char id[128], dep[128];
        v3mf_sanitize_line(id, sizeof(id), p->id);
        v3mf_sanitize_line(dep, sizeof(dep), p->blocked_by);
        int n = snprintf(buf + used, cap - used, "%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
                         p->source, p->sha256, p->path_key, plugin_state_name(p->state), p->reason, id, dep);
        if (n < 0 || (size_t)n >= cap - used) { used = 0; break; }
        used += (size_t)n;
    }
    ReleaseSRWLockShared(&g_plugins_lock);
    if (used) {
        FILE *fp = _wfopen(tmp, L"wb");
        if (fp) {
            int ok = fwrite(buf, 1, used, fp) == used;
            if (fclose(fp) || !ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(tmp);
            }
        }
    }
    free(buf);
}

static void write_plugin_report(void) {
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    write_plugin_snapshot();
    ReleaseSRWLockExclusive(&lock);
}

/* Keep inspected candidates (including their file handles) until the main
 * phase has consumed the same immutable plan. Only the phase owner writes. */
static struct {
    V3mfCandidate *items;
    int count, order[V3MF_MAX_PLUGINS], length, early, content, gui, third_party;
} plan;

static void discover_plugins(int early) {
    V3mfCandidate *cands = (V3mfCandidate *)calloc(V3MF_MAX_PLUGINS, sizeof(V3mfCandidate));
    if (!cands) return;
    int cand_count = 0;
    int order_seq = 0;

    /* Channel 1 (global, higher priority than mod native/):
     * Scan legacy plugins first, then primary active-root plugins last so
     * primary entries win deduplication. A bundled host residing under
     * binaries\V3ModFramework\ promotes V3ModFramework\plugins\ to primary
     * and treats V3Performance\plugins\ as legacy; Gen 2 and SDK/proxy modes
     * keep V3Performance\plugins\ as primary. */
    const wchar_t *bundle_root = (v3mf_has_bundle() && g_load_mode == V3MF_MODE_BUNDLED_HOST)
        ? v3mf_bundle_root(g_game_dir_w) : NULL;
    int bundle_in_v3mf = bundle_root && _wcsicmp(bundle_root, L"V3ModFramework") == 0;
    const wchar_t *legacy_dir_name = bundle_in_v3mf ? L"V3Performance" : L"V3ModFramework";
    const wchar_t *primary_dir_name = bundle_in_v3mf ? L"V3ModFramework" : L"V3Performance";

    wchar_t legacy_plugins_w[1024];
    _snwprintf(legacy_plugins_w, 1024, L"%s%s\\plugins\\", g_game_dir_w, legacy_dir_name);
    legacy_plugins_w[1023] = 0;
    scan_dir_for_plugins(cands, &cand_count, &order_seq, legacy_plugins_w, "legacy", NULL);

    wchar_t primary_plugins_w[1024];
    _snwprintf(primary_plugins_w, 1024, L"%s%s\\plugins\\", g_game_dir_w, primary_dir_name);
    primary_plugins_w[1023] = 0;

    wchar_t fw_plugins_w[1024];
    _snwprintf(fw_plugins_w, 1024, L"%splugins\\", g_framework_dir_w);
    fw_plugins_w[1023] = 0;
    if (_wcsicmp(fw_plugins_w, legacy_plugins_w) != 0 &&
        _wcsicmp(fw_plugins_w, primary_plugins_w) != 0) {
        scan_dir_for_plugins(cands, &cand_count, &order_seq, fw_plugins_w, "override", NULL);
    }
    scan_dir_for_plugins(cands, &cand_count, &order_seq, primary_plugins_w, "primary", NULL);

    /* Channel 2: enabledMods from content_load.json -> <mod>\native\ */
    /* Updating V3Performance must not opt existing subscriptions into native code. */
    int bundled = GetModuleHandleW(L"V3ModFramework.dll") == g_self_module;
    int scan_mods = v3mf_ini_get_bool(g_ini_text, g_ini_len, "discovery", "scan_enabled_mods", !bundled);
    if (scan_mods) {
        scan_enabled_mods(cands, &cand_count, &order_seq);
    }

    plan.items = cands;
    plan.count = cand_count;
    wchar_t opt[2];
    int recording = GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", NULL, 0) > 1;
    DWORD size = GetEnvironmentVariableW(L"V3PERF_MOD_FRAMEWORK", opt, 2);
    int allow_third_party = !v3mf_has_bundle() ||
        (v3mf_ini_get_bool(g_ini_text, g_ini_len, "general", "enabled", 1) &&
         (size == 1 && (opt[0] == L'1' || opt[0] == L'0') ? opt[0] == L'1' : !recording));

    /* Check .crash_guard marker from previous aborted startup */
    wchar_t guard_path_w[1024];
    _snwprintf(guard_path_w, 1024, L"%s.crash_guard", g_framework_dir_w);
    guard_path_w[1023] = 0;
    char crash_skip_id[128];
    crash_skip_id[0] = '\0';
    size_t glen = 0;
    char *gtxt = read_entire_file_w(guard_path_w, 1024, &glen);
    if (gtxt) {
        v3mf_sanitize_line(crash_skip_id, sizeof(crash_skip_id), gtxt);
        free(gtxt);
        /* Trim trailing spaces */
        size_t sl = strlen(crash_skip_id);
        while (sl > 0 && crash_skip_id[sl - 1] == ' ') crash_skip_id[--sl] = '\0';
        DeleteFileW(guard_path_w);
        if (crash_skip_id[0] != '\0') {
            api_log(V3MF_LOG_WARN, "guard", "previous startup crashed while loading '%s'; skipping this run", crash_skip_id);
        }
    }

    /* Check both manager format `[plugins] disabled = id1,id2` and manual `[plugins] <id> = 0` */
    char disabled_list[2048];
    disabled_list[0] = '\0';
    v3mf_ini_get_str(g_ini_text, g_ini_len, "plugins", "disabled", disabled_list, sizeof(disabled_list), "");

    /* Static pre-load filtering (disabled, crash_guard, api version, build requirement) */
    for (int i = 0; i < cand_count; ++i) {
        if (!cands[i].active) continue;
        if (cands[i].bundle_mismatch) {
            skip_plugin(&cands[i], "bundle_mismatch", NULL);
            continue;
        }
        if (!cands[i].policy.bundled) {
            if (!allow_third_party) {
                skip_plugin(&cands[i], "framework_disabled", NULL);
                continue;
            }
            plan.third_party = 1;
        }
        if (crash_skip_id[0] != '\0' && v3mf_ascii_ieq(cands[i].id, crash_skip_id)) {
            api_log(V3MF_LOG_WARN, "discover", "skipping crash-guarded plugin '%s'", cands[i].id);
            skip_plugin(&cands[i], "crash_guard", NULL);
            continue;
        }
        int in_disabled_list = 0;
        if (disabled_list[0] != '\0') {
            const char *p = disabled_list;
            size_t id_len = strlen(cands[i].id);
            while (*p) {
                while (*p == ',' || *p == ';' || *p == ' ' || *p == '\t') ++p;
                if (*p == '\0') break;
                const char *e = p;
                while (*e != '\0' && *e != ',' && *e != ';' && *e != ' ' && *e != '\t') ++e;
                if ((size_t)(e - p) == id_len && v3mf_ascii_ieq_n(p, id_len, cands[i].id, id_len)) {
                    in_disabled_list = 1;
                    break;
                }
                p = e;
            }
        }
        int default_on = !cands[i].policy.bundled || recording || strcmp(cands[i].id, "v3_diagnostics");
        if (in_disabled_list || !v3mf_ini_get_bool(g_ini_text, g_ini_len, "plugins", cands[i].id, default_on)) {
            api_log(V3MF_LOG_INFO, "discover", "plugin '%s' disabled by framework.ini", cands[i].id);
            skip_plugin(&cands[i], "disabled", NULL);
            continue;
        }
        if (cands[i].deps.overflow) {
            api_log(V3MF_LOG_ERROR, "dag", "plugin '%s' exceeds %d required dependencies", cands[i].id, V3MF_MAX_DEPS);
            skip_plugin(&cands[i], "dependency_limit", NULL);
            continue;
        }
        if (cands[i].pe.has_manifest && cands[i].pe.manifest_min_api_version > V3MF_API_VERSION) {
            api_log(V3MF_LOG_ERROR, "discover", "plugin '%s' requires API v%u (host is v%u)",
                    cands[i].id, cands[i].pe.manifest_min_api_version, V3MF_API_VERSION);
            skip_plugin(&cands[i], "api_version", NULL);
            continue;
        }
        if (cands[i].pe.has_manifest && (cands[i].pe.manifest_flags & V3MF_FLAG_REQUIRE_BUILD) != 0 &&
            !api_build_matches(cands[i].game_builds)) {
            api_log(V3MF_LOG_WARN, "discover", "plugin '%s' build filter '%s' does not match '%s' / '%s'",
                    cands[i].id, cands[i].game_builds, g_game_version, g_game_build_id);
            skip_plugin(&cands[i], "build", NULL);
            continue;
        }
        V3mfCandidate *c = &cands[i];
        const char *denied = v3mf_policy_check(&c->policy, g_framework_dir_w, c->source,
                                               c->id, c->pe.sha256, g_game_build_id);
        if (denied) {
            api_log(V3MF_LOG_WARN, "trust", "plugin '%s' skipped: %s", c->id, denied);
            skip_plugin(c, denied, NULL);
        }
    }

    /* Drop candidates with missing dependencies (iterative fixed-point) */
    int changed = 1;
    while (changed) {
        changed = 0;
        for (int i = 0; i < cand_count; ++i) {
            if (!cands[i].active) continue;
            for (int d = 0; d < cands[i].deps.count; ++d) {
                int found = 0;
                for (int j = 0; j < cand_count; ++j) {
                    if (cands[j].active && v3mf_ascii_ieq(cands[j].id, cands[i].deps.ids[d])) {
                        found = 1;
                        break;
                    }
                }
                if (!found) {
                    api_log(V3MF_LOG_ERROR, "dag", "plugin '%s' missing required dependency '%s'; skipping",
                            cands[i].id, cands[i].deps.ids[d]);
                    skip_plugin(&cands[i], "missing_dependency", cands[i].deps.ids[d]);
                    changed = 1;
                    break;
                }
            }
        }
    }

    /* Kahn DAG topological sort */
    int indeg[V3MF_MAX_PLUGINS];
    int processed[V3MF_MAX_PLUGINS];
    int *load_order = plan.order;
    int load_len = 0;
    memset(indeg, 0, sizeof(indeg));
    memset(processed, 0, sizeof(processed));

    for (int i = 0; i < cand_count; ++i) {
        if (!cands[i].active) continue;
        for (int d = 0; d < cands[i].deps.count; ++d) {
            indeg[i]++;
        }
    }

    for (;;) {
        int picked = -1, fallback = -1;
        for (int i = 0; i < cand_count; ++i) {
            const V3mfCandidate *c = cands + i;
            if (!c->active || processed[i] || indeg[i]) continue;
            if (early && !(c->pe.manifest_flags & V3MF_FLAG_EARLY_INIT)) continue;
            if (fallback < 0 || c->order_index < cands[fallback].order_index) fallback = i;
            /* Soft edges only break ties between ready nodes in this phase. */
            int waiting = 0;
            for (int j = 0; c->optional.count && j < cand_count && !waiting; ++j) {
                if (!cands[j].active || processed[j] || indeg[j]) continue;
                if (early && !(cands[j].pe.manifest_flags & V3MF_FLAG_EARLY_INIT)) continue;
                for (int d = 0; d < c->optional.count; ++d) {
                    if (v3mf_ascii_ieq(c->optional.ids[d], cands[j].id)) { waiting = 1; break; }
                }
            }
            if (!waiting && (picked < 0 || c->order_index < cands[picked].order_index)) picked = i;
        }
        if (picked < 0) picked = fallback; /* Soft cycle: use discovery order. */
        if (picked < 0) {
            if (!early) break;
            early = 0;
            continue;
        }
        if (early) ++plan.early;
        if (cands[picked].policy.granted & V3MF_CAP_CONTENT) plan.content = 1;
        if (cands[picked].policy.granted & V3MF_CAP_GUI) plan.gui = 1;
        processed[picked] = 1;
        load_order[load_len++] = picked;

        for (int j = 0; j < cand_count; ++j) {
            if (!cands[j].active || processed[j]) continue;
            for (int d = 0; d < cands[j].deps.count; ++d) {
                if (v3mf_ascii_ieq(cands[j].deps.ids[d], cands[picked].id)) {
                    indeg[j]--;
                }
            }
        }
    }

    /* Report cyclic dependencies */
    for (int i = 0; i < cand_count; ++i) {
        if (cands[i].active && !processed[i]) {
            api_log(V3MF_LOG_ERROR, "dag", "plugin '%s' is blocked by a dependency cycle; skipping", cands[i].id);
            skip_plugin(&cands[i], "cycle", NULL);
        }
    }

    plan.length = load_len;
}

static void load_plugins(int first, int end) {
    for (int k = first; k < end; ++k) {
        V3mfCandidate *c = &plan.items[plan.order[k]];
        const char *blocked_by = unavailable_dependency(c);
        if (blocked_by) {
            api_log(V3MF_LOG_ERROR, "dag", "plugin '%s' requires '%s' which did not load; skipping", c->id, blocked_by);
            skip_plugin(c, "dependency_failed", blocked_by);
            continue;
        }
        /* Recheck after earlier entry points have run. Keep the inspected DLL
         * handle open until the loader has finished using this file. */
        const char *denied = v3mf_policy_check(&c->policy, g_framework_dir_w, c->source,
                                               c->id, c->pe.sha256, g_game_build_id);
        if (denied) {
            skip_plugin(c, denied, NULL);
            continue;
        }
        HANDLE guard = v3mf_policy_begin(g_framework_dir_w, c->policy.path_key, c->pe.sha256);
        if (guard == INVALID_HANDLE_VALUE) {
            skip_plugin(c, "guard_unavailable", NULL);
            continue;
        }

        HMODULE mod = LoadLibraryW(c->dll_path_w);
        DWORD load_error = mod ? 0 : GetLastError();
        /* Close anti-TOCTOU file handle only AFTER LoadLibraryW completes */
        v3mf_pe_inspect_close(&c->pe);

        if (!mod) {
            api_log(V3MF_LOG_ERROR, "loader", "LoadLibraryW failed for '%s' (err=%lu)",
                    c->id, (unsigned long)load_error);
            record_plugin_slot(c, NULL, V3MF_PLUGIN_FAILED, "load_library", NULL);
            v3mf_policy_end(guard);
            continue;
        }

        record_plugin_slot(c, mod, V3MF_PLUGIN_LOADING, "", NULL);

        if (c->pe.has_v3mf_load) {
            v3mf_plugin_load_fn fn = (v3mf_plugin_load_fn)GetProcAddress(mod, "v3mf_plugin_load");
            if (!fn) {
                api_log(V3MF_LOG_ERROR, "loader", "missing v3mf_plugin_load after mapping '%s'", c->id);
                host_rollback_and_fault(mod, 0, "resolve_entry");
                v3mf_policy_end(guard);
                continue;
            }
            uint32_t exc = 0;
            int rc = 0;
            int faulted = call_v3mf_load_seh(mod, fn, &exc, &rc);
            if (faulted) {
                host_rollback_and_fault(mod, exc, "v3mf_plugin_load");
            } else if (rc != V3MF_OK) {
                api_log(V3MF_LOG_WARN, "loader", "plugin '%s' returned rc=%d; rolling back", c->id, rc);
                finish_plugin_init(mod, 0);
            } else if (finish_plugin_init(mod, 1)) {
                api_log(V3MF_LOG_INFO, "loader", "loaded plugin '%s' v%s (sha256=%.12s...)",
                        c->id, c->version, c->pe.sha256);
            }
        } else if (c->pe.has_v3nl_init) {
            v3nl_plugin_init_fn fn = (v3nl_plugin_init_fn)GetProcAddress(mod, "V3NL_PluginInit");
            if (!fn) {
                api_log(V3MF_LOG_ERROR, "v3nl-compat", "missing V3NL_PluginInit after mapping '%s'", c->id);
                host_rollback_and_fault(mod, 0, "resolve_v3nl_entry");
                v3mf_policy_end(guard);
                continue;
            }
            uint32_t exc = 0;
            DWORD rc = 1;
            int faulted = call_v3nl_init_seh(mod, fn, &exc, &rc);
            if (faulted) {
                host_rollback_and_fault(mod, exc, "V3NL_PluginInit");
            } else if (rc != 0) {
                api_log(V3MF_LOG_WARN, "v3nl-compat", "plugin '%s' V3NL_PluginInit returned %lu; rolling back",
                        c->id, (unsigned long)rc);
                finish_plugin_init(mod, 0);
            } else if (finish_plugin_init(mod, 1)) {
                api_log(V3MF_LOG_INFO, "v3nl-compat", "loaded legacy V3NL plugin '%s' (sha256=%.12s...)",
                        c->id, c->pe.sha256);
            }
        }

        v3mf_policy_end(guard);
    }

}

static void free_plugin_plan(void) {
    for (int i = 0; i < plan.count; ++i) v3mf_pe_inspect_close(&plan.items[i].pe);
    free(plan.items);
    memset(&plan, 0, sizeof(plan));
}

/* ============================================================================
 * Host Bootstrap, Process Exit Hook & PeekMessageW IAT Hook
 * ============================================================================ */

static void NTAPI hooked_rtl_exit_user_process(LONG status) {
    if (InterlockedCompareExchange(&g_exit_emitted, 1, 0) == 0) {
        v3mf_host_events_stop();
        v3mf_lifecycle_stop();
        int32_t exit_code = (int32_t)status;
        host_emit_event(V3MF_EVENT_PROCESS_EXIT, &exit_code);
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
        /* Exit path must stay non-blocking: never unhook (SuspendThread), call
         * cross-thread SetWindowLongPtrW, or free heap owned by active threads. */
        v3mf_task_shutdown_nonblocking();
        v3mf_memory_stop();
#endif
        EnterCriticalSection(&g_log_cs);
        v3mf_host_log_close();
        LeaveCriticalSection(&g_log_cs);
    }
    if (g_orig_rtl_exit) {
        g_orig_rtl_exit(status);
    }
}

static void resolve_directories(void) {
    wchar_t exe_path[1024];
    GetModuleFileNameW(NULL, exe_path, 1024);
    parent_dir_w(exe_path, g_game_dir_w, 1024);

    /* V3MF_FRAMEWORK_DIR override for isolated testing */
    DWORD env_fw = GetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", g_framework_dir_w, 1024);
    if (env_fw > 0 && env_fw < 1024) {
        normalize_slashes_w(g_framework_dir_w);
        ensure_trailing_slash_w(g_framework_dir_w, 1024);
    } else {
        wchar_t self_path[1024], self_dir[1024];
        GetModuleFileNameW(g_self_module, self_path, 1024);
        parent_dir_w(self_path, self_dir, 1024);
        /* Check if our DLL resides directly inside a folder named V3ModFramework */
        size_t sl = wcslen(self_dir);
        wchar_t trimmed[1024];
        wcsncpy(trimmed, self_dir, 1023);
        trimmed[1023] = 0;
        if (sl > 0 && (trimmed[sl - 1] == L'\\' || trimmed[sl - 1] == L'/')) trimmed[sl - 1] = 0;
        if (_wcsicmp(basename_w(trimmed), L"V3ModFramework") == 0) {
            wcsncpy(g_framework_dir_w, self_dir, 1023);
            g_framework_dir_w[1023] = 0;
        } else {
            _snwprintf(g_framework_dir_w, 1024, L"%sV3ModFramework", g_game_dir_w);
            g_framework_dir_w[1023] = 0;
            /* Keep existing grants, quarantine and settings together until migration. */
            if (GetModuleHandleW(L"V3ModFramework.dll") == g_self_module &&
                _wcsicmp(basename_w(trimmed), L"V3Performance") == 0 &&
                GetFileAttributesW(g_framework_dir_w) == INVALID_FILE_ATTRIBUTES &&
                GetLastError() == ERROR_FILE_NOT_FOUND) {
                wcscpy(g_framework_dir_w, self_dir);
            }
        }
        ensure_trailing_slash_w(g_framework_dir_w, 1024);
    }

    /* User dir priority: V3MF_USER_DIR -> -userdir cmdline -> %USERPROFILE%\Documents\Paradox Interactive\Victoria 3\ */
    DWORD env_ud = GetEnvironmentVariableW(L"V3MF_USER_DIR", g_user_dir_w, 1024);
    if (env_ud > 0 && env_ud < 1024) {
        normalize_slashes_w(g_user_dir_w);
        ensure_trailing_slash_w(g_user_dir_w, 1024);
    } else {
        const wchar_t *cmd = GetCommandLineW();
        int got_cmd = 0;
        if (v3mf_parse_userdir_cmdline_w(cmd, g_user_dir_w, 1023)) {
            normalize_slashes_w(g_user_dir_w);
            ensure_trailing_slash_w(g_user_dir_w, 1024);
            got_cmd = 1;
        }
        if (!got_cmd) {
            wchar_t prof[512];
            DWORD pn = GetEnvironmentVariableW(L"USERPROFILE", prof, 512);
            if (pn > 0 && pn < 512) {
                _snwprintf(g_user_dir_w, 1024, L"%s\\Documents\\Paradox Interactive\\Victoria 3\\", prof);
                g_user_dir_w[1023] = 0;
            }
        }
    }

    w_to_utf8(g_game_dir_w, g_game_dir_utf8, sizeof(g_game_dir_utf8));
    w_to_utf8(g_framework_dir_w, g_framework_dir_utf8, sizeof(g_framework_dir_utf8));
    w_to_utf8(g_user_dir_w, g_user_dir_utf8, sizeof(g_user_dir_utf8));
}

static void detect_game_version(void) {
    g_image_base = (uintptr_t)GetModuleHandleW(NULL);
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)g_image_base;
    if (dos && dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew >= 0x40 && dos->e_lfanew < 0x1000) {
        const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(g_image_base + dos->e_lfanew);
        if (nt->Signature == IMAGE_NT_SIGNATURE && nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            g_image_size = (size_t)nt->OptionalHeader.SizeOfImage;
            snprintf(g_game_build_id, sizeof(g_game_build_id), "%08x-%x",
                     (unsigned int)nt->FileHeader.TimeDateStamp, (unsigned int)nt->OptionalHeader.SizeOfImage);
        }
    }

    static const wchar_t *kBranchRelPaths[] = {
        L"%s..\\caligula_branch.txt",
        L"%s..\\game\\caligula_branch.txt",
        L"%scaligula_branch.txt",
    };
    char *btxt = NULL;
    size_t blen = 0;
    for (size_t i = 0; i < sizeof(kBranchRelPaths) / sizeof(kBranchRelPaths[0]); ++i) {
        wchar_t branch_w[1024];
        _snwprintf(branch_w, 1024, kBranchRelPaths[i], g_game_dir_w);
        branch_w[1023] = 0;
        btxt = read_entire_file_w(branch_w, 4096, &blen);
        if (btxt) break;
    }
    if (btxt) {
        char *nl = btxt;
        while (*nl && *nl != '\r' && *nl != '\n') ++nl;
        while (nl > btxt && (nl[-1] == ' ' || nl[-1] == '\t')) --nl;
        *nl = '\0';
        v3mf_sanitize_line(g_game_version, sizeof(g_game_version), btxt);
        free(btxt);
    }
}

static void prepare_host(int early) {
    if (!early) g_main_thread_id = GetCurrentThreadId();
    InitializeCriticalSection(&g_log_cs);
    g_log_cs_ready = 1;
    InitializeCriticalSection(&g_cmd_exec_cs);
    g_cmd_exec_cs_ready = 1;
    if (g_tls_owner == TLS_OUT_OF_INDEXES)   g_tls_owner = TlsAlloc();
    if (g_tls_capture == TLS_OUT_OF_INDEXES) g_tls_capture = TlsAlloc();

    resolve_directories();

    /* Detect host bootstrap mode */
#if V3MF_BUILD_VERSION_PROXY
    g_load_mode = V3MF_MODE_STANDALONE_PROXY;
#else
    {
        wchar_t v3p_chain_w[1024], root_orig_w[1024], root_chain_w[1024];
        _snwprintf(v3p_chain_w, 1024, L"%sV3Performance\\chain_dll.txt", g_game_dir_w);
        v3p_chain_w[1023] = 0;
        _snwprintf(root_orig_w, 1024, L"%sversion_orig.dll", g_game_dir_w);
        root_orig_w[1023] = 0;
        _snwprintf(root_chain_w, 1024, L"%schain_dll.txt", g_game_dir_w);
        root_chain_w[1023] = 0;
        if (GetModuleHandleW(L"V3ModFramework.dll") == g_self_module) {
            g_load_mode = V3MF_MODE_BUNDLED_HOST;
        } else if (GetModuleHandleW(L"version_orig.dll") != NULL ||
            file_exists_w(v3p_chain_w) ||
            file_exists_w(root_orig_w) ||
            file_exists_w(root_chain_w)) {
            g_load_mode = V3MF_MODE_CHAINED_PARTNER;
        } else {
            g_load_mode = V3MF_MODE_REMOTE_INJECTED;
        }
    }
#endif

    /* Load framework.ini (compatible with both [general] and [log]/[console] schemas) */
    wchar_t ini_path_w[1024];
    _snwprintf(ini_path_w, 1024, L"%sframework.ini", g_framework_dir_w);
    ini_path_w[1023] = 0;
    g_ini_text = read_entire_file_w(ini_path_w, 512u * 1024u, &g_ini_len);

    char lvl_str[32];
    if (v3mf_ini_get_str(g_ini_text, g_ini_len, "general", "log_level", lvl_str, sizeof(lvl_str), NULL) ||
        v3mf_ini_get_str(g_ini_text, g_ini_len, "log", "level", lvl_str, sizeof(lvl_str), "info")) {
        g_default_log_level = parse_log_level_str(lvl_str, V3MF_LOG_INFO);
    }

    /* Optional console allocation (disabled by default for regular players) */
    wchar_t env_con[16];
    DWORD en = GetEnvironmentVariableW(L"V3MF_CONSOLE", env_con, 16);
    int ini_con = v3mf_ini_get_bool(g_ini_text, g_ini_len, "general", "console",
                  v3mf_ini_get_bool(g_ini_text, g_ini_len, "console", "enabled", 0));
    if (ini_con || (en > 0 && wcscmp(env_con, L"1") == 0)) {
        if (AllocConsole()) {
            g_console_enabled = 1;
            HANDLE ht = CreateThread(NULL, 0, console_reader_thread, NULL, 0, NULL);
            if (ht) CloseHandle(ht);
        } else if (GetStdHandle(STD_OUTPUT_HANDLE) != INVALID_HANDLE_VALUE) {
            g_console_enabled = 1;
        }
    }

    /* Open log file inside framework_dir (best effort) */
    CreateDirectoryW(g_framework_dir_w, NULL);
    EnterCriticalSection(&g_log_cs);
    v3mf_host_log_open(g_framework_dir_w);
    LeaveCriticalSection(&g_log_cs);

    detect_game_version();
    populate_api_table();

    api_log(V3MF_LOG_INFO, "host", "V3ModFramework %s initializing (mode=%d, game=%s, build=%s, tid=%lu)",
            V3MF_LOADER_SEMVER, g_load_mode, g_game_version, g_game_build_id, (unsigned long)g_main_thread_id);
    flush_init_log();

    /* Initialize MinHook & safe hook W^X engine */
    MH_STATUS mh = MH_Initialize();
    if (mh != MH_OK && mh != MH_ERROR_ALREADY_INITIALIZED) {
        api_log(V3MF_LOG_ERROR, "host", "MH_Initialize failed: %s", MH_StatusToString(mh));
    }
    if (v3mf_hook_subsystem_init(owner_swap_tls, host_rollback_and_fault, owner_running) != V3MF_OK) {
        api_log(V3MF_LOG_ERROR, "host", "failed to initialize W^X safe hook pages");
    }

    /* Hook ntdll!RtlExitUserProcess to emit V3MF_EVENT_PROCESS_EXIT */
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        void *exit_fn = (void *)GetProcAddress(ntdll, "RtlExitUserProcess");
        if (exit_fn) {
            void *orig = NULL;
            if (v3mf_hook_raw_add(NULL, exit_fn, (void *)&hooked_rtl_exit_user_process, &orig) == V3MF_OK) {
                g_orig_rtl_exit = (rtl_exit_user_process_fn)orig;
            }
        }
    }

    /* Built-in commands run under the host identity. */
    HMODULE prior_owner = owner_swap_tls(g_self_module);
    /* Register built-in console commands */
    api_register_command("help",     "List available commands", cmd_help, NULL);
    api_register_command("plugins",  "List discovered/loaded plugins", cmd_plugins, NULL);
    api_register_command("version",  "Show loader and game build info", cmd_version, NULL);
    api_register_command("loglevel", "Get or set default log level", cmd_loglevel, NULL);
    api_register_command("reload",   "Emit config_reload event on main thread", cmd_reload, NULL);

    owner_swap_tls(prior_owner);
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
    /* Pre-check data access sites before profiler or plugin hooks can patch 0x36af840/0x36af950. */
    v3mf_data_precheck(&g_api);
    v3mf_vfs_init(&g_api, content_caller);
    v3mf_startup_set_vfs_checker(v3mf_vfs_is_registered_root_w);
    v3mf_gui_vars_init(&g_api, gui_caller);
    v3mf_gfx_start(&g_api, gfx_caller, owner_swap_tls, host_rollback_and_fault);
    v3mf_map_overlay_start(&g_api, gfx_caller);
    v3mf_gfx_set_device_lost_hook(v3mf_map_overlay_on_device_lost);
    v3mf_task_start(&g_api, task_caller, owner_swap_tls, host_rollback_and_fault, owner_running);
    v3mf_memory_start(&g_api);
    v3mf_session_host_start(&g_api, register_session_host_service, v3mf_post_host_event_main);
#endif
    if (v3mf_has_bundle() || v3mf_ini_get_bool(g_ini_text, g_ini_len, "general", "enabled", 1)) {
        discover_plugins(early);
        if (early) {
            int menu = v3mf_config_menu_enabled(g_ini_text, g_ini_len, plan.third_party);
            v3mf_startup_init(&g_api, content_caller, g_ini_text, g_ini_len, menu || plan.content);
            load_plugins(0, plan.early);
        }
    }
}

static void finish_host(void) {
    g_main_thread_id = GetCurrentThreadId();
    if (v3mf_has_bundle() || v3mf_ini_get_bool(g_ini_text, g_ini_len, "general", "enabled", 1)) {
        int menu = v3mf_config_menu_enabled(g_ini_text, g_ini_len, plan.third_party);
        if (v3mf_ini_get_bool(g_ini_text, g_ini_len, "lifecycle", "enabled", 0))
            v3mf_lifecycle_start(&g_api, host_emit_event);
        int scripting = v3mf_ini_get_bool(g_ini_text, g_ini_len, "script", "enabled", 0);
        if (scripting) v3mf_script_start(&g_api, script_caller, owner_swap_tls, host_rollback_and_fault);
        v3mf_startup_init(&g_api, content_caller, g_ini_text, g_ini_len, menu || plan.content);
        if (v3mf_ini_get_bool(g_ini_text, g_ini_len, "gui", "enabled", menu || plan.gui))
            v3mf_gui_start(&g_api, gui_caller, owner_swap_tls, host_rollback_and_fault);
        int data_enabled = v3mf_ini_get_bool(g_ini_text, g_ini_len, "data", "enabled", 0);
        if (data_enabled || (menu && v3mf_gui_service() && v3mf_content_service()))
            v3mf_data_start(&g_api, data_enabled ? data_access : NULL);
        if (data_enabled && v3mf_data_service())
            v3mf_objects_start(&g_api, object_lifetime, v3mf_script_at);
        v3mf_config_start(&g_api, config_caller, config_changed, config_busy, g_ini_text, g_ini_len,
                          plan.third_party);
        /* Static rejections and early entries predate main-thread config. */
        AcquireSRWLockShared(&g_plugins_lock);
        for (int i = 0; i < V3MF_MAX_PLUGINS; ++i) {
            const V3mfPluginSlot *p = &g_plugins[i];
            if (p->in_use) {
                v3mf_config_track(p->state == V3MF_PLUGIN_LOADED ? p->module : NULL,
                                  p->id, p->version, p->author, p->description,
                                  p->deps.ids, p->deps.count, p->reason, p->blocked_by);
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
                if (is_diagnostics_default_off(p->id)) v3mf_config_set_default(p->id, 0);
#endif
            }
        }
        ReleaseSRWLockShared(&g_plugins_lock);
        if (plan.early) host_emit_event(V3MF_EVENT_MAIN_READY, NULL);
        load_plugins(plan.early, plan.length);
        free_plugin_plan();
        v3mf_gui_publish();
        AcquireSRWLockShared(&g_plugins_lock);
        for (int i = 0; i < V3MF_MAX_PLUGINS; ++i) {
            const V3mfPluginSlot *p = &g_plugins[i];
            if (p->in_use && p->reason && *p->reason)
                v3mf_config_status(p->id, p->reason, p->blocked_by);
        }
        ReleaseSRWLockShared(&g_plugins_lock);
        v3mf_config_publish();
        if (scripting) v3mf_script_publish();
    } else {
        api_log(V3MF_LOG_INFO, "host", "plugin loading disabled by framework.ini [general] enabled = false");
    }

    InterlockedExchange(&g_initialized, 1);

    /* Emit lifecycle event once all plugins finish loading */
    host_emit_event(V3MF_EVENT_PLUGINS_LOADED, NULL);
    flush_init_log();
    write_plugin_report();
}

V3MF_EXPORT const V3MF_API *v3mf_get_api(void) {
    return &g_api;
}

V3MF_EXPORT int v3mf_host_init_early_sync(void) {
    if (g_exit_emitted) return V3MF_EBUSY;
    LONG prior = InterlockedCompareExchange(&g_phase, HOST_STARTING, HOST_IDLE);
    if (prior == HOST_EARLY) return V3MF_OK;
    if (prior != HOST_IDLE) return V3MF_EBUSY;
    prepare_host(1);
    flush_init_log();
    InterlockedExchange(&g_phase, HOST_EARLY);
    return V3MF_OK;
}

/* Never wait for plugin code on a reentrant message pump. Only an actual
 * main-thread poll can finish a pending early start. */
static int bind_main(int poll) {
    if (g_phase == HOST_READY) return V3MF_OK;
    if (g_exit_emitted) return V3MF_EBUSY;
    LONG prior = InterlockedCompareExchange(&g_phase, HOST_BINDING, HOST_IDLE);
    if (prior == HOST_IDLE) {
        prepare_host(0);
    } else if (!poll || prior != HOST_EARLY ||
               InterlockedCompareExchange(&g_phase, HOST_BINDING, HOST_EARLY) != HOST_EARLY) {
        return V3MF_EBUSY;
    }
    finish_host();
    InterlockedExchange(&g_phase, HOST_READY);
    return V3MF_OK;
}

V3MF_EXPORT int v3mf_host_init_sync(void) { return bind_main(0); }

static BOOL WINAPI hooked_peek_message_w(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg) {
    if (bind_main(1) == V3MF_OK && GetCurrentThreadId() == g_main_thread_id) {
        static int startup_poll;
        if (startup_poll != 2) {
            if (startup_poll) return g_orig_peek_message_w ?
                g_orig_peek_message_w(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg) : FALSE;
            startup_poll = 1;
#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
            v3mf_startup_poll(startup_deliver_event);
#else
            v3mf_startup_poll(host_emit_event);
#endif
            startup_poll = 2;
        }
        v3mf_host_events_drain(g_main_thread_id, host_emit_event);
        v3mf_lifecycle_drain();
        v3mf_config_frame();
        drain_main_queue_and_frames();
    }
    if (g_orig_peek_message_w) {
        return g_orig_peek_message_w(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
    }
    return FALSE;
}

/* Single-pointer atomic IAT patch on main module (no SuspendThread, Loader-Lock safe, bounds-checked) */
static void install_iat_peek_message_hook(void) {
    uintptr_t base = (uintptr_t)GetModuleHandleW(NULL);
    if (!base) return;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 || dos->e_lfanew >= 0x1000) return;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return;

    size_t img_sz = (size_t)nt->OptionalHeader.SizeOfImage;
    if (img_sz < 0x1000 || nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT) return;

    const IMAGE_DATA_DIRECTORY *imp_dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (imp_dd->VirtualAddress == 0 || imp_dd->Size < sizeof(IMAGE_IMPORT_DESCRIPTOR)) return;
    if ((size_t)imp_dd->VirtualAddress >= img_sz ||
        (size_t)imp_dd->VirtualAddress + sizeof(IMAGE_IMPORT_DESCRIPTOR) > img_sz) return;

    const IMAGE_IMPORT_DESCRIPTOR *desc = (const IMAGE_IMPORT_DESCRIPTOR *)(base + imp_dd->VirtualAddress);
    size_t max_descs = (img_sz - (size_t)imp_dd->VirtualAddress) / sizeof(IMAGE_IMPORT_DESCRIPTOR);
    HMODULE user32 = GetModuleHandleW(L"USER32.dll");
    void *target_addr = user32 ? (void *)GetProcAddress(user32, "PeekMessageW") : NULL;

    for (size_t d = 0; d < max_descs && desc[d].Name != 0; ++d) {
        if ((size_t)desc[d].Name >= img_sz || (size_t)desc[d].FirstThunk >= img_sz) continue;
        const char *dll_name = (const char *)(base + desc[d].Name);
        if (!v3mf_ascii_ieq(dll_name, "USER32.dll")) continue;

        IMAGE_THUNK_DATA64 *iat = (IMAGE_THUNK_DATA64 *)(base + desc[d].FirstThunk);
        size_t max_thunks = (img_sz - (size_t)desc[d].FirstThunk) / sizeof(IMAGE_THUNK_DATA64);
        const IMAGE_THUNK_DATA64 *ilt = NULL;
        size_t max_ilt = 0;
        if (desc[d].OriginalFirstThunk != 0 && (size_t)desc[d].OriginalFirstThunk < img_sz) {
            ilt = (const IMAGE_THUNK_DATA64 *)(base + desc[d].OriginalFirstThunk);
            max_ilt = (img_sz - (size_t)desc[d].OriginalFirstThunk) / sizeof(IMAGE_THUNK_DATA64);
        }

        for (size_t i = 0; i < max_thunks && iat[i].u1.Function != 0; ++i) {
            int match = 0;
            if (ilt && i < max_ilt && !IMAGE_SNAP_BY_ORDINAL64(ilt[i].u1.Ordinal)) {
                size_t hint_rva = (size_t)ilt[i].u1.AddressOfData;
                if (hint_rva + 16 <= img_sz) {
                    const IMAGE_IMPORT_BY_NAME *ibn = (const IMAGE_IMPORT_BY_NAME *)(base + hint_rva);
                    if (strcmp((const char *)ibn->Name, "PeekMessageW") == 0) {
                        match = 1;
                    }
                }
            } else if (target_addr && (void *)(uintptr_t)iat[i].u1.Function == target_addr) {
                match = 1;
            }
            if (!match) continue;

            void **slot = (void **)&iat[i].u1.Function;
            DWORD old_prot = 0;
            if (VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old_prot)) {
                void *orig = *slot;
                if (orig != (void *)&hooked_peek_message_w) {
                    InterlockedCompareExchangePointer(
                        (PVOID volatile *)&g_orig_peek_message_w, orig, NULL);
                    InterlockedExchangePointer(
                        (PVOID volatile *)slot, (PVOID)&hooked_peek_message_w);
                }
                DWORD dummy = 0;
                VirtualProtect(slot, sizeof(void *), old_prot, &dummy);
            }
            return;
        }
    }
}

static int is_allowed_host_process(void) {
    wchar_t env_allow[16];
    DWORD en = GetEnvironmentVariableW(L"V3MF_ALLOW_HOST", env_allow, 16);
    if (en > 0 && wcscmp(env_allow, L"1") == 0) {
        return 1;
    }
    wchar_t exe_path[1024];
    DWORD len = GetModuleFileNameW(NULL, exe_path, 1024);
    if (len == 0 || len >= 1024) return 0;
    return (_wcsicmp(basename_w(exe_path), L"victoria3.exe") == 0);
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        g_self_module = (HMODULE)hinst;

        if (is_allowed_host_process()) {
            HMODULE pinned = NULL;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_PIN,
                               (LPCWSTR)&DllMain, &pinned);
            /* Loader-Lock-safe single-pointer atomic IAT hook; heavy init deferred to first frame */
            install_iat_peek_message_hook();
        }
    }
    return TRUE;
}
