#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <atomic>
#include <cstdint>
#include <cstring>
#include "mob_ai_fast.hpp"
#include "astar_fast.hpp"

namespace v3::mob_ai_fast {
namespace {

using EvalMarketGoodsFn = std::int64_t* (WINAPI*)(std::int64_t* out,
                                                  const unsigned char* market,
                                                  const v3::ai_a39_fast::GoodsMap50* map);
using BuildMobGoodsFn = v3::ai_a39_fast::GoodsMap50* (WINAPI*)(const unsigned char* form,
                                                                v3::ai_a39_fast::GoodsMap50* out_map,
                                                                const unsigned char* opts_arr,
                                                                std::uint32_t flag);
using GetMarketGoodFn = unsigned char* (WINAPI*)(unsigned char* out_mg,
                                                 const unsigned char* market,
                                                 const unsigned char* good);
using CalcMarketPriceFn = std::int64_t* (WINAPI*)(std::int64_t* out_price,
                                                  const void* good_ptr,
                                                  const void* supply_ptr,
                                                  const void* demand_ptr,
                                                  const void* extra_ptr);
using GetGoodsMgrSlotFn = unsigned char** (WINAPI*)();
using InitAllocFn = void* (WINAPI*)(void*);
using AllocFn = void* (WINAPI*)(void*, std::size_t, std::size_t);
using GetObjByIdPtrFn = unsigned char* (WINAPI*)(const std::uint32_t* id_ptr);
using GetGlobalGameFn = unsigned char* (WINAPI*)();
using GetUnitGoodsDefFn = unsigned char* (WINAPI*)(const unsigned char* uform);
using GetGoodsObjFn = unsigned char* (WINAPI*)(const unsigned char* def);
using CalcUnitSupplyRatioFn = std::int64_t* (WINAPI*)(const unsigned char* gobj,
                                                      std::int64_t* out_sr,
                                                      std::uint8_t flag);
using IsFormMobFn = std::uint8_t (WINAPI*)(const unsigned char* form, std::uint8_t flag);
using GetFormScaleFallbackFn = std::int64_t* (WINAPI*)(const unsigned char* form,
                                                       std::int64_t* out_scale,
                                                       std::uint32_t mode);
using TlsAccumActiveFn = std::uint8_t (WINAPI*)();
using ObjBoolVcallFn = std::uint8_t (WINAPI*)(const unsigned char* obj);
using RtlDllShutdownFn = BOOLEAN (NTAPI*)();

unsigned char* g_image = nullptr;
EvalMarketGoodsFn g_orig_eval = nullptr;
BuildMobGoodsFn g_orig_bmg = nullptr;
GetMarketGoodFn g_fn_get_mg = nullptr;
CalcMarketPriceFn g_fn_calc_price = nullptr;
GetGoodsMgrSlotFn g_fn_get_goods_mgr = nullptr;
InitAllocFn g_fn_init_alloc = nullptr;
GetObjByIdPtrFn g_fn_get_country = nullptr;
GetObjByIdPtrFn g_fn_get_state = nullptr;
GetObjByIdPtrFn g_fn_get_unit = nullptr;
GetObjByIdPtrFn g_fn_get_form = nullptr;
GetObjByIdPtrFn g_fn_get_form_mod_obj = nullptr;
GetGlobalGameFn g_fn_get_global_game = nullptr;
GetUnitGoodsDefFn g_fn_get_unit_goods_def = nullptr;
GetGoodsObjFn g_fn_get_goods_obj = nullptr;
CalcUnitSupplyRatioFn g_fn_calc_supply_ratio = nullptr;
IsFormMobFn g_fn_is_form_mob = nullptr;
GetFormScaleFallbackFn g_fn_get_scale_fb = nullptr;
TlsAccumActiveFn g_fn_tls_accum_active = nullptr;

bool g_hooked = false;
bool g_enabled = false;
bool g_bmg_hooked = false;
bool g_bmg_enabled = false;
bool g_shadow = false;

std::atomic<DWORD> g_fls_slot{FLS_OUT_OF_INDEXES};
std::atomic<RtlDllShutdownFn> g_rtl_shutdown{nullptr};
std::atomic<std::uint8_t> g_tripped{0};

std::atomic<unsigned long long> g_calls{0};
std::atomic<unsigned long long> g_zero{0};
std::atomic<unsigned long long> g_price_hit{0};
std::atomic<unsigned long long> g_price_miss{0};
std::atomic<unsigned long long> g_fb{0};
std::atomic<unsigned long long> g_shadow_chk{0};
std::atomic<unsigned long long> g_shadow_diff{0};
std::atomic<unsigned long long> g_bmg_calls{0};
std::atomic<unsigned long long> g_bmg_fb{0};
std::atomic<unsigned long long> g_bmg_shk{0};
std::atomic<unsigned long long> g_bmg_sdiff{0};
#ifdef V3_PROFILE
long long g_qpc_freq = 0;
std::atomic<unsigned long long> g_eval_qpc{0};
std::atomic<unsigned long long> g_bmg_qpc{0};

inline long long qpc_now() noexcept {
    LARGE_INTEGER v{};
    QueryPerformanceCounter(&v);
    return v.QuadPart;
}
#endif

bool is_process_terminating() noexcept {
    RtlDllShutdownFn fn = g_rtl_shutdown.load(std::memory_order_acquire);
    if (!fn) {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const FARPROC proc = ntdll ? GetProcAddress(ntdll, "RtlDllShutdownInProgress") : nullptr;
        static_assert(sizeof(fn) == sizeof(proc));
        if (proc) {
            std::memcpy(&fn, &proc, sizeof(fn));
            g_rtl_shutdown.store(fn, std::memory_order_release);
        }
    }
    return fn != nullptr && fn() != 0;
}

VOID WINAPI worker_dtor(PVOID ptr) {
    if (!ptr || is_process_terminating()) return;
    HeapFree(GetProcessHeap(), 0, ptr);
}

WorkerState* get_or_create_worker() noexcept {
    const DWORD slot = g_fls_slot.load(std::memory_order_acquire);
    if (slot == FLS_OUT_OF_INDEXES) return nullptr;
    auto* ws = static_cast<WorkerState*>(FlsGetValue(slot));
    if (ws) return ws;
    ws = static_cast<WorkerState*>(
        HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(WorkerState)));
    if (!ws) return nullptr;
    if (!FlsSetValue(slot, ws)) {
        HeapFree(GetProcessHeap(), 0, ws);
        return nullptr;
    }
    return ws;
}

bool ensure_fls() noexcept {
    DWORD slot = g_fls_slot.load(std::memory_order_acquire);
    if (slot != FLS_OUT_OF_INDEXES) return true;
    slot = FlsAlloc(worker_dtor);
    if (slot == FLS_OUT_OF_INDEXES) return false;
    g_fls_slot.store(slot, std::memory_order_release);
    return true;
}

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

bool call_target_matches(const unsigned char* base, std::size_t site_rva,
                         std::uintptr_t expected_rva) noexcept {
    if (base[site_rva] != 0xe8u) return false;
    std::int32_t disp = 0;
    std::memcpy(&disp, base + site_rva + 1u, sizeof(disp));
    const auto target = static_cast<std::uintptr_t>(
        static_cast<std::intptr_t>(site_rva + 5u) + disp);
    return target == expected_rva;
}

inline std::uint8_t current_role() noexcept {
    return __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_ACQUIRE);
}

