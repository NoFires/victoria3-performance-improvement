#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include "post_cmd_refresh_fast.hpp"
#ifdef V3_PROFILE
#include "../scheduling/pace.hpp"
#endif

namespace v3::post_cmd_refresh_fast {
namespace {

using PostCmdFn = void (WINAPI*)(void*);
using GdpWrapperFn = void (WINAPI*)(const unsigned char*, unsigned char);
using GdpItemFn = void (WINAPI*)(unsigned char*, unsigned char);
using GovItemFn = void (WINAPI*)(unsigned char*, unsigned char);
using ResolveCountryFn = unsigned char* (WINAPI*)(const std::uint32_t*);
using DispatchFn = void (WINAPI*)(const ParallelParams*, void*, void*, void*, void*);

#ifdef V3_PROFILE
PostCmdFn orig_1464db0 = nullptr;
#endif
GdpWrapperFn orig_de04c0 = nullptr;
DispatchFn orig_e11860 = nullptr;
DispatchFn orig_99cfc0 = nullptr;
DispatchFn orig_b1a5f0 = nullptr;
DispatchFn orig_9a5150 = nullptr;
GdpItemFn fn_dd8c50 = nullptr;
GovItemFn fn_933780 = nullptr;
ResolveCountryFn fn_735ba0 = nullptr;

unsigned char* g_image = nullptr;
std::uintptr_t g_image_base = 0;
bool g_enabled = false;
bool g_shadow = false;
std::atomic<std::uint8_t> g_tripped{0};

std::atomic<unsigned long long> g_gdp_skip{0};
std::atomic<unsigned long long> g_gdp_inline{0};
std::atomic<unsigned long long> g_gov_skip{0};
std::atomic<unsigned long long> g_gov_inline{0};
std::atomic<unsigned long long> g_budget_coarse{0};
std::atomic<unsigned long long> g_sub_inline{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};

#ifdef V3_PROFILE
struct ProbeFls {
    std::uint32_t depth = 0u;
    long long last_qpc = 0;
};

struct SegStats {
    std::atomic<unsigned long long> hits{0};
    std::atomic<unsigned long long> total_qpc{0};
    std::atomic<unsigned long long> max_qpc{0};
};

DWORD g_probe_fls = FLS_OUT_OF_INDEXES;
SegStats g_segs[kNumSegs]{};
std::atomic<unsigned long long> g_probe_calls{0};
std::atomic<unsigned long long> g_probe_total_qpc{0};
long long g_qpc_hz = 0;

VOID WINAPI probe_fls_dtor(PVOID p) noexcept {
    delete static_cast<ProbeFls*>(p);
}

ProbeFls* get_probe_fls() noexcept {
    if (g_probe_fls == FLS_OUT_OF_INDEXES) return nullptr;
    auto* st = static_cast<ProbeFls*>(FlsGetValue(g_probe_fls));
    if (!st) {
        st = new (std::nothrow) ProbeFls();
        if (!st) return nullptr;
        if (!FlsSetValue(g_probe_fls, st)) {
            delete st;
            return nullptr;
        }
    }
    return st;
}

long long qpc_now() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

void update_max(std::atomic<unsigned long long>& dst, unsigned long long val) noexcept {
    auto cur = dst.load(std::memory_order_relaxed);
    while (val > cur && !dst.compare_exchange_weak(cur, val, std::memory_order_relaxed)) {}
}

void on_render_if_needed_ret(std::uintptr_t ret_rva) noexcept {
    if (g_probe_fls == FLS_OUT_OF_INDEXES) return;
    auto* const st = static_cast<ProbeFls*>(FlsGetValue(g_probe_fls));
    if (!st || st->depth == 0u) return;
    const int idx = find_seg_index(ret_rva);
    if (idx < 0) return;
    const long long now = qpc_now();
    const unsigned long long dt = (now > st->last_qpc) ? static_cast<unsigned long long>(now - st->last_qpc) : 0ULL;
    g_segs[idx].hits.fetch_add(1u, std::memory_order_relaxed);
    g_segs[idx].total_qpc.fetch_add(dt, std::memory_order_relaxed);
    update_max(g_segs[idx].max_qpc, dt);
    st->last_qpc = now;
}

void WINAPI on_1464db0(void* ctx) {
    struct DepthGuard {
        ProbeFls* st;
        long long t0;
        ~DepthGuard() noexcept {
            if (st && st->depth > 0u) {
                --st->depth;
                if (st->depth == 0u) {
                    const long long t1 = qpc_now();
                    g_probe_calls.fetch_add(1u, std::memory_order_relaxed);
                    if (t1 > t0) {
                        g_probe_total_qpc.fetch_add(static_cast<unsigned long long>(t1 - t0),
                                                    std::memory_order_relaxed);
                    }
                }
            }
        }
    };
    ProbeFls* const st = get_probe_fls();
    const long long t0 = st ? qpc_now() : 0;
    if (st) {
        if (st->depth == 0u) st->last_qpc = t0;
        ++st->depth;
    }
    DepthGuard guard{st, t0};
    orig_1464db0(ctx);
}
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

inline bool can_refresh() noexcept {
    return g_enabled && g_image &&
           refresh_allowed(g_image + kRvaMpFlag, g_tripped.load(std::memory_order_relaxed) != 0u);
}

inline bool call_rel32_matches(const unsigned char* base, std::uintptr_t site,
                               std::uintptr_t expected_target) noexcept {
    if (base[site] != 0xe8u) return false;
    std::int32_t disp = 0;
    std::memcpy(&disp, base + site + 1u, sizeof(disp));
    const std::uintptr_t target = site + 5u + static_cast<std::intptr_t>(disp);
    return target == expected_target;
}

// Engine detours and helpers calling engine functions are deliberately NOT noexcept.
struct ShadowFreeGuard {
    void* ptr;
    explicit ShadowFreeGuard(void* p) noexcept : ptr(p) {}
    ~ShadowFreeGuard() noexcept { std::free(ptr); }
    ShadowFreeGuard(const ShadowFreeGuard&) = delete;
    ShadowFreeGuard& operator=(const ShadowFreeGuard&) = delete;
};

void WINAPI on_de04c0(const unsigned char* ctx, unsigned char force_recalc) {
    if (!ctx || force_recalc != 0u || !can_refresh()) {
        return orig_de04c0(ctx, force_recalc);
    }

    ArrayView<unsigned char> states{};
    std::memcpy(&states, ctx + kCtxStatesOff, sizeof(states));
    DirtyList dirty{};
    const PrescanPlan plan = prescan_gdp_states(states, kDefaultInlineMax, dirty);
    if (plan == PrescanPlan::fallback || !can_refresh()) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_de04c0(ctx, force_recalc);
    }

