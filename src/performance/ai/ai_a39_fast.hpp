#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::ai_a39_fast {

// Verified Victoria 3 1.15.3 RVAs & offsets (base 0x140000000).
inline constexpr std::uintptr_t kRvaTravelTime = 0x1535440u;
inline constexpr std::uintptr_t kRvaTravelTimeBody = 0x1535458u;
inline constexpr std::uintptr_t kSiteTravelCallSpeed = 0x15354cdu;

inline constexpr std::uintptr_t kRvaFormationSpeed = 0x1533ae0u;
inline constexpr std::uintptr_t kRvaFormationSpeedBody = 0x1533af8u;
inline constexpr std::uintptr_t kRvaSpeedAppRef = 0x1533b1du;
inline constexpr std::uintptr_t kRvaAppPtr = 0x5c70d70u;

inline constexpr std::uintptr_t kRvaDotEval = 0x15422b0u;
inline constexpr std::uintptr_t kRvaDotLoop = 0x15424b0u;
inline constexpr std::uintptr_t kRvaExpandMap = 0x149e2b0u;
inline constexpr std::uintptr_t kRvaBuildMode1 = 0x154b040u;
inline constexpr std::uintptr_t kRvaBuildModeOther = 0x1541030u;
inline constexpr std::uintptr_t kRvaBuildMode1Wrap = 0x154b500u;
inline constexpr std::uintptr_t kRvaMapVtbl = 0x46adbb8u;
inline constexpr std::uintptr_t kRvaInitAlloc = 0x67c340u;
inline constexpr std::uintptr_t kRvaGetGoodsMgr = 0x7d0400u;

inline constexpr std::uintptr_t kSiteDotCallWrap = 0x15422efu;
inline constexpr std::uintptr_t kSiteDotCallOther = 0x1542302u;
inline constexpr std::uintptr_t kSiteDotCallExpand = 0x1542470u;
inline constexpr std::uintptr_t kSiteOtherCallMode1 = 0x15410acu;
inline constexpr std::uintptr_t kSiteWrapCallMode1 = 0x154b57au;
inline constexpr std::uintptr_t kSiteOtherCallSub1 = 0x154115fu;
inline constexpr std::uintptr_t kSiteOtherCallSub2 = 0x1541262u;
inline constexpr std::uintptr_t kSiteWrapCallInit = 0x154b553u;
inline constexpr std::uintptr_t kSiteWrapVtblRef = 0x154b542u;

inline constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;
inline constexpr std::uintptr_t kRvaAccessFlag = 0x54658c8u;
inline constexpr std::uintptr_t kSiteAccessRef = 0x1465846u;
inline constexpr std::uintptr_t kSiteAppRef = 0x146586au;
inline constexpr char kSigAccessRef7[] = "\x83\x3d\x7b\x00\x00\x04\x00";
inline constexpr char kSigAppRef7[] = "\x48\x8b\x05\xff\xb4\x80\x04";

inline constexpr std::size_t kPathNodeSize = 24u;
inline constexpr std::size_t kTravelResultSize = 6u;
inline constexpr std::size_t kAppFlagsOff = 0x670u;
inline constexpr std::uint32_t kDebugTeleportBit = 1u << 11;

inline constexpr std::size_t kObjIdOff = 0x08u;
inline constexpr std::size_t kObjCountryIdOff = 0x104u;
inline constexpr std::size_t kObjModeOff = 0x120u;
inline constexpr std::size_t kObjCountOff = 0x74u;
inline constexpr std::size_t kObjOtherArgOff = 0x3e8u;
inline constexpr std::size_t kObjActiveOptsCountOff = 0x3f4u;
inline constexpr std::size_t kObjMobProgOff = 0x430u;
inline constexpr std::size_t kObjMobilizedByteOff = 0x461u;
inline constexpr std::int32_t kMaxActiveOpts = 256;
inline constexpr std::size_t kGoodsMgrArrOff = 0x80u;
inline constexpr std::size_t kGoodsMgrCountOff = 0x8cu;
inline constexpr std::size_t kGoodsMgrFlagOff = 0xf08u;
inline constexpr std::size_t kGoodDotWeightOff = 0x58u;
inline constexpr std::size_t kMaxFastGoods = 128u;

