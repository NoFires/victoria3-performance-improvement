#pragma once

#include <windows.h>
#include <cwchar>
#include "low_mem_gfx.hpp"

namespace v3::memory {

inline bool low_memory_enabled() noexcept {
    char opt[32]{};
    const DWORD n = GetEnvironmentVariableA("V3PERF_LOW_MEM", opt, sizeof(opt));
    const auto mode = low_mem_gfx::parse_low_mem_mode(n < sizeof(opt) ? opt : nullptr);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    return low_mem_gfx::is_low_mem_active(mode, GlobalMemoryStatusEx(&ms) ? ms.ullTotalPhys : 0);
}

inline constexpr wchar_t kPageDelay[] = L"MIMALLOC_DECOMMIT_DELAY";
inline constexpr wchar_t kSegmentDelay[] = L"MIMALLOC_SEGMENT_DECOMMIT_DELAY";

// Never turn a user-supplied zero page delay into the unstable (0, 0) pair.
inline bool decommit_idle_segments() noexcept {
    wchar_t page[3]{};
    return GetEnvironmentVariableW(kPageDelay, page, 3) == 2 &&
           std::wcscmp(page, L"10") == 0 && low_memory_enabled();
}

// Tests may pin the standard policy even when exercising low-memory graphics.
inline int expected_segment_delay() noexcept {
    wchar_t value[4]{};
    const DWORD n = GetEnvironmentVariableW(kSegmentDelay, value, 4);
    if (n == 1 && value[0] == L'0') return 0;
    if (n == 3 && std::wcscmp(value, L"100") == 0) return 100;
    return decommit_idle_segments() ? 0 : 100;
}

inline bool set_default(const wchar_t* name, const wchar_t* value) noexcept {
    if (GetEnvironmentVariableW(name, nullptr, 0) != 0 ||
        GetLastError() != ERROR_ENVVAR_NOT_FOUND) return true;
    return SetEnvironmentVariableW(name, value) != FALSE;
}

// Run before the allocator latches options. Keep page reuse even when fully
// idle segments are decommitted immediately. Respect inherited overrides.
inline bool prepare_environment() noexcept {
    return set_default(L"MIMALLOC_EAGER_COMMIT", L"0") &&
           set_default(L"MIMALLOC_ABANDONED_PAGE_DECOMMIT", L"1") &&
           set_default(kPageDelay, L"10") &&
           set_default(kSegmentDelay, decommit_idle_segments() ? L"0" : L"100");
}

} // namespace v3::memory
