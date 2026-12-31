#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "task_pool.hpp"

namespace {
v3::TaskPool pool;
}

// CPdxFixedAllocator objects can be destroyed by a different worker. The FLS
// cleanup routine and the owning DLL must remain resident for the entire game.
extern "C" __declspec(dllexport) BOOL WINAPI V3OpenTaskPool() {
    HMODULE pinned = nullptr;
    auto image = GetModuleHandleW(L"victoria3.exe");
    return image && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&V3OpenTaskPool), &pinned) &&
        pool.init(reinterpret_cast<uintptr_t>(image));
}

extern "C" __declspec(dllexport) void* WINAPI V3TakeTask(void* owner, size_t bytes, unsigned align) {
    return pool.try_alloc(owner, bytes, align);
}

extern "C" __declspec(dllexport) BOOL WINAPI V3ReturnTask(void* owner, void* ptr) {
    return pool.try_free(owner, ptr);
}

extern "C" __declspec(dllexport) size_t WINAPI V3TaskPoolBytes() {
    return pool.committed_bytes();
}
