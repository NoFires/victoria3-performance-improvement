#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include <vector>
#include "astar_fast.hpp"
#include "mp_unlock.hpp"
#include "supply_astar_fast.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::supply_astar_fast {
namespace {

using v3::astar_fast::EpochStatePassCache;
using v3::astar_fast::Node40;
using v3::astar_fast::Seg80;
using v3::astar_fast::StatePassCache;
using v3::astar_fast::heap_pop;
using v3::astar_fast::heap_push;
using v3::astar_fast::heuristic_exact;

using Cbe060Fn = bool (WINAPI*)(unsigned char* self, unsigned char* query);
using Cc14c0Fn = bool (WINAPI*)(const unsigned char* country, const unsigned char* from,
                                const unsigned char* to, unsigned char* out);
using PrepareAiFn = void (WINAPI*)(void* rcx, void* rdx);
using WorkerAiFn = void (WINAPI*)(void* rcx, void* rdx, void* r8, void* r9);

using MapSlotFn = const void* const* (WINAPI*)();
using PosToProvFn = void (WINAPI*)(const void*, std::uint16_t*, const unsigned char*);
using ProvToNodeFn = const unsigned char* (WINAPI*)(const void*, std::uint16_t,
                                                    const unsigned char*, const void*);
using PassFn = bool (WINAPI*)(unsigned char*, const unsigned char*, const unsigned char*);
using StatePassFn = bool (WINAPI*)(const void*, const void*, const void*, const void*);
using StateGetFn = const void* (WINAPI*)(const std::uint32_t*);
using SegPushFn = void (WINAPI*)(unsigned char*, const Seg80*);
using ReverseFn = void (WINAPI*)(Seg80*, Seg80*);
using BoolVfn = bool (WINAPI*)(const void*);

Cbe060Fn orig_cbe060 = nullptr;
Cc14c0Fn orig_cc14c0 = nullptr;
PrepareAiFn orig_165c4c0 = nullptr;
WorkerAiFn orig_16e1e40 = nullptr;

MapSlotFn native_map_slot = nullptr;
PosToProvFn native_pos_to_prov = nullptr;
ProvToNodeFn native_prov_to_node = nullptr;
PassFn native_pass = nullptr;
StatePassFn native_state_pass = nullptr;
StateGetFn native_state_get = nullptr;
SegPushFn native_seg_push = nullptr;
ReverseFn native_reverse = nullptr;

unsigned char* image = nullptr;
std::uintptr_t image_base = 0;
bool g_updateai_scope_installed = false;

alignas(64) std::atomic<std::uint64_t> g_updateai_epoch{0};
alignas(64) std::atomic<unsigned long long> stat_fast_cbe060{0};
alignas(64) std::atomic<unsigned long long> stat_fb_cbe060{0};
alignas(64) std::atomic<unsigned long long> stat_hits_cc14c0{0};
alignas(64) std::atomic<unsigned long long> stat_misses_cc14c0{0};
#ifdef V3_PROFILE
alignas(64) std::atomic<unsigned long long> stat_pass_reuses{};
#endif

thread_local std::uint32_t tl_updateai_depth = 0;
thread_local std::uint64_t tl_session = 1;
thread_local bool tl_in_cbe060 = false;
thread_local bool tl_in_cc14c0 = false;

template <typename T, bool InitReset = false>
__attribute__((noinline)) T* alloc_tls_once() noexcept {
    struct Holder {
        T* p = nullptr;
        ~Holder() noexcept { delete p; }
    };
    thread_local Holder h{};
    if (!h.p) {
        h.p = new (std::nothrow) T();
        if constexpr (InitReset) {
            if (h.p) h.p->reset();
        }
    }
    return h.p;
}

thread_local StatePassCache* tl_local_pass_cache = nullptr;
static_assert(std::is_trivially_destructible_v<decltype(tl_local_pass_cache)>);
thread_local std::vector<Node40> tl_heap{};
thread_local std::vector<std::uint32_t> tl_mark{};
thread_local std::vector<std::int64_t> tl_g_score{};
thread_local std::vector<const unsigned char*> tl_came_from{};
thread_local std::uint32_t tl_search_gen = 0;

struct SupplyRouteCacheHolder {
    SupplyRouteCache* ptr = nullptr;
    SupplyRouteCache& get() {
        if (!ptr) ptr = new SupplyRouteCache();
        return *ptr;
    }
    ~SupplyRouteCacheHolder() {
        delete ptr;
    }
};
thread_local SupplyRouteCacheHolder tl_route_cache{};

std::uint64_t active_updateai_epoch() noexcept {
    if (tl_updateai_depth == 0u || !image || tl_session != session_reset::generation()) {
        return 0ULL;
    }
    const auto role = __atomic_load_n(image + rva_mp_flag, __ATOMIC_RELAXED);
    if (role > 2) {
        return 0ULL;
    }
    return g_updateai_epoch.load(std::memory_order_acquire);
}

template<std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline bool call_is_valid(const unsigned char* country) noexcept {
    const unsigned char* sub = country + 0x10;
    const auto* vt = load_u<void* const*>(sub);
    return reinterpret_cast<BoolVfn>(vt[1])(sub);
}

inline bool call_prov_vt6(const unsigned char* prov) noexcept {
    const auto* vt = load_u<void* const*>(prov);
    return reinterpret_cast<BoolVfn>(vt[6])(prov);
}

inline void push_edge_seg(unsigned char* query, const unsigned char* from_node,
                          const unsigned char* to_node, const unsigned char* edge) noexcept {
    const Seg80 seg = make_seg80(from_node, to_node, edge);
    store_u<std::int64_t>(query + 0x60, load_u<std::int64_t>(query + 0x60) + seg.edge_meta_dist);
    store_u<std::int64_t>(query + 0x58, load_u<std::int64_t>(query + 0x58) + seg.edge_cost);
    native_seg_push(query + 0x40, &seg);
}

#ifdef V3_PROFILE
std::int64_t qpc_ticks(std::uint64_t& qpf_cache) noexcept {
    if (qpf_cache == 0ULL) {
        LARGE_INTEGER freq{};
        if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return 0;
        qpf_cache = static_cast<std::uint64_t>(freq.QuadPart);
    }
    LARGE_INTEGER now{};
    return QueryPerformanceCounter(&now) ? now.QuadPart : 0;
}

struct EmaSnapSlot {
    const unsigned char* target = nullptr;
    std::int32_t slot_idx = 0;
    std::int32_t before_ema = 0;
    std::int32_t action_id = -1;
    std::uint32_t owner_id = 0;
};
struct EmaTlsBuffers {
    EmaSnapSlot snap[v3::mp_unlock::UpdateAiEmaTracker::kWorkerSnapCap]{};
    v3::mp_unlock::UpdateAiEmaTracker::ActionSample
        samples[v3::mp_unlock::UpdateAiEmaTracker::kWorkerSnapCap]{};
};
thread_local EmaTlsBuffers* tl_ema_bufs = nullptr;
thread_local std::uint64_t tl_qpf = 0ULL;
#endif

void WINAPI on_165c4c0(void* rcx, void* rdx) {
    g_updateai_epoch.fetch_add(1ULL, std::memory_order_acq_rel);
#ifdef V3_PROFILE
    if (!v3::mp_unlock::probe_enabled()) return orig_165c4c0(rcx, rdx);
    const auto gen = session_reset::generation();
    const auto t0 = qpc_ticks(tl_qpf);
    orig_165c4c0(rcx, rdx);
    const auto t1 = qpc_ticks(tl_qpf);
    const auto us = ai_elapsed_us(t0, t1, tl_qpf, gen, session_reset::generation());
    auto& tr = v3::mp_unlock::ema_tracker();
    if (us < 0) return tr.record_invalid();
    tr.record_prep(us);
#else
    orig_165c4c0(rcx, rdx);
#endif
}

void WINAPI on_16e1e40(void* rcx, void* rdx, void* r8, void* r9) {
    if (tl_updateai_depth == 0 && session_reset::changed(tl_session) && tl_route_cache.ptr) {
        tl_route_cache.ptr->reset_session();
    }
#ifdef V3_PROFILE
    const bool capture = tl_updateai_depth == 0u && v3::mp_unlock::probe_enabled();
    const unsigned char* obj = nullptr;
    const unsigned char* const* targets = nullptr;
    std::int32_t count = 0;
    std::size_t snap_n = 0;
    std::uint64_t gen_before = 0ULL;
    EmaTlsBuffers* ema_bufs = nullptr;
    bool snap_valid = false;
    if (capture) {
        gen_before = session_reset::generation();
        if (rcx && r8) {
            const std::int32_t start = load_u<std::int32_t>(static_cast<const unsigned char*>(r8));
            const std::int32_t end = load_u<std::int32_t>(static_cast<const unsigned char*>(r8) + 4);
            obj = load_u<const unsigned char*>(static_cast<const unsigned char*>(rcx) + 8);
            if (obj) {
                targets = load_u<const unsigned char* const*>(obj + 0x10);
                count = load_u<std::int32_t>(obj + 0x1c);
                if (start == end && start >= 0 && count >= 0 && end <= count) {
                    // Valid empty UpdateAI tick (0 targets); do not count as invalid.
                    snap_valid = true;
                } else if (targets && count > 0 && start >= 0 && end > start && end <= count) {
                    ema_bufs = tl_ema_bufs ? tl_ema_bufs : (tl_ema_bufs = alloc_tls_once<EmaTlsBuffers>());
                    if (ema_bufs) {
                        const std::size_t span = static_cast<std::size_t>(end - start);
                        if (span > v3::mp_unlock::UpdateAiEmaTracker::kWorkerSnapCap) {
                            v3::mp_unlock::ema_tracker().record_overflow();
                            snap_n = v3::mp_unlock::UpdateAiEmaTracker::kWorkerSnapCap;
                        } else {
                            snap_n = span;
                        }
                        for (std::size_t i = 0; i < snap_n; ++i) {
                            const std::int32_t idx = start + static_cast<std::int32_t>(i);
                            const unsigned char* target = targets[idx];
                            EmaSnapSlot& s = ema_bufs->snap[i];
                            s.target = target;
                            s.slot_idx = idx;
                            if (target) {
                                s.before_ema = load_u<std::int32_t>(target + 0x08);
                                s.action_id = load_u<std::int32_t>(target + 0x0c);
                                const auto* owner = load_u<const unsigned char*>(target + 0x10);
                                s.owner_id = owner ? load_u<std::uint32_t>(owner + 0x50) : 0u;
                            } else {
                                s.before_ema = 0;
                                s.action_id = -1;
                                s.owner_id = 0u;
                            }
                        }
                        snap_valid = true;
                    }
                }
            }
        }
    }
    std::int64_t wt0 = 0, wt1 = 0;
#endif
    {
        struct ScopeGuard {
            ScopeGuard() noexcept { ++tl_updateai_depth; }
            ~ScopeGuard() noexcept { --tl_updateai_depth; }
        } guard;
#ifdef V3_PROFILE
        if (capture) wt0 = qpc_ticks(tl_qpf);
#endif
        orig_16e1e40(rcx, rdx, r8, r9);
#ifdef V3_PROFILE
        if (capture) wt1 = qpc_ticks(tl_qpf);
#endif
    }
#ifdef V3_PROFILE
    if (capture) {
        const auto worker_us = ai_elapsed_us(wt0, wt1, tl_qpf, gen_before, session_reset::generation());
        auto& tr = v3::mp_unlock::ema_tracker();
        if (!snap_valid || (snap_n > 0 && !ema_bufs) || worker_us < 0 ||
            load_u<const unsigned char*>(static_cast<const unsigned char*>(rcx) + 8) != obj ||
            load_u<const unsigned char* const*>(obj + 0x10) != targets ||
            load_u<std::int32_t>(obj + 0x1c) != count) return tr.record_invalid();
        std::size_t emit_n = 0;
        for (std::size_t i = 0; i < snap_n; ++i) {
            const EmaSnapSlot& s = ema_bufs->snap[i];
            if (!s.target || targets[s.slot_idx] != s.target) continue;
            const std::int32_t after_ema = load_u<std::int32_t>(s.target + 0x08);
            ema_bufs->samples[emit_n++] = v3::mp_unlock::UpdateAiEmaTracker::ActionSample{
                s.action_id, s.owner_id,
                v3::mp_unlock::invert_updateai_ema_us(s.before_ema, after_ema)};
        }
        if (session_reset::generation() != gen_before) return tr.record_invalid();
        tr.record_worker_batch(worker_us, ema_bufs ? ema_bufs->samples : nullptr, emit_n);
    }
#endif
}

// Part A: Fast replacement for 0x0cbe060 (unhooked single-graph twin of 0x0cbee30).
bool WINAPI on_cbe060(unsigned char* self, unsigned char* query) {
    const std::uintptr_t ret_rva =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - image_base;
    const auto role = image ? __atomic_load_n(image + rva_mp_flag, __ATOMIC_RELAXED) : 0u;
    const bool mp_blocked = role > 2;
    if (tl_in_cbe060 || !image || !self || !query ||
        !is_cbe060_caller_ret(ret_rva) || mp_blocked ||
        load_u<std::uintptr_t>(self) != image_base + rva_vtable_pathfinder) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }

