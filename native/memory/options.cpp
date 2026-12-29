#include <windows.h>
#include <cstring>

namespace {

bool set_env_if_unset(const wchar_t* name, const wchar_t* value) noexcept {
    wchar_t existing[2]{};
    if (GetEnvironmentVariableW(name, existing, 2) != 0 ||
        GetLastError() != ERROR_ENVVAR_NOT_FOUND) {
        return true;
    }
    return SetEnvironmentVariableW(name, value) != FALSE;
}

}  // namespace

// The helper calls this in its own process before creating the game. A DLL
// initialized after engine startup cannot reliably change allocator defaults.
// Preserve external overrides (e.g. A/B testing decommit delays).
extern "C" __declspec(dllexport) BOOL WINAPI V3PrepareMemory() {
    return set_env_if_unset(L"MIMALLOC_EAGER_COMMIT", L"0") &&
           set_env_if_unset(L"MIMALLOC_ABANDONED_PAGE_DECOMMIT", L"1") &&
           set_env_if_unset(L"MIMALLOC_DECOMMIT_DELAY", L"10") &&
           set_env_if_unset(L"MIMALLOC_SEGMENT_DECOMMIT_DELAY", L"100");
}

// Read back only after the host has verified the executable. No allocator writes.
extern "C" __declspec(dllexport) BOOL WINAPI V3MemorySnapshot(int* values) {
    if (!values) return FALSE;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto table = reinterpret_cast<const void*>(base + 0x5436bb0);
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(table, &region, sizeof(region)) || region.Type != MEM_IMAGE ||
        region.AllocationBase != GetModuleHandleW(nullptr)) return FALSE;
    BYTE options[24 * 32];
    SIZE_T copied = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), table, options, sizeof(options), &copied) ||
        copied != sizeof(options)) return FALSE;
    constexpr int indices[] = {3, 15, 23};
    constexpr uintptr_t names[] = {0x4666800, 0x4666948, 0x46669d8};
    int result[3];
    for (int i = 0; i < 3; ++i) {
        const auto entry = options + 32 * indices[i];
        int fields[3];
        uintptr_t name;
        std::memcpy(fields, entry, sizeof(fields));
        std::memcpy(&name, entry + 16, sizeof(name));
        if (name != base + names[i] || fields[2] != indices[i] || !fields[1]) return FALSE;
        result[i] = fields[0];
    }
    std::memcpy(values, result, sizeof(result));
    return TRUE;
}

// Read the global mi_stats_count_t counters without merging or resetting them.
// Each counter can advance independently while a sample is collected.
extern "C" __declspec(dllexport) BOOL WINAPI V3CommitSnapshot(unsigned long long* values) {
    if (!values) return FALSE;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    struct Count { long long total, freed, peak, current; } counters[2]{};
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(base + 0x5beb4c0),
            counters, sizeof(counters), &got) || got != sizeof(counters)) return FALSE;
    const auto item = reinterpret_cast<const unsigned char*>(base + 0x5436bb0 + 12 * 32);
    unsigned char copy[32];
    if (!ReadProcessMemory(GetCurrentProcess(), item, copy, sizeof(copy), &got) ||
        got != sizeof(copy)) return FALSE;
    int fields[3];
    uintptr_t name;
    std::memcpy(fields, copy, sizeof(fields));
    std::memcpy(&name, copy + 16, sizeof(name));
    if (name != base + 0x46668e0 || fields[2] != 12 ||
        counters[0].current < 0 || counters[1].current < 0) return FALSE;
    values[0] = counters[0].current;
    values[1] = counters[1].current;
    values[2] = counters[1].peak;
    values[3] = fields[1] ? fields[0] : 2;
    return TRUE;
}
