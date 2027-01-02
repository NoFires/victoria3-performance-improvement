/* SPDX-License-Identifier: MIT
 * One synthetic plugin and local service tables. No game files or installed plugins.
 */
#include "v3mf_testkit.h"
#include "v3mf_services.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

extern "C" int v3mf_plugin_load(const V3MF_API *);

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

namespace {
int early = 1, requests, menus, options, reverse, invalidations;
int labels_seen, content_mounted = 1, menu_mounted = 1;
uint64_t generation = 41, changes;
v3mf_gui_action_fn click;
v3mf_gui_text_fn label;
const char *plugin_dir_override = "";

struct LogEntry {
    int level;
    char tag[64];
    char msg[256];
};
LogEntry log_entries[64];
int log_count;

void reset_logs() { log_count = 0; }

void capture_log(int level, const char *tag, const char *fmt, ...) {
    if (log_count >= int(_countof(log_entries))) return;
    LogEntry &entry = log_entries[log_count++];
    entry.level = level;
    std::snprintf(entry.tag, sizeof(entry.tag), "%s", tag ? tag : "");
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(entry.msg, sizeof(entry.msg), fmt ? fmt : "", args);
    va_end(args);
}

bool has_log(int level, const char *needle) {
    for (int i = 0; i < log_count; ++i) {
        if (log_entries[i].level == level && std::strstr(log_entries[i].msg, needle)) return true;
    }
    return false;
}

int request(const char *id) {
    if (std::strcmp(id, "example.dispatch.labels")) return V3MF_EARG;
    if (labels_seen) return V3MF_EEXIST;
    labels_seen = 1;
    ++requests;
    return V3MF_OK;
}
int mounted_pack(const char *id) {
    if (std::strcmp(id, "example.dispatch.labels")) return 0;
    return content_mounted;
}
int menu(const char *id, const char *widget) {
    if (std::strcmp(id, "example.dispatch") || std::strcmp(widget, "V3MFDispatchPanel"))
        return V3MF_EARG;
    ++menus;
    return V3MF_OK;
}
int mounted_menu(const char *id) {
    if (std::strcmp(id, "example.dispatch")) return 0;
    return menu_mounted;
}
int action(const char *name, v3mf_gui_action_fn fn, void *) {
    if (early || std::strcmp(name, "V3MFDispatchNext")) return V3MF_EARG;
    click = fn;
    return V3MF_OK;
}
int text(const char *name, v3mf_gui_text_fn fn, void *) {
    if (early || std::strcmp(name, "V3MFDispatchRoute")) return V3MF_EARG;
    label = fn;
    return V3MF_OK;
}
bool displays(const char *expected) {
    char out[64]{};
    label(out, sizeof(out), nullptr);
    return std::strcmp(out, expected) == 0;
}

int define(const V3MF_Option *o) {
    if (early || std::strcmp(o->key, "reverse") || o->kind != V3MF_CONFIG_BOOL) return V3MF_EARG;
    ++options;
    return V3MF_OK;
}
int get(const char *, int32_t *value) { *value = reverse; return V3MF_OK; }
int yes(const char *) { return 1; }
uint8_t role() { return 0; }
const char *get_plugin_dir() { return plugin_dir_override; }

const V3MF_Content content{sizeof(content), 1, request, mounted_pack};
const V3MF_Config config{
    sizeof(config), 1, define, get, get,
    [](const char *, int32_t) { return V3MF_EPERM; }, yes,
    [](const char *, const char *) { return V3MF_EPERM; }, [] { return 0; }
};
const V3MF_Gui gui{
    sizeof(gui), 1, action,
    [](const char *, v3mf_gui_bool_fn, void *) { return V3MF_EPERM; },
    yes, menu, mounted_menu, text,
    [](const char *, const char *, const char *) { return V3MF_EPERM; },
    [](const char *, uint32_t) { return 0; }
};
const V3PerfSessionV1 session{sizeof(session), 1, [] { return generation; }, role, role, [] { return 1; }};
const V3PerfGuiV1 screen{sizeof(screen), 1, [] { ++changes; }, [] { return changes; }};
const V3PerfGameV1 game{sizeof(game), 1, &session, &screen, [] { ++invalidations; }};

void reset_mock_state(int initial_early, const char *dir_utf8) {
    early = initial_early;
    requests = 0;
    menus = 0;
    options = 0;
    reverse = 0;
    invalidations = 0;
    labels_seen = 0;
    content_mounted = 1;
    menu_mounted = 1;
    click = nullptr;
    label = nullptr;
    plugin_dir_override = dir_utf8 ? dir_utf8 : "";
    reset_logs();
}

V3MF_API open_api() {
    V3MF_API api = *v3mf_testkit_open_mock(1);
    api.log = capture_log;
    api.plugin_dir_utf8 = get_plugin_dir;
    api.is_early_init_phase = [] { return early; };
    api.main_thread_id = [] { return early ? 0u : uint32_t(GetCurrentThreadId()); };
    return api;
}

bool write_file_w(const wchar_t *path, const char *text_data) {
    std::FILE *f = _wfopen(path, L"wb");
    if (!f) return false;
    const size_t n = std::strlen(text_data);
    const bool ok = std::fwrite(text_data, 1, n, f) == n && std::fclose(f) == 0;
    return ok;
}

bool read_file_w(const wchar_t *path, char *buf, size_t size) {
    std::FILE *f = _wfopen(path, L"rb");
    if (!f) return false;
    const size_t n = std::fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    return std::fclose(f) == 0;
}

#ifdef DISPATCH_PLUGIN_DIR
bool file_exists_utf8(const char *path) {
    wchar_t wide[1024];
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, int(_countof(wide)));
    if (len <= 0) return false;
    DWORD attr = GetFileAttributesW(wide);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}