    if (g_shadow) {
        const int n = states.count;
        struct Snap { std::uint32_t p0, p1, p2; };
        Snap* snaps = (n > 0 && n <= (1 << 20))
            ? static_cast<Snap*>(std::malloc(static_cast<std::size_t>(n) * sizeof(Snap)))
            : nullptr;
        ShadowFreeGuard snaps_guard{snaps};
        if (snaps) {
            for (int i = 0; i < n; ++i) {
                const unsigned char* s = states.data[i];
                snaps[i] = {
                    load_u<std::uint32_t>(s + kStateGdpPrev0Off),
                    load_u<std::uint32_t>(s + kStateGdpPrev1Off),
                    load_u<std::uint32_t>(s + kStateGdpPrev2Off),
                };
            }
        }
        orig_de04c0(ctx, force_recalc);
        if (!can_refresh()) return;
        if (snaps) {
            bool ok = true;
            for (int i = 0; i < n; ++i) {
                bool was_dirty = false;
                for (int k = 0; k < dirty.count; ++k) {
                    if (dirty.indices[k] == i) {
                        was_dirty = true;
                        break;
                    }
                }
                const unsigned char* s = states.data[i];
                const bool changed =
                    load_u<std::uint32_t>(s + kStateGdpPrev0Off) != snaps[i].p0 ||
                    load_u<std::uint32_t>(s + kStateGdpPrev1Off) != snaps[i].p1 ||
                    load_u<std::uint32_t>(s + kStateGdpPrev2Off) != snaps[i].p2;
                if (!was_dirty && changed) ok = false;
            }
            g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
            if (!ok) {
                g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
                g_tripped.store(1u, std::memory_order_release);
                return;
            }
        }
        if (plan == PrescanPlan::skip) g_gdp_skip.fetch_add(1u, std::memory_order_relaxed);
        else g_gdp_inline.fetch_add(1u, std::memory_order_relaxed);
        return;
    }

