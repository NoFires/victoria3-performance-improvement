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
#include "formation_astar_fast.hpp"

namespace v3::formation_astar_fast {
namespace {

using FindGoalFn = const unsigned char* (WINAPI*)(unsigned char*, const unsigned char*,
                                                  const void*, unsigned char*, std::uint8_t);
using PredInvokeFn = bool (WINAPI*)(void*, const unsigned char*);
using PassFn = bool (WINAPI*)(unsigned char*, const unsigned char*, const unsigned char*);
using StatePassFn = bool (WINAPI*)(const void*, const void*, const void*, const void*);
using StateGetFn = const void* (WINAPI*)(const std::uint32_t*);
using SegPushFn = void (WINAPI*)(unsigned char*, const astar_fast::Seg80*);
using ReverseFn = void (WINAPI*)(astar_fast::Seg80*, astar_fast::Seg80*);
using BoolVfn = bool (WINAPI*)(const void*);

FindGoalFn orig_cbff00 = nullptr;
PassFn native_pass = nullptr;
StatePassFn native_state_pass = nullptr;
StateGetFn native_state_get = nullptr;
SegPushFn native_seg_push = nullptr;
ReverseFn native_reverse = nullptr;

unsigned char* g_image = nullptr;
std::uintptr_t g_image_base = 0;
bool g_enabled = false;
bool g_shadow = false;
std::atomic<std::uint8_t> g_shadow_tripped{0};

#ifdef V3_PROFILE
std::atomic<unsigned long long> g_fast_hits{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
std::atomic<unsigned> g_shadow_mismatch_mask{0};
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

inline bool call_is_valid(const unsigned char* country) noexcept {
    const unsigned char* sub = country + 0x10u;
    const auto* vt = load_u<void* const*>(sub);
    return reinterpret_cast<BoolVfn>(vt[1])(sub);
}

bool invoke_fast(unsigned char* self,
                 const unsigned char* start,
                 const void* goal_fn,
                 unsigned char* out_query,
                 std::uint8_t same_region_only,
                 const unsigned char*& out_goal) noexcept {
    out_goal = nullptr;
    const std::uint8_t is_sea_raw = load_u<std::uint8_t>(self + 0x2cu);
    if (is_sea_raw > 1u) return false;
    const bool is_sea = (is_sea_raw == 1u);

    const auto* graph = load_u<const unsigned char*>(self + 0x10u);
    const auto* self_98 = load_u<const unsigned char*>(self + 0x98u);
    const auto* obj_a8 = load_u<const unsigned char*>(self + 0xa8u);
    const auto* cache_map = load_u<const unsigned char*>(self + 0xc0u);
    if (!graph || !self_98 || !obj_a8 || !cache_map) return false;

    const std::int32_t node_count =
        is_sea ? load_u<std::int32_t>(graph + 0x4cu) : load_u<std::int32_t>(graph + 0x1cu);
    if (node_count < 0) return false;

    if (load_u<std::int32_t>(g_image + kRvaDbInitFlag) == 0) return false;
    const auto* app = load_u<const unsigned char*>(g_image + kRvaAppGlobal);
    if (!app) return false;
    const auto* logic = load_u<const unsigned char*>(app + 0x608u);
    if (!logic) return false;
    const auto* prov_data = load_u<const unsigned char* const*>(logic + 0xb0u);
    const std::int32_t prov_count = load_u<std::int32_t>(logic + 0xbcu);
    const auto* null_prov = load_u<const unsigned char*>(g_image + kRvaNullProv);
    const auto* world = load_u<const unsigned char*>(obj_a8 + 0x120u);
    const auto* def_country = load_u<const unsigned char*>(g_image + kRvaDefCountry);
    if (!prov_data || prov_count <= 0 || !null_prov || !world || !def_country) return false;

    const unsigned char* war_mgr = world + 0x2088u;
    const auto* land_country = (load_u<std::uint8_t>(self + 0xccu) == 1u)
        ? def_country
        : load_u<const unsigned char*>(self + 0xb8u);
    const auto* sea_country = ((load_u<std::uint8_t>(self_98 + 0xf8u) & 1u) != 0u)
        ? def_country
        : land_country;
    if (!land_country || !sea_country) return false;

    const void* goal_ctx = load_u<void*>(goal_fn);
    const auto pred_fn = load_u<PredInvokeFn>(static_cast<const unsigned char*>(goal_fn) + 8u);
    if (!pred_fn) return false;

    // Reuse astar_fast's SearchScope + pass caches (zero new TLS).
    astar_fast::SearchScope guard;
    if (!guard.scratch) return false;

    const bool land_valid = call_is_valid(land_country);
    const bool sea_valid = (sea_country == land_country) ? land_valid : call_is_valid(sea_country);
    const bool same_country = (sea_country == land_country);
    const std::int64_t max_cost = load_u<std::int64_t>(self + 0x30u);

    const std::uint64_t ai_epoch = astar_fast::current_updateai_epoch();
    astar_fast::EpochStatePassCache* ep_cache =
        ai_epoch ? astar_fast::tls_epoch_pass_cache() : nullptr;
    astar_fast::StatePassCache* local_cache =
        ep_cache ? nullptr : astar_fast::tls_search_pass_cache();

    const auto prov_state_id = [&](std::uint16_t prov_id) noexcept -> std::uint32_t {
        const unsigned char* prov = (static_cast<std::int32_t>(prov_id) < prov_count)
            ? prov_data[prov_id]
            : null_prov;
        return load_u<std::uint32_t>(prov + 0x18u);
    };

    const auto state_pass = [&](std::uint32_t state_id, bool sea_edge) noexcept -> bool {
        const std::uint8_t sea_key = same_country ? 0u : (sea_edge ? 1u : 0u);
        bool cached = false;
        if (ep_cache) {
            if (ep_cache->lookup(ai_epoch, land_country, sea_country, state_id, sea_key, cached)) {
                return cached;
            }
        } else if (local_cache && local_cache->lookup(state_id, sea_key, cached)) {
            return cached;
        }
        const void* st = native_state_get(&state_id);
        const bool res =
            native_state_pass(cache_map, war_mgr, sea_edge ? sea_country : land_country, st);
        if (ep_cache) {
            ep_cache->insert(ai_epoch, land_country, sea_country, state_id, sea_key, res);
        } else if (local_cache) {
            local_cache->insert(state_id, sea_key, res);
        }
        return res;
    };

    const auto can_pass_fast = [&](const unsigned char* edge,
                                   const unsigned char* nbr,
                                   std::uint8_t edge_type) noexcept -> bool {
        if (edge_type == 1u || edge_type == 2u) {
            if (!sea_valid) return true;
            return state_pass(prov_state_id(load_u<std::uint16_t>(nbr + 6u)), true);
        }
        if (edge_type == 8u || edge_type == 4u) {
            return native_pass(self, edge, nbr);
        }
        if (edge_type == 0u) return false;
        const auto* nbr_meta = load_u<const unsigned char*>(nbr + 8u);
        const std::uint16_t nbr_flags = load_u<std::uint16_t>(nbr_meta + 4u);
        if ((nbr_flags & 0x200u) != 0u) {
            if (land_valid) {
                return state_pass(prov_state_id(load_u<std::uint16_t>(nbr_meta + 0xeu)), false);
            }
        }
        return true;
    };

    const SearchStatus status = run_dijkstra(
        self, start, out_query, same_region_only, node_count, is_sea, max_cost, *guard.scratch,
        [&](const unsigned char* node) noexcept {
            return pred_fn(const_cast<void*>(goal_ctx), node);
        },
        can_pass_fast,
        [&](unsigned char* vec, const astar_fast::Seg80* seg) noexcept {
            native_seg_push(vec, seg);
        },
        [&](astar_fast::Seg80* begin, astar_fast::Seg80* end) noexcept {
            native_reverse(begin, end);
        },
        out_goal);
    return status == SearchStatus::ok;
}

const unsigned char* WINAPI on_cbff00(unsigned char* self,
                                      const unsigned char* start,
                                      const void* goal_fn,
                                      unsigned char* out_query,
                                      std::uint8_t same_region_only) {
    const auto role = g_image ? __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_RELAXED) : 0u;
    if (!g_enabled || g_shadow_tripped.load(std::memory_order_relaxed) != 0u ||
        role > 2u || !self || !start || !goal_fn ||
        load_u<std::uintptr_t>(self) != g_image_base + kRvaVtablePathfinder) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return orig_cbff00(self, start, goal_fn, out_query, same_region_only);
    }

#ifdef V3_PROFILE
    if (g_shadow) {
        const std::int32_t pre_visited = load_u<std::int32_t>(self + 0x28u);
        unsigned char pre_hdr[0x40u]{};
        std::int32_t pre_count = 0;
        std::int64_t pre_f58 = 0, pre_f60 = 0;
        if (out_query) {
            std::memcpy(pre_hdr, out_query, sizeof(pre_hdr));
            pre_count = load_u<std::int32_t>(out_query + 0x4cu);
            pre_f58 = load_u<std::int64_t>(out_query + 0x58u);
            pre_f60 = load_u<std::int64_t>(out_query + 0x60u);
        }

        const unsigned char* fast_goal = nullptr;
        const bool fast_ok =
            invoke_fast(self, start, goal_fn, out_query, same_region_only, fast_goal);
        const std::int32_t fast_visited = load_u<std::int32_t>(self + 0x28u);
        unsigned char fast_hdr[0x40u]{};
        std::int32_t fast_count = 0;
        std::int64_t fast_f58 = 0, fast_f60 = 0;
        if (fast_ok && out_query) {
            std::memcpy(fast_hdr, out_query, sizeof(fast_hdr));
            fast_count = load_u<std::int32_t>(out_query + 0x4cu);
            fast_f58 = load_u<std::int64_t>(out_query + 0x58u);
            fast_f60 = load_u<std::int64_t>(out_query + 0x60u);
            // Restore out_query & visited so orig_cbff00 runs on identical state.
            std::memcpy(out_query, pre_hdr, sizeof(pre_hdr));
            store_u<std::int32_t>(out_query + 0x4cu, pre_count);
            store_u<std::int64_t>(out_query + 0x58u, pre_f58);
            store_u<std::int64_t>(out_query + 0x60u, pre_f60);
        }
        store_u<std::int32_t>(self + 0x28u, pre_visited);

        const unsigned char* orig_goal =
            orig_cbff00(self, start, goal_fn, out_query, same_region_only);
        if (fast_ok) {
            unsigned mmask = 0u;
            if (fast_goal != orig_goal) mmask |= (1u << 0);
            if (fast_visited != load_u<std::int32_t>(self + 0x28u)) mmask |= (1u << 1);
            if (out_query) {
                if (std::memcmp(fast_hdr, out_query, sizeof(fast_hdr)) != 0) mmask |= (1u << 2);
                if (fast_count != load_u<std::int32_t>(out_query + 0x4cu)) mmask |= (1u << 3);
                if (fast_f58 != load_u<std::int64_t>(out_query + 0x58u)) mmask |= (1u << 4);
                if (fast_f60 != load_u<std::int64_t>(out_query + 0x60u)) mmask |= (1u << 5);
            }
            g_fast_hits.fetch_add(1u, std::memory_order_relaxed);
            g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
            if (mmask != 0u) {
                g_shadow_mismatch_mask.fetch_or(mmask, std::memory_order_relaxed);
                g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
                g_shadow_tripped.store(1u, std::memory_order_release);
            }
        } else {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        }
        return orig_goal;
    }
#endif

