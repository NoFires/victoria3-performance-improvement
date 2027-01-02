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
#include <type_traits>
#include "ai_a39_fast.hpp"
#include "astar_fast.hpp"
#include "../gui/live_logic.hpp"
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::gui_cache {
std::uint64_t current_sel_epoch() noexcept;
}

namespace v3::mob_ai_fast {
bool eval_army_goods_values_only(const unsigned char* form,
                                 const unsigned char* opts_arr,
                                 std::uint32_t flag,
                                 std::int64_t (&out_vals)[128],
                                 std::uint64_t (&out_bm)[2]);
}

namespace v3::ai_a39_fast {
namespace {

using TravelTimeFn = unsigned char* (WINAPI*)(const unsigned char*, unsigned char*,
                                              const unsigned char*, const void*,
                                              std::uint8_t, void*);
// 0x15354be loads a fixed-point scalar into R8. The native function saves it in RBX.
using FormationSpeedFn = std::int64_t* (WINAPI*)(const unsigned char*, std::int64_t*,
                                                 std::int64_t, const void*, void*);
using DotEvalFn = std::int64_t* (WINAPI*)(const unsigned char*, std::int64_t*, std::uint32_t);
using InitAllocFn = void* (WINAPI*)(void*);
using BuildMode1Fn = void (WINAPI*)(const unsigned char*, GoodsMap50*);
using BuildModeOtherFn = void (WINAPI*)(const unsigned char*, GoodsMap50*,
                                        const unsigned char*, std::uint32_t);
using GetGoodsMgrSlotFn = unsigned char** (WINAPI*)();
using TlsAccumActiveFn = std::uint8_t (WINAPI*)();
using AllocDeallocFn = void (WINAPI*)(void*, void*);
using RtlDllShutdownFn = BOOLEAN (NTAPI*)();

unsigned char* g_image = nullptr;
TravelTimeFn g_orig_travel = nullptr;
FormationSpeedFn g_orig_speed = nullptr;
DotEvalFn g_orig_dot = nullptr;
InitAllocFn g_fn_init_alloc = nullptr;
BuildMode1Fn g_fn_build_m1 = nullptr;
BuildModeOtherFn g_fn_build_other = nullptr;
GetGoodsMgrSlotFn g_fn_get_goods_mgr = nullptr;
TlsAccumActiveFn g_fn_tls_accum_active = nullptr;

bool g_travel_hooked = false;
bool g_speed_hooked = false;
bool g_dot_hooked = false;
bool g_cache_enabled = false;
bool g_dot_enabled = false;
bool g_ui_dot_cache_enabled = false;
bool g_shadow = false;
bool g_dot_shadow = false;

std::atomic<DWORD> g_fls_slot{FLS_OUT_OF_INDEXES};
std::atomic<RtlDllShutdownFn> g_rtl_shutdown{nullptr};
std::atomic<std::uint8_t> g_tripped{0};
std::atomic<std::uint8_t> g_dot_tripped{0};
std::atomic<std::uint32_t> g_first_diff_mask{0};

#ifdef V3_PROFILE
long long g_qpc_freq = 0;
std::atomic<unsigned long long> g_tr_in_ep{0};
std::atomic<unsigned long long> g_tr_out_ep{0};
std::atomic<unsigned long long> g_tr_hits{0};
std::atomic<unsigned long long> g_tr_misses{0};
std::atomic<unsigned long long> g_tr_r9{0};
std::atomic<unsigned long long> g_tr_extra{0};
std::atomic<unsigned long long> g_sp_in_ep{0};
std::atomic<unsigned long long> g_sp_out_ep{0};
std::atomic<unsigned long long> g_sp_hits{0};
std::atomic<unsigned long long> g_sp_misses{0};
std::atomic<unsigned long long> g_sp_tip{0};
std::atomic<unsigned long long> g_sp_bt{0};
std::atomic<unsigned long long> g_dot_b1_calls{0};
std::atomic<unsigned long long> g_dot_b1_qpc{0};
std::atomic<unsigned long long> g_dot_b2_calls{0};
std::atomic<unsigned long long> g_dot_b2_qpc{0};
std::atomic<unsigned long long> g_dot_zero{0};
std::atomic<unsigned long long> g_dot_fb{0};
std::atomic<unsigned long long> g_ui_dot_hit{0};
std::atomic<unsigned long long> g_ai_dot_hit{0};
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

WorkerCache* get_or_create_worker() noexcept {
    const DWORD slot = g_fls_slot.load(std::memory_order_acquire);
    if (slot == FLS_OUT_OF_INDEXES) return nullptr;
    auto* wc = static_cast<WorkerCache*>(FlsGetValue(slot));
    if (wc) return wc;
    wc = static_cast<WorkerCache*>(
        HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(WorkerCache)));
    if (!wc) return nullptr;
    if (!FlsSetValue(slot, wc)) {
        HeapFree(GetProcessHeap(), 0, wc);
        return nullptr;
    }
    return wc;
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

bool rip_target_matches(const unsigned char* base, std::size_t ins_rva,
                        std::size_t ins_len, std::uintptr_t expected_rva) noexcept {
    std::int32_t disp = 0;
    std::memcpy(&disp, base + ins_rva + ins_len - 4u, sizeof(disp));
    const auto target = static_cast<std::uintptr_t>(
        static_cast<std::intptr_t>(ins_rva + ins_len) + disp);
    return target == expected_rva;
}

inline std::uint8_t current_role() noexcept {
    return __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_ACQUIRE);
}

inline std::int32_t current_access() noexcept {
    return __atomic_load_n(
        reinterpret_cast<const std::int32_t*>(g_image + kRvaAccessFlag), __ATOMIC_ACQUIRE);
}

inline std::int32_t read_logic_ver(const unsigned char* logic) noexcept {
    return __atomic_load_n(
        reinterpret_cast<const std::int32_t*>(logic + 0x08u), __ATOMIC_ACQUIRE);
}

inline void latch_diff(std::atomic<std::uint8_t>& trip_flag, std::uint32_t bit) noexcept {
    std::uint32_t zero = 0u;
    g_first_diff_mask.compare_exchange_strong(zero, bit, std::memory_order_acq_rel);
    trip_flag.store(1u, std::memory_order_release);
}

#ifdef V3_PROFILE
inline long long qpc_now() noexcept {
    LARGE_INTEGER v{};
    QueryPerformanceCounter(&v);
    return v.QuadPart;
}
#endif

void release_array_segment(PdxArrayHdr& seg) {
    if (!seg.ptr) return;
    seg.len = 0;
    void* alloc = seg.alloc;
    void* ptr = seg.ptr;
    seg.ptr = nullptr;
    seg.cap = 0;
    if (alloc) {
        void** vtbl = nullptr;
        std::memcpy(&vtbl, alloc, sizeof(vtbl));
        if (vtbl && vtbl[2]) {
            auto dealloc = reinterpret_cast<AllocDeallocFn>(vtbl[2]);
            dealloc(alloc, ptr);
        }
    }
}

struct GoodsMapGuard {
    GoodsMap50* map = nullptr;
    explicit GoodsMapGuard(GoodsMap50& m) noexcept : map(&m) {}
    ~GoodsMapGuard() {
        if (!map) return;
        // Release bd (+0x30) then values (+0x08), matching 0x1542329..0x1542367.
        release_array_segment(map->bd);
        release_array_segment(map->values);
    }
    GoodsMapGuard(const GoodsMapGuard&) = delete;
    GoodsMapGuard& operator=(const GoodsMapGuard&) = delete;
};

// Engine detours intentionally omit noexcept so MSVC C++ exceptions unwind cleanly.
unsigned char* WINAPI on_1535440(const unsigned char* formation,
                                 unsigned char* out,
                                 const unsigned char* dst,
                                 const void* opt_filter,
                                 std::uint8_t speed_flag,
                                 void* out_extra) {
    const std::uint64_t ep = v3::astar_fast::current_updateai_epoch();
#ifdef V3_PROFILE
    if (ep != 0ULL) g_tr_in_ep.fetch_add(1ULL, std::memory_order_relaxed);
    else g_tr_out_ep.fetch_add(1ULL, std::memory_order_relaxed);
    if (opt_filter != nullptr) g_tr_r9.fetch_add(1ULL, std::memory_order_relaxed);
    if (out_extra != nullptr) g_tr_extra.fetch_add(1ULL, std::memory_order_relaxed);
#endif
    const bool tripped = g_tripped.load(std::memory_order_relaxed) != 0u;
    if (!gate_1535440(g_cache_enabled, tripped, ep, current_role(),
                      formation, out, dst, opt_filter, out_extra)) {
        return g_orig_travel(formation, out, dst, opt_filter, speed_flag, out_extra);
    }

    WorkerCache* wc = get_or_create_worker();
    if (!wc) {
        return g_orig_travel(formation, out, dst, opt_filter, speed_flag, out_extra);
    }

    unsigned char cached[kTravelResultSize]{};
    if (wc->travel.lookup(ep, formation, dst, speed_flag, cached)) {
        if (__builtin_expect(g_shadow, 0)) {
            unsigned char* ret = g_orig_travel(formation, out, dst, opt_filter, speed_flag, out_extra);
            if (!travel_result6_equal(cached, out)) {
                latch_diff(g_tripped, kDiffTravel6);
                return ret;
            }
#ifdef V3_PROFILE
            g_tr_hits.fetch_add(1ULL, std::memory_order_relaxed);
#endif
            return ret;
        }
        write_travel_result6(out, cached);
#ifdef V3_PROFILE
        g_tr_hits.fetch_add(1ULL, std::memory_order_relaxed);
#endif
        return out;
    }

#ifdef V3_PROFILE
    g_tr_misses.fetch_add(1ULL, std::memory_order_relaxed);
#endif
    unsigned char* ret = g_orig_travel(formation, out, dst, opt_filter, speed_flag, out_extra);
    if (v3::astar_fast::current_updateai_epoch() == ep) {
        wc->travel.store(ep, formation, dst, speed_flag, out);
    }
    return ret;
}

std::int64_t* WINAPI on_1533ae0(const unsigned char* formation,
                                std::int64_t* out_speed,
                                std::int64_t base_speed_val,
                                const void* owner_or_loc,
                                void* tooltip) {
    const std::uint64_t ep = v3::astar_fast::current_updateai_epoch();
    const auto role = current_role();
    const bool bt = role == 0u && is_debug_teleport_active(g_image);
#ifdef V3_PROFILE
    if (ep != 0ULL) g_sp_in_ep.fetch_add(1ULL, std::memory_order_relaxed);
    else g_sp_out_ep.fetch_add(1ULL, std::memory_order_relaxed);
    if (tooltip != nullptr) g_sp_tip.fetch_add(1ULL, std::memory_order_relaxed);
    if (bt) g_sp_bt.fetch_add(1ULL, std::memory_order_relaxed);
#endif
    const bool tripped = g_tripped.load(std::memory_order_relaxed) != 0u;
    if (!gate_1533ae0(g_cache_enabled, tripped, ep, role, bt,
                      formation, out_speed, base_speed_val, owner_or_loc, tooltip)) {
        return g_orig_speed(formation, out_speed, base_speed_val, owner_or_loc, tooltip);
    }

    WorkerCache* wc = get_or_create_worker();
    if (!wc) {
        return g_orig_speed(formation, out_speed, base_speed_val, owner_or_loc, tooltip);
    }

    std::int64_t cached = 0;
    if (wc->speed.lookup(ep, formation, owner_or_loc, base_speed_val, cached)) {
        if (__builtin_expect(g_shadow, 0)) {
            std::int64_t* ret = g_orig_speed(formation, out_speed, base_speed_val, owner_or_loc, tooltip);
            if (*out_speed != cached) {
                latch_diff(g_tripped, kDiffSpeed);
                return ret;
            }
#ifdef V3_PROFILE
            g_sp_hits.fetch_add(1ULL, std::memory_order_relaxed);
#endif
            return ret;
        }
        *out_speed = cached;
#ifdef V3_PROFILE
        g_sp_hits.fetch_add(1ULL, std::memory_order_relaxed);
#endif
        return out_speed;
    }

#ifdef V3_PROFILE
    g_sp_misses.fetch_add(1ULL, std::memory_order_relaxed);
#endif
    std::int64_t* ret = g_orig_speed(formation, out_speed, base_speed_val, owner_or_loc, tooltip);
    if (v3::astar_fast::current_updateai_epoch() == ep) {
        wc->speed.store(ep, formation, owner_or_loc, base_speed_val, *out_speed);
    }
    return ret;
}

static_assert(std::is_same_v<decltype(&on_1533ae0), FormationSpeedFn>);

std::int64_t* WINAPI on_15422b0(const unsigned char* obj,
                                std::int64_t* out,
                                std::uint32_t flag) {
    const auto role = current_role();
    const bool dot_tripped = g_dot_tripped.load(std::memory_order_relaxed) != 0u;
    std::int32_t early_mode = 0;
    if (obj) std::memcpy(&early_mode, obj + kObjModeOff, sizeof(early_mode));
    // When mode != 1 and 0x158e1f0() is active (GUI tooltip breakdown collector),
    // skip UiDotCache / AiDotCache so 0x1541310 writes its TLS breakdown records.
    const bool allow_dot_caches =
        (early_mode == 1) ||
        (g_fn_tls_accum_active != nullptr && g_fn_tls_accum_active() == 0u);

    // UI read-only cache (access == 1, SP+MP safe; never touches simulation state).
    bool ui_ctx_ok = false;
    WorkerCache* ui_wc = nullptr;
    UiDotKey ui_key{};
    v3::UiLogic ui_owner{};
    std::uint64_t ui_sgen = 0ULL;
    std::int32_t ui_lver = 0;
    std::uint64_t ui_ce = 0ULL;
    std::uint64_t ui_se = 0ULL;
    std::uint64_t ui_gen_before = 0ULL;

    if (allow_dot_caches && g_ui_dot_cache_enabled && g_dot_enabled && !dot_tripped && obj && out &&
        role <= 2u && current_access() == 1) {
        ui_owner = v3::live_logic(g_image);
        ui_ce = v3::pace::command_epoch();
        if (ui_owner.logic != nullptr && !v3::pace::ActivityScope::busy(ui_ce) &&
            read_ui_dot_key(obj, flag, ui_key)) {
            ui_wc = get_or_create_worker();
            if (ui_wc) {
                ui_sgen = v3::session_reset::generation();
                ui_lver = read_logic_ver(ui_owner.logic);
                ui_se = v3::gui_cache::current_sel_epoch();
                ui_gen_before = ui_wc->ui_dot.sync_epoch(
                    ui_sgen, ui_owner.app, ui_owner.logic, ui_lver, ui_ce, ui_se);
                std::int64_t cached = 0;
                if (ui_wc->ui_dot.lookup(ui_key, cached)) {
                    if (__builtin_expect(g_dot_shadow, 0)) {
                        std::int64_t ref = 0;
                        std::int64_t* ret = g_orig_dot(obj, &ref, flag);
                        *out = ref;
                        if (cached != ref) {
                            latch_diff(g_dot_tripped, kDiffDot);
                        }
                        return ret ? out : nullptr;
                    }
#ifdef V3_PROFILE
                    g_ui_dot_hit.fetch_add(1ULL, std::memory_order_relaxed);
#endif
                    *out = cached;
                    return out;
                }
                ui_ctx_ok = true;
            }
        }
    }

    auto maybe_store_ui = [&](std::int64_t value) noexcept {
        if (!ui_ctx_ok || !ui_wc) return;
        if (g_dot_tripped.load(std::memory_order_relaxed) != 0u) return;
        if (v3::session_reset::generation() != ui_sgen) return;
        if (current_role() > 2u || current_access() != 1) return;
        const auto owner_now = v3::live_logic(g_image);
        if (!(owner_now == ui_owner)) return;
        if (read_logic_ver(owner_now.logic) != ui_lver) return;
        const std::uint64_t ce_now = v3::pace::command_epoch();
        if (ce_now != ui_ce || v3::pace::ActivityScope::busy(ce_now)) return;
        if (v3::gui_cache::current_sel_epoch() != ui_se) return;
        if (ui_wc->ui_dot.generation != ui_gen_before) return;
        UiDotKey key_after{};
        if (!read_ui_dot_key(obj, flag, key_after) || !(key_after == ui_key)) return;
        ui_wc->ui_dot.store(ui_key, value);
    };

    if (!gate_15422b0(g_dot_enabled, dot_tripped, role, obj, out)) {
        std::int64_t* ret = g_orig_dot(obj, out, flag);
        if (ret) maybe_store_ui(*out);
        return ret;
    }

    // UpdateAI epoch memoization (role <= 2u, ep != 0; per-thread FLS, separate from UiDotCache).
    const std::uint64_t ai_ep = allow_dot_caches ? v3::astar_fast::current_updateai_epoch() : 0ULL;
    WorkerCache* ai_wc = (ai_ep != 0ULL) ? get_or_create_worker() : nullptr;
    if (ai_wc && ai_ep != 0ULL) {
        std::int64_t ai_cached = 0;
        if (ai_wc->ai_dot.lookup(ai_ep, obj, flag, ai_cached)) {
            if (__builtin_expect(g_dot_shadow, 0)) {
                std::int64_t ref = 0;
                std::int64_t* ret = g_orig_dot(obj, &ref, flag);
                *out = ref;
                if (ai_cached != ref) {
                    latch_diff(g_dot_tripped, kDiffDot);
                } else if (ret) {
                    maybe_store_ui(ref);
                }
                return ret ? out : nullptr;
            }
#ifdef V3_PROFILE
            g_ai_dot_hit.fetch_add(1ULL, std::memory_order_relaxed);
#endif
            *out = ai_cached;
            maybe_store_ui(ai_cached);
            return out;
        }
    }

    auto maybe_store_ai = [&](std::int64_t value) noexcept {
        if (ai_wc && ai_ep != 0ULL &&
            g_dot_tripped.load(std::memory_order_relaxed) == 0u &&
            v3::astar_fast::current_updateai_epoch() == ai_ep) {
            ai_wc->ai_dot.store(ai_ep, obj, flag, value);
        }
    };

    std::int32_t mode = 0;
    std::memcpy(&mode, obj + kObjModeOff, sizeof(mode));
    const bool is_mode1 = (mode == 1);
#ifdef V3_PROFILE
    const long long t0 = (g_qpc_freq > 0) ? qpc_now() : 0;
#endif
    std::int64_t sum = 0;
    bool fast_ok = false;

    if (is_mode1) {
        std::int32_t count = 0;
        std::memcpy(&count, obj + kObjCountOff, sizeof(count));
        if (count == 0) {
            sum = 0;
            fast_ok = true;
#ifdef V3_PROFILE
            g_dot_zero.fetch_add(1ULL, std::memory_order_relaxed);
#endif
        } else {
            GoodsMap50 map{};
            map.vtbl = g_image + kRvaMapVtbl;
            g_fn_init_alloc(&map.values);
            g_fn_init_alloc(&map.bd);
            map.zero = 0u;
            g_fn_build_m1(obj, &map);
            GoodsMapGuard guard(map);
            if ((map.bitmap[0] | map.bitmap[1]) == 0ULL) {
                sum = 0;
                fast_ok = true;
#ifdef V3_PROFILE
                g_dot_zero.fetch_add(1ULL, std::memory_order_relaxed);
#endif
            } else {
                unsigned char** mgr_slot = g_fn_get_goods_mgr();
                const unsigned char* mgr = mgr_slot ? *mgr_slot : nullptr;
                fast_ok = compute_dot_product_fast(map, mgr, sum);
            }
        }
    } else {
        // Wave 2: zero-heap, zero-bd[] army evaluation before falling back to 0x1541030.
        std::int64_t stack_vals[kMaxFastGoods];
        std::uint64_t stack_bm[2]{};
        if (v3::mob_ai_fast::eval_army_goods_values_only(
                obj, obj + kObjOtherArgOff, flag, stack_vals, stack_bm)) {
            if ((stack_bm[0] | stack_bm[1]) == 0ULL) {
                sum = 0;
                fast_ok = true;
#ifdef V3_PROFILE
                g_dot_zero.fetch_add(1ULL, std::memory_order_relaxed);
#endif
            } else {
                unsigned char** mgr_slot = g_fn_get_goods_mgr();
                const unsigned char* mgr = mgr_slot ? *mgr_slot : nullptr;
                fast_ok = compute_dot_product_stack(stack_vals, stack_bm, mgr, sum);
            }
        }
        if (!fast_ok) {
            GoodsMap50 map{};
            g_fn_build_other(obj, &map, obj + kObjOtherArgOff, flag);
            GoodsMapGuard guard(map);
            if ((map.bitmap[0] | map.bitmap[1]) == 0ULL) {
                sum = 0;
                fast_ok = true;
#ifdef V3_PROFILE
                g_dot_zero.fetch_add(1ULL, std::memory_order_relaxed);
#endif
            } else {
                unsigned char** mgr_slot = g_fn_get_goods_mgr();
                const unsigned char* mgr = mgr_slot ? *mgr_slot : nullptr;
                fast_ok = compute_dot_product_fast(map, mgr, sum);
            }
        }
    }

#ifdef V3_PROFILE
    if (g_qpc_freq > 0) {
        const long long dt = qpc_now() - t0;
        if (is_mode1) {
            g_dot_b1_calls.fetch_add(1ULL, std::memory_order_relaxed);
            if (dt > 0) g_dot_b1_qpc.fetch_add(static_cast<unsigned long long>(dt), std::memory_order_relaxed);
        } else {
            g_dot_b2_calls.fetch_add(1ULL, std::memory_order_relaxed);
            if (dt > 0) g_dot_b2_qpc.fetch_add(static_cast<unsigned long long>(dt), std::memory_order_relaxed);
        }
    }
#endif

    if (!fast_ok) {
#ifdef V3_PROFILE
        g_dot_fb.fetch_add(1ULL, std::memory_order_relaxed);
#endif
        std::int64_t* ret = g_orig_dot(obj, out, flag);
        if (ret) {
            maybe_store_ai(*out);
            maybe_store_ui(*out);
        }
        return ret;
    }

    if (__builtin_expect(g_dot_shadow, 0)) {
        std::int64_t ref = 0;
        std::int64_t* ret = g_orig_dot(obj, &ref, flag);
        *out = ref;
        if (sum != ref) {
            latch_diff(g_dot_tripped, kDiffDot);
        } else if (ret) {
            maybe_store_ai(ref);
            maybe_store_ui(ref);
        }
        return ret ? out : nullptr;
    }

    *out = sum;
    maybe_store_ai(sum);
    maybe_store_ui(sum);
    return out;
}

bool ensure_fls() noexcept {
    DWORD slot = g_fls_slot.load(std::memory_order_acquire);
    if (slot != FLS_OUT_OF_INDEXES) return true;
    slot = FlsAlloc(worker_dtor);
    if (slot == FLS_OUT_OF_INDEXES) return false;
    g_fls_slot.store(slot, std::memory_order_release);
    return true;
}

void prepare_epoch_caches(unsigned char* base, bool allow_1535440_hook) noexcept {
    char env[16]{};
    if (read_env("V3PERF_AI_A39_FAST", env, sizeof(env)) && !parse_enabled_env(env)) {
        return;
    }
    if (read_env("V3PERF_AI_A39_SHADOW", env, sizeof(env))) {
        g_shadow = parse_shadow_env(env);
    }
    if (!ensure_fls()) return;

    const bool speed_ok =
        matches(base, kRvaFormationSpeed, kSigFormationSpeed32) &&
        matches(base, kRvaFormationSpeedBody, kSigFormationSpeedBody24) &&
        rip_target_matches(base, kRvaSpeedAppRef, 7u, kRvaAppPtr);
    if (speed_ok) {
        void* orig = nullptr;
        if (MH_CreateHook(base + kRvaFormationSpeed, reinterpret_cast<void*>(&on_1533ae0), &orig) == MH_OK) {
            g_orig_speed = reinterpret_cast<FormationSpeedFn>(orig);
            g_speed_hooked = true;
        }
    }

    if (allow_1535440_hook) {
        const bool travel_ok =
            matches(base, kRvaTravelTime, kSigTravelTime32) &&
            matches(base, kRvaTravelTimeBody, kSigTravelTimeBody24) &&
            matches(base, kSiteTravelCallSpeed, kCallTravelSpeed);
        if (travel_ok) {
            void* orig = nullptr;
            if (MH_CreateHook(base + kRvaTravelTime, reinterpret_cast<void*>(&on_1535440), &orig) == MH_OK) {
                g_orig_travel = reinterpret_cast<TravelTimeFn>(orig);
                g_travel_hooked = true;
            }
        }
    }
    g_cache_enabled = g_speed_hooked || g_travel_hooked;
}

void prepare_dot_fast(unsigned char* base, bool allow_15422b0_hook) noexcept {
    if (!allow_15422b0_hook) return;
    char env[16]{};
    if (read_env("V3PERF_AI_A39_DOT_FAST", env, sizeof(env)) && !parse_enabled_env(env)) {
        return;
    }
    if (read_env("V3PERF_AI_A39_DOT_SHADOW", env, sizeof(env))) {
        g_dot_shadow = parse_shadow_env(env);
    }
    if (!matches(base, kRvaDotEval, kSigDotEval32) ||
        !matches(base, kRvaDotLoop, kSigDotLoop24) ||
        !matches(base, kRvaExpandMap, kSigExpandMap24) ||
        !matches(base, kSiteDotCallWrap, kCallDotWrap) ||
        !matches(base, kSiteDotCallOther, kCallDotOther) ||
        !matches(base, kSiteDotCallExpand, kCallDotExpand) ||
        !matches(base, kSiteOtherCallMode1, kCallOtherMode1) ||
        !matches(base, kSiteWrapCallMode1, kCallWrapMode1) ||
        !matches(base, kSiteOtherCallSub1, kCallOtherSub1) ||
        !matches(base, kSiteOtherCallSub2, kCallOtherSub2) ||
        !matches(base, kSiteWrapCallInit, kCallWrapInit) ||
        !rip_target_matches(base, kSiteWrapVtblRef, 7u, kRvaMapVtbl)) {
        return;
    }

    g_fn_init_alloc = reinterpret_cast<InitAllocFn>(base + kRvaInitAlloc);
    g_fn_build_m1 = reinterpret_cast<BuildMode1Fn>(base + kRvaBuildMode1);
    g_fn_build_other = reinterpret_cast<BuildModeOtherFn>(base + kRvaBuildModeOther);
    g_fn_get_goods_mgr = reinterpret_cast<GetGoodsMgrSlotFn>(base + kRvaGetGoodsMgr);
    g_fn_tls_accum_active =
        (base[0x154217du] == 0xe8u && rip_target_matches(base, 0x154217du, 5u, 0x158e1f0u))
            ? reinterpret_cast<TlsAccumActiveFn>(base + 0x158e1f0u)
            : nullptr;

    void* orig = nullptr;
    if (MH_CreateHook(base + kRvaDotEval, reinterpret_cast<void*>(&on_15422b0), &orig) != MH_OK) {
        return;
    }
    g_orig_dot = reinterpret_cast<DotEvalFn>(orig);
    g_dot_hooked = true;
    g_dot_enabled = true;
    g_ui_dot_cache_enabled =
        ensure_fls() &&
        matches(base, kSiteAccessRef, kSigAccessRef7) &&
        matches(base, kSiteAppRef, kSigAppRef7);
}

} // namespace