#endif

int test_dedup_and_missed_mount_window() {
    // 1) request_pack deduplication: V3MF_EEXIST degrades gracefully without failing load
    //    or exposing untranslated config options.
    reset_mock_state(1, "");
    V3MF_API api = open_api();
    CHECK(!v3mf_testkit_provide(V3MF_CONTENT_SERVICE, &content));
    CHECK(!v3mf_testkit_provide(V3MF_GUI_SERVICE, &gui));
    CHECK(!v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &config));
    CHECK(!v3mf_testkit_provide(V3PERF_GUI_SERVICE, &screen));
    CHECK(!v3mf_testkit_provide(V3PERF_GAME_SERVICE, &game));
    CHECK(!v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &session));

    CHECK(content.request_pack("example.dispatch.labels") == V3MF_OK);
    CHECK(content.request_pack("example.dispatch.labels") == V3MF_EEXIST);
    CHECK(requests == 1);

    CHECK(!v3mf_plugin_load(&api));
    CHECK(requests == 1);
    CHECK(has_log(V3MF_LOG_WARN, "label request rc=-2"));
    early = 0;
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_MAIN_READY, nullptr));
    CHECK(options == 0 && click && label);
    v3mf_testkit_close();

    // 2) Missed mount window: request_pack / request_menu_pack queued OK,
    //    but content_ready sees mounted()==0 for both -> WARN log and no VFS neg-cache flush.
    reset_mock_state(1, "");
    content_mounted = 0;
    menu_mounted = 0;
    api = open_api();
    CHECK(!v3mf_testkit_provide(V3MF_CONTENT_SERVICE, &content));
    CHECK(!v3mf_testkit_provide(V3MF_GUI_SERVICE, &gui));
    CHECK(!v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &config));
    CHECK(!v3mf_testkit_provide(V3PERF_GUI_SERVICE, &screen));
    CHECK(!v3mf_testkit_provide(V3PERF_GAME_SERVICE, &game));
    CHECK(!v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &session));

    CHECK(!v3mf_plugin_load(&api));
    early = 0;
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_MAIN_READY, nullptr));
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_VFS_READY, nullptr));
    CHECK(menus == 1 && invalidations == 0);
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_CONTENT_READY, nullptr));
    CHECK(invalidations == 0);
    CHECK(has_log(V3MF_LOG_WARN, "menu mounted=0 labels mounted=0"));
    click(nullptr);
    CHECK(!v3mf_testkit_step() && displays("A -> B    12"));

    // 3) Partial mount (labels mounted, menu missed window): WARN log + still invalidates VFS neg cache.
    reset_logs();
    content_mounted = 1;
    menu_mounted = 0;
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_CONTENT_READY, nullptr));
    CHECK(invalidations == 1);
    CHECK(has_log(V3MF_LOG_WARN, "menu mounted=0 labels mounted=1"));
    v3mf_testkit_close();
    return 0;
}