bool verify_bmg_anchors(const unsigned char* base) noexcept {
    return matches(base, kRvaBuildMobGoodsBody, kSigBuildMobGoodsBody24) &&
           matches(base, kRvaAddUnitMobGoods, kSigAddUnitMobGoods48) &&
           matches(base, kRvaCalcUnitMod, kSigCalcUnitMod32) &&
           matches(base, kRvaBreakdownCollapse, kSigBreakdownCollapse24) &&
           matches(base, kRvaBuildOptGoods, kSigBuildOptGoods32) &&
           matches(base, kRvaCalcUnitSupplyRatio, kSigCalcUnitSupplyRatio32) &&
           matches(base, kRvaGetUnitGoodsDef, kSigGetUnitGoodsDef24) &&
           matches(base, kRvaGetGoodsObj, kSigGetGoodsObj24) &&
           matches(base, kRvaGetGlobalGame, kSigGetGlobalGame24) &&
           matches(base, kRvaGetCountryById, kSigGetCountryById24) &&
           matches(base, kRvaGetStateById, kSigGetStateById24) &&
           matches(base, kRvaGetUnitById, kSigGetUnitById24) &&
           matches(base, kRvaGetFormById, kSigGetFormById24) &&
           matches(base, kRvaGetFormModObj, kSigGetFormModObj24) &&
           matches(base, kRvaModTableLookup, kSigModTableLookup24) &&
           matches(base, kRvaGetFormScaleFallback, kSigGetFormScaleFallback24) &&
           matches(base, 0x154146fu, kSigWordModType7) &&
           call_target_matches(base, 0x15410f7u, kRvaIsFormMob) &&
           call_target_matches(base, 0x154111du, kRvaGetFormScaleFallback) &&
           call_target_matches(base, 0x154115fu, kRvaBuildOptGoods) &&
           call_target_matches(base, 0x154123au, kRvaGetUnitById) &&
           call_target_matches(base, 0x1541262u, kRvaAddUnitMobGoods) &&
           call_target_matches(base, 0x15414a8u, kRvaCalcUnitMod) &&
           call_target_matches(base, 0x1541695u, kRvaModTableLookup) &&
           call_target_matches(base, 0x154217du, kRvaTlsAccumActive) &&
           call_target_matches(base, 0x0a9c9eeu, kRvaGetCountryById) &&
           call_target_matches(base, 0x0a9ca0bu, kRvaGetStateById) &&
           call_target_matches(base, 0x0a9ca54u, kRvaGetFormModRef) &&
           call_target_matches(base, 0x0a9ca73u, kRvaGetUnitGoodsDef) &&
           call_target_matches(base, 0x0a9ca7bu, kRvaGetGoodsObj) &&
           call_target_matches(base, 0x0a9ca8bu, kRvaCalcUnitSupplyRatio) &&
           call_target_matches(base, 0x0a9ca90u, kRvaGetGlobalGame) &&
           call_target_matches(base, 0x0a9cbbc, kRvaModTableLookup) &&
           call_target_matches(base, 0x0a9d1e7u, kRvaModTableLookup) &&
           call_target_matches(base, 0x0a9d243u, kRvaBreakdownCollapse) &&
           call_target_matches(base, 0x153eae5u, kRvaGetFormModObj);
}

