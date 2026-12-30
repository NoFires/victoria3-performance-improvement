#pragma once

#include "play_launch.hpp"
#include <windows.h>

namespace v3::play_launch {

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
            ascii_iequals(key, L"AUTO_TASKTHREADS") || ascii_iequals(key, L"LOW_MEM")) continue;
        if (!SetEnvironmentVariableW(std::wstring(name).c_str(), nullptr)) {
            error = GetLastError();
            break;
        }
    }
    FreeEnvironmentStringsW(block);
    return error;
}

}  // namespace v3::play_launch
