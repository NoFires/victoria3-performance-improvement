#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::invest_stage2_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaStage2 = 0x167fca0u;
constexpr std::uintptr_t kRvaStage2Body = 0x167fd20u;
constexpr std::uintptr_t kRvaStage2Par = 0x16bc650u;
constexpr std::uintptr_t kRvaStage2Item = 0x167f6b0u;
constexpr std::uintptr_t kRvaStage2Finish = 0x1681e50u;
constexpr std::uintptr_t kRvaHashLookup = 0x0994a10u;

constexpr std::uintptr_t kSiteCallHashLookup = 0x167fe0bu;
constexpr std::uintptr_t kSiteCallStage2Par = 0x167ff47u;
constexpr std::uintptr_t kSiteCallStage2Item = 0x16bc7c8u;
constexpr std::uintptr_t kSiteCallStage2Finish = 0x1680000u;

constexpr std::uintptr_t kRvaAppPtr = 0x5c70d70u;
constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;
constexpr std::uintptr_t kRvaTaskMgrPtr = 0x5ca4530u;
constexpr std::uintptr_t kRvaAssertReadyFlag = 0x54658c8u;
constexpr std::uintptr_t kRvaMetaFile = 0x4799e00u;
constexpr std::uintptr_t kRvaMetaFunc = 0x4799d98u;

// Verified signatures on Steam Victoria 3 1.15.3.
inline constexpr char kSigStage2[] =
    "\x48\x8b\xc4\x48\x89\x58\x20\x89\x50\x10\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41"
    "\x57\x48\x8d\x68\xa1\x48\x81\xec\xc0\x00\x00\x00\xc5\xf8\x29\x70";
inline constexpr char kSigStage2Body[] =
    "\x45\x33\xf6\x4c\x89\x75\x97\x41\x8b\xf6\x44\x89\x75\x9f\x41\x8b\xde\x89\x5d\xa3\xb9\x40\x00\x00"
    "\x00\x65\x48\x8b\x04\x25\x58\x00";
