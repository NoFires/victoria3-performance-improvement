#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "market_delta_fast.hpp"
#include "../ai/mp_unlock.hpp"
#include "../scheduling/features.hpp"

namespace v3::market_delta_fast {
namespace {

using Fn10434d0 = NeedDeltaOut* (WINAPI*)(NeedDeltaOut*, const unsigned char*,
                                          const unsigned char*, const unsigned char*,
                                          const unsigned char*, const unsigned char*);
using FnC89450 = std::int64_t* (WINAPI*)(std::int64_t*, const unsigned char*,
                                         unsigned char*, const unsigned char*);
using GetGoodsMgrFn = unsigned char** (WINAPI*)();

constexpr std::uintptr_t kRvaFn10434d0 = 0x10434d0u;
constexpr std::uintptr_t kRvaSite1043dfd = 0x1043dfdu;
constexpr std::uintptr_t kRvaFn1043290 = 0x1043290u;
constexpr std::uintptr_t kRvaSite1043329 = 0x1043329u;
constexpr std::uintptr_t kRvaFn1043ce0 = 0x1043ce0u;
constexpr std::uintptr_t kRvaFnC89450 = 0xc89450u;
constexpr std::uintptr_t kRvaSiteC8c293 = 0xc8c293u;
constexpr std::uintptr_t kRvaSiteC895d7 = 0xc895d7u;
constexpr std::uintptr_t kRvaFnC89670 = 0xc89670u;
constexpr std::uintptr_t kRvaFnC8d450 = 0xc8d450u;
constexpr std::uintptr_t kRvaFnC8d8a0 = 0xc8d8a0u;
constexpr std::uintptr_t kRvaFnC8cfa0 = 0xc8cfa0u;
constexpr std::uintptr_t kRvaFn7d0400 = 0x7d0400u;
constexpr std::uintptr_t kRvaFn9761c0 = 0x9761c0u;
constexpr std::uintptr_t kRvaFn1489980 = 0x1489980u;
constexpr std::uintptr_t kRvaFn148b030 = 0x148b030u;
constexpr std::uintptr_t kRvaDummyVt0 = 0x67bfd0u;
constexpr std::uintptr_t kRvaGlobalDiv = 0x5c40408u;
constexpr std::uintptr_t kRvaDummyMapPtr = 0x5ca8288u;
constexpr std::uintptr_t kRvaMpFlag = 0x5c9d578u;
constexpr std::uint64_t kHitFlushMask = 63u;

Fn10434d0 orig_10434d0 = nullptr;
FnC89450 orig_c89450 = nullptr;
GetGoodsMgrFn fn_7d0400 = nullptr;
unsigned char* image = nullptr;
NativeC89450 g_native_c89450{};

alignas(64) std::atomic<unsigned long long> g_fast_10434d0{0};
alignas(64) std::atomic<unsigned long long> g_fallback_10434d0{0};
alignas(64) std::atomic<unsigned long long> g_fast_c89450{0};
alignas(64) std::atomic<unsigned long long> g_fallback_c89450{0};

thread_local ScratchBuf tl_scratch{};
thread_local std::uint64_t tl_pending_10434d0 = 0;
struct PriceHits {
    std::uint64_t total = 0;
#ifdef V3_PROFILE
    std::uint64_t direct = 0;
#endif
};
thread_local PriceHits tl_price_hits{};
#ifdef V3_PROFILE
alignas(64) std::atomic<unsigned long long> direct_prices{};
alignas(64) std::atomic<unsigned long long> sparse_totals[4]{};
alignas(64) std::atomic<unsigned long long> incremental_totals[5]{};
#endif

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline void record_hit(std::atomic<unsigned long long>& global, std::uint64_t& pending) noexcept {
    if ((++pending & kHitFlushMask) == 0) {
        global.fetch_add(kHitFlushMask + 1, std::memory_order_relaxed);
        pending = 0;
    }
}

NeedDeltaOut* WINAPI on_10434d0(NeedDeltaOut* out,
                                const unsigned char* good,
                                const unsigned char* need,
                                const unsigned char* delta,
                                const unsigned char* orig,
                                const unsigned char* state_s) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(image));
    std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
    auto eval = &eval_10434d0_fast<false>;
#ifdef V3_PROFILE
    const bool sparse = !mp_flag && feature::combined_schedule();
    if (sparse) eval = &eval_10434d0_fast<true>;
    else if (mp_flag) tl_scratch.history.count = 0;
#endif
    if (v3::mp_unlock::enabled_for_role(v3::mp_unlock::kUnlockMarketDelta, mp_flag)) {
        mp_flag = 0;
    }
    if (gate_10434d0(mp_flag, ret_rva, out, good, need, delta, orig, state_s)) {
        unsigned char** const mgr_pp = fn_7d0400();
        const unsigned char* const mgr = mgr_pp ? *mgr_pp : nullptr;
        const std::int64_t global_div = __atomic_load_n(
            reinterpret_cast<const std::int64_t*>(image + kRvaGlobalDiv), __ATOMIC_RELAXED);
        if (eval(out, good, need, delta, orig, state_s, mgr, global_div, &tl_scratch)) {
            record_hit(g_fast_10434d0, tl_pending_10434d0);
#ifdef V3_PROFILE
            if (sparse && !tl_pending_10434d0) {
                for (unsigned i = 0; i < 4; ++i) {
                    if (tl_scratch.sparse[i])
                        sparse_totals[i].fetch_add(tl_scratch.sparse[i], std::memory_order_relaxed);
                    tl_scratch.sparse[i] = 0;
                }
                for (unsigned i = 0; i < 5; ++i) {
                    if (tl_scratch.incremental[i])
                        incremental_totals[i].fetch_add(tl_scratch.incremental[i], std::memory_order_relaxed);
                    tl_scratch.incremental[i] = 0;
                }
            }
#endif
            return out;
        }
        g_fallback_10434d0.fetch_add(1, std::memory_order_relaxed);
    }
    return orig_10434d0(out, good, need, delta, orig, state_s);
}