int test_repack_override_preservation() {
#ifdef DISPATCH_PLUGIN_DIR
    {
        char probe[1024];
        std::snprintf(probe, sizeof(probe), "%sdispatch_demo.dll", DISPATCH_PLUGIN_DIR);
        CHECK(file_exists_utf8(probe));
        std::snprintf(probe, sizeof(probe), "%splugin.json", DISPATCH_PLUGIN_DIR);
        CHECK(file_exists_utf8(probe));
        std::snprintf(probe, sizeof(probe), "%sdispatch.user.ini", DISPATCH_PLUGIN_DIR);
        CHECK(!file_exists_utf8(probe));
    }
#endif
    wchar_t temp_base[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, temp_base);
    CHECK(n > 0 && n < MAX_PATH);
    wchar_t dir_w[512]{};
    // Include spaces and non-ASCII characters to verify UTF-8 -> UTF-16 round-trip.
    std::swprintf(dir_w, _countof(dir_w), L"%lsv3mf_dispatch_\u8986\u76d6 %lu_%llu\\",
                  temp_base, static_cast<unsigned long>(GetCurrentProcessId()),
                  static_cast<unsigned long long>(GetTickCount64()));
    CHECK(CreateDirectoryW(dir_w, nullptr) != 0);

    char dir_utf8[1024]{};
    CHECK(WideCharToMultiByte(CP_UTF8, 0, dir_w, -1, dir_utf8, int(sizeof(dir_utf8)), nullptr, nullptr) > 0);

    wchar_t user_ini[640]{}, manifest[640]{}, packs_dir[640]{}, pack_marker[640]{};
    std::swprintf(user_ini, _countof(user_ini), L"%lsdispatch.user.ini", dir_w);
    std::swprintf(manifest, _countof(manifest), L"%lsplugin.json", dir_w);
    std::swprintf(packs_dir, _countof(packs_dir), L"%lscontent_packs", dir_w);
    std::swprintf(pack_marker, _countof(pack_marker), L"%lscontent_packs\\repack.txt", dir_w);

    const char *user_content = "; keep user override\r\n[preview]\r\nunits=42\r\n";
    CHECK(write_file_w(user_ini, user_content));
    CHECK(write_file_w(manifest, "{\"id\":\"example.dispatch\",\"dll_sha256\":\"old\"}\n"));

    // Simulate repacking plugin.json and content_packs over an installed plugin directory.
    CHECK(CreateDirectoryW(packs_dir, nullptr) != 0);
    CHECK(write_file_w(pack_marker, "repacked\n"));
    CHECK(write_file_w(manifest, "{\"id\":\"example.dispatch\",\"dll_sha256\":\"new\"}\n"));

    char preserved[256]{};
    CHECK(read_file_w(user_ini, preserved, sizeof(preserved)));
    CHECK(std::strcmp(preserved, user_content) == 0);

    reset_mock_state(0, dir_utf8);
    V3MF_API api = open_api();
    CHECK(!v3mf_testkit_provide(V3MF_CONTENT_SERVICE, &content));
    CHECK(!v3mf_testkit_provide(V3MF_GUI_SERVICE, &gui));
    CHECK(!v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &config));
    CHECK(!v3mf_testkit_provide(V3PERF_GUI_SERVICE, &screen));
    CHECK(!v3mf_testkit_provide(V3PERF_GAME_SERVICE, &game));
    CHECK(!v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &session));
    CHECK(!v3mf_plugin_load(&api));
    click(nullptr);
    CHECK(!v3mf_testkit_step() && displays("A -> B    42"));
    v3mf_testkit_close();

    // Out-of-range override (>5000) falls back to default 12.
    CHECK(write_file_w(user_ini, "[preview]\r\nunits=9999\r\n"));
    reset_mock_state(0, dir_utf8);
    api = open_api();
    CHECK(!v3mf_testkit_provide(V3MF_CONTENT_SERVICE, &content));
    CHECK(!v3mf_testkit_provide(V3MF_GUI_SERVICE, &gui));
    CHECK(!v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &config));
    CHECK(!v3mf_testkit_provide(V3PERF_GUI_SERVICE, &screen));
    CHECK(!v3mf_testkit_provide(V3PERF_GAME_SERVICE, &game));
    CHECK(!v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &session));
    CHECK(!v3mf_plugin_load(&api));
    click(nullptr);
    CHECK(!v3mf_testkit_step() && displays("A -> B    12"));
    v3mf_testkit_close();

    DeleteFileW(pack_marker);
    RemoveDirectoryW(packs_dir);
    DeleteFileW(manifest);
    DeleteFileW(user_ini);
    RemoveDirectoryW(dir_w);
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    int initial_early = 1;
    const char *dir = "";
    char forward[64] = "A -> B    12";
    char backward[64] = "B -> A    12";
    bool run_extra_offline = true;

    if (argc == 4 && !std::strcmp(argv[1], "--override-dir")) {
        initial_early = 0;
        dir = argv[2];
        unsigned expected = static_cast<unsigned>(std::strtoul(argv[3], nullptr, 10));
        CHECK(expected >= 1 && expected <= 5000);
        std::snprintf(forward, sizeof(forward), "A -> B    %u", expected);
        std::snprintf(backward, sizeof(backward), "B -> A    %u", expected);
        run_extra_offline = false;
    }
