#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include "market_rows.hpp"
#ifdef V3_PROFILE
#include "../scheduling/features.hpp"
#endif
#include "state_trades_fast.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::state_trades_fast {
namespace {

using UpdateStateTradesFn = void (WINAPI*)(void*);
using HasTradeFn = std::uint8_t (WINAPI*)(const void*, const void*);
using GoodCostFn = std::int64_t* (WINAPI*)(const void*, std::int64_t*, const void*);

constexpr std::uintptr_t kRvaUpdateStateTrades = 0xde08e0u;
constexpr std::uintptr_t kRvaHasTrade = 0x941960u;
constexpr std::uintptr_t kRvaGoodCost = 0xdd6260u;
constexpr std::uintptr_t kRvaMpFlag = 0x5c9d578u;
constexpr std::uint64_t kHitFlushMask = 63u;

UpdateStateTradesFn orig_de08e0 = nullptr;
HasTradeFn orig_941960 = nullptr;
GoodCostFn orig_dd6260 = nullptr;
unsigned char* image = nullptr;

ScopeState g_scope{};
alignas(64) std::atomic<unsigned long long> g_hits_941960{0};
alignas(64) std::atomic<unsigned long long> g_hits_dd6260{0};

template <typename Value, std::size_t Slots>
struct LocalCache {
    using Base = PairCache<Value, Slots>;
    using Table = std::conditional_t<Slots == kBoolCacheSlots, TradeBatch<Base>, Base>;
    std::uint64_t pending = 0;
    Table* table = nullptr;
    std::uint64_t seen = 1;

    Table& get() noexcept {
        thread_local Table storage{};
        // Cache the MinGW TLS address only on the owning thread. Stats need no table.
        if (!table) table = &storage;
        if (session_reset::changed(seen)) {
            if constexpr (Slots == kBoolCacheSlots) table->invalidate();
            else for (auto& slot : table->slots) slot.epoch = 0;
        }
        return *table;
    }
};

thread_local LocalCache<std::uint8_t, kBoolCacheSlots> tl_cache_941960{};
thread_local LocalCache<std::int64_t, kValueCacheSlots> tl_cache_dd6260{};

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

void WINAPI on_de08e0(void* self) {
    ScopeGuard guard(g_scope);
    orig_de08e0(self);
}

#ifdef V3_PROFILE
__attribute__((noinline))
#else
inline
#endif
std::uint8_t cached_941960(const void* market, const void* good) {
    auto& cache = tl_cache_941960.get();
    const std::uint64_t epoch = g_scope.epoch();
    std::uint8_t cached = 0;
    if (cache.lookup(epoch, market, good, cached)) {
        record_hit(g_hits_941960, tl_cache_941960.pending);
        return cached;
    }
    const std::uint8_t result = orig_941960(market, good);
    if (epoch != 0 && g_scope.epoch() == epoch) {
        cache.store(epoch, market, good, result);
    }
    return result;
}

std::uint8_t WINAPI on_941960(const void* market, const void* good) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(image));
    const std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
#ifdef V3_PROFILE
    if (mp_flag) return orig_941960(market, good);
#endif
    if (gate_941960(g_scope.active(), mp_flag, ret_rva, market, good))
        return cached_941960(market, good);
    return orig_941960(market, good);
}

#ifdef V3_PROFILE
__attribute__((noinline))
#else
inline
#endif
std::int64_t* cached_dd6260(const void* state, std::int64_t* out, const void* good) {
    auto& cache = tl_cache_dd6260.get();
    const std::uint64_t epoch = g_scope.epoch();
#ifdef V3_PROFILE
    if (epoch && feature::combined_schedule()) {
        auto& slot = cache.probe(state, good);
        if (slot.epoch == epoch && slot.a == state && slot.b == good) {
            *out = slot.value;
            record_hit(g_hits_dd6260, tl_cache_dd6260.pending);
            return out;
        }
        auto* res = orig_dd6260(state, out, good);
        if (res && g_scope.active() && g_scope.epoch() == epoch &&
            !__atomic_load_n(image + kRvaMpFlag, __ATOMIC_ACQUIRE))
            cache.refresh(slot, epoch, state, good, *res);
        return res;
    }
#endif
    std::int64_t cached = 0;
    if (cache.lookup(epoch, state, good, cached)) {
        *out = cached;
        record_hit(g_hits_dd6260, tl_cache_dd6260.pending);
        return out;
    }
    std::int64_t* const res = orig_dd6260(state, out, good);
    if (res != nullptr && epoch != 0 && g_scope.epoch() == epoch) {
        cache.store(epoch, state, good, *res);
    }
    return res;
}

std::int64_t* WINAPI on_dd6260(const void* state, std::int64_t* out, const void* good) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(image));
    const std::uint8_t mp_flag = __atomic_load_n(image + kRvaMpFlag, __ATOMIC_RELAXED);
#ifdef V3_PROFILE
    if (mp_flag) return orig_dd6260(state, out, good);
#endif
    if (gate_dd6260(g_scope.active(), mp_flag, ret_rva, state, out, good))
        return cached_dd6260(state, out, good);
    return orig_dd6260(state, out, good);
}

} // namespace

void reset_session() noexcept {
    g_scope.trade_epoch.fetch_add(1, std::memory_order_acq_rel);
}

bool prepare(unsigned char* base, bool enable_cache) {
    if (!enable_cache) return true;
    if (!base) return false;
    image = base;

    if (!matches(base, kRvaUpdateStateTrades,
                 "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x00\xee\xff\xff") ||
        !matches(base, kRvaHasTrade,
                 "\x4c\x8b\xdc\x41\x54\x41\x55\x48\x83\xec\x68\x0f\xb6\x42\x40\x4c\x8b\xe2\x4c\x8b\xe9\xa8\x02\x0f") ||
        !matches(base, 0xdd6b9eu,
                 "\xe8\xbd\xad\xb6\xff\x84\xc0\x0f\x84\xc8") ||
        !matches(base, 0xdd7228u,
                 "\xe8\x33\xa7\xb6\xff\x34\x01\x75\x59\x84") ||
        !matches(base, kRvaGoodCost,
                 "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x48\x8b\x89\x28\x19\x00\x00\x48\x8b\xfa\x49\x8b\x58\x50") ||
        !matches(base, 0xda43a7u,
                 "\xe8\xb4\x1e\x03\x00\x4c\x8b\x00\x4d\x89\x46\x38")) {
        return false;
    }

    const std::uintptr_t hooks[3] = {kRvaUpdateStateTrades, kRvaHasTrade, kRvaGoodCost};
    void* const detours[3] = {
        reinterpret_cast<void*>(on_de08e0),
        reinterpret_cast<void*>(on_941960),
        reinterpret_cast<void*>(on_dd6260),
    };
    void** const origs[3] = {
        reinterpret_cast<void**>(&orig_de08e0),
        reinterpret_cast<void**>(&orig_941960),
        reinterpret_cast<void**>(&orig_dd6260),
    };

    for (std::size_t i = 0; i < 3; ++i) {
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

void stats(unsigned long long* out) {
    if (!out) return;
    // An inactive hook has no hits. Avoid first-use MinGW TLS allocation during DLL detach.
    if (!image) { out[0] = out[1] = 0; return; }
    out[0] = g_hits_941960.load(std::memory_order_relaxed) + tl_cache_941960.pending;
    out[1] = g_hits_dd6260.load(std::memory_order_relaxed) + tl_cache_dd6260.pending;
}

} // namespace v3::state_trades_fast
