#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include "invest_priority_fast.hpp"
#ifdef V3_WAVE3_REFILL
#include "wave3_refill.hpp"
#endif
#include "../population/cnpm_fast.hpp"
#include "../scheduling/topology.hpp"
#ifdef V3_PROFILE
#include "../profiling/valuation.hpp"
#include "../profiling/wave3.hpp"
#endif

namespace v3::invest_priority_fast {
namespace {

using market_delta_fast::fixed_div_100k;
using market_delta_fast::fixed_mul_100k;
using market_delta_fast::load_pod;
using market_delta_fast::store_pod;

using SetPrioritiesFn = void (WINAPI*)(PriorityCtx*, unsigned char*);
using ResolveByIdFn = unsigned char* (WINAPI*)(const std::uint32_t*);
using BuildingEvalFn = std::int64_t* (WINAPI*)(void*, void*, void*);
using MapLookupFn = std::int64_t* (WINAPI*)(void*, void*, std::uint16_t);
using CountryCanBuildFn = std::uint8_t (WINAPI*)(void*, void*);
using StateAllowFn = std::uint8_t (WINAPI*)(void*, void*);
using CandCheckFn = std::uint8_t (WINAPI*)(void*, std::int32_t);
using ScopeQueryFn = const std::int32_t* (WINAPI*)(void*, void*, void*);
using GetBuildingFn = unsigned char* (WINAPI*)(void*, void*);
using PrepFn = void (WINAPI*)(void*, void*, void*, void*, void*);
using GetOwnerModeFn = std::int32_t (WINAPI*)(void*);
using BuildingCheckFn = std::uint8_t (WINAPI*)(void*, void*, std::int32_t);
using SpanInitAFn = void (WINAPI*)(void*, void*);
using SpanInitBFn = void (WINAPI*)(void*, void*);
using CalcEvalFn = void (WINAPI*)(void*, std::int32_t, void*, void*, void*, void*, void*, void*);
using DestroySpanFn = void (WINAPI*)(void*);
using ArrayInitFn = void (WINAPI*)(void*);
using ArrayClearFn = void (WINAPI*)(void*);
using ResolveSubFn = void* (WINAPI*)(void*);
using CommitGateFn = std::uint8_t (WINAPI*)(void*, void*, void*);
using CountryRelFn = std::uint8_t (WINAPI*)(void*, void*, std::int32_t);
using ResolveMarketFn = unsigned char* (WINAPI*)(const std::uint32_t*);
using TlsCtxInitFn = std::uint64_t* (WINAPI*)(std::uint64_t*);
using BoolVfn = std::uint8_t (WINAPI*)(void*);
using FreeFn = void (WINAPI*)(void*, void*);

SetPrioritiesFn orig_166b2d0 = nullptr;
ResolveByIdFn fn_735760 = nullptr;
BuildingEvalFn fn_1868f70 = nullptr;
MapLookupFn fn_850830 = nullptr;
CountryCanBuildFn fn_929a10 = nullptr;
StateAllowFn fn_ddad80 = nullptr;
StateAllowFn fn_dd0820 = nullptr;
CandCheckFn fn_166acd0 = nullptr;
ScopeQueryFn fn_8c9120 = nullptr;
GetBuildingFn fn_ddae80 = nullptr;
PrepFn fn_166c8c0 = nullptr;
PrepFn fn_166ca70 = nullptr;
GetOwnerModeFn fn_166e220 = nullptr;
BuildingCheckFn fn_a3f540 = nullptr;
SpanInitAFn fn_c90920 = nullptr;
SpanInitBFn fn_c862b0 = nullptr;
CalcEvalFn fn_164d390 = nullptr;
DestroySpanFn fn_864520 = nullptr;
ArrayInitFn fn_67c340 = nullptr;
ArrayClearFn fn_7a6150 = nullptr;
ResolveSubFn fn_16685c0 = nullptr;
CommitGateFn fn_1761840 = nullptr;
ResolveByIdFn fn_735ba0 = nullptr;
CountryRelFn fn_9411a0 = nullptr;
ResolveMarketFn fn_9895b0 = nullptr;
TlsCtxInitFn fn_tls_ctx_init = nullptr;

unsigned char* g_image = nullptr;
std::uintptr_t g_image_base = 0;
bool g_enabled = false;
bool g_shadow = false;
std::int32_t g_min_states = kDefaultMinStates;
std::atomic<std::uint8_t> g_wave3_busy{0};
std::atomic<std::uint8_t> g_shadow_tripped{0};
std::atomic<unsigned> g_cached_budget{1};
std::atomic<ULONGLONG> g_budget_refresh_at{0};

#ifdef V3_PROFILE
static_assert(kMaxHelpers == wave3::max_helpers && valuation::capacity == wave3::capacity);
long long wave_clock() noexcept {
    LARGE_INTEGER t{};
    if (!QueryPerformanceCounter(&t)) wave3::trace.failed.store(true);
    return t.QuadPart;
}

std::atomic<unsigned long long> g_calls{0};
std::atomic<unsigned long long> g_par_calls{0};
std::atomic<unsigned long long> g_par_states{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
std::atomic<unsigned long long> g_pruned_mode1{0};
std::atomic<unsigned long long> g_pruned_mode2{0};
std::atomic<unsigned long long> g_both_evals{0};

// Accumulate pruning stats once per 0x166b2d0 batch on the calling thread (no TLS, no per-state lock).
void record_batch_branch_stats(const EvalSlot* slots, std::int32_t count) noexcept {
    unsigned long long p1 = 0, p2 = 0, both = 0;
    for (std::int32_t i = 0; i < count; ++i) {
        if (slots[i].ready == 0u || slots[i].needs_mode_prng == 0u) continue;
        const auto branch = static_cast<ModePrngBranch>(slots[i].mode_branch);
        if (branch == ModePrngBranch::only_mode2) ++p1;
        else if (branch == ModePrngBranch::only_mode1) ++p2;
        else ++both;
    }
    if (p1) g_pruned_mode1.fetch_add(p1, std::memory_order_relaxed);
    if (p2) g_pruned_mode2.fetch_add(p2, std::memory_order_relaxed);
    if (both) g_both_evals.fetch_add(both, std::memory_order_relaxed);
}
#endif

// Preallocated slots guarded exclusively by g_wave3_busy (zero heap churn per call).
EvalSlot g_par_slots[kMaxStates]{};

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline std::uint8_t mp_role() noexcept {
    return __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_ACQUIRE);
}

inline unsigned char* game_tls_block() noexcept {
    void** slots = nullptr;
    asm volatile("movq %%gs:0x58, %0" : "=r"(slots));
    return (slots && slots[0]) ? static_cast<unsigned char*>(slots[0]) : nullptr;
}

inline bool snapshot_caller_tls(cnpm_fast::TlsContext& out) noexcept {
    if (load_pod<std::uint32_t>(g_image + cnpm_fast::rva_tls_index) != 0u) return false;
    const unsigned char* tls = game_tls_block();
    if (!tls || tls[cnpm_fast::tls_off_dyn_init] == 0u) return false;
    std::uint64_t ctx_id = 0;
    if ((load_pod<std::uint32_t>(tls + cnpm_fast::tls_off_ctx_bits) & 1u) != 0u) {
        ctx_id = load_pod<std::uint64_t>(tls + cnpm_fast::tls_off_ctx_id);
    } else {
        fn_tls_ctx_init(&ctx_id);
    }
    const auto ctx_i32 = static_cast<std::int32_t>(ctx_id);
    if (ctx_i32 < 0 || ctx_i32 >= 0x10) return false;
    out.ctx_id = ctx_id;
    out.prev_ctx = load_pod<std::uint64_t>(tls + cnpm_fast::tls_off_prev_ctx);
    out.f6190 = load_pod<std::uint16_t>(tls + cnpm_fast::tls_off_flag_6190);
    out.f596c = tls[cnpm_fast::tls_off_flag_596c];
    return true;
}

inline bool call_vfn0_bool(void* obj) noexcept {
    auto* const vtbl = load_pod<void* const*>(obj);
    return reinterpret_cast<BoolVfn>(vtbl[0])(obj) != 0;
}

inline bool call_vfn1_bool(void* obj) noexcept {
    auto* const vtbl = load_pod<void* const*>(obj);
    return reinterpret_cast<BoolVfn>(vtbl[1])(obj) != 0;
}

unsigned current_cpu_budget() noexcept {
    const ULONGLONG now = GetTickCount64();
    if (now >= g_budget_refresh_at.load(std::memory_order_relaxed)) {
        const unsigned raw = v3::caller_cpu_budget();
        const unsigned capped = std::clamp(raw, 1u, kMaxHelpers + 1u);
        g_cached_budget.store(capped, std::memory_order_relaxed);
        g_budget_refresh_at.store(now + 1000ULL, std::memory_order_relaxed);
        return capped;
    }
    return g_cached_budget.load(std::memory_order_relaxed);
}

void complete_eval(const PriorityCtx* ctx, unsigned char* bt, unsigned char* state,
                   unsigned char* building, unsigned char* eval_result, int eval_mode,
                   bool needs_mode_prng, ModePrngBranch mode_branch, EvalSlot& slot) noexcept {
    // Span init (0x166b6e5..0x166b78b) + 0x164d390 + destroy (0x166b7cf..0x166b814).
    alignas(16) unsigned char buf_a[0x130]{};
    alignas(16) unsigned char buf_b[0x1b0]{};
    void* arg7 = nullptr;
    bool destroy_a = false;
    bool destroy_b = false;
    if (call_vfn1_bool(building + 8)) {
        alignas(16) unsigned char span_pair[16]{};
        void* fallback_slot[1]{};
        if (!call_vfn1_bool(building + 8)) {
            fallback_slot[0] = load_pod<void*>(g_image + kRvaEmptyFallback);
            void* p_begin = fallback_slot;
            void* p_end = fallback_slot + 1;
            store_pod(span_pair + 0, p_begin);
            store_pod(span_pair + 8, p_end);
        } else {
            auto* const begin_ptr = load_pod<unsigned char*>(building + kBuildingSpanPtrOff);
            const auto span_cnt = load_pod<std::int32_t>(building + kBuildingSpanCountOff);
            unsigned char* const end_ptr = begin_ptr + static_cast<std::ptrdiff_t>(span_cnt) * 8;
            store_pod(span_pair + 0, begin_ptr);
            store_pod(span_pair + 8, end_ptr);
        }
        fn_c90920(buf_a, span_pair);
        arg7 = buf_a;
        destroy_a = true;
    } else {
        fn_c862b0(buf_b, ctx->p20);
        arg7 = buf_b;
        destroy_b = true;
    }

    if (needs_mode_prng != 0u) {
        if (mode_branch == ModePrngBranch::only_mode1) {
            fn_164d390(eval_result, 1, bt, ctx->owner_country, state, ctx->p18, arg7, nullptr);
            std::memcpy(slot.eval_result, eval_result, kEvalResultSize);
        } else if (mode_branch == ModePrngBranch::only_mode2) {
            fn_164d390(eval_result, 2, bt, ctx->owner_country, state, ctx->p18, arg7, nullptr);
            std::memcpy(slot.eval_result_alt, eval_result, kEvalResultSize);
        } else {
            alignas(16) unsigned char eval_result_mode2[0x50]{};
            std::memcpy(eval_result_mode2, eval_result, sizeof(eval_result_mode2));
            fn_164d390(eval_result, 1, bt, ctx->owner_country, state, ctx->p18, arg7, nullptr);
            fn_164d390(eval_result_mode2, 2, bt, ctx->owner_country, state, ctx->p18, arg7, nullptr);
            std::memcpy(slot.eval_result, eval_result, kEvalResultSize);
            std::memcpy(slot.eval_result_alt, eval_result_mode2, kEvalResultSize);
        }
    } else {
        fn_164d390(eval_result, eval_mode, bt, ctx->owner_country, state, ctx->p18, arg7, nullptr);
        std::memcpy(slot.eval_result, eval_result, kEvalResultSize);
    }
    if (destroy_b) fn_864520(buf_b);
    if (destroy_a) fn_864520(buf_a);
}

#ifdef V3_WAVE3_REFILL
// The list contains only fixed mode-1 states. Do not repeat Stage 1 on an
// already updated candidate. Reconstruct and destroy each temporary span locally.
void refill_one(const PriorityCtx* ctx, EvalSlot* slots, int index, bool helper) noexcept {
    auto& seed = refill::plan.seeds[index];
    auto& slot = slots[index];
    auto* bt = load_pod<unsigned char*>(ctx->cand + kCandBuildingTypeOff);
    alignas(16) unsigned char initial[0x50];
    std::memcpy(initial, seed.initial, sizeof(initial));
    if constexpr (refill::check) {
        EvalSlot trial{};
        complete_eval(ctx, bt, slot.state, slot.building, initial, 1, false, ModePrngBranch::both, trial);
        seed.mismatch = std::memcmp(slot.eval_result, trial.eval_result, kEvalResultSize) != 0;
    } else {
        complete_eval(ctx, bt, slot.state, slot.building, initial, 1, false, ModePrngBranch::both, slot);
    }
    seed.helper = helper;
    seed.filled = true;
}
#endif

// Exact replica of Stage 1 (0x166b350..0x166b814) operating solely on a private cand clone.
void eval_one_state(const PriorityCtx* ctx, const unsigned char* orig_cand,
                    unsigned char* country, std::uint32_t state_handle,
                    EvalSlot& slot) noexcept {
    slot.ready = 0;
    slot.pass_if_b81 = 0;
    slot.needs_mode_prng = 0;
    slot.mode_branch = 0;
    slot.eval_mode = 0;
    slot.mode_threshold = 0;
    slot.state = nullptr;
    slot.building = nullptr;

    unsigned char* const state = fn_735760(&state_handle);
    if (!call_vfn1_bool(state)) {
        slot.computed = 1;
        return;
    }

    auto* const bt = load_pod<unsigned char*>(orig_cand + kCandBuildingTypeOff);
    alignas(16) unsigned char tmp_qword[8]{};
    const std::int64_t* const eval_p = fn_1868f70(bt, tmp_qword, state);
    bool check_owner = (*eval_p >= kFixedOne);
    if (!check_owner) {
        auto* const map_obj = load_pod<unsigned char*>(ctx->owner_country + kCountryMapContainerOff);
        const auto key16 = load_pod<std::uint16_t>(g_image + kRvaDefaultKey16);
        alignas(16) unsigned char tmp_qword2[8]{};
        const std::int64_t* const map_p = fn_850830(map_obj + 0x10u, tmp_qword2, key16);
        check_owner = (*map_p > 0LL);
    }
    if (check_owner) {
        if (fn_929a10(ctx->owner_country, bt) == 0 &&
            load_pod<std::uint32_t>(ctx->owner_country + kCountryIdOff) !=
                load_pod<std::uint32_t>(country + kCountryIdOff)) {
            slot.computed = 1;
            return;
        }
    }

    if (fn_ddad80(state, bt) == 0) {
        slot.computed = 1;
        return;
    }

    // Admission guarantees orig_cand->mode == 1.
    if (fn_dd0820(state, bt) == 0) {
        slot.computed = 1;
        return;
    }

    // Private clone of *orig_cand (0xA0 B covers all accessed offsets 0x00..0x8f).
    alignas(16) unsigned char cand_copy[kCandCloneSize]{};
    std::memcpy(cand_copy, orig_cand, kCandCloneSize);
    const auto state_id = load_pod<std::uint32_t>(state + kStateIdOff);
    store_pod(cand_copy + kCandStateIdOff, state_id);

    // mode == 1 scope update (0x166b437..0x166b469): {building_type, state_id (zero-extended u64), 3 (u8)}.
    std::uint8_t scope_bytes[kScopeBytes]{};
    std::memcpy(scope_bytes, &bt, sizeof(bt));
    const std::uint64_t state_id_u64 = state_id;
    std::memcpy(scope_bytes + 8, &state_id_u64, sizeof(state_id_u64));
    scope_bytes[16] = 3u;
    std::memcpy(cand_copy + kCandScopeOff, scope_bytes, kScopeBytes);

    if (fn_166acd0(cand_copy, 1) == 0) {
        slot.computed = 1;
        return;
    }

    // W2: 0x166acd0 reads cand[0x81] at 0x166adf0; precheck the flag_81==1 branch safely on clone.
    cand_copy[kCandFlag81Off] = 1u;
    const std::uint8_t pass_if_b81 = (fn_166acd0(cand_copy, 1) != 0) ? 1u : 0u;
    cand_copy[kCandFlag81Off] = 0u;

    // Build exact local Scope stack layout mirroring [rbp-0x60 .. rbp+0x5f] (0x166b4ac..0x166b582).
    alignas(16) unsigned char scope_frame[0xc8]{};
    unsigned char* const rbp = scope_frame + 0x60u;
    void* const scope_vtbl_a = g_image + kRvaScopeVtblA;
    void* const scope_vtbl_b = g_image + kRvaScopeVtblB;
    auto* const default_bt = load_pod<unsigned char*>(g_image + kRvaDefaultBuilding);
    auto* const scope_bt = bt ? bt : default_bt;
    const auto owner_id = load_pod<std::uint32_t>(ctx->owner_country + kCountryIdOff);
    void* const default_alloc = load_pod<void*>(g_image + kRvaDefaultAlloc);

    store_pod(rbp - 0x10, scope_vtbl_a);
    store_pod(rbp + 0x08, scope_vtbl_b);
    store_pod(rbp + 0x10, owner_id);
    store_pod(rbp + 0x18, state_id);
    store_pod(rbp + 0x20, scope_bt);
    std::memcpy(rbp + 0x28, scope_bytes, kScopeBytes);
    store_pod(rbp + 0x40, std::uint32_t{1});
    store_pod(rbp + 0x44, std::uint32_t{1});
    store_pod(rbp + 0x48, std::uint32_t{0xffffffffu});
    store_pod(rbp + 0x50, default_alloc);
    rbp[0x58] = 0u;
    fn_67c340(rbp - 0x58);

    auto* const vtbl_b = load_pod<void* const*>(rbp + 0x08);
    void* const query_fn_ptr = vtbl_b[5];
    const std::int32_t* query_res = nullptr;
    if (query_fn_ptr == reinterpret_cast<void*>(fn_8c9120)) {
        query_res = fn_8c9120(rbp + 0x08, rbp - 0x40, nullptr);
    } else {
        query_res = reinterpret_cast<ScopeQueryFn>(query_fn_ptr)(rbp + 0x08, rbp - 0x40, nullptr);
    }
    const std::int32_t query_flag = *query_res;

    void* const arr_ptr = load_pod<void*>(rbp - 0x58);
    if (arr_ptr != nullptr) {
        fn_7a6150(rbp - 0x58);
        void* const alloc = load_pod<void*>(rbp - 0x48);
        auto* const alloc_vtbl = load_pod<void* const*>(alloc);
        reinterpret_cast<FreeFn>(alloc_vtbl[2])(alloc, arr_ptr);
    }

    // Initialize EvalResult (0x166b59d..0x166b5d2, 0x4A B).
    alignas(16) unsigned char eval_result[0x50]{};
    void* const eval_vtbl = g_image + kRvaEvalVtbl;
    store_pod(eval_result + 0x00, eval_vtbl);
    store_pod(eval_result + 0x38, kFixedOne);
    store_pod(eval_result + 0x44, std::uint32_t{0x10000u});

    unsigned char* const building = fn_ddae80(state, bt);
    fn_166c8c0(ctx->owner_country, state, bt, eval_result, building);
    fn_166ca70(ctx->owner_country, state, bt, eval_result, building);

    std::int32_t eval_mode = 0;
    std::uint8_t needs_mode_prng = 0;
    ModePrngBranch mode_branch = ModePrngBranch::both;
    std::int64_t mode_threshold = 0;
    if (query_flag != 0) {
        const std::int32_t owner_mode = fn_166e220(cand_copy);
        unsigned char* const b2 = fn_ddae80(state, bt);
        if (!call_vfn1_bool(b2 + 8) ||
            load_pod<std::int32_t>(b2 + kBuildingLevelOff) <= 0 ||
            fn_a3f540(b2, ctx->owner_country, owner_mode) == 0) {
            slot.computed = 1;
            return;
        }
        eval_mode = 2;
    } else {
        // W1: PRNG-free decomposition of 0x166d010 (0x166d03c..0x166d156); never touch ctx->rng_p10 in Stage 1.
        const std::int32_t owner_mode = fn_166e220(cand_copy);
        unsigned char* const b2 = fn_ddae80(state, bt);
        if (!call_vfn1_bool(b2 + 8) ||
            load_pod<std::int32_t>(b2 + kBuildingLevelOff) <= 0 ||
            fn_a3f540(b2, ctx->owner_country, owner_mode) == 0) {
            eval_mode = 1;
        } else if (eval_result[0x46] == 0u ||
                   (load_pod<std::int64_t>(eval_result + 0x30) <= 0LL &&
                    load_pod<std::int64_t>(eval_result + 0x20) > 0LL)) {
            eval_mode = 2;
        } else {
            alignas(16) unsigned char tmp_mode_q[8]{};
            const std::int64_t ev = *fn_1868f70(bt, tmp_mode_q, state);
            mode_threshold = calc_mode_prng_threshold(
                ev, load_pod<std::int64_t>(g_image + kRvaModePrngCoeff));
            needs_mode_prng = 1u;
            mode_branch = classify_mode_prng_branch(mode_threshold);
            eval_mode = (mode_branch == ModePrngBranch::only_mode2) ? 2 : 1;
        }
    }

#ifdef V3_WAVE3_REFILL
    const auto index = static_cast<int>(&slot - g_par_slots);
    const bool held = refill::plan.choose(index, pass_if_b81, needs_mode_prng, eval_mode, mode_branch, eval_result);
    if (!held || refill::check)
#endif
    {
        complete_eval(ctx, bt, state, building, eval_result, eval_mode, needs_mode_prng, mode_branch, slot);
    }

    slot.ready = 1;
    slot.pass_if_b81 = pass_if_b81;
    slot.needs_mode_prng = needs_mode_prng;
    slot.mode_branch = static_cast<std::uint8_t>(mode_branch);
    slot.eval_mode = eval_mode;
    slot.mode_threshold = mode_threshold;
    slot.state = state;
    slot.building = building;
    slot.cand_state_id = state_id;
    std::memcpy(slot.cand_scope, scope_bytes, kScopeBytes);
    slot.computed = 1;
}

// Exact replica of Stage 2 (0x166b814..0x166c5c0) executed strictly serially in i = 0..n-1 order.
void commit_one_state(PriorityCtx* ctx, unsigned char* country, const EvalSlot& slot) noexcept {
    unsigned char* const cand = ctx->cand;
    unsigned char* const bt = load_pod<unsigned char*>(cand + kCandBuildingTypeOff);
    unsigned char* const state = slot.state;
    unsigned char* const building = slot.building;

    const auto orig_state_id = load_pod<std::uint32_t>(cand + kCandStateIdOff);
    std::uint8_t orig_scope[kScopeBytes]{};
    std::memcpy(orig_scope, cand + kCandScopeOff, kScopeBytes);

    // Apply this iteration's state_id & scope (mirrors 0x166b431..0x166b469).
    store_pod(cand + kCandStateIdOff, slot.cand_state_id);
    std::memcpy(cand + kCandScopeOff, slot.cand_scope, kScopeBytes);

    auto restore_cand = [&]() noexcept {
        store_pod(cand + kCandStateIdOff, orig_state_id);
        std::memcpy(cand + kCandScopeOff, orig_scope, kScopeBytes);
    };

    // W2: re-apply 0x166acd0's cand[0x81] check strictly before consuming any PRNG draw.
    if (!slot_passes_flag81(cand[kCandFlag81Off], slot.pass_if_b81)) {
        restore_cand();
        return;
    }

    // W1: draw the deferred 0x166d010 PRNG step in exact serial i = 0..n-1 order.
    std::int32_t eval_mode = slot.eval_mode;
    std::uint8_t er[kEvalResultSize]{};
    if (slot.needs_mode_prng != 0u) {
        if (pick_mode_from_prng(ctx->rng_p10, slot.mode_threshold)) {
            eval_mode = 2;
            std::memcpy(er, slot.eval_result_alt, kEvalResultSize);
        } else {
            eval_mode = 1;
            std::memcpy(er, slot.eval_result, kEvalResultSize);
        }
    } else {
        std::memcpy(er, slot.eval_result, kEvalResultSize);
    }

    const auto country_id = load_pod<std::uint32_t>(country + kCountryIdOff);
    const auto owner_id = load_pod<std::uint32_t>(ctx->owner_country + kCountryIdOff);
    const bool bad_home =
        eval_mode != 2 &&
        country_id == owner_id &&
        load_pod<std::int64_t>(er + 0x30) < load_pod<std::int64_t>(g_image + kRvaHomeThreshold);
    const std::uint8_t r10b = bad_home ? 1u : 0u;

    const bool bt_bit7 = (bt[0x40] >> 7) != 0u;
    if (bt_bit7) {
        if (er[0x45] == 0u && cand[kCandField75Off] != 0u) {
            restore_cand();
            return;
        }
    } else if (*ctx->has_any_out != 0u && !bad_home &&
               load_pod<std::int64_t>(cand + kCandField58Off) > 0LL) {
        restore_cand();
        return;
    }

    auto* const r15 = load_pod<unsigned char*>(bt + 0x168);
    const auto r15_flags = load_pod<std::uint64_t>(r15 + 0x40);
    std::uint8_t flag_c = 0;
    if (((r15_flags >> 6) & 1ULL) != 0ULL) {
        const auto* const sub = load_pod<const unsigned char*>(r15 + 0x50);
        flag_c = sub[0x89];
    } else {
        flag_c = static_cast<std::uint8_t>((r15_flags >> 8) & 1ULL);
    }

    std::int64_t score = load_pod<std::int64_t>(er + 0x08);
    if (flag_c != 0u) {
        unsigned char* const b2 = fn_ddae80(state, bt);
        if (call_vfn1_bool(b2 + 8) && load_pod<std::int32_t>(b2 + kBuildingLevelOff) > 0) {
            unsigned char* cur = r15;
            std::int64_t mult = 0;
            bool found = false;
            while (call_vfn0_bool(cur)) {
                if (cur[0x130] != 0u) {
                    mult = load_pod<std::int64_t>(cur + 0x120);
                    found = true;
                    break;
                }
                cur = load_pod<unsigned char*>(cur + 0x218);
            }
            if (!found) mult = load_pod<std::int64_t>(r15 + 0x128);
            score = fixed_mul_100k(score, mult);
        }
    }

    void* const sub_obj = fn_16685c0(ctx->p18);
    if (fn_1761840(sub_obj, bt, state) != 0u) {
        const bool valid_b = call_vfn1_bool(building + 8);
        const std::int64_t mult = valid_b
            ? load_pod<std::int64_t>(g_image + kRvaMultMode1True)
            : load_pod<std::int64_t>(g_image + kRvaMultMode1False);
        score = fixed_mul_100k(score, mult);
        er[0x49] = 1u;
    } else if (er[0x46] == 0u) {
        score = fixed_mul_100k(score, load_pod<std::int64_t>(g_image + kRvaMultGateFalse));
    }

    if (state[kStateFlag1230Off] != 0u) {
        const auto bt_r15_flags = load_pod<std::uint32_t>(r15 + 0x40);
        const std::int64_t mult = ((bt_r15_flags & (1u << 21)) != 0u)
            ? load_pod<std::int64_t>(g_image + kRvaMultStateFlagTrue)
            : load_pod<std::int64_t>(g_image + kRvaMultStateFlagFalse);
        score = fixed_mul_100k(score, mult);
    }

    const auto state_owner_id = load_pod<std::uint32_t>(state + kStateOwnerIdOff);
    bool is_rel = false;
    if (state_owner_id != owner_id) {
        unsigned char* const st_country = fn_735ba0(&state_owner_id);
        is_rel = fn_9411a0(st_country, ctx->owner_country, 1) != 0u;
    }

    if (eval_mode == 0) {
        if (state_owner_id == owner_id) {
            score = fixed_mul_100k(score, load_pod<std::int64_t>(g_image + kRvaMode0SameCountry));
        } else if (is_rel) {
            score = fixed_mul_100k(score, load_pod<std::int64_t>(g_image + kRvaMode0RelCountry));
        }
    } else if (eval_mode == 1 && state_owner_id == owner_id) {
        const auto mkt_id = load_pod<std::uint32_t>(ctx->owner_country + kCountryMarketIdOff);
        unsigned char* const market = fn_9895b0(&mkt_id);
        const auto cur_val = load_pod<std::int64_t>(market + 0x280);
        const auto prev_val = load_pod<std::int64_t>(market + 0x278);
        const std::int64_t mult = calc_score_clamp_mult(
            cur_val, prev_val,
            load_pod<std::int64_t>(g_image + kRvaMode1ClampCoeff),
            load_pod<std::int64_t>(g_image + kRvaMode1ClampMax));
        if (mult != kFixedOne) {
            score = fixed_mul_100k(score, mult);
        }
    }

    const std::int64_t threshold = *ctx->threshold_out;
    if (threshold > 0LL && score > 0LL) {
        const std::int64_t f1 = prng_jitter_factor(ctx->rng_p10, threshold);
        score = fixed_mul_100k(score, f1);
        const std::int64_t f2 = prng_jitter_factor(ctx->rng_p10, threshold);
        score = fixed_div_100k(score, f2);
    }

    CommitInputs ci{};
    ci.eval_mode = eval_mode;
    ci.score = score;
    ci.er_i50 = load_pod<std::int64_t>(er + 0x20);
    ci.er_i58 = load_pod<std::int64_t>(er + 0x28);
    ci.er_i60 = load_pod<std::int64_t>(er + 0x30);
    ci.er_b45 = er[0x45];
    ci.er_b46 = er[0x46];
    ci.bad_home = r10b;
    ci.has_any = *ctx->has_any_out;
    ci.bt_bit7 = bt_bit7 ? 1u : 0u;
    ci.cand_score = load_pod<std::int64_t>(cand + kCandScoreOff);
    ci.cand_i50 = load_pod<std::int64_t>(cand + kCandField50Off);
    ci.cand_i58 = load_pod<std::int64_t>(cand + kCandField58Off);
    ci.cand_i60 = load_pod<std::int64_t>(cand + kCandField60Off);
    ci.cand_b75 = cand[kCandField75Off];
    ci.cand_b76 = cand[kCandField76Off];
    ci.cand_b81 = cand[kCandFlag81Off];

    const CommitOutcome outcome = evaluate_commit_accept(ci, ctx->rng_p10);
    if (outcome == CommitOutcome::reject_restore) {
        restore_cand();
        return;
    }
    if (outcome == CommitOutcome::reject_keep) {
        return;
    }

    // Win: write adjusted score + er[0x10..0x49] -> cand[0x38..0x79], cand[0x81], *has_any_out.
    store_pod(cand + kCandScoreOff, score);
    std::memcpy(cand + kCandScoreOff + 8, er + 0x10, kEvalResultSize - 0x10u);
    cand[kCandFlag81Off] = (eval_mode == 2) ? 1u : 0u;
    *ctx->has_any_out = r10b;
}

struct Job {
    const PriorityCtx* ctx = nullptr;
    const unsigned char* orig_cand = nullptr;
    unsigned char* country = nullptr;
    const std::uint32_t* state_ids = nullptr;
    std::int32_t count = 0;
    EvalSlot* slots = nullptr;
    cnpm_fast::TlsContext tls_snap{};
    unsigned workers = 0;
    std::atomic<std::int32_t> next_idx{0};
    std::atomic<unsigned> remaining{0};
    std::uint32_t generation = 0;
#ifdef V3_PROFILE
    wave3::Batch* sample = nullptr;
#elif defined(V3_WAVE3_REFILL)
    bool refill_only = false;
#endif
#if defined(V3_PROFILE) || defined(V3_WAVE3_REFILL)
    HelperAdmission admission;
#endif
};

class Wave3Pool {
public:
    Wave3Pool() noexcept {
        InitializeSRWLock(&lock_);
        InitializeConditionVariable(&work_cv_);
        InitializeConditionVariable(&done_cv_);
    }

