#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::navy_ai_prep_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaCollectEntries = 0x167e0f0u;
constexpr std::uintptr_t kRvaSite165be50 = 0x165be50u;
constexpr std::uintptr_t kRvaRet165be55 = 0x165be55u;
constexpr std::uintptr_t kRvaGetDivisor = 0x161a670u;
constexpr std::uintptr_t kRvaArrayAssign = 0x0681760u;
constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;

constexpr std::size_t kCountryAiEntriesOff = 0xf0u;
constexpr std::size_t kCountryAiCountOff = 0xfcu;
constexpr std::size_t kCountryAiBaseOff = 0x50u;
constexpr std::size_t kEntryStride = 0x18u;
constexpr std::size_t kEntryTypeOff = 0x0cu;
constexpr std::int32_t kWantedTypeA = 0x16;
constexpr std::int32_t kWantedTypeB = 0x26;

// Verified signatures for Victoria 3 1.15.3.
inline constexpr char kSigCollectEntries[] =
    "\x44\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x53\x55\x56\x57\x41\x54"
    "\x41\x55\x48\x83\xec\x38\x48\x8b\xb1\xf0\x00\x00\x00\x33\xed\x48";
inline constexpr char kSigSite165be50[] =
    "\xe8\x9b\x22\x02\x00\x48\x8b\x4c\x24\x50\x48\x63\x44\x24\x5c\x4c\x8d\x04\xc1\x49\x3b\xc8\x0f\x84";
inline constexpr char kSigGetDivisor[] =
    "\x48\x89\x5c\x24\x18\x48\x89\x6c\x24\x20\x56\x57\x41\x56\x48\x81\xec\xb0\x00\x00\x00\x48\x8b\xd9";
inline constexpr char kSigArrayAssign[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x63\x41\x0c\x48\x8b\xfa\x48\x8b";

template <typename T>
inline T load_u(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline std::int32_t wrap_add_i32(std::int32_t a, std::int32_t b) noexcept {
    return static_cast<std::int32_t>(
        static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

struct PdxPtrArray {
    const unsigned char** data = nullptr; // +0x00
    std::int32_t cap = 0;                 // +0x08
    std::int32_t size = 0;                // +0x0c
    void* alloc = nullptr;                // +0x10
};
static_assert(sizeof(PdxPtrArray) == 0x18);

struct FilterResult {
    const unsigned char* entries[2]{};
    std::int32_t count = 0;
    bool has_16 = false;
    bool has_26 = false;
    bool ok = true; // false signals fallback (invalid input or divisor == 0)
};

// Pure core for caller 0x165be50 (ret 0x165be55):
// Only evaluates 0x161a670 for wanted types (0x16 / 0x26), keeps at most 2 pointers,
// breaks immediately once both bits are satisfied, and never touches out_vec_id.
template <typename DivFn>
inline FilterResult collect_wanted_pair(const unsigned char* begin,
                                        std::int32_t total_count,
                                        std::int32_t base_offset,
                                        std::int32_t tick_offset,
                                        DivFn&& get_divisor) noexcept {
    FilterResult r{};
    if (total_count == 0) return r;
    if (total_count < 0 || !begin) {
        r.ok = false;
        return r;
    }

    const std::int32_t base_idx = wrap_add_i32(base_offset, tick_offset);
    for (std::int32_t i = 0; i < total_count; ++i) {
        const unsigned char* const entry = begin + static_cast<std::size_t>(i) * kEntryStride;
        const std::int32_t type = load_u<std::int32_t>(entry + kEntryTypeOff);
        if (type == kWantedTypeA) {
            if (r.has_16) continue;
        } else if (type == kWantedTypeB) {
            if (r.has_26) continue;
        } else {
            continue;
        }

        const std::int32_t div = get_divisor(entry);
        if (div == 0) {
            r.ok = false;
            return r;
        }
        const std::int32_t idx = wrap_add_i32(base_idx, i);
        // Signed 32-bit remainder matches `cdq; idiv r8d`. Avoid INT32_MIN % -1 UB.
        const bool hit = (div == -1) ? true : ((idx % div) == 0);
        if (hit) {
            r.entries[r.count++] = entry;
            if (type == kWantedTypeA) r.has_16 = true;
            else r.has_26 = true;
            if (r.has_16 && r.has_26) break;
        }
    }
    return r;
}

inline void scan_type_bits(const PdxPtrArray& arr, bool& has_16, bool& has_26) noexcept {
    has_16 = false;
    has_26 = false;
    if (!arr.data || arr.size <= 0) return;
    for (std::int32_t i = 0; i < arr.size; ++i) {
        const unsigned char* const entry = arr.data[i];
        if (!entry) continue;
        const std::int32_t type = load_u<std::int32_t>(entry + kEntryTypeOff);
        if (type == kWantedTypeA) has_16 = true;
        else if (type == kWantedTypeB) has_26 = true;
    }
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow,
                                  unsigned long long fast_hits,
                                  unsigned long long fallbacks,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[navy_ai_prep_fast] enabled=%u shadow=%u fast_hits=%llu fallbacks=%llu "
        "shadow_checked=%llu shadow_mismatches=%llu\n",
        enabled, shadow, fast_hits, fallbacks, shadow_checked, shadow_mismatches);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable);
#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap);
#endif

} // namespace v3::navy_ai_prep_fast
