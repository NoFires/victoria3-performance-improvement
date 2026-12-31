#pragma once

#include "../shared/play_launch.hpp"
#include <windows.h>

namespace v3::play_launch {

inline bool framework_disabled() noexcept {
    wchar_t value[2]{};
    return GetEnvironmentVariableW(L"V3PERF_MOD_FRAMEWORK", value, 2) == 1 && value[0] == L'0';
}

// The standard archive replaces version.dll, which belongs to the external host in plugin mode.
inline bool can_apply_standard_update(const std::filesystem::path& plugin_loader) noexcept {
    if (GetFileAttributesW(plugin_loader.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

// Keep player preferences. Direct and dowser launches set their own activation marker.
inline DWORD clear_experiment_env() {
    auto* block = GetEnvironmentStringsW();
    if (!block) return GetLastError();
    DWORD error = ERROR_SUCCESS;
    constexpr std::wstring_view prefix = L"V3PERF_";
    for (const auto* p = block; *p;) {
        const std::wstring_view entry(p);
        p += entry.size() + 1;
        if (!ascii_iequals(entry.substr(0, prefix.size()), prefix)) continue;
        const auto name = entry.substr(0, entry.find(L'='));
        const auto key = name.substr(prefix.size());
        if (ascii_iequals(key, L"PACE_MS") || ascii_iequals(key, L"PACE_MAX_MS") ||
            ascii_iequals(key, L"MP_PACE_MS") || ascii_iequals(key, L"GUI_TICKS") ||
            ascii_iequals(key, L"AUTO_TASKTHREADS") || ascii_iequals(key, L"LOW_MEM") ||
            ascii_iequals(key, L"MOD_FRAMEWORK")) continue;
        if (!SetEnvironmentVariableW(std::wstring(name).c_str(), nullptr)) {
            error = GetLastError();
            break;
        }
    }
    FreeEnvironmentStringsW(block);
    return error;
}

}  // namespace v3::play_launch
