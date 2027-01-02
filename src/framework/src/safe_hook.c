/*
 * V3ModFramework - Clean-Room W^X Win64 Safe Hook & Ownership Rollback Engine
 *
 * SPDX-License-Identifier: MIT
 *
 * Features:
 *   - Single SRWLOCK serializing hook_safe, hook_raw, unhook, patch_bytes, and rollback
 *   - Dedicated RW data page + W^X RX 16-byte stub page (never RWX, never freed for in-flight safety)
 *   - Pure SSE2 Win64 assembly thunk (no AVX instructions required; .seh_proc unwind metadata)
 *   - Up to V3MF_HOOK_MAX_SUBSCRIBERS (8) subscribers per target with pre/post/skip_original/scratch[2]
 *   - Per-HMODULE attribution and deterministic byte-accurate patch rollback
 */
#include "safe_hook.h"
#include "hook_registry.h"
#include "../third_party/minhook/include/MinHook.h"
#include <string.h>
#include <stdlib.h>

/* Safe and raw hooks share the 512 permanent W^X stub/trampoline slots (8192 B RX stub page). */
#define V3MF_SAFE_MAX_SLOTS 512u
#define V3MF_PATCH_MAX_LOGS 512u
#define V3MF_STUB_SIZE      16u
#define V3MF_THUNK_FRAME_SZ 0x358u

/* Verify frozen V3MF_HookCall ABI and frame alignment assumptions */
V3MF_STATIC_ASSERT(sizeof(V3MF_HookCall) == 0x110u, "V3MF_HookCall size mismatch");
V3MF_STATIC_ASSERT((V3MF_THUNK_FRAME_SZ & 0xFu) == 8u, "thunk frame must satisfy RSP%16==0 after entry RSP%16==8");
V3MF_STATIC_ASSERT(0x080u + offsetof(V3MF_HookCall, args) == 0x080u, "frame.args offset");
V3MF_STATIC_ASSERT(0x080u + offsetof(V3MF_HookCall, xmm) == 0x100u, "frame.xmm offset");
V3MF_STATIC_ASSERT(0x080u + offsetof(V3MF_HookCall, ret) == 0x140u, "frame.ret offset");
V3MF_STATIC_ASSERT(0x080u + offsetof(V3MF_HookCall, skip_original) == 0x148u, "frame.skip_original offset");
V3MF_STATIC_ASSERT(0x080u + offsetof(V3MF_HookCall, xmm_ret) == 0x150u, "frame.xmm_ret offset");
V3MF_STATIC_ASSERT(0x080u + offsetof(V3MF_HookCall, original) == 0x170u, "frame.original offset");
V3MF_STATIC_ASSERT(0x080u + offsetof(V3MF_HookCall, return_address) == 0x178u, "frame.return_address offset");

typedef struct V3mfSafeSub {
    int          active;
    HMODULE      owner;
    v3mf_hook_fn pre;
    v3mf_hook_fn post;
    void        *user;
} V3mfSafeSub;

/* Lives in a permanently allocated RW data page; offset 0 is read by the 16-byte RX stub */
typedef struct V3mfSafeSlot {
    void       *thunk_addr;     /* +0x00: &v3mf_safe_thunk (safe mode) or raw detour (raw mode) */
    int         in_use;         /* 1 while actively holding subscribers or a raw hook */
    int         mh_created;     /* 1 once MH_CreateHook succeeded; trampoline lives forever (never MH_RemoveHook) */
    int         hook_installed; /* 1 while MH_EnableHook is active */
    int         is_raw_mode;    /* 1 = exclusive raw hook, 0 = multi-subscriber safe hook */
    HMODULE     raw_owner;
    void       *target;
    void       *original;
    void       *stub_addr;
    uint32_t    sub_count;
    V3mfSafeSub subs[V3MF_HOOK_MAX_SUBSCRIBERS];
} V3mfSafeSlot;

typedef struct V3mfPatchRecord {
    int      in_use;
    HMODULE  owner;
    void    *addr;
    size_t   len;
    uint8_t *orig_bytes;
} V3mfPatchRecord;

/* Per-invocation snapshot saved on the thunk stack frame ([rsp + 0x190 .. 0x2CF]) */
typedef struct V3mfSubSnapshot {
    HMODULE      owner;
    v3mf_hook_fn post;
    void        *user;
    uint64_t     scratch[2];
} V3mfSubSnapshot;

