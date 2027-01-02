#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include "../scheduling/mp_state.hpp"

namespace v3::action_runtime_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaCollect = 0x167e0f0u;
constexpr std::uintptr_t kRvaNavySite = 0x165be4bu;
constexpr std::uintptr_t kRvaNavyRet = 0x165be55u;
constexpr std::uintptr_t kRvaNavyFilter = 0x165be72u;
constexpr std::uintptr_t kRvaGeneralSite = 0x165c555u;
constexpr std::uintptr_t kRvaGeneralRet = 0x165c565u;
constexpr std::uintptr_t kRvaCollectLoop = 0x167e148u;
constexpr std::uintptr_t kRvaCollectIdPush = 0x167e20au;
constexpr std::uintptr_t kRvaPeriod = 0x161a670u;
constexpr std::uintptr_t kRvaPeriodSwitch = 0x161a6dbu;
constexpr std::uintptr_t kRvaPeriodDynA = 0x161a719u;
constexpr std::uintptr_t kRvaPeriodDynB = 0x161a765u;
constexpr std::uintptr_t kRvaPeriodJumpTable = 0x161a9b4u;
constexpr std::uintptr_t kRvaPeriodDispatch = 0x161a9e4u;
constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;
constexpr std::uintptr_t kRvaInitAccess = 0x54658c8u;
constexpr std::uintptr_t kRvaPoolA = 0x5c3e220u;
constexpr std::uintptr_t kRvaPoolB = 0x5cabd88u;

using CollectFn = void (*)(const unsigned char*, unsigned char*, unsigned char*, int);

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled,
                                  unsigned long long batches,
                                  unsigned long long actions,
                                  unsigned long long cold,
                                  unsigned long long capacity,
                                  unsigned long long refused,
                                  unsigned long long calls_general,
                                  unsigned long long calls_navy,
                                  unsigned long long applied_general,
                                  unsigned long long applied_navy,
                                  unsigned long long selected_general,
                                  unsigned long long selected_navy,
                                  int error) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[action_batch] enabled=%u batches=%llu actions=%llu cold=%llu capacity=%llu refused=%llu "
        "calls=%llu navy=%llu applied=%llu navy_applied=%llu selected=%llu navy_selected=%llu error=%d\n",
        enabled, batches, actions, cold, capacity, refused,
        calls_general, calls_navy, applied_general, applied_navy,
        selected_general, selected_navy, error);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

// Verifies 1.15.3 signatures and resolves 0x161a670.
// NOTE: 0x167e0f0 is also hooked by navy_ai_prep_fast! When sharing the single
// hook owned by navy_ai_prep_fast, call prepare(base, enable, false) BEFORE
// navy_ai_prep_fast::prepare() so 0x167e0f0's entry bytes are still unpatched,
// then delegate non-navy calls (0x165c565) via try_collect() / collect_or_orig().
bool prepare(unsigned char* base, bool enable, bool install_hook = true) noexcept;

// Returns true if outputs were written directly in exact vanilla order, or false
// if the caller must invoke orig_167e0f0(ai, ptrs, ids, tick).
bool try_collect(const unsigned char* ai, unsigned char* ptrs, unsigned char* ids,
                 int tick, std::uintptr_t caller_rva) noexcept;

void collect_or_orig(const unsigned char* ai, unsigned char* ptrs, unsigned char* ids,
                     int tick, std::uintptr_t caller_rva, CollectFn orig) noexcept;

#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap) noexcept;
#endif

} // namespace v3::action_runtime_fast
