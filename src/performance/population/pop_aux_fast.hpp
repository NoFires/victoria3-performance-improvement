#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::pop_aux_fast {

// Clean-room Victoria 3 1.15.3 RVAs (base 0x140000000).
// Both target hooks have 0 Release owners; gate on !wall_profile in Profile builds.
constexpr std::uintptr_t rva_dbd4b0 = 0x0dbd4b0;  // Weighted pop selection ([0xdbd4b0, 0xdbdb9e))
constexpr std::uintptr_t rva_e8e400 = 0x0e8e400;  // MergeSmallPops pick ([0xe8e400, 0xe8e7f9))

// Globals referenced by 0xdbd4b0.
constexpr std::uintptr_t rva_app_ptr = 0x5c70d70;
constexpr std::uintptr_t rva_pop_db = 0x5cacfa0;
constexpr std::uintptr_t rva_mp_flag = v3::mp_state::kRvaMpRole;

// Helpers invoked directly (never hooked by this module).
constexpr std::uintptr_t rva_e91370 = 0x0e91370;  // State pop-group buckets (pure/idempotent; calls.cpp may hook in Profile)
constexpr std::uintptr_t rva_dbcf90 = 0x0dbcf90;  // Weighted RNG draw (owns & frees weights_copy via alloc->vtbl[+0x10])
constexpr std::uintptr_t rva_ae84e0 = 0x0ae84e0;  // Filter scratch cleanup (always called before 0xdbd4b0 returns)
constexpr std::uintptr_t rva_e7a330 = 0x0e7a330;  // Pop size pair {workforce, dependents}
constexpr std::uintptr_t rva_989840 = 0x0989840;  // Culture lookup

// Anchors inside target functions (all text_cnt == 1 on 1.15.3).
constexpr std::uintptr_t rva_anchor_dbd5e0 = 0x0dbd5e0;
constexpr std::uintptr_t rva_anchor_dbd8f0 = 0x0dbd8f0;
constexpr std::uintptr_t rva_anchor_dbdaa1 = 0x0dbdaa1;
constexpr std::uintptr_t rva_anchor_e8e560 = 0x0e8e560;
constexpr std::uintptr_t rva_anchor_e8e68f = 0x0e8e68f;

// Call-site anchors for E8 rel32 verification.
constexpr std::uintptr_t rva_call_dbd5e6 = 0x0dbd5e6;
constexpr std::uintptr_t rva_call_dbd674 = 0x0dbd674;
constexpr std::uintptr_t rva_call_dbd733 = 0x0dbd733;
constexpr std::uintptr_t rva_call_dbdaae = 0x0dbdaae;
constexpr std::uintptr_t rva_call_dbdb14 = 0x0dbdb14;
constexpr std::uintptr_t rva_call_e8e56c = 0x0e8e56c;
constexpr std::uintptr_t rva_call_e8e697 = 0x0e8e697;
constexpr std::uintptr_t rva_call_e8e6d2 = 0x0e8e6d2;

