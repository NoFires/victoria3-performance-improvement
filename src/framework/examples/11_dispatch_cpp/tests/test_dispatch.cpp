/* SPDX-License-Identifier: MIT
 * One synthetic plugin and local service tables. No game files or installed plugins.
 */
#include "v3mf_testkit.h"
#include "v3mf_services.h"
#include <cstdio>
#include <cstring>

extern "C" int v3mf_plugin_load(const V3MF_API *);

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

namespace {
int early = 1, requests, menus, options, reverse, invalidations;
uint64_t generation = 41, changes;
v3mf_gui_action_fn click;
v3mf_gui_text_fn label;

int request(const char *id) {
    if (std::strcmp(id, "example.dispatch.labels")) return V3MF_EARG;
    ++requests;
    return V3MF_OK;
}
int menu(const char *id, const char *widget) {
    if (std::strcmp(id, "example.dispatch") || std::strcmp(widget, "V3MFDispatchPanel"))
        return V3MF_EARG;
    ++menus;
    return V3MF_OK;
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

const V3MF_Content content{sizeof(content), 1, request, yes};
const V3MF_Config config{
    sizeof(config), 1, define, get, get,
    [](const char *, int32_t) { return V3MF_EPERM; }, yes,
    [](const char *, const char *) { return V3MF_EPERM; }, [] { return 0; }
};
const V3MF_Gui gui{
    sizeof(gui), 1, action,
    [](const char *, v3mf_gui_bool_fn, void *) { return V3MF_EPERM; },
    yes, menu, yes, text,
    [](const char *, const char *, const char *) { return V3MF_EPERM; },
    [](const char *, uint32_t) { return 0; }
};
const V3PerfSessionV1 session{sizeof(session), 1, [] { return generation; }, role, role, [] { return 1; }};
const V3PerfGuiV1 screen{sizeof(screen), 1, [] { ++changes; }, [] { return changes; }};
const V3PerfGameV1 game{sizeof(game), 1, &session, &screen, [] { ++invalidations; }};
} // namespace

int main(int argc, char **argv) {
    V3MF_API api = *v3mf_testkit_open_mock(1);
    api.plugin_dir_utf8 = [] { return ""; };
    const char *forward = "A -> B    12", *backward = "B -> A    12";
#ifdef DISPATCH_FIXTURE
    if (argc == 2 && !std::strcmp(argv[1], "--override")) {
        early = 0;
        api.plugin_dir_utf8 = [] { return DISPATCH_FIXTURE; };
        forward = "A -> B    27";
        backward = "B -> A    27";
    }
#else
    (void)argc;
    (void)argv;
#endif
    api.is_early_init_phase = [] { return early; };
    api.main_thread_id = [] { return early ? 0u : uint32_t(GetCurrentThreadId()); };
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
    std::puts("PASS dispatch: early resources, GUI, configuration, service withdrawal and reset");
    return 0;
}
