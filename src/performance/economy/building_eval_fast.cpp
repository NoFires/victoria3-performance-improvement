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
#include "building_eval_fast.hpp"

namespace v3::building_eval_fast {
namespace {

using market_delta_fast::load_pod;

using BuildingEvalFn = std::int64_t* (WINAPI*)(unsigned char*, std::int64_t*, unsigned char*);
using GetBuildingFn = unsigned char* (WINAPI*)(unsigned char*, unsigned char*);
using MapLookupFn = std::int64_t* (WINAPI*)(unsigned char*, std::int64_t*, std::uint16_t);
using AccumTreeFn = std::int64_t* (WINAPI*)(unsigned char*, std::int64_t*, unsigned char**);
using GetKeyBFn = std::uint16_t (WINAPI*)(unsigned char*);
using DestroyModifierFn = void (WINAPI*)(unsigned char*, std::uint8_t);
using AdjustObjectPtrFn = void* (WINAPI*)(unsigned char*);
using BoolVfn = std::uint8_t (WINAPI*)(unsigned char*);
using FreeFn = void (WINAPI*)(void*, void*);

BuildingEvalFn orig_1868f70 = nullptr;
GetBuildingFn fn_get_building = nullptr;
MapLookupFn fn_map_lookup = nullptr;
AccumTreeFn fn_accum_tree = nullptr;
GetKeyBFn fn_get_key_b = nullptr;
DestroyModifierFn fn_destroy_modifier = nullptr;
AdjustObjectPtrFn fn_adjust_object_ptr = nullptr;

unsigned char* g_image = nullptr;
bool g_enabled = false;
bool g_shadow = false;
std::atomic<std::uint8_t> g_shadow_tripped{0};

#ifdef V3_PROFILE
std::atomic<unsigned long long> g_calls{0};
std::atomic<unsigned long long> g_clamped{0};
std::atomic<unsigned long long> g_releases{0};
std::atomic<unsigned long long> g_null_refs{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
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

unsigned char* cb_get_building(unsigned char* state, unsigned char* bt) noexcept {
    return fn_get_building(state, bt);
}

bool cb_is_building_valid(unsigned char* building_plus_8) noexcept {
    auto* const vtbl = load_pod<void* const*>(building_plus_8);
    return reinterpret_cast<BoolVfn>(vtbl[1])(building_plus_8) != 0u;
}

void cb_lookup_map(unsigned char* map_obj, std::int64_t* out, std::uint16_t key) noexcept {
    fn_map_lookup(map_obj, out, key);
}

bool cb_node_has_parent(unsigned char* node_218) noexcept {
    auto* const vtbl = load_pod<void* const*>(node_218);
    return reinterpret_cast<BoolVfn>(vtbl[0])(node_218) != 0u;
}

std::int64_t cb_accum_tree(unsigned char* node_218, std::int64_t* out,
                           unsigned char** ref_slot) noexcept {
    std::int64_t* const p = fn_accum_tree(node_218, out, ref_slot);
    return p ? *p : *out;
}

std::uint16_t cb_get_key_b(unsigned char* node) noexcept {
    return fn_get_key_b(node);
}

__attribute__((noinline)) void cb_destroy_ref(unsigned char* ref) noexcept {
    fn_destroy_modifier(ref, 0u);
    void* const alloc = g_image + kRvaModifierAlloc;
    auto* const vtbl = load_pod<void* const*>(alloc);
    void* const complete_ptr = fn_adjust_object_ptr(ref);
    reinterpret_cast<FreeFn>(vtbl[2])(alloc, complete_ptr);
}

EvalCallbacks make_callbacks() noexcept {
    EvalCallbacks cb{};
    cb.global_key16 = load_pod<std::uint16_t>(g_image + kRvaGlobalKey16);
    cb.mult = load_pod<std::int64_t>(g_image + kRvaEvalMult);
    cb.get_building = &cb_get_building;
    cb.is_building_valid = &cb_is_building_valid;
    cb.lookup_map = &cb_lookup_map;
    cb.node_has_parent = &cb_node_has_parent;
    cb.accum_tree = &cb_accum_tree;
    cb.get_key_b = &cb_get_key_b;
    cb.destroy_ref = &cb_destroy_ref;
    return cb;
}

std::int64_t* WINAPI on_1868f70(unsigned char* bt, std::int64_t* out, unsigned char* state) {
    if (!g_enabled || g_shadow_tripped.load(std::memory_order_relaxed) != 0u ||
        !bt || !out || !state) {
        return orig_1868f70(bt, out, state);
    }

    const EvalCallbacks cb = make_callbacks();

#ifdef V3_PROFILE
    bool null_ref = false;
    bool clamped = false;
    bool released = false;
    if (g_shadow) {
        std::int64_t orig_val = 0;
        std::int64_t* const orig_res = orig_1868f70(bt, &orig_val, state);
        const std::int64_t expected = orig_res ? *orig_res : orig_val;
        const std::int64_t fast_val =
            eval_1868f70_core(bt, state, cb, &null_ref, &clamped, &released);

        g_calls.fetch_add(1u, std::memory_order_relaxed);
        if (clamped) g_clamped.fetch_add(1u, std::memory_order_relaxed);
        if (released) g_releases.fetch_add(1u, std::memory_order_relaxed);
        if (null_ref) g_null_refs.fetch_add(1u, std::memory_order_relaxed);
        g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
        if (fast_val != expected) {
            g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
            g_shadow_tripped.store(1u, std::memory_order_release);
        }
        *out = expected;
        return out;
    }

    *out = eval_1868f70_core(bt, state, cb, &null_ref, &clamped, &released);
    g_calls.fetch_add(1u, std::memory_order_relaxed);
    if (clamped) g_clamped.fetch_add(1u, std::memory_order_relaxed);
    if (released) g_releases.fetch_add(1u, std::memory_order_relaxed);
    if (null_ref) g_null_refs.fetch_add(1u, std::memory_order_relaxed);
    return out;
#else
    *out = eval_1868f70_core(bt, state, cb);
    return out;
#endif
}

} // namespace

bool prepare(unsigned char* base, bool enable) {
    g_image = base;
    g_enabled = false;
    g_shadow = false;
    g_shadow_tripped.store(0u, std::memory_order_relaxed);
    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_BUILDING_EVAL_FAST", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }

#ifdef V3_PROFILE
    if (read_env("V3PERF_BUILDING_EVAL_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }
#endif

    if (!matches(base, kRvaBuildingEval, kSigBuildingEval) ||
        !matches(base, kRvaRefSelectSite, kSigRefSelectSite) ||
        !matches(base, kRvaRedundantIncSite, kSigRedundantIncSite) ||
        !matches(base, kRvaEvalBodySite, kSigEvalBodySite) ||
        !matches(base, kRvaFinalDecSite, kSigFinalDecSite) ||
        !matches(base, kRvaGetBuilding, kSigGetBuilding) ||
        !matches(base, kRvaMapLookup, kSigMapLookup) ||
        !matches(base, kRvaAccumTree, kSigAccumTree) ||
        !matches(base, kRvaGetKeyB, kSigGetKeyB) ||
        !matches(base, kRvaDestroyModifier, kSigDestroyModifier) ||
        !matches(base, kRvaAdjustObjectPtr, kSigAdjustObjectPtr)) {
        return true;
    }

    fn_get_building = reinterpret_cast<GetBuildingFn>(base + kRvaGetBuilding);
    fn_map_lookup = reinterpret_cast<MapLookupFn>(base + kRvaMapLookup);
    fn_accum_tree = reinterpret_cast<AccumTreeFn>(base + kRvaAccumTree);
    fn_get_key_b = reinterpret_cast<GetKeyBFn>(base + kRvaGetKeyB);
    fn_destroy_modifier = reinterpret_cast<DestroyModifierFn>(base + kRvaDestroyModifier);
    fn_adjust_object_ptr = reinterpret_cast<AdjustObjectPtrFn>(base + kRvaAdjustObjectPtr);

    if (MH_CreateHook(base + kRvaBuildingEval,
                      reinterpret_cast<void*>(&on_1868f70),
                      reinterpret_cast<void**>(&orig_1868f70)) != MH_OK) {
        return true;
    }
    g_enabled = true;
    return true;
}

#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_calls.load(std::memory_order_relaxed),
        g_clamped.load(std::memory_order_relaxed),
        g_releases.load(std::memory_order_relaxed),
        g_null_refs.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed));
}
#endif

} // namespace v3::building_eval_fast