    void ensure_started(unsigned desired_total) noexcept {
        if (desired_total <= num_helpers_ + 1u) return;
        const unsigned limit = std::min(desired_total, kMaxHelpers + 1u);
        for (unsigned i = num_helpers_ + 1u; i < limit; ++i) {
            worker_args_[num_helpers_] = {this, num_helpers_ + 1u, job_.generation};
            HANDLE h = CreateThread(nullptr, 0, worker_entry, &worker_args_[num_helpers_], 0, nullptr);
            if (h != nullptr) handles_[num_helpers_++] = h;
        }
    }

    void run_parallel(const PriorityCtx* ctx, const unsigned char* orig_cand,
                      unsigned char* country, const std::uint32_t* state_ids,
                      std::int32_t count, EvalSlot* slots,
                      const cnpm_fast::TlsContext& tls_snap, unsigned total_workers
#ifdef V3_PROFILE
                      , wave3::Batch* sample = nullptr
#elif defined(V3_WAVE3_REFILL)
                      , bool refill_only = false
#endif
                      ) noexcept {
#ifdef V3_WAVE3_REFILL
        if (refill_only && (num_helpers_ == 0 || total_workers <= 1)) {
            for (int i = 0; i < count; ++i) refill_one(ctx, slots, refill::plan.items[i], false);
            return;
        }
        if (!refill_only)
#endif
        {
            for (std::int32_t i = 0; i < count; ++i) slots[i].computed = 0;
        }
        const unsigned w = std::min(total_workers, num_helpers_ + 1u);
        if (w <= 1u || num_helpers_ == 0u) {
            for (std::int32_t i = 0; i < count; ++i) {
                eval_one_state(ctx, orig_cand, country, state_ids[i], slots[i]);
            }
            return;
        }

#ifdef V3_PROFILE
        if (sample) {
            sample->states = static_cast<unsigned>(count);
            sample->candidate = valuation::capture_candidate();
        }
#endif
        AcquireSRWLockExclusive(&lock_);
#ifdef V3_PROFILE
        job_.sample = sample;
#elif defined(V3_WAVE3_REFILL)
        job_.refill_only = refill_only;
#endif
#if defined(V3_PROFILE) || defined(V3_WAVE3_REFILL)
        job_.admission = {w - 1u};
#endif
        job_.ctx = ctx;
        job_.orig_cand = orig_cand;
        job_.country = country;
        job_.state_ids = state_ids;
        job_.count = count;
        job_.slots = slots;
        job_.tls_snap = tls_snap;
        job_.workers = w;
        job_.next_idx.store(0, std::memory_order_relaxed);
        job_.remaining.store(w - 1u, std::memory_order_relaxed);
        ++job_.generation;
#ifdef V3_WAVE3_REFILL
        // Any helper can enter. Cap entrants instead of depending on which ones wake.
        if (w - 1u < num_helpers_) {
            for (unsigned i = 1; i < w; ++i) WakeConditionVariable(&work_cv_);
        } else
#endif
        {
            WakeAllConditionVariable(&work_cv_);
        }
        ReleaseSRWLockExclusive(&lock_);

        exec_loop(false);

#ifdef V3_PROFILE
        if (sample) sample->wait_begin = wave_clock();
#endif
#ifdef V3_WAVE3_REFILL
        // remaining == 0 implies all w-1 admissions were used and released.
        if (job_.remaining.load(std::memory_order_acquire) == 0u) {
            ++refill::plan.batch.joined;
        } else
#endif
        {
            AcquireSRWLockExclusive(&lock_);
#if defined(V3_PROFILE) || defined(V3_WAVE3_REFILL)
            // Stop helpers that have not started. Entered helpers must still join.
            if (auto skipped = job_.admission.close()) {
#ifdef V3_WAVE3_REFILL
                refill::plan.batch.skipped += skipped;
#endif
                job_.remaining.fetch_sub(skipped, std::memory_order_acq_rel);
            }
#endif
#ifdef V3_WAVE3_REFILL
            // After closing admission only workers that already entered can remain.
            // Give short tails a bounded chance to finish without a kernel sleep.
            // No lock is held during the pause. Recheck under the lock before sleeping.
            if (job_.remaining.load(std::memory_order_acquire) != 0u) {
                ReleaseSRWLockExclusive(&lock_);
                for (unsigned n = 0; n < 512u; ++n) {
                    if (!job_.remaining.load(std::memory_order_acquire)) break;
                    YieldProcessor();
                }
                AcquireSRWLockExclusive(&lock_);
            }
#endif
            while (job_.remaining.load(std::memory_order_acquire) != 0u) {
                SleepConditionVariableSRW(&done_cv_, &lock_, INFINITE, 0);
            }
            ReleaseSRWLockExclusive(&lock_);
        }

#ifdef V3_PROFILE
        if (sample) sample->wait_end = wave_clock();
        job_.sample = nullptr;
#elif defined(V3_WAVE3_REFILL)
        if (refill_only) return;
#endif
        // Retry any slot skipped by a helper whose game TLS block wasn't ready.
        for (std::int32_t i = 0; i < count; ++i) {
            if (slots[i].computed == 0u) {
#ifdef V3_PROFILE
                if (sample) ++sample->retries;
#endif
                eval_one_state(ctx, orig_cand, country, state_ids[i], slots[i]);
            }
        }
    }

private:
    struct WorkerArg {
        Wave3Pool* pool = nullptr;
        unsigned tid = 0;
        std::uint32_t generation = 0;
    };

#ifdef V3_PROFILE
    void exec_loop(bool bind_tls, unsigned tid = 0) noexcept {
#else
    void exec_loop(bool bind_tls) noexcept {
#endif
        unsigned char* const tls = bind_tls ? game_tls_block() : nullptr;
        if (bind_tls && (!tls || tls[cnpm_fast::tls_off_dyn_init] == 0u)) return;
        cnpm_fast::TlsBindGuard guard(tls, job_.tls_snap);

#ifdef V3_PROFILE
        auto* const sample = bind_tls ? job_.sample : nullptr;
        valuation::HelperScope scope(sample != nullptr, sample ? sample->index : 0,
                                     sample && sample->candidate, tid);
        unsigned processed = 0;
#endif
        const std::int32_t count = job_.count;
#ifdef V3_WAVE3_REFILL
        // TLS failures return before claiming a ticket. The caller always participates.
        if (job_.refill_only) {
            for (;;) {
                const int k = job_.next_idx.fetch_add(1, std::memory_order_relaxed);
                if (k >= count) break;
                refill_one(job_.ctx, job_.slots, refill::plan.items[k], bind_tls);
            }
            return;
        }
#endif
        for (;;) {
#if defined(V3_PROFILE) || defined(V3_WAVE3_REFILL)
            const auto [lo, hi] = state_chunk(job_.next_idx.fetch_add(1, std::memory_order_relaxed),
                                              count, job_.workers);
            if (lo >= count) break;
#ifdef V3_PROFILE
            processed += static_cast<unsigned>(hi - lo);
#endif
#else
            const std::int32_t lo = job_.next_idx.fetch_add(kChunkStates, std::memory_order_relaxed);
            if (lo >= count) break;
            const std::int32_t hi = std::min(lo + kChunkStates, count);
#endif
            for (std::int32_t i = lo; i < hi; ++i) {
                eval_one_state(job_.ctx, job_.orig_cand, job_.country,
                               job_.state_ids[i], job_.slots[i]);
            }
        }
#ifdef V3_PROFILE
        if (sample) sample->helper[tid - 1] = processed;
#endif
    }

    static DWORD WINAPI worker_entry(LPVOID param) noexcept {
        auto* const arg = static_cast<WorkerArg*>(param);
        Wave3Pool* const self = arg->pool;
        std::uint32_t seen_gen = arg->generation;
        for (;;) {
            AcquireSRWLockExclusive(&self->lock_);
            while (self->job_.generation == seen_gen) {
                SleepConditionVariableSRW(&self->work_cv_, &self->lock_, INFINITE, 0);
            }
            seen_gen = self->job_.generation;
#ifdef V3_WAVE3_REFILL
            const bool assigned = self->job_.admission.enter();
#else
            bool assigned = arg->tid < self->job_.workers;
#endif
#ifdef V3_PROFILE
            if (assigned) assigned = self->job_.admission.enter();
#endif
            ReleaseSRWLockExclusive(&self->lock_);

            if (assigned) {
#ifdef V3_PROFILE
                self->exec_loop(true, arg->tid);
#else
                self->exec_loop(true);
#endif
                if (self->job_.remaining.fetch_sub(1u, std::memory_order_acq_rel) == 1u) {
                    AcquireSRWLockExclusive(&self->lock_);
                    WakeAllConditionVariable(&self->done_cv_);
                    ReleaseSRWLockExclusive(&self->lock_);
                }
            }
        }
    }

    SRWLOCK lock_{};
    CONDITION_VARIABLE work_cv_{};
    CONDITION_VARIABLE done_cv_{};
    Job job_{};
    WorkerArg worker_args_[kMaxHelpers]{};
    HANDLE handles_[kMaxHelpers]{};
    unsigned num_helpers_ = 0;
};

Wave3Pool* pool() noexcept {
    // Caller holds g_wave3_busy. Retryable on transient OOM without std::terminate().
    static Wave3Pool* instance = nullptr;
    if (!instance) instance = new (std::nothrow) Wave3Pool();
    return instance;
}

void WINAPI on_166b2d0(PriorityCtx* ctx, unsigned char* country) {
#ifdef V3_PROFILE
    const wave3::Call call;
#endif
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - g_image_base);
    const bool valid_caller = (ret_rva == kRvaRetA || ret_rva == kRvaRetB);
    if (!g_enabled || g_shadow_tripped.load(std::memory_order_relaxed) != 0u ||
        !valid_caller || !ctx || !country || !ctx->cand || !ctx->owner_country ||
        !ctx->rng_p10 || !ctx->p18 || !ctx->p20 || !ctx->has_any_out || !ctx->threshold_out) {
        orig_166b2d0(ctx, country);
        return;
    }

