#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include "market_delta_fast.hpp"
#include "market_rows.hpp"
#ifdef V3_PROFILE
#include "../scheduling/features.hpp"
#include "../diag/mp_gui_diag.hpp"
#endif
#include "state_trades_fast.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::state_trades_fast {
namespace {

using UpdateStateTradesFn = void (WINAPI*)(void*);
using HasTradeFn = std::uint8_t (WINAPI*)(const void*, const void*);
using GoodCostFn = std::int64_t* (WINAPI*)(const void*, std::int64_t*, const void*);
using EvalTradeSimFn = void (WINAPI*)(unsigned char*, unsigned char*);
using ResolveStateFn = void* (WINAPI*)(const void*);
using CalcTradeBaseFn = std::int64_t* (WINAPI*)(std::int64_t*, void*, const void*, std::uint8_t, const void*);
using AdjustTradeFn = std::int64_t* (WINAPI*)(void*, std::int64_t*, const void*, std::uint8_t, std::int64_t);

constexpr std::uintptr_t kRvaUpdateStateTrades = 0xde08e0u;
constexpr std::uintptr_t kRvaHasTrade = 0x941960u;
constexpr std::uintptr_t kRvaGoodCost = 0xdd6260u;
constexpr std::uintptr_t kRetDd6260SiteD1c6ff = 0xd1c6ffu;
constexpr std::uintptr_t kRetDd6260SiteDd7300 = 0xdd7300u;
constexpr std::uintptr_t kRetDd6260SiteDd5d57 = 0xdd5d57u;
constexpr std::uintptr_t kRvaEvalTradeSim = 0xda4650u;
constexpr std::uintptr_t kRvaCalcTradeBase = 0xc8c210u;
constexpr std::uintptr_t kRvaAdjustTrade = 0xdafb90u;
constexpr std::uintptr_t kRvaResolveState = 0x735760u;
constexpr std::uintptr_t kRvaMpFlag = 0x5c9d578u;
constexpr std::uint64_t kHitFlushMask = 63u;

UpdateStateTradesFn orig_de08e0 = nullptr;
HasTradeFn orig_941960 = nullptr;
GoodCostFn orig_dd6260 = nullptr;
EvalTradeSimFn orig_da4650 = nullptr;
ResolveStateFn fn_735760 = nullptr;
CalcTradeBaseFn fn_c8c210 = nullptr;
AdjustTradeFn fn_dafb90 = nullptr;
unsigned char* image = nullptr;
bool g_dd6260_extra_sites_ok = false;

ScopeState g_scope{};
alignas(64) std::atomic<unsigned long long> g_hits_941960{0};
alignas(64) std::atomic<unsigned long long> g_hits_dd6260{0};
#ifdef V3_PROFILE
bool g_p1_hooked = false;
#endif

template <typename T>
__attribute__((noinline)) T* alloc_tls_once() noexcept {
    struct Holder {
        T* p = nullptr;
        ~Holder() noexcept { delete p; }
    };
    thread_local Holder h{};
    if (!h.p) h.p = new (std::nothrow) T();
    return h.p;
}

template <typename Value, std::size_t Slots>
struct LocalCache {
    using Base = PairCache<Value, Slots>;
    using Table = std::conditional_t<Slots == kBoolCacheSlots, TradeBatch<Base>, Base>;
    std::uint64_t pending = 0;
    Table* table = nullptr;
    std::uint64_t seen = 1;