// Verified unique 1.15.3 signatures.
inline constexpr char kSigTravelTime32[] =
    "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x54\x41\x56"
    "\x41\x57\x48\x81\xec\xf0\x00\x00\x00\x4d\x8b\xf1\x49\x8b\xf0\x48";
inline constexpr char kSigTravelTimeBody24[] =
    "\x00\x4d\x8b\xf1\x49\x8b\xf0\x48\x8b\xfa\x48\x8b\xe9\x0f\xb7\x91"
    "\x60\x01\x00\x00\x41\xbc\xff\xff";
inline constexpr char kSigFormationSpeed32[] =
    "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x70\x10\x48\x89\x78\x18\x55"
    "\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x78\xfd\xff\xff\x48";
inline constexpr char kSigFormationSpeedBody24[] =
    "\x48\x8d\xa8\x78\xfd\xff\xff\x48\x81\xec\x60\x03\x00\x00\xc5\xf8"
    "\x29\x70\xc8\x4d\x8b\xe9\x49\x8b";
inline constexpr char kSigDotEval32[] =
    "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55"
    "\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xc0\xf7\xff\xff";
inline constexpr char kSigDotLoop24[] =
    "\x49\x8b\x52\x08\x49\x8b\x02\x4c\x8b\x58\x58\x4a\x8d\x04\x3a\x49"
    "\x3b\xc4\x77\x23\x4b\x8d\x04\x3b";
inline constexpr char kSigExpandMap24[] =
    "\x48\x89\x54\x24\x10\x55\x41\x57\x48\x83\xec\x48\x4c\x8d\x79\x20"
    "\x33\xed\x49\x8b\xc7\x48\x0f\xbc";

inline constexpr char kCallTravelSpeed[] = "\xe8\x0e\xe6\xff\xff";
inline constexpr char kCallDotWrap[] = "\xe8\x0c\x92\x00\x00";
inline constexpr char kCallDotOther[] = "\xe8\x29\xed\xff\xff";
inline constexpr char kCallDotExpand[] = "\xe8\x3b\xbe\xf5\xff";
inline constexpr char kCallOtherMode1[] = "\xe8\x8f\x9f\x00\x00";
inline constexpr char kCallWrapMode1[] = "\xe8\xc1\xfa\xff\xff";
inline constexpr char kCallOtherSub1[] = "\xe8\x5c\xb4\xf4\xff";
inline constexpr char kCallOtherSub2[] = "\xe8\xa9\x00\x00\x00";
inline constexpr char kCallWrapInit[] = "\xe8\xe8\x0d\x13\xff";

inline constexpr std::uint32_t kDiffTravel6 = 1u << 0;
inline constexpr std::uint32_t kDiffSpeed = 1u << 1;
inline constexpr std::uint32_t kDiffDot = 1u << 2;

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline bool is_debug_teleport_active(const unsigned char* base) noexcept {
    if (!base) return true;
    const unsigned char* app = nullptr;
    std::memcpy(&app, base + kRvaAppPtr, sizeof(app));
    if (!app) return true;
    const unsigned char* flags = nullptr;
    std::memcpy(&flags, app + kAppFlagsOff, sizeof(flags));
    if (!flags) return true;
    std::uint32_t bits = 0u;
    std::memcpy(&bits, flags, sizeof(bits));
    return (bits & kDebugTeleportBit) != 0u;
}

inline bool gate_1535440(bool enabled,
                         bool tripped,
                         std::uint64_t ai_epoch,
                         std::uint8_t role,
                         const unsigned char* formation,
                         const unsigned char* out,
                         const unsigned char* dst,
                         const void* opt_filter,
                         const void* out_extra) noexcept {
    return enabled && !tripped && ai_epoch != 0ULL && role == 0u &&
           formation != nullptr && out != nullptr && dst != nullptr &&
           opt_filter == nullptr && out_extra == nullptr;
}

inline bool gate_1533ae0(bool enabled,
                         bool tripped,
                         std::uint64_t ai_epoch,
                         std::uint8_t role,
                         bool debug_teleport,
                         const unsigned char* formation,
                         const std::int64_t* out_speed,
                         std::int64_t base_speed_val,
                         const void* owner_or_loc,
                         const void* tooltip) noexcept {
    return enabled && !tripped && ai_epoch != 0ULL && role == 0u &&
           !debug_teleport && formation != nullptr && out_speed != nullptr &&
           base_speed_val != 0 && owner_or_loc != nullptr && tooltip == nullptr;
}

