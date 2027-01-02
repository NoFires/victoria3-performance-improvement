#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::post_cmd_refresh_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000), verified directly on disk.
constexpr std::uintptr_t kRvaPostCmdRefresh = 0x1464db0u;
constexpr std::uintptr_t kRvaGdpWrapper = 0x0de04c0u;
constexpr std::uintptr_t kRvaGdpItem = 0x0dd8c50u;
constexpr std::uintptr_t kRvaBudgetDispatch = 0x0e11860u;
constexpr std::uintptr_t kRvaBudgetCallSite = 0x0de0609u;
constexpr std::uintptr_t kRvaBudgetRet = 0x0de0616u;
constexpr std::uintptr_t kRvaGovStanceDispatch = 0x099cfc0u;
constexpr std::uintptr_t kRvaGovStanceCallSite = 0x146545fu;
constexpr std::uintptr_t kRvaGovStanceRet = 0x146546du;
constexpr std::uintptr_t kRvaGovStanceItem = 0x0933780u;
constexpr std::uintptr_t kRvaResolveCountry = 0x0735ba0u;
constexpr std::uintptr_t kRvaSub94dc80A = 0x0b1a5f0u;
constexpr std::uintptr_t kRvaSub94dc80ACall = 0x094de6cu;
constexpr std::uintptr_t kRvaSub94dc80ARet = 0x094de79u;
constexpr std::uintptr_t kRvaSub94dc80B = 0x09a5150u;
constexpr std::uintptr_t kRvaSub94dc80BCall = 0x094e091u;
constexpr std::uintptr_t kRvaSub94dc80BRet = 0x094e09eu;
constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;

// Verified struct offsets.
constexpr std::size_t kCtxStatesOff = 0x78u;
constexpr std::size_t kGovPayloadArrayOff = 0x40u;

constexpr std::size_t kStateGdpIdx0Off = 0xca8u;
constexpr std::size_t kStateGdpPrev0Off = 0xcacu;
constexpr std::size_t kStateGdpIdx1Off = 0xcb0u;
constexpr std::size_t kStateGdpPrev1Off = 0xcb4u;
constexpr std::size_t kStateGdpIdx2Off = 0xcb8u;
constexpr std::size_t kStateGdpPrev2Off = 0xcbcu;
constexpr std::size_t kStateVerPtrOff = 0x1de8u;
constexpr std::size_t kStateVerCountOff = 0x1df4u;

constexpr std::size_t kGovObjCountryIdOff = 0x18u;
constexpr std::size_t kGovObjIdxOff = 0x4d0u;
constexpr std::size_t kGovObjPrevOff = 0x4d4u;
constexpr std::size_t kCountryVerPtrOff = 0x750u;
constexpr std::size_t kCountryVerCountOff = 0x75cu;

constexpr int kDefaultInlineMax = 8;
constexpr int kSubInlineMax = 4;
constexpr std::size_t kNumSegs = 28u;

// Verified 28 `call 0x147be00` return RVAs inside 0x1464db0 (sorted ascending).
inline constexpr std::uintptr_t kSegRetRvas[kNumSegs] = {
    0x1464e98u, 0x1464f30u, 0x1464f48u, 0x1464f62u,
    0x1464f7au, 0x1464f86u, 0x146508bu, 0x14650a5u,
    0x14650b6u, 0x14650ceu, 0x14650e8u, 0x1465102u,
    0x146510eu, 0x1465118u, 0x1465132u, 0x1465289u,
    0x14652cdu, 0x14653aau, 0x14653c2u, 0x14654b1u,
    0x14654c2u, 0x14654e6u, 0x1465568u, 0x1465580u,
    0x1465669u, 0x1465681u, 0x1465699u, 0x14656dcu,
};

struct ParallelParams {
    void* sched;           // +0x00
    std::int32_t kind;     // +0x08
    std::int32_t begin;    // +0x0c
    std::int32_t end;      // +0x10
    std::int32_t max_jobs; // +0x14
    std::int32_t grain;    // +0x18
    std::int32_t mode;     // +0x1c
};
static_assert(sizeof(ParallelParams) == 0x20);

