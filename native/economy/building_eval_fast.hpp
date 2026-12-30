#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include "market_delta_fast.hpp"

namespace v3::building_eval_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaBuildingEval = 0x1868f70u;
constexpr std::uintptr_t kRvaRefSelectSite = 0x1868fb7u;
constexpr std::uintptr_t kRvaRedundantIncSite = 0x1868ff9u;
constexpr std::uintptr_t kRvaEvalBodySite = 0x1869098u;
constexpr std::uintptr_t kRvaFinalDecSite = 0x1869239u;

constexpr std::uintptr_t kRvaGetBuilding = 0x0ddae80u;
constexpr std::uintptr_t kRvaMapLookup = 0x0850830u;
constexpr std::uintptr_t kRvaAccumTree = 0x185de20u;
constexpr std::uintptr_t kRvaGetKeyB = 0x185db20u;
constexpr std::uintptr_t kRvaDestroyModifier = 0x0798ad0u;
constexpr std::uintptr_t kRvaAdjustObjectPtr = 0x4417988u;

constexpr std::uintptr_t kRvaModifierAlloc = 0x5462450u;
constexpr std::uintptr_t kRvaGlobalKey16 = 0x545531cu;
constexpr std::uintptr_t kRvaEvalMult = 0x5c42c90u;

constexpr std::size_t kBuildingTypeNodeOff = 0x168u;
constexpr std::size_t kBuildingRefHolderOff = 0x260u;
constexpr std::size_t kHolderRefPtrOff = 0x50u;
constexpr std::size_t kStateRefPtrOff = 0x1928u;
constexpr std::size_t kRefCountOff = 0x08u;
constexpr std::size_t kRefMapOff = 0x10u;
constexpr std::size_t kNodeKey1c2Off = 0x1c2u;
constexpr std::size_t kNodeParent218Off = 0x218u;
constexpr std::int64_t kClampThreshold = 100000LL;
constexpr std::uint16_t kInvalidKey16 = 0xffffu;

// Verified 24-byte signatures for Victoria 3 1.15.3.
inline constexpr char kSigBuildingEval[] =
    "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec\x30\x49\x8b\xf8\x4c";
inline constexpr char kSigRefSelectSite[] =
    "\x48\x8b\x9d\x60\x02\x00\x00\x48\x8b\x5b\x50\x48\x85\xdb\x74\x04\xf0\xff\x43\x08\x41\xbf\x01\x00";
inline constexpr char kSigRedundantIncSite[] =
    "\x48\x89\x84\x24\x88\x00\x00\x00\x48\x85\xc0\x74\x04\xf0\xff\x40\x08\x41\xbe\xff\xff\xff\xff\x41";
inline constexpr char kSigEvalBodySite[] =
    "\x45\x0f\xb7\x85\xc2\x01\x00\x00\x41\xbf\xff\xff\x00\x00\x66\x45\x3b\xc7\x74\x1b\x48\x8b\x8c\x24";
inline constexpr char kSigFinalDecSite[] =
    "\xf0\x45\x0f\xc1\x70\x08\x41\x83\xfe\x01\x75\x2a\x33\xd2\x48\x8b\xcf\xe8\x81\xf8\xf2\xfe\x48\x8b";
inline constexpr char kSigGetBuilding[] =
    "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x30\x83\x3d\x37\xaa\x68\x04\x00\x48\x8b\xda\x48\x8b\xf9\x75";