// SP + MP (role 0..2); UiDotCache requires access == 1, AiDotCache requires ai_ep != 0.
inline bool gate_15422b0(bool enabled, bool tripped, std::uint8_t role,
                         const unsigned char* obj, const std::int64_t* out) noexcept {
    return enabled && !tripped && role <= 2u && obj && out;
}

inline void write_travel_result6(unsigned char* out, const unsigned char (&res)[6]) noexcept {
    // Strictly write bytes [0..5]; never overwrite caller's bytes [6..7].
    std::memcpy(out, res, kTravelResultSize);
}

inline bool travel_result6_equal(const unsigned char (&a)[6],
                                 const unsigned char* b) noexcept {
    return std::memcmp(a, b, kTravelResultSize) == 0;
}

inline bool dst_node_is_invalid(const unsigned char* dst) noexcept {
    std::uint16_t prov = 0u;
    std::uint64_t p0 = 0ULL;
    std::uint64_t p1 = 0ULL;
    std::memcpy(&prov, dst + 0x10u, sizeof(prov));
    std::memcpy(&p0, dst, sizeof(p0));
    std::memcpy(&p1, dst + 8u, sizeof(p1));
    return prov == 0xffffu || (p0 == 0ULL && p1 == 0ULL);
}

inline std::uint64_t mix64(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

inline std::size_t hash_travel_key(const unsigned char* formation,
                                   const unsigned char* dst,
                                   std::uint8_t speed_flag) noexcept {
    std::uint64_t d0 = 0ULL;
    std::uint64_t d1 = 0ULL;
    std::uint64_t d2 = 0ULL;
    std::memcpy(&d0, dst + 0u, sizeof(d0));
    std::memcpy(&d1, dst + 8u, sizeof(d1));
    std::memcpy(&d2, dst + 16u, sizeof(d2));
    std::uint64_t h = mix64(reinterpret_cast<std::uintptr_t>(formation));
    h = mix64(h ^ d0);
    h = mix64(h ^ d1);
    h = mix64(h ^ d2 ^ (static_cast<std::uint64_t>(speed_flag) << 56));
    return static_cast<std::size_t>(h);
}

inline std::size_t hash_speed_key(const unsigned char* formation,
                                  const void* owner_or_loc,
                                  std::int64_t base_speed_val) noexcept {
    std::uint64_t h = mix64(reinterpret_cast<std::uintptr_t>(formation));
    h = mix64(h ^ reinterpret_cast<std::uintptr_t>(owner_or_loc));
    h = mix64(h ^ static_cast<std::uint64_t>(base_speed_val));
    return static_cast<std::size_t>(h);
}

// Per-worker zero-thread_local FLS caches (2-way set-associative, O(1) epoch invalidation).
struct TravelCache {
    static constexpr std::size_t kSets = 512u;
    static constexpr std::size_t kMask = kSets - 1u;

    struct Slot {
        std::uint64_t epoch = 0ULL;
        const unsigned char* formation = nullptr;
        unsigned char dst[kPathNodeSize]{};
        unsigned char res[kTravelResultSize]{};
        std::uint8_t speed_flag = 0u;
        std::uint8_t valid = 0u;
    };
    static_assert(sizeof(Slot) == 48u, "TravelCache::Slot expected 48 bytes");

    Slot ways[kSets][2]{};
    std::uint8_t next_victim[kSets]{};

    bool lookup(std::uint64_t ep,
                const unsigned char* formation,
                const unsigned char* dst,
                std::uint8_t speed_flag,
                unsigned char (&out_res)[kTravelResultSize]) const noexcept {
        if (ep == 0ULL) return false;
        const std::size_t set = hash_travel_key(formation, dst, speed_flag) & kMask;
        for (std::size_t w = 0; w < 2u; ++w) {
            const Slot& s = ways[set][w];
            if (s.valid && s.epoch == ep && s.formation == formation &&
                s.speed_flag == speed_flag &&
                std::memcmp(s.dst, dst, kPathNodeSize) == 0) {
                std::memcpy(out_res, s.res, kTravelResultSize);
                return true;
            }
        }
        return false;
    }

    void store(std::uint64_t ep,
               const unsigned char* formation,
               const unsigned char* dst,
               std::uint8_t speed_flag,
               const unsigned char* res6) noexcept {
        if (ep == 0ULL) return;
        const std::size_t set = hash_travel_key(formation, dst, speed_flag) & kMask;
        std::size_t target = 2u;
        for (std::size_t w = 0; w < 2u; ++w) {
            const Slot& s = ways[set][w];
            if (s.valid && s.epoch == ep && s.formation == formation &&
                s.speed_flag == speed_flag &&
                std::memcmp(s.dst, dst, kPathNodeSize) == 0) {
                target = w;
                break;
            }
            if (target == 2u && (!s.valid || s.epoch != ep)) target = w;
        }
        if (target == 2u) {
            target = next_victim[set] & 1u;
            next_victim[set] ^= 1u;
        }
        Slot& dst_slot = ways[set][target];
        dst_slot.epoch = ep;
        dst_slot.formation = formation;
        std::memcpy(dst_slot.dst, dst, kPathNodeSize);
        std::memcpy(dst_slot.res, res6, kTravelResultSize);
        dst_slot.speed_flag = speed_flag;
        dst_slot.valid = 1u;
    }
};

struct SpeedCache {
    static constexpr std::size_t kSets = 512u;
    static constexpr std::size_t kMask = kSets - 1u;

    struct Slot {
        std::uint64_t epoch = 0ULL;
        const unsigned char* formation = nullptr;
        const void* owner_or_loc = nullptr;
        std::int64_t base_speed_val = 0;
        std::int64_t out_speed = 0;
        std::uint8_t valid = 0u;
    };

    Slot ways[kSets][2]{};
    std::uint8_t next_victim[kSets]{};

    bool lookup(std::uint64_t ep,
                const unsigned char* formation,
                const void* owner_or_loc,
                std::int64_t base_speed_val,
                std::int64_t& out_speed) const noexcept {
        if (ep == 0ULL) return false;
        const std::size_t set = hash_speed_key(formation, owner_or_loc, base_speed_val) & kMask;
        for (std::size_t w = 0; w < 2u; ++w) {
            const Slot& s = ways[set][w];
            if (s.valid && s.epoch == ep && s.formation == formation &&
                s.owner_or_loc == owner_or_loc &&
                s.base_speed_val == base_speed_val) {
                out_speed = s.out_speed;
                return true;
            }
        }
        return false;
    }

    void store(std::uint64_t ep,
               const unsigned char* formation,
               const void* owner_or_loc,
               std::int64_t base_speed_val,
               std::int64_t out_speed) noexcept {
        if (ep == 0ULL) return;
        const std::size_t set = hash_speed_key(formation, owner_or_loc, base_speed_val) & kMask;
        std::size_t target = 2u;
        for (std::size_t w = 0; w < 2u; ++w) {
            const Slot& s = ways[set][w];
            if (s.valid && s.epoch == ep && s.formation == formation &&
                s.owner_or_loc == owner_or_loc &&
                s.base_speed_val == base_speed_val) {
                target = w;
                break;
            }
            if (target == 2u && (!s.valid || s.epoch != ep)) target = w;
        }
        if (target == 2u) {
            target = next_victim[set] & 1u;
            next_victim[set] ^= 1u;
        }
        Slot& dst_slot = ways[set][target];
        dst_slot.epoch = ep;
        dst_slot.formation = formation;
        dst_slot.owner_or_loc = owner_or_loc;
        dst_slot.base_speed_val = base_speed_val;
        dst_slot.out_speed = out_speed;
        dst_slot.valid = 1u;
    }
};

struct UiDotKey {
    const unsigned char* formation_ptr = nullptr;
    std::uint64_t active_hash = 0ULL;
    std::int64_t mob_prog = 0;
    std::uint32_t formation_id = 0u;
    std::uint32_t country_id = 0u;
    std::int32_t mode = 0;
    std::int32_t unit_count = 0;
    std::uint32_t flag = 0u;
    std::int32_t active_count = 0;
    std::uint8_t mobilized_byte = 0u;
    std::uint8_t pad[7]{};

    bool operator==(const UiDotKey&) const noexcept = default;
};

inline bool read_ui_dot_key(const unsigned char* obj,
                            std::uint32_t flag,
                            UiDotKey& out_key) noexcept {
    if (!obj) return false;
    UiDotKey k{};
    k.formation_ptr = obj;
    std::memcpy(&k.formation_id, obj + kObjIdOff, sizeof(k.formation_id));
    std::memcpy(&k.country_id, obj + kObjCountryIdOff, sizeof(k.country_id));
    std::memcpy(&k.mode, obj + kObjModeOff, sizeof(k.mode));
    std::memcpy(&k.unit_count, obj + kObjCountOff, sizeof(k.unit_count));
    k.flag = flag;
    if (k.mode == 1) {
        k.mobilized_byte = 0u;
        k.mob_prog = 0;
        k.active_count = 0;
        k.active_hash = 0ULL;
    } else {
        std::memcpy(&k.mobilized_byte, obj + kObjMobilizedByteOff, sizeof(k.mobilized_byte));
        std::memcpy(&k.mob_prog, obj + kObjMobProgOff, sizeof(k.mob_prog));
        std::int32_t count = 0;
        std::memcpy(&count, obj + kObjActiveOptsCountOff, sizeof(count));
        if (count < 0 || count > kMaxActiveOpts) return false;
        std::uint64_t h = 14695981039346656037ULL;
        if (count > 0) {
            const std::uintptr_t* ptrs = nullptr;
            std::memcpy(&ptrs, obj + kObjOtherArgOff, sizeof(ptrs));
            if (!ptrs) return false;
            for (std::int32_t i = 0; i < count; ++i) {
                std::uint64_t v = static_cast<std::uint64_t>(ptrs[i]);
                for (unsigned b = 0; b < 8u; ++b) {
                    h ^= (v & 0xffULL);
                    h *= 1099511628211ULL;
                    v >>= 8u;
                }
            }
        }
        k.active_count = count;
        k.active_hash = h;
    }
    out_key = k;
    return true;
}

inline std::size_t hash_ui_dot_key(const UiDotKey& k) noexcept {
    std::uint64_t h = mix64(reinterpret_cast<std::uintptr_t>(k.formation_ptr));
    h = mix64(h ^ k.active_hash);
    h = mix64(h ^ (static_cast<std::uint64_t>(k.flag) << 32) ^
              static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.mode)));
    return static_cast<std::size_t>(h);
}