// Exact 1.15.3 byte signatures (0xdbd4b0 requires 48 B: 32 B collides 5x).
inline constexpr unsigned char kSigDbd4b0[48] = {
    0x4c, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x55,
    0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xac, 0x24, 0x28,
    0xff, 0xff, 0xff, 0x48, 0x81, 0xec, 0xd8, 0x01, 0x00, 0x00, 0x49, 0x8b, 0xf0, 0x4c, 0x8b, 0xea,
};
inline constexpr unsigned char kSigE8e400[32] = {
    0x48, 0x89, 0x5c, 0x24, 0x20, 0x4c, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x55,
    0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0xb8, 0x60, 0x10, 0x00, 0x00, 0xe8,
};
inline constexpr unsigned char kSigDbcf90[32] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41,
    0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0x6c, 0x24, 0xb8, 0x48, 0x81, 0xec, 0x48,
};
inline constexpr unsigned char kSigAe84e0[24] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48,
    0x8d, 0x79, 0x48, 0x48, 0x8b, 0xd9, 0x48, 0x8b,
};
inline constexpr unsigned char kSigE7a330[24] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0x01, 0x48, 0x8b, 0xd9, 0xff, 0x50, 0x08, 0x84,
    0xc0, 0x75, 0x0d, 0x48, 0x8d, 0x05, 0xe6, 0x56,
};
inline constexpr unsigned char kSig989840[24] = {
    0x48, 0x83, 0xec, 0x58, 0x48, 0x8b, 0x05, 0x75, 0x27, 0x32, 0x05, 0x8b, 0x11, 0x48, 0x85, 0xc0,
    0x75, 0x67, 0x83, 0xfa, 0xff, 0x0f, 0x84, 0x8b,
};
inline constexpr unsigned char kSigE91370[32] = {
    0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0xc9, 0x8b, 0x42, 0x08, 0x8b, 0xd0, 0x81, 0xe2, 0xff, 0xff,
    0xff, 0x00, 0x3b, 0x91, 0xb4, 0x00, 0x00, 0x00, 0x73, 0x2f, 0x44, 0x8b, 0xc2, 0x48, 0x8b, 0x91,
};
inline constexpr unsigned char kSigAnchorDbd5e0[24] = {
    0x48, 0x8b, 0xd7, 0x49, 0x8b, 0xce, 0xe8, 0x85, 0x3d, 0x0d, 0x00, 0x48, 0x8b, 0x10, 0x48, 0x63,
    0x40, 0x0c, 0x48, 0x8d, 0x0c, 0x40, 0x48, 0x8d,
};
inline constexpr unsigned char kSigAnchorDbd8f0[24] = {
    0x48, 0x8b, 0x44, 0x24, 0x50, 0x49, 0x8b, 0x0c, 0x03, 0x44, 0x8b, 0x41, 0x08, 0x41, 0x81, 0xe0,
    0xff, 0xff, 0xff, 0x00, 0x4c, 0x3b, 0x47, 0x18,
};
inline constexpr unsigned char kSigAnchorDbdaa1[24] = {
    0x4c, 0x8d, 0x44, 0x24, 0x50, 0x48, 0x8d, 0x54, 0x24, 0x30, 0x49, 0x8b, 0xcd, 0xe8, 0xdd, 0xf4,
    0xff, 0xff, 0x4c, 0x8b, 0xe8, 0x48, 0x85, 0xc0,
};
inline constexpr unsigned char kSigAnchorE8e560[16] = {
    0x4c, 0x8b, 0xee, 0x48, 0x8b, 0x2e, 0x49, 0x8b, 0x3f, 0x48, 0x8b, 0xcd, 0xe8, 0xbf, 0xbd, 0xfe,
};
inline constexpr unsigned char kSigAnchorE8e68f[24] = {
    0x49, 0x8b, 0x0c, 0x24, 0x48, 0x83, 0xc1, 0x48, 0xe8, 0xa4, 0xb1, 0xaf, 0xff, 0x4c, 0x8b, 0x70,
    0x38, 0x49, 0x8b, 0xdf, 0x48, 0x63, 0xb4, 0x24,
};

constexpr std::int64_t kFixedScale = 100000;
constexpr std::uint64_t kFastMulBias = 0xb504f333ULL;
constexpr std::uint64_t kFastMulSpan = 0x16a09e666ULL;
constexpr std::int64_t kDiv100kMagic = 0x29f16b11c6d1e109LL;