bool prepare(unsigned char* base, bool enable,
             bool allow_1535440_hook, bool allow_15422b0_hook) noexcept {
    g_image = base;
    g_fn_tls_accum_active = nullptr;
    g_travel_hooked = false;
    g_speed_hooked = false;
    g_dot_hooked = false;
    g_cache_enabled = false;
    g_dot_enabled = false;
    g_ui_dot_cache_enabled = false;
    g_shadow = false;
    g_dot_shadow = false;
    g_tripped.store(0u, std::memory_order_relaxed);
    g_dot_tripped.store(0u, std::memory_order_relaxed);
    g_first_diff_mask.store(0u, std::memory_order_relaxed);
    if (!enable || !base) return true;

#ifdef V3_PROFILE
    g_ui_dot_hit.store(0ULL, std::memory_order_relaxed);
    g_ai_dot_hit.store(0ULL, std::memory_order_relaxed);
    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) g_qpc_freq = freq.QuadPart;
#endif
    prepare_epoch_caches(base, allow_1535440_hook);
    prepare_dot_fast(base, allow_15422b0_hook);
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
    return format_summary(
        buf, cap,
        g_travel_hooked ? 1u : 0u,
        g_speed_hooked ? 1u : 0u,
        g_dot_hooked ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_dot_shadow ? 1u : 0u,
        g_tripped.load(std::memory_order_relaxed),
        g_dot_tripped.load(std::memory_order_relaxed),
        g_first_diff_mask.load(std::memory_order_relaxed),
        g_tr_in_ep.load(std::memory_order_relaxed),
        g_tr_out_ep.load(std::memory_order_relaxed),
        g_tr_hits.load(std::memory_order_relaxed),
        g_tr_misses.load(std::memory_order_relaxed),
        g_tr_r9.load(std::memory_order_relaxed),
        g_tr_extra.load(std::memory_order_relaxed),
        g_sp_in_ep.load(std::memory_order_relaxed),
        g_sp_out_ep.load(std::memory_order_relaxed),
        g_sp_hits.load(std::memory_order_relaxed),
        g_sp_misses.load(std::memory_order_relaxed),
        g_sp_tip.load(std::memory_order_relaxed),
        g_sp_bt.load(std::memory_order_relaxed),
        g_dot_b1_calls.load(std::memory_order_relaxed),
        to_ms(g_dot_b1_qpc),
        g_dot_b2_calls.load(std::memory_order_relaxed),
        to_ms(g_dot_b2_qpc),
        g_dot_zero.load(std::memory_order_relaxed),
        g_dot_fb.load(std::memory_order_relaxed),
        g_ui_dot_hit.load(std::memory_order_relaxed),
        g_ai_dot_hit.load(std::memory_order_relaxed));
#else
    return format_summary(
        buf, cap,
        g_travel_hooked ? 1u : 0u,
        g_speed_hooked ? 1u : 0u,
        g_dot_hooked ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_dot_shadow ? 1u : 0u,
        g_tripped.load(std::memory_order_relaxed),
        g_dot_tripped.load(std::memory_order_relaxed),
        g_first_diff_mask.load(std::memory_order_relaxed));
#endif
}

} // namespace v3::ai_a39_fast