typedef struct V3mfSafeFrameState {
    uint32_t        entered;
    uint32_t        skip_orig;
    void           *target;
    void           *original;
    V3mfSubSnapshot subs[V3MF_HOOK_MAX_SUBSCRIBERS];
} V3mfSafeFrameState;

V3MF_STATIC_ASSERT(sizeof(V3mfSafeFrameState) <= 0x160u, "V3mfSafeFrameState exceeds thunk stack allocation");

static SRWLOCK            g_hook_lock = SRWLOCK_INIT;
static V3mfSafeSlot      *g_safe_slots = NULL;
static uint8_t           *g_stub_page = NULL;
static int                g_hook_ready = 0;
static V3mfPatchRecord    g_patch_logs[V3MF_PATCH_MAX_LOGS];
static v3mf_owner_swap_fn g_owner_swap = NULL;
static v3mf_hook_fault_fn g_fault_cb = NULL;
static int (*g_running)(HMODULE);

/* Assembly thunk entrypoint defined at bottom of this file */
extern void v3mf_safe_thunk(void);

static int invoke_hook_cb_seh(HMODULE owner, v3mf_hook_fn fn, V3MF_HookCall *frame, const char *stage) {
    if (!fn || (g_running && !g_running(owner))) return 0;
    HMODULE prev = g_owner_swap ? g_owner_swap(owner) : NULL;
    uint32_t code = 0;
    int faulted = 0;
#if defined(_MSC_VER) || defined(__clang__)
    __try {
        fn(frame);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        faulted = 1;
    }
#else
    fn(frame);
#endif
    if (g_owner_swap) g_owner_swap(prev);
    if (faulted && g_fault_cb) {
        g_fault_cb(owner, code, stage);
    }
    return faulted;
}

/*
 * Called by v3mf_safe_thunk before calling original.
 * Returns 1 to skip calling original, 0 to proceed with original call.
 */
int v3mf_safe_enter(V3mfSafeSlot *slot, V3MF_HookCall *frame, V3mfSafeFrameState *st) {
    memset(st, 0, sizeof(*st));
    frame->ret = 0;
    frame->skip_original = 0;
    frame->reserved_pad = 0;
    memset(&frame->xmm_ret, 0, sizeof(frame->xmm_ret));
    frame->user = NULL;
    frame->scratch[0] = 0;
    frame->scratch[1] = 0;

    if (!slot) return 1;

    /* Snapshot subscribers briefly under lock, then release lock before invoking callbacks */
    V3mfSafeSub snap[V3MF_HOOK_MAX_SUBSCRIBERS];
    uint32_t count = 0;
    AcquireSRWLockShared(&g_hook_lock);
    st->target = slot->target;
    st->original = slot->original;
    frame->target = slot->target;
    frame->original = slot->original;
    if (slot->in_use && slot->hook_installed) {
        for (uint32_t i = 0; i < V3MF_HOOK_MAX_SUBSCRIBERS; ++i) {
            if (slot->subs[i].active) {
                snap[count++] = slot->subs[i];
            }
        }
    }
    ReleaseSRWLockShared(&g_hook_lock);

    for (uint32_t i = 0; i < count; ++i) {
        st->subs[i].owner = snap[i].owner;
        st->subs[i].post = snap[i].post;
        st->subs[i].user = snap[i].user;
        st->subs[i].scratch[0] = 0;
        st->subs[i].scratch[1] = 0;

        frame->user = snap[i].user;
        frame->scratch[0] = 0;
        frame->scratch[1] = 0;
        frame->target = st->target;
        frame->original = st->original;

        st->entered = i + 1;
        if (snap[i].pre) {
            if (invoke_hook_cb_seh(snap[i].owner, snap[i].pre, frame, "hook_pre") != 0) {
                /* Do not run post callback of a subscriber that just faulted in pre */
                st->subs[i].post = NULL;
                continue;
            }
            st->subs[i].scratch[0] = frame->scratch[0];
            st->subs[i].scratch[1] = frame->scratch[1];
            if (frame->skip_original != 0) {
                st->skip_orig = 1;
                break;
            }
        }
    }

    frame->user = NULL;
    return st->skip_orig ? 1 : 0;
}