bool materialize_values_only(v3::ai_a39_fast::GoodsMap50* out_map,
                             const std::int64_t (&vals)[128],
                             const std::uint64_t (&bm)[2]) {
    g_fn_init_alloc(&out_map->values);
    g_fn_init_alloc(&out_map->bd);
    out_map->vtbl = g_image + kRvaMapVtbl;
    out_map->bitmap[0] = bm[0];
    out_map->bitmap[1] = bm[1];
    out_map->zero = 0u;
    if ((bm[0] | bm[1]) == 0ULL) return true;

    const unsigned hi_idx = bm[1]
        ? (64u + (63u - static_cast<unsigned>(__builtin_clzll(bm[1]))))
        : (63u - static_cast<unsigned>(__builtin_clzll(bm[0])));
    const std::int32_t need = static_cast<std::int32_t>(hi_idx + 1u);
    void* alloc = out_map->values.alloc;
    if (!alloc) return false;
    void** vtbl = nullptr;
    std::memcpy(&vtbl, alloc, sizeof(vtbl));
    if (!vtbl || !vtbl[1]) return false;
    auto fn_alloc = reinterpret_cast<AllocFn>(vtbl[1]);
    auto* ptr = static_cast<std::int64_t*>(
        fn_alloc(alloc, static_cast<std::size_t>(need) * sizeof(std::int64_t), 8u));
    if (!ptr) return false;
    std::memset(ptr, 0, static_cast<std::size_t>(need) * sizeof(std::int64_t));
    for (std::size_t w = 0; w < 2u; ++w) {
        std::uint64_t word = bm[w];
        while (word != 0ULL) {
            const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
            word &= (word - 1ULL);
            const std::size_t idx = w * 64u + bit;
            ptr[idx] = vals[idx];
        }
    }
    out_map->values.ptr = ptr;
    out_map->values.cap = need;
    out_map->values.len = need;
    return true;
}

// Engine detour intentionally omits noexcept so engine exceptions unwind cleanly.
std::int64_t* WINAPI on_15f5be0(std::int64_t* out,
                                const unsigned char* market,
                                const v3::ai_a39_fast::GoodsMap50* map) {
    g_calls.fetch_add(1ULL, std::memory_order_relaxed);
    const bool tripped = g_tripped.load(std::memory_order_acquire) != 0u;
    if (!gate_15f5be0(g_enabled, tripped, current_role(), out, market, map)) {
        g_fb.fetch_add(1ULL, std::memory_order_relaxed);
        return g_orig_eval(out, market, map);
    }

    if ((map->bitmap[0] | map->bitmap[1]) == 0ULL) {
        g_zero.fetch_add(1ULL, std::memory_order_relaxed);
        if (__builtin_expect(g_shadow, 0)) {
            std::int64_t ref = 0;
            std::int64_t* ret = g_orig_eval(&ref, market, map);
            record_shadow_check(0, ref, g_shadow_chk, g_shadow_diff, g_tripped);
            *out = ref;
            return ret ? out : nullptr;
        }
        *out = 0;
        return out;
    }

    unsigned char** mgr_slot = g_fn_get_goods_mgr();
    const unsigned char* mgr = mgr_slot ? *mgr_slot : nullptr;
    const std::uint64_t ep = (!g_shadow) ? v3::astar_fast::current_updateai_epoch() : 0ULL;
    WorkerState* ws = (ep != 0ULL) ? get_or_create_worker() : nullptr;

#ifdef V3_PROFILE
    const long long t0 = (g_qpc_freq > 0) ? qpc_now() : 0;
#endif
    std::int64_t sum = 0;
    const bool ok = compute_market_dot_fast(
        *map, market, mgr, sum,
        [&](std::uint32_t idx, const unsigned char* good, std::int64_t& out_price) -> bool {
            if (ws && ep != 0ULL && ws->prices.lookup(ep, market, idx, out_price)) {
                g_price_hit.fetch_add(1ULL, std::memory_order_relaxed);
                return true;
            }
            g_price_miss.fetch_add(1ULL, std::memory_order_relaxed);
            alignas(16) unsigned char mg_buf[kMgBufSize]{};
            unsigned char* mg = g_fn_get_mg(mg_buf, market, good);
            if (!mg) return false;
            const void* good_ptr = nullptr;
            std::memcpy(&good_ptr, mg + kMgGoodPtrOff, sizeof(good_ptr));
            if (!good_ptr) return false;
            std::int64_t* pret = g_fn_calc_price(
                &out_price, good_ptr, mg + kMgSupplyOff, mg + kMgDemandOff, mg + kMgExtraOff);
            if (!pret) return false;
            if (ws && ep != 0ULL && v3::astar_fast::current_updateai_epoch() == ep) {
                ws->prices.store(ep, market, idx, out_price);
            }
            return true;
        });
#ifdef V3_PROFILE
    if (g_qpc_freq > 0) {
        const long long dt = qpc_now() - t0;
        if (dt > 0) g_eval_qpc.fetch_add(static_cast<unsigned long long>(dt), std::memory_order_relaxed);
    }
#endif

    if (!ok) {
        g_fb.fetch_add(1ULL, std::memory_order_relaxed);
        return g_orig_eval(out, market, map);
    }

    if (__builtin_expect(g_shadow, 0)) {
        std::int64_t ref = 0;
        std::int64_t* ret = g_orig_eval(&ref, market, map);
        record_shadow_check(sum, ref, g_shadow_chk, g_shadow_diff, g_tripped);
        *out = ref;
        return ret ? out : nullptr;
    }

    *out = sum;
    return out;
}

