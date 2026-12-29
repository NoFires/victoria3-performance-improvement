#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "growth.hpp"
#include "../scheduling/features.hpp"

namespace v3::growth {
namespace {
using Parallel = void (WINAPI*)(const Desc*, const void*, uintptr_t, uintptr_t, const void*);
using Init = unsigned char* (WINAPI*)(unsigned char*, int);
Parallel original;
Parallel modifiers;
Parallel state_prices, market_prices;
uintptr_t price_base;
Init original_init;
const void* growth_caller;
const void* init_caller;
const void* modifier_caller;
std::atomic<unsigned long long> runs{}, changes{}, initialized{}, elapsed{};
std::atomic<unsigned long long> modifier_runs{}, modifier_changes{};
std::atomic<unsigned long long> price_runs{}, price_changes{}, market_changes{};
std::atomic<unsigned long long> construction_changes{};
#ifdef V3_PROFILE
std::atomic<unsigned long long> refined_batches{};
#endif

int scheduled_grain([[maybe_unused]] const Desc& d, int current, [[maybe_unused]] int minimum) noexcept {
#ifdef V3_PROFILE
    if (feature::combined_schedule()) {
        const int grain = refined_grain(d, current, minimum);
        if (grain < current) refined_batches.fetch_add(1, std::memory_order_relaxed);
        return grain;
    }
#endif
    return current;
}

template<unsigned Index, unsigned CallerRva>
struct ConstructionDispatch {
    static inline Parallel target = nullptr;
    static void WINAPI run(const Desc* d, const void* job, uintptr_t a, uintptr_t b,
                           const void* source) {
        if (reinterpret_cast<uintptr_t>(__builtin_return_address(0)) != price_base + CallerRva ||
            !d || !job || !source ||
            __atomic_load_n(reinterpret_cast<const unsigned char*>(price_base + 0x5c9d578),
                            __ATOMIC_ACQUIRE) > 2)
            return target(d, job, a, b, source);
        const int grain = country_grain(*d, false);
        if (grain == d->grain) return target(d, job, a, b, source);
        Desc copy = *d;
        copy.grain = scheduled_grain(*d, grain, 1);
        construction_changes.fetch_add(1, std::memory_order_relaxed);
        target(&copy, job, a, b, source);
    }
};

template<bool market>
void WINAPI dispatch_prices(const Desc* d, const void* job, uintptr_t a, uintptr_t b,
                            const void* source) {
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    const auto prices = market ? market_prices : state_prices;
    if (!price_job(price_base, ret, d, job, source, market) ||
        __atomic_load_n(reinterpret_cast<const unsigned char*>(price_base + 0x5c9d578),
                        __ATOMIC_ACQUIRE) > 2) return prices(d, job, a, b, source);
    if constexpr (!market) price_runs.fetch_add(1, std::memory_order_relaxed);
    const int grain = country_grain(*d, market);
    if (grain == d->grain) return prices(d, job, a, b, source);
    auto copy = *d;
    copy.grain = market ? grain : scheduled_grain(*d, grain, 1);
    (market ? market_changes : price_changes).fetch_add(1, std::memory_order_relaxed);
    prices(&copy, job, a, b, source);
}

void WINAPI dispatch_modifiers(const Desc* d, const void* job, uintptr_t a, uintptr_t b,
                               const void* source) {
    if (__builtin_return_address(0) != modifier_caller || !d || !job || !source ||
        __atomic_load_n(reinterpret_cast<const unsigned char*>(price_base + 0x5c9d578),
                        __ATOMIC_ACQUIRE) > 2)
        return modifiers(d, job, a, b, source);
    modifier_runs.fetch_add(1, std::memory_order_relaxed);
    const auto grain = modifier_grain(*d);
    if (grain == d->grain) return modifiers(d, job, a, b, source);
    auto copy = *d;
    copy.grain = scheduled_grain(*d, grain, 8);
    modifier_changes.fetch_add(1, std::memory_order_relaxed);
    // The callback takes ownership of the original job, never a copy of it.
    modifiers(&copy, job, a, b, source);
}

void WINAPI dispatch(const Desc* d, const void* job, uintptr_t a, uintptr_t b, const void* source) {
    if (__builtin_return_address(0) != growth_caller || !d || !job || !source)
        return original(d, job, a, b, source);
    runs.fetch_add(1, std::memory_order_relaxed);
    const auto grain = new_grain(*d);
    if (grain == d->grain) return original(d, job, a, b, source);
    auto copy = *d;
    copy.grain = grain;
    // The engine takes its own copy, finishes both waits, and merges in original
    // index order. The job's seed, random stream and outputs are never copied.
    LARGE_INTEGER before, after;
    QueryPerformanceCounter(&before);
    original(&copy, job, a, b, source);
    QueryPerformanceCounter(&after);
    elapsed.fetch_add(after.QuadPart - before.QuadPart, std::memory_order_relaxed);
    changes.fetch_add(1, std::memory_order_relaxed);
}

template<auto fill_rows>
unsigned char* WINAPI initialize(unsigned char* p, int n) {
    if (__builtin_return_address(0) != init_caller || !p || n <= 0) return original_init(p, n);
    initialized.fetch_add(n, std::memory_order_relaxed);
    return fill_rows(p, n);
}
} // namespace

bool prepare(unsigned char* image, uint64_t mode) {
    // Detailed timing already wraps the same entry.
    price_base = reinterpret_cast<uintptr_t>(image);
    const bool timed = (mode & feature::observe_calls) != 0;
    if ((mode & feature::construction_grain) && !timed) {
        const unsigned char counter_head[] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,
            0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,
            0x89,0x7c,0x24,0x20,0x41,0x56,0x48,0x81};
        const unsigned char constr_head[] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,
            0x24,0x10,0x48,0x89,0x7c,0x24,0x18,0x4c,
            0x89,0x4c,0x24,0x20,0x55,0x48,0x8d,0xac};
        const auto hook_c = [image]<unsigned Index, unsigned CallerRva>(
                                size_t fn, const unsigned char (&head)[24],
                                size_t site, const char (&call_bytes)[6]) {
            return !std::memcmp(image + fn, head, sizeof(head)) &&
                   !std::memcmp(image + site, call_bytes, 5) &&
                   MH_CreateHook(image + fn,
                                 reinterpret_cast<void*>(ConstructionDispatch<Index, CallerRva>::run),
                                 reinterpret_cast<void**>(&ConstructionDispatch<Index, CallerRva>::target)) == MH_OK;
        };
        if (!hook_c.template operator()<42, 0x8e924c>(0x99b360, counter_head, 0x8e9247, "\xe8\x14\x21\x0b\x00") ||
            !hook_c.template operator()<44, 0x8eedc6>(0x99c180, constr_head, 0x8eedc1, "\xe8\xba\xd3\x0a\x00") ||
            !hook_c.template operator()<45, 0x8eee94>(0x99c3e0, constr_head, 0x8eee8f, "\xe8\x4c\xd5\x0a\x00") ||
            !hook_c.template operator()<46, 0x8eef62>(0x99c640, constr_head, 0x8eef5d, "\xe8\xde\xd6\x0a\x00") ||
            !hook_c.template operator()<47, 0x8ef030>(0x99c8a0, constr_head, 0x8ef02b, "\xe8\x70\xd8\x0a\x00") ||
            !hook_c.template operator()<48, 0x8ef0fe>(0x99cb00, constr_head, 0x8ef0f9, "\xe8\x02\xda\x0a\x00") ||
            !hook_c.template operator()<49, 0x8ef1cc>(0x99cd60, constr_head, 0x8ef1c7, "\xe8\x94\xdb\x0a\x00"))
            return false;
    }
    if ((mode & feature::pricing_grain) && !timed) {
        if (std::memcmp(image + 0x14894aa, "\x4c\x89\x44\x24\x18", 5) ||
            std::memcmp(image + 0x148950b, "\x48\x8d\x45\x77\x48\x89\x45\x4f", 8) ||
            std::memcmp(image + 0x148956b, "\x48\x8d\x45\xc7\x48\x89\x44\x24\x20\x48\x8d\x55\xff\x48\x8d\x4d\xdf\xe8\x1f\x77\x02\0", 22) ||
            std::memcmp(image + 0x14b0ca0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac", 24) ||
            MH_CreateHook(image + 0x14b0ca0, reinterpret_cast<void*>(dispatch_prices<false>),
                          reinterpret_cast<void**>(&state_prices)) != MH_OK) return false;
    }
    if ((mode & feature::market_grain) && !timed) {
        if (std::memcmp(image + 0x14895ea, "\x4c\x89\x44\x24\x18", 5) ||
            std::memcmp(image + 0x148964b, "\x48\x8d\x45\x77\x48\x89\x45\x4f", 8) ||
            std::memcmp(image + 0x14896ab, "\x48\x8d\x45\xc7\x48\x89\x44\x24\x20\x48\x8d\x55\xff\x48\x8d\x4d\xdf\xe8\x3f\x78\x02\0", 22) ||
            std::memcmp(image + 0x14b0f00, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac", 24) ||
            MH_CreateHook(image + 0x14b0f00, reinterpret_cast<void*>(dispatch_prices<true>),
                          reinterpret_cast<void**>(&market_prices)) != MH_OK) return false;
    }
    if (mode & feature::modifiers) {
        const unsigned char head[] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,
            0x48,0x89,0x7c,0x24,0x18,0x4c,0x89,0x4c,0x24,0x20,0x55,0x48,0x8d,0xac,0x24,0x20,0xff,0xff,0xff};
        const unsigned char site[] = {0x48,0x8d,0x44,0x24,0x50,0x48,0x89,0x44,0x24,0x20,
            0x48,0x8d,0x54,0x24,0x68,0x48,0x8d,0x4c,0x24,0x30,0xe8,0xcb,0x45,0x01,0};
        modifier_caller = image + 0x15a50e5;
        if (std::memcmp(image + 0x15b96b0, head, sizeof(head)) ||
            std::memcmp(image + 0x15a50cc, site, sizeof(site)) ||
            MH_CreateHook(image + 0x15b96b0, reinterpret_cast<void*>(dispatch_modifiers),
                          reinterpret_cast<void**>(&modifiers)) != MH_OK) return false;
    }
    if (mode & feature::growth) {
        const unsigned char head[] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,
            0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20,0x41,0x56,0x48,0x81,0xec,0xb0,0x01,0x00,0x00};
        const unsigned char site[] = {0x48,0x8d,0x55,0x07,0x48,0x8d,0x4d,0xe7,0xe8,0xe7,0x80,0x04,0x00};
        growth_caller = image + 0xe6c179;
        if (std::memcmp(image + 0xeb4260, head, sizeof(head)) ||
            std::memcmp(image + 0xe6c16c, site, sizeof(site)) ||
            MH_CreateHook(image + 0xeb4260, reinterpret_cast<void*>(dispatch),
                          reinterpret_cast<void**>(&original)) != MH_OK) return false;
    }
    if (mode & feature::init_rows) {
        const unsigned char head[] = {0x48,0x8b,0xc1,0x85,0xd2,0x7e,0x76,0x48,0x83,0xc1,
            0x58,0x45,0x33,0xc9,0x66,0x90,0xc5,0xf9,0xef,0xc0,0xc5,0xfc,0x11,0x40};
        const unsigned char site[] = {0x48,0x03,0x4f,0x30,0xe8,0x42,0xb6,0x04,0x00};
        init_caller = image + 0xe6ccce;
        Init init = initialize<init96_baseline>;
        if (__builtin_cpu_supports("avx2")) init = initialize<init96>;
        if (std::memcmp(image + 0xeb8310, head, sizeof(head)) ||
            std::memcmp(image + 0xe6ccc5, site, sizeof(site)) ||
            MH_CreateHook(image + 0xeb8310, reinterpret_cast<void*>(init),
                          reinterpret_cast<void**>(&original_init)) != MH_OK) return false;
    }
    return true;
}

void stats(unsigned long long* out) {
    out[0] = runs.load(std::memory_order_relaxed);
    out[1] = changes.load(std::memory_order_relaxed);
    out[2] = initialized.load(std::memory_order_relaxed);
    out[3] = elapsed.load(std::memory_order_relaxed);
}

void price_stats(unsigned long long* out) {
    out[0] = price_runs.load(std::memory_order_relaxed);
    out[1] = price_changes.load(std::memory_order_relaxed);
    out[2] = market_changes.load(std::memory_order_relaxed);
}

void modifier_stats(unsigned long long* out) {
    out[0] = modifier_runs.load(std::memory_order_relaxed);
    out[1] = modifier_changes.load(std::memory_order_relaxed);
}

void construction_stats(unsigned long long* out) {
    out[0] = construction_changes.load(std::memory_order_relaxed);
}

#ifdef V3_PROFILE
unsigned long long schedule_changes() noexcept {
    return refined_batches.load(std::memory_order_relaxed);
}
#endif
} // namespace v3::growth