// Per-worker 512-slot direct-mapped UI read-only cache for 0x15422b0 (access == 1).
struct UiDotCache {
    static constexpr std::size_t kSize = 512u;
    static constexpr std::size_t kMask = kSize - 1u;

    struct Slot {
        UiDotKey key;
        std::int64_t value;
        std::uint64_t generation;
    };

    Slot slots[kSize];
    std::uint64_t session_gen;
    const unsigned char* app;
    const unsigned char* logic;
    std::int32_t logic_ver;
    std::uint32_t pad;
    std::uint64_t cmd_epoch;
    std::uint64_t sel_epoch;
    std::uint64_t generation;

    void clear() noexcept {
        if (++generation == 0ULL) {
            for (auto& s : slots) s.generation = 0ULL;
            generation = 1ULL;
        }
    }

    std::uint64_t sync_epoch(std::uint64_t sgen,
                             const unsigned char* cur_app,
                             const unsigned char* cur_logic,
                             std::int32_t cur_logic_ver,
                             std::uint64_t ce,
                             std::uint64_t se) noexcept {
        if (generation == 0ULL ||
            session_gen != sgen ||
            app != cur_app ||
            logic != cur_logic ||
            logic_ver != cur_logic_ver ||
            cmd_epoch != ce ||
            sel_epoch != se) {
            session_gen = sgen;
            app = cur_app;
            logic = cur_logic;
            logic_ver = cur_logic_ver;
            cmd_epoch = ce;
            sel_epoch = se;
            clear();
        }
        return generation;
    }