template <typename T>
struct ArrayView {
    T* const* data;
    std::int32_t capacity;
    std::int32_t count;
};
static_assert(sizeof(ArrayView<unsigned char>) == 16);

template <typename T>
inline T load_u(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline int find_seg_index(std::uintptr_t ret_rva) noexcept {
    std::size_t lo = 0u;
    std::size_t hi = kNumSegs;
    while (lo < hi) {
        const std::size_t mid = lo + ((hi - lo) >> 1u);
        if (kSegRetRvas[mid] == ret_rva) return static_cast<int>(mid);
        if (kSegRetRvas[mid] < ret_rva) lo = mid + 1u;
        else hi = mid;
    }
    return -1;
}

// Matches 0xdd8c69..0xdd8c83 / 0x9337ba..0x9337d3: cur_idx >= count defaults to 1.
inline bool read_ver_value(const unsigned char* ver_owner,
                           std::size_t ptr_off,
                           std::size_t count_off,
                           std::uint32_t idx,
                           std::uint32_t& out_val) noexcept {
    if (!ver_owner) return false;
    const std::uint32_t count = load_u<std::uint32_t>(ver_owner + count_off);
    if (idx >= count) {
        out_val = 1u;
        return true;
    }
    const auto* const arr = load_u<const std::uint32_t*>(ver_owner + ptr_off);
    if (!arr) return false;
    out_val = arr[idx];
    return true;
}

// Strictly read-only 3-slot GDP dirty check (never mutates prev fields!).
inline bool is_gdp_state_dirty(const unsigned char* state, bool& out_dirty) noexcept {
    out_dirty = false;
    if (!state) return false;
    const std::size_t idxs[3] = {kStateGdpIdx0Off, kStateGdpIdx1Off, kStateGdpIdx2Off};
    const std::size_t prevs[3] = {kStateGdpPrev0Off, kStateGdpPrev1Off, kStateGdpPrev2Off};
    for (int k = 0; k < 3; ++k) {
        const std::uint32_t idx = load_u<std::uint32_t>(state + idxs[k]);
        std::uint32_t cur = 0u;
        if (!read_ver_value(state, kStateVerPtrOff, kStateVerCountOff, idx, cur)) {
            return false;
        }
        if (cur != load_u<std::uint32_t>(state + prevs[k])) {
            out_dirty = true;
        }
    }
    return true;
}

enum class PrescanPlan : std::uint8_t {
    fallback = 0,
    skip = 1,
    inline_run = 2,
};

struct DirtyList {
    int indices[kDefaultInlineMax];
    int count = 0;
};

// Strictly read-only GDP prescan; caller guarantees force_recalc == 0.
inline PrescanPlan prescan_gdp_states(const ArrayView<unsigned char>& states,
                                      int inline_max,
                                      DirtyList& out_list) noexcept {
    out_list.count = 0;
    if (inline_max < 0 || inline_max > kDefaultInlineMax) return PrescanPlan::fallback;
    if (states.count < 0 || states.count > states.capacity) return PrescanPlan::fallback;
    if (states.count == 0) return PrescanPlan::skip;
    if (!states.data) return PrescanPlan::fallback;

    for (int i = 0; i < states.count; ++i) {
        bool dirty = false;
        if (!is_gdp_state_dirty(states.data[i], dirty)) return PrescanPlan::fallback;
        if (dirty) {
            if (out_list.count >= inline_max) return PrescanPlan::fallback;
            out_list.indices[out_list.count++] = i;
        }
    }
    return (out_list.count == 0) ? PrescanPlan::skip : PrescanPlan::inline_run;
}

// Strictly read-only GovStance prescan (NOT noexcept: resolve_country calls 0x735ba0).
// Per 0x9337a4..0x9337b3, resolves country via &obj->[0x18] before checking [country+0x750/0x75c].
template <typename ResolveFn>
inline PrescanPlan prescan_gov_objs(const ArrayView<unsigned char>& objs,
                                    int inline_max,
                                    DirtyList& out_list,
                                    ResolveFn&& resolve_country) {
    out_list.count = 0;
    if (inline_max < 0 || inline_max > kDefaultInlineMax) return PrescanPlan::fallback;
    if (objs.count < 0 || objs.count > objs.capacity) return PrescanPlan::fallback;
    if (objs.count == 0) return PrescanPlan::skip;
    if (!objs.data) return PrescanPlan::fallback;

    for (int i = 0; i < objs.count; ++i) {
        const unsigned char* obj = objs.data[i];
        if (!obj) return PrescanPlan::fallback;
        const std::uint32_t cid = load_u<std::uint32_t>(obj + kGovObjCountryIdOff);
        const unsigned char* country = resolve_country(&cid);
        if (!country) return PrescanPlan::fallback;
        const std::uint32_t idx = load_u<std::uint32_t>(obj + kGovObjIdxOff);
        std::uint32_t cur = 0u;
        if (!read_ver_value(country, kCountryVerPtrOff, kCountryVerCountOff, idx, cur)) {
            return PrescanPlan::fallback;
        }
        if (cur != load_u<std::uint32_t>(obj + kGovObjPrevOff)) {
            if (out_list.count >= inline_max) return PrescanPlan::fallback;
            out_list.indices[out_list.count++] = i;
        }
    }
    return (out_list.count == 0) ? PrescanPlan::skip : PrescanPlan::inline_run;
}

inline bool refresh_allowed(const unsigned char* role_flag, bool tripped) noexcept {
    return !tripped && __atomic_load_n(role_flag, __ATOMIC_ACQUIRE) == 0u;
}

// Budget 0xe11860: converts mode=2 grain=1 to mode=1 coarse chunking (keeps 0xdd9fc0 intact).
inline bool plan_budget_params(ParallelParams& p) noexcept {
    if (p.mode != 2 || p.grain != 1 || p.max_jobs <= 0 || p.begin < 0 || p.end <= p.begin) return false;
    const int count = p.end - p.begin;
    const int per_worker = count / p.max_jobs;
    const int coarse = (per_worker / 3 > 1) ? (per_worker / 3) : 1;
    p.grain = coarse;
    p.mode = 1;
    return true;
}

// Sub-parallel dispatchers inside 0x94dc80: inline natively via mode=3 for tiny counts.
inline bool plan_sub_parallel_params(ParallelParams& p, int max_inline = kSubInlineMax) noexcept {
    if (p.mode < 0 || p.mode >= 3 || p.begin < 0 || p.end <= p.begin) return false;
    if ((p.end - p.begin) <= max_inline) {
        p.mode = 3;
        return true;
    }
    return false;
}

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow, unsigned tripped,
                                  unsigned long long gdp_skip, unsigned long long gdp_inline,
                                  unsigned long long gov_skip, unsigned long long gov_inline,
                                  unsigned long long budget_coarse, unsigned long long sub_inline,
                                  unsigned long long fallbacks,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[post_cmd_refresh_fast] enabled=%u shadow=%u tripped=%u "
        "gdp_skip=%llu gdp_inline=%llu gov_skip=%llu gov_inline=%llu "
        "budget_coarse=%llu sub_inline=%llu fallbacks=%llu "
        "shadow_checked=%llu shadow_mismatches=%llu\n",
        enabled, shadow, tripped, gdp_skip, gdp_inline, gov_skip, gov_inline,
        budget_coarse, sub_inline, fallbacks, shadow_checked, shadow_mismatches);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

// Note: 0x147be00 is owned by pace.cpp (yield_fast_skip); this module NEVER hooks 0x147be00.
// Pass allow_1464db0_hook = !(mode & (timing | wall_profile)), allow_94dc80_hook = !(mode & wall_profile).
bool prepare(unsigned char* base, bool enable,
             bool allow_1464db0_hook = true,
             bool allow_94dc80_hook = true) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::post_cmd_refresh_fast