bool maps_equal_values_only(const v3::ai_a39_fast::GoodsMap50& ref,
                            const std::int64_t (&vals)[128],
                            const std::uint64_t (&bm)[2]) noexcept {
    if (ref.bitmap[0] != bm[0] || ref.bitmap[1] != bm[1]) return false;
    if ((bm[0] | bm[1]) == 0ULL) return true;
    if (!ref.values.ptr || ref.values.len <= 0) return false;
    const auto* rvals = static_cast<const std::int64_t*>(ref.values.ptr);
    for (std::size_t w = 0; w < 2u; ++w) {
        std::uint64_t word = bm[w];
        while (word != 0ULL) {
            const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
            word &= (word - 1ULL);
            const std::size_t idx = w * 64u + bit;
            if (idx >= static_cast<std::size_t>(ref.values.len) || rvals[idx] != vals[idx]) {
                return false;
            }
        }
    }
    return true;
}

// Engine detour intentionally omits noexcept so engine exceptions unwind cleanly.
v3::ai_a39_fast::GoodsMap50* WINAPI on_1541030(const unsigned char* form,
                                                v3::ai_a39_fast::GoodsMap50* out_map,
                                                const unsigned char* opts_arr,
                                                std::uint32_t flag) {
    const auto ret_addr = reinterpret_cast<std::uintptr_t>(
#ifdef _MSC_VER
        _ReturnAddress()
#else
        __builtin_return_address(0)
#endif
    );
    const auto img_addr = reinterpret_cast<std::uintptr_t>(g_image);
    const std::uintptr_t ret_rva =
        (ret_addr >= img_addr) ? (ret_addr - img_addr) : ~std::uintptr_t{0};
    if (!g_bmg_enabled || !g_enabled ||
        g_tripped.load(std::memory_order_acquire) != 0u ||
        current_role() != 0u || !form || !out_map || !opts_arr ||
        !is_bmg_values_only_ret(ret_rva)) {
        return g_orig_bmg(form, out_map, opts_arr, flag);
    }

    std::int32_t mode = 0;
    std::memcpy(&mode, form + v3::ai_a39_fast::kObjModeOff, sizeof(mode));
    if (mode == 1) {
        return g_orig_bmg(form, out_map, opts_arr, flag);
    }

    g_bmg_calls.fetch_add(1ULL, std::memory_order_relaxed);
#ifdef V3_PROFILE
    const long long t0 = (g_qpc_freq > 0) ? qpc_now() : 0;
#endif
    std::int64_t vals[128];
    std::uint64_t bm[2]{};
    const bool ok = eval_army_goods_values_only(form, opts_arr, flag, vals, bm);
#ifdef V3_PROFILE
    if (g_qpc_freq > 0) {
        const long long dt = qpc_now() - t0;
        if (dt > 0) g_bmg_qpc.fetch_add(static_cast<unsigned long long>(dt), std::memory_order_relaxed);
    }
#endif
    if (!ok) {
        g_bmg_fb.fetch_add(1ULL, std::memory_order_relaxed);
        return g_orig_bmg(form, out_map, opts_arr, flag);
    }

    if (__builtin_expect(g_shadow, 0)) {
        v3::ai_a39_fast::GoodsMap50* ret = g_orig_bmg(form, out_map, opts_arr, flag);
        g_bmg_shk.fetch_add(1ULL, std::memory_order_relaxed);
        if (!ret || !maps_equal_values_only(*ret, vals, bm)) {
            g_bmg_sdiff.fetch_add(1ULL, std::memory_order_relaxed);
            g_tripped.store(1u, std::memory_order_release);
        }
        return ret;
    }

    if (!materialize_values_only(out_map, vals, bm)) {
        g_bmg_fb.fetch_add(1ULL, std::memory_order_relaxed);
        return g_orig_bmg(form, out_map, opts_arr, flag);
    }
    return out_map;
}

} // namespace

