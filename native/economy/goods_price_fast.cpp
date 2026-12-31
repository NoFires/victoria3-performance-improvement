#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#ifdef V3_PROFILE
#include <atomic>
#endif
#include <cstdint>
#include <cstring>
#include "goods_price_fast.hpp"

namespace v3::goods_price_fast {
namespace {

using FnGoodsMapOp = unsigned char* (WINAPI*)(unsigned char*, const unsigned char*);
using FnCalcRatio = std::int64_t* (WINAPI*)(const unsigned char*, std::int64_t*, std::uint8_t);
using FnAccumGood = void (WINAPI*)(const PriceAccumCtx*, std::int32_t);
using GetGoodsMgrFn = unsigned char** (WINAPI*)();

constexpr std::uintptr_t kRvaFn148b030 = 0x148b030u;
constexpr std::uintptr_t kRvaFn148b170 = 0x148b170u;
constexpr std::uintptr_t kRvaFn148a380 = 0x148a380u;
constexpr std::uintptr_t kRvaFn148a570 = 0x148a570u;
constexpr std::uintptr_t kRvaFn148acc0 = 0x148acc0u;
constexpr std::uintptr_t kRvaFn148ad90 = 0x148ad90u;
constexpr std::uintptr_t kRvaFn1489b80 = 0x1489b80u;
constexpr std::uintptr_t kRvaFn1489e00 = 0x1489e00u;
constexpr std::uintptr_t kRvaFn1489920 = 0x1489920u;
constexpr std::uintptr_t kRvaFn1489980 = 0x1489980u;
constexpr std::uintptr_t kRvaFn7d0400 = 0x7d0400u;
constexpr std::uintptr_t kRvaFn9761c0 = 0x9761c0u;
constexpr std::uintptr_t kRvaMpFlag = 0x5c9d578u;
#ifdef V3_PROFILE
constexpr std::uint64_t kHitFlushMask = 63u;
#endif

FnGoodsMapOp orig_148b030 = nullptr;
FnGoodsMapOp orig_148b170 = nullptr;
FnCalcRatio orig_148a380 = nullptr;
FnAccumGood orig_148a570 = nullptr;
GetGoodsMgrFn fn_7d0400 = nullptr;
unsigned char* image = nullptr;

#ifdef V3_PROFILE
alignas(64) std::atomic<unsigned long long> g_fast_add{0};
alignas(64) std::atomic<unsigned long long> g_fast_sub{0};
alignas(64) std::atomic<unsigned long long> g_fast_ratio{0};
alignas(64) std::atomic<unsigned long long> g_fast_accum{0};

thread_local std::uint64_t tl_pending_add = 0;
thread_local std::uint64_t tl_pending_sub = 0;
thread_local std::uint64_t tl_pending_ratio = 0;
thread_local std::uint64_t tl_pending_accum = 0;
#endif

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

#ifdef V3_PROFILE
inline void record_hit(std::atomic<unsigned long long>& global, std::uint64_t& pending) noexcept {
    if ((++pending & kHitFlushMask) == 0) {
        global.fetch_add(kHitFlushMask + 1, std::memory_order_relaxed);
        pending = 0;
    }
}
#endif

inline const unsigned char* goods_manager() noexcept {
    unsigned char** const slot = fn_7d0400();
    return slot ? *slot : nullptr;
}

unsigned char* WINAPI on_148b030(unsigned char* dst, const unsigned char* src) {
    const std::uint8_t role = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
    if (role <= 2 && apply_goods_map_fast<false>(dst, src, goods_manager())) {
#ifdef V3_PROFILE
        record_hit(g_fast_add, tl_pending_add);
#endif
        return dst;
    }
    return orig_148b030(dst, src);
}

unsigned char* WINAPI on_148b170(unsigned char* dst, const unsigned char* src) {
    const std::uint8_t role = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
    if (role <= 2 && apply_goods_map_fast<true>(dst, src, goods_manager())) {
#ifdef V3_PROFILE
        record_hit(g_fast_sub, tl_pending_sub);
#endif
        return dst;
    }
    return orig_148b170(dst, src);
}

std::int64_t* WINAPI on_148a380(const unsigned char* map,
                                std::int64_t* out,
                                std::uint8_t filter_type) {
    const std::uint8_t role = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
    if (role <= 2 && eval_148a380_fast(map, out, filter_type, goods_manager())) {
#ifdef V3_PROFILE
        record_hit(g_fast_ratio, tl_pending_ratio);
#endif
        return out;
    }
    return orig_148a380(map, out, filter_type);
}

void WINAPI on_148a570(const PriceAccumCtx* ctx, std::int32_t good_idx) {
    const std::uint8_t role = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
    if (role <= 2 && eval_148a570_fast(ctx, good_idx, goods_manager())) {
#ifdef V3_PROFILE
        record_hit(g_fast_accum, tl_pending_accum);
#endif
        return;
    }
    orig_148a570(ctx, good_idx);
}

} // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;
    image = base;