/* Called by v3mf_safe_thunk after original (or skipped original) in reverse order */
void v3mf_safe_leave(V3mfSafeSlot *slot, V3MF_HookCall *frame, V3mfSafeFrameState *st) {
    (void)slot;
    if (!st || !frame) return;
    for (uint32_t i = st->entered; i > 0; --i) {
        uint32_t idx = i - 1;
        if (!st->subs[idx].post) continue;
        frame->user = st->subs[idx].user;
        frame->target = st->target;
        frame->original = st->original;
        frame->scratch[0] = st->subs[idx].scratch[0];
        frame->scratch[1] = st->subs[idx].scratch[1];
        invoke_hook_cb_seh(st->subs[idx].owner, st->subs[idx].post, frame, "hook_post");
    }
    frame->user = NULL;
}

static int init_pages_locked(void) {
    if (g_hook_ready) return V3MF_OK;

    size_t data_bytes = sizeof(V3mfSafeSlot) * V3MF_SAFE_MAX_SLOTS;
    size_t stub_bytes = V3MF_STUB_SIZE * V3MF_SAFE_MAX_SLOTS;

    /* Dedicated RW data page (never executable, never freed) */
    g_safe_slots = (V3mfSafeSlot *)VirtualAlloc(NULL, data_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_safe_slots) {
        return V3MF_EFAIL;
    }

    /* Allocate stub page RW -> emit 16-byte stubs -> transition strictly to RX (W^X) */
    g_stub_page = (uint8_t *)VirtualAlloc(NULL, stub_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_stub_page) {
        VirtualFree(g_safe_slots, 0, MEM_RELEASE);
        g_safe_slots = NULL;
        return V3MF_EFAIL;
    }

    for (uint32_t i = 0; i < V3MF_SAFE_MAX_SLOTS; ++i) {
        uint8_t *stub = g_stub_page + (size_t)i * V3MF_STUB_SIZE;
        uint64_t slot_ptr = (uint64_t)(uintptr_t)&g_safe_slots[i];

        g_safe_slots[i].thunk_addr = (void *)&v3mf_safe_thunk;
        g_safe_slots[i].stub_addr = (void *)stub;

        /* 49 BA <imm64>: mov r10, imm64 (slot pointer) */
        stub[0] = 0x49u;
        stub[1] = 0xBAu;
        memcpy(stub + 2, &slot_ptr, sizeof(slot_ptr));
        /* 41 FF 62 00: jmp qword ptr [r10 + 0] (slot->thunk_addr) */
        stub[10] = 0x41u;
        stub[11] = 0xFFu;
        stub[12] = 0x62u;
        stub[13] = 0x00u;
        /* 90 90: nop padding to 16 bytes */
        stub[14] = 0x90u;
        stub[15] = 0x90u;
    }

    DWORD old_prot = 0;
    if (!VirtualProtect(g_stub_page, stub_bytes, PAGE_EXECUTE_READ, &old_prot)) {
        VirtualFree(g_stub_page, 0, MEM_RELEASE);
        VirtualFree(g_safe_slots, 0, MEM_RELEASE);
        g_stub_page = NULL;
        g_safe_slots = NULL;
        return V3MF_EFAIL;
    }
    FlushInstructionCache(GetCurrentProcess(), g_stub_page, stub_bytes);

    g_hook_ready = 1;
    return V3MF_OK;
}

int v3mf_hook_subsystem_init(v3mf_owner_swap_fn owner_swap, v3mf_hook_fault_fn fault_cb,
                              int (*running)(HMODULE)) {
    AcquireSRWLockExclusive(&g_hook_lock);
    g_owner_swap = owner_swap;
    g_fault_cb = fault_cb;
    g_running = running;
    int rc = init_pages_locked();
    ReleaseSRWLockExclusive(&g_hook_lock);
    return rc;
}

/* Locate slot permanently bound to `target` (whether currently active or disabled for reuse) */
static V3mfSafeSlot *find_bound_slot_locked(void *target) {
    if (!g_safe_slots) return NULL;
    for (uint32_t i = 0; i < V3MF_SAFE_MAX_SLOTS; ++i) {
        if (g_safe_slots[i].mh_created && g_safe_slots[i].target == target) {
            return &g_safe_slots[i];
        }
    }
    return NULL;
}