bool eval_army_goods_values_only(const unsigned char* form,
                                 const unsigned char* opts_arr,
                                 std::uint32_t flag,
                                 std::int64_t (&out_vals)[128],
                                 std::uint64_t (&out_bm)[2]) {
    // Callers must only read indices whose bit is set in out_bm[0..1].
    out_bm[0] = 0ULL;
    out_bm[1] = 0ULL;

    if (!g_bmg_enabled || !g_image || !form || !opts_arr ||
        g_tripped.load(std::memory_order_acquire) != 0u ||
        current_role() != 0u) {
        return false;
    }
    if (g_fn_tls_accum_active() != 0u) {
        return false;
    }

    std::int32_t mode = 0;
    std::memcpy(&mode, form + v3::ai_a39_fast::kObjModeOff, sizeof(mode));
    if (mode == 1) return false;

    unsigned char** mgr_slot = g_fn_get_goods_mgr();
    const unsigned char* goods_db = mgr_slot ? *mgr_slot : nullptr;
    if (!goods_db) return false;

    std::int32_t db_flag = 0;
    std::int32_t ng = 0;
    const unsigned char* const* goods_arr = nullptr;
    const std::uint16_t* mod_words = nullptr;
    std::memcpy(&db_flag, goods_db + v3::ai_a39_fast::kGoodsMgrFlagOff, sizeof(db_flag));
    std::memcpy(&ng, goods_db + v3::ai_a39_fast::kGoodsMgrCountOff, sizeof(ng));
    std::memcpy(&goods_arr, goods_db + v3::ai_a39_fast::kGoodsMgrArrOff, sizeof(goods_arr));
    std::memcpy(&mod_words, goods_db + kGoodsDbModWordsOff, sizeof(mod_words));
    if (db_flag != 0 || !goods_arr || !mod_words || ng <= 0 ||
        static_cast<std::size_t>(ng) > v3::ai_a39_fast::kMaxFastGoods) {
        return false;
    }

    // Scale computation matching 0x15410dc..0x1541128.
    std::int64_t scale = 0;
    if (flag == 1u) {
        scale = 100000LL;
    } else {
        std::uint8_t mob_byte = 0u;
        std::memcpy(&mob_byte, form + v3::ai_a39_fast::kObjMobilizedByteOff, sizeof(mob_byte));
        if ((mob_byte & 1u) != 0u || g_fn_is_form_mob(form, 0u) != 0u) {
            std::memcpy(&scale, form + v3::ai_a39_fast::kObjMobProgOff, sizeof(scale));
            if (scale <= 0) {
                std::int64_t fb_scale = 0;
                std::int64_t* sret = g_fn_get_scale_fb(form, &fb_scale, 2u);
                scale = sret ? *sret : 0;
            }
        }
    }

    const unsigned char* const* opts_ptrs = nullptr;
    std::int32_t opts_cnt = 0;
    std::memcpy(&opts_ptrs, opts_arr + 0x00u, sizeof(opts_ptrs));
    std::memcpy(&opts_cnt, opts_arr + 0x0cu, sizeof(opts_cnt));
    if (opts_cnt < 0 || (opts_cnt > 0 && !opts_ptrs)) return false;

    // Loop 1: hoist opt_vals across all units (skipped when scale <= 0).
    std::int64_t opt_vals[128];
    std::uint64_t opt_bm[2]{};
    if (scale > 0) {
        for (std::int32_t k = 0; k < opts_cnt; ++k) {
            if (!accumulate_option_goods_vals(
                    opts_ptrs[k], goods_arr, ng, mod_words, scale, opt_vals, opt_bm)) {
                return false;
            }
        }
    }

    // Loop 2: ALWAYS runs even when scale <= 0 (0x1541128 -> 0x154121c).
    const std::uint32_t* unit_ids = nullptr;
    std::int32_t unit_cnt = 0;
    std::memcpy(&unit_ids, form + 0x50u, sizeof(unit_ids));
    std::memcpy(&unit_cnt, form + 0x5cu, sizeof(unit_cnt));
    if (unit_cnt < 0 || (unit_cnt > 0 && !unit_ids)) return false;
    if (unit_cnt == 0) return true;

    std::uint16_t mod_word = 0xffffu;
    std::memcpy(&mod_word, g_image + kRvaWordModType, sizeof(mod_word));

    // Loop-invariant caches (valid within one synchronous army eval).
    bool has_country = false;
    std::uint32_t cached_cid = 0u;
    std::int64_t cached_c_mod = 0;

    struct StateModSlot {
        std::uint32_t sid;
        std::uint8_t valid;
        std::uint8_t pad[3];
        std::int64_t val;
    };
    StateModSlot state_cache[8]{};

    bool has_uform = false;
    std::uint32_t cached_ufid = 0u;
    std::int64_t cached_supply_term = 0;
    std::int64_t cached_f_mod = 0;

    const bool has_any_ov =
        (scale > 0 && opts_cnt > 0 && has_any_override_table(opts_ptrs, opts_cnt));
    OverrideScaleCache ov_cache;
    if (has_any_ov) {
        ov_cache.checked[0] = 0ULL;
        ov_cache.checked[1] = 0ULL;
        ov_cache.active[0] = 0ULL;
        ov_cache.active[1] = 0ULL;
    }
    std::int64_t u_vals[128];

    for (std::int32_t ui = 0; ui < unit_cnt; ++ui) {
        std::uint32_t uid = unit_ids[ui];
        const unsigned char* unit = g_fn_get_unit(&uid);
        if (!unit) return false;
        std::int64_t u18 = 0;
        std::memcpy(&u18, unit + 0x18u, sizeof(u18));
        if (u18 <= 0) continue;

        const unsigned char* u30 = nullptr;
        std::memcpy(&u30, unit + 0x30u, sizeof(u30));
        if (!u30) return false;
        std::int64_t u30_58 = 0;
        std::memcpy(&u30_58, u30 + 0x58u, sizeof(u30_58));
        const std::int64_t r14 =
            (u18 == u30_58 && u18 <= 92233720368547LL)
                ? 100000LL
                : div_100k(
                      static_cast<std::int64_t>(static_cast<std::uint64_t>(u18) * 100000ULL),
                      static_cast<std::int64_t>(static_cast<std::uint64_t>(u30_58) * 100000ULL));

        // Exact 0xa9c990 + 0xcc9dc0 value-only modifier sum.
        std::int64_t mod = 100000LL;
        if (mod_word != 0xffffu) {
            std::uint32_t cid = 0u;
            std::memcpy(&cid, unit + 0x48u, sizeof(cid));
            if (!has_country || cid != cached_cid) {
                const unsigned char* country = g_fn_get_country(&cid);
                if (!country) return false;
                const unsigned char* c_mod = nullptr;
                std::memcpy(&c_mod, country + 0xa28u, sizeof(c_mod));
                cached_c_mod = c_mod ? mod_lookup(c_mod + 0x10u, mod_word) : 0;
                cached_cid = cid;
                has_country = true;
            }

            std::uint32_t sid = 0u;
            std::memcpy(&sid, unit + 0x4cu, sizeof(sid));
            StateModSlot& sslot = state_cache[sid & 7u];
            if (!sslot.valid || sslot.sid != sid) {
                const unsigned char* state = g_fn_get_state(&sid);
                if (!state) return false;
                const unsigned char* s260 = nullptr;
                std::memcpy(&s260, state + 0x260u, sizeof(s260));
                if (!s260) return false;
                const unsigned char* s_mod = nullptr;
                std::memcpy(&s_mod, s260 + 0x50u, sizeof(s_mod));
                sslot.val = s_mod ? mod_lookup(s_mod + 0x10u, mod_word) : 0;
                sslot.sid = sid;
                sslot.valid = 1u;
            }
            const std::int64_t s_mod_val = sslot.val;

            std::uint32_t ufid = 0u;
            std::memcpy(&ufid, unit + 0x58u, sizeof(ufid));
            if (!has_uform || ufid != cached_ufid) {
                const unsigned char* uform = g_fn_get_form(&ufid);
                if (!uform) return false;

                std::int64_t supply_term = 0;
                const unsigned char* def = g_fn_get_unit_goods_def(uform);
                if (!def) return false;
                const unsigned char* gobj = g_fn_get_goods_obj(def);
                if (!gobj) return false;
                std::int64_t sr = 0;
                g_fn_calc_supply_ratio(gobj, &sr, 0u);
                if (sr > 0) {
                    const unsigned char* gg = g_fn_get_global_game();
                    if (!gg) return false;
                    const unsigned char* g320 = nullptr;
                    std::memcpy(&g320, gg + 0x320u, sizeof(g320));
                    if (!g320) return false;
                    supply_term = v3::ai_a39_fast::dot_mul_100k(
                        mod_lookup(g320 + 0x48u, mod_word), sr);
                }

                std::int64_t f_mod_val = 0;
                std::uint32_t fobj_id = 0u;
                std::memcpy(&fobj_id, uform + 0x4cu, sizeof(fobj_id));
                const unsigned char* fobj = g_fn_get_form_mod_obj(&fobj_id);
                if (!fobj) return false;
                void** fvtbl = nullptr;
                std::memcpy(&fvtbl, fobj, sizeof(fvtbl));
                if (!fvtbl || !fvtbl[1]) return false;
                auto fn_active = reinterpret_cast<ObjBoolVcallFn>(fvtbl[1]);
                if (fn_active(fobj) != 0u) {
                    const unsigned char* c8 = nullptr;
                    std::memcpy(&c8, fobj + 0xc8u, sizeof(c8));
                    if (!c8) return false;
                    const unsigned char* f_mod = nullptr;
                    std::memcpy(&f_mod, c8 + 0x50u, sizeof(f_mod));
                    f_mod_val = f_mod ? mod_lookup(f_mod + 0x10u, mod_word) : 0;
                }

                cached_supply_term = supply_term;
                cached_f_mod = f_mod_val;
                cached_ufid = ufid;
                has_uform = true;
            }

            std::int64_t unit_mod_val = 0;
            std::int64_t u28 = 0;
            std::memcpy(&u28, unit + 0x28u, sizeof(u28));
            if (u28 == 100000LL) {
                const unsigned char* u40 = nullptr;
                std::memcpy(&u40, unit + 0x40u, sizeof(u40));
                if (!u40) return false;
                const unsigned char* unit_tbl = nullptr;
                std::memcpy(&unit_tbl, u40 + 0x50u, sizeof(unit_tbl));
                unit_mod_val = unit_tbl ? mod_lookup(unit_tbl, mod_word) : 0;
            }

            mod = collapse_unit_mod(
                cached_c_mod,
                s_mod_val,
                cached_supply_term,
                unit_mod_val,
                select_form_mod_for_unit(u28, cached_f_mod));
        }

        const std::int64_t base_scale = v3::ai_a39_fast::dot_mul_100k(mod, r14);
        std::uint64_t u_bm[2]{};

        // Exact 0x148bb10: Entry28 stride 0x28 ([+0x00]=good*, [+0x08]=int64 val).
        if (base_scale != 0) {
            const unsigned char* entries = nullptr;
            std::int32_t entry_cnt = 0;
            std::memcpy(&entries, u30 + 0x170u, sizeof(entries));
            std::memcpy(&entry_cnt, u30 + 0x17cu, sizeof(entry_cnt));
            if (entry_cnt < 0 || (entry_cnt > 0 && !entries)) return false;
            for (std::int32_t ei = 0; ei < entry_cnt; ++ei) {
                const unsigned char* ep = entries + static_cast<std::size_t>(ei) * kUnitEntryStride;
                const unsigned char* good = nullptr;
                std::int64_t eval = 0;
                std::memcpy(&good, ep + 0x00u, sizeof(good));
                std::memcpy(&eval, ep + 0x08u, sizeof(eval));
                if (!good) return false;
                std::int32_t idx = -1;
                std::memcpy(&idx, good + 0x10u, sizeof(idx));
                if (idx < 0 || static_cast<std::size_t>(idx) >= v3::ai_a39_fast::kMaxFastGoods) {
                    return false;
                }
                add_goods_val(u_vals, u_bm, static_cast<std::uint32_t>(idx),
                              v3::ai_a39_fast::dot_mul_100k(eval, base_scale));
            }
        }

        if (scale > 0) {
            for (std::size_t w = 0; w < 2u; ++w) {
                std::uint64_t word = opt_bm[w];
                while (word != 0ULL) {
                    const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
                    word &= (word - 1ULL);
                    const std::uint32_t idx = static_cast<std::uint32_t>(w * 64u + bit);
                    add_goods_val(u_vals, u_bm, idx,
                                  v3::ai_a39_fast::dot_mul_100k(opt_vals[idx], r14));
                }
            }
            if (has_any_ov) {
                apply_unit_overrides_cached(
                    u_vals, u_bm, mod_words, opts_ptrs, opts_cnt, scale, r14, ov_cache);
            }
        }

        // Exact 0x148b030: merge u_vals into out_vals.
        for (std::size_t w = 0; w < 2u; ++w) {
            std::uint64_t word = u_bm[w];
            while (word != 0ULL) {
                const unsigned bit = static_cast<unsigned>(__builtin_ctzll(word));
                word &= (word - 1ULL);
                const std::uint32_t idx = static_cast<std::uint32_t>(w * 64u + bit);
                add_goods_val(out_vals, out_bm, idx, u_vals[idx]);
            }
        }
    }

    return true;
}