std::int64_t* WINAPI on_c89450(std::int64_t* out,
                               const unsigned char* good,
                               unsigned char* state_or_tc,
                               const unsigned char* maps) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(image));
    std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
    bool* direct = nullptr;
#ifdef V3_PROFILE
    bool skipped = false;
    if (!mp_flag && feature::combined_schedule()) direct = &skipped;
#endif
    if (v3::mp_unlock::enabled_for_role(v3::mp_unlock::kUnlockMarketDelta, mp_flag)) {
        mp_flag = 0;
    }
    if (gate_c89450(mp_flag, ret_rva, out, good, state_or_tc, maps)) {
        unsigned char** const mgr_pp = fn_7d0400();
        const unsigned char* const mgr = mgr_pp ? *mgr_pp : nullptr;
        void* const breakdown_out = __atomic_load_n(
            reinterpret_cast<void* const*>(image + kRvaDummyMapPtr), __ATOMIC_RELAXED);
        if (eval_c89450_fast(out, good, state_or_tc, maps, mgr, breakdown_out, g_native_c89450, direct)) {
#ifdef V3_PROFILE
            if (skipped) record_hit(direct_prices, tl_price_hits.direct);
#endif
            record_hit(g_fast_c89450, tl_price_hits.total);
            return out;
        }
        g_fallback_c89450.fetch_add(1, std::memory_order_relaxed);
    }
    return orig_c89450(out, good, state_or_tc, maps);
}

} // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;
    image = base;

    if (!matches(base, kRvaFn10434d0,
                 "\x48\x89\x5c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56") ||
        !matches(base, kRvaSite1043dfd,
                 "\xe8\xce\xf6\xff\xff\x48\x39\x74\x24\x50\x0f\x8e\x7d\x06\x00\x00") ||
        !matches(base, kRvaFn1043290,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x56\x41\x57") ||
        !matches(base, kRvaSite1043329,
                 "\x48\x8b\x35\xd8\xd0\xbf\x04\x49\xbe\x09\xe1\xd1\xc6\x11\x6b\xf1\x29") ||
        !matches(base, kRvaFn1043ce0,
                 "\x4c\x8b\xdc\x4d\x89\x4b\x20\x49\x89\x4b\x08\x53\x55\x56\x57\x41\x54\x41\x55\x41") ||
        !matches(base, kRvaFnC89450,
                 "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x54\x41\x55\x41\x56\x41\x57") ||
        !matches(base, kRvaSiteC8c293,
                 "\xe8\xb8\xd1\xff\xff\x48\x63\x5d\x10\x8b\xcb\xe8\xdd\xd6\x7f\x00") ||
        !matches(base, kRvaSiteC895d7,
                 "\x48\x8b\x05\xaa\xec\x01\x05\x48\x89\x44\x24\x20") ||
        !matches(base, kRvaFnC89670,
                 "\x48\x89\x5c\x24\x20\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54") ||
        !matches(base, kRvaFnC8d450,
                 "\x48\x89\x5c\x24\x20\x56\x57\x41\x56\x48\x81\xec\x90\x00\x00\x00\x48\x8b\x02\x48") ||
        !matches(base, kRvaFnC8d8a0,
                 "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x56\x33\xf6") ||
        !matches(base, kRvaFnC8cfa0,
                 "\x40\x53\x56\x57\x48\x83\xec\x40\x48\x8d\x41\x20\x48\x8b\xfa\x48\x8b\x51\x08\x4c") ||
        !matches(base, kRvaFn7d0400,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55") ||
        !matches(base, kRvaFn9761c0,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x48\x63\xfa\x48\x8b\xd9\x8b\x91\x08\x0f") ||
        !matches(base, kRvaFn1489980,
                 "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x40\x8b\xf9\x85\xc9\x0f") ||
        !matches(base, kRvaFn148b030,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20") ||
        !matches(base, kRvaDummyVt0,
                 "\x32\xc0\xc3\xcc")) {
        return false;
    }

    fn_7d0400 = reinterpret_cast<GetGoodsMgrFn>(base + kRvaFn7d0400);
    g_native_c89450 = NativeC89450{
        reinterpret_cast<void (*)(std::int64_t*, const unsigned char*, unsigned char*,
                                  const unsigned char*, const unsigned char*,
                                  const unsigned char*)>(base + kRvaFn1043ce0),
        reinterpret_cast<void* (*)(unsigned char*, unsigned char*,
                                   const unsigned char*)>(base + kRvaFnC8d450),
        reinterpret_cast<void (*)(unsigned char*, std::int64_t, std::int64_t)>(base + kRvaFnC8d8a0),
        reinterpret_cast<std::int64_t* (*)(unsigned char*, std::int64_t*)>(base + kRvaFnC8cfa0),
        base + kRvaDummyVt0,
    };

    if (MH_CreateHook(base + kRvaFn10434d0, reinterpret_cast<void*>(on_10434d0),
                      reinterpret_cast<void**>(&orig_10434d0)) != MH_OK) {
        orig_10434d0 = nullptr;
        return false;
    }
    if (MH_CreateHook(base + kRvaFnC89450, reinterpret_cast<void*>(on_c89450),
                      reinterpret_cast<void**>(&orig_c89450)) != MH_OK) {
        MH_RemoveHook(base + kRvaFn10434d0);
        orig_10434d0 = nullptr;
        orig_c89450 = nullptr;
        return false;
    }
    return true;
}

void stats(unsigned long long* out) {
    if (!out) return;
    if (!image) { out[0] = out[1] = out[2] = out[3] = 0; return; }
    out[0] = g_fast_10434d0.load(std::memory_order_relaxed) + tl_pending_10434d0;
    out[1] = g_fallback_10434d0.load(std::memory_order_relaxed);
    out[2] = g_fast_c89450.load(std::memory_order_relaxed) + tl_price_hits.total;
    out[3] = g_fallback_c89450.load(std::memory_order_relaxed);
}

#ifdef V3_PROFILE
void incremental_stats(unsigned long long* out) noexcept {
    if (!out) return;
    for (unsigned i = 0; i < 5; ++i) out[i] = incremental_totals[i].load(std::memory_order_relaxed);
}

void sparse_stats(unsigned long long* out) noexcept {
    if (!out) return;
    for (unsigned i = 0; i < 4; ++i) out[i] = sparse_totals[i].load(std::memory_order_relaxed);
}

unsigned long long schedule_changes() noexcept {
    return direct_prices.load(std::memory_order_relaxed);
}
#endif
} // namespace v3::market_delta_fast
