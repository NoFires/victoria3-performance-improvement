// MinHook link wrappers for V3TaskQueue only. Keep its bulk enable/rollback
// local to the task engine while sharing entry ownership with V3ModFramework.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <MinHook.h>
#include "../../framework/src/hook_registry.h"

namespace {
struct Operation {
    SRWLOCK* lock = v3_hook_writer_lock();
    Operation() { AcquireSRWLockExclusive(lock); }
    ~Operation() { ReleaseSRWLockExclusive(lock); }
};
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
    const auto status = __real_MH_CreateHook(target, detour, original);
    if (status != MH_OK) v3_hook_release(target, V3MF_HOOK_TASK);
    return status;
}

MH_STATUS WINAPI __wrap_MH_RemoveHook(void* target) {
    Operation guard;
    const auto status = __real_MH_RemoveHook(target);
    if (status == MH_OK) v3_hook_release(target, V3MF_HOOK_TASK);
    return status;
}

MH_STATUS WINAPI __wrap_MH_EnableHook(void* target) {
    Operation guard;
    const auto status = __real_MH_EnableHook(target);
    if (status == MH_OK || status == MH_ERROR_ENABLED)
        v3_hook_update(target, V3MF_HOOK_TASK, V3MF_HOOK_ACTIVE, 1);
    return status;
}

MH_STATUS WINAPI __wrap_MH_DisableHook(void* target) {
    Operation guard;
    const auto status = __real_MH_DisableHook(target);
    // MH_DisableHook keeps the original trampoline. Block other writers until
    // successful removal, even when the caller is undoing a partial enable.
    if (status == MH_OK || status == MH_ERROR_DISABLED)
        v3_hook_update(target, V3MF_HOOK_TASK, V3MF_HOOK_RETAINED, 0);
    return status;
}

MH_STATUS WINAPI __wrap_MH_Uninitialize() {
    Operation guard;
    const auto status = __real_MH_Uninitialize();
    if (status == MH_OK) v3_hook_release(nullptr, V3MF_HOOK_TASK);
    return status;
}
}
