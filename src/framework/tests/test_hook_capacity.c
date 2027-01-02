/* SPDX-License-Identifier: MIT
 * Offline capacity, reuse, rollback and V3MF_HOOK_RETAINED tests for:
 *   - safe_hook.c (512 W^X hook slots, 512 memory patch logs, kept trampolines)
 *   - hook_registry.c (2048 shared registry entries)
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../src/hook_registry.c"
#include "../src/safe_hook.c"

_Static_assert(V3MF_SAFE_MAX_SLOTS == 512u, "safe_hook must provide 512 slots");
_Static_assert(V3MF_PATCH_MAX_LOGS == 512u, "safe_hook must provide 512 patch logs");
_Static_assert(ENTRY_LIMIT == 2048u, "hook_registry must provide 2048 entries");

/* ---- Deterministic MinHook mock for offline capacity and RETAINED injection ---- */
typedef struct MockMhEntry {
    int   created;
    int   enabled;
    void *target;
    void *detour;
    void *orig;
} MockMhEntry;

static MockMhEntry g_mh[600];
static uint32_t    g_mh_count = 0;
static uint32_t    g_mh_create_calls = 0;
static uint32_t    g_mh_enable_calls = 0;
static uint32_t    g_mh_disable_calls = 0;
static uint32_t    g_mh_remove_calls = 0;
static void       *g_mh_fail_disable_target = NULL;
static uint8_t     g_fake_trampolines[600];

static MockMhEntry *mh_find(LPVOID target) {
    for (uint32_t i = 0; i < g_mh_count; ++i) {
        if (g_mh[i].created && g_mh[i].target == target) return &g_mh[i];
    }
    return NULL;
}

MH_STATUS WINAPI MH_CreateHook(LPVOID pTarget, LPVOID pDetour, LPVOID *ppOriginal) {
    ++g_mh_create_calls;
    if (!pTarget || !pDetour) return MH_ERROR_NOT_EXECUTABLE;
    if (mh_find(pTarget)) return MH_ERROR_ALREADY_CREATED;
    if (g_mh_count >= (uint32_t)(sizeof(g_mh) / sizeof(g_mh[0]))) return MH_ERROR_MEMORY_ALLOC;
    MockMhEntry *e = &g_mh[g_mh_count];
    e->created = 1;
    e->enabled = 0;
    e->target = pTarget;
    e->detour = pDetour;
    e->orig = (void *)&g_fake_trampolines[g_mh_count];
    ++g_mh_count;
    if (ppOriginal) *ppOriginal = e->orig;
    return MH_OK;
}

MH_STATUS WINAPI MH_EnableHook(LPVOID pTarget) {
    ++g_mh_enable_calls;
    MockMhEntry *e = mh_find(pTarget);
    if (!e) return MH_ERROR_NOT_CREATED;
    if (e->enabled) return MH_ERROR_ENABLED;
    e->enabled = 1;
    return MH_OK;
}

MH_STATUS WINAPI MH_DisableHook(LPVOID pTarget) {
    ++g_mh_disable_calls;
    MockMhEntry *e = mh_find(pTarget);
    if (!e) return MH_ERROR_NOT_CREATED;
    if (g_mh_fail_disable_target && pTarget == g_mh_fail_disable_target) {
        return MH_ERROR_MEMORY_PROTECT;
    }
    if (!e->enabled) return MH_ERROR_DISABLED;
    e->enabled = 0;
    return MH_OK;
}

MH_STATUS WINAPI MH_RemoveHook(LPVOID pTarget) {
    ++g_mh_remove_calls;
    MockMhEntry *e = mh_find(pTarget);
    if (!e) return MH_ERROR_NOT_CREATED;
    memset(e, 0, sizeof(*e));
    return MH_OK;
}

static void dummy_pre(V3MF_HookCall *call) { (void)call; }
static void dummy_raw_detour(void) {}

static void count_enum_cb(const V3MF_HookInfo *info, void *user) {
    (void)info;
    ++(*(uint32_t *)user);
}

static uint8_t g_fake_code[600u * 32u];
static uint8_t g_patch_mem[600u];
static uint8_t g_registry_space[2200u * 32u];

static void *code_target(uint32_t idx) {
    /* 32-byte stride prevents 10-byte [target-5, target+5) conflict overlaps. */
    return (void *)(g_fake_code + 16u + (size_t)idx * 32u);
}

static void *registry_target(uint32_t idx) {
    return (void *)(g_registry_space + 16u + (size_t)idx * 32u);
}