    const auto* const state_ids = load_pod<const std::uint32_t*>(country + kCountryStateIdsOff);
    const auto state_count = load_pod<std::int32_t>(country + kCountryStateCountOff);
    if (!eligible(mp_role(), ctx->cand, state_count, state_ids, g_min_states)) {
        orig_166b2d0(ctx, country);
        return;
    }

    BusyGuard busy(g_wave3_busy);
    if (!busy.acquired()) {
        orig_166b2d0(ctx, country);
        return;
    }

    cnpm_fast::TlsContext tls_snap{};
    if (!snapshot_caller_tls(tls_snap)) {
        orig_166b2d0(ctx, country);
        return;
    }

    const unsigned budget = current_cpu_budget();
    if (budget <= 1u) {
        orig_166b2d0(ctx, country);
        return;
    }

    Wave3Pool* const p = pool();
    if (!p) {
        orig_166b2d0(ctx, country);
        return;
    }
    p->ensure_started(budget);

#ifdef V3_PROFILE
    g_calls.fetch_add(1u, std::memory_order_relaxed);
    if (g_shadow) {
        // W4: run full Stage 1 (parallel + serial) and Stage 2 on cloned shadow state, then compare
        // end-to-end outputs against untouched orig_166b2d0(ctx, country).
        alignas(16) unsigned char shadow_cand[kCandCloneSize]{};
        std::memcpy(shadow_cand, ctx->cand, kCandCloneSize);
        std::uint8_t shadow_has_any = *ctx->has_any_out;
        std::uint32_t shadow_rng[2] = {ctx->rng_p10[0], ctx->rng_p10[1]};
        PriorityCtx shadow_ctx = *ctx;
        shadow_ctx.cand = shadow_cand;
        shadow_ctx.has_any_out = &shadow_has_any;
        shadow_ctx.rng_p10 = shadow_rng;

        p->run_parallel(&shadow_ctx, shadow_cand, country, state_ids, state_count,
                        g_par_slots, tls_snap, budget);
        record_batch_branch_stats(g_par_slots, state_count);
        bool ok = true;
        EvalSlot serial{};
        for (std::int32_t i = 0; i < state_count; ++i) {
            eval_one_state(&shadow_ctx, shadow_cand, country, state_ids[i], serial);
            if (!slots_equal(g_par_slots[i], serial)) {
                ok = false;
            }
        }
        for (std::int32_t i = 0; i < state_count; ++i) {
            if (g_par_slots[i].ready != 0u) {
                commit_one_state(&shadow_ctx, country, g_par_slots[i]);
            }
        }

        orig_166b2d0(ctx, country);

        if (!cand_outputs_equal(shadow_cand, ctx->cand) ||
            shadow_has_any != *ctx->has_any_out ||
            shadow_rng[0] != ctx->rng_p10[0] ||
            shadow_rng[1] != ctx->rng_p10[1]) {
            ok = false;
        }
        g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
        if (!ok) {
            g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
            g_shadow_tripped.store(1u, std::memory_order_release);
        }
        return;
    }
    g_par_calls.fetch_add(1u, std::memory_order_relaxed);
    g_par_states.fetch_add(static_cast<unsigned long long>(state_count), std::memory_order_relaxed);

