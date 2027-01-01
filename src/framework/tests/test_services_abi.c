/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stddef.h>
#include <string.h>
#include "v3mf_services.h"

_Static_assert(sizeof(V3SessionResetEventV1) == 16 &&
               offsetof(V3SessionResetEventV1, reason) == 4 &&
               offsetof(V3SessionResetEventV1, session_gen) == 8, "reset event ABI");
_Static_assert(sizeof(V3PerfSessionV1) == 40 &&
               offsetof(V3PerfSessionV1, session_gen) == 8 &&
               offsetof(V3PerfSessionV1, mp_role) == 16 &&
               offsetof(V3PerfSessionV1, mp_flag_alt) == 24 &&
               offsetof(V3PerfSessionV1, is_singleplayer) == 32, "session ABI");
_Static_assert(sizeof(V3PerfGuiV1) == 24 &&
               offsetof(V3PerfGuiV1, mark_gui_dirty) == 8 &&
               offsetof(V3PerfGuiV1, gui_dirty_epoch) == 16, "GUI ABI");
_Static_assert(sizeof(V3PerfGameV1) == 32 &&
               offsetof(V3PerfGameV1, session) == 8 &&
               offsetof(V3PerfGameV1, gui) == 16 &&
               offsetof(V3PerfGameV1, invalidate_vfs_neg_cache) == 24, "game ABI");

static uint64_t counter(void) { return 1; }
static uint8_t flag(void) { return 0; }
static int singleplayer(void) { return 1; }
static void invalidate(void) {}

static V3PerfSessionV1 session = {sizeof(session), 1, counter, flag, flag, singleplayer};
static V3PerfGuiV1 gui = {sizeof(gui), 1, invalidate, counter};
static V3PerfGameV1 game = {sizeof(game), 1, &session, &gui, invalidate};
static int withdrawn;
static unsigned queries;

static const void *lookup(const char *name) {
    ++queries;
    if (withdrawn) return NULL;
    if (!strcmp(name, "v3perf.session.v1")) return &session;
    if (!strcmp(name, "v3perf.gui.v1")) return &gui;
    if (!strcmp(name, "v3perf.game.v1")) return &game;
    return NULL;
}

static void unavailable(const V3MF_API *api) {
    assert(!v3perf_session_get(api) && !v3perf_gui_get(api) && !v3perf_game_get(api));
}

int main(void) {
    V3MF_API api = {0};
    unavailable(NULL);
    api.struct_size = sizeof(api);
    unavailable(&api);
    api.get_service = lookup;
    api.struct_size = offsetof(V3MF_API, get_service) + sizeof(api.get_service) - 1;
    unavailable(&api);
    assert(!queries);
    ++api.struct_size;
    assert(v3perf_session_get(&api) == &session && v3perf_gui_get(&api) == &gui);
    assert(v3perf_game_get(&api) == &game);

    --session.struct_size;
    assert(!v3perf_session_get(&api) && !v3perf_game_get(&api));
    ++session.struct_size;
    gui.abi_version = 2;
    assert(!v3perf_gui_get(&api) && !v3perf_game_get(&api));
    gui.abi_version = 1;
    session.mp_flag_alt = NULL;
    assert(!v3perf_session_get(&api) && !v3perf_game_get(&api));
    session.mp_flag_alt = flag;
    gui.mark_gui_dirty = NULL;
    assert(!v3perf_gui_get(&api) && !v3perf_game_get(&api));
    gui.mark_gui_dirty = invalidate;
    game.invalidate_vfs_neg_cache = NULL;
    assert(!v3perf_game_get(&api));
    game.invalidate_vfs_neg_cache = invalidate;
    game.abi_version = 2;
    assert(!v3perf_game_get(&api));
    game.abi_version = 1;
    --game.struct_size;
    assert(!v3perf_game_get(&api));
    game.struct_size = sizeof(game) + 8; /* An appended tail is compatible. */
    assert(v3perf_game_get(&api) == &game);
    withdrawn = 1;
    unavailable(&api);
    return 0;
}