    Table* get() noexcept {
        // Cold-path allocation owns the destructor so hot TLS stays trivially destructible.
        if (!table) table = alloc_tls_once<Table>();
        if (!table) return nullptr;
        if (session_reset::changed(seen)) {
            if constexpr (Slots == kBoolCacheSlots) table->invalidate();
            else for (auto& slot : table->slots) slot.epoch = 0;
        }
        return table;
    }
};
static_assert(std::is_trivially_destructible_v<LocalCache<std::uint8_t, kBoolCacheSlots>>);
static_assert(std::is_trivially_destructible_v<LocalCache<std::int64_t, kValueCacheSlots>>);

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

inline std::uint8_t role() noexcept {
    return __atomic_load_n(image + kRvaMpFlag, __ATOMIC_ACQUIRE);
}

inline bool can_store(std::uint64_t epoch) noexcept {
    return g_scope.usable(role()) && epoch && g_scope.epoch() == epoch;
}

void WINAPI on_de08e0(void* self) {
    ScopeGuard guard(g_scope, role());
    orig_de08e0(self);
}

#ifdef V3_PROFILE
__attribute__((noinline))
#else
inline
#endif
std::uint8_t cached_941960(const void* market, const void* good) {
    auto* cache = tl_cache_941960.get();
    if (!cache) return orig_941960(market, good);
    const std::uint64_t epoch = g_scope.epoch();
    std::uint8_t cached = 0;
    if (cache->lookup(epoch, market, good, cached)) {
        record_hit(g_hits_941960, tl_cache_941960.pending);
        return cached;
    }
    const std::uint8_t result = orig_941960(market, good);
    if (can_store(epoch)) {
        cache->store(epoch, market, good, result);
    }
    return result;
}

std::uint8_t WINAPI on_941960(const void* market, const void* good) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(image));
    const auto mp_flag = role();
    if (gate_941960(g_scope.usable(mp_flag), mp_flag, ret_rva, market, good))
        return cached_941960(market, good);
    return orig_941960(market, good);
}

#ifdef V3_PROFILE
__attribute__((noinline))
#else
inline
#endif
std::int64_t* cached_dd6260(const void* state, std::int64_t* out, const void* good) {
    auto* cache = tl_cache_dd6260.get();
    if (!cache) return orig_dd6260(state, out, good);
    const std::uint64_t epoch = g_scope.epoch();
#ifdef V3_PROFILE
    if (epoch && feature::combined_schedule()) {
        auto& slot = cache->probe(state, good);
        if (slot.epoch == epoch && slot.a == state && slot.b == good) {
            *out = slot.value;
            record_hit(g_hits_dd6260, tl_cache_dd6260.pending);
            return out;
        }
        auto* res = orig_dd6260(state, out, good);
        if (res && can_store(epoch))
            cache->refresh(slot, epoch, state, good, *res);
        return res;
    }
#endif
    std::int64_t cached = 0;
    if (cache->lookup(epoch, state, good, cached)) {
        *out = cached;
        record_hit(g_hits_dd6260, tl_cache_dd6260.pending);
        return out;
    }
    std::int64_t* const res = orig_dd6260(state, out, good);
    if (res != nullptr && can_store(epoch)) {
        cache->store(epoch, state, good, *res);
    }
    return res;
}

std::int64_t* WINAPI on_dd6260(const void* state, std::int64_t* out, const void* good) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(image));
    const auto mp_flag = role();
    const bool known_extra = g_dd6260_extra_sites_ok &&
        (ret_rva == kRetDd6260SiteD1c6ff ||
         ret_rva == kRetDd6260SiteDd7300 ||
         ret_rva == kRetDd6260SiteDd5d57);
    const std::uintptr_t gate_ret = known_extra ? kRetDd6260Site : ret_rva;
    if (gate_dd6260(g_scope.usable(mp_flag), mp_flag, gate_ret, state, out, good))
        return cached_dd6260(state, out, good);
    return orig_dd6260(state, out, good);
}