    if (plan == PrescanPlan::skip) {
        g_gdp_skip.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    for (int k = 0; k < dirty.count; ++k) {
        fn_dd8c50(states.data[dirty.indices[k]], 0u);
    }
    g_gdp_inline.fetch_add(1u, std::memory_order_relaxed);
}

void WINAPI on_99cfc0(const ParallelParams* params, void* payload,
                      void* r8, void* r9, void* arg5) {
    const std::uintptr_t ret_rva =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - g_image_base;
    if (!params || !payload || ret_rva != kRvaGovStanceRet || !can_refresh()) {
        return orig_99cfc0(params, payload, r8, r9, arg5);
    }

    const auto* const arr_ptr = load_u<const unsigned char*>(
        static_cast<const unsigned char*>(payload) + kGovPayloadArrayOff);
    if (!arr_ptr) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_99cfc0(params, payload, r8, r9, arg5);
    }
    ArrayView<unsigned char> objs{};
    std::memcpy(&objs, arr_ptr, sizeof(objs));
    if (params->begin != 0 || params->end != objs.count) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_99cfc0(params, payload, r8, r9, arg5);
    }

    DirtyList dirty{};
    const PrescanPlan plan = prescan_gov_objs(
        objs, kDefaultInlineMax, dirty,
        [](const std::uint32_t* cid) { return fn_735ba0(cid); });
    if (plan == PrescanPlan::fallback || !can_refresh()) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_99cfc0(params, payload, r8, r9, arg5);
    }

    if (g_shadow) {
        const int n = objs.count;
        std::uint32_t* snaps = (n > 0 && n <= (1 << 20))
            ? static_cast<std::uint32_t*>(std::malloc(static_cast<std::size_t>(n) * sizeof(std::uint32_t)))
            : nullptr;
        ShadowFreeGuard snaps_guard{snaps};
        if (snaps) {
            for (int i = 0; i < n; ++i) {
                snaps[i] = load_u<std::uint32_t>(objs.data[i] + kGovObjPrevOff);
            }
        }
        orig_99cfc0(params, payload, r8, r9, arg5);
        if (!can_refresh()) return;
        if (snaps) {
            bool ok = true;
            for (int i = 0; i < n; ++i) {
                bool was_dirty = false;
                for (int k = 0; k < dirty.count; ++k) {
                    if (dirty.indices[k] == i) {
                        was_dirty = true;
                        break;
                    }
                }
                const bool changed = load_u<std::uint32_t>(objs.data[i] + kGovObjPrevOff) != snaps[i];
                if (!was_dirty && changed) ok = false;
            }
            g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
            if (!ok) {
                g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
                g_tripped.store(1u, std::memory_order_release);
                return;
            }
        }
        if (plan == PrescanPlan::skip) g_gov_skip.fetch_add(1u, std::memory_order_relaxed);
        else g_gov_inline.fetch_add(1u, std::memory_order_relaxed);
        return;
    }

    if (plan == PrescanPlan::skip) {
        g_gov_skip.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    for (int k = 0; k < dirty.count; ++k) {
        fn_933780(objs.data[dirty.indices[k]], 0u);
    }
    g_gov_inline.fetch_add(1u, std::memory_order_relaxed);
}

void WINAPI on_e11860(const ParallelParams* params, void* payload,
                      void* r8, void* r9, void* arg5) {
    const std::uintptr_t ret_rva =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - g_image_base;
    if (!params || ret_rva != kRvaBudgetRet || !can_refresh()) {
        return orig_e11860(params, payload, r8, r9, arg5);
    }
    ParallelParams copy = *params;
    if (plan_budget_params(copy)) {
        g_budget_coarse.fetch_add(1u, std::memory_order_relaxed);
        return orig_e11860(&copy, payload, r8, r9, arg5);
    }
    return orig_e11860(params, payload, r8, r9, arg5);
}