    bool lookup(const UiDotKey& key, std::int64_t& out_val) const noexcept {
        if (generation == 0ULL) return false;
        const Slot& s = slots[hash_ui_dot_key(key) & kMask];
        if (s.generation == generation && s.key == key) {
            out_val = s.value;
            return true;
        }
        return false;
    }

    void store(const UiDotKey& key, std::int64_t value) noexcept {
        if (generation == 0ULL) return;
        Slot& s = slots[hash_ui_dot_key(key) & kMask];
        s.key = key;
        s.value = value;
        s.generation = generation;
    }
};

inline std::size_t hash_ai_dot_key(const unsigned char* obj,
                                   std::uint32_t flag) noexcept {
    std::uint64_t h = mix64(reinterpret_cast<std::uintptr_t>(obj));
    h = mix64(h ^ static_cast<std::uint64_t>(flag));
    return static_cast<std::size_t>(h);
}

// Per-worker 512-set 2-way FLS cache for 0x15422b0 inside UpdateAI epoch (role <= 2u, ep != 0).
struct AiDotCache {
    static constexpr std::size_t kSets = 512u;
    static constexpr std::size_t kMask = kSets - 1u;

    struct Slot {
        std::uint64_t epoch;
        const unsigned char* obj;
        std::int64_t value;
        std::uint32_t flag;
        std::uint8_t valid;
        std::uint8_t pad[3];
    };
    static_assert(sizeof(Slot) == 32u);

