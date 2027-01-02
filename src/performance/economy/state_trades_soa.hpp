#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../scheduling/mp_state.hpp"

namespace v3::state_trades_soa {

// Victoria 3 1.15.3 RVAs & verified offsets (base 0x140000000).
constexpr std::uintptr_t kRvaUpdateCapAndUsed = 0xdd7670u;
constexpr std::uintptr_t kRvaCalcTradeUsed = 0xdd5b80u;
constexpr std::uintptr_t kRvaBatch1CapCall = 0xdd70d1u;
constexpr std::uintptr_t kRvaSerialCapCall = 0xda600bu;
constexpr std::uintptr_t kRetSerialCapSite = 0xda6010u;
constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;

// Phase 2: 0xda5940 (pack 8 GoodsMaps) + 0x8a2ce0 (destroy 8 GoodsMaps) FLS pool.
constexpr std::uintptr_t kRvaPackMaps = 0xda5940u;
constexpr std::uintptr_t kRvaPackCallSite = 0xda5b4bu;
constexpr std::uintptr_t kRetPackMapsSite = 0xda5b50u;
constexpr std::uintptr_t kRvaParallelPackCallSite = 0xde1acbu;
constexpr std::uintptr_t kRetParallelPackMapsSite = 0xde1ad0u;
constexpr std::uintptr_t kRvaInit8Maps = 0x8a2b40u;
constexpr std::uintptr_t kRvaDestroy8Maps = 0x8a2ce0u;
constexpr std::uintptr_t kRvaDestroyCallSite = 0xda6033u;
constexpr std::uintptr_t kRetDestroyMapsSite = 0xda6038u;
constexpr std::uintptr_t kRvaParallelDestroyCallSite = 0xde1b8au;
constexpr std::uintptr_t kRetParallelDestroyMapsSite = 0xde1b8fu;
constexpr std::uintptr_t kRvaCopyMap = 0x91b6e0u;
constexpr std::uintptr_t kRvaSubAssignMap = 0x148b170u;

constexpr std::size_t kGoodsMapSize = 0x50u;
constexpr std::size_t kPackedMapCount = 8u;
constexpr std::size_t kPackedMapsSize = kGoodsMapSize * kPackedMapCount; // 0x280
constexpr std::size_t kMaxPackFrames = 4u;

constexpr std::size_t kSub1DataOff = 0x08u;
constexpr std::size_t kSub1CapOff = 0x10u;
constexpr std::size_t kSub1LenOff = 0x14u;
constexpr std::size_t kSub1AllocOff = 0x18u;
constexpr std::size_t kSub1ElemSize = 8u;
constexpr std::size_t kBitmapOff = 0x20u;
constexpr std::size_t kBitmapSize = 16u;
constexpr std::size_t kArrDataOff = 0x30u;
constexpr std::size_t kArrCapOff = 0x38u;
constexpr std::size_t kArrLenOff = 0x3cu;
constexpr std::size_t kArrAllocOff = 0x40u;
constexpr std::size_t kArrElemSize = 32u;
constexpr std::size_t kScalarU32Off = 0x48u;

constexpr std::size_t kStateTradeCapOff = 0x1dd0u;
constexpr std::size_t kStateTradeUsedOff = 0x1dd4u;
constexpr std::size_t kStateTradeValsOff = 0x1e08u;
constexpr std::size_t kStateTradeBitsOff = 0x1e20u;

// Phase 3: 0xda4370 (single-good eval, 6 output qwords) + 0xda5a40 (serial commit dirty tracking).
constexpr std::uintptr_t kRvaEvalSingleGood = 0xda4370u;
constexpr std::uintptr_t kRvaEvalCallDa5b6d = 0xda5b6du;
constexpr std::uintptr_t kRetEvalDa5b72 = 0xda5b72u;
constexpr std::uintptr_t kRvaEvalCallDa5b86 = 0xda5b86u;
constexpr std::uintptr_t kRetEvalDa5b8b = 0xda5b8bu;
constexpr std::uintptr_t kRvaEvalCallDd65cb = 0xdd65cbu;
constexpr std::uintptr_t kRetEvalDd65d0 = 0xdd65d0u;
constexpr std::uintptr_t kRvaEvalCallDd6c4c = 0xdd6c4cu;
constexpr std::uintptr_t kRetEvalDd6c51 = 0xdd6c51u;
constexpr std::uintptr_t kRvaCommitTrade = 0xda5a40u;
constexpr std::uintptr_t kRvaCommitCallSite = 0xde169bu;
constexpr std::uintptr_t kRvaSelectIncr = 0xdd6a30u;

constexpr std::size_t kGoodIdOff = 0x10u;
constexpr std::size_t kCandGoodOff = 0x00u;
constexpr std::size_t kCandIsImportOff = 0x08u;
constexpr std::size_t kCandF10Off = 0x10u;
constexpr std::size_t kCandF18Off = 0x18u;
constexpr std::size_t kCandF20Off = 0x20u;
constexpr std::size_t kCandStateIdOff = 0x28u;
constexpr std::size_t kCandModeFlagOff = 0x2cu;
constexpr std::size_t kCandF30Off = 0x30u;
constexpr std::size_t kCandF38Off = 0x38u;
constexpr std::size_t kCandF40Off = 0x40u;
constexpr std::size_t kRecStateIdOff = 0x08u;
constexpr std::size_t kRecMktIdOff = 0x0cu;
constexpr std::size_t kRecInCandOff = 0xb0u;
constexpr std::size_t kRecOutCandOff = 0xf8u;

// Verified 24-byte signatures and exact call sites for Victoria 3 1.15.3.
inline constexpr char kSigDd7670[] =
    "\x40\x53\x48\x83\xec\x20\x45\x33\xc0\x33\xd2\x48\x8b\xd9\xe8\x9d\xdc\xff\xff\x33\xd2\x89\x83\xd0";
inline constexpr char kSigDd5b80[] =
    "\x48\x8b\xc4\x48\x89\x50\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\xf8\xfe";
inline constexpr char kSigBatch1CapCall[] =
    "\xe8\x4a\xe2\xff\xff\x89\x86\xd0\x1d\x00\x00";
inline constexpr char kSigSerialCapCall[] =
    "\xe8\x60\x16\x03\x00";
inline constexpr char kSigDa5940[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x48\x89\x54\x24\x10\x57\x41\x56\x41";
inline constexpr char kSigPackCallSite[] =
    "\xe8\xf0\xfd\xff\xff";
inline constexpr char kSigParallelPackCallSite[] =
    "\xe8\x70\x3e\xfc\xff";
inline constexpr char kSig8a2b40[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8d\x35\x5f\xb0\xe0";
inline constexpr char kSig8a2ce0[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\x91\x60\x02\x00\x00\x33\xff\x48\x8b\xd9\x48\x85";
inline constexpr char kSigDestroyCallSite[] =
    "\xe8\xa8\xcc\xaf\xff";
inline constexpr char kSigParallelDestroyCallSite[] =
    "\xe8\x51\x11\xac\xff";
inline constexpr char kSig91b6e0[] =
    "\x40\x53\x55\x56\x48\x83\xec\x20\x48\x8b\xea\x48\x8b\xf1\x48\x83\xc2\x08\x48\x83\xc1\x08\xe8\xd5";
inline constexpr char kSig148b170[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83";
inline constexpr char kSigDa4370[] =
    "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\x80\x00\x00\x00\x4c";
inline constexpr char kSigEvalCallDa5b6d[] = "\xe8\xfe\xe7\xff\xff";
inline constexpr char kSigEvalCallDa5b86[] = "\xe8\xe5\xe7\xff\xff";
inline constexpr char kSigEvalCallDd65cb[] = "\xe8\xa0\xdd\xfc\xff";
inline constexpr char kSigEvalCallDd6c4c[] = "\xe8\x1f\xd7\xfc\xff";
inline constexpr char kSigDa5a40[] =
    "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x53\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\xe8\x02";
inline constexpr char kSigCommitCallSite[] = "\xe8\xa0\x43\xfc\xff";
inline constexpr char kSigDd6a30[] =
    "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xe1\x48\x81\xec\x98\x00";

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline bool gate_dd7670(bool enabled,
                        bool tripped,
                        std::uint8_t mp_flag,
                        std::uintptr_t ret_rva,
                        const unsigned char* state) noexcept {
    return enabled && !tripped && mp_flag <= 2u &&
           ret_rva == kRetSerialCapSite && state != nullptr;
}

inline bool is_pack_ret_site(std::uintptr_t ret_rva) noexcept {
    return ret_rva == kRetPackMapsSite || ret_rva == kRetParallelPackMapsSite;
}

inline bool gate_da5940(bool pack_enabled,
                        bool tripped,
                        std::uint8_t mp_flag,
                        std::uintptr_t ret_rva,
                        const unsigned char* self,
                        const unsigned char* out,
                        const void* arg3_r8,
                        const void* arg4_r9,
                        const void* arg5,
                        const void* arg6,
                        const void* arg7,
                        const void* arg8) noexcept {
    return pack_enabled && !tripped && mp_flag <= 2u &&
           is_pack_ret_site(ret_rva) &&
           self != nullptr && out != nullptr &&
           arg3_r8 != nullptr && arg4_r9 != nullptr &&
           arg5 != nullptr && arg6 != nullptr &&
           arg7 != nullptr && arg8 != nullptr;
}

// Exact replica of 0xdd5b80(state, 0) return value (0xdd5bc0..0xdd5c95, 0xdd617b).
// Reads uint64_t bits[2] at state+0x1e20 and const int64_t* vals at state+0x1e08.
// Uses wrapping two's-complement abs and signed 64x64->128 multiply by 0x29f16b11c6d1e109
// to match x64 `imul r8; sar rdx, 14; add r12, (rdx >> 63)` for every 64-bit bit pattern.
inline bool compute_dd5b80_zero_rdx(const unsigned char* state, std::int32_t& out_used) noexcept {
    out_used = 0;
    if (!state) return false;
    std::uint64_t bits[2]{};
    std::memcpy(bits, state + kStateTradeBitsOff, sizeof(bits));
    if ((bits[0] | bits[1]) == 0ULL) {
        out_used = 0;
        return true;
    }
    const std::int64_t* vals = nullptr;
    std::memcpy(&vals, state + kStateTradeValsOff, sizeof(vals));
    if (!vals) return false;

    std::uint64_t sum = 0ULL;
    for (std::size_t w = 0; w < 2u; ++w) {
        std::uint64_t word = bits[w];
        while (word != 0ULL) {
            const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
            word &= (word - 1ULL);
            const std::size_t idx = w * 64u + bit;
            std::uint64_t raw = static_cast<std::uint64_t>(vals[idx]);
            if ((raw >> 63) != 0ULL) raw = 0ULL - raw;
            sum += raw;
        }
    }

    constexpr std::int64_t kMagic = 0x29f16b11c6d1e109LL;
    const __int128 prod = static_cast<__int128>(static_cast<std::int64_t>(sum)) *
                          static_cast<__int128>(kMagic);
    std::int64_t q = static_cast<std::int64_t>(static_cast<unsigned __int128>(prod) >> 64) >> 14;
    q += static_cast<std::int64_t>(static_cast<std::uint64_t>(q) >> 63);
    out_used = static_cast<std::int32_t>(static_cast<std::uint32_t>(q));
    return true;
}

inline constexpr std::uint32_t kDiffCap = 1u << 0;
inline constexpr std::uint32_t kDiffUsed = 1u << 1;
inline constexpr std::uint32_t kDiffPackMaps = 1u << 2;
inline constexpr std::uint32_t kDiffEval6 = 1u << 3;

// All 6 output qwords written by 0xda4370 (verified on Victoria 3 1.15.3 PE):
//   +0x10 (0xda4650), +0x18 (0xda4650), +0x20 (0xda48f0),
//   +0x30 (0xda4030), +0x38 (0xda4370), +0x40 (0xda4370 volume).
struct CachedEval6 {
    std::int64_t f10 = 0;
    std::int64_t f18 = 0;
    std::int64_t f20 = 0;
    std::int64_t f30 = 0;
    std::int64_t f38 = 0;
    std::int64_t f40 = 0;
};

inline CachedEval6 read_cand_eval6(const unsigned char* cand) noexcept {
    CachedEval6 v{};
    std::memcpy(&v.f10, cand + kCandF10Off, sizeof(v.f10));
    std::memcpy(&v.f18, cand + kCandF18Off, sizeof(v.f18));
    std::memcpy(&v.f20, cand + kCandF20Off, sizeof(v.f20));
    std::memcpy(&v.f30, cand + kCandF30Off, sizeof(v.f30));
    std::memcpy(&v.f38, cand + kCandF38Off, sizeof(v.f38));
    std::memcpy(&v.f40, cand + kCandF40Off, sizeof(v.f40));
    return v;
}

inline void write_cand_eval6(unsigned char* cand, const CachedEval6& v) noexcept {
    std::memcpy(cand + kCandF10Off, &v.f10, sizeof(v.f10));
    std::memcpy(cand + kCandF18Off, &v.f18, sizeof(v.f18));
    std::memcpy(cand + kCandF20Off, &v.f20, sizeof(v.f20));
    std::memcpy(cand + kCandF30Off, &v.f30, sizeof(v.f30));
    std::memcpy(cand + kCandF38Off, &v.f38, sizeof(v.f38));
    std::memcpy(cand + kCandF40Off, &v.f40, sizeof(v.f40));
}

inline bool eval6_equal(const CachedEval6& a, const CachedEval6& b) noexcept {
    return a.f10 == b.f10 && a.f18 == b.f18 && a.f20 == b.f20 &&
           a.f30 == b.f30 && a.f38 == b.f38 && a.f40 == b.f40;
}

inline bool is_eval_ret_site(std::uintptr_t ret_rva) noexcept {
    return ret_rva == kRetEvalDa5b72 || ret_rva == kRetEvalDa5b8b ||
           ret_rva == kRetEvalDd65d0 || ret_rva == kRetEvalDd6c51;
}

// After observing multiplayer, only a fresh batch 1 can arm reuse again.
class DirtyPhase {
    enum State : std::uint8_t { inactive, armed, evaluating };
    std::atomic<State> state{inactive};

public:
    void begin(std::uint8_t role) noexcept {
        state.store(role == 0u ? armed : inactive, std::memory_order_release);
    }
    void enter(std::uint8_t role) noexcept {
        if (role != 0u) return end();
        if (state.load(std::memory_order_acquire) != armed) return;
        State expected = armed;
        state.compare_exchange_strong(expected, evaluating, std::memory_order_acq_rel);
    }
    bool active(std::uint8_t role) noexcept {
        const State current = state.load(std::memory_order_acquire);
        if (role != 0u && current != inactive) end();
        return role == 0u && current == evaluating;
    }
    void end() noexcept {
        state.store(inactive, std::memory_order_release);
    }
};

inline bool gate_da4370(bool enabled,
                        bool tripped,
                        bool phase_active,
                        std::uint8_t mp_flag,
                        std::uintptr_t ret_rva,
                        const unsigned char* cand,
                        const unsigned char* maps,
                        std::int32_t& out_good_id,
                        std::uint8_t& out_is_import,
                        std::uint32_t& out_state_id,
                        std::uint32_t& out_mode_flag) noexcept {
    if (!enabled || tripped || !phase_active || mp_flag != 0u ||
        !is_eval_ret_site(ret_rva) || !cand || !maps) {
        return false;
    }
    const unsigned char* good = nullptr;
    std::memcpy(&good, cand + kCandGoodOff, sizeof(good));
    if (!good) return false;
    std::int32_t gid = -1;
    std::memcpy(&gid, good + kGoodIdOff, sizeof(gid));
    if (gid < 0 || gid >= 128) return false;
    const std::uint8_t is_import = cand[kCandIsImportOff];
    if (is_import > 1u) return false;
    std::uint32_t sid = UINT32_MAX;
    std::uint32_t mode_flag = 0u;
    std::memcpy(&sid, cand + kCandStateIdOff, sizeof(sid));
    std::memcpy(&mode_flag, cand + kCandModeFlagOff, sizeof(mode_flag));
    if (sid == UINT32_MAX) return false;
    out_good_id = gid;
    out_is_import = is_import;
    out_state_id = sid;
    out_mode_flag = mode_flag;
    return true;
}

inline std::int32_t read_cand_good_id(const unsigned char* cand) noexcept {
    if (!cand) return -1;
    const unsigned char* good = nullptr;
    std::memcpy(&good, cand + kCandGoodOff, sizeof(good));
    if (!good) return -1;
    std::int32_t gid = -1;
    std::memcpy(&gid, good + kGoodIdOff, sizeof(gid));
    return (gid >= 0 && gid < 128) ? gid : -1;
}

inline std::uint32_t compare_cap_used(std::int32_t fast_cap, std::int32_t fast_used,
                                      std::int32_t ref_cap, std::int32_t ref_used) noexcept {
    std::uint32_t mask = 0u;
    if (fast_cap != ref_cap) mask |= kDiffCap;
    if (fast_used != ref_used) mask |= kDiffUsed;
    return mask;
}

// ---------------------------------------------------------------------------
// Phase 2: FLS zero-heap-alloc 8-GoodsMap pool helpers (0xda5940 / 0x8a2ce0)
// ---------------------------------------------------------------------------

inline void clear_packed_dynamic_segments(unsigned char* maps) noexcept {
    if (!maps) return;
    for (std::size_t i = 0; i < kPackedMapCount; ++i) {
        unsigned char* s = maps + i * kGoodsMapSize;
        // Preserve +0x00 vptr, +0x18 sub1_alloc*, +0x40 arr_alloc* to match native 0x8a2ce0.
        std::memset(s + kSub1DataOff, 0, 16u);
        std::memset(s + kArrDataOff, 0, 16u);
    }
}

inline bool compare_array_segment(const unsigned char* sa,
                                  const unsigned char* sb,
                                  std::size_t data_off,
                                  std::size_t len_off,
                                  std::size_t elem_size) noexcept {
    std::int32_t len_a = 0;
    std::int32_t len_b = 0;
    std::memcpy(&len_a, sa + len_off, sizeof(len_a));
    std::memcpy(&len_b, sb + len_off, sizeof(len_b));
    if (len_a < 0 || len_b < 0 || len_a != len_b) return false;
    if (len_a == 0) return true;
    const void* ptr_a = nullptr;
    const void* ptr_b = nullptr;
    std::memcpy(&ptr_a, sa + data_off, sizeof(ptr_a));
    std::memcpy(&ptr_b, sb + data_off, sizeof(ptr_b));
    if (!ptr_a || !ptr_b) return false;
    return std::memcmp(ptr_a, ptr_b, static_cast<std::size_t>(len_a) * elem_size) == 0;
}

inline bool compare_packed_8maps(const unsigned char* a, const unsigned char* b) noexcept {
    if (!a || !b) return false;
    for (std::size_t i = 0; i < kPackedMapCount; ++i) {
        const unsigned char* sa = a + i * kGoodsMapSize;
        const unsigned char* sb = b + i * kGoodsMapSize;
        if (std::memcmp(sa + kBitmapOff, sb + kBitmapOff, kBitmapSize) != 0) return false;
        if (std::memcmp(sa + kScalarU32Off, sb + kScalarU32Off, sizeof(std::uint32_t)) != 0) return false;
        if (!compare_array_segment(sa, sb, kSub1DataOff, kSub1LenOff, kSub1ElemSize)) return false;
        if (!compare_array_segment(sa, sb, kArrDataOff, kArrLenOff, kArrElemSize)) return false;
    }
    return true;
}

struct PackFrame {
    alignas(16) unsigned char buf[kPackedMapsSize]{};
    unsigned char* active_out = nullptr;
    bool inited = false;
    bool published = false;

    void publish() noexcept {
        std::memcpy(active_out, buf, kPackedMapsSize);
        published = true;
    }
};

struct PackFramePool {
    PackFrame frames[kMaxPackFrames]{};

    // A new pack at the same stack depth can reuse out without crossing the SP watermark.
    // Never call native 0x8a2ce0 on stale slots to avoid double-free on corrupted/reused pointers.
    void reap_stale(std::uintptr_t cur_sp, unsigned char* out) noexcept {
        for (auto& f : frames) {
            if (f.active_out != nullptr &&
                (f.active_out == out || reinterpret_cast<std::uintptr_t>(f.active_out) < cur_sp)) {
                f = {};
            }
        }
    }

    PackFrame* acquire_free(std::uintptr_t cur_sp, unsigned char* out) noexcept {
        reap_stale(cur_sp, out);
        for (auto& f : frames) {
            if (f.active_out != nullptr) continue;
            // Reserve before native callbacks can reenter. Only publish transfers ownership.
            f.active_out = out;
            return &f;
        }
        return nullptr;
    }

    bool try_release(unsigned char* maps) noexcept {
        if (!maps) return false;
        for (auto& f : frames) {
            if (f.active_out == maps && f.published) {
                std::memcpy(f.buf, maps, kPackedMapsSize);
                clear_packed_dynamic_segments(maps);
                f.active_out = nullptr;
                f.published = false;
                return true;
            }
        }
        return false;
    }

    template <typename InitFn, typename CopyFn, typename SubAssignFn>
    void fill_frame(PackFrame& f,
                    const unsigned char* self,
                    const void* arg3_r8,
                    const void* arg4_r9,
                    const void* arg5,
                    const void* arg6,
                    const void* arg7,
                    const void* arg8,
                    InitFn&& init_fn,
                    CopyFn&& copy_fn,
                    SubAssignFn&& sub_assign_fn) {
        if (!f.inited) {
            init_fn(f.buf);
            f.inited = true;
        }
        // Exact 0xda5940 slot mapping verified from 0xda5981..0xda5a1d.
        copy_fn(f.buf + 0x000u, self + 0x60u);
        copy_fn(f.buf + 0x050u, self + 0x10u);
        copy_fn(f.buf + 0x0a0u, arg4_r9);
        copy_fn(f.buf + 0x0f0u, arg3_r8);
        copy_fn(f.buf + 0x140u, arg5);
        copy_fn(f.buf + 0x190u, arg6);
        copy_fn(f.buf + 0x1e0u, arg8);
        copy_fn(f.buf + 0x230u, arg7);
        sub_assign_fn(f.buf + 0x0a0u, self + 0x10u);
        sub_assign_fn(f.buf + 0x0f0u, self + 0x60u);
    }
};

// ---------------------------------------------------------------------------
// Submodule B: Project Alice-style task-local Shadow SoA + 3D dirty cache
// for deterministic (state_id, good_id, is_import) -> profit reuse (<=128 goods).
// Zero static BSS; caller allocates and calls reset() per UpdateStateTrades round.
// ---------------------------------------------------------------------------

struct MktAllowedMask {
    std::uint64_t lo = 0ULL;
    std::uint64_t hi = 0ULL;

    void clear() noexcept { lo = hi = 0ULL; }
    void fill_all() noexcept { lo = hi = ~0ULL; }
    void set(std::uint16_t good_id, bool allowed) noexcept {
        if (good_id >= 128u) return;
        std::uint64_t& w = (good_id < 64u) ? lo : hi;
        const std::uint64_t bit = 1ULL << (good_id & 63u);
        if (allowed) w |= bit;
        else w &= ~bit;
    }
    bool test(std::uint16_t good_id) const noexcept {
        if (good_id >= 128u) return false;
        const std::uint64_t w = (good_id < 64u) ? lo : hi;
        return (w & (1ULL << (good_id & 63u))) != 0ULL;
    }
};

// Converts market+0x2550 blocked Good* list into an O(1) 128-bit allowed bitmask.
// Returns false (fail-closed) if any entry is null or has good_id outside [0, 127].
inline bool build_market_blocked_mask(const unsigned char* const* blocked_goods,
                                      std::int32_t count,
                                      MktAllowedMask& out_allowed) noexcept {
    out_allowed.fill_all();
    if (count <= 0) return true;
    if (!blocked_goods) return false;
    for (std::int32_t i = 0; i < count; ++i) {
        const unsigned char* g = blocked_goods[i];
        if (!g) return false;
        std::int32_t gid = -1;
        std::memcpy(&gid, g + kGoodIdOff, sizeof(gid));
        if (gid < 0 || gid >= 128) return false;
        out_allowed.set(static_cast<std::uint16_t>(gid), false);
    }
    return true;
}

class StateTradesSoaCache {
public:
    static constexpr std::size_t kMaxGoods = 128u;
    static constexpr std::size_t kDefaultProfitSlots = 4096u;
    static constexpr std::size_t kMaxProfitSlots = 65536u;
    static constexpr std::size_t kMaxMarkets = 1024u;
    static constexpr std::size_t kMaxStates = 16384u;

    struct Entry {
        std::uint64_t epoch = 0;
        std::uint32_t state_id = 0;
        std::uint32_t mkt_idx = 0;
        std::uint32_t mode_flag = 0;
        std::uint32_t world_ver = 0;
        std::uint32_t mkt_ver = 0;
        std::uint32_t state_ver = 0;
        std::uint16_t good_id = 0;
        std::uint8_t is_import = 0;
        std::uint8_t valid = 0;
        CachedEval6 eval{};
    };

    explicit StateTradesSoaCache(std::size_t slot_count = kDefaultProfitSlots) {
        if (slot_count < 16u || slot_count > kMaxProfitSlots || (slot_count & (slot_count - 1u)) != 0u) {
            slot_count = kDefaultProfitSlots;
        }
        slot_mask_ = slot_count - 1u;
        entries_.resize(slot_count);
    }

    bool reset(std::size_t market_count, std::size_t state_count) noexcept {
        if (market_count > kMaxMarkets || state_count > kMaxStates) {
            active_ = false;
            return false;
        }
        try {
            market_count_ = market_count;
            state_count_ = state_count;
            world_good_ver_.fill(1u);
            mkt_allowed_.resize(market_count);
            for (auto& m : mkt_allowed_) m.clear();
            mkt_good_ver_.assign(market_count * kMaxGoods, 1u);
            state_ver_.assign(state_count, 1u);
            if (++epoch_ == 0ULL) {
                epoch_ = 1ULL;
                for (auto& e : entries_) e.valid = 0u;
            }
            active_ = true;
            return true;
        } catch (...) {
            active_ = false;
            return false;
        }
    }

    void set_market_allowed(std::size_t mkt_idx, std::uint16_t good_id, bool allowed) noexcept {
        if (!active_ || mkt_idx >= market_count_ || good_id >= kMaxGoods) return;
        mkt_allowed_[mkt_idx].set(good_id, allowed);
    }

    bool is_market_allowed(std::size_t mkt_idx, std::uint16_t good_id) const noexcept {
        if (!active_ || mkt_idx >= market_count_ || good_id >= kMaxGoods) return false;
        return mkt_allowed_[mkt_idx].test(good_id);
    }

    void mark_world_good_dirty(std::uint16_t good_id) noexcept {
        if (!active_ || good_id >= kMaxGoods) return;
        bump_version(world_good_ver_[good_id]);
        ++invalidations_;
    }

    void mark_market_good_dirty(std::size_t mkt_idx, std::uint16_t good_id) noexcept {
        if (!active_ || mkt_idx >= market_count_ || good_id >= kMaxGoods) return;
        bump_version(mkt_good_ver_[mkt_idx * kMaxGoods + good_id]);
        ++invalidations_;
    }

    // Per-state invalidation covers PopNeed cross-good substitution inside state_id
    // (0x1043ce0 -> 0x10434d0 reads rec+0x60 for all substitute goods in the same state).
    void mark_state_dirty(std::size_t state_idx) noexcept {
        if (!active_ || state_idx >= state_count_) return;
        bump_version(state_ver_[state_idx]);
        ++invalidations_;
    }

    bool lookup(std::size_t state_idx,
                std::uint32_t state_id,
                std::size_t mkt_idx,
                std::uint16_t good_id,
                std::uint8_t is_import,
                CachedEval6& out_eval,
                std::uint32_t mode_flag = 1u) noexcept {
        if (!active_ || state_idx >= state_count_ || mkt_idx >= market_count_ ||
            good_id >= kMaxGoods || is_import > 1u) {
            ++misses_;
            return false;
        }
        const Entry& e = entries_[hash_key(state_id, good_id, is_import, mode_flag) & slot_mask_];
        if (e.valid &&
            e.epoch == epoch_ &&
            e.state_id == state_id &&
            e.mkt_idx == static_cast<std::uint32_t>(mkt_idx) &&
            e.mode_flag == mode_flag &&
            e.good_id == good_id &&
            e.is_import == is_import &&
            e.world_ver == world_good_ver_[good_id] &&
            e.mkt_ver == mkt_good_ver_[mkt_idx * kMaxGoods + good_id] &&
            e.state_ver == state_ver_[state_idx]) {
            out_eval = e.eval;
            ++hits_;
            return true;
        }
        ++misses_;
        return false;
    }

    bool store(std::size_t state_idx,
               std::uint32_t state_id,
               std::size_t mkt_idx,
               std::uint16_t good_id,
               std::uint8_t is_import,
               const CachedEval6& eval,
               std::uint32_t mode_flag = 1u) noexcept {
        if (!active_ || state_idx >= state_count_ || mkt_idx >= market_count_ ||
            good_id >= kMaxGoods || is_import > 1u) {
            return false;
        }
        // Preserve 0xda4370's cold lazy-init branch (0xda443d) whenever volume <= 0.
        if (eval.f40 <= 0) {
            ++cold_skips_;
            return false;
        }
        Entry& e = entries_[hash_key(state_id, good_id, is_import, mode_flag) & slot_mask_];
        e.epoch = epoch_;
        e.state_id = state_id;
        e.mkt_idx = static_cast<std::uint32_t>(mkt_idx);
        e.mode_flag = mode_flag;
        e.world_ver = world_good_ver_[good_id];
        e.mkt_ver = mkt_good_ver_[mkt_idx * kMaxGoods + good_id];
        e.state_ver = state_ver_[state_idx];
        e.good_id = good_id;
        e.is_import = is_import;
        e.valid = 1u;
        e.eval = eval;
        ++stores_;
        return true;
    }

    void reset_counters() noexcept {
        hits_ = misses_ = stores_ = cold_skips_ = invalidations_ = 0ULL;
    }

    std::size_t capacity() const noexcept { return entries_.size(); }
    std::uint64_t epoch() const noexcept { return epoch_; }
    bool active() const noexcept { return active_; }
    unsigned long long hits() const noexcept { return hits_; }
    unsigned long long misses() const noexcept { return misses_; }
    unsigned long long stores() const noexcept { return stores_; }
    unsigned long long cold_skips() const noexcept { return cold_skips_; }
    unsigned long long invalidations() const noexcept { return invalidations_; }

private:
    static std::size_t hash_key(std::uint32_t state_id,
                                std::uint16_t good_id,
                                std::uint8_t is_import,
                                std::uint32_t mode_flag) noexcept {
        std::uint64_t h = (static_cast<std::uint64_t>(state_id) << 16) ^
                          (static_cast<std::uint64_t>(good_id) << 2) ^
                          (static_cast<std::uint64_t>(is_import) << 1) ^
                          static_cast<std::uint64_t>(mode_flag & 1u);
        h ^= h >> 30;
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27;
        h *= 0x94d049bb133111ebULL;
        h ^= h >> 31;
        return static_cast<std::size_t>(h);
    }

    void bump_version(std::uint32_t& v) noexcept {
        if (v == UINT32_MAX) {
            if (++epoch_ == 0ULL) {
                epoch_ = 1ULL;
                for (auto& e : entries_) e.valid = 0u;
            }
            v = 1u;
        } else {
            ++v;
        }
    }

    std::vector<Entry> entries_;
    std::size_t slot_mask_ = 0u;
    std::array<std::uint32_t, kMaxGoods> world_good_ver_{};
    std::vector<MktAllowedMask> mkt_allowed_;
    std::vector<std::uint32_t> mkt_good_ver_;
    std::vector<std::uint32_t> state_ver_;
    std::size_t market_count_ = 0u;
    std::size_t state_count_ = 0u;
    std::uint64_t epoch_ = 0ULL;
    bool active_ = false;
    unsigned long long hits_ = 0ULL;
    unsigned long long misses_ = 0ULL;
    unsigned long long stores_ = 0ULL;
    unsigned long long cold_skips_ = 0ULL;
    unsigned long long invalidations_ = 0ULL;
};

// ---------------------------------------------------------------------------
// Zero-atexit, zero-thread_local, lock-free runtime pool for 0xda4370 / 0xda5a40.
// Value-initialized with aligned new in prepare(); reset_epoch() is O(1) except at wrap.
// All concurrent slot accesses use atomic relaxed words guarded by per-slot seqlock.
// ---------------------------------------------------------------------------
struct DirtyEvalPool {
    static constexpr std::size_t kGoods = 128u;
    static constexpr std::size_t kMaxStates = 2048u;     // 2048*4 = 8 KiB (covers PopNeed cross-good substitution)
    static constexpr std::size_t kStateMapSize = 4096u;
    static constexpr std::size_t kStateMapMask = kStateMapSize - 1u;
    static constexpr std::size_t kMaxMarkets = 512u;     // 0 reserved for global/unknown; 1..511 real
    static constexpr std::size_t kMktMapSize = 1024u;
    static constexpr std::size_t kMktMapMask = kMktMapSize - 1u;
    static constexpr std::size_t kEvalSlots = 4096u;     // 4096*128 = 512 KiB
    static constexpr std::size_t kEvalMask = kEvalSlots - 1u;
    static constexpr std::uint32_t kMaxEpoch = 0xfffffu; // 20 bits (id=32b, idx=12b)
    static constexpr std::uint32_t kInvalidIdx = 0xfffu;

    struct alignas(64) SeqlockSlot {
        std::atomic<std::uint64_t> seq;
        std::atomic<std::uint64_t> w[11];
        std::uint64_t pad[4];
    };
    static_assert(sizeof(SeqlockSlot) == 128u, "SeqlockSlot must occupy 2 cache lines");

    std::atomic<std::uint32_t> epoch;
    std::atomic<std::uint32_t> next_state_idx;
    std::atomic<std::uint32_t> next_mkt_idx;
    std::atomic<std::uint32_t> world_good_ver[kGoods];
    std::atomic<std::uint32_t> mkt_good_ver[kMaxMarkets * kGoods];
    std::atomic<std::uint32_t> state_ver[kMaxStates];
    std::atomic<std::uint32_t> state_mkt_tag[kMaxStates];
    std::atomic<std::uint64_t> state_id_map[kStateMapSize];
    std::atomic<std::uint64_t> mkt_id_map[kMktMapSize];
    SeqlockSlot slots[kEvalSlots];

    static std::uint64_t pack_id_tag(std::uint32_t ep, std::uint32_t id, std::uint32_t idx) noexcept {
        return (static_cast<std::uint64_t>(ep & kMaxEpoch) << 44) |
               (static_cast<std::uint64_t>(id) << 12) |
               static_cast<std::uint64_t>(idx & kInvalidIdx);
    }

    static std::size_t hash_id(std::uint32_t id) noexcept {
        std::uint64_t h = id;
        h ^= h >> 16;
        h *= 0x7feb352dULL;
        h ^= h >> 15;
        h *= 0x846ca68bULL;
        h ^= h >> 16;
        return static_cast<std::size_t>(h);
    }

    static std::size_t hash_eval(std::uint32_t state_id,
                                 std::uint16_t good_id,
                                 std::uint8_t is_import,
                                 std::uint32_t mode_flag) noexcept {
        std::uint64_t h = (static_cast<std::uint64_t>(state_id) << 16) ^
                          (static_cast<std::uint64_t>(good_id) << 2) ^
                          (static_cast<std::uint64_t>(is_import) << 1) ^
                          static_cast<std::uint64_t>(mode_flag & 1u);
        h ^= h >> 30;
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27;
        h *= 0x94d049bb133111ebULL;
        h ^= h >> 31;
        return static_cast<std::size_t>(h);
    }

    // Main-thread only (called outside parallel batch2).
    void reset_epoch() noexcept {
        std::uint32_t ep = epoch.load(std::memory_order_relaxed) + 1u;
        if (ep == 0u || ep > kMaxEpoch) {
            ep = 1u;
            for (auto& s : state_id_map) s.store(0ULL, std::memory_order_relaxed);
            for (auto& m : mkt_id_map) m.store(0ULL, std::memory_order_relaxed);
            for (auto& t : state_mkt_tag) t.store(0u, std::memory_order_relaxed);
            for (auto& v : world_good_ver) v.store(0u, std::memory_order_relaxed);
            for (auto& v : mkt_good_ver) v.store(0u, std::memory_order_relaxed);
            for (auto& v : state_ver) v.store(0u, std::memory_order_relaxed);
            for (auto& sl : slots) sl.seq.store(0ULL, std::memory_order_relaxed);
        }
        next_state_idx.store(0u, std::memory_order_relaxed);
        next_mkt_idx.store(1u, std::memory_order_relaxed);
        epoch.store(ep, std::memory_order_release);
    }

    std::uint32_t map_id_ro(const std::atomic<std::uint64_t>* table,
                            std::size_t mask,
                            std::uint32_t ep,
                            std::uint32_t id) const noexcept {
        if (id == UINT32_MAX || ep == 0u) return kInvalidIdx;
        const std::size_t start = hash_id(id) & mask;
        for (std::size_t step = 0; step < 16u; ++step) {
            const std::uint64_t tag = table[(start + step) & mask].load(std::memory_order_acquire);
            if (static_cast<std::uint32_t>(tag >> 44) != ep) return kInvalidIdx;
            if (static_cast<std::uint32_t>((tag >> 12) & 0xffffffffULL) == id) {
                return static_cast<std::uint32_t>(tag & kInvalidIdx);
            }
        }
        return kInvalidIdx;
    }

    std::uint32_t map_id_rw(std::atomic<std::uint64_t>* table,
                            std::size_t mask,
                            std::atomic<std::uint32_t>& counter,
                            std::uint32_t max_count,
                            std::uint32_t ep,
                            std::uint32_t id) noexcept {
        if (id == UINT32_MAX || ep == 0u) return kInvalidIdx;
        const std::size_t start = hash_id(id) & mask;
        for (std::size_t step = 0; step < 16u; ++step) {
            auto& cell = table[(start + step) & mask];
            std::uint64_t cur = cell.load(std::memory_order_acquire);
            const std::uint32_t cur_ep = static_cast<std::uint32_t>(cur >> 44);
            if (cur_ep == ep) {
                if (static_cast<std::uint32_t>((cur >> 12) & 0xffffffffULL) == id) {
                    return static_cast<std::uint32_t>(cur & kInvalidIdx);
                }
                continue;
            }
            if (counter.load(std::memory_order_relaxed) >= max_count) return kInvalidIdx;
            const std::uint32_t fresh = counter.fetch_add(1u, std::memory_order_relaxed);
            if (fresh >= max_count) return kInvalidIdx;
            const std::uint64_t desired = pack_id_tag(ep, id, fresh);
            if (cell.compare_exchange_strong(cur, desired,
                                             std::memory_order_acq_rel,
                                             std::memory_order_acquire)) {
                return fresh;
            }
            if (static_cast<std::uint32_t>(cur >> 44) == ep &&
                static_cast<std::uint32_t>((cur >> 12) & 0xffffffffULL) == id) {
                return static_cast<std::uint32_t>(cur & kInvalidIdx);
            }
        }
        return kInvalidIdx;
    }

    std::uint32_t get_state_mkt(std::uint32_t ep, std::uint32_t state_idx) const noexcept {
        if (state_idx >= kMaxStates) return 0u;
        const std::uint32_t v = state_mkt_tag[state_idx].load(std::memory_order_relaxed);
        return ((v >> 12) == ep) ? (v & kInvalidIdx) : 0u;
    }

    void set_state_mkt(std::uint32_t ep, std::uint32_t state_idx, std::uint32_t mkt_idx) noexcept {
        if (state_idx >= kMaxStates || mkt_idx >= kMaxMarkets) return;
        state_mkt_tag[state_idx].store(((ep & kMaxEpoch) << 12) | (mkt_idx & kInvalidIdx),
                                       std::memory_order_relaxed);
    }

    bool lookup(std::uint32_t ep,
                std::uint32_t state_id,
                std::uint32_t state_idx,
                std::uint32_t mkt_idx,
                std::uint16_t good_id,
                std::uint8_t is_import,
                std::uint32_t mode_flag,
                CachedEval6& out_eval) const noexcept {
        if (ep == 0u || state_idx >= kMaxStates || mkt_idx >= kMaxMarkets ||
            good_id >= kGoods || is_import > 1u) {
            return false;
        }
        const std::uint32_t wv = world_good_ver[good_id].load(std::memory_order_relaxed);
        const std::uint32_t mv = mkt_good_ver[mkt_idx * kGoods + good_id].load(std::memory_order_relaxed);
        const std::uint32_t sv = state_ver[state_idx].load(std::memory_order_relaxed);
        const SeqlockSlot& sl = slots[hash_eval(state_id, good_id, is_import, mode_flag) & kEvalMask];
        const std::uint64_t s0 = sl.seq.load(std::memory_order_acquire);
        if (s0 == 0ULL || (s0 & 1ULL) != 0ULL) return false;
        std::uint64_t raw[11]{};
        for (std::size_t i = 0; i < 11u; ++i) {
            raw[i] = sl.w[i].load(std::memory_order_relaxed);
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sl.seq.load(std::memory_order_relaxed) != s0) return false;

        const std::uint64_t k1 = (static_cast<std::uint64_t>(state_id) << 32) | mkt_idx;
        const std::uint64_t k2 = (static_cast<std::uint64_t>(mode_flag) << 32) |
                                 (static_cast<std::uint64_t>(good_id) << 8) | is_import;
        const std::uint64_t k3 = (static_cast<std::uint64_t>(wv) << 32) | mv;
        if (raw[0] != ep || raw[1] != k1 || raw[2] != k2 || raw[3] != k3 || raw[4] != sv) {
            return false;
        }
        out_eval.f10 = static_cast<std::int64_t>(raw[5]);
        out_eval.f18 = static_cast<std::int64_t>(raw[6]);
        out_eval.f20 = static_cast<std::int64_t>(raw[7]);
        out_eval.f30 = static_cast<std::int64_t>(raw[8]);
        out_eval.f38 = static_cast<std::int64_t>(raw[9]);
        out_eval.f40 = static_cast<std::int64_t>(raw[10]);
        return true;
    }

    bool store(std::uint32_t ep,
               std::uint32_t state_id,
               std::uint32_t state_idx,
               std::uint32_t mkt_idx,
               std::uint16_t good_id,
               std::uint8_t is_import,
               std::uint32_t mode_flag,
               const CachedEval6& eval) noexcept {
        if (ep == 0u || eval.f40 <= 0 || state_idx >= kMaxStates || mkt_idx >= kMaxMarkets ||
            good_id >= kGoods || is_import > 1u) {
            return false;
        }
        const std::uint32_t wv = world_good_ver[good_id].load(std::memory_order_relaxed);
        const std::uint32_t mv = mkt_good_ver[mkt_idx * kGoods + good_id].load(std::memory_order_relaxed);
        const std::uint32_t sv = state_ver[state_idx].load(std::memory_order_relaxed);
        SeqlockSlot& sl = slots[hash_eval(state_id, good_id, is_import, mode_flag) & kEvalMask];
        std::uint64_t s0 = sl.seq.load(std::memory_order_relaxed);
        if ((s0 & 1ULL) != 0ULL) return false;
        if (!sl.seq.compare_exchange_strong(s0, s0 + 1ULL,
                                            std::memory_order_acq_rel,
                                            std::memory_order_relaxed)) {
            return false;
        }
        // Pair with the reader's acquire fence if it sees any new payload word.
        std::atomic_thread_fence(std::memory_order_release);
        sl.w[0].store(ep, std::memory_order_relaxed);
        sl.w[1].store((static_cast<std::uint64_t>(state_id) << 32) | mkt_idx, std::memory_order_relaxed);
        sl.w[2].store((static_cast<std::uint64_t>(mode_flag) << 32) |
                      (static_cast<std::uint64_t>(good_id) << 8) | is_import, std::memory_order_relaxed);
        sl.w[3].store((static_cast<std::uint64_t>(wv) << 32) | mv, std::memory_order_relaxed);
        sl.w[4].store(sv, std::memory_order_relaxed);
        sl.w[5].store(static_cast<std::uint64_t>(eval.f10), std::memory_order_relaxed);
        sl.w[6].store(static_cast<std::uint64_t>(eval.f18), std::memory_order_relaxed);
        sl.w[7].store(static_cast<std::uint64_t>(eval.f20), std::memory_order_relaxed);
        sl.w[8].store(static_cast<std::uint64_t>(eval.f30), std::memory_order_relaxed);
        sl.w[9].store(static_cast<std::uint64_t>(eval.f38), std::memory_order_relaxed);
        sl.w[10].store(static_cast<std::uint64_t>(eval.f40), std::memory_order_relaxed);
        sl.seq.store(s0 + 2ULL, std::memory_order_release);
        return true;
    }

    // Main-thread only (called after serial 0xda5a40 commits).
    void mark_commit_dirty(std::uint32_t state_id,
                           std::uint32_t mkt_id,
                           std::int32_t g_out_id,
                           std::int32_t g_in_id) noexcept {
        const std::uint32_t ep = epoch.load(std::memory_order_relaxed);
        if (ep == 0u) return;
        const std::uint32_t sidx = map_id_ro(state_id_map, kStateMapMask, ep, state_id);
        const std::uint32_t midx = map_id_rw(mkt_id_map, kMktMapMask, next_mkt_idx,
                                             static_cast<std::uint32_t>(kMaxMarkets), ep, mkt_id);
        if (sidx != kInvalidIdx && midx != kInvalidIdx) {
            set_state_mkt(ep, sidx, midx);
        }
        // Unconditionally invalidate the committing state because 0x1043ce0 -> 0x10434d0 reads
        // state-private pending trade maps across all substitute goods in shared PopNeeds.
        if (sidx != kInvalidIdx) {
            const std::uint32_t sv = state_ver[sidx].load(std::memory_order_relaxed);
            if (sv == UINT32_MAX) {
                state_ver[sidx].store(1u, std::memory_order_relaxed);
                reset_epoch();
                return;
            }
            state_ver[sidx].store(sv + 1u, std::memory_order_relaxed);
        }
        const auto bump_one = [&](std::int32_t gid) noexcept {
            if (gid < 0 || gid >= 128) return;
            const std::size_t g = static_cast<std::size_t>(gid);
            const std::uint32_t wv = world_good_ver[g].load(std::memory_order_relaxed);
            if (wv == UINT32_MAX) {
                world_good_ver[g].store(1u, std::memory_order_relaxed);
                reset_epoch();
                return;
            }
            world_good_ver[g].store(wv + 1u, std::memory_order_relaxed);
            if (midx != kInvalidIdx) {
                const std::size_t mi = static_cast<std::size_t>(midx) * kGoods + g;
                const std::uint32_t mv = mkt_good_ver[mi].load(std::memory_order_relaxed);
                mkt_good_ver[mi].store(mv == UINT32_MAX ? 1u : mv + 1u, std::memory_order_relaxed);
            }
        };
        if (g_out_id >= 0 && g_out_id < 128) bump_one(g_out_id);
        if (g_in_id >= 0 && g_in_id < 128 && g_in_id != g_out_id) bump_one(g_in_id);
    }
};

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow, unsigned tripped,
                                  unsigned long long calls,
                                  unsigned long long fallbacks,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches,
                                  std::uint32_t first_diff_mask,
                                  unsigned long long pack_hits = 0ULL,
                                  unsigned long long pack_fallbacks = 0ULL,
                                  unsigned dirty_enabled = 0u,
                                  unsigned long long dirty_hits = 0ULL,
                                  unsigned long long dirty_misses = 0ULL,
                                  unsigned long long dirty_cold = 0ULL,
                                  unsigned long long dirty_inv = 0ULL) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[state_trades_soa] enabled=%u shadow=%u tripped=%u calls=%llu fallbacks=%llu "
        "shadow_checked=%llu shadow_mismatches=%llu diff_mask=0x%x "
        "pack_hits=%llu pack_fb=%llu "
        "dirty=%u d_hits=%llu d_miss=%llu d_cold=%llu d_inv=%llu\n",
        enabled, shadow, tripped, calls, fallbacks,
        shadow_checked, shadow_mismatches, first_diff_mask,
        pack_hits, pack_fallbacks,
        dirty_enabled, dirty_hits, dirty_misses, dirty_cold, dirty_inv);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

// Pass allow_da5a40_hook=false when wall_profile owns 0xda5a40.
bool prepare(unsigned char* base, bool enable, bool allow_da5a40_hook = true);
std::size_t summary(char* buf, std::size_t cap);

} // namespace v3::state_trades_soa