    struct ReentryGuard {
        ReentryGuard() noexcept { tl_in_cbe060 = true; }
        ~ReentryGuard() noexcept { tl_in_cbe060 = false; }
    } guard;

    thread_local std::uint64_t seen = 1;
    if (session_reset::changed(seen)) {
        if (tl_local_pass_cache) tl_local_pass_cache->reset();
        tl_heap.clear();
        tl_heap.shrink_to_fit();
        tl_mark.clear();
        tl_mark.shrink_to_fit();
        tl_g_score.clear();
        tl_g_score.shrink_to_fit();
        tl_came_from.clear();
        tl_came_from.shrink_to_fit();
    }
    const std::uint8_t is_sea_raw = load_u<std::uint8_t>(self + 0x2c);
    if (is_sea_raw > 1u) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }
    const bool is_sea = (is_sea_raw == 1u);

    const auto* self_8 = load_u<const unsigned char*>(self + 8);
    const auto* graph = load_u<const unsigned char*>(self + 0x10);
    const auto* self_98 = load_u<const unsigned char*>(self + 0x98);
    const auto* obj_a8 = load_u<const unsigned char*>(self + 0xa8);
    const auto* cache_map = load_u<const unsigned char*>(self + 0xc0);
    if (!self_8 || !graph || !self_98 || !obj_a8 || !cache_map) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }

    const std::int32_t node_count =
        is_sea ? load_u<std::int32_t>(graph + 0x4c) : load_u<std::int32_t>(graph + 0x1c);
    if (node_count < 0) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }

    if (load_u<std::int32_t>(image + rva_db_init_flag) == 0) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }
    const auto* app = load_u<const unsigned char*>(image + rva_app_global);
    if (!app) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }
    const auto* logic = load_u<const unsigned char*>(app + 0x608);
    if (!logic) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }
    const auto* prov_data = load_u<const unsigned char* const*>(logic + 0xb0);
    const std::int32_t prov_count = load_u<std::int32_t>(logic + 0xbc);
    const auto* null_prov = load_u<const unsigned char*>(image + rva_null_prov);
    const auto* null_prov_vt = load_u<const unsigned char*>(image + rva_null_prov_vt);
    const auto* world = load_u<const unsigned char*>(obj_a8 + 0x120);
    const auto* def_country = load_u<const unsigned char*>(image + rva_def_country);
    if (!prov_data || prov_count <= 0 || !null_prov || !null_prov_vt || !world || !def_country) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }

    const auto* prov_mgr = load_u<const unsigned char*>(image + rva_prov_mgr);
    const auto prov_is_blocked_land = [&](std::uint16_t prov_id) noexcept -> bool {
        const unsigned char* prov = null_prov_vt;
        if (prov_mgr && prov_id != 0u &&
            static_cast<std::int32_t>(prov_id) < load_u<std::int32_t>(prov_mgr + 0x2ac)) {
            const auto* arr = load_u<const unsigned char* const*>(prov_mgr + 0x2a0);
            if (arr) prov = arr[prov_id];
        }
        return call_prov_vt6(prov);
    };

    // 1. Resolve start node + optional start port edge (0xcbe07d..0xcbe1e5).
    const unsigned char* raw_start = load_u<const unsigned char*>(query + 0x18);
    const void* map_mgr = nullptr;
    if (!raw_start) {
        if (load_u<std::uint8_t>(query + 0x10) == 0u) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        const void* const* slot = native_map_slot();
        map_mgr = slot ? *slot : nullptr;
        if (!map_mgr) {
            stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
            return orig_cbe060(self, query);
        }
        std::uint16_t prov_id = 0xffffu;
        native_pos_to_prov(map_mgr, &prov_id, query);
        if (prov_id == 0xffffu) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (!is_sea && prov_is_blocked_land(prov_id)) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        raw_start = native_prov_to_node(self_8, prov_id, query, graph);
        if (!raw_start) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }
    const unsigned char* start_port = nullptr;
    const unsigned char* start_node = resolve_endpoint_node(raw_start, is_sea, start_port);
    if (!start_node) {
        stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    // 2. Resolve goal node + optional goal port edge (0xcbe1ec..0xcbe344).
    const unsigned char* raw_goal = load_u<const unsigned char*>(query + 0x38);
    if (!raw_goal) {
        if (load_u<std::uint8_t>(query + 0x30) == 0u) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (!map_mgr) {
            const void* const* slot = native_map_slot();
            map_mgr = slot ? *slot : nullptr;
            if (!map_mgr) {
                stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
                return orig_cbe060(self, query);
            }
        }
        std::uint16_t prov_id = 0xffffu;
        native_pos_to_prov(map_mgr, &prov_id, query + 0x20);
        if (prov_id == 0xffffu) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (!is_sea && prov_is_blocked_land(prov_id)) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        raw_goal = native_prov_to_node(self_8, prov_id, query + 0x20, graph);
        if (!raw_goal) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }
    const unsigned char* goal_port = nullptr;
    const unsigned char* goal_node = resolve_endpoint_node(raw_goal, is_sea, goal_port);
    if (!goal_node) {
        stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    // Exact 0xcbe344: if start_node == goal_node AFTER port jump, return true WITHOUT pushing ports!
    if (start_node == goal_node) {
        stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    if (node_count == 0) {
        stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    const std::int32_t start_id = load_u<std::int32_t>(start_node);
    const std::int32_t goal_id = load_u<std::int32_t>(goal_node);
    if (start_id < 0 || start_id >= node_count || goal_id < 0 || goal_id >= node_count) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }

    const auto* start_meta = load_u<const unsigned char*>(start_node + 8);
    const auto* goal_meta = load_u<const unsigned char*>(goal_node + 8);
    if (!start_meta || !goal_meta) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }

    const unsigned char* war_mgr = world + 0x2088;
    const auto* land_country = (load_u<std::uint8_t>(self + 0xcc) == 1u)
        ? def_country
        : load_u<const unsigned char*>(self + 0xb8);
    const auto* sea_country = ((load_u<std::uint8_t>(self_98 + 0xf8) & 1u) != 0u)
        ? def_country
        : land_country;
    if (!land_country || !sea_country) {
        stat_fb_cbe060.fetch_add(1, std::memory_order_relaxed);
        return orig_cbe060(self, query);
    }

    const bool land_valid = call_is_valid(land_country);
    const bool sea_valid = (sea_country == land_country) ? land_valid : call_is_valid(sea_country);
    const bool same_country = (sea_country == land_country);

    // 3. O(1) generation-stamped scratch arrays (replaces 0xcbea40 alloc + memset).
    if (tl_mark.size() < static_cast<std::size_t>(node_count)) {
        tl_mark.assign(static_cast<std::size_t>(node_count), 0u);
        tl_g_score.resize(static_cast<std::size_t>(node_count));
        tl_came_from.resize(static_cast<std::size_t>(node_count));
        tl_search_gen = 0u;
    }
    tl_search_gen += 2u;
    if (tl_search_gen == 0u || tl_search_gen >= 0xfffffffcu) {
        std::fill(tl_mark.begin(), tl_mark.end(), 0u);
        tl_search_gen = 2u;
    }
    const std::uint32_t open_mark = tl_search_gen;
    const std::uint32_t closed_mark = tl_search_gen + 1u;

    const std::int64_t max_cost = load_u<std::int64_t>(self + 0x30);
    const bool wrap = load_u<std::uint8_t>(self_8 + 0x10) != 0u;
    const std::int32_t half_w = load_u<std::int32_t>(self + 0x20);
    const std::int32_t full_w = load_u<std::int32_t>(self + 0x18);
    const std::int64_t half_w_scaled = static_cast<std::int64_t>(half_w) * 100000LL;
    const std::int64_t neg_half_w_scaled = static_cast<std::int64_t>(-half_w) * 100000LL;
    const std::int64_t full_w_scaled = static_cast<std::int64_t>(full_w) * 100000LL;

    const std::int64_t goal_x = load_u<std::int64_t>(goal_meta + 0x10);
    const std::int64_t goal_y = load_u<std::int64_t>(goal_meta + 0x18);
    const std::int32_t start_region = load_u<std::int32_t>(start_node + 0x10);
    const std::int32_t goal_region = load_u<std::int32_t>(goal_node + 0x10);

    const std::uint64_t ai_epoch = active_updateai_epoch();
    EpochStatePassCache* ep_cache =
        (ai_epoch != 0ULL) ? v3::astar_fast::tls_epoch_pass_cache() : nullptr;
    StatePassCache* local_cache = nullptr;
    if (!ep_cache) {
        if (!tl_local_pass_cache) {
            tl_local_pass_cache = alloc_tls_once<StatePassCache, true>();
        } else {
            tl_local_pass_cache->reset();
        }
        local_cache = tl_local_pass_cache;
    }
#ifdef V3_PROFILE
    SearchPassProbe probe{ai_epoch, land_country, sea_country, stat_pass_reuses, role};
#endif

    if (tl_heap.capacity() < 1024) tl_heap.reserve(1024);
    tl_heap.clear();

    const auto prov_state_id = [&](std::uint16_t prov_id) noexcept -> std::uint32_t {
        const unsigned char* prov = (static_cast<std::int32_t>(prov_id) < prov_count)
            ? prov_data[prov_id]
            : null_prov;
        return load_u<std::uint32_t>(prov + 0x18);
    };

    const auto state_pass = [&](std::uint32_t state_id, bool sea_edge) noexcept -> bool {
        const std::uint8_t sea_key = same_country ? 0u : (sea_edge ? 1u : 0u);
        bool cached = false;
        if (ep_cache) {
#ifdef V3_PROFILE
            if (probe.lookup(*ep_cache, state_id, sea_key, cached)) return cached;
#else
            if (ep_cache->lookup(ai_epoch, land_country, sea_country, state_id, sea_key, cached))
                return cached;
#endif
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
            return state_pass(prov_state_id(load_u<std::uint16_t>(nbr + 6)), true);
        }
        if (edge_type == 8u || edge_type == 4u) {
            return native_pass(self, edge, nbr);
        }
        if (edge_type == 0u) return false;
        const auto* nbr_meta = load_u<const unsigned char*>(nbr + 8);
        const std::uint16_t nbr_flags = load_u<std::uint16_t>(nbr_meta + 4);
        if ((nbr_flags & 0x200u) != 0u) {
            if (land_valid) return state_pass(prov_state_id(load_u<std::uint16_t>(nbr_meta + 0xe)), false);
        }
        return true;
    };

    // 4. Single-graph A* search (exact 0x0cbe4a0 semantics).
    tl_g_score[start_id] = 0;
    tl_came_from[start_id] = nullptr;
    const std::int64_t h0 = heuristic_exact(load_u<std::int64_t>(start_meta + 0x10),
                                            load_u<std::int64_t>(start_meta + 0x18),
                                            goal_x, goal_y, wrap,
                                            half_w_scaled, neg_half_w_scaled, full_w_scaled);
    heap_push(tl_heap, Node40{start_id, 0, start_node, 0, h0, 0, {}});

    bool found = false;
    while (!tl_heap.empty()) {
        const Node40 cur = heap_pop(tl_heap);
        if (cur.g > max_cost) {
            stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (tl_mark[cur.id] == closed_mark) continue;
        if (cur.node == goal_node) {
            found = true;
            break;
        }

        tl_mark[cur.id] = closed_mark;
        store_u<std::int32_t>(self + 0x28, load_u<std::int32_t>(self + 0x28) + 1);

        const auto* const* edges = load_u<const unsigned char* const*>(cur.node + 0x18);
        const std::int32_t edge_count = load_u<std::int32_t>(cur.node + 0x24);
        for (std::int32_t i = 0; i < edge_count; ++i) {
            const unsigned char* edge = edges[i];
            const auto* edge_meta = load_u<const unsigned char*>(edge + 8);
            const std::uint8_t edge_type = load_u<std::uint8_t>(edge_meta + 4);
            if (edge_type == 6u) continue;
            const unsigned char* nbr = edge_other(edge, cur.node);
            if (!nbr) continue;
            if (!is_sea && load_u<std::int32_t>(edge + 0x34) == 0 &&
                load_u<std::int32_t>(cur.node + 0x10) != start_region &&
                load_u<std::int32_t>(nbr + 0x10) != goal_region) {
                continue;
            }
            const std::int32_t nbr_id = load_u<std::int32_t>(nbr);
            if (nbr_id < 0 || nbr_id >= node_count) continue;
            if (tl_mark[nbr_id] == closed_mark) continue;

            const std::int64_t new_g = cur.g + load_u<std::int64_t>(edge + 0x20);
            if (tl_mark[nbr_id] == open_mark && tl_g_score[nbr_id] <= new_g) continue;
            if (!can_pass_fast(edge, nbr, edge_type)) continue;

            tl_mark[nbr_id] = open_mark;
            tl_g_score[nbr_id] = new_g;
            tl_came_from[nbr_id] = edge;
            const auto* nbr_meta = load_u<const unsigned char*>(nbr + 8);
            const std::int64_t h = heuristic_exact(load_u<std::int64_t>(nbr_meta + 0x10),
                                                   load_u<std::int64_t>(nbr_meta + 0x18),
                                                   goal_x, goal_y, wrap,
                                                   half_w_scaled, neg_half_w_scaled, full_w_scaled);
            heap_push(tl_heap, Node40{nbr_id, 0, nbr, new_g, new_g + h, 0, {}});
        }
    }

    if (!found) {
        stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    // 5. Reconstruct path: start_port -> reversed A* segments -> goal_port (0xcbe363..0xcbe480 + 0xcbebd0).
    if (start_port) {
        const unsigned char* orig_start = edge_other(start_port, start_node);
        if (orig_start) push_edge_seg(query, orig_start, start_node, start_port);
    }

    const std::int64_t old_len = load_u<std::int32_t>(query + 0x4c);
    const unsigned char* walk = goal_node;
    while (walk != start_node) {
        const std::int32_t wid = load_u<std::int32_t>(walk);
        const unsigned char* e = tl_came_from[wid];
        if (!e) break;
        const unsigned char* prev = edge_other(e, walk);
        if (!prev) break;
        push_edge_seg(query, prev, walk, e);
        walk = prev;
    }
    const std::int64_t new_len = load_u<std::int32_t>(query + 0x4c);
    auto* arr = load_u<Seg80*>(query + 0x40);
    if (arr && new_len > old_len) {
        native_reverse(arr + old_len, arr + new_len);
    }

    if (goal_port) {
        const unsigned char* orig_goal = edge_other(goal_port, goal_node);
        if (orig_goal) push_edge_seg(query, goal_node, orig_goal, goal_port);
    }

    stat_fast_cbe060.fetch_add(1, std::memory_order_relaxed);
    return true;
}

// Part B: UpdateAI-scoped per-worker TLS cache for 0x0cc14c0 (FindSupplyRoute).
bool WINAPI on_cc14c0(const unsigned char* country, const unsigned char* from,
                      const unsigned char* to, unsigned char* out) {
    const std::uint64_t epoch = active_updateai_epoch();
    if (epoch == 0ULL || tl_in_cc14c0 || !country || !from || !to ||
        out == from || out == to || !is_clean_supply_route_out(out)) {
        return orig_cc14c0(country, from, to, out);
    }

    struct ReentryGuard {
        ReentryGuard() noexcept { tl_in_cc14c0 = true; }
        ~ReentryGuard() noexcept { tl_in_cc14c0 = false; }
    } guard;

    const SupplyRouteKey key = SupplyRouteKey::make(country, from, to);
    SupplyRouteCache& cache = tl_route_cache.get();
    cache.begin_epoch(epoch);

    if (const SupplyRouteCache::Slot* hit = cache.lookup(epoch, key)) {
        replay_supply_route_hdr(out, hit->out_hdr);
        if (hit->found) {
            const Seg80* arena = cache.arena_data();
            for (std::uint32_t i = 0; i < hit->seg_count; ++i) {
                native_seg_push(out + 0x40, &arena[hit->seg_offset + i]);
            }
            store_u<std::int64_t>(out + 0x58, hit->f58);
            store_u<std::int64_t>(out + 0x60, hit->f60);
        }
        stat_hits_cc14c0.fetch_add(1, std::memory_order_relaxed);
        return hit->found;
    }

    const bool ok = orig_cc14c0(country, from, to, out);
    stat_misses_cc14c0.fetch_add(1, std::memory_order_relaxed);
    if (epoch != active_updateai_epoch()) return ok;

    const std::int32_t seg_count = load_u<std::int32_t>(out + 0x4c);
    const std::int64_t f58 = load_u<std::int64_t>(out + 0x58);
    const std::int64_t f60 = load_u<std::int64_t>(out + 0x60);
    if (ok) {
        if (seg_count >= 0) {
            const auto* segs = load_u<const Seg80*>(out + 0x40);
            cache.insert(epoch, key, true, out, segs, static_cast<std::uint32_t>(seg_count), f58, f60);
        }
    } else if (seg_count == 0 && f58 == 0 && f60 == 0) {
        cache.insert(epoch, key, false, out, nullptr, 0u, 0, 0);
    }
    return ok;
}

} // namespace

void reset_session() noexcept {
    g_updateai_epoch.fetch_add(1, std::memory_order_acq_rel);
}

bool ensure_updateai_scope(unsigned char* base) {
    if (g_updateai_scope_installed) return true;
    if (!base) return false;
    if (!matches(base, rva_165c4c0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57"
                 "\x41\x56\x41\x57\x48\x83\xec\x60") ||
        !matches(base, rva_16e1e40,
                 "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83"
                 "\xec\x60\x41\x8b\x18\x48\x8b\xf2")) {
        return false;
    }

    image = base;
    image_base = reinterpret_cast<std::uintptr_t>(base);

    const std::uintptr_t scope_hooks[2] = {rva_165c4c0, rva_16e1e40};
    void* scope_detours[2] = {
        reinterpret_cast<void*>(on_165c4c0),
        reinterpret_cast<void*>(on_16e1e40),
    };
    void** scope_origs[2] = {
        reinterpret_cast<void**>(&orig_165c4c0),
        reinterpret_cast<void**>(&orig_16e1e40),
    };
    for (std::size_t i = 0; i < 2; ++i) {
        if (MH_CreateHook(base + scope_hooks[i], scope_detours[i], scope_origs[i]) != MH_OK) {
            for (std::size_t j = 0; j < i; ++j) {
                MH_RemoveHook(base + scope_hooks[j]);
                *scope_origs[j] = nullptr;
            }
            return false;
        }
    }

    g_updateai_scope_installed = true;
    v3::astar_fast::set_updateai_epoch_fn(&active_updateai_epoch);
    return true;
}

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;

    // Verify all 23 Victoria 3 1.15.3 PE signatures + vtable slots before installing hooks.
    if (!matches(base, rva_cbe060,
                 "\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41"
                 "\x57\x48\x8d\x6c\x24\xe1\x48\x81\xec\xa8\x00\x00\x00\x4c\x8b\x42") ||
        !matches(base, rva_cbe4a0,
                 "\x48\x89\x5c\x24\x10\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41"
                 "\x55\x41\x56\x41\x57\x48\x81\xec") ||
        !matches(base, rva_cbebd0,
                 "\x85\xd2\x0f\x88\x3a\x02\x00\x00\x48\x89\x5c\x24\x08\x48\x89\x74"
                 "\x24\x18\x48\x89\x7c\x24\x20\x55") ||
        !matches(base, rva_site_cbcef0,
                 "\xdf\x48\x8d\x55\xc7\x49\x8b\xcd\xe8\x63\x11\x00\x00\x84\xc0\x0f") ||
        !matches(base, rva_site_cbd012,
                 "\xd7\x48\x8d\x55\xc7\x49\x8b\xcd\xe8\x41\x10\x00\x00\x84\xc0\x75") ||
        !matches(base, rva_cc14c0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c"
                 "\x89\x6c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xc0\x48\x81") ||
        !matches(base, rva_165c4c0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57"
                 "\x41\x56\x41\x57\x48\x83\xec\x60") ||
        !matches(base, rva_16e1e40,
                 "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83"
                 "\xec\x60\x41\x8b\x18\x48\x8b\xf2") ||
        !matches(base, rva_seg_push,
                 "\x48\x89\x5c\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\xfa") ||
        !matches(base, rva_seg_reverse,
                 "\x48\x3b\xca\x74\x4a\x48\x83\xea\x50\x48\x3b\xca\x74\x41\xc5\xfc") ||
        !matches(base, rva_pos_to_prov,
                 "\x40\x53\x56\x41\x54\x41\x55\x48\x83\xec\x38\x48\x8b\x05\x06\x91") ||
        !matches(base, rva_prov_to_node,
                 "\x4c\x89\x4c\x24\x20\x53\x56\x57\x41\x54\x41\x55\x48\x83\xec\x50") ||
        !matches(base, rva_map_slot,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57") ||
        !matches(base, rva_vt2_can_pass,
                 "\x40\x53\x55\x57\x48\x83\xec\x30\x80\xb9\xcc\x00\x00\x00\x01\x49") ||
        !matches(base, rva_vt1_max_cost,
                 "\x48\x8b\x41\x30\x48\x89\x02\x48\x8b\xc2\xc3\xcc\xcc\xcc\xcc\xcc") ||
        !matches(base, rva_15282b0,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57") ||
        !matches(base, rva_state_pass,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x56\x57\x41\x56\x48\x83") ||
        !matches(base, rva_state_get,
                 "\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0") ||
        !matches(base, rva_cbe105_site, "\x48\x8b\x15\xcc\x22\xf8\x04") ||
        !matches(base, rva_cbe12a_site, "\x48\x8b\x0d\x17\x20\xf8\x04") ||
        !matches(base, rva_cbe26d_site, "\x48\x8b\x15\x64\x21\xf8\x04") ||
        !matches(base, rva_cbe292_site, "\x48\x8b\x0d\xaf\x1e\xf8\x04") ||
        !matches(base, rva_cc1603_site, "\x48\x8b\x05\xce\xed\xf7\x04")) {
        return false;
    }
    const auto* vt = reinterpret_cast<void* const*>(base + rva_vtable_pathfinder);
    if (vt[1] != base + rva_vt1_max_cost || vt[2] != base + rva_vt2_can_pass) {
        return false;
    }

    const bool installed_scope_here = !g_updateai_scope_installed;
    if (!ensure_updateai_scope(base)) return false;

    image = base;
    image_base = reinterpret_cast<std::uintptr_t>(base);
    native_map_slot = reinterpret_cast<MapSlotFn>(base + rva_map_slot);
    native_pos_to_prov = reinterpret_cast<PosToProvFn>(base + rva_pos_to_prov);
    native_prov_to_node = reinterpret_cast<ProvToNodeFn>(base + rva_prov_to_node);
    native_pass = reinterpret_cast<PassFn>(base + rva_vt2_can_pass);
    native_state_pass = reinterpret_cast<StatePassFn>(base + rva_state_pass);
    native_state_get = reinterpret_cast<StateGetFn>(base + rva_state_get);
    native_seg_push = reinterpret_cast<SegPushFn>(base + rva_seg_push);
    native_reverse = reinterpret_cast<ReverseFn>(base + rva_seg_reverse);

    const std::uintptr_t hooks[2] = {rva_cbe060, rva_cc14c0};
    void* detours[2] = {
        reinterpret_cast<void*>(on_cbe060),
        reinterpret_cast<void*>(on_cc14c0),
    };
    void** origs[2] = {
        reinterpret_cast<void**>(&orig_cbe060),
        reinterpret_cast<void**>(&orig_cc14c0),
    };

    for (std::size_t i = 0; i < 2; ++i) {
        if (MH_CreateHook(base + hooks[i], detours[i], origs[i]) != MH_OK) {
            for (std::size_t j = 0; j < i; ++j) {
                MH_RemoveHook(base + hooks[j]);
                *origs[j] = nullptr;
            }
            if (installed_scope_here) {
                MH_RemoveHook(base + rva_165c4c0);
                MH_RemoveHook(base + rva_16e1e40);
                orig_165c4c0 = nullptr;
                orig_16e1e40 = nullptr;
                g_updateai_scope_installed = false;
                v3::astar_fast::set_updateai_epoch_fn(nullptr);
            }
            return false;
        }
    }

    // Enable persistent UpdateAI pass cache inside astar_fast when bit 58 is active.
    v3::astar_fast::enable_epoch_pass_cache(true);
    return true;
}

#ifdef V3_PROFILE
unsigned long long schedule_reuses() noexcept {
    return stat_pass_reuses.load(std::memory_order_relaxed);
}
#endif

void stats(unsigned long long* out) {
    if (!out) return;
    out[0] = stat_fast_cbe060.load(std::memory_order_relaxed);
    out[1] = stat_fb_cbe060.load(std::memory_order_relaxed);
    out[2] = stat_hits_cc14c0.load(std::memory_order_relaxed);
    out[3] = stat_misses_cc14c0.load(std::memory_order_relaxed);
}

} // namespace v3::supply_astar_fast
