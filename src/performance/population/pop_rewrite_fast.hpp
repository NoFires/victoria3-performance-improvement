#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::pop_rewrite_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaPopRewrite = 0x0e869c0u;
constexpr std::uintptr_t kRvaPopRewriteBody = 0x0e86c58u;
constexpr std::uintptr_t kRvaEa1d20 = 0x0ea1d20u;
constexpr std::uintptr_t kRvaE78e00 = 0x0e78e00u;
constexpr std::uintptr_t kRvaE78e60 = 0x0e78e60u;
constexpr std::uintptr_t kRvaE78f90 = 0x0e78f90u;
constexpr std::uintptr_t kRvaE7a330 = 0x0e7a330u;
constexpr std::uintptr_t kRvaE79a60 = 0x0e79a60u;
constexpr std::uintptr_t kRvaE79b80 = 0x0e79b80u;
constexpr std::uintptr_t kRvaMapErase = 0x067fb80u;
constexpr std::uintptr_t kRvaMapUpsert = 0x0ec4820u; // colliding prologue: anchor via rel32
constexpr std::uintptr_t kRvaResolveDef = 0x0aaf410u;
constexpr std::uintptr_t kRvaResolveState = 0x0735760u;
constexpr std::uintptr_t kRvaResolveCountry = 0x0735ba0u;
constexpr std::uintptr_t kRvaResolveIgHandle = 0x0fc6760u;
constexpr std::uintptr_t kRvaResolveIg = 0x098aee0u;
constexpr std::uintptr_t kRvaIgRemove = 0x0fb4e10u;
constexpr std::uintptr_t kRvaIgAdd = 0x0fb4c60u;
constexpr std::uintptr_t kRvaRatioDiv = 0x06946a0u;
constexpr std::uintptr_t kRvaGetIgDb = 0x07d3700u; // colliding prologue: anchor via rel32
constexpr std::uintptr_t kRvaPop0e0Read = 0x0ea1120u;
constexpr std::uintptr_t kRvaPop0e0Write = 0x0ea0a50u;
constexpr std::uintptr_t kRvaPop0c8Read = 0x0ea11a0u;
constexpr std::uintptr_t kRvaPop0c8Write = 0x0ea0ad0u;
// Note: 0xe65b10 and 0xe65cd0 are hooked by pop_set_fast (and 0xe79b80/0xe83730 excluded
// per Gate-1 #934). Always call through base + RVA and NEVER place them in PrologueGuard.
constexpr std::uintptr_t kRvaMovAdd = 0x0e65b10u;
constexpr std::uintptr_t kRvaMovRemove = 0x0e65cd0u;
constexpr std::uintptr_t kRvaVecPushU32 = 0x0736270u; // colliding prologue: anchor via rel32
constexpr std::uintptr_t kRvaSetInsertU32 = 0x0ec8e40u; // colliding prologue: anchor via rel32

constexpr std::uintptr_t kRvaAssertReadyFlag = 0x54658c8u;
constexpr std::uintptr_t kRvaAppPtr = 0x5c70d70u;
constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;