static V3mfSafeSlot *alloc_or_reuse_slot_locked(void *target) {
    V3mfSafeSlot *existing = find_bound_slot_locked(target);
    if (existing) return existing;
    if (!g_safe_slots) return NULL;
    for (uint32_t i = 0; i < V3MF_SAFE_MAX_SLOTS; ++i) {
        if (!g_safe_slots[i].mh_created && !g_safe_slots[i].in_use) {
            return &g_safe_slots[i];
        }
    }
    return NULL;
}

static int enable_slot_locked(V3mfSafeSlot *slot, void *target, void *jump_dest, void **out_orig) {
    InterlockedExchangePointer((PVOID volatile *)&slot->thunk_addr, jump_dest);
    if (!slot->mh_created) {
        void *orig = NULL;
        MH_STATUS st = MH_CreateHook(target, slot->stub_addr, &orig);
        if (st != MH_OK) {
            return (st == MH_ERROR_ALREADY_CREATED) ? V3MF_EHOOK_CONFLICT : (int)st;
        }
        slot->target = target;
        slot->original = orig;
        if (out_orig) *out_orig = orig;
        st = MH_EnableHook(target);
        if (st != MH_OK) {
            /* Safe to remove ONLY because it has never been enabled (0 threads can be inside trampoline) */
            MH_RemoveHook(target);
            slot->target = NULL;
            slot->original = NULL;
            if (out_orig) *out_orig = NULL;
            return (int)st;
        }
        slot->mh_created = 1;
        slot->hook_installed = 1;
        return V3MF_OK;
    }
    if (out_orig) *out_orig = slot->original;
    if (!slot->hook_installed) {
        MH_STATUS st = MH_EnableHook(target);
        if (st != MH_OK && st != MH_ERROR_ENABLED) {
            if (out_orig) *out_orig = NULL;
            return (int)st;
        }
        slot->hook_installed = 1;
    }
    return V3MF_OK;
}

/* Only the first writer takes a claim. A disabled slot still owns a trampoline,
 * but must reacquire its entry before reusing it. */
static int ensure_slot_hook_enabled_locked(V3mfSafeSlot *slot, void *target, void *jump_dest,
                                            void **out_orig, uint32_t kind) {
    int rc = v3_hook_claim(target, kind, 0);
    if (rc != V3MF_OK) return rc;
    SRWLOCK *writer = v3_hook_writer_lock();
    AcquireSRWLockExclusive(writer);
    rc = enable_slot_locked(slot, target, jump_dest, out_orig);
    ReleaseSRWLockExclusive(writer);
    if (rc == V3MF_OK) v3_hook_update(target, kind, V3MF_HOOK_ACTIVE, 1);
    else v3_hook_release(target, kind);
    return rc;
}

int v3mf_hook_safe_add(HMODULE owner, void *target, v3mf_hook_fn pre, v3mf_hook_fn post, void *user) {
    if (!target || (!pre && !post)) return V3MF_EARG;

    AcquireSRWLockExclusive(&g_hook_lock);
    if (init_pages_locked() != V3MF_OK) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EFAIL;
    }

    V3mfSafeSlot *slot = alloc_or_reuse_slot_locked(target);
    if (!slot) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EQUOTA;
    }
    if (slot->in_use && slot->is_raw_mode) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EHOOK_CONFLICT;
    }

    if (!slot->in_use) {
        memset(slot->subs, 0, sizeof(slot->subs));
        slot->subs[0].active = 1;
        slot->subs[0].owner = owner;
        slot->subs[0].pre = pre;
        slot->subs[0].post = post;
        slot->subs[0].user = user;
        slot->sub_count = 1;
        slot->is_raw_mode = 0;
        slot->raw_owner = NULL;
        slot->in_use = 1;

        int rc = ensure_slot_hook_enabled_locked(slot, target, (void *)&v3mf_safe_thunk, NULL, V3MF_HOOK_SAFE);
        if (rc != V3MF_OK) {
            slot->in_use = 0;
            slot->sub_count = 0;
            memset(slot->subs, 0, sizeof(slot->subs));
            ReleaseSRWLockExclusive(&g_hook_lock);
            return rc;
        }
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_OK;
    }

    /* Existing active safe-hook target: append subscriber */
    int free_idx = -1;
    for (uint32_t i = 0; i < V3MF_HOOK_MAX_SUBSCRIBERS; ++i) {
        if (!slot->subs[i].active) {
            free_idx = (int)i;
            break;
        }
    }
    if (free_idx < 0) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EQUOTA;
    }

    slot->subs[free_idx].active = 1;
    slot->subs[free_idx].owner = owner;
    slot->subs[free_idx].pre = pre;
    slot->subs[free_idx].post = post;
    slot->subs[free_idx].user = user;
    slot->sub_count++;
    v3_hook_update(target, V3MF_HOOK_SAFE, V3MF_HOOK_ACTIVE, slot->sub_count);

    ReleaseSRWLockExclusive(&g_hook_lock);
    return V3MF_OK;
}