template<typename T>
inline T load_u(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template<typename T>
inline void store_u(void* p, const T& v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

inline bool call_rel32_matches(const unsigned char* base, std::uintptr_t call_rva,
                               std::uintptr_t target_rva) noexcept {
    if (!base || base[call_rva] != 0xe8u) return false;
    std::int32_t rel = 0;
    std::memcpy(&rel, base + call_rva + 1, sizeof(rel));
    const std::uintptr_t dst = static_cast<std::uintptr_t>(
        static_cast<std::int64_t>(call_rva) + 5 + static_cast<std::int64_t>(rel));
    return dst == target_rva;
}

inline bool single_player(const unsigned char* role) noexcept {
    return __atomic_load_n(role, __ATOMIC_ACQUIRE) == 0u;
}

inline bool is_env_false(const char* val) noexcept {
    if (!val || !val[0]) return false;
    if (val[0] == '0' && val[1] == '\0') return true;
    auto lower = [](unsigned char c) noexcept -> unsigned char {
        return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
    };
    const auto eq_ci = [&](const char* lit) noexcept {
        for (std::size_t i = 0;; ++i) {
            if (lower(static_cast<unsigned char>(val[i])) != static_cast<unsigned char>(lit[i])) {
                return false;
            }
            if (lit[i] == '\0') return true;
        }
    };
    return eq_ci("off") || eq_ci("false") || eq_ci("no");
}

inline bool is_env_true(const char* val) noexcept {
    if (!val || !val[0]) return false;
    if (val[0] == '1' && val[1] == '\0') return true;
    auto lower = [](unsigned char c) noexcept -> unsigned char {
        return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
    };
    const auto eq_ci = [&](const char* lit) noexcept {
        for (std::size_t i = 0;; ++i) {
            if (lower(static_cast<unsigned char>(val[i])) != static_cast<unsigned char>(lit[i])) {
                return false;
            }
            if (lit[i] == '\0') return true;
        }
    };
    return eq_ci("on") || eq_ci("true") || eq_ci("yes");
}

// Engine CPdxArray<T> header layout (24 B).
struct PdxAllocatorVtbl {
    void* slot0;
    void* (__stdcall* alloc)(void* self, std::size_t bytes, std::size_t align);
    void (__stdcall* free_ptr)(void* self, void* ptr);
};

struct PdxAllocator {
    const PdxAllocatorVtbl* vtbl;
};

template<typename T>
struct PdxArray {
    T* data;
    std::int32_t capacity;
    std::int32_t count;
    const PdxAllocator* alloc;
};
static_assert(sizeof(PdxArray<void*>) == 24);
static_assert(sizeof(PdxArray<std::int64_t>) == 24);
static_assert(offsetof(PdxArray<std::int64_t>, data) == 0x00);
static_assert(offsetof(PdxArray<std::int64_t>, capacity) == 0x08);
static_assert(offsetof(PdxArray<std::int64_t>, count) == 0x0c);
static_assert(offsetof(PdxArray<std::int64_t>, alloc) == 0x10);

// Exact signed truncating division by 100000 matching imul 0x29f16b11c6d1e109 / sar 14.
inline std::int64_t trunc_div_100k(std::int64_t x) noexcept {
    const __int128 prod = static_cast<__int128>(x) * static_cast<__int128>(kDiv100kMagic);
    std::int64_t q = static_cast<std::int64_t>(prod >> 64) >> 14;
    q += static_cast<std::int64_t>(static_cast<std::uint64_t>(q) >> 63);
    return q;
}

// Bit-exact weight formula matching 0xdbd980..0xdbda33:
//   - fast/split multiply of (workforce * 100000) and mult, divided by 100000
//   - floor division by 100000 (if prod < 0 && prod % 100000 != 0 -> q -= 1)
//   - 32-bit sign extension (movsxd r9, edx)
//   - multiply back by 100000 (wrapping 64-bit)
inline std::int64_t compute_pop_weight(std::int64_t workforce, std::int64_t mult) noexcept {
    const std::uint64_t scaled_wf_u =
        static_cast<std::uint64_t>(workforce) * static_cast<std::uint64_t>(kFixedScale);
    const std::int64_t scaled_wf = static_cast<std::int64_t>(scaled_wf_u);
    std::int64_t prod = 0;
    if ((scaled_wf_u + kFastMulBias) <= kFastMulSpan &&
        (static_cast<std::uint64_t>(mult) + kFastMulBias) <= kFastMulSpan) {
        prod = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(workforce) * static_cast<std::uint64_t>(mult));
    } else {
        const std::int64_t hi_arg = (mult < scaled_wf) ? scaled_wf : mult;
        const std::int64_t lo_arg = (mult > scaled_wf) ? scaled_wf : mult;
        const std::int64_t q_hi = trunc_div_100k(hi_arg);
        const std::int64_t rem_hi = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(hi_arg) -
            static_cast<std::uint64_t>(q_hi) * static_cast<std::uint64_t>(kFixedScale));
        const std::int64_t rem_prod = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(rem_hi) * static_cast<std::uint64_t>(lo_arg));
        const std::int64_t lo_term = trunc_div_100k(rem_prod);
        const std::int64_t hi_term = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(lo_arg) * static_cast<std::uint64_t>(q_hi));
        prod = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(hi_term) + static_cast<std::uint64_t>(lo_term));
    }
    std::int64_t q = trunc_div_100k(prod);
    const std::int64_t recon = static_cast<std::int64_t>(
        static_cast<std::uint64_t>(q) * static_cast<std::uint64_t>(kFixedScale));
    if (prod != recon) {
        q -= static_cast<std::int64_t>(static_cast<std::uint64_t>(prod) >> 63);
    }
    const std::int64_t truncated32 = static_cast<std::int64_t>(static_cast<std::int32_t>(q));
    return static_cast<std::int64_t>(
        static_cast<std::uint64_t>(truncated32) * static_cast<std::uint64_t>(kFixedScale));
}