    wave3::Batch sample{};
    sample.index = call.index;
    const bool observe = call.index < wave3::capacity;
    if (observe) sample.start = wave_clock();
    p->run_parallel(ctx, ctx->cand, country, state_ids, state_count, g_par_slots, tls_snap, budget,
                    observe ? &sample : nullptr);
    if (sample.states) sample.commit = wave_clock();
#else
#ifdef V3_WAVE3_REFILL
    refill::plan.begin({load_pod<std::uint32_t>(ctx->owner_country + kCountryIdOff),
                        load_pod<std::uint32_t>(country + kCountryIdOff),
                        load_pod<std::uintptr_t>(ctx->cand + kCandBuildingTypeOff)});
#endif
    p->run_parallel(ctx, ctx->cand, country, state_ids, state_count, g_par_slots, tls_snap, budget);
#endif
    for (std::int32_t i = 0; i < state_count; ++i) {
        if (g_par_slots[i].ready != 0u) {
#ifdef V3_PROFILE
            ++sample.committed;
#endif
#ifdef V3_WAVE3_REFILL
            auto& plan = refill::plan;
            if (plan.needs_eval(i, g_par_slots[i], ctx->cand[kCandFlag81Off])) {
                const auto rng = refill::check ? load_pod<std::uint64_t>(ctx->rng_p10) : 0;
                const int n = plan.collect(i, state_count, g_par_slots);
                const unsigned workers = refill::refill_workers(n, budget);
                if (workers > 1u) {
                    ++plan.batch.dispatches;
                    plan.batch.parallel += n;
                    p->run_parallel(ctx, ctx->cand, country, nullptr, n, g_par_slots, tls_snap, workers, true);
                } else {
                    for (int k = 0; k < n; ++k) refill_one(ctx, g_par_slots, plan.items[k], false);
                }
                // All tickets were consumed by the caller or admitted helpers.
                // Counting and validation happen after the last TLS guard has exited.
                for (int k = 0; k < n; ++k) {
                    const auto& seed = plan.seeds[plan.items[k]];
                    plan.batch.helpers += seed.helper;
                    if constexpr (refill::check) {
                        ++plan.batch.verified;
                        plan.batch.mismatch += !seed.filled || seed.mismatch;
                    }
                }
                if constexpr (refill::check)
                    plan.batch.mismatch += rng != load_pod<std::uint64_t>(ctx->rng_p10);
            }
#endif
            commit_one_state(ctx, country, g_par_slots[i]);
        }
    }
#ifdef V3_WAVE3_REFILL
    refill::publish();
#endif
#ifdef V3_PROFILE
    if (sample.states) {
        sample.finish = wave_clock();
        if (!wave3::trace.rows[call.index].add(sample)) wave3::trace.failed.store(true);
    }
    // The branch census scans every slot, even when none were committed.
    // Keep it outside both timings and inside the busy guard owning the slots.
    record_batch_branch_stats(g_par_slots, state_count);
#endif
}

bool verify_signatures(const unsigned char* base) noexcept {
    return matches(base, kRvaSetPriorities,
                   "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x50\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
           matches(base, kRvaCallerA, "\xe8\xc6\x00\x00\x00\x48\x8b\x9e\x18\x03\x00\x00") &&
           matches(base, kRvaCallerB, "\xe8\x8c\x00\x00\x00\x48\x83\xc3\x04\x48\x3b\xde") &&
           matches(base, kRvaResolveState,
                   "\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") &&
           matches(base, kRvaBuildingEval,
                   "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec\x30\x49\x8b\xf8\x4c") &&
           matches(base, kRvaMapLookup,
                   "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\x59\x08\x4c\x8b\xd1\x48\x63\x59\x14\x48\x8b\xfa") &&
           matches(base, kRvaCountryCanBuild,
                   "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x33\xff\x48\x8b\xda\x48\x8b\xf1\x39") &&
           matches(base, kRvaStateAllow,
                   "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xb2\x68\x01\x00\x00\x48\x8b") &&
           matches(base, kRvaStateAllowAuto,
                   "\x48\x89\x7c\x24\x08\x48\x63\xb9\xe4\x11\x00\x00\x4c\x8b\xd9\x4c\x8b\xd2\x0f\xb6\xc2\x35\xc5\x9d") &&
           matches(base, kRvaCandCheck,
                   "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xc9\x48") &&
           matches(base, kRvaScopeQuery,
                   "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec") &&
           matches(base, kRvaGetBuilding,
                   "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x30\x83\x3d\x37\xaa\x68\x04\x00\x48\x8b\xda\x48\x8b\xf9\x75") &&
           matches(base, kRvaPrepA,
                   "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x20\x49\x8b\xe9\x4d\x8b\xf0") &&
           matches(base, kRvaPrepB,
                   "\x48\x89\x5c\x24\x18\x55\x41\x56\x41\x57\x48\x83\xec\x30\x48\x8b\xd9\x49\x8b\xe9\x48\x8b\x4c\x24") &&
           matches(base, kRvaGetOwnerMode,
                   "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x0f\xb6\x41\x28\x48\x8d\x59\x18\x48\x8b\x79\x10\x3c\x02") &&
           matches(base, kRvaBuildingCheck,
                   "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x20\x48\x8b\x99\x18\x02\x00") &&
           matches(base, kRvaModeCheck,
                   "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83") &&
           matches(base, kRvaModePrngSigA,
                   "\x48\x8b\x0d\x28\x70\x5d\x04\xba\x33\xf3\x04\xb5\x41\xb9\xa0\x86") &&
           matches(base, kRvaModePrngSigB,
                   "\x48\x6b\xc8\x64\x49\x3b\xca\x0f\x9e\xc0\xeb\x06") &&
           matches(base, kRvaSpanInitA,
                   "\x48\x89\x5c\x24\x18\x48\x89\x4c\x24\x08\x55\x56\x57\x48\x83\xec\x40\x48\x8b\xea\x48\x8b\xf9\x48") &&
           matches(base, kRvaSpanInitB,
                   "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x4c\x24\x08\x57\x41\x56\x41\x57\x48\x83\xec\x20") &&
           matches(base, kRvaCalcEval,
                   "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x89\x54\x24\x10\x55\x56\x57\x41\x54") &&
           matches(base, kRvaDestroySpan,
                   "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\x91\xd0\x00\x00\x00\x33\xff\x48\x85") &&
           matches(base, kRvaArrayInit,
                   "\x40\x53\x48\x83\xec\x20\x33\xc0\x48\x8b\xd9\x48\x89\x01\x48\x89\x41\x08\x65\x48\x8b\x04\x25\x58") &&
           matches(base, kRvaArrayClear,
                   "\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x63\x79\x0c\x48\x8b\xf1\x48\x85\xff\x7e\x3d\x48\x89") &&
           matches(base, kRvaResolveSub,
                   "\x40\x53\x48\x83\xec\x30\x83\x3d\xfb\xd2\xdf\x03\x00\x48\x8b\xd9\x75\x18\x48\x8d\x05\xa7\x6d\x64") &&
           matches(base, kRvaCommitGate,
                   "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
           matches(base, kRvaResolveCountry,
                   "\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") &&
           matches(base, kRvaCountryRelCheck,
                   "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x30\x83\x3d\x12\x47\xb2\x04\x00\x41\x8b") &&
           matches(base, kRvaResolveMarket,
                   "\x48\x83\xec\x58\x48\x8b\x05\xf5\x33\x32\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") &&
           matches(base, cnpm_fast::rva_tls_ctx_init,
                   "\x40\x53\x48\x83\xec\x20\x48\x8b\xd9\xb9\x40\x00\x00\x00\x65\x48\x8b\x04\x25\x58\x00\x00\x00\x48") &&
           matches(base, cnpm_fast::rva_tls_cb0,
                   "\x83\xfa\x02\x75\x60\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x8b\x0d\xa7\x78\x82\x01\x65\x48\x8b");
}

} // namespace

bool prepare(unsigned char* base, bool enable) {
    if (!enable) return true;
    if (!base) return false;

    char opt[16]{};
    DWORD n = GetEnvironmentVariableA("V3PERF_WAVE3", opt, sizeof(opt));
    if (n > 0 && n < sizeof(opt) && !parse_enabled_env(opt)) return true;

    n = GetEnvironmentVariableA("V3PERF_WAVE3_MIN_STATES", opt, sizeof(opt));
    g_min_states = (n > 0 && n < sizeof(opt)) ? parse_min_states_env(opt) : kDefaultMinStates;

#ifdef V3_PROFILE
    n = GetEnvironmentVariableA("V3PERF_WAVE3_SHADOW", opt, sizeof(opt));
    g_shadow = (n > 0 && n < sizeof(opt)) && parse_shadow_env(opt);
#else
    g_shadow = false;
#endif

    if (!verify_signatures(base)) return true;

    g_image = base;
    g_image_base = reinterpret_cast<std::uintptr_t>(base);

    fn_735760 = reinterpret_cast<ResolveByIdFn>(base + kRvaResolveState);
    fn_1868f70 = reinterpret_cast<BuildingEvalFn>(base + kRvaBuildingEval);
    fn_850830 = reinterpret_cast<MapLookupFn>(base + kRvaMapLookup);
    fn_929a10 = reinterpret_cast<CountryCanBuildFn>(base + kRvaCountryCanBuild);
    fn_ddad80 = reinterpret_cast<StateAllowFn>(base + kRvaStateAllow);
    fn_dd0820 = reinterpret_cast<StateAllowFn>(base + kRvaStateAllowAuto);
    fn_166acd0 = reinterpret_cast<CandCheckFn>(base + kRvaCandCheck);
    fn_8c9120 = reinterpret_cast<ScopeQueryFn>(base + kRvaScopeQuery);
    fn_ddae80 = reinterpret_cast<GetBuildingFn>(base + kRvaGetBuilding);
    fn_166c8c0 = reinterpret_cast<PrepFn>(base + kRvaPrepA);
    fn_166ca70 = reinterpret_cast<PrepFn>(base + kRvaPrepB);
    fn_166e220 = reinterpret_cast<GetOwnerModeFn>(base + kRvaGetOwnerMode);
    fn_a3f540 = reinterpret_cast<BuildingCheckFn>(base + kRvaBuildingCheck);
    fn_c90920 = reinterpret_cast<SpanInitAFn>(base + kRvaSpanInitA);
    fn_c862b0 = reinterpret_cast<SpanInitBFn>(base + kRvaSpanInitB);
    fn_164d390 = reinterpret_cast<CalcEvalFn>(base + kRvaCalcEval);
    fn_864520 = reinterpret_cast<DestroySpanFn>(base + kRvaDestroySpan);
    fn_67c340 = reinterpret_cast<ArrayInitFn>(base + kRvaArrayInit);
    fn_7a6150 = reinterpret_cast<ArrayClearFn>(base + kRvaArrayClear);
    fn_16685c0 = reinterpret_cast<ResolveSubFn>(base + kRvaResolveSub);
    fn_1761840 = reinterpret_cast<CommitGateFn>(base + kRvaCommitGate);
    fn_735ba0 = reinterpret_cast<ResolveByIdFn>(base + kRvaResolveCountry);
    fn_9411a0 = reinterpret_cast<CountryRelFn>(base + kRvaCountryRelCheck);
    fn_9895b0 = reinterpret_cast<ResolveMarketFn>(base + kRvaResolveMarket);
    fn_tls_ctx_init = reinterpret_cast<TlsCtxInitFn>(base + cnpm_fast::rva_tls_ctx_init);

    if (MH_CreateHook(base + kRvaSetPriorities, reinterpret_cast<void*>(on_166b2d0),
                      reinterpret_cast<void**>(&orig_166b2d0)) != MH_OK) {
        orig_166b2d0 = nullptr;
        return true;
    }

    g_enabled = true;
#ifdef V3_PROFILE
    wave3::hooked.store(true);
#endif
    return true;
}

#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        (g_enabled && g_shadow_tripped.load(std::memory_order_relaxed) == 0u) ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_calls.load(std::memory_order_relaxed),
        g_par_calls.load(std::memory_order_relaxed),
        g_par_states.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed),
        g_pruned_mode1.load(std::memory_order_relaxed),
        g_pruned_mode2.load(std::memory_order_relaxed),
        g_both_evals.load(std::memory_order_relaxed));
}
#endif

} // namespace v3::invest_priority_fast