#ifdef DISPATCH_FIXTURE
    else if (argc == 2 && !std::strcmp(argv[1], "--override")) {
        initial_early = 0;
        dir = DISPATCH_FIXTURE;
        std::snprintf(forward, sizeof(forward), "A -> B    27");
        std::snprintf(backward, sizeof(backward), "B -> A    27");
        run_extra_offline = false;
    }
#endif

    reset_mock_state(initial_early, dir);
    V3MF_API api = open_api();
    api.api_version = 1;
    CHECK(v3mf_plugin_load(&api) == V3MF_EARG);
    api.api_version = 2;
    api.struct_size = offsetof(V3MF_API, is_early_init_phase);
    CHECK(v3mf_plugin_load(&api) == V3MF_EARG);
    api.struct_size = sizeof(api);

    CHECK(!v3mf_testkit_provide(V3MF_CONTENT_SERVICE, &content));
    CHECK(!v3mf_testkit_provide(V3MF_GUI_SERVICE, &gui));
    CHECK(!v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &config));
    CHECK(!v3mf_testkit_provide(V3PERF_GUI_SERVICE, &screen));
    CHECK(!v3mf_testkit_provide(V3PERF_GAME_SERVICE, &game));
    CHECK(!v3mf_plugin_load(&api));
    if (early) {
        CHECK(requests == 1 && !options && !click && !label && !menus);
        early = 0;
        CHECK(!v3mf_testkit_emit(V3MF_EVENT_MAIN_READY, nullptr));
    }
    CHECK(click && label && options == 1 && requests == 1 && !menus);
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_PLUGINS_LOADED, nullptr));
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_VFS_READY, nullptr));
    CHECK(menus == 1 && !invalidations);
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_CONTENT_READY, nullptr));
    CHECK(invalidations == 1);

    // Neither a missing nor an incompatible session table can publish data.
    click(nullptr);
    CHECK(!v3mf_testkit_step() && displays("--"));
    V3PerfSessionV1 incompatible = session;
    incompatible.abi_version = 2;
    CHECK(!v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &incompatible));
    click(nullptr);
    CHECK(!v3mf_testkit_step() && displays("--"));
    CHECK(!v3mf_testkit_withdraw(V3PERF_SESSION_SERVICE));
    CHECK(!v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &session));
    CHECK(!v3mf_testkit_step());
    const uint64_t before = changes;
    click(nullptr);
    click(nullptr);
    CHECK(displays("--"));
    CHECK(!v3mf_testkit_step() && changes == before + 1 && displays(forward));

    click(nullptr);
    ++generation; // The generation may advance before its notification arrives.
    CHECK(!v3mf_testkit_step() && displays("--"));
    click(nullptr);
    CHECK(!v3mf_testkit_step() && displays(forward));
    V3SessionResetEventV1 reset{sizeof(reset), 'L', ++generation};
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_SESSION_RESET, &reset) && displays("--"));

    reverse = 1;
    CHECK(!v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr));
    click(nullptr);
    CHECK(!v3mf_testkit_step() && displays(backward));
    click(nullptr);
    CHECK(!v3mf_testkit_withdraw(V3PERF_SESSION_SERVICE) && displays("--"));
    CHECK(!v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &session));
    CHECK(!v3mf_testkit_step() && displays("--")); // Even with the same generation.
    v3mf_testkit_close();

    if (run_extra_offline) {
        if (test_dedup_and_missed_mount_window() != 0) return 1;
        if (test_repack_override_preservation() != 0) return 1;
    }

    std::puts("PASS dispatch: early resources, GUI, configuration, service withdrawal, reset, dedup, mount window and repack override");
    return 0;
}