void WINAPI on_da4650(unsigned char* rec, unsigned char* maps) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(image));
    const auto mp_flag = role();
    if (!gate_da4650(mp_flag, ret_rva, rec, maps)) {
        orig_da4650(rec, maps);
        return;
    }

    const auto sim_flag = market_delta_fast::load_pod<std::int32_t>(rec + kTradeRecSimFlagOff);
    const auto* good = market_delta_fast::load_pod<const unsigned char*>(rec + kTradeRecGoodOff);
    if (sim_flag != 1 || good == nullptr) {
        orig_da4650(rec, maps);
        return;
    }

    void* const state = fn_735760(rec + kTradeRecStateHandleOff);
    if (state == nullptr) {
        orig_da4650(rec, maps);
        return;
    }

    const auto is_import = market_delta_fast::load_pod<std::uint8_t>(rec + kTradeRecIsImportOff);
    const auto delta = market_delta_fast::load_pod<std::int64_t>(rec + kTradeRecDeltaOff);
    const auto good_id = (delta != 0 && is_import <= 1)
        ? market_delta_fast::load_pod<std::int32_t>(good + kGoodIdOff)
        : std::int32_t{0};

    std::int64_t tmp = 0;
    {
        P1RestoreGuard guard;
        const P1Status status = p1_try_apply(maps, good_id, is_import, delta, guard);
        if (status != P1Status::applied && status != P1Status::noop) {
            orig_da4650(rec, maps);
            return;
        }
        fn_c8c210(&tmp, state, good, is_import, maps);
        fn_dafb90(static_cast<unsigned char*>(state) + kStateP18Off, &tmp, good, is_import, tmp);
    }

    market_delta_fast::store_pod(rec + kTradeRecOutVolumeOff, tmp);
    market_delta_fast::store_pod(rec + kTradeRecOutScoreOff,
                                 market_delta_fast::fixed_mul_100k(tmp, delta));
}

void prepare_p1(unsigned char* base) noexcept {
    char opt[8]{};
    const DWORD n = GetEnvironmentVariableA("V3PERF_STATE_TRADES_P1", opt, sizeof(opt));
    if (n > 0 && n < sizeof(opt) && !p1_enabled_from_env(opt)) return;

    if (!matches(base, kRvaEvalTradeSim,
                 "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x81\xec\xb0\x02\x00\x00\x48\x8b\xea") ||
        !matches(base, kRvaCalcTradeBase,
                 "\x48\x89\x5c\x24\x20\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec") ||
        !matches(base, kRvaAdjustTrade,
                 "\x40\x53\x56\x57\x41\x56\x48\x83\xec\x38\x49\x0f\xbf\x40\x44\x4c\x8b\xf2\x4c\x89\x64\x24\x70\x45") ||
        !matches(base, kRvaResolveState,
                 "\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") ||
        !matches(base, 0xda4622u,
                 "\xe8\x29\x00\x00\x00\x49\x8b\xd7\x49\x8b\xce")) {
        return;
    }

    fn_735760 = reinterpret_cast<ResolveStateFn>(base + kRvaResolveState);
    fn_c8c210 = reinterpret_cast<CalcTradeBaseFn>(base + kRvaCalcTradeBase);
    fn_dafb90 = reinterpret_cast<AdjustTradeFn>(base + kRvaAdjustTrade);
    if (MH_CreateHook(base + kRvaEvalTradeSim, reinterpret_cast<void*>(on_da4650),
                      reinterpret_cast<void**>(&orig_da4650)) != MH_OK) {
        orig_da4650 = nullptr;
        fn_735760 = nullptr;
        fn_c8c210 = nullptr;
        fn_dafb90 = nullptr;
        return;
    }
#ifdef V3_PROFILE
    g_p1_hooked = true;
#endif
}

#ifdef V3_PROFILE
using Count = std::atomic<unsigned long long>;
struct alignas(64) QueryStats {
    Count cold{}, equal{}, different{}, discarded{}, outside{};
    Count sampled{}, ticks{}, repeat_samples{}, repeat_ticks{}, simple{}, unexpected{};
};
struct TradeStats {
    Count rounds{}, ticks{}, discarded{};
    QueryStats market, cost;
};
TradeStats totals[2];
ReviewRound round;
std::atomic<long long> review_hz{};

inline long long now() {
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    return qpc.QuadPart;
}

inline std::uint64_t ticket() {
    return round.ticket(g_scope, role(), mp_gui_diag::week_live.load(std::memory_order_acquire));
}