// Verified E8 rel32 call sites on Steam Victoria 3 1.15.3.
constexpr std::uintptr_t kSiteCallState0 = 0x0e86a42u;
constexpr std::uintptr_t kSiteCallTotal0 = 0x0e86b0fu;
constexpr std::uintptr_t kSiteCallWd = 0x0e86b26u;
constexpr std::uintptr_t kSiteCallRatio = 0x0e86b40u;
constexpr std::uintptr_t kSiteCallTotal1 = 0x0e86c03u;
constexpr std::uintptr_t kSiteCallEa1d20 = 0x0e86c3du;
constexpr std::uintptr_t kSiteCallStateSrc = 0x0e86f74u;
constexpr std::uintptr_t kSiteCallStateDst = 0x0e86f8du;
constexpr std::uintptr_t kSiteCallE79b80Dst = 0x0e870a5u;
constexpr std::uintptr_t kSiteCallE79a60Dst = 0x0e870b7u;
constexpr std::uintptr_t kSiteCallE79b80Src = 0x0e870d1u;
constexpr std::uintptr_t kSiteCallE79a60Src = 0x0e870e5u;
constexpr std::uintptr_t kSiteCallGetIgDb = 0x0ea1d35u;
constexpr std::uintptr_t kSiteCallMapUpsert = 0x0e79b37u;
constexpr std::uintptr_t kSiteCallMapErase0 = 0x0e79aa9u;
constexpr std::uintptr_t kSiteCallMapErase1 = 0x0e79b51u;
constexpr std::uintptr_t kSiteCallMovAdd = 0x0e79b42u;
constexpr std::uintptr_t kSiteCallMovRemove = 0x0e79b5cu;
constexpr std::uintptr_t kSiteCallPop0c8Read = 0x0e79b8bu;
constexpr std::uintptr_t kSiteCallPop0c8Write = 0x0e79a7fu;
constexpr std::uintptr_t kSiteCallResolveDef = 0x0e79a8cu;
constexpr std::uintptr_t kSiteCallPop0e0Write = 0x0e78f0fu;
constexpr std::uintptr_t kSiteCallPop0e0Read = 0x0e78fadu;
constexpr std::uintptr_t kSiteCallIgHandle = 0x0e78ee3u;
constexpr std::uintptr_t kSiteCallIgObj = 0x0e78ef4u;
constexpr std::uintptr_t kSiteCallIgRemove = 0x0e78f63u;
constexpr std::uintptr_t kSiteCallIgAdd = 0x0e78f86u;
constexpr std::uintptr_t kSiteCallVecPushU32 = 0x0e65c62u;
constexpr std::uintptr_t kSiteCallSetInsertU32 = 0x0e65cb3u;

// Verified unique signatures on Steam Victoria 3 1.15.3 (all cnt=1 in .text).
inline constexpr char kSigPopRewrite[] =
    "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56"
    "\x41\x57\x48\x8d\xac\x24\x80\xef";
inline constexpr char kSigPopRewriteBody[] =
    "\xba\x40\x00\x00\x00\x65\x48\x8b\x04\x25\x58\x00\x00\x00\x48\x8b\x00\x8b\x04\x02\x39\x05\x3e\x73";
inline constexpr char kSigEa1d20[] =
    "\x48\x89\x4c\x24\x08\x53\x55\x41\x55\x41\x57\x48\x83\xec\x48\x4c\x8b\xea\x48\x8b\xd9\xe8\xc6\x19";
inline constexpr char kSigE78e00[] =
    "\x40\x53\x48\x83\xec\x20\x48\x8b\x01\x48\x8b\xd9\xff\x50\x08\x84\xc0\x75\x08\x33\xc0\x48\x83\xc4";
inline constexpr char kSigE78e60[] =
    "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x30\x48\x8b\xf1\x49\x8b\xf9";
