/* SPDX-License-Identifier: MIT
 * Offline unit tests for v3mf.gui_vars.v1:
 *   - C11 POD ABI checks & helper validation
 *   - Capability gating, key validation, typed CRUD, UTF-8 non-truncation, quotas
 *   - Zero-polling reads vs immediate mark_gui_dirty() on writes
 *   - Safe fallback & monotonic dirty_epoch() when v3perf.gui.v1 is absent or withdrawn
 *   - Automatic per-owner cleanup on plugin fault + multithreaded read/write stress
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../src/gui_vars.c"

_Static_assert(offsetof(V3MF_GuiVars, struct_size) == 0u, "V3MF_GuiVars.struct_size");
_Static_assert(offsetof(V3MF_GuiVars, abi_version) == 4u, "V3MF_GuiVars.abi_version");

static V3MF_API        g_api;
static HMODULE         g_owner = NULL;
static int             g_perf_gui_present = 1;
static volatile LONG64 g_perf_dirty_calls = 0;
static volatile LONG64 g_perf_dirty_epoch = 10;

static void mock_mark_gui_dirty(void) {
    InterlockedIncrement64(&g_perf_dirty_calls);
    InterlockedIncrement64(&g_perf_dirty_epoch);
}

static uint64_t mock_gui_dirty_epoch(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_perf_dirty_epoch, 0, 0);
}

static const V3PerfGuiV1 g_perf_gui = {
    (uint32_t)sizeof(V3PerfGuiV1),
    1u,
    mock_mark_gui_dirty,
    mock_gui_dirty_epoch
};

static HMODULE mock_caller(void) { return g_owner; }

static const void *mock_get_service(const char *name) {
    if (!name) return NULL;
    if (!strcmp(name, V3MF_GUI_VARS_SERVICE)) return v3mf_gui_vars_service();
    if (g_perf_gui_present && !strcmp(name, V3PERF_GUI_SERVICE)) return &g_perf_gui;
    return NULL;
}

static DWORD WINAPI reader_thread(void *arg) {
    const V3MF_GuiVars *svc = (const V3MF_GuiVars *)arg;
    char buf[64];
    int64_t val = 0;
    for (int i = 0; i < 400; ++i) {
        int rc = svc->get_text("conc.text", buf, sizeof(buf));
        assert(rc == V3MF_OK || rc == V3MF_ENOTFOUND);
        int rc2 = svc->get_i64("conc.num", &val);
        assert(rc2 == V3MF_OK || rc2 == V3MF_ENOTFOUND);
    }
    return 0;
}

int main(void) {
    const HMODULE owner_a = (HMODULE)(uintptr_t)0x1111u;
    const HMODULE owner_b = (HMODULE)(uintptr_t)0x2222u;

    memset(&g_api, 0, sizeof(g_api));
    g_api.struct_size = (uint32_t)sizeof(g_api);
    g_api.get_service = mock_get_service;

    assert(v3mf_gui_vars_get(&g_api) == NULL);

    {
        V3MF_GuiVars bad = { (uint32_t)sizeof(V3MF_GuiVars) - 1u, V3MF_GUI_VARS_VERSION,
                             NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
        assert(!v3mf_gui_vars_valid(&bad));
        bad.struct_size = (uint32_t)sizeof(V3MF_GuiVars);
        bad.abi_version = 99u;
        assert(!v3mf_gui_vars_valid(&bad));
    }

    v3mf_gui_vars_init(&g_api, mock_caller);
    const V3MF_GuiVars *svc = v3mf_gui_vars_get(&g_api);
    assert(svc != NULL && svc->struct_size == sizeof(V3MF_GuiVars) && svc->abi_version == 1u);

    /* 1. Unauthorized caller cannot mutate vars and does not trigger mark_gui_dirty. */
    g_owner = NULL;
    assert(svc->set_text("mod.title", "hi") == V3MF_EPERM);
    assert(svc->set_bool("mod.flag", 1) == V3MF_EPERM);
    assert(svc->set_i64("mod.num", 42) == V3MF_EPERM);
    assert(svc->remove_var("mod.title") == V3MF_EPERM);
    assert(g_perf_dirty_calls == 0);

    /* 2. Key validation & argument boundary checks. */
    g_owner = owner_a;
    assert(svc->set_text(NULL, "x") == V3MF_EARG);
    assert(svc->set_text("", "x") == V3MF_EARG);
    assert(svc->set_text("_leading", "x") == V3MF_EARG);
    assert(svc->set_text(".leading", "x") == V3MF_EARG);
    assert(svc->set_text("bad key", "x") == V3MF_EARG);
    assert(svc->set_text("bad/key", "x") == V3MF_EARG);
    {
        char key64[65];
        memset(key64, 'k', 64);
        key64[64] = '\0';
        assert(svc->set_text(key64, "x") == V3MF_EARG);
        char val513[V3MF_GUI_VAR_MAX_VAL + 2u];
        memset(val513, 'v', V3MF_GUI_VAR_MAX_VAL + 1u);
        val513[V3MF_GUI_VAR_MAX_VAL + 1u] = '\0';
        assert(svc->set_text("mod.big", val513) == V3MF_EARG);
    }
    assert(svc->set_text("mod.null", NULL) == V3MF_EARG);
    assert(g_perf_dirty_calls == 0);

    /* 3. Typed writes trigger immediate mark_gui_dirty(); reads perform zero polling. */
    uint64_t ep0 = svc->dirty_epoch();
    assert(svc->set_text("V3MF_status", "Ready") == V3MF_OK);
    assert(g_perf_dirty_calls == 1);
    uint64_t ep1 = svc->dirty_epoch();
    assert(ep1 > ep0);

    assert(svc->set_bool("V3MF_enabled", 42) == V3MF_OK);
    assert(g_perf_dirty_calls == 2);
    assert(svc->set_i64("V3MF_balance", -9876543210123LL) == V3MF_OK);
    assert(g_perf_dirty_calls == 3);
    uint64_t ep_after_writes = svc->dirty_epoch();
    assert(ep_after_writes > ep1);

    /* Repeated reads must NOT increment dirty calls or epoch (zero polling). */
    char text[32] = "stale";
    int bval = -1;
    int64_t ival = 0;
    for (int i = 0; i < 100; ++i) {
        assert(svc->get_text("v3mf_status", text, sizeof(text)) == V3MF_OK && !strcmp(text, "Ready"));
        assert(svc->get_bool("V3MF_enabled", &bval) == V3MF_OK && bval == 1);
        assert(svc->get_i64("V3MF_balance", &ival) == V3MF_OK && ival == -9876543210123LL);
    }
    assert(g_perf_dirty_calls == 3);
    assert(svc->dirty_epoch() == ep_after_writes);

    /* Undersized text buffer returns V3MF_EQUOTA and leaves NUL-terminated empty string. */
    char tiny[5] = "xxxx";
    assert(svc->get_text("V3MF_status", tiny, sizeof(tiny)) == V3MF_EQUOTA && tiny[0] == '\0');
    assert(svc->get_text("V3MF_status", tiny, 0u) == V3MF_EARG);

    /* Type mismatch returns V3MF_EARG; missing key returns V3MF_ENOTFOUND. */
    assert(svc->get_bool("V3MF_status", &bval) == V3MF_EARG);
    assert(svc->get_i64("V3MF_status", &ival) == V3MF_EARG);
    assert(svc->get_text("V3MF_enabled", text, sizeof(text)) == V3MF_EARG);
    assert(svc->get_text("no.such.key", text, sizeof(text)) == V3MF_ENOTFOUND);
    assert(svc->get_bool("no.such.key", &bval) == V3MF_ENOTFOUND);
    assert(svc->get_i64("no.such.key", &ival) == V3MF_ENOTFOUND);

    /* 4. Owner isolation: owner_b may read owner_a keys, but cannot overwrite or remove them. */
    g_owner = owner_b;
    assert(svc->get_text("V3MF_status", text, sizeof(text)) == V3MF_OK && !strcmp(text, "Ready"));
    assert(svc->set_text("V3MF_status", "Hijack") == V3MF_EPERM);
    assert(svc->set_bool("V3MF_status", 0) == V3MF_EPERM);
    assert(svc->remove_var("V3MF_status") == V3MF_EPERM);
    assert(g_perf_dirty_calls == 3);

    assert(svc->set_text("mod_b.label", "OwnerB") == V3MF_OK);
    assert(g_perf_dirty_calls == 4);

    /* 5. Per-owner quota (128 vars) enforced independently per plugin. */
    for (uint32_t i = 1u; i < GV_MAX_PER_OWNER; ++i) {
        char k[32];
        snprintf(k, sizeof(k), "mod_b.k_%u", i);
        assert(svc->set_i64(k, (int64_t)i) == V3MF_OK);
    }
    assert(svc->set_i64("mod_b.overflow", 999) == V3MF_EQUOTA);
    /* Updating existing key owned by owner_b still succeeds at quota. */
    assert(svc->set_text("mod_b.label", "OwnerB_v2") == V3MF_OK);

    /* 6. Safe fallback when v3perf.gui.v1 is withdrawn: no crash & dirty_epoch stays monotonic. */
    uint64_t ep_before_withdraw = svc->dirty_epoch();
    LONG64 calls_before_withdraw = g_perf_dirty_calls;
    g_perf_gui_present = 0;
    assert(svc->dirty_epoch() >= ep_before_withdraw);
    svc->mark_dirty();
    assert(g_perf_dirty_calls == calls_before_withdraw);
    assert(svc->dirty_epoch() >= ep_before_withdraw);
    assert(svc->set_bool("mod_b.k_1", 0) == V3MF_OK);
    assert(g_perf_dirty_calls == calls_before_withdraw);

    /* Restore v3perf.gui.v1 and verify remove_var triggers dirty. */
    g_perf_gui_present = 1;
    assert(svc->remove_var("mod_b.k_1") == V3MF_OK);
    assert(svc->remove_var("mod_b.k_1") == V3MF_ENOTFOUND);
    assert(g_perf_dirty_calls == calls_before_withdraw + 1);

    /* 7. Fault auto-cleanup removes only owner_a variables and leaves owner_b intact. */
    LONG64 calls_before_fault = g_perf_dirty_calls;
    v3mf_gui_vars_disable(owner_a);
    assert(g_perf_dirty_calls == calls_before_fault + 1);
    assert(svc->get_text("V3MF_status", text, sizeof(text)) == V3MF_ENOTFOUND);
    assert(svc->get_bool("V3MF_enabled", &bval) == V3MF_ENOTFOUND);
    assert(svc->get_i64("V3MF_balance", &ival) == V3MF_ENOTFOUND);
    assert(svc->get_text("mod_b.label", text, sizeof(text)) == V3MF_OK && !strcmp(text, "OwnerB_v2"));
    /* Disabling again with 0 remaining variables does not emit spurious dirty marks. */
    v3mf_gui_vars_disable(owner_a);
    assert(g_perf_dirty_calls == calls_before_fault + 1);

    /* 8. Multithreaded concurrent reads & writes remain race-free. */
    g_owner = owner_a;
    assert(svc->set_text("conc.text", "init") == V3MF_OK);
    assert(svc->set_i64("conc.num", 1) == V3MF_OK);
    HANDLE readers[3];
    for (int i = 0; i < 3; ++i) {
        readers[i] = CreateThread(NULL, 0, reader_thread, (void *)svc, 0, NULL);
        assert(readers[i] != NULL);
    }
    for (int i = 0; i < 200; ++i) {
        char v[32];
        snprintf(v, sizeof(v), "iter_%d", i);
        assert(svc->set_text("conc.text", v) == V3MF_OK);
        assert(svc->set_i64("conc.num", (int64_t)i) == V3MF_OK);
    }
    assert(WaitForMultipleObjects(3, readers, TRUE, 10000) == WAIT_OBJECT_0);
    for (int i = 0; i < 3; ++i) CloseHandle(readers[i]);

    v3mf_gui_vars_shutdown();
    assert(v3mf_gui_vars_service() == NULL);

    puts("[gui_vars] PASS: ABI, gating, typed CRUD, zero-polling, fallback, quotas, fault cleanup and concurrency");
    return 0;
}