struct PopSortEntry {
    unsigned char* pop;
    std::int64_t total;
};

// Stable DESCENDING sort by total (largest pop first, ties keep original order).
// Matches 0xe8e560..0xe8e61f (n <= 32) and 0xebcdb0/0xebcc70 (n > 32).
inline void stable_sort_desc(PopSortEntry* items, std::size_t count,
                             PopSortEntry* scratch) noexcept {
    if (!items || count <= 1) return;
    if (count <= 32 || !scratch) {
        for (std::size_t i = 1; i < count; ++i) {
            const PopSortEntry key = items[i];
            std::size_t j = i;
            while (j > 0 && items[j - 1].total < key.total) {
                items[j] = items[j - 1];
                --j;
            }
            items[j] = key;
        }
        return;
    }
    // Iterative bottom-up stable merge sort (zero recursion, zero heap).
    PopSortEntry* src = items;
    PopSortEntry* dst = scratch;
    for (std::size_t width = 1; width < count; width *= 2) {
        for (std::size_t left = 0; left < count; left += 2 * width) {
            const std::size_t mid = (left + width < count) ? (left + width) : count;
            const std::size_t right = (left + 2 * width < count) ? (left + 2 * width) : count;
            std::size_t i = left;
            std::size_t j = mid;
            std::size_t k = left;
            while (i < mid && j < right) {
                // >= keeps left element first on ties (stable descending).
                if (src[i].total >= src[j].total) {
                    dst[k++] = src[i++];
                } else {
                    dst[k++] = src[j++];
                }
            }
            while (i < mid) dst[k++] = src[i++];
            while (j < right) dst[k++] = src[j++];
        }
        PopSortEntry* tmp = src;
        src = dst;
        dst = tmp;
    }
    if (src != items) {
        std::memcpy(items, src, count * sizeof(PopSortEntry));
    }
}

// Lightweight first-8-bytes guard catching late third-party hooks on bypassed/called helpers.
// Excludes 0xe91370 because profiling/calls.cpp hooks it in Profile builds.
struct PrologueGuard {
    static constexpr std::size_t kMaxSlots = 8;
    std::uintptr_t addrs[kMaxSlots]{};
    std::uint64_t expected[kMaxSlots]{};
    std::size_t count = 0;

    void reset() noexcept {
        count = 0;
    }

    bool record(const unsigned char* base, std::uintptr_t rva) noexcept {
        if (!base || count >= kMaxSlots) return false;
        std::uint64_t q = 0;
        std::memcpy(&q, base + rva, sizeof(q));
        addrs[count] = reinterpret_cast<std::uintptr_t>(base + rva);
        expected[count] = q;
        ++count;
        return true;
    }

    bool intact() const noexcept {
        for (std::size_t i = 0; i < count; ++i) {
            std::uint64_t cur = 0;
            std::memcpy(&cur, reinterpret_cast<const void*>(addrs[i]), sizeof(cur));
            if (cur != expected[i]) return false;
        }
        return true;
    }
};

// Installs 0xdbd4b0 and 0xe8e400 hooks when enabled && allow_wall_hooks.
// Fail-closed: always returns true on disable, wall_profile avoidance, sig mismatch, or hook failure.
bool prepare(unsigned char* base, bool enable, bool allow_wall_hooks = true);

// Non-blocking atomic diagnostic summary (trailing '\n'; returns 0 and buf[0]='\0' on truncation).
std::size_t format_summary(char* buf, std::size_t cap) noexcept;

}  // namespace v3::pop_aux_fast