void WINAPI on_b1a5f0(const ParallelParams* params, void* payload,
                      void* r8, void* r9, void* arg5) {
    const std::uintptr_t ret_rva =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - g_image_base;
    if (!params || ret_rva != kRvaSub94dc80ARet || !can_refresh()) {
        return orig_b1a5f0(params, payload, r8, r9, arg5);
    }
    ParallelParams copy = *params;
    if (plan_sub_parallel_params(copy)) {
        g_sub_inline.fetch_add(1u, std::memory_order_relaxed);
        return orig_b1a5f0(&copy, payload, r8, r9, arg5);
    }
    return orig_b1a5f0(params, payload, r8, r9, arg5);
}

void WINAPI on_9a5150(const ParallelParams* params, void* payload,
                      void* r8, void* r9, void* arg5) {
    const std::uintptr_t ret_rva =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - g_image_base;
    if (!params || ret_rva != kRvaSub94dc80BRet || !can_refresh()) {
        return orig_9a5150(params, payload, r8, r9, arg5);
    }
    ParallelParams copy = *params;
    if (plan_sub_parallel_params(copy)) {
        g_sub_inline.fetch_add(1u, std::memory_order_relaxed);
        return orig_9a5150(&copy, payload, r8, r9, arg5);
    }
    return orig_9a5150(params, payload, r8, r9, arg5);
}

bool verify_signatures(const unsigned char* base) noexcept {
    constexpr unsigned char kSigPostCmd[] = {
        0x48,0x8b,0xc4,0x48,0x89,0x58,0x18,0x48,0x89,0x48,0x08,0x55,0x56,0x57,0x41,0x54,
        0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0x68,0xa1,0x48,0x81,0xec,0x00,0x01,0x00,
        0x00,0xc5,0xf8,0x29,0x70,0xb8,0x45,0x33
    };
    constexpr unsigned char kSigGdpWrap[] = {
        0x48,0x81,0xec,0x88,0x00,0x00,0x00,0x48,0x8d,0x05,0x62,0x89,0x92,0x03,0xc7,0x44,
        0x24,0x40,0xa2,0x03,0x00,0x00,0x48,0x89
    };
    constexpr unsigned char kSigGdpItem[] = {
        0x40,0x56,0x48,0x83,0xec,0x50,0x8b,0x81,0xa8,0x0c,0x00,0x00,0x44,0x0f,0xb6,0xca,
        0x48,0x8b,0xf1,0x41,0xba,0x01,0x00,0x00
    };
    constexpr unsigned char kSigGovItemBody[] = {
        0x8b,0xf9,0x33,0xf6,0x8b,0x41,0x18,0x89,0x45,0x67,0x48,0x8d,0x4d,0x67,0xe8,0xed,
        0x23,0xe0,0xff,0x41,0x8b,0x8f,0xd0,0x04
    };
    constexpr unsigned char kSigResolveCountry[] = {
        0x48,0x83,0xec,0x58,0x48,0x8b,0x05,0x75,0x86,0x50,0x05,0x8b,0x11,0x48,0x85,0xc0,
        0x75,0x67,0x83,0xfa,0xff,0x0f,0x84,0x8b
    };
    constexpr unsigned char kSigCallBudget[] = {
        0x48,0x8d,0x55,0xff,0x48,0x8d,0x4d,0xc7,0xe8,0x4a,0x12,0x03,0x00,0x90,0x80,0x7d
    };
    constexpr unsigned char kSigCallGov[] = {
        0x48,0x8d,0x54,0x24,0x50,0x48,0x8d,0x4d,0xf7,0xe8,0x53,0x7b,0x53,0xff,0x90,0x80
    };
    constexpr unsigned char kSigCallSubA[] = {
        0x48,0x8d,0x55,0xcf,0x48,0x8d,0x4d,0x8f,0xe8,0x77,0xc7,0x1c,0x00,0x90,0x80,0x7d
    };
    constexpr unsigned char kSigCallSubB[] = {
        0x48,0x8d,0x55,0xcf,0x48,0x8d,0x4d,0x8f,0xe8,0xb2,0x70,0x05,0x00,0x90,0x80,0x7d
    };

    return std::memcmp(base + kRvaPostCmdRefresh, kSigPostCmd, sizeof(kSigPostCmd)) == 0 &&
           std::memcmp(base + kRvaGdpWrapper, kSigGdpWrap, sizeof(kSigGdpWrap)) == 0 &&
           std::memcmp(base + kRvaGdpItem, kSigGdpItem, sizeof(kSigGdpItem)) == 0 &&
           std::memcmp(base + kRvaGovStanceItem + 0x20u, kSigGovItemBody, sizeof(kSigGovItemBody)) == 0 &&
           std::memcmp(base + kRvaResolveCountry, kSigResolveCountry, sizeof(kSigResolveCountry)) == 0 &&
           std::memcmp(base + kRvaBudgetCallSite, kSigCallBudget, sizeof(kSigCallBudget)) == 0 &&
           std::memcmp(base + kRvaGovStanceCallSite, kSigCallGov, sizeof(kSigCallGov)) == 0 &&
           std::memcmp(base + kRvaSub94dc80ACall, kSigCallSubA, sizeof(kSigCallSubA)) == 0 &&
           std::memcmp(base + kRvaSub94dc80BCall, kSigCallSubB, sizeof(kSigCallSubB)) == 0 &&
           call_rel32_matches(base, 0xde0611u, kRvaBudgetDispatch) &&
           call_rel32_matches(base, 0x1465468u, kRvaGovStanceDispatch) &&
           call_rel32_matches(base, 0x94de74u, kRvaSub94dc80A) &&
           call_rel32_matches(base, 0x94e099u, kRvaSub94dc80B);
}

} // namespace