bool prepare(unsigned char* base, bool enable) noexcept {
    g_image = base;
    g_orig_eval = nullptr;
    g_orig_bmg = nullptr;
    g_fn_get_mg = nullptr;
    g_fn_calc_price = nullptr;
    g_fn_get_goods_mgr = nullptr;
    g_fn_init_alloc = nullptr;
    g_fn_get_country = nullptr;
    g_fn_get_state = nullptr;
    g_fn_get_unit = nullptr;
    g_fn_get_form = nullptr;
    g_fn_get_form_mod_obj = nullptr;
    g_fn_get_global_game = nullptr;
    g_fn_get_unit_goods_def = nullptr;
    g_fn_get_goods_obj = nullptr;
    g_fn_calc_supply_ratio = nullptr;
    g_fn_is_form_mob = nullptr;
    g_fn_get_scale_fb = nullptr;
    g_fn_tls_accum_active = nullptr;
    g_hooked = false;
    g_enabled = false;
    g_bmg_hooked = false;
    g_bmg_enabled = false;
    g_shadow = false;
    g_tripped.store(0u, std::memory_order_relaxed);
    g_calls.store(0ULL, std::memory_order_relaxed);
    g_zero.store(0ULL, std::memory_order_relaxed);
    g_price_hit.store(0ULL, std::memory_order_relaxed);
    g_price_miss.store(0ULL, std::memory_order_relaxed);
    g_fb.store(0ULL, std::memory_order_relaxed);
    g_shadow_chk.store(0ULL, std::memory_order_relaxed);
    g_shadow_diff.store(0ULL, std::memory_order_relaxed);
    g_bmg_calls.store(0ULL, std::memory_order_relaxed);
    g_bmg_fb.store(0ULL, std::memory_order_relaxed);
    g_bmg_shk.store(0ULL, std::memory_order_relaxed);
    g_bmg_sdiff.store(0ULL, std::memory_order_relaxed);
#ifdef V3_PROFILE
    g_eval_qpc.store(0ULL, std::memory_order_relaxed);
    g_bmg_qpc.store(0ULL, std::memory_order_relaxed);
    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) g_qpc_freq = freq.QuadPart;