int v3mf_hook_raw_add(HMODULE owner, void *target, void *detour, void **out_original) {
    if (!target || !detour) return V3MF_EARG;

    AcquireSRWLockExclusive(&g_hook_lock);
    if (init_pages_locked() != V3MF_OK) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EFAIL;
    }

    V3mfSafeSlot *slot = alloc_or_reuse_slot_locked(target);
    if (!slot) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EQUOTA;
    }
    if (slot->in_use) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EHOOK_CONFLICT;
    }

    int rc = ensure_slot_hook_enabled_locked(slot, target, detour, out_original, V3MF_HOOK_RAW);
    if (rc != V3MF_OK) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return rc;
    }

    memset(slot->subs, 0, sizeof(slot->subs));
    slot->sub_count = 0;
    slot->is_raw_mode = 1;
    slot->raw_owner = owner;
    slot->in_use = 1;

    ReleaseSRWLockExclusive(&g_hook_lock);
    return V3MF_OK;
}

/* Disable hook without calling MH_RemoveHook so in-flight threads in trampoline/thunk never fault */
static int slot_disable_keep_trampoline_locked(V3mfSafeSlot *slot) {
    uint32_t kind = slot->is_raw_mode ? V3MF_HOOK_RAW : V3MF_HOOK_SAFE;
    int rc = V3MF_OK;
    if (slot->hook_installed && slot->target) {
        SRWLOCK *writer = v3_hook_writer_lock();
        AcquireSRWLockExclusive(writer);
        MH_STATUS st = MH_DisableHook(slot->target);
        ReleaseSRWLockExclusive(writer);
        if (st == MH_OK || st == MH_ERROR_DISABLED) {
            slot->hook_installed = 0;
            v3_hook_release(slot->target, kind);
        } else {
            /* Do not let another writer overwrite a failed rollback, or keep
             * dispatching to a faulted raw plugin. */
            InterlockedExchangePointer((PVOID volatile *)&slot->thunk_addr, slot->original);
            v3_hook_update(slot->target, kind, V3MF_HOOK_RETAINED, 0);
            rc = (int)st;
        }
    }
    slot->in_use = 0;
    slot->is_raw_mode = 0;
    slot->raw_owner = NULL;
    slot->sub_count = 0;
    memset(slot->subs, 0, sizeof(slot->subs));
    return rc;
}

static int safe_slot_teardown_if_empty_locked(V3mfSafeSlot *slot) {
    uint32_t remaining = 0;
    for (uint32_t i = 0; i < V3MF_HOOK_MAX_SUBSCRIBERS; ++i) {
        if (slot->subs[i].active) ++remaining;
    }
    slot->sub_count = remaining;
    if (remaining == 0) return slot_disable_keep_trampoline_locked(slot);
    v3_hook_update(slot->target, V3MF_HOOK_SAFE, V3MF_HOOK_ACTIVE, remaining);
    return V3MF_OK;
}

int v3mf_hook_remove(HMODULE owner, void *target) {
    if (!target) return V3MF_EARG;

    AcquireSRWLockExclusive(&g_hook_lock);

    V3mfSafeSlot *ss = find_bound_slot_locked(target);
    if (!ss || !ss->in_use) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_ENOTFOUND;
    }

    if (ss->is_raw_mode) {
        if (owner != NULL && ss->raw_owner != owner) {
            ReleaseSRWLockExclusive(&g_hook_lock);
            return V3MF_EPERM;
        }
        int rc = slot_disable_keep_trampoline_locked(ss);
        ReleaseSRWLockExclusive(&g_hook_lock);
        return rc;
    }

    int removed = 0;
    for (uint32_t i = 0; i < V3MF_HOOK_MAX_SUBSCRIBERS; ++i) {
        if (ss->subs[i].active && (owner == NULL || ss->subs[i].owner == owner)) {
            memset(&ss->subs[i], 0, sizeof(ss->subs[i]));
            removed = 1;
        }
    }
    if (!removed) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EPERM;
    }
    int rc = safe_slot_teardown_if_empty_locked(ss);
    ReleaseSRWLockExclusive(&g_hook_lock);
    return rc;
}