    const unsigned char* fast_goal = nullptr;
    if (invoke_fast(self, start, goal_fn, out_query, same_region_only, fast_goal)) {
#ifdef V3_PROFILE
        g_fast_hits.fetch_add(1u, std::memory_order_relaxed);
#endif
        return fast_goal;
    }
#ifdef V3_PROFILE
    g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
    return orig_cbff00(self, start, goal_fn, out_query, same_region_only);
}

} // namespace

bool prepare(unsigned char* base, bool enable) {
    g_image = base;
    g_image_base = reinterpret_cast<std::uintptr_t>(base);
    g_enabled = false;
    g_shadow = false;
    g_shadow_tripped.store(0u, std::memory_order_relaxed);
    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_FORMATION_ASTAR_FAST", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
#ifdef V3_PROFILE
    if (read_env("V3PERF_FORMATION_ASTAR_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }
#endif

    if (!matches(base, kRvaFindGoal, kSigFindGoal) ||
        !matches(base, kRvaSiteCc0f45, kSigSiteCc0f45) ||
        !matches(base, kRvaSiteCc0f7b, kSigSiteCc0f7b) ||
        !matches(base, kRvaSiteCc11f6, kSigSiteCc11f6) ||
        !matches(base, kRvaSiteCc0c74, kSigSiteCc0c74) ||
        !matches(base, kRvaSiteCc0ca7, kSigSiteCc0ca7) ||
        !matches(base, kRvaVt1MaxCost, kSigVt1MaxCost) ||
        !matches(base, kRvaVt2CanPass, kSigVt2CanPass) ||
        !matches(base, kRvaStatePass, kSigStatePass) ||
        !matches(base, kRvaStateGet, kSigStateGet) ||
        !matches(base, kRvaSegPush, kSigSegPush) ||
        !matches(base, kRvaSegReverse, kSigSegReverse)) {
        return true;
    }
    const auto* vt = reinterpret_cast<void* const*>(base + kRvaVtablePathfinder);
    if (vt[1] != base + kRvaVt1MaxCost || vt[2] != base + kRvaVt2CanPass) {
        return true;
    }

    native_pass = reinterpret_cast<PassFn>(base + kRvaVt2CanPass);
    native_state_pass = reinterpret_cast<StatePassFn>(base + kRvaStatePass);
    native_state_get = reinterpret_cast<StateGetFn>(base + kRvaStateGet);
    native_seg_push = reinterpret_cast<SegPushFn>(base + kRvaSegPush);
    native_reverse = reinterpret_cast<ReverseFn>(base + kRvaSegReverse);

    if (MH_CreateHook(base + kRvaFindGoal,
                      reinterpret_cast<void*>(&on_cbff00),
                      reinterpret_cast<void**>(&orig_cbff00)) != MH_OK) {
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
        g_fast_hits.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed),
        g_shadow_mismatch_mask.load(std::memory_order_relaxed));
}
#endif

} // namespace v3::formation_astar_fast
