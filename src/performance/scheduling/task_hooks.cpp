// MinHook link wrappers for V3TaskQueue only. Keep its bulk enable/rollback
// local to the task engine while sharing entry ownership with V3ModFramework.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <MinHook.h>
#include <cstddef>
#include <cstdint>
#include "../../framework/src/hook_registry.h"
#include "session_reset.hpp"

namespace {
struct Operation {
    SRWLOCK* lock = v3_hook_writer_lock();
    Operation() { AcquireSRWLockExclusive(lock); }
    ~Operation() { ReleaseSRWLockExclusive(lock); }
};

constexpr std::size_t kMaxBatchHooks = 512u;
bool g_batch_recording = false;
bool g_batch_overflow = false;
const unsigned char* g_batch_image = nullptr;
std::size_t g_batch_count = 0u;
void* g_batch_targets[kMaxBatchHooks]{};
bool g_batch_enabled[kMaxBatchHooks]{};

bool is_protected_session_target(const void* target) noexcept {
    if (!g_batch_image || !target) return false;
    const auto base = reinterpret_cast<std::uintptr_t>(g_batch_image);
    const auto addr = reinterpret_cast<std::uintptr_t>(target);
    if (addr < base) return false;
    return v3::session_reset::is_session_hook_rva(addr - base);
}

bool batch_has_target_locked(const void* target) noexcept {
    for (std::size_t i = 0; i < g_batch_count; ++i) {
        if (g_batch_targets[i] == target) return true;
    }
    return false;
}

void record_batch_target_locked(void* target) noexcept {
    if (!g_batch_recording || !target || is_protected_session_target(target)) return;
    if (batch_has_target_locked(target)) return;
    if (g_batch_count >= kMaxBatchHooks) {
        g_batch_overflow = true;
        return;
    }
    g_batch_targets[g_batch_count] = target;
    g_batch_enabled[g_batch_count] = false;
    ++g_batch_count;
}

void mark_batch_enabled_locked(void* target, bool enabled) noexcept {
    if (!g_batch_recording || !target) return;
    for (std::size_t i = 0; i < g_batch_count; ++i) {
        if (g_batch_targets[i] == target) {
            g_batch_enabled[i] = enabled;
            return;
        }
    }
}

void erase_batch_target_locked(void* target) noexcept {
    if (!g_batch_recording || !target) return;
    for (std::size_t i = 0; i < g_batch_count; ++i) {
        if (g_batch_targets[i] == target) {
            for (std::size_t j = i + 1; j < g_batch_count; ++j) {
                g_batch_targets[j - 1] = g_batch_targets[j];
                g_batch_enabled[j - 1] = g_batch_enabled[j];
            }
            --g_batch_count;
            g_batch_targets[g_batch_count] = nullptr;
            g_batch_enabled[g_batch_count] = false;
            return;
        }
    }
}
}