    Slot ways[kSets][2];
    std::uint8_t next_victim[kSets];

    bool lookup(std::uint64_t ep,
                const unsigned char* obj,
                std::uint32_t flag,
                std::int64_t& out_val) const noexcept {
        if (ep == 0ULL || !obj) return false;
        const std::size_t set = hash_ai_dot_key(obj, flag) & kMask;
        for (std::size_t w = 0; w < 2u; ++w) {
            const Slot& s = ways[set][w];
            if (s.valid && s.epoch == ep && s.obj == obj && s.flag == flag) {
                out_val = s.value;
                return true;
            }
        }
        return false;
    }

    void store(std::uint64_t ep,
               const unsigned char* obj,
               std::uint32_t flag,
               std::int64_t value) noexcept {
        if (ep == 0ULL || !obj) return;
        const std::size_t set = hash_ai_dot_key(obj, flag) & kMask;
        std::size_t target = 2u;
        for (std::size_t w = 0; w < 2u; ++w) {
            const Slot& s = ways[set][w];
            if (s.valid && s.epoch == ep && s.obj == obj && s.flag == flag) {
                target = w;
                break;
            }
            if (target == 2u && (!s.valid || s.epoch != ep)) target = w;
        }
        if (target == 2u) {
            target = next_victim[set] & 1u;
            next_victim[set] ^= 1u;
        }
        Slot& dst = ways[set][target];
        dst.epoch = ep;
        dst.obj = obj;
        dst.value = value;
        dst.flag = flag;
        dst.valid = 1u;
    }
};

struct WorkerCache {
    TravelCache travel;
    SpeedCache speed;
    UiDotCache ui_dot;
    AiDotCache ai_dot;
};

// Exact 0x50-byte GoodsMap layout built by 0x154b040 / 0x1541030 and freed by 0x1542329..0x1542367.
struct PdxArrayHdr {
    void* ptr = nullptr;
    std::int32_t cap = 0;
    std::int32_t len = 0;
    void* alloc = nullptr;
};
static_assert(sizeof(PdxArrayHdr) == 0x18u);

struct GoodsMap50 {
    void* vtbl = nullptr;      // +0x00
    PdxArrayHdr values{};      // +0x08..+0x1f
    std::uint64_t bitmap[2]{}; // +0x20..+0x2f
    PdxArrayHdr bd{};          // +0x30..+0x47
    std::uint32_t zero = 0u;   // +0x48..+0x4b
    std::uint32_t pad = 0u;    // +0x4c..+0x4f
};
static_assert(sizeof(GoodsMap50) == 0x50u);
static_assert(offsetof(GoodsMap50, values) == 0x08u);
static_assert(offsetof(GoodsMap50, bitmap) == 0x20u);
static_assert(offsetof(GoodsMap50, bd) == 0x30u);
static_assert(offsetof(GoodsMap50, zero) == 0x48u);

// Exact bit-for-bit replica of 0x15424b0..0x1542535 fixed-point multiply by 100000^-1.
// Uses signed x64 imul 0x29f16b11c6d1e109; sar rdx, 14; add rdx, (rdx >> 63) and
// matches the 0x15424ea..0x15424f1 max/min swap overflow split-multiply path.
inline std::int64_t dot_trunc_div_100k(std::int64_t x) noexcept {
    constexpr std::int64_t kMagic = 0x29f16b11c6d1e109LL;
    const __int128 prod = static_cast<__int128>(x) * static_cast<__int128>(kMagic);
    std::int64_t hi = static_cast<std::int64_t>(static_cast<unsigned __int128>(prod) >> 64) >> 14;
    hi += static_cast<std::int64_t>(static_cast<std::uint64_t>(hi) >> 63);
    return hi;
}