inline constexpr char kSigE78f90[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\x01\x48\x8b\xfa\x48\x8b\xd9\xff\x50\x08\x84\xc0";
inline constexpr char kSigE7a330[] =
    "\x40\x53\x48\x83\xec\x30\x48\x8b\x01\x48\x8b\xd9\xff\x50\x08\x84\xc0\x75\x0d\x48\x8d\x05\xe6\x56";
inline constexpr char kSigE79a60[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18\x89\x54\x24\x10\x56\x57\x41\x56\x48\x83\xec\x50\x49\x8b";
inline constexpr char kSigMapErase[] =
    "\x40\x53\x48\x83\xec\x20\x4c\x8b\xc2\x48\x8b\xd9\x48\x8d\x54\x24\x30\xe8\xca\x06\x00\x00\x4c\x8b";
inline constexpr char kSigResolveDef[] =
    "\x48\x83\xec\x58\x48\x8b\x05\xfd\xce\x1f\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigResolveState[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigResolveCountry[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigResolveIgHandle[] =
    "\x48\x83\xec\x28\x4d\x8b\xc8\x4c\x8b\xc1\x8b\x4a\x18\x8b\xc1\x25\xff\xff\xff\x00\x41\x3b\x80\xb4";
inline constexpr char kSigResolveIg[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x0d\xf4\x31\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b";
inline constexpr char kSigIgRemove[] =
    "\x40\x53\x48\x83\xec\x20\x8b\x42\x08\x4c\x8b\xc9\x48\x63\x59\x44\x4c\x8b\x59\x38\x8b\xc8\xc1\xe9";
inline constexpr char kSigIgAdd[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x40\x83\x3d\x57\x0c\x4b\x04\x00\x48\x8b\xda\x48\x8b\xf9\x75";
inline constexpr char kSigRatioDiv[] =
    "\x48\x89\x5c\x24\x08\x49\x8b\xd8\x4c\x8b\xd9\x4c\x8b\xc2\x48\x85\xdb\x75\x11\xb8\xff\xff\xff\xff";
inline constexpr char kSigPop0e0Read[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x8b\x59\x08\x48\x8b\x3d\x6c\xbe\xe0\x04\x81\xe3\xff\xff";
inline constexpr char kSigPop0e0Write[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x8b\x59\x08\x48\x8b\x3d\x3c\xc5\xe0\x04\x81\xe3\xff\xff";
inline constexpr char kSigPop0c8Read[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x8b\x59\x08\x48\x8b\x3d\xec\xbd\xe0\x04\x81\xe3\xff\xff";
inline constexpr char kSigPop0c8Write[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x8b\x59\x08\x48\x8b\x3d\xbc\xc4\xe0\x04\x81\xe3\xff\xff";

// Fixed-point constants verified against 0xe86a55..0xe86bfc and 0xe86fcf..0xe8707e.
constexpr std::int64_t kFixedScale = 100000LL;
constexpr std::int64_t kHalfScale = 50000LL; // 0xc350
constexpr std::uint64_t kMulSafeBias = 0xb504f333ULL;
constexpr std::uint64_t kMulSafeSpan = 0x16a09e666ULL;

constexpr std::size_t kPopIdOff = 0x08u;
constexpr std::size_t kPopTypePtrOff = 0x10u;
constexpr std::size_t kPopStateHandleOff = 0x40u;
constexpr std::size_t kPopTypeFlagsOff = 0x40u;
constexpr std::uint8_t kPopTypeDeadBit = 0x02u;

constexpr std::size_t kStateCd0Off = 0xcd0u;
constexpr std::size_t kStateOwnerIdOff = 0xeb0u;

constexpr std::size_t kAppLogicOff = 0x608u;
constexpr std::size_t kLogicWorldOff = 0x120u;
constexpr std::size_t kWorldIgMgrOff = 0x8d0u;

constexpr std::size_t kIgDbArrOff = 0x80u;
constexpr std::size_t kIgDbCountOff = 0x8cu;
constexpr std::size_t kIgDefIdxOff = 0x10u;

constexpr std::size_t kDefExtraPtrOff = 0x178u;
constexpr std::size_t kDefExtraFlag918Off = 0x918u;
constexpr std::size_t kDefSetBucketsOff = 0x100u;
constexpr std::size_t kDefSetMaskOff = 0x10cu;
constexpr std::size_t kDefSetMaxPslOff = 0x110u;

constexpr std::size_t kMap24BucketsOff = 0x08u;
constexpr std::size_t kMap24CountOff = 0x10u;
constexpr std::size_t kMap24MaskOff = 0x14u;
constexpr std::size_t kMap24MaxPslOff = 0x18u;

constexpr std::int32_t kInlineScratchCap = 64;
constexpr std::int32_t kInsertionSortLimit = 32;
constexpr std::int32_t kMaxEntries = (1 << 18);
constexpr std::int32_t kMaxIgShadowCount = 64;
constexpr std::int32_t kMaxShadowEntries = 256;

template <typename T>
inline T load_pod(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template <typename T>
inline void store_pod(void* p, T v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

inline std::int64_t wrap_add(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
}

inline std::int64_t wrap_sub(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) - static_cast<std::uint64_t>(b));
}

inline std::int64_t wrap_mul(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) * static_cast<std::uint64_t>(b));
}

inline bool single_player(const unsigned char* role) noexcept {
    return __atomic_load_n(role, __ATOMIC_ACQUIRE) == 0u;
}

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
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

inline std::uint32_t fnv1a32_u32(std::uint32_t key) noexcept {
    std::uint32_t h = 0x811c9dc5u;
    for (int i = 0; i < 4; ++i) {
        h ^= (key >> (i * 8)) & 0xffu;
        h *= 0x01000193u;
    }
    return h;
}

// Exact replica of truncated CFixedPoint multiply-by-100k-scaled (0xe86a5d..0xe86afb).
inline std::int64_t mul_div_trunc_100k(std::int64_t a, std::int64_t b) noexcept {
    const std::uint64_t ua = static_cast<std::uint64_t>(a);
    const std::uint64_t ub = static_cast<std::uint64_t>(b);
    if (ua + kMulSafeBias <= kMulSafeSpan && ub + kMulSafeBias <= kMulSafeSpan) {
        return static_cast<std::int64_t>(ua * ub) / kFixedScale;
    }
    const std::int64_t hi = (a < b) ? b : a;
    const std::int64_t lo = (a > b) ? b : a;
    const std::int64_t q = hi / kFixedScale;
    const std::uint64_t uq = static_cast<std::uint64_t>(q);
    const std::uint64_t rem = static_cast<std::uint64_t>(hi) -
                              uq * static_cast<std::uint64_t>(kFixedScale);
    const std::uint64_t ulo = static_cast<std::uint64_t>(lo);
    const std::int64_t rem_prod = static_cast<std::int64_t>(rem * ulo);
    return wrap_add(rem_prod / kFixedScale, static_cast<std::int64_t>(uq * ulo));
}

// Exact replica of half-away-from-zero rounded fixed-point multiply-to-int
// (0xe86b45..0xe86bfc, 0xea1dd3..0xea1e89, 0xe86fcf..0xe8707e):
// given a = val * 100000 and b = ratio (1e5-scaled), returns round(((a * b) / 100000) / 100000).
inline std::int64_t mul_div_round_100k(std::int64_t a, std::int64_t b) noexcept {
    const std::uint64_t ua = static_cast<std::uint64_t>(a);
    const std::uint64_t ub = static_cast<std::uint64_t>(b);
    std::int64_t prod = 0LL;
    if (ua + kMulSafeBias <= kMulSafeSpan && ub + kMulSafeBias <= kMulSafeSpan) {
        prod = static_cast<std::int64_t>(ua * ub) / kFixedScale;
    } else {
        const std::int64_t hi = (a < b) ? b : a;
        const std::int64_t lo = (a > b) ? b : a;
        const std::int64_t q = hi / kFixedScale;
        const std::uint64_t uq = static_cast<std::uint64_t>(q);
        const std::uint64_t rem = static_cast<std::uint64_t>(hi) -
                                  uq * static_cast<std::uint64_t>(kFixedScale);
        const std::uint64_t ulo = static_cast<std::uint64_t>(lo);
        const std::int64_t rem_prod = static_cast<std::int64_t>(rem * ulo);
        prod = wrap_add(rem_prod / kFixedScale, static_cast<std::int64_t>(uq * ulo));
    }
    const std::int64_t adj = (prod < 0LL) ? wrap_add(prod, -kHalfScale) : wrap_add(prod, kHalfScale);
    return adj / kFixedScale;
}

// Exact replica of 0xe78f1f..0xe78f8b IG membership decision (preserving the quirky
// old != new && old <= 0 && new <= 0 -> call 0xfb4e10 branch).
enum class IgAction : std::uint8_t {
    None = 0,
    Remove = 1, // 0xfb4e10
    Add = 2,    // 0xfb4c60
};

inline IgAction eval_ig_transition(std::int64_t old_v,
                                   std::int64_t new_v,
                                   std::int64_t max_v,
                                   std::int64_t& out_stored,
                                   bool& should_store) noexcept {
    if (old_v == new_v) {
        if (new_v < 0LL) {
            out_stored = 0LL;
            should_store = true;
        } else if (new_v > max_v) {
            out_stored = max_v;
            should_store = true;
        } else {
            out_stored = old_v;
            should_store = false;
        }
        return IgAction::None;
    }

    should_store = true;
    out_stored = (new_v < 0LL) ? 0LL : ((new_v > max_v) ? max_v : new_v);
    if (old_v > 0LL) {
        return (new_v <= 0LL) ? IgAction::Remove : IgAction::None;
    }
    return (new_v <= 0LL) ? IgAction::Remove : IgAction::Add;
}

struct Map24Slot {
    std::uint32_t meta = 0;
    std::uint8_t psl = 0; // 0 = empty, 1..max_psl = occupied, 0xff = sentinel
    std::uint8_t pad[3]{};
    std::uint32_t key = 0;
    std::uint32_t pad2 = 0;
    std::int64_t val = 0;
};
static_assert(sizeof(Map24Slot) == 24u);

struct Map24View {
    const Map24Slot* buckets = nullptr;
    std::int32_t count = 0;
    std::int32_t mask = 0;
    std::uint8_t max_psl = 0;
};

inline Map24View read_map24(const unsigned char* map_ptr) noexcept {
    Map24View v{};
    if (!map_ptr) return v;
    v.buckets = load_pod<const Map24Slot*>(map_ptr + kMap24BucketsOff);
    v.count = load_pod<std::int32_t>(map_ptr + kMap24CountOff);
    v.mask = load_pod<std::int32_t>(map_ptr + kMap24MaskOff);
    v.max_psl = load_pod<std::uint8_t>(map_ptr + kMap24MaxPslOff);
    return v;
}

inline bool map24_valid(const Map24View& v) noexcept {
    if (v.count < 0 || v.count > kMaxEntries) return false;
    if (v.count == 0) return true;
    if (!v.buckets || v.mask < 0) return false;
    const std::uint32_t umask = static_cast<std::uint32_t>(v.mask);
    if ((umask & (umask + 1u)) != 0u) return false;
    return v.max_psl < 0xfeu;
}

// Single-probe read-only exact replica of 0xe79b80 against a 24B-stride Robin Hood map.
inline std::int64_t map24_lookup_val(const Map24View& v, std::uint32_t key) noexcept {
    if (v.count == 0 || !v.buckets || v.mask < 0 || v.max_psl >= 0xfeu) return 0LL;
    const std::uint32_t umask = static_cast<std::uint32_t>(v.mask);
    std::size_t idx = static_cast<std::size_t>(fnv1a32_u32(key) & umask);
    const std::size_t sentinel_idx =
        static_cast<std::size_t>(v.mask) + 1u + static_cast<std::size_t>(v.max_psl);
    std::uint8_t cl = 1u;
    while (idx <= sentinel_idx && v.buckets[idx].psl >= cl) {
        if (v.buckets[idx].psl == 0xffu) return 0LL;
        if (v.buckets[idx].key == key) {
            return v.buckets[idx].val;
        }
        ++idx;
        ++cl;
        if (cl == 0u) return 0LL;
    }
    return 0LL;
}

struct DefSetBucket8 {
    std::uint8_t psl = 0; // 0 = empty, 1..max_psl = occupied, 0xff = sentinel
    std::uint8_t pad[3]{};
    std::uint32_t pop_id = 0;
};
static_assert(sizeof(DefSetBucket8) == 8u);

// Read-only 1-probe check against def+0xf8 (matches 0xe65bcc..0xe65c54).
// Returns false on invalid header or miss so caller invokes base + 0xe65b10 (pop_set_fast synced).
inline bool def_set_contains_readonly(const unsigned char* def, std::uint32_t pop_id) noexcept {
    if (!def) return false;
    const auto* const buckets = load_pod<const DefSetBucket8*>(def + kDefSetBucketsOff);
    const std::int32_t mask = load_pod<std::int32_t>(def + kDefSetMaskOff);
    const std::uint8_t max_psl = load_pod<std::uint8_t>(def + kDefSetMaxPslOff);
    if (!buckets || mask < 0 || max_psl >= 0xfeu) return false;
    const std::uint32_t umask = static_cast<std::uint32_t>(mask);
    if ((umask & (umask + 1u)) != 0u) return false;
    std::size_t idx = static_cast<std::size_t>(fnv1a32_u32(pop_id) & umask);
    const std::size_t sentinel_idx =
        static_cast<std::size_t>(mask) + 1u + static_cast<std::size_t>(max_psl);
    std::uint8_t cl = 1u;
    while (idx <= sentinel_idx && buckets[idx].psl >= cl) {
        if (buckets[idx].pop_id == pop_id) {
            return buckets[idx].psl != 0xffu;
        }
        ++idx;
        ++cl;
        if (cl == 0u) return false;
    }
    return false;
}

struct KvEntry {
    std::uint32_t key = 0;
    std::uint32_t pad = 0;
    std::int64_t val = 0;
};
static_assert(sizeof(KvEntry) == 16u);

// Exact unsigned ascending insertion sort matching 0xebc8b0 (cmp eax, [r11]; jae).
inline void insertion_sort_kv(KvEntry* arr, std::int32_t n) noexcept {
    for (std::int32_t i = 1; i < n; ++i) {
        const KvEntry cur = arr[i];
        std::int32_t j = i;
        while (j > 0 && cur.key < arr[j - 1].key) {
            arr[j] = arr[j - 1];
            --j;
        }
        arr[j] = cur;
    }
}

// Bottom-up merge sort using preallocated scratch buffer (zero malloc/free, stable ascending uint32_t).
inline void merge_sort_kv(KvEntry* arr, KvEntry* tmp, std::int32_t n) noexcept {
    if (n <= kInsertionSortLimit) {
        insertion_sort_kv(arr, n);
        return;
    }
    for (std::int32_t lo = 0; lo < n; lo += kInsertionSortLimit) {
        const std::int32_t hi = (lo + kInsertionSortLimit < n) ? (lo + kInsertionSortLimit) : n;
        insertion_sort_kv(arr + lo, hi - lo);
    }
    KvEntry* src = arr;
    KvEntry* dst = tmp;
    for (std::int32_t width = kInsertionSortLimit; width < n; width *= 2) {
        for (std::int32_t lo = 0; lo < n; lo += width * 2) {
            const std::int32_t mid = (lo + width < n) ? (lo + width) : n;
            const std::int32_t hi = (lo + width * 2 < n) ? (lo + width * 2) : n;
            std::int32_t i = lo;
            std::int32_t j = mid;
            std::int32_t k = lo;
            while (i < mid && j < hi) {
                if (src[i].key <= src[j].key) dst[k++] = src[i++];
                else dst[k++] = src[j++];
            }
            while (i < mid) dst[k++] = src[i++];
            while (j < hi) dst[k++] = src[j++];
        }
        KvEntry* const swap = src;
        src = dst;
        dst = swap;
    }
    if (src != arr) {
        std::memcpy(arr, src, static_cast<std::size_t>(n) * sizeof(KvEntry));
    }
}

inline void sort_kv_entries(KvEntry* arr, KvEntry* merge_tmp, std::int32_t n) noexcept {
    if (n <= 1) return;
    if (n <= kInsertionSortLimit) {
        insertion_sort_kv(arr, n);
        return;
    }
    merge_sort_kv(arr, merge_tmp, n);
}

inline std::size_t extract_map24_entries(const Map24View& v,
                                         KvEntry* out,
                                         std::int32_t out_cap) noexcept {
    if (v.count == 0 || !v.buckets || out_cap <= 0) return 0u;
    const std::size_t end_idx =
        static_cast<std::size_t>(v.mask) + 1u + static_cast<std::size_t>(v.max_psl);
    std::int32_t n = 0;
    for (std::size_t i = 0; i < end_idx; ++i) {
        const std::uint8_t psl = v.buckets[i].psl;
        if (psl == 0u || psl == 0xffu) continue;
        if (n >= out_cap) break;
        out[n].key = v.buckets[i].key;
        out[n].pad = 0u;
        out[n].val = v.buckets[i].val;
        ++n;
    }
    return static_cast<std::size_t>(n);
}

inline std::size_t count_bucket(std::int32_t n) noexcept {
    if (n <= 0) return 0u;
    if (n == 1) return 1u;
    if (n <= 13) return 2u;
    if (n <= 32) return 3u;
    return 4u;
}

// PrologueGuard strictly EXCLUDES self-hooked 0xe869c0 (body 0xe86c58 is guarded instead),
// Release pop_set_fast hooks 0xfb4c60/0xfb4e10/0xe65b10/0xe65cd0, and peer hooks 0xe79b80/0xe83730.
struct PrologueGuard {
    std::uint64_t pop_rewrite_body = 0;
    std::uint64_t ea1d20 = 0;
    std::uint64_t e78e00 = 0;
    std::uint64_t e78e60 = 0;
    std::uint64_t e78f90 = 0;
    std::uint64_t e7a330 = 0;
    std::uint64_t e79a60 = 0;
    std::uint64_t map_erase = 0;
    std::uint64_t resolve_def = 0;
    std::uint64_t resolve_state = 0;
    std::uint64_t resolve_country = 0;
    std::uint64_t resolve_ig_handle = 0;
    std::uint64_t resolve_ig = 0;
    std::uint64_t ratio_div = 0;
    std::uint64_t pop0e0_read = 0;
    std::uint64_t pop0e0_write = 0;
    std::uint64_t pop0c8_read = 0;
    std::uint64_t pop0c8_write = 0;
    bool valid = false;
};

inline PrologueGuard capture_prologue_guard(const unsigned char* base) noexcept {
    PrologueGuard g{};
    if (!base) return g;
    g.pop_rewrite_body = load_pod<std::uint64_t>(base + kRvaPopRewriteBody);
    g.ea1d20 = load_pod<std::uint64_t>(base + kRvaEa1d20);
    g.e78e00 = load_pod<std::uint64_t>(base + kRvaE78e00);
    g.e78e60 = load_pod<std::uint64_t>(base + kRvaE78e60);
    g.e78f90 = load_pod<std::uint64_t>(base + kRvaE78f90);
    g.e7a330 = load_pod<std::uint64_t>(base + kRvaE7a330);
    g.e79a60 = load_pod<std::uint64_t>(base + kRvaE79a60);
    g.map_erase = load_pod<std::uint64_t>(base + kRvaMapErase);
    g.resolve_def = load_pod<std::uint64_t>(base + kRvaResolveDef);
    g.resolve_state = load_pod<std::uint64_t>(base + kRvaResolveState);
    g.resolve_country = load_pod<std::uint64_t>(base + kRvaResolveCountry);
    g.resolve_ig_handle = load_pod<std::uint64_t>(base + kRvaResolveIgHandle);
    g.resolve_ig = load_pod<std::uint64_t>(base + kRvaResolveIg);
    g.ratio_div = load_pod<std::uint64_t>(base + kRvaRatioDiv);
    g.pop0e0_read = load_pod<std::uint64_t>(base + kRvaPop0e0Read);
    g.pop0e0_write = load_pod<std::uint64_t>(base + kRvaPop0e0Write);
    g.pop0c8_read = load_pod<std::uint64_t>(base + kRvaPop0c8Read);
    g.pop0c8_write = load_pod<std::uint64_t>(base + kRvaPop0c8Write);
    g.valid = true;
    return g;
}

inline bool prologue_guard_intact(const unsigned char* base, const PrologueGuard& g) noexcept {
    if (!base || !g.valid) return false;
    return load_pod<std::uint64_t>(base + kRvaPopRewriteBody) == g.pop_rewrite_body &&
           load_pod<std::uint64_t>(base + kRvaEa1d20) == g.ea1d20 &&
           load_pod<std::uint64_t>(base + kRvaE78e00) == g.e78e00 &&
           load_pod<std::uint64_t>(base + kRvaE78e60) == g.e78e60 &&
           load_pod<std::uint64_t>(base + kRvaE78f90) == g.e78f90 &&
           load_pod<std::uint64_t>(base + kRvaE7a330) == g.e7a330 &&
           load_pod<std::uint64_t>(base + kRvaE79a60) == g.e79a60 &&
           load_pod<std::uint64_t>(base + kRvaMapErase) == g.map_erase &&
           load_pod<std::uint64_t>(base + kRvaResolveDef) == g.resolve_def &&
           load_pod<std::uint64_t>(base + kRvaResolveState) == g.resolve_state &&
           load_pod<std::uint64_t>(base + kRvaResolveCountry) == g.resolve_country &&
           load_pod<std::uint64_t>(base + kRvaResolveIgHandle) == g.resolve_ig_handle &&
           load_pod<std::uint64_t>(base + kRvaResolveIg) == g.resolve_ig &&
           load_pod<std::uint64_t>(base + kRvaRatioDiv) == g.ratio_div &&
           load_pod<std::uint64_t>(base + kRvaPop0e0Read) == g.pop0e0_read &&
           load_pod<std::uint64_t>(base + kRvaPop0e0Write) == g.pop0e0_write &&
           load_pod<std::uint64_t>(base + kRvaPop0c8Read) == g.pop0c8_read &&
           load_pod<std::uint64_t>(base + kRvaPop0c8Write) == g.pop0c8_write;
}

inline constexpr std::uint32_t kDiffIgVal = 1u << 0;
inline constexpr std::uint32_t kDiffDstMap = 1u << 1;
inline constexpr std::uint32_t kDiffSrcMap = 1u << 2;

struct ScratchBuf {
    KvEntry inline_entries[kInlineScratchCap]{};
    KvEntry inline_merge[kInlineScratchCap]{};
    KvEntry* entries = nullptr;
    KvEntry* merge_tmp = nullptr;
    std::int32_t cap = 0;
    bool heap_owned = false;
    bool in_use = false;
    // Shadow plan storage (used only when V3PERF_POP_REWRITE_SHADOW=1).
    std::int64_t sh_ig_dst[kMaxIgShadowCount]{};
    std::int64_t sh_ig_src[kMaxIgShadowCount]{};
    std::int64_t sh_dst_val[kMaxShadowEntries]{};
    std::int64_t sh_src_val[kMaxShadowEntries]{};
};

inline void init_scratch(ScratchBuf& s) noexcept {
    s.entries = s.inline_entries;
    s.merge_tmp = s.inline_merge;
    s.cap = kInlineScratchCap;
    s.heap_owned = false;
    s.in_use = false;
}

inline std::size_t format_summary_compact(char* buf, std::size_t cap,
                                          unsigned enabled, unsigned hooked,
                                          unsigned shadow, unsigned ext_hook,
                                          unsigned tripped,
                                          unsigned long long shadow_checked,
                                          unsigned long long shadow_mismatches,
                                          std::uint32_t diff_mask) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[pop_rewrite_fast] enabled=%u hooked=%u shadow=%u ext_hook=%u tripped=%u "
        "shadow_checked=%llu shadow_mismatches=%llu diff_mask=0x%x\n",
        enabled, hooked, shadow, ext_hook, tripped,
        shadow_checked, shadow_mismatches, diff_mask);
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

#ifdef V3_PROFILE
inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned hooked,
                                  unsigned shadow, unsigned ext_hook,
                                  unsigned tripped,
                                  const unsigned long long buckets[5],
                                  unsigned long long calls,
                                  unsigned long long fallbacks,
                                  unsigned long long early_exits,
                                  unsigned long long set_skips,
                                  unsigned long long set_calls,
                                  unsigned long long grows,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches,
                                  std::uint32_t diff_mask) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[pop_rewrite_fast] enabled=%u hooked=%u shadow=%u ext_hook=%u tripped=%u "
        "calls=%llu fb=%llu early=%llu b0=%llu b1=%llu b2_13=%llu b14_32=%llu b33p=%llu "
        "set_skip=%llu set_call=%llu grows=%llu shadow_checked=%llu shadow_mismatches=%llu "
        "diff_mask=0x%x\n",
        enabled, hooked, shadow, ext_hook, tripped,
        calls, fallbacks, early_exits,
        buckets[0], buckets[1], buckets[2], buckets[3], buckets[4],
        set_skips, set_calls, grows, shadow_checked, shadow_mismatches, diff_mask);
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}
#endif

// allow_e869c0_hook=false skips cleanly (e.g., when wall_profile owns 0xe869c0).
// Always returns true (fail-closed graceful degradation).
bool prepare(unsigned char* base, bool enable, bool allow_e869c0_hook = true);
bool is_hooked() noexcept;
std::size_t summary_compact(char* buf, std::size_t cap);
#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap);
#endif

} // namespace v3::pop_rewrite_fast