int v3mf_patch_bytes_apply(HMODULE owner, void *addr, const void *data, size_t len) {
    if (!addr || !data || len == 0) return V3MF_EARG;
    if (len > V3MF_PATCH_MAX_BYTES) return V3MF_EQUOTA;

    AcquireSRWLockExclusive(&g_hook_lock);

    int rec_idx = -1;
    for (uint32_t i = 0; i < V3MF_PATCH_MAX_LOGS; ++i) {
        if (!g_patch_logs[i].in_use) {
            rec_idx = (int)i;
            break;
        }
    }
    if (rec_idx < 0) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EQUOTA;
    }

    uint8_t *backup = (uint8_t *)malloc(len);
    if (!backup) {
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EFAIL;
    }

    int rc = v3_hook_claim(addr, V3MF_HOOK_PATCH, len);
    if (rc != V3MF_OK) {
        free(backup);
        ReleaseSRWLockExclusive(&g_hook_lock);
        return rc;
    }

    DWORD old_prot = 0;
    SRWLOCK *writer = v3_hook_writer_lock();
    AcquireSRWLockExclusive(writer);
    if (!VirtualProtect(addr, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
        ReleaseSRWLockExclusive(writer);
        v3_hook_release(addr, V3MF_HOOK_PATCH);
        free(backup);
        ReleaseSRWLockExclusive(&g_hook_lock);
        return V3MF_EFAIL;
    }

    memcpy(backup, addr, len);
    memcpy(addr, data, len);

    DWORD dummy = 0;
    VirtualProtect(addr, len, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), addr, len);
    ReleaseSRWLockExclusive(writer);

    g_patch_logs[rec_idx].in_use = 1;
    g_patch_logs[rec_idx].owner = owner;
    g_patch_logs[rec_idx].addr = addr;
    g_patch_logs[rec_idx].len = len;
    g_patch_logs[rec_idx].orig_bytes = backup;
    v3_hook_update(addr, V3MF_HOOK_PATCH, V3MF_HOOK_ACTIVE, 1);

    ReleaseSRWLockExclusive(&g_hook_lock);
    return V3MF_OK;
}

void v3mf_hook_rollback_owner(HMODULE owner) {
    if (!owner) return;

    AcquireSRWLockExclusive(&g_hook_lock);

    /* 1. Revert memory patches in reverse chronological order */
    SRWLOCK *writer = v3_hook_writer_lock();
    AcquireSRWLockExclusive(writer);
    for (int i = (int)V3MF_PATCH_MAX_LOGS - 1; i >= 0; --i) {
        if (!g_patch_logs[i].in_use || g_patch_logs[i].owner != owner) continue;
        DWORD old_prot = 0;
        if (VirtualProtect(g_patch_logs[i].addr, g_patch_logs[i].len, PAGE_EXECUTE_READWRITE, &old_prot)) {
            memcpy(g_patch_logs[i].addr, g_patch_logs[i].orig_bytes, g_patch_logs[i].len);
            DWORD dummy = 0;
            VirtualProtect(g_patch_logs[i].addr, g_patch_logs[i].len, old_prot, &dummy);
            FlushInstructionCache(GetCurrentProcess(), g_patch_logs[i].addr, g_patch_logs[i].len);
            v3_hook_release(g_patch_logs[i].addr, V3MF_HOOK_PATCH);
        } else {
            v3_hook_update(g_patch_logs[i].addr, V3MF_HOOK_PATCH, V3MF_HOOK_RETAINED, 0);
            continue;
        }
        free(g_patch_logs[i].orig_bytes);
        memset(&g_patch_logs[i], 0, sizeof(g_patch_logs[i]));
    }

    ReleaseSRWLockExclusive(writer);

    /* 2. Disable raw & safe hooks owned by this module (keep trampolines alive!) */
    if (g_safe_slots) {
        for (uint32_t i = 0; i < V3MF_SAFE_MAX_SLOTS; ++i) {
            if (!g_safe_slots[i].in_use) continue;
            if (g_safe_slots[i].is_raw_mode) {
                if (g_safe_slots[i].raw_owner == owner) {
                    slot_disable_keep_trampoline_locked(&g_safe_slots[i]);
                }
                continue;
            }
            int touched = 0;
            for (uint32_t s = 0; s < V3MF_HOOK_MAX_SUBSCRIBERS; ++s) {
                if (g_safe_slots[i].subs[s].active && g_safe_slots[i].subs[s].owner == owner) {
                    memset(&g_safe_slots[i].subs[s], 0, sizeof(g_safe_slots[i].subs[s]));
                    touched = 1;
                }
            }
            if (touched) {
                safe_slot_teardown_if_empty_locked(&g_safe_slots[i]);
            }
        }
    }

    ReleaseSRWLockExclusive(&g_hook_lock);
}