#endif

    if (!enable || !base) return true;

    char env[16]{};
    if (read_env("V3PERF_MOB_AI_FAST", env, sizeof(env)) && !parse_enabled_env(env)) {
        return true;
    }
    if (read_env("V3PERF_MOB_AI_SHADOW", env, sizeof(env))) {
        g_shadow = parse_shadow_env(env);
    }

    if (!matches(base, kRvaEvalMarketGoods, kSigEvalMarketGoods32) ||
        !call_target_matches(base, kSiteCallExpand, kRvaExpandMap) ||
        !call_target_matches(base, kSiteCallGetMg, kRvaGetMarketGood) ||
        !call_target_matches(base, kSiteCallCalcPrice, kRvaCalcMarketPrice)) {
        return true;
    }

    if (!ensure_fls()) return true;

    g_fn_get_mg = reinterpret_cast<GetMarketGoodFn>(base + kRvaGetMarketGood);
    g_fn_calc_price = reinterpret_cast<CalcMarketPriceFn>(base + kRvaCalcMarketPrice);
    g_fn_get_goods_mgr = reinterpret_cast<GetGoodsMgrSlotFn>(base + kRvaGetGoodsMgr);

    void* orig = nullptr;
    if (MH_CreateHook(base + kRvaEvalMarketGoods,
                      reinterpret_cast<void*>(&on_15f5be0), &orig) != MH_OK) {
        return true;
    }
    g_orig_eval = reinterpret_cast<EvalMarketGoodsFn>(orig);
    g_hooked = true;
    g_enabled = true;

    // Wave 2: values-only army goods builder + 0x1541030 hook for Action 19 call sites.
    if (verify_bmg_anchors(base)) {
        g_fn_init_alloc = reinterpret_cast<InitAllocFn>(base + kRvaInitAlloc);
        g_fn_get_country = reinterpret_cast<GetObjByIdPtrFn>(base + kRvaGetCountryById);
        g_fn_get_state = reinterpret_cast<GetObjByIdPtrFn>(base + kRvaGetStateById);
        g_fn_get_unit = reinterpret_cast<GetObjByIdPtrFn>(base + kRvaGetUnitById);
        g_fn_get_form = reinterpret_cast<GetObjByIdPtrFn>(base + kRvaGetFormById);
        g_fn_get_form_mod_obj = reinterpret_cast<GetObjByIdPtrFn>(base + kRvaGetFormModObj);
        g_fn_get_global_game = reinterpret_cast<GetGlobalGameFn>(base + kRvaGetGlobalGame);
        g_fn_get_unit_goods_def = reinterpret_cast<GetUnitGoodsDefFn>(base + kRvaGetUnitGoodsDef);
        g_fn_get_goods_obj = reinterpret_cast<GetGoodsObjFn>(base + kRvaGetGoodsObj);
        g_fn_calc_supply_ratio = reinterpret_cast<CalcUnitSupplyRatioFn>(base + kRvaCalcUnitSupplyRatio);
        g_fn_is_form_mob = reinterpret_cast<IsFormMobFn>(base + kRvaIsFormMob);
        g_fn_get_scale_fb = reinterpret_cast<GetFormScaleFallbackFn>(base + kRvaGetFormScaleFallback);
        g_fn_tls_accum_active = reinterpret_cast<TlsAccumActiveFn>(base + kRvaTlsAccumActive);

        void* orig_bmg = nullptr;
        if (MH_CreateHook(base + kRvaBuildMobGoods,
                          reinterpret_cast<void*>(&on_1541030), &orig_bmg) == MH_OK) {
            g_orig_bmg = reinterpret_cast<BuildMobGoodsFn>(orig_bmg);
            g_bmg_hooked = true;
            g_bmg_enabled = true;
        }
    }
    return true;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!g_image) return 0;