extern "C" {
MH_STATUS WINAPI __real_MH_CreateHook(void*, void*, void**);
MH_STATUS WINAPI __real_MH_RemoveHook(void*);
MH_STATUS WINAPI __real_MH_EnableHook(void*);
MH_STATUS WINAPI __real_MH_DisableHook(void*);
MH_STATUS WINAPI __real_MH_Uninitialize();

MH_STATUS WINAPI __wrap_MH_CreateHook(void* target, void* detour, void** original) {
    Operation guard;
    const auto rc = v3_hook_claim(target, V3MF_HOOK_TASK, 0);
    if (rc == V3MF_EHOOK_CONFLICT) return MH_ERROR_ALREADY_CREATED;
    if (rc != V3MF_OK) return rc == V3MF_EARG ? MH_ERROR_NOT_EXECUTABLE : MH_ERROR_MEMORY_ALLOC;
    if (g_batch_recording && target && !is_protected_session_target(target) &&
        !batch_has_target_locked(target) && g_batch_count >= kMaxBatchHooks) {
        g_batch_overflow = true;
        v3_hook_release(target, V3MF_HOOK_TASK);
        return MH_ERROR_MEMORY_ALLOC;
    }
    const auto status = __real_MH_CreateHook(target, detour, original);
    if (status != MH_OK) {
        v3_hook_release(target, V3MF_HOOK_TASK);
    } else {
        record_batch_target_locked(target);
    }
    return status;
}

MH_STATUS WINAPI __wrap_MH_RemoveHook(void* target) {
    Operation guard;
    const auto status = __real_MH_RemoveHook(target);
    if (status == MH_OK) {
        v3_hook_release(target, V3MF_HOOK_TASK);
        erase_batch_target_locked(target);
    }
    return status;
}

MH_STATUS WINAPI __wrap_MH_EnableHook(void* target) {
    Operation guard;
    const auto status = __real_MH_EnableHook(target);
    if (status == MH_OK || status == MH_ERROR_ENABLED) {
        v3_hook_update(target, V3MF_HOOK_TASK, V3MF_HOOK_ACTIVE, 1);
        if (target != MH_ALL_HOOKS) mark_batch_enabled_locked(target, true);
    }
    return status;
}

MH_STATUS WINAPI __wrap_MH_DisableHook(void* target) {
    Operation guard;
    const auto status = __real_MH_DisableHook(target);
    // MH_DisableHook keeps the original trampoline. Block other writers until
    // successful removal, even when the caller is undoing a partial enable.
    if (status == MH_OK || status == MH_ERROR_DISABLED) {
        v3_hook_update(target, V3MF_HOOK_TASK, V3MF_HOOK_RETAINED, 0);
        if (target != MH_ALL_HOOKS) mark_batch_enabled_locked(target, false);
    }
    return status;
}

MH_STATUS WINAPI __wrap_MH_Uninitialize() {
    Operation guard;
    const auto status = __real_MH_Uninitialize();
    if (status == MH_OK) {
        v3_hook_release(nullptr, V3MF_HOOK_TASK);
        g_batch_recording = false;
        g_batch_overflow = false;
        g_batch_count = 0u;
    }
    return status;
}

void v3_task_batch_begin(const unsigned char* image) noexcept {
    Operation guard;
    g_batch_image = image;
    g_batch_count = 0u;
    g_batch_overflow = false;
    g_batch_recording = true;
}

void v3_task_batch_commit() noexcept {
    Operation guard;
    g_batch_recording = false;
    g_batch_overflow = false;
    g_batch_count = 0u;
    g_batch_image = nullptr;
}

void v3_task_batch_rollback_prepared() noexcept {
    void* targets[kMaxBatchHooks]{};
    bool enabled[kMaxBatchHooks]{};
    std::size_t count = 0u;
    {
        Operation guard;
        count = g_batch_count;
        for (std::size_t i = 0; i < count; ++i) {
            targets[i] = g_batch_targets[i];
            enabled[i] = g_batch_enabled[i];
            g_batch_targets[i] = nullptr;
            g_batch_enabled[i] = false;
        }
        g_batch_count = 0u;
        g_batch_overflow = false;
        g_batch_recording = false;
        g_batch_image = nullptr;
    }
    // Roll back ONLY this batch's non-session hooks; never touch session_reset or MH_Uninitialize.
    for (std::size_t rev = count; rev > 0u; --rev) {
        const std::size_t i = rev - 1u;
        bool can_remove = true;
        if (enabled[i]) {
            const MH_STATUS dis = MH_DisableHook(targets[i]);
            can_remove = (dis == MH_OK || dis == MH_ERROR_DISABLED);
        }
        if (can_remove) MH_RemoveHook(targets[i]);
    }
}

MH_STATUS v3_task_batch_enable_all(MH_STATUS* out_rollback, MH_STATUS* out_retry) noexcept {
    if (out_rollback) *out_rollback = MH_OK;
    if (out_retry) *out_retry = MH_OK;

    void* targets[kMaxBatchHooks]{};
    bool enabled[kMaxBatchHooks]{};
    std::size_t count = 0u;
    bool overflow = false;
    {
        Operation guard;
        count = g_batch_count;
        overflow = g_batch_overflow;
        for (std::size_t i = 0; i < count; ++i) {
            targets[i] = g_batch_targets[i];
            enabled[i] = g_batch_enabled[i];
            g_batch_targets[i] = nullptr;
            g_batch_enabled[i] = false;
        }
        g_batch_count = 0u;
        g_batch_overflow = false;
        g_batch_recording = false;
        g_batch_image = nullptr;
    }

    bool can_remove[kMaxBatchHooks]{};
    for (std::size_t i = 0; i < count; ++i) can_remove[i] = true;

    MH_STATUS fail_st = overflow ? MH_ERROR_MEMORY_ALLOC : MH_OK;
    if (fail_st == MH_OK) {
        for (std::size_t i = 0; i < count; ++i) {
            if (enabled[i]) continue;
            const MH_STATUS st = MH_EnableHook(targets[i]);
            if (st == MH_OK || st == MH_ERROR_ENABLED) {
                enabled[i] = true;
            } else {
                fail_st = st;
                break;
            }
        }
    }
    if (fail_st == MH_OK) return MH_OK;

    // Never call MH_DisableHook(MH_ALL_HOOKS): only disable hooks enabled in this batch,
    // preserving the 5 standalone session_reset hooks and any retained trampolines.
    MH_STATUS rollback_st = MH_OK;
    MH_STATUS retry_st = MH_OK;
    for (std::size_t rev = count; rev > 0u; --rev) {
        const std::size_t i = rev - 1u;
        if (!enabled[i]) continue;
        MH_STATUS st = MH_DisableHook(targets[i]);
        if (st != MH_OK && st != MH_ERROR_DISABLED) {
            if (rollback_st == MH_OK) rollback_st = st;
            const MH_STATUS again = MH_DisableHook(targets[i]);
            if (retry_st == MH_OK && again != MH_OK && again != MH_ERROR_DISABLED) retry_st = again;
            st = again;
        }
        can_remove[i] = (st == MH_OK || st == MH_ERROR_DISABLED);
    }
    for (std::size_t rev = count; rev > 0u; --rev) {
        const std::size_t i = rev - 1u;
        if (can_remove[i]) MH_RemoveHook(targets[i]);
    }
    if (out_rollback) *out_rollback = rollback_st;
    if (out_retry) *out_retry = retry_st;
    return fail_st;
}
}