/* ============================================================================
 * Pure SSE2 Win64 Safe Hook Pass-Through Thunk (GNU Intel syntax + SEH unwind)
 *
 * Entry contract from 16-byte RX stub:
 *   r10 = V3mfSafeSlot *slot
 *   RSP % 16 == 8 (caller return address at [RSP])
 *   caller stack arguments 4..15 at [RSP + 0x28 .. RSP + 0x80]
 *
 * Frame layout after `sub rsp, 0x358` (RSP % 16 == 0):
 *   [rsp + 0x000 .. 0x01F] : 32-byte Win64 shadow space
 *   [rsp + 0x020 .. 0x07F] : 12 forwarded stack argument slots (for original call)
 *   [rsp + 0x080 .. 0x18F] : V3MF_HookCall frame (0x110 bytes)
 *   [rsp + 0x190 .. 0x2EF] : V3mfSafeFrameState (0x160 bytes)
 *   [rsp + 0x2F0 .. 0x2FF] : saved xmm4
 *   [rsp + 0x300 .. 0x30F] : saved xmm5
 *   [rsp + 0x310]          : saved rax (preserves al for variadic calls)
 *   [rsp + 0x318]          : saved r10 (slot pointer)
 *   [rsp + 0x320]          : saved r11
 *   [rsp + 0x328]          : original trampoline pointer scratch
 *   [rsp + 0x358]          : original caller return address
 *   [rsp + 0x380 .. 0x3D8] : original caller stack args 4..15
 * ============================================================================ */