#ifdef V3_PROFILE
    const auto to_ms = [](const std::atomic<unsigned long long>& q) noexcept -> double {
        if (g_qpc_freq <= 0) return 0.0;
        return static_cast<double>(q.load(std::memory_order_relaxed)) * 1000.0 /
               static_cast<double>(g_qpc_freq);
    };
#endif
    return format_summary(
        buf, cap,
        g_hooked ? 1u : 0u,
        g_enabled ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_tripped.load(std::memory_order_relaxed),
        g_calls.load(std::memory_order_relaxed),
        g_zero.load(std::memory_order_relaxed),
        g_price_hit.load(std::memory_order_relaxed),
        g_price_miss.load(std::memory_order_relaxed),
        g_fb.load(std::memory_order_relaxed),
        g_shadow_chk.load(std::memory_order_relaxed),
        g_shadow_diff.load(std::memory_order_relaxed),
        g_bmg_calls.load(std::memory_order_relaxed),
        g_bmg_fb.load(std::memory_order_relaxed),
        g_bmg_shk.load(std::memory_order_relaxed),
        g_bmg_sdiff.load(std::memory_order_relaxed)
#ifdef V3_PROFILE
        , to_ms(g_eval_qpc), to_ms(g_bmg_qpc)
#endif
        );
}

} // namespace v3::mob_ai_fast
