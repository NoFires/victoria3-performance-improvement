#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "invest_eval_fast.hpp"

extern "C" {
void* g_v3_invest_eval_orig = nullptr;
void* g_v3_invest_eval_exit = nullptr;
unsigned char v3_invest_eval_entry(unsigned char* rbp,
                                   unsigned char* r13,
                                   std::int64_t old_scale_r14,
                                   std::int64_t new_scale_rsi,
                                   std::int64_t scale_r15) noexcept;
}

namespace v3::invest_eval_fast {
namespace {

using market_delta_fast::load_pod;
using market_delta_fast::store_pod;

using GetGoodsDbFn = unsigned char** (WINAPI*)();
using IsValidGoodIdFn = std::uint8_t (WINAPI*)(std::int32_t);
using QueryMinFn = std::int64_t* (WINAPI*)(unsigned char*, std::int64_t*,
                                           const unsigned char*, const void*, const void*);
using CalcDemandDiffFn = std::int64_t* (WINAPI*)(std::int64_t*, const unsigned char*,
                                                 unsigned char*, const void*,
                                                 const void*, const void*);
using InitPriceCtxFn = void* (WINAPI*)(unsigned char*, unsigned char*, const unsigned char*);
using ApplyOrdersFn = void (WINAPI*)(unsigned char*, std::int64_t, std::int64_t);
using FinalizePriceFn = std::int64_t* (WINAPI*)(unsigned char*, std::int64_t*);
using ResolveByIdFn = unsigned char* (WINAPI*)(const std::uint32_t*);
using ExtraValFn = std::int64_t* (WINAPI*)(unsigned char*, std::int64_t*, const unsigned char*);
using BoolVfn = std::uint8_t (WINAPI*)(void*);

GetGoodsDbFn fn_get_goods_db = nullptr;
IsValidGoodIdFn fn_is_valid_good_id = nullptr;
QueryMinFn fn_query_min = nullptr;
CalcDemandDiffFn fn_calc_demand_diff = nullptr;
InitPriceCtxFn fn_init_price_ctx = nullptr;
ApplyOrdersFn fn_apply_orders = nullptr;
FinalizePriceFn fn_finalize_price = nullptr;
ResolveByIdFn fn_resolve_state_market = nullptr;
ResolveByIdFn fn_resolve_country = nullptr;
ResolveByIdFn fn_resolve_market = nullptr;
ExtraValFn fn_market_extra_val = nullptr;
ExtraValFn fn_state_extra_val = nullptr;

unsigned char* g_image = nullptr;
bool g_enabled = false;
bool g_shadow = false;
PrologueGuard g_prologue_guard{};
std::atomic<std::uint8_t> g_ext_hook_detected{0};
std::atomic<std::uint8_t> g_shadow_tripped{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
std::atomic<std::uint32_t> g_first_diff_mask{0};

#ifdef V3_PROFILE
std::atomic<unsigned long long> g_calls{0};
std::atomic<unsigned long long> g_goods{0};
std::atomic<unsigned long long> g_fallbacks{0};
#endif

bool read_env(const char* name, char* out, DWORD cap) noexcept {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const DWORD n = GetEnvironmentVariableA(name, out, cap);
    if (n == 0u || n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

std::int64_t cb_query_min(unsigned char* state, const unsigned char* good,
                          const void* map_b, const void* map_a) noexcept {
    std::int64_t tmp = 0;
    std::int64_t* const p = fn_query_min(state, &tmp, good, map_b, map_a);
    return p ? *p : tmp;
}

std::int64_t cb_calc_demand_diff(const unsigned char* good, unsigned char* state,
                                 const void* out_map_b, const void* state_ce8,
                                 const void* state_d88) noexcept {
    std::int64_t tmp = 0;
    std::int64_t* const p = fn_calc_demand_diff(&tmp, good, state, out_map_b, state_ce8, state_d88);
    return p ? *p : tmp;
}

bool cb_is_obj_valid(void* obj) noexcept {
    auto* const vtbl = load_pod<void* const*>(obj);
    return reinterpret_cast<BoolVfn>(vtbl[1])(obj) != 0u;
}

unsigned char* cb_resolve_market(unsigned char* state) noexcept {
    std::uint32_t market_id = 0;
    if (state[kStateFlag1230Off] != 0u) {
        const auto alt_id = load_pod<std::uint32_t>(state + kStateAltMarketIdOff);
        if (alt_id != 0xffffffffu) {
            unsigned char* const alt = fn_resolve_state_market(&alt_id);
            market_id = load_pod<std::uint32_t>(alt + kAltMarketIdOff);
            return fn_resolve_market(&market_id);
        }
    }
    const auto owner_id = load_pod<std::uint32_t>(state + kStateOwnerIdOff);
    unsigned char* const country = fn_resolve_country(&owner_id);
    market_id = load_pod<std::uint32_t>(country + kCountryMarketIdOff);
    return fn_resolve_market(&market_id);
}

std::int64_t cb_query_market_extra(unsigned char* market_plus_18,
                                   const unsigned char* good) noexcept {
    std::int64_t tmp = 0;
    std::int64_t* const p = fn_market_extra_val(market_plus_18, &tmp, good);
    return p ? *p : tmp;
}

std::int64_t cb_query_state_extra(unsigned char* state_plus_18,
                                  const unsigned char* good) noexcept {
    std::int64_t tmp = 0;
    std::int64_t* const p = fn_state_extra_val(state_plus_18, &tmp, good);
    return p ? *p : tmp;
}

std::int64_t cb_finalize_price(unsigned char* price_ctx) noexcept {
    std::int64_t tmp = 0;
    std::int64_t* const p = fn_finalize_price(price_ctx, &tmp);
    return p ? *p : tmp;
}

LoopCallbacks make_callbacks() noexcept {
    LoopCallbacks cb{};
    cb.empty_map = load_pod<void*>(g_image + kRvaEmptyMapPtr);
    cb.price_ctx_vtbl = g_image + kRvaPriceCtxVtbl;
    cb.empty_good_ptr = load_pod<void*>(g_image + kRvaEmptyGoodPtr);
    cb.query_min = &cb_query_min;
    cb.calc_demand_diff = &cb_calc_demand_diff;
    cb.is_obj_valid = &cb_is_obj_valid;
    cb.resolve_market = &cb_resolve_market;
    cb.query_market_extra = &cb_query_market_extra;
    cb.query_state_extra = &cb_query_state_extra;
    cb.finalize_price = &cb_finalize_price;
    return cb;
}

std::int64_t read_goods_map_val_ref(const unsigned char* map_base, std::int32_t good_id) noexcept {
    if (fn_is_valid_good_id(good_id) == 0u) return 0LL;
    const auto uid = static_cast<std::uint32_t>(good_id);
    const std::uint64_t word = load_pod<std::uint64_t>(
        map_base + kGoodsMapBitsOff + static_cast<std::size_t>(uid >> 6) * 8u);
    if ((word & (1ULL << (uid & 63u))) == 0ULL) return 0LL;
    const auto* const vals = load_pod<const std::int64_t*>(map_base + kGoodsMapValsOff);
    return vals[static_cast<std::int64_t>(good_id)];
}

// Reference loop invoking real native 0x1489980 / 0xc8d450 / 0xc8d8a0 / 0xc8cfa0.
// Enabled in Release as well so V3PERF_INVEST_EVAL_SHADOW=1 can verify parity live.
void eval_loop_ref(unsigned char* rbp,
                   unsigned char* r13,
                   std::int64_t old_scale_r14,
                   std::int64_t new_scale_rsi,
                   std::int64_t scale_r15,
                   const LoopCallbacks& cb) noexcept {
    const auto* const* const it_begin = load_pod<const unsigned char* const*>(rbp + kRbpItOff);
    const auto* const* const it_end = load_pod<const unsigned char* const*>(rbp + kRbpEndOff);
    unsigned char* const input = load_pod<unsigned char*>(rbp + kRbpInputPtrOff);
    unsigned char* const state = load_pod<unsigned char*>(input + 0x00u);
    const bool need_demand_diff = (load_pod<std::int32_t>(input + 0x18u) == 0);
    const void* const state_ce8 = load_pod<const void*>(rbp + kRbpArgStateCe8Off);
    const void* const state_d88 = load_pod<const void*>(rbp + kRbpArgStateD88Off);
    const unsigned char* const out_map_b = rbp + kRbpOutMapBOff;
    const unsigned char* const out_map_a = rbp + kRbpOutMapAOff;
    const unsigned char* const map_a = rbp + kRbpMapAOff;
    const unsigned char* const map_b = rbp + kRbpMapBOff;
    unsigned char* const price_ctx = rbp + kRbpPriceCtxOff;

    for (const auto* const* it = it_begin; it != it_end; ++it) {
        const unsigned char* const good = *it;
        const std::int32_t good_id = load_pod<std::int32_t>(good + kGoodIdOff);

        const std::int64_t a = read_goods_map_val_ref(map_a, good_id);
        const std::int64_t b = read_goods_map_val_ref(map_b, good_id);
        StepADeltas d{};
        d.b_val = b;
        d.old_a = market_delta_fast::fixed_mul_100k(old_scale_r14, a);
        d.old_b = market_delta_fast::fixed_mul_100k(old_scale_r14, b);
        d.new_a = market_delta_fast::fixed_mul_100k(new_scale_rsi, a);
        d.new_b = market_delta_fast::fixed_mul_100k(new_scale_rsi, b);
        d.delta_a = wrap_sub(d.new_a, d.old_a);
        d.delta_b = wrap_sub(d.new_b, d.old_b);
        if (d.delta_a == 0LL && d.delta_b == 0LL) {
            continue;
        }

        const std::int64_t qmin0 = cb.query_min(state, good, cb.empty_map, cb.empty_map);
        if (qmin0 < load_pod<std::int64_t>(r13 + kR13Min0Off)) {
            store_pod<std::int64_t>(r13 + kR13Min0Off, qmin0);
        }

        const std::int64_t qmin1 = cb.query_min(state, good, out_map_b, out_map_a);
        if (qmin1 < load_pod<std::int64_t>(r13 + kR13Min1Off)) {
            store_pod<std::int64_t>(r13 + kR13Min1Off, qmin1);
        }

        const std::int64_t demand_diff = need_demand_diff
            ? cb.calc_demand_diff(good, state, out_map_b, state_ce8, state_d88)
            : 0LL;

        fn_init_price_ctx(price_ctx, state, good);

        const std::int64_t m1 = read_goods_map_val_ref(r13 + kR13Map1Off, good_id);
        const std::int64_t m2 = read_goods_map_val_ref(r13 + kR13Map2Off, good_id);
        store_pod<std::int64_t>(
            rbp + kRbpAcc288Off,
            clamp_nonneg(wrap_add(load_pod<std::int64_t>(rbp + kRbpAcc288Off), m1)));
        store_pod<std::int64_t>(
            rbp + kRbpAcc290Off,
            clamp_nonneg(wrap_add(load_pod<std::int64_t>(rbp + kRbpAcc290Off), m2)));

        const std::int64_t m3 = read_goods_map_val_ref(r13 + kR13Map3Off, good_id);
        const std::int64_t m4 = read_goods_map_val_ref(r13 + kR13Map4Off, good_id);
        fn_apply_orders(price_ctx, m4, m3);
        const std::int64_t p_old = cb.finalize_price(price_ctx);

        fn_apply_orders(price_ctx, d.delta_b, wrap_add(demand_diff, d.delta_a));
        const std::int64_t p_new = cb.finalize_price(price_ctx);

        const std::int64_t b_ref = read_goods_map_val_ref(map_b, good_id);
        d.b_val = b_ref;
        step_d_accumulate(r13, d, p_old, p_new, good_base_price_scaled(good), scale_r15);
    }

    store_pod<const unsigned char* const*>(rbp + kRbpItOff, it_end);
}

// Naked x64 stub at 0x0c87400 (C4):
// On entry from 0x0c86710, rsp is 16B-aligned (7 pushes + sub rsp, 0x500).
// Pushing 7 volatile GPRs (56B) + sub rsp, 0x28 (40B) = 96B keeps rsp 16B-aligned
// for the Win64 call without touching 0x0c86710's frame. Both exit branches restore
// all 7 GPRs so orig_c87400 sees exact live registers (rcx=[rbp-0x38], rdi=0xffffffff4afb0ccd,
// rbx, rsi, rbp, r12..r15) and 0x0c885a3 sees exact preserved frame/registers.
__attribute__((naked)) void hook_c87400() {
    __asm__ __volatile__(
        "pushq %%rax\n\t"
        "pushq %%rcx\n\t"
        "pushq %%rdx\n\t"
        "pushq %%r8\n\t"
        "pushq %%r9\n\t"
        "pushq %%r10\n\t"
        "pushq %%r11\n\t"
        "subq  $0x28, %%rsp\n\t"
        "movq  %%rbp, %%rcx\n\t"
        "movq  %%r13, %%rdx\n\t"
        "movq  %%r14, %%r8\n\t"
        "movq  %%rsi, %%r9\n\t"
        "movq  %%r15, 0x20(%%rsp)\n\t"
        "call  v3_invest_eval_entry\n\t"
        "testb %%al, %%al\n\t"
        "jz    1f\n\t"
        "addq  $0x28, %%rsp\n\t"
        "popq  %%r11\n\t"
        "popq  %%r10\n\t"
        "popq  %%r9\n\t"
        "popq  %%r8\n\t"
        "popq  %%rdx\n\t"
        "popq  %%rcx\n\t"
        "popq  %%rax\n\t"
        "jmp   *g_v3_invest_eval_exit(%%rip)\n\t"
        "1:\n\t"
        "addq  $0x28, %%rsp\n\t"
        "popq  %%r11\n\t"
        "popq  %%r10\n\t"
        "popq  %%r9\n\t"
        "popq  %%r8\n\t"
        "popq  %%rdx\n\t"
        "popq  %%rcx\n\t"
        "popq  %%rax\n\t"
        "jmp   *g_v3_invest_eval_orig(%%rip)\n\t"
        :
        :
        : "memory");
}

} // namespace

bool prepare(unsigned char* base, bool enable) {
    g_image = base;
    g_enabled = false;
    g_shadow = false;
    g_prologue_guard = {};
    g_ext_hook_detected.store(0u, std::memory_order_relaxed);
    g_shadow_tripped.store(0u, std::memory_order_relaxed);
    g_shadow_checked.store(0u, std::memory_order_relaxed);
    g_shadow_mismatches.store(0u, std::memory_order_relaxed);
    g_first_diff_mask.store(0u, std::memory_order_relaxed);
    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_INVEST_EVAL_FAST", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }

    if (read_env("V3PERF_INVEST_EVAL_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }

    // Graceful degradation (return true with g_enabled=false) so a sig mismatch
    // (e.g., wall_profile hooking 0xc86710) or MH_CreateHook failure never rolls back other hooks.
    if (!matches(base, kRvaParentFn, kSigParentFn) ||
        !matches(base, kRvaLoopEntry, kSigLoopEntry) ||
        !matches(base, kRvaLoopExit, kSigLoopExit) ||
        !matches(base, kRvaGetGoodsDb, kSigGetGoodsDb) ||
        !matches(base, kRvaIsValidGoodId, kSigIsValidGoodId) ||
        !matches(base, kRvaQueryMin, kSigQueryMin) ||
        !matches(base, kRvaQueryMinBody, kSigQueryMinBody) ||
        !matches(base, kRvaQueryMinSell, kSigQueryMinSell) ||
        !matches(base, kRvaQueryMinBuy, kSigQueryMinBuy) ||
        !matches(base, kRvaCalcDemandDiff, kSigCalcDemandDiff) ||
        !matches(base, kRvaInitPriceCtx, kSigInitPriceCtx) ||
        !matches(base, kRvaInitMarketCtx, kSigInitMarketCtx) ||
        !matches(base, kRvaApplyOrders, kSigApplyOrders) ||
        !matches(base, kRvaFinalizePrice, kSigFinalizePrice) ||
        !matches(base, kRvaPriceHelperA, kSigPriceHelperA) ||
        !matches(base, kRvaPriceHelperB, kSigPriceHelperB) ||
        !matches(base, kRvaPriceHelperMin, kSigPriceHelperMin) ||
        !matches(base, kRvaShortageHelper, kSigShortageHelper) ||
        !matches(base, kRvaMaxPrice, kSigMaxPrice) ||
        !matches(base, kRvaMinPrice, kSigMinPrice) ||
        !matches(base, kRvaResolveStateMarket, kSigResolveStateMarket) ||
        !matches(base, kRvaResolveCountry, kSigResolveCountry) ||
        !matches(base, kRvaResolveMarket, kSigResolveMarket) ||
        !matches(base, kRvaMarketExtraVal, kSigMarketExtraVal) ||
        !matches(base, kRvaMarketExtraBody, kSigMarketExtraBody) ||
        !matches(base, kRvaStateExtraVal, kSigStateExtraVal) ||
        !matches(base, kRvaStateExtraBody, kSigStateExtraBody) ||
        !call_rel32_matches(base, kSiteCallQueryMin0, kRvaQueryMin) ||
        !call_rel32_matches(base, kSiteCallQueryMin1, kRvaQueryMin) ||
        !call_rel32_matches(base, kSiteCallStateExtra, kRvaStateExtraVal) ||
        !call_rel32_matches(base, kSiteCallMarketExtra, kRvaMarketExtraVal) ||
        !call_rel32_matches(base, kSiteCallQueryMinSell, kRvaQueryMinSell) ||
        !call_rel32_matches(base, kSiteCallQueryMinBuy, kRvaQueryMinBuy) ||
        !call_rel32_matches(base, kSiteCallPriceHelperB0, kRvaPriceHelperB) ||
        !call_rel32_matches(base, kSiteCallPriceHelperA, kRvaPriceHelperA) ||
        !call_rel32_matches(base, kSiteCallPriceHelperB1, kRvaPriceHelperB) ||
        !call_rel32_matches(base, kSiteCallPriceHelperMin, kRvaPriceHelperMin) ||
        !call_rel32_matches(base, kSiteCallShortageHelper, kRvaShortageHelper)) {
        return true;
    }

    fn_get_goods_db = reinterpret_cast<GetGoodsDbFn>(base + kRvaGetGoodsDb);
    fn_is_valid_good_id = reinterpret_cast<IsValidGoodIdFn>(base + kRvaIsValidGoodId);
    fn_query_min = reinterpret_cast<QueryMinFn>(base + kRvaQueryMin);
    fn_calc_demand_diff = reinterpret_cast<CalcDemandDiffFn>(base + kRvaCalcDemandDiff);
    fn_init_price_ctx = reinterpret_cast<InitPriceCtxFn>(base + kRvaInitPriceCtx);
    fn_apply_orders = reinterpret_cast<ApplyOrdersFn>(base + kRvaApplyOrders);
    fn_finalize_price = reinterpret_cast<FinalizePriceFn>(base + kRvaFinalizePrice);
    fn_resolve_state_market = reinterpret_cast<ResolveByIdFn>(base + kRvaResolveStateMarket);
    fn_resolve_country = reinterpret_cast<ResolveByIdFn>(base + kRvaResolveCountry);
    fn_resolve_market = reinterpret_cast<ResolveByIdFn>(base + kRvaResolveMarket);
    fn_market_extra_val = reinterpret_cast<ExtraValFn>(base + kRvaMarketExtraVal);
    fn_state_extra_val = reinterpret_cast<ExtraValFn>(base + kRvaStateExtraVal);
    g_v3_invest_eval_exit = base + kRvaLoopExit;
    g_prologue_guard = capture_prologue_guard(base);

    void* orig = nullptr;
    if (MH_CreateHook(base + kRvaLoopEntry, reinterpret_cast<void*>(&hook_c87400), &orig) != MH_OK) {
        g_prologue_guard = {};
        return true;
    }
    g_v3_invest_eval_orig = orig;
    g_enabled = true;
    return true;
}

std::size_t summary_compact(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary_compact(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_ext_hook_detected.load(std::memory_order_relaxed),
        g_shadow_tripped.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed),
        g_first_diff_mask.load(std::memory_order_relaxed));
}

#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_calls.load(std::memory_order_relaxed),
        g_goods.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed));
}
#endif

} // namespace v3::invest_eval_fast

extern "C" unsigned char v3_invest_eval_entry(unsigned char* rbp,
                                              unsigned char* r13,
                                              std::int64_t old_scale_r14,
                                              std::int64_t new_scale_rsi,
                                              std::int64_t scale_r15) noexcept {
    using namespace v3::invest_eval_fast;
    using v3::market_delta_fast::load_pod;

    if (!rbp || !r13 || !g_enabled || g_shadow_tripped.load(std::memory_order_relaxed) != 0u) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return 0u;
    }
    // ~2 ns L1 check: if a third-party chain/plugin DLL patched any of the 3 inlined
    // price functions after prepare(), trip cleanly and fall back to native 0x0c87400.
    if (__builtin_expect(!prologue_guard_intact(g_image, g_prologue_guard), 0)) {
        g_ext_hook_detected.store(1u, std::memory_order_release);
        g_shadow_tripped.store(1u, std::memory_order_release);
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return 0u;
    }
    if (__atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_ACQUIRE) != 0u) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return 0u;
    }
    if (load_pod<const void*>(rbp + kRbpTooltipPtrOff) != nullptr) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return 0u;
    }

    const auto* const* const it_begin = load_pod<const unsigned char* const*>(rbp + kRbpItOff);
    const auto* const* const it_end = load_pod<const unsigned char* const*>(rbp + kRbpEndOff);
    unsigned char* const input = load_pod<unsigned char*>(rbp + kRbpInputPtrOff);
    if (!it_begin || !it_end || it_begin >= it_end || !input || !load_pod<void*>(input + 0x00u)) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return 0u;
    }

    unsigned char** const db_slot = fn_get_goods_db();
    unsigned char* const db = db_slot ? *db_slot : nullptr;
    if (!db || load_pod<std::int32_t>(db + kGoodsDbLockFlagOff) != 0) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return 0u;
    }
    const std::int32_t goods_count = load_pod<std::int32_t>(db + kGoodsDbCountOff);
    if (goods_count < 0 || goods_count > v3::market_delta_fast::kMaxGoodsBitsetBits) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return 0u;
    }
    const PriceParams price_params{
        __atomic_load_n(reinterpret_cast<const std::int64_t*>(g_image + kRvaGlobalDiv), __ATOMIC_RELAXED),
        __atomic_load_n(reinterpret_cast<const std::int64_t*>(g_image + kRvaShortageMult), __ATOMIC_RELAXED),
        __atomic_load_n(reinterpret_cast<const std::int64_t*>(g_image + kRvaPriceRange), __ATOMIC_RELAXED),
    };
    const LoopCallbacks cb = make_callbacks();

    if (__builtin_expect(g_shadow, 0)) {
        const auto* const seed_ptr = reinterpret_cast<const std::uint32_t*>(g_image + kRvaSeedCount);
        unsigned long long visited = 0;
        const std::uint32_t diff = run_shadow_compare(
            rbp, r13, seed_ptr,
            [&]() noexcept {
                visited = eval_loop_fast(rbp, r13, old_scale_r14, new_scale_rsi,
                                         scale_r15, goods_count, cb, &price_params);
            },
            [&]() noexcept {
                eval_loop_ref(rbp, r13, old_scale_r14, new_scale_rsi, scale_r15, cb);
            });

        g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
        if (diff != 0u) {
            std::uint32_t expected_zero = 0u;
            g_first_diff_mask.compare_exchange_strong(expected_zero, diff,
                                                      std::memory_order_acq_rel);
            g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
            g_shadow_tripped.store(1u, std::memory_order_release);
        }
#ifdef V3_PROFILE
        g_calls.fetch_add(1u, std::memory_order_relaxed);
        g_goods.fetch_add(visited, std::memory_order_relaxed);
#else
        (void)visited;
#endif
        return 1u;
    }
#ifdef V3_PROFILE
    const unsigned long long visited = eval_loop_fast(
        rbp, r13, old_scale_r14, new_scale_rsi, scale_r15, goods_count, cb, &price_params);
    g_calls.fetch_add(1u, std::memory_order_relaxed);
    g_goods.fetch_add(visited, std::memory_order_relaxed);
#else
    (void)eval_loop_fast(rbp, r13, old_scale_r14, new_scale_rsi, scale_r15,
                         goods_count, cb, &price_params);
#endif
    return 1u;
}