void WINAPI review_trade(void* self) {
    ScopeGuard guard(g_scope);
    const auto who = role();
    round.begin(g_scope, who, mp_gui_diag::week_live.load(std::memory_order_acquire));
    const auto epoch = ticket();
    const auto start = now();
    orig_de08e0(self);
    const auto end = now();
    if (who != 1 && who != 2) return;
    auto& stats = totals[who - 1];
    if (epoch && ticket() == epoch && start > 0 && end >= start) {
        stats.ticks += end - start;
        ++stats.rounds;
    } else ++stats.discarded;
}

// The diagnostic detours never feed a table value to the game. Compare the
// actual output on every supported lookup. Clock only an independent 1/256.
template<class Cache, class Call>
auto review_query(QueryStats TradeStats::*path, Cache& cache, const void* a, const void* b,
                  std::int64_t* out, Call original) {
    const auto who = role();
    const auto token = mp_gui_diag::week_live.load(std::memory_order_acquire);
    const auto epoch = round.ticket(g_scope, who, token);
    if ((who != 1 && who != 2) || !token || token == UINT64_MAX) return original();
    auto& stats = totals[who - 1].*path;
    if (!epoch || !a || !b) {
        ++stats.outside;
        return original();
    }
    thread_local std::uint32_t seed = GetCurrentThreadId() | 1u;
    const bool sample = mp_gui_diag::sample_remove(seed);
    constexpr bool cost = std::is_pointer_v<decltype(original())>;
    int expected = -1;
    if constexpr (!cost) {
        if (sample) {
            // 941975 / 94197f reject the good before accessing the market.
            if ((static_cast<const unsigned char*>(b)[0x40] & 3u) != 2) expected = 0;
            else {
                std::int32_t count;
                std::memcpy(&count, static_cast<const unsigned char*>(a) + 0x454, sizeof(count));
                if (!count) expected = 1;
            }
        }
    }
    const auto start = sample ? now() : 0;
    const auto native = original();
    const auto end = sample ? now() : 0;
    if (ticket() != epoch || (sample && (start <= 0 || end < start))) {
        ++stats.discarded;
        return native;
    }
    auto* const table = cache.get();
    if (!table) {
        ++stats.discarded;
        return native;
    }
    Match match;
    if constexpr (cost) {
        if (!native || native != out) {
            ++stats.discarded;
            return native;
        }
        match = compare(*table, epoch, a, b, *native);
    } else {
        match = compare(*table, epoch, a, b, native);
    }
    if (match == Match::cold) ++stats.cold;
    else if (match == Match::equal) ++stats.equal;
    else ++stats.different;
    if (sample) {
        ++stats.sampled;
        stats.ticks += end - start;
        if (match == Match::equal) {
            ++stats.repeat_samples;
            stats.repeat_ticks += end - start;
        }
        if constexpr (!cost) {
            if (expected >= 0) {
                ++stats.simple;
                if (native != expected) ++stats.unexpected;
            }
        }
    }
    return native;
}

std::uint8_t WINAPI review_market(const void* market, const void* good) {
    const auto rva = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
                     reinterpret_cast<std::uintptr_t>(image);
    auto call = [&] { return orig_941960(market, good); };
    if (rva != kRet941960SiteA && rva != kRet941960SiteB) return call();
    return review_query(&TradeStats::market, tl_cache_941960, market, good, nullptr, call);
}

std::int64_t* WINAPI review_cost(const void* state, std::int64_t* out, const void* good) {
    auto call = [&] { return orig_dd6260(state, out, good); };
    if (!out || __builtin_return_address(0) != image + kRetDd6260Site) return call();
    return review_query(&TradeStats::cost, tl_cache_dd6260, state, good, out, call);
}
#endif

} // namespace

void reset_session() noexcept {
    g_scope.trade_epoch.fetch_add(1, std::memory_order_acq_rel);
}