inline std::int64_t dot_mul_100k(std::int64_t lhs, std::int64_t rhs) noexcept {
    constexpr std::uint64_t kBias = 0xb504f333ULL;
    constexpr std::uint64_t kLim = 0x16a09e666ULL;
    const std::uint64_t ul = static_cast<std::uint64_t>(lhs);
    const std::uint64_t ur = static_cast<std::uint64_t>(rhs);
    if (ul + kBias <= kLim && ur + kBias <= kLim) {
        return dot_trunc_div_100k(static_cast<std::int64_t>(ur * ul));
    }
    // 0x15424e7..0x1542532: r9 = max(lhs, rhs), r11 = min(lhs, rhs).
    std::int64_t hi_arg = (lhs < rhs) ? rhs : lhs;
    std::int64_t lo_arg = (lhs > rhs) ? rhs : lhs;
    const std::int64_t q = dot_trunc_div_100k(hi_arg);
    const std::uint64_t q_scaled = static_cast<std::uint64_t>(q) * 100000ULL;
    const std::int64_t rem = static_cast<std::int64_t>(static_cast<std::uint64_t>(hi_arg) - q_scaled);
    const std::int64_t term1 = dot_trunc_div_100k(
        static_cast<std::int64_t>(static_cast<std::uint64_t>(rem) * static_cast<std::uint64_t>(lo_arg)));
    const std::uint64_t term2 = static_cast<std::uint64_t>(q) * static_cast<std::uint64_t>(lo_arg);
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(term1) + term2);
}

inline bool compute_dot_product_stack(const std::int64_t (&vals)[kMaxFastGoods],
                                      const std::uint64_t (&bm)[2],
                                      const unsigned char* goods_mgr,
                                      std::int64_t& out_sum) noexcept {
    out_sum = 0;
    if ((bm[0] | bm[1]) == 0ULL) return true;
    if (!goods_mgr) return false;
    std::int32_t flag = 0;
    std::int32_t goods_count = 0;
    const unsigned char* const* goods_arr = nullptr;
    std::memcpy(&flag, goods_mgr + kGoodsMgrFlagOff, sizeof(flag));
    std::memcpy(&goods_count, goods_mgr + kGoodsMgrCountOff, sizeof(goods_count));
    std::memcpy(&goods_arr, goods_mgr + kGoodsMgrArrOff, sizeof(goods_arr));
    if (flag != 0 || !goods_arr || goods_count <= 0 ||
        static_cast<std::size_t>(goods_count) > kMaxFastGoods) {
        return false;
    }

    std::uint64_t acc = 0ULL;
    for (std::size_t w = 0; w < 2u; ++w) {
        std::uint64_t word = bm[w];
        while (word != 0ULL) {
            const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
            word &= (word - 1ULL);
            const std::size_t idx = w * 64u + bit;
            if (idx >= static_cast<std::size_t>(goods_count)) return false;
            const unsigned char* good = goods_arr[idx];
            if (!good) return false;
            std::int64_t weight = 0;
            std::memcpy(&weight, good + kGoodDotWeightOff, sizeof(weight));
            const std::int64_t prod = dot_mul_100k(weight, vals[idx]);
            acc += static_cast<std::uint64_t>(prod);
        }
    }
    out_sum = static_cast<std::int64_t>(acc);
    return true;
}