bool prepare(unsigned char* base, bool enable,
             bool allow_1464db0_hook,
             bool allow_94dc80_hook) noexcept {
    g_image = base;
    g_image_base = reinterpret_cast<std::uintptr_t>(base);
    g_enabled = false;
    g_shadow = false;
    g_tripped.store(0u, std::memory_order_relaxed);
    g_gdp_skip.store(0u, std::memory_order_relaxed);
    g_gdp_inline.store(0u, std::memory_order_relaxed);
    g_gov_skip.store(0u, std::memory_order_relaxed);
    g_gov_inline.store(0u, std::memory_order_relaxed);
    g_budget_coarse.store(0u, std::memory_order_relaxed);
    g_sub_inline.store(0u, std::memory_order_relaxed);
    g_fallbacks.store(0u, std::memory_order_relaxed);
    g_shadow_checked.store(0u, std::memory_order_relaxed);
    g_shadow_mismatches.store(0u, std::memory_order_relaxed);

    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_POST_CMD_REFRESH_FAST", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    if (read_env("V3PERF_POST_CMD_REFRESH_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }

    if (!verify_signatures(base)) return true;

    fn_dd8c50 = reinterpret_cast<GdpItemFn>(base + kRvaGdpItem);
    fn_933780 = reinterpret_cast<GovItemFn>(base + kRvaGovStanceItem);
    fn_735ba0 = reinterpret_cast<ResolveCountryFn>(base + kRvaResolveCountry);

    bool any_hook = false;
    if (MH_CreateHook(base + kRvaGdpWrapper,
                      reinterpret_cast<void*>(&on_de04c0),
                      reinterpret_cast<void**>(&orig_de04c0)) == MH_OK) {
        any_hook = true;
    }
    if (MH_CreateHook(base + kRvaGovStanceDispatch,
                      reinterpret_cast<void*>(&on_99cfc0),
                      reinterpret_cast<void**>(&orig_99cfc0)) == MH_OK) {
        any_hook = true;
    }
    if (MH_CreateHook(base + kRvaBudgetDispatch,
                      reinterpret_cast<void*>(&on_e11860),
                      reinterpret_cast<void**>(&orig_e11860)) == MH_OK) {
        any_hook = true;
    }
    if (allow_94dc80_hook) {
        if (MH_CreateHook(base + kRvaSub94dc80A,
                          reinterpret_cast<void*>(&on_b1a5f0),
                          reinterpret_cast<void**>(&orig_b1a5f0)) == MH_OK) {
            any_hook = true;
        }
        if (MH_CreateHook(base + kRvaSub94dc80B,
                          reinterpret_cast<void*>(&on_9a5150),
                          reinterpret_cast<void**>(&orig_9a5150)) == MH_OK) {
            any_hook = true;
        }
    }