inline constexpr char kSigStage2Item[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x56\x57\x41\x56\x48\x83\xec\x30\x49\x8b\xf8\x4c\x8b\xf2";
inline constexpr char kSigStage2Finish[] =
    "\x40\x56\x48\x83\xec\x30\x8b\x41\x50\x48\x8b\xf1\xc7\x81\x50\x02\x00\x00\xff\xff\xff\xff\x48\x8d";
inline constexpr char kSigHashLookup[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x41\x0f\xb6\x00\x48\x8b\xf9\x45\x0f\xb6\x50\x02\x35\xc5"
    "\x9d\x1c\x81\x44\x69\xc8\x93\x01\x00\x01\x48\x8b\xda\x41\x0f\xb6\x40\x01\x44\x33\xc8\x41\x69\xc1";

// Struct offsets verified against 0x167fca0 / 0x16bc650 / 0x167f6b0 / 0x994a10.
constexpr std::size_t kDirtySetOff = 0x1b0u;
constexpr std::size_t kDirtySetBucketsOff = 0x08u;
constexpr std::size_t kDirtySetCountOff = 0x10u; // pool_mgr + 0x1c0
constexpr std::size_t kDirtySetMaskOff = 0x14u;
constexpr std::size_t kDirtySetMaxPslOff = 0x18u;

constexpr std::size_t kCandVecDataOff = 0x238u;
constexpr std::size_t kCandVecCountOff = 0x244u;
constexpr std::size_t kCandStride = 0x90u;
constexpr std::size_t kCandBuildingTypeOff = 0x10u;

constexpr std::size_t kAppLogicOff = 0x608u;
constexpr std::size_t kLogicTickOff = 0x08u;
constexpr std::size_t kTaskMgrWorkersOff = 0x648u;

constexpr std::int32_t kDefaultInlineMax = 4;
constexpr std::int32_t kMaxInlineMax = 64;
constexpr std::size_t kInlineScratchCap = 64u;
constexpr std::int32_t kMaxScratchCap = (1 << 20);
constexpr std::int32_t kMaxScanCands = (1 << 20);

template <typename T>
inline T load_pod(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline bool call_rel32_matches(const unsigned char* base,
                               std::uintptr_t site_rva,
                               std::uintptr_t target_rva) noexcept {
    if (!base || base[site_rva] != 0xe8u) return false;
    const std::int32_t rel = load_pod<std::int32_t>(base + site_rva + 1u);
    const std::intptr_t computed =
        static_cast<std::intptr_t>(site_rva + 5u) + static_cast<std::intptr_t>(rel);
    return computed == static_cast<std::intptr_t>(target_rva);
}

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline std::int32_t parse_inline_max_env(const char* value) noexcept {
    if (!value || value[0] == '\0') return kDefaultInlineMax;
    std::int32_t acc = 0;
    for (const char* p = value; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return kDefaultInlineMax;
        acc = acc * 10 + (*p - '0');
        if (acc > kMaxInlineMax) return kMaxInlineMax;
    }
    return acc;
}

// Exact 32-bit FNV-1a over 8 little-endian bytes, matching 0x0994a10.
inline std::uint32_t fnv1a32_u64(std::uint64_t key) noexcept {
    std::uint32_t h = 0x811c9dc5u;
    for (int i = 0; i < 8; ++i) {
        h ^= static_cast<std::uint32_t>((key >> (i * 8)) & 0xffu);
        h *= 0x01000193u;
    }
    return h;
}

struct DirtySlot {
    std::uint32_t meta = 0;
    std::uint8_t psl = 0; // 0 = empty, 1..max_psl = occupied, 0xff = sentinel
    std::uint8_t pad[3]{};
    std::uint64_t key = 0;
};
static_assert(sizeof(DirtySlot) == 16u);

struct DirtySetView {
    const DirtySlot* buckets = nullptr;
    std::int32_t count = 0;
    std::int32_t mask = 0;
    std::uint8_t max_psl = 0;
};

inline DirtySetView read_dirty_set(const unsigned char* pool_mgr) noexcept {
    const unsigned char* const set_ptr = pool_mgr + kDirtySetOff;
    DirtySetView v{};
    v.buckets = load_pod<const DirtySlot*>(set_ptr + kDirtySetBucketsOff);
    v.count = load_pod<std::int32_t>(set_ptr + kDirtySetCountOff);
    v.mask = load_pod<std::int32_t>(set_ptr + kDirtySetMaskOff);
    v.max_psl = load_pod<std::uint8_t>(set_ptr + kDirtySetMaxPslOff);
    return v;
}

inline bool dirty_set_valid(const DirtySetView& v) noexcept {
    if (v.count < 0) return false;
    if (v.count == 0) return true;
    if (!v.buckets || v.mask < 0) return false;
    const std::uint32_t umask = static_cast<std::uint32_t>(v.mask);
    if ((umask & (umask + 1u)) != 0u) return false;
    return v.max_psl < 0xfeu;
}

// Read-only exact replica of 0x0994a10 lookup against pool_mgr+0x1b0.
// Never mutates or clears pool_mgr+0x1b0.
inline bool dirty_set_contains(const DirtySetView& v, std::uint64_t key) noexcept {
    if (v.count == 0) return false;
    const std::uint32_t umask = static_cast<std::uint32_t>(v.mask);
    std::size_t idx = static_cast<std::size_t>(fnv1a32_u64(key) & umask);
    const std::size_t sentinel_idx =
        static_cast<std::size_t>(v.mask) + 1u + static_cast<std::size_t>(v.max_psl);
    std::uint8_t cl = 1u;
    while (idx <= sentinel_idx && v.buckets[idx].psl >= cl) {
        if (v.buckets[idx].key == key) {
            return v.buckets[idx].psl != 0xffu;
        }
        ++idx;
        ++cl;
        if (cl == 0u) return false;
    }
    return false;
}

// Native-compatible vector header consumed by 0x16bc650 (reads only +0x00 data ptr).
struct NativePtrVec {
    void** data = nullptr;
    std::int32_t cap = 0;
    std::int32_t count = 0;
};

struct Stage2Ctx {
    void* task_mgr = nullptr;
    std::int32_t one = 1;
    std::int32_t begin = 0;
    std::int32_t end = 0;
    std::int32_t max_chunks = 1;
    std::int32_t grain = 1;
    std::int32_t mode = 2;
};
static_assert(sizeof(Stage2Ctx) == 0x20u);

struct Stage2State {
    void* pool_mgr = nullptr;
    const void* tick_ptr = nullptr;
    const std::int32_t* mode_ptr = nullptr;
};

struct Stage2Payload {
    NativePtrVec* vec = nullptr;
    Stage2State* state = nullptr;
};
static_assert(sizeof(Stage2Payload) == 0x10u);

struct Stage2Meta {
    std::int32_t line = 0x6d8;
    std::int32_t level = 3;
    const char* file = nullptr;
    const char* func = nullptr;
};
static_assert(sizeof(Stage2Meta) == 0x18u);

struct ScratchState {
    NativePtrVec vec{};
    void* inline_slots[kInlineScratchCap]{};
    bool heap_owned = false;
    bool in_use = false;
};

inline void init_scratch(ScratchState& s) noexcept {
    s.vec.data = s.inline_slots;
    s.vec.cap = static_cast<std::int32_t>(kInlineScratchCap);
    s.vec.count = 0;
    s.heap_owned = false;
    s.in_use = false;
}

inline bool stage2_allowed(const unsigned char* role_flag) noexcept {
    return __atomic_load_n(role_flag, __ATOMIC_ACQUIRE) == 0u;
}

inline std::int32_t stage2_chunks(std::int32_t workers) noexcept {
    return workers >= 0 && workers < INT32_MAX ? workers + 1 : 0;
}

inline std::size_t bucket_index(std::int32_t n) noexcept {
    if (n <= 0) return 0u;
    if (n == 1) return 1u;
    if (n == 2) return 2u;
    if (n <= 4) return 3u;
    return 4u;
}

// Scans pool_mgr+0x238 in strict ascending index order into reusable scratch storage.
// Returns false if any structural invariant fails or grow_fn fails (caller falls back to native).
template <typename GrowFn>
inline bool collect_dirty_candidates(const unsigned char* pool_mgr,
                                     const DirtySetView& dirty,
                                     ScratchState& s,
                                     std::int32_t& out_count,
                                     GrowFn&& grow_fn,
                                     bool& did_grow) noexcept {
    out_count = 0;
    did_grow = false;
    if (!pool_mgr || !dirty_set_valid(dirty)) return false;

    const auto* const cands = load_pod<const unsigned char*>(pool_mgr + kCandVecDataOff);
    const std::int32_t cand_count = load_pod<std::int32_t>(pool_mgr + kCandVecCountOff);
    if (cand_count < 0 || cand_count > kMaxScanCands) return false;
    if (cand_count == 0 || dirty.count == 0) {
        s.vec.count = 0;
        return true;
    }
    if (!cands) return false;

    std::int32_t n = 0;
    for (std::int32_t i = 0; i < cand_count; ++i) {
        const unsigned char* const cand = cands + static_cast<std::size_t>(i) * kCandStride;
        const std::uint64_t key = load_pod<std::uint64_t>(cand + kCandBuildingTypeOff);
        if (!dirty_set_contains(dirty, key)) continue;

        if (n >= s.vec.cap) {
            if (s.vec.cap >= kMaxScratchCap) return false;
            std::int32_t new_cap = (s.vec.cap <= (kMaxScratchCap / 2))
                ? (s.vec.cap * 2)
                : kMaxScratchCap;
            if (new_cap <= n) new_cap = n + 1;
            if (new_cap > kMaxScratchCap) return false;
            if (!grow_fn(s, new_cap)) return false;
            did_grow = true;
        }
        s.vec.data[n++] = const_cast<unsigned char*>(cand);
    }
    s.vec.count = n;
    out_count = n;
    return true;
}

inline std::size_t format_summary_compact(char* buf, std::size_t cap,
                                          unsigned enabled,
                                          std::int32_t inline_max,
                                          unsigned hooked) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[diag_invest_stage2] enabled=%u hooked=%u inline_max=%d\n",
        enabled, hooked, inline_max);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

#ifdef V3_PROFILE
inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled,
                                  std::int32_t inline_max,
                                  const unsigned long long buckets[5],
                                  unsigned long long inline_calls,
                                  unsigned long long par_calls,
                                  unsigned long long fallbacks,
                                  unsigned long long non_mode2,
                                  unsigned long long scratch_grows,
                                  unsigned long long matched_total,
                                  unsigned long long scanned_total) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[diag_invest_stage2] enabled=%u inline_max=%d b0=%llu b1=%llu b2=%llu b3_4=%llu b5p=%llu "
        "inline=%llu par=%llu fallback=%llu other_mode=%llu grows=%llu matched=%llu scanned=%llu\n",
        enabled, inline_max,
        buckets[0], buckets[1], buckets[2], buckets[3], buckets[4],
        inline_calls, par_calls, fallbacks, non_mode2, scratch_grows, matched_total, scanned_total);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}
#endif

using Stage2OrigFn = std::uintptr_t (*)(void*, std::int32_t);

// allow_167fca0_hook=true installs a direct MinHook on 0x167fca0.
// When mp_gui_diag already owns 0x167fca0, pass allow_167fca0_hook=false,
// use_external_delegate=true and register &dispatch via mp_gui_diag::set_inv_score_167_delegate.
bool prepare(unsigned char* base, bool enable,
             bool allow_167fca0_hook = true,
             bool use_external_delegate = false);
std::uintptr_t dispatch(void* pool_mgr_v, std::int32_t mode, Stage2OrigFn orig_fn);
bool is_hooked() noexcept;
std::size_t summary_compact(char* buf, std::size_t cap);
#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap);
#endif

} // namespace v3::invest_stage2_fast