int main(void) {
    const HMODULE owner_a = (HMODULE)(uintptr_t)0x1001u;
    const HMODULE owner_b = (HMODULE)(uintptr_t)0x2002u;

    assert(v3mf_hook_subsystem_init(NULL, NULL, NULL) == V3MF_OK);

    /* 1. Fill all 512 safe/raw hook slots and confirm 513th fails with V3MF_EQUOTA. */
    for (uint32_t i = 0; i < 256u; ++i) {
        assert(v3mf_hook_safe_add(owner_a, code_target(i), dummy_pre, NULL, NULL) == V3MF_OK);
    }
    for (uint32_t i = 256u; i < 512u; ++i) {
        void *orig = NULL;
        assert(v3mf_hook_raw_add(owner_b, code_target(i), (void *)&dummy_raw_detour, &orig) == V3MF_OK);
        assert(orig != NULL);
    }
    assert(g_mh_create_calls == 512u);
    assert(v3mf_hook_safe_add(owner_a, code_target(512u), dummy_pre, NULL, NULL) == V3MF_EQUOTA);
    {
        void *orig = NULL;
        assert(v3mf_hook_raw_add(owner_b, code_target(512u), (void *)&dummy_raw_detour, &orig) == V3MF_EQUOTA);
        assert(orig == NULL);
    }

    uint32_t enum_count = 0;
    assert(v3_hook_enum(count_enum_cb, &enum_count) == 512);
    assert(enum_count == 512u);

    /* 2. Disable-and-reuse keeps trampolines (0 MH_RemoveHook) and reuses existing slots at full capacity. */
    assert(v3mf_hook_remove(owner_a, code_target(0u)) == V3MF_OK);
    assert(v3mf_hook_remove(owner_b, code_target(256u)) == V3MF_OK);
    assert(g_mh_remove_calls == 0u);

    V3MF_HookInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    assert(v3_hook_query(code_target(0u), &info) == V3MF_ENOTFOUND);
    assert(v3_hook_query(code_target(256u), &info) == V3MF_ENOTFOUND);

    /* Brand-new target still hits V3MF_EQUOTA because all 512 trampolines stay permanently bound. */
    assert(v3mf_hook_safe_add(owner_a, code_target(512u), dummy_pre, NULL, NULL) == V3MF_EQUOTA);

    /* Re-hooking disabled targets reuses their bound slots without calling MH_CreateHook again. */
    {
        void *orig = NULL;
        assert(v3mf_hook_raw_add(owner_a, code_target(0u), (void *)&dummy_raw_detour, &orig) == V3MF_OK);
        assert(orig != NULL);
        assert(v3mf_hook_safe_add(owner_b, code_target(256u), dummy_pre, NULL, NULL) == V3MF_OK);
        assert(g_mh_create_calls == 512u);
    }

    /* 3. Inject MH_DisableHook failure to verify V3MF_HOOK_RETAINED + original passthrough safety. */
    void *retained_target = code_target(0u);
    V3mfSafeSlot *retained_slot = find_bound_slot_locked(retained_target);
    assert(retained_slot != NULL && retained_slot->original != NULL);
    g_mh_fail_disable_target = retained_target;
    assert(v3mf_hook_remove(owner_a, retained_target) != V3MF_OK);
    g_mh_fail_disable_target = NULL;
    assert(retained_slot->thunk_addr == retained_slot->original);
    assert(!retained_slot->in_use);

    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    assert(v3_hook_query(retained_target, &info) == V3MF_OK);
    assert(info.state == V3MF_HOOK_RETAINED && info.writers == 0u);
    assert(v3mf_hook_safe_add(owner_a, retained_target, dummy_pre, NULL, NULL) == V3MF_EHOOK_CONFLICT);
    {
        void *orig = NULL;
        assert(v3mf_hook_raw_add(owner_b, retained_target, (void *)&dummy_raw_detour, &orig) == V3MF_EHOOK_CONFLICT);
        assert(orig == NULL);
    }

    /* 4. Fill all 512 memory patch logs, reject 513th with V3MF_EQUOTA, and verify rollback restoration. */
    for (uint32_t i = 0; i < 600u; ++i) g_patch_mem[i] = (uint8_t)(i & 0xFFu);
    const uint8_t patched_val = 0xA5u;
    for (uint32_t i = 0; i < 512u; ++i) {
        assert(v3mf_patch_bytes_apply(owner_a, &g_patch_mem[i], &patched_val, 1u) == V3MF_OK);
        assert(g_patch_mem[i] == patched_val);
    }
    assert(v3mf_patch_bytes_apply(owner_a, &g_patch_mem[512u], &patched_val, 1u) == V3MF_EQUOTA);

    /* Confirm combined active hooks (512) + patches (512) = 1024 entries coexist cleanly in 2048 table. */
    enum_count = 0;
    assert(v3_hook_enum(count_enum_cb, &enum_count) == 1024);
    assert(enum_count == 1024u);

    /* Rollback owner_a: all 512 patches restore exact original bytes and owner_a's hooks disable cleanly. */
    v3mf_hook_rollback_owner(owner_a);
    for (uint32_t i = 0; i < 512u; ++i) {
        assert(g_patch_mem[i] == (uint8_t)(i & 0xFFu));
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        assert(v3_hook_query(&g_patch_mem[i], &info) == V3MF_ENOTFOUND);
    }
    assert(g_mh_remove_calls == 0u);

    /* Retained entry from owner_a must stay RETAINED even after rollback. */
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    assert(v3_hook_query(retained_target, &info) == V3MF_OK && info.state == V3MF_HOOK_RETAINED);

    /* Rollback owner_b as well, leaving only the 1 RETAINED entry in the registry. */
    v3mf_hook_rollback_owner(owner_b);
    enum_count = 0;
    assert(v3_hook_enum(count_enum_cb, &enum_count) == 1);
    assert(enum_count == 1u);

    /* Verify patch logs can be reused after rollback. */
    assert(v3mf_patch_bytes_apply(owner_b, &g_patch_mem[0], &patched_val, 1u) == V3MF_OK);
    assert(g_patch_mem[0] == patched_val);
    v3mf_hook_rollback_owner(owner_b);
    assert(g_patch_mem[0] == 0u);

    /* 5. Fill hook_registry up to ENTRY_LIMIT (2048), surpassing legacy 1024 cap, then verify V3MF_EQUOTA. */
    const uint32_t remaining = ENTRY_LIMIT - 1u; /* 1 RETAINED entry occupies slot 0 */
    for (uint32_t i = 0; i < remaining; ++i) {
        uint32_t kind = (i & 1u) ? V3MF_HOOK_TASK : V3MF_HOOK_PATCH;
        size_t sz = (kind == V3MF_HOOK_PATCH) ? 4u : 0u;
        assert(v3_hook_claim(registry_target(i), kind, sz) == V3MF_OK);
        if (i == 1500u) {
            v3_hook_update(registry_target(i), kind, V3MF_HOOK_RETAINED, 0u);
        } else {
            v3_hook_update(registry_target(i), kind, V3MF_HOOK_ACTIVE, 1u);
        }
    }
    assert(v3_hook_claim(registry_target(remaining), V3MF_HOOK_TASK, 0u) == V3MF_EQUOTA);
    assert(v3_hook_claim(registry_target(remaining), V3MF_HOOK_PATCH, 4u) == V3MF_EQUOTA);

    enum_count = 0;
    assert(v3_hook_enum(count_enum_cb, &enum_count) == (int)ENTRY_LIMIT);
    assert(enum_count == ENTRY_LIMIT);

    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    assert(v3_hook_query(registry_target(1500u), &info) == V3MF_OK);
    assert(info.state == V3MF_HOOK_RETAINED && info.writers == 0u);

    /* Releasing one entry restores capacity for a new claim. */
    v3_hook_release(registry_target(0u), V3MF_HOOK_PATCH);
    assert(v3_hook_claim(registry_target(remaining), V3MF_HOOK_TASK, 0u) == V3MF_OK);
    assert(v3_hook_claim(registry_target(remaining + 1u), V3MF_HOOK_TASK, 0u) == V3MF_EQUOTA);

    /* Clean up synthetic registry entries. */
    v3_hook_release(registry_target(remaining), V3MF_HOOK_TASK);
    for (uint32_t i = 1u; i < remaining; ++i) {
        uint32_t kind = (i & 1u) ? V3MF_HOOK_TASK : V3MF_HOOK_PATCH;
        v3_hook_release(registry_target(i), kind);
    }
    enum_count = 0;
    assert(v3_hook_enum(count_enum_cb, &enum_count) == 1);
    assert(enum_count == 1u);

    puts("[hook_capacity] PASS: 512 slots, 512 patch logs, 2048 registry, reuse, rollback and RETAINED");
    return 0;
}