#ifdef V3_PROFILE
    if (allow_1464db0_hook) {
        LARGE_INTEGER freq{};
        if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
            g_qpc_hz = freq.QuadPart;
            const bool allocate_fls = g_probe_fls == FLS_OUT_OF_INDEXES;
            if (allocate_fls) {
                g_probe_fls = FlsAlloc(probe_fls_dtor);
            }
            if (g_probe_fls != FLS_OUT_OF_INDEXES &&
                MH_CreateHook(base + kRvaPostCmdRefresh,
                              reinterpret_cast<void*>(&on_1464db0),
                              reinterpret_cast<void**>(&orig_1464db0)) == MH_OK) {
                v3::pace::set_render_if_needed_observer(&on_render_if_needed_ret);
                any_hook = true;
            } else if (allocate_fls && g_probe_fls != FLS_OUT_OF_INDEXES) {
                FlsFree(g_probe_fls);
                g_probe_fls = FLS_OUT_OF_INDEXES;
            }
        }
    }
#else
    (void)allow_1464db0_hook;
#endif

    g_enabled = any_hook;
    return true;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!g_image) return 0;
    std::size_t n = format_summary(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_tripped.load(std::memory_order_relaxed),
        g_gdp_skip.load(std::memory_order_relaxed),
        g_gdp_inline.load(std::memory_order_relaxed),
        g_gov_skip.load(std::memory_order_relaxed),
        g_gov_inline.load(std::memory_order_relaxed),
        g_budget_coarse.load(std::memory_order_relaxed),
        g_sub_inline.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed));
    if (n == 0u) return 0u;
#ifdef V3_PROFILE
    const unsigned long long calls = g_probe_calls.load(std::memory_order_relaxed);
    if (calls > 0u && g_qpc_hz > 0 && n < cap) {
        const std::size_t prev = n;
        const double ms_scale = 1000.0 / static_cast<double>(g_qpc_hz);
        const int h = std::snprintf(
            buf + n, cap - n,
            "[post_cmd_segs] calls=%llu total_ms=%.2f\n",
            calls, static_cast<double>(g_probe_total_qpc.load(std::memory_order_relaxed)) * ms_scale);
        if (h <= 0 || static_cast<std::size_t>(h) >= cap - n) {
            buf[prev] = '\0';
            return prev;
        }
        n += static_cast<std::size_t>(h);
        for (std::size_t i = 0; i < kNumSegs && n < cap; ++i) {
            const unsigned long long hits = g_segs[i].hits.load(std::memory_order_relaxed);
            if (hits == 0u) continue;
            const std::size_t s_prev = n;
            const int w = std::snprintf(
                buf + n, cap - n,
                "  seg[%02zu] ret=0x%zx hits=%llu ms=%.2f max_ms=%.2f\n",
                i, static_cast<std::size_t>(kSegRetRvas[i]), hits,
                static_cast<double>(g_segs[i].total_qpc.load(std::memory_order_relaxed)) * ms_scale,
                static_cast<double>(g_segs[i].max_qpc.load(std::memory_order_relaxed)) * ms_scale);
            if (w <= 0 || static_cast<std::size_t>(w) >= cap - n) {
                buf[s_prev] = '\0';
                return s_prev;
            }
            n += static_cast<std::size_t>(w);
        }
    }
#endif
    return n;
}

} // namespace v3::post_cmd_refresh_fast
