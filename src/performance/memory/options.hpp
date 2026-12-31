#pragma once

#include <windows.h>
#include <climits>
#include <cstdint>
#include <cstring>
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
inline constexpr int kDefaultSegmentDelay = 100;
inline constexpr wchar_t kDefaultSegmentDelayText[] = L"100";

// Honor explicit integer overrides (matching mimalloc's strtol -> int storage)
// so custom values do not emit a false mismatch warning.
inline int expected_segment_delay() noexcept {
    wchar_t value[16]{};
    const DWORD n = GetEnvironmentVariableW(kSegmentDelay, value, 16);
    if (n > 0 && n < 16) {
        bool negative = false;
        DWORD i = 0;
        if (value[0] == L'-') {
            negative = true;
            i = 1;
        }
        if (i < n) {
            constexpr std::uint64_t kMaxPos = static_cast<std::uint64_t>(INT_MAX);
            const std::uint64_t limit = negative ? (kMaxPos + 1u) : kMaxPos;
            std::uint64_t acc = 0;
            bool valid = true;
            for (; i < n; ++i) {
                const wchar_t ch = value[i];
                if (ch < L'0' || ch > L'9') {
                    valid = false;
                    break;
                }
                acc = acc * 10u + static_cast<std::uint64_t>(ch - L'0');
                if (acc > limit) {
                    valid = false;
                    break;
                }
            }
            if (valid) {
                if (!negative) return static_cast<int>(acc);
                return acc == (kMaxPos + 1u) ? INT_MIN : -static_cast<int>(acc);
            }
        }
    }
    return kDefaultSegmentDelay;
}

inline bool env_is_set(const wchar_t* name) noexcept {
    return GetEnvironmentVariableW(name, nullptr, 0) != 0 ||
           GetLastError() != ERROR_ENVVAR_NOT_FOUND;
}

inline bool set_default(const wchar_t* name, const wchar_t* value) noexcept {
    if (env_is_set(name)) return true;
    return SetEnvironmentVariableW(name, value) != FALSE;
}

// Run before the allocator latches options. Keep the unified (10, 100) policy
// across standard and low-memory modes to avoid segment-boundary fault thrash
// observed with (10, 0), while respecting inherited environment overrides.
inline bool prepare_environment() noexcept {
    return set_default(L"MIMALLOC_EAGER_COMMIT", L"0") &&
           set_default(L"MIMALLOC_ABANDONED_PAGE_DECOMMIT", L"1") &&
           set_default(kPageDelay, L"10") &&
           set_default(kSegmentDelay, kDefaultSegmentDelayText);
}

struct MemoryDefaultSpec {
    int index;
    std::uintptr_t name_rva;
    const wchar_t* env_name;
    const wchar_t* default_text;
    int value;
};

// Verified Victoria 3 1.15.3 mimalloc options table (0x5436bb0 + index * 0x20).
inline constexpr MemoryDefaultSpec kMemoryDefaults[4] = {
    {3, 0x4666800u, L"MIMALLOC_EAGER_COMMIT", L"0", 0},
    {12, 0x46668e0u, L"MIMALLOC_ABANDONED_PAGE_DECOMMIT", L"1", 1},
    {15, 0x4666948u, kPageDelay, L"10", 10},
    {23, 0x46669d8u, kSegmentDelay, kDefaultSegmentDelayText, kDefaultSegmentDelay},
};

// Apply default when env var is unset or already holds our default text (covers
// late StartPerformance env setup after early mi_option_init), while leaving
// any custom user-supplied MIMALLOC_* override untouched.
inline bool should_apply_memory_default(const wchar_t* env_name,
                                        const wchar_t* default_text) noexcept {
    wchar_t buf[32]{};
    const DWORD n = GetEnvironmentVariableW(env_name, buf, 32);
    if (n == 0) return GetLastError() == ERROR_ENVVAR_NOT_FOUND;
    if (n >= 32) return false;
    return std::wcscmp(buf, default_text) == 0;
}

inline bool apply_memory_defaults_to_table(unsigned char* table, std::uintptr_t base) noexcept {
    if (!table) return false;
    for (const auto& spec : kMemoryDefaults) {
        const unsigned char* entry = table + static_cast<std::size_t>(spec.index) * 32u;
        int idx = -1;
        std::uintptr_t name_ptr = 0;
        std::memcpy(&idx, entry + 8, sizeof(idx));
        std::memcpy(&name_ptr, entry + 16, sizeof(name_ptr));
        if (idx != spec.index || name_ptr != base + spec.name_rva) return false;
    }
    for (const auto& spec : kMemoryDefaults) {
        if (!should_apply_memory_default(spec.env_name, spec.default_text)) continue;
        unsigned char* entry = table + static_cast<std::size_t>(spec.index) * 32u;
        __atomic_store_n(reinterpret_cast<int*>(entry + 0), spec.value, __ATOMIC_RELAXED);
        __atomic_store_n(reinterpret_cast<int*>(entry + 4), 2, __ATOMIC_RELEASE);
    }
    return true;
}

} // namespace v3::memory