#ifdef V3_PROFILE
bool prepare_review(unsigned char* base, std::uint64_t mode, bool record) {
    constexpr auto paired = feature::smart_pace | feature::queue_eval_fast |
                            feature::mp_resync_guard | feature::mp_join_fast;
    wchar_t opt[2]{};
    if (!record || mode != paired || GetEnvironmentVariableW(L"V3PERF_TRADE_REVIEW", opt, 2) != 1 ||
        opt[0] != L'1') return true;
    LARGE_INTEGER hz;
    if (!QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0) return false;
    review_hz.store(hz.QuadPart);
    if (prepare(base, true)) return true;
    review_hz.store(0);
    return false;
}

std::size_t review_summary(char* buf, std::size_t cap) {
    const auto hz = review_hz.load();
    if (!hz || !buf || !cap) return 0;
    const auto ms = [hz](const Count& ticks) {
        return static_cast<double>(ticks.load()) * 1000.0 / static_cast<double>(hz);
    };
    std::size_t pos = 0;
    for (unsigned who : {1u, 2u}) {
        const auto& all = totals[who - 1];
        if (!all.rounds && !all.discarded && role() != who) continue;
        for (const auto* s : {&all.market, &all.cost}) {
            const auto n = std::snprintf(buf + pos, cap - pos,
                "[trade_review] role=%u path=%s rounds=%llu scope_ms=%.3f dropped=%llu "
                "cold=%llu equal=%llu different=%llu discarded=%llu outside=%llu "
                "sampled=%llu sample_ms=%.4f repeat_samples=%llu repeat_ms=%.4f simple=%llu unexpected=%llu\n",
                who, s == &all.market ? "941960" : "dd6260", all.rounds.load(), ms(all.ticks),
                all.discarded.load(), s->cold.load(), s->equal.load(), s->different.load(),
                s->discarded.load(), s->outside.load(), s->sampled.load(), ms(s->ticks),
                s->repeat_samples.load(), ms(s->repeat_ticks), s->simple.load(), s->unexpected.load());
            if (n < 0 || static_cast<std::size_t>(n) >= cap - pos) {
                buf[pos] = '\0';
                return pos;
            }
            pos += static_cast<std::size_t>(n);
        }
    }
    return pos;
}

void p1_stats(P1Stats* out) {
    if (!out) return;
    *out = P1Stats{};
}

std::size_t p1_summary(char* buf, std::size_t cap) {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(buf, cap, "[state_trades_p1] enabled=%u\n",
                                g_p1_hooked ? 1u : 0u);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}
#endif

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

    // Verified extra 0xdd6260 call sites (0xd1c6fa/0xdd72fb/0xdd5d52 -> ret +5).
    g_dd6260_extra_sites_ok =
        matches(base, kRetDd6260SiteD1c6ff - 5u, "\xe8\x61\x9b\x0b\x00") &&
        matches(base, kRetDd6260SiteDd7300 - 5u, "\xe8\x60\xef\xff\xff") &&
        matches(base, kRetDd6260SiteDd5d57 - 5u, "\xe8\x09\x05\x00\x00");

    const std::uintptr_t hooks[3] = {kRvaUpdateStateTrades, kRvaHasTrade, kRvaGoodCost};
    void* detours[3] = {
        reinterpret_cast<void*>(on_de08e0),
        reinterpret_cast<void*>(on_941960),
        reinterpret_cast<void*>(on_dd6260),
    };
#ifdef V3_PROFILE
    if (review_hz.load()) {
        detours[0] = reinterpret_cast<void*>(review_trade);
        detours[1] = reinterpret_cast<void*>(review_market);
        detours[2] = reinterpret_cast<void*>(review_cost);
    }
#endif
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
    // Optional P1 hook: any signature/env/hook miss skips 0xda4650 without failing the 3 core hooks.
#ifdef V3_PROFILE
    if (review_hz.load(std::memory_order_relaxed) == 0)
#endif
    prepare_p1(base);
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