__asm__(
    ".text\n"
    ".intel_syntax noprefix\n"
    ".globl v3mf_safe_thunk\n"
    ".def v3mf_safe_thunk; .scl 2; .type 32; .endef\n"
    ".p2align 4\n"
    "v3mf_safe_thunk:\n"
    ".seh_proc v3mf_safe_thunk\n"
    "    sub rsp, 0x358\n"
    ".seh_stackalloc 0x358\n"
    ".seh_endprologue\n"

    /* Save volatile GPRs and XMM0..XMM5 (SSE2 movups, no AVX required) */
    "    mov [rsp + 0x310], rax\n"
    "    mov [rsp + 0x318], r10\n"
    "    mov [rsp + 0x320], r11\n"
    "    mov [rsp + 0x080], rcx\n"
    "    mov [rsp + 0x088], rdx\n"
    "    mov [rsp + 0x090], r8\n"
    "    mov [rsp + 0x098], r9\n"
    "    movups [rsp + 0x100], xmm0\n"
    "    movups [rsp + 0x110], xmm1\n"
    "    movups [rsp + 0x120], xmm2\n"
    "    movups [rsp + 0x130], xmm3\n"
    "    movups [rsp + 0x2F0], xmm4\n"
    "    movups [rsp + 0x300], xmm5\n"

    /* Record caller return address */
    "    mov r11, [rsp + 0x358]\n"
    "    mov [rsp + 0x178], r11\n"

    /* Copy caller stack args 4..15 into frame.args[4..15] */
    "    mov r11, [rsp + 0x380]; mov [rsp + 0x0A0], r11\n"
    "    mov r11, [rsp + 0x388]; mov [rsp + 0x0A8], r11\n"
    "    mov r11, [rsp + 0x390]; mov [rsp + 0x0B0], r11\n"
    "    mov r11, [rsp + 0x398]; mov [rsp + 0x0B8], r11\n"
    "    mov r11, [rsp + 0x3A0]; mov [rsp + 0x0C0], r11\n"
    "    mov r11, [rsp + 0x3A8]; mov [rsp + 0x0C8], r11\n"
    "    mov r11, [rsp + 0x3B0]; mov [rsp + 0x0D0], r11\n"
    "    mov r11, [rsp + 0x3B8]; mov [rsp + 0x0D8], r11\n"
    "    mov r11, [rsp + 0x3C0]; mov [rsp + 0x0E0], r11\n"
    "    mov r11, [rsp + 0x3C8]; mov [rsp + 0x0E8], r11\n"
    "    mov r11, [rsp + 0x3D0]; mov [rsp + 0x0F0], r11\n"
    "    mov r11, [rsp + 0x3D8]; mov [rsp + 0x0F8], r11\n"

    /* Invoke v3mf_safe_enter(slot, &frame, &state) */
    "    mov rcx, [rsp + 0x318]\n"
    "    lea rdx, [rsp + 0x080]\n"
    "    lea r8,  [rsp + 0x190]\n"
    "    call v3mf_safe_enter\n"
    "    test eax, eax\n"
    "    jnz .Lv3mf_skip_orig\n"

    /* Check original trampoline pointer */
    "    mov r11, [rsp + 0x170]\n"
    "    test r11, r11\n"
    "    jz .Lv3mf_skip_orig\n"
    "    mov [rsp + 0x328], r11\n"

    /* Forward potentially mutated stack args 4..15 to [rsp + 0x020 .. 0x078] */
    "    mov r11, [rsp + 0x0A0]; mov [rsp + 0x020], r11\n"
    "    mov r11, [rsp + 0x0A8]; mov [rsp + 0x028], r11\n"
    "    mov r11, [rsp + 0x0B0]; mov [rsp + 0x030], r11\n"
    "    mov r11, [rsp + 0x0B8]; mov [rsp + 0x038], r11\n"
    "    mov r11, [rsp + 0x0C0]; mov [rsp + 0x040], r11\n"
    "    mov r11, [rsp + 0x0C8]; mov [rsp + 0x048], r11\n"
    "    mov r11, [rsp + 0x0D0]; mov [rsp + 0x050], r11\n"
    "    mov r11, [rsp + 0x0D8]; mov [rsp + 0x058], r11\n"
    "    mov r11, [rsp + 0x0E0]; mov [rsp + 0x060], r11\n"
    "    mov r11, [rsp + 0x0E8]; mov [rsp + 0x068], r11\n"
    "    mov r11, [rsp + 0x0F0]; mov [rsp + 0x070], r11\n"
    "    mov r11, [rsp + 0x0F8]; mov [rsp + 0x078], r11\n"

    /* Reload potentially mutated register arguments and preserved volatiles */
    "    mov rcx, [rsp + 0x080]\n"
    "    mov rdx, [rsp + 0x088]\n"
    "    mov r8,  [rsp + 0x090]\n"
    "    mov r9,  [rsp + 0x098]\n"
    "    movups xmm0, [rsp + 0x100]\n"
    "    movups xmm1, [rsp + 0x110]\n"
    "    movups xmm2, [rsp + 0x120]\n"
    "    movups xmm3, [rsp + 0x130]\n"
    "    movups xmm4, [rsp + 0x2F0]\n"
    "    movups xmm5, [rsp + 0x300]\n"
    "    mov rax, [rsp + 0x310]\n"
    "    mov r10, [rsp + 0x318]\n"
    "    mov r11, [rsp + 0x320]\n"

    /* Call original function */
    "    call qword ptr [rsp + 0x328]\n"

    /* Capture integer & floating-point return values */
    "    mov [rsp + 0x140], rax\n"
    "    movups [rsp + 0x150], xmm0\n"

    ".Lv3mf_skip_orig:\n"
    /* Invoke v3mf_safe_leave(slot, &frame, &state) */
    "    mov rcx, [rsp + 0x318]\n"
    "    lea rdx, [rsp + 0x080]\n"
    "    lea r8,  [rsp + 0x190]\n"
    "    call v3mf_safe_leave\n"

    /* Return final values from frame->ret and frame->xmm_ret */
    "    mov rax, [rsp + 0x140]\n"
    "    movups xmm0, [rsp + 0x150]\n"
    "    movups xmm4, [rsp + 0x2F0]\n"
    "    movups xmm5, [rsp + 0x300]\n"

    "    add rsp, 0x358\n"
    "    ret\n"
    ".seh_endproc\n"
    ".att_syntax prefix\n"
);