    if (!matches(base, kRvaFn148b030,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83") ||
        !matches(base, 0x148b0abu, "\xe8\x10\xfc\xff\xff") ||
        !matches(base, 0x148b120u, "\x41\xb8\xa0\x86\x01\x00") ||
        !matches(base, 0x148b12cu, "\xe8\xcf\xec\xff\xff") ||
        !matches(base, kRvaFn148b170,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83") ||
        !matches(base, 0x148b1ebu, "\xe8\xa0\xfb\xff\xff") ||
        !matches(base, 0x148b260u, "\x49\xc7\xc0\x60\x79\xfe\xff") ||
        !matches(base, 0x148b26du, "\xe8\x8e\xeb\xff\xff") ||
        !matches(base, kRvaFn1489e00,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57") ||
        !matches(base, kRvaFn148a380,
                 "\x4c\x8b\xdc\x45\x88\x43\x18\x53\x56\x57\x48\x83\xec\x40\x49\x8d\x43\x18\x49\xc7\x43\x08\x00\x00") ||
        !matches(base, kRvaFn148a570,
                 "\x40\x56\x57\x48\x83\xec\x28\x48\x63\xf2\x48\x8b\xf9\x8b\xce\xe8\x9c\xf3\xff\xff\x4c\x8b\x07\x41") ||
        !matches(base, kRvaFn148acc0,
                 "\x4d\x85\xc0\x0f\x84\xc5\x00\x00\x00\x53\x57\x48\x83\xec\x28\x48\x8b\xf9\x4c\x89\x7c\x24\x20\x4c") ||
        !matches(base, kRvaFn148ad90,
                 "\x4d\x85\xc0\x0f\x84\xcf\x00\x00\x00\x56\x57\x48\x83\xec\x38\x48\x8b\xf1\x4c\x89\x64\x24\x30\x4c") ||
        !matches(base, kRvaFn1489b80,
                 "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x48\x63\x79\x3c\x8b\xda\x4c\x8b\x59\x30\x4c\x8b\xd7\x49") ||
        !matches(base, kRvaFn1489920,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x40\x8b\xf9\xe8\xcf\x6a\x34\xff\x48\x8b\x18\x48\x85\xdb\x75") ||
        !matches(base, kRvaFn1489980,
                 "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x40\x8b\xf9\x85\xc9\x0f\x88\x96\x00\x00") ||
        !matches(base, kRvaFn7d0400,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55") ||
        !matches(base, kRvaFn9761c0,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x48\x63\xfa\x48\x8b\xd9\x8b\x91\x08\x0f\x00\x00\x85\xd2")) {
        return false;
    }

    fn_7d0400 = reinterpret_cast<GetGoodsMgrFn>(base + kRvaFn7d0400);
    // Warm the lock-free CPUID/XGETBV cache once at startup.
    (void)has_avx2();

    const std::uintptr_t hooks[4] = {
        kRvaFn148b030, kRvaFn148b170, kRvaFn148a380, kRvaFn148a570
    };
    void* const detours[4] = {
        reinterpret_cast<void*>(on_148b030),
        reinterpret_cast<void*>(on_148b170),
        reinterpret_cast<void*>(on_148a380),
        reinterpret_cast<void*>(on_148a570),
    };
    void** const origs[4] = {
        reinterpret_cast<void**>(&orig_148b030),
        reinterpret_cast<void**>(&orig_148b170),
        reinterpret_cast<void**>(&orig_148a380),
        reinterpret_cast<void**>(&orig_148a570),
    };

    for (std::size_t i = 0; i < 4; ++i) {
        if (MH_CreateHook(base + hooks[i], detours[i], origs[i]) != MH_OK) {
            for (std::size_t j = 0; j < i; ++j) {
                MH_RemoveHook(base + hooks[j]);
                *origs[j] = nullptr;
            }
            return false;
        }
    }
    return true;
}

void stats(unsigned long long* out) noexcept {
    if (!out) return;
#ifdef V3_PROFILE
    if (!image) { out[0] = out[1] = out[2] = out[3] = 0; return; }
    out[0] = g_fast_add.load(std::memory_order_relaxed) + tl_pending_add;
    out[1] = g_fast_sub.load(std::memory_order_relaxed) + tl_pending_sub;
    out[2] = g_fast_ratio.load(std::memory_order_relaxed) + tl_pending_ratio;
    out[3] = g_fast_accum.load(std::memory_order_relaxed) + tl_pending_accum;
#else
    out[0] = out[1] = out[2] = out[3] = 0;
#endif
}

} // namespace v3::goods_price_fast