inline bool compute_dot_product_fast(const GoodsMap50& map,
                                     const unsigned char* goods_mgr,
                                     std::int64_t& out_sum) noexcept {
    out_sum = 0;
    if ((map.bitmap[0] | map.bitmap[1]) == 0ULL) return true;
    if (!goods_mgr || !map.values.ptr || map.values.len <= 0) return false;
    std::int32_t flag = 0;
    std::int32_t goods_count = 0;
    const unsigned char* const* goods_arr = nullptr;
    std::memcpy(&flag, goods_mgr + kGoodsMgrFlagOff, sizeof(flag));
    std::memcpy(&goods_count, goods_mgr + kGoodsMgrCountOff, sizeof(goods_count));
    std::memcpy(&goods_arr, goods_mgr + kGoodsMgrArrOff, sizeof(goods_arr));
    if (flag != 0 || !goods_arr || goods_count <= 0 ||
        static_cast<std::size_t>(goods_count) > kMaxFastGoods) {
        return false;
    }

    const auto* vals = static_cast<const std::int64_t*>(map.values.ptr);
    std::uint64_t acc = 0ULL;
    for (std::size_t w = 0; w < 2u; ++w) {
        std::uint64_t word = map.bitmap[w];
        while (word != 0ULL) {
            const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
            word &= (word - 1ULL);
            const std::size_t idx = w * 64u + bit;
            if (idx >= static_cast<std::size_t>(goods_count) ||
                idx >= static_cast<std::size_t>(map.values.len)) {
                return false;
            }
            const unsigned char* good = goods_arr[idx];
            if (!good) return false;
            std::int64_t weight = 0;
            std::memcpy(&weight, good + kGoodDotWeightOff, sizeof(weight));
            const std::int64_t prod = dot_mul_100k(weight, vals[idx]);
            acc += static_cast<std::uint64_t>(prod);
        }
    }
    out_sum = static_cast<std::int64_t>(acc);
    return true;
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned travel_hook, unsigned speed_hook, unsigned dot_hook,
                                  unsigned shadow, unsigned dot_shadow,
                                  unsigned tripped, unsigned dot_tripped,
                                  std::uint32_t diff_mask
#ifdef V3_PROFILE
                                  , unsigned long long tr_in_ep, unsigned long long tr_out_ep,
                                  unsigned long long tr_hits, unsigned long long tr_misses,
                                  unsigned long long tr_r9, unsigned long long tr_extra,
                                  unsigned long long sp_in_ep, unsigned long long sp_out_ep,
                                  unsigned long long sp_hits, unsigned long long sp_misses,
                                  unsigned long long sp_tip, unsigned long long sp_bt,
                                  unsigned long long dot_b1_calls, double dot_b1_ms,
                                  unsigned long long dot_b2_calls, double dot_b2_ms,
                                  unsigned long long dot_zero, unsigned long long dot_fb,
                                  unsigned long long ui_dot_hit = 0ULL,
                                  unsigned long long ai_dot_hit = 0ULL
#endif
                                  ) noexcept {
    if (!buf || !cap) return 0;
#ifdef V3_PROFILE
    const int n = std::snprintf(
        buf, cap,
        "[ai_a39_fast] hook=%u%u%u shadow=%u%u tripped=%u%u diff=0x%x "
        "tr_in=%llu tr_out=%llu tr_hit=%llu tr_miss=%llu tr_r9=%llu tr_ext=%llu "
        "sp_in=%llu sp_out=%llu sp_hit=%llu sp_miss=%llu sp_tip=%llu sp_bt=%llu "
        "dot_b1=%llu/%.3fms dot_b2=%llu/%.3fms dot_zero=%llu dot_fb=%llu "
        "ui_dot_hit=%llu ai_dot_hit=%llu\n",
        travel_hook, speed_hook, dot_hook, shadow, dot_shadow,
        tripped, dot_tripped, diff_mask,
        tr_in_ep, tr_out_ep, tr_hits, tr_misses, tr_r9, tr_extra,
        sp_in_ep, sp_out_ep, sp_hits, sp_misses, sp_tip, sp_bt,
        dot_b1_calls, dot_b1_ms, dot_b2_calls, dot_b2_ms, dot_zero, dot_fb,
        ui_dot_hit, ai_dot_hit);
#else
    const int n = std::snprintf(
        buf, cap,
        "[ai_a39_fast] hook=%u%u%u shadow=%u%u tripped=%u%u diff=0x%x\n",
        travel_hook, speed_hook, dot_hook, shadow, dot_shadow,
        tripped, dot_tripped, diff_mask);
#endif
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

// Pass allow_1535440_hook=false / allow_15422b0_hook=false when wall_profile owns those RVAs.
// Always returns true (fail-closed graceful degradation).
bool prepare(unsigned char* base, bool enable,
             bool allow_1535440_hook = true,
             bool allow_15422b0_hook = true) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::ai_a39_fast