inline constexpr char kSigMapLookup[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\x59\x08\x4c\x8b\xd1\x48\x63\x59\x14\x48\x8b\xfa";
inline constexpr char kSigAccumTree[] =
    "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x49\x8b\xf0\x48\xc7\x02\x00\x00\x00";
inline constexpr char kSigGetKeyB[] =
    "\x48\x83\xec\x28\x80\xb9\xf9\x02\x00\x00\x00\x74\x0c\x0f\xb7\x81\xc4\x01\x00\x00\x48\x83\xc4\x28";
inline constexpr char kSigDestroyModifier[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x83\xec\x20\x8b\xf2\x48\x8b";
inline constexpr char kSigAdjustObjectPtr[] =
    "\x48\x83\xec\x48\x4c\x8b\xc1\x48\x85\xc9\x75\x07\x33\xc0\x48\x83\xc4\x48\xc3\x48\x8b\x01\x48\x8b";

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline std::int64_t wrap_add(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
}

inline std::int64_t combine_eval_score(std::int64_t sum,
                                       std::int64_t base_sum,
                                       std::int64_t mult) noexcept {
    if (sum >= kClampThreshold) return kClampThreshold;
    return wrap_add(base_sum, market_delta_fast::fixed_mul_100k(sum, mult));
}

// Single-pair intrusive refcount guard (4 -> 2 atomics vs MSVC's double copy+release).
template <typename DestroyFn>
struct RefGuard {
    unsigned char* ref = nullptr;
    DestroyFn destroy;
    bool* released_out = nullptr;

    RefGuard(unsigned char* p, DestroyFn fn, bool* out_released = nullptr) noexcept
        : ref(p), destroy(fn), released_out(out_released) {
        if (ref != nullptr) {
            __atomic_fetch_add(reinterpret_cast<std::int32_t*>(ref + kRefCountOff),
                               1, __ATOMIC_RELAXED);
        }
    }

    ~RefGuard() noexcept {
        if (ref != nullptr) {
            const std::int32_t prev = __atomic_fetch_add(
                reinterpret_cast<std::int32_t*>(ref + kRefCountOff),
                -1, __ATOMIC_ACQ_REL);
            if (prev == 1) {
                if (released_out != nullptr) *released_out = true;
                destroy(ref);
            }
        }
    }

    RefGuard(const RefGuard&) = delete;
    RefGuard& operator=(const RefGuard&) = delete;
};

struct EvalCallbacks {
    std::uint16_t global_key16 = kInvalidKey16;
    std::int64_t mult = 0;
    unsigned char* (*get_building)(unsigned char* state, unsigned char* bt) = nullptr;
    bool (*is_building_valid)(unsigned char* building_plus_8) = nullptr;
    void (*lookup_map)(unsigned char* map_obj, std::int64_t* out, std::uint16_t key) = nullptr;
    bool (*node_has_parent)(unsigned char* node_218) = nullptr;
    std::int64_t (*accum_tree)(unsigned char* node_218, std::int64_t* out,
                               unsigned char** ref_slot) = nullptr;
    std::uint16_t (*get_key_b)(unsigned char* node) = nullptr;
    void (*destroy_ref)(unsigned char* ref) = nullptr;
};

// Exact replica of 0x1868f70 with a single intrusive refcount acquire/release pair (4 -> 2).
inline std::int64_t eval_1868f70_core(unsigned char* bt,
                                      unsigned char* state,
                                      const EvalCallbacks& cb,
                                      bool* out_null_ref = nullptr,
                                      bool* out_clamped = nullptr,
                                      bool* out_released = nullptr) noexcept {
    using market_delta_fast::load_pod;

    unsigned char* const building = cb.get_building(state, bt);
    unsigned char* const r13 = load_pod<unsigned char*>(bt + kBuildingTypeNodeOff);
    unsigned char* ref = nullptr;
    if (cb.is_building_valid(building + 8u)) {
        unsigned char* const holder = load_pod<unsigned char*>(building + kBuildingRefHolderOff);
        ref = load_pod<unsigned char*>(holder + kHolderRefPtrOff);
    } else {
        ref = load_pod<unsigned char*>(state + kStateRefPtrOff);
    }
    if (out_null_ref != nullptr && ref == nullptr) *out_null_ref = true;

    RefGuard<decltype(cb.destroy_ref)> guard(ref, cb.destroy_ref, out_released);

    std::int64_t sum = 0;
    const std::uint16_t key_1c2 = load_pod<std::uint16_t>(r13 + kNodeKey1c2Off);
    if (key_1c2 != kInvalidKey16) {
        std::int64_t tmp = 0;
        cb.lookup_map(guard.ref + kRefMapOff, &tmp, key_1c2);
        sum = tmp;
    }

    unsigned char* const node_218 = load_pod<unsigned char*>(r13 + kNodeParent218Off);
    if (cb.node_has_parent(node_218)) {
        std::int64_t tmp = 0;
        const std::int64_t tree_val = cb.accum_tree(node_218, &tmp, &guard.ref);
        sum = wrap_add(sum, tree_val);
    }

    if (sum >= kClampThreshold) {
        if (out_clamped != nullptr) *out_clamped = true;
        return kClampThreshold;
    }

    const std::uint16_t key_b = cb.get_key_b(r13);
    std::int64_t base_sum = 0;
    cb.lookup_map(guard.ref + kRefMapOff, &base_sum, cb.global_key16);
    if (key_b != kInvalidKey16) {
        std::int64_t extra = 0;
        cb.lookup_map(guard.ref + kRefMapOff, &extra, key_b);
        base_sum = wrap_add(base_sum, extra);
    }

    return wrap_add(base_sum, market_delta_fast::fixed_mul_100k(sum, cb.mult));
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow,
                                  unsigned long long calls,
                                  unsigned long long clamped,
                                  unsigned long long releases,
                                  unsigned long long null_refs,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[building_eval_fast] enabled=%u shadow=%u calls=%llu clamped=%llu releases=%llu "
        "null_refs=%llu shadow_checked=%llu shadow_mismatches=%llu\n",
        enabled, shadow, calls, clamped, releases, null_refs, shadow_checked, shadow_mismatches);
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

} // namespace v3::building_eval_fast
