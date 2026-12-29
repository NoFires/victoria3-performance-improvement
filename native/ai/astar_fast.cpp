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
#include "../scheduling/features.hpp"
#include "../scheduling/session_reset.hpp"
#include "../diag/mp_gui_diag.hpp"
#include "astar_fast.hpp"

namespace v3::astar_fast {
namespace {
using AstarFn = bool (WINAPI*)(unsigned char*, unsigned char*);
using MapSlotFn = const void* const* (WINAPI*)();
using PosToProvFn = void (WINAPI*)(const void*, uint16_t*, const unsigned char*);
using ProvToNodeFn = const unsigned char* (WINAPI*)(const void*, uint16_t, const unsigned char*, const void*);
using PassFn = bool (WINAPI*)(unsigned char*, const unsigned char*, const unsigned char*);
using StatePassFn = bool (WINAPI*)(const void*, const void*, const void*, const void*);
using StateGetFn = const void* (WINAPI*)(const uint32_t*);
using SegPushFn = void (WINAPI*)(unsigned char*, const Seg80*);
using ReverseFn = void (WINAPI*)(Seg80*, Seg80*);
using IsValidFn = bool (WINAPI*)(const void*);

AstarFn orig_astar = nullptr;
MapSlotFn native_map_slot = nullptr;
PosToProvFn native_pos_to_prov = nullptr;
ProvToNodeFn native_prov_to_node = nullptr;
PassFn native_pass = nullptr;
StatePassFn native_state_pass = nullptr;
StateGetFn native_state_get = nullptr;
SegPushFn native_seg_push = nullptr;
ReverseFn native_reverse = nullptr;
unsigned char* image = nullptr;
std::atomic<unsigned long long> astar_fast_hits{};
std::atomic<unsigned long long> astar_fallbacks{};
std::atomic<EpochQueryFn> g_updateai_epoch_fn{nullptr};
std::atomic<bool> g_epoch_pass_cache_enabled{false};

template<class T>
inline T load(const void* p) noexcept {
    T v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template<class T>
inline void store(void* p, T v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

template<size_t N>
bool matches(const unsigned char* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline bool call_is_valid(const unsigned char* country) noexcept {
    const unsigned char* sub = country + 0x10;
    const auto* vt = load<void* const*>(sub);
    return reinterpret_cast<IsValidFn>(vt[1])(sub);
}

inline int32_t node_index(const unsigned char* n, int32_t land_count) noexcept {
    int32_t idx = load<int32_t>(n);
    const auto* meta = load<const unsigned char*>(n + 8);
    if ((load<uint8_t>(meta + 4) & 0x7fu) == 0) idx += land_count;
    return idx;
}

inline const unsigned char* edge_other(const unsigned char* edge,
                                       const unsigned char* cur) noexcept {
    const auto* a = load<const unsigned char*>(edge + 0x10);
    if (a == cur) return load<const unsigned char*>(edge + 0x18);
    const auto* b = load<const unsigned char*>(edge + 0x18);
    return (b == cur) ? a : nullptr;
}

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

thread_local StatePassCache* tl_cache = nullptr;
static_assert(std::is_trivially_destructible_v<decltype(tl_cache)>);
thread_local std::vector<Node40> tl_heap{};
thread_local std::vector<uint32_t> tl_mark{};
thread_local std::vector<int64_t> tl_g_score{};
thread_local std::vector<const unsigned char*> tl_came_from{};
thread_local uint32_t tl_search_gen = 0;
thread_local bool tl_in_astar = false;

struct ReentryGuard {
    ReentryGuard() noexcept { tl_in_astar = true; }
    ~ReentryGuard() noexcept { tl_in_astar = false; }
};

bool WINAPI on_astar(unsigned char* self, unsigned char* query) {
    const auto role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    if (role > 2) {
        mp_gui_diag::on_mp_astar_bypass();
        return orig_astar(self, query);
    }
    const uintptr_t base_addr = reinterpret_cast<uintptr_t>(image);
    const uintptr_t ret_rva = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - base_addr;
    if (tl_in_astar || ret_rva != 0xCC1743u || !self || !query ||
        load<uintptr_t>(self) != base_addr + 0x478FEF0u) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }
    ReentryGuard guard;
    thread_local uint64_t seen = 1;
    if (session_reset::changed(seen)) {
        if (tl_cache) tl_cache->reset();
        tl_heap.clear();
        tl_heap.shrink_to_fit();
        tl_mark.clear();
        tl_mark.shrink_to_fit();
        tl_g_score.clear();
        tl_g_score.shrink_to_fit();
        tl_came_from.clear();
        tl_came_from.shrink_to_fit();
    }

    const auto* self_8 = load<const unsigned char*>(self + 8);
    const auto* graph = load<const unsigned char*>(self + 0x10);
    const auto* self_98 = load<const unsigned char*>(self + 0x98);
    const auto* obj_a8 = load<const unsigned char*>(self + 0xa8);
    const auto* cache_map = load<const unsigned char*>(self + 0xc0);
    if (!self_8 || !graph || !self_98 || !obj_a8 || !cache_map) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }

    const int32_t land_count = load<int32_t>(graph + 0x1c);
    const int32_t sea_count = load<int32_t>(graph + 0x4c);
    const int32_t total = land_count + sea_count;
    if (land_count < 0 || sea_count < 0 || total <= 0) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }

    if (load<int32_t>(image + 0x54658c8) == 0) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }
    const auto* app = load<const unsigned char*>(image + 0x5c70d70);
    if (!app) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }
    const auto* logic = load<const unsigned char*>(app + 0x608);
    if (!logic) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }
    const auto* prov_data = load<const unsigned char* const*>(logic + 0xb0);
    const int32_t prov_count = load<int32_t>(logic + 0xbc);
    const auto* null_prov = load<const unsigned char*>(image + 0x5c3f180);
    if (!prov_data || prov_count <= 0 || !null_prov) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }

    const auto* world = load<const unsigned char*>(obj_a8 + 0x120);
    const auto* def_country = load<const unsigned char*>(image + 0x5ca8f60);
    if (!world || !def_country) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }

    const unsigned char* start = load<const unsigned char*>(query + 0x18);
    const void* map_mgr = nullptr;
    if (!start && load<uint8_t>(query + 0x10) != 0) {
        const void* const* slot = native_map_slot();
        map_mgr = slot ? *slot : nullptr;
        if (!map_mgr) {
            astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
            return orig_astar(self, query);
        }
        uint16_t prov_id = 0xffffu;
        native_pos_to_prov(map_mgr, &prov_id, query);
        if (prov_id != 0xffffu) start = native_prov_to_node(self_8, prov_id, query, graph);
    }
    const unsigned char* goal = load<const unsigned char*>(query + 0x38);
    if (!goal && load<uint8_t>(query + 0x30) != 0) {
        if (!map_mgr) {
            const void* const* slot = native_map_slot();
            map_mgr = slot ? *slot : nullptr;
            if (!map_mgr) {
                astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
                return orig_astar(self, query);
            }
        }
        uint16_t prov_id = 0xffffu;
        native_pos_to_prov(map_mgr, &prov_id, query + 0x20);
        if (prov_id != 0xffffu) goal = native_prov_to_node(self_8, prov_id, query + 0x20, graph);
    }
    if (!start || !goal) {
        astar_fast_hits.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (start == goal) {
        astar_fast_hits.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    const unsigned char* war_mgr = world + 0x2088;
    const auto* land_country = (load<uint8_t>(self + 0xcc) == 1)
        ? def_country
        : load<const unsigned char*>(self + 0xb8);
    const auto* sea_country = ((load<uint8_t>(self_98 + 0xf8) & 1u) != 0)
        ? def_country
        : land_country;
    if (!land_country || !sea_country) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }

    const auto* start_meta = load<const unsigned char*>(start + 8);
    const auto* goal_meta = load<const unsigned char*>(goal + 8);
    if (!start_meta || !goal_meta) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }

    const bool land_valid = call_is_valid(land_country);
    const bool sea_valid = (sea_country == land_country) ? land_valid : call_is_valid(sea_country);
    const bool same_country = (sea_country == land_country);

    // O(1) generation-stamped scratch arrays replace native CBEA40 alloc + memset.
    if (tl_mark.size() < static_cast<size_t>(total)) {
        tl_mark.assign(static_cast<size_t>(total), 0u);
        tl_g_score.resize(static_cast<size_t>(total));
        tl_came_from.resize(static_cast<size_t>(total));
        tl_search_gen = 0u;
    }
    tl_search_gen += 2u;
    if (tl_search_gen == 0u || tl_search_gen >= 0xfffffffcu) {
        std::fill(tl_mark.begin(), tl_mark.end(), 0u);
        tl_search_gen = 2u;
    }
    const uint32_t open_mark = tl_search_gen;
    const uint32_t closed_mark = tl_search_gen + 1u;

    const int64_t max_cost = load<int64_t>(self + 0x30);
    const int64_t land_mult = load<int64_t>(image + 0x5c40610);
    const bool wrap = load<uint8_t>(self_8 + 0x10) != 0;
    const int32_t half_w = load<int32_t>(self + 0x20);
    const int32_t full_w = load<int32_t>(self + 0x18);
    const int64_t half_w_scaled = static_cast<int64_t>(half_w) * 100000LL;
    const int64_t neg_half_w_scaled = static_cast<int64_t>(-half_w) * 100000LL;
    const int64_t full_w_scaled = static_cast<int64_t>(full_w) * 100000LL;

    const int64_t goal_x = load<int64_t>(goal_meta + 0x10);
    const int64_t goal_y = load<int64_t>(goal_meta + 0x18);
    const int32_t start_region = load<int32_t>(start + 0x10);
    const int32_t goal_region = load<int32_t>(goal + 0x10);
    const bool both_land = ((load<uint8_t>(start_meta + 4) & 0x7fu) != 0) &&
                           ((load<uint8_t>(goal_meta + 4) & 0x7fu) != 0);

    const uint64_t ai_epoch =
        g_epoch_pass_cache_enabled.load(std::memory_order_acquire) ? current_updateai_epoch() : 0ULL;
    EpochStatePassCache* ep_cache = (ai_epoch != 0ULL) ? alloc_tls_once<EpochStatePassCache>() : nullptr;
    if (ep_cache) {
        thread_local uint64_t ep_seen = 1;
        if (session_reset::changed(ep_seen)) {
            for (auto& entry : ep_cache->entries) entry.epoch = 0;
        }
    }
    StatePassCache* local_cache = nullptr;
    if (!ep_cache) {
        if (!tl_cache) {
            tl_cache = alloc_tls_once<StatePassCache, true>();
        } else {
            tl_cache->reset();
        }
        local_cache = tl_cache;
    }
    if (tl_heap.capacity() < 1024) tl_heap.reserve(1024);
    tl_heap.clear();

    const auto prov_state_id = [&](uint16_t prov_id) noexcept -> uint32_t {
        const unsigned char* prov = (static_cast<int32_t>(prov_id) < prov_count)
            ? prov_data[prov_id]
            : null_prov;
        return load<uint32_t>(prov + 0x18);
    };

    const auto state_pass = [&](uint32_t state_id, bool is_sea) noexcept -> bool {
        const uint8_t sea_key = same_country ? 0u : (is_sea ? 1u : 0u);
        bool cached = false;
        if (ep_cache) {
            if (ep_cache->lookup(ai_epoch, land_country, sea_country, state_id, sea_key, cached))
                return cached;
        } else if (local_cache && local_cache->lookup(state_id, sea_key, cached)) {
            return cached;
        }
        const void* st = native_state_get(&state_id);
        const bool res = native_state_pass(cache_map, war_mgr, is_sea ? sea_country : land_country, st);
        if (ep_cache) {
            ep_cache->insert(ai_epoch, land_country, sea_country, state_id, sea_key, res);
        } else if (local_cache) {
            local_cache->insert(state_id, sea_key, res);
        }
        return res;
    };

    const auto can_pass_fast = [&](const unsigned char* edge,
                                   const unsigned char* nbr,
                                   uint8_t edge_type) noexcept -> bool {
        if (edge_type == 1 || edge_type == 2) {
            if (!sea_valid) return true;
            return state_pass(prov_state_id(load<uint16_t>(nbr + 6)), true);
        }
        if (edge_type == 8 || edge_type == 4) {
            return native_pass(self, edge, nbr);
        }
        if (edge_type == 0) return false;
        const auto* nbr_meta = load<const unsigned char*>(nbr + 8);
        const uint16_t nbr_flags = load<uint16_t>(nbr_meta + 4);
        if (edge_type == 6 && (nbr_flags & 0x200u) == 0) {
            if (land_valid && !state_pass(prov_state_id(load<uint16_t>(nbr + 6)), false))
                return false;
        }
        if ((nbr_flags & 0x200u) != 0) {
            if (land_valid) return state_pass(prov_state_id(load<uint16_t>(nbr_meta + 0xe)), false);
        }
        return true;
    };

    const int32_t start_id = node_index(start, land_count);
    if (start_id < 0 || start_id >= total) {
        astar_fallbacks.fetch_add(1, std::memory_order_relaxed);
        return orig_astar(self, query);
    }
    tl_g_score[start_id] = 0;
    tl_came_from[start_id] = nullptr;
    const int64_t h0 = heuristic_exact(load<int64_t>(start_meta + 0x10),
                                       load<int64_t>(start_meta + 0x18),
                                       goal_x, goal_y, wrap,
                                       half_w_scaled, neg_half_w_scaled, full_w_scaled);
    heap_push(tl_heap, Node40{start_id, 0, start, 0, h0, 0, {}});

    while (!tl_heap.empty()) {
        const Node40 cur = heap_pop(tl_heap);
        if (cur.g > max_cost) {
            astar_fast_hits.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (tl_mark[cur.id] == closed_mark) continue;
        if (cur.node == goal) {
            const int64_t init_count = load<int32_t>(query + 0x4c);
            const unsigned char* walk = goal;
            while (walk != start) {
                const int32_t wid = node_index(walk, land_count);
                const unsigned char* e = tl_came_from[wid];
                if (!e) break;
                const unsigned char* prev = edge_other(e, walk);
                if (!prev) break;
                const auto* prev_meta = load<const unsigned char*>(prev + 8);
                const auto* walk_meta = load<const unsigned char*>(walk + 8);
                const auto* edge_meta = load<const unsigned char*>(e + 8);
                Seg80 seg{};
                std::memcpy(seg.from_pos, prev_meta + 0x10, 16);
                std::memcpy(seg.to_pos, walk_meta + 0x10, 16);
                seg.from_prov = load<uint16_t>(prev + 6);
                seg.to_prov = load<uint16_t>(walk + 6);
                seg.edge_meta_dist = load<int64_t>(edge_meta + 0x18);
                seg.edge_cost = load<int64_t>(e + 0x20);
                seg.from_node = prev;
                seg.to_node = walk;
                seg.edge = e;
                store<int64_t>(query + 0x60, load<int64_t>(query + 0x60) + seg.edge_meta_dist);
                store<int64_t>(query + 0x58, load<int64_t>(query + 0x58) + seg.edge_cost);
                native_seg_push(query + 0x40, &seg);
                walk = prev;
            }
            const int64_t final_count = load<int32_t>(query + 0x4c);
            auto* arr = load<Seg80*>(query + 0x40);
            native_reverse(arr + init_count, arr + final_count);

            store<const unsigned char*>(query + 0x18, start);
            std::memcpy(query + 0x00, start_meta + 0x10, 16);
            if (query[0x10] == 0) query[0x10] = 1;
            store<const unsigned char*>(query + 0x38, goal);
            std::memcpy(query + 0x20, goal_meta + 0x10, 16);
            if (query[0x30] == 0) query[0x30] = 1;
            astar_fast_hits.fetch_add(1, std::memory_order_relaxed);
            return true;
        }

        tl_mark[cur.id] = closed_mark;
        store<int32_t>(self + 0x28, load<int32_t>(self + 0x28) + 1);

        const auto* const* edges = load<const unsigned char* const*>(cur.node + 0x18);
        const int32_t edge_count = load<int32_t>(cur.node + 0x24);
        for (int32_t i = 0; i < edge_count; ++i) {
            const unsigned char* edge = edges[i];
            const unsigned char* nbr = edge_other(edge, cur.node);
            if (!nbr) continue;
            const auto* edge_meta = load<const unsigned char*>(edge + 8);
            const uint8_t edge_type = load<uint8_t>(edge_meta + 4);
            const bool is_sea_edge = (edge_type == 1 || edge_type == 2 || edge_type == 8);
            if (is_sea_edge && goal_region != -1 && load<int32_t>(edge + 0x34) == 0 &&
                load<int32_t>(cur.node + 0x10) != start_region &&
                load<int32_t>(nbr + 0x10) != goal_region) {
                continue;
            }
            const int32_t nbr_id = node_index(nbr, land_count);
            if (nbr_id < 0 || nbr_id >= total) continue;
            if (tl_mark[nbr_id] == closed_mark) continue;

            const int64_t edge_cost = load<int64_t>(edge + 0x20);
            const int64_t step = is_sea_edge ? edge_cost : mul_div_100000_exact(edge_cost, land_mult);
            const int64_t new_g = cur.g + step;
            if (tl_mark[nbr_id] == open_mark && tl_g_score[nbr_id] <= new_g) continue;
            if (!can_pass_fast(edge, nbr, edge_type)) continue;

            tl_mark[nbr_id] = open_mark;
            tl_g_score[nbr_id] = new_g;
            tl_came_from[nbr_id] = edge;
            const auto* nbr_meta = load<const unsigned char*>(nbr + 8);
            const int64_t h = heuristic_exact(load<int64_t>(nbr_meta + 0x10),
                                              load<int64_t>(nbr_meta + 0x18),
                                              goal_x, goal_y, wrap,
                                              half_w_scaled, neg_half_w_scaled, full_w_scaled);
            const uint8_t next_flag = (both_land && (cur.flag == 1 || edge_type == 6)) ? 1u : 0u;
            heap_push(tl_heap, Node40{nbr_id, 0, nbr, new_g, new_g + h, next_flag, {}});
        }
    }
    astar_fast_hits.fetch_add(1, std::memory_order_relaxed);
    return false;
}
} // namespace

bool prepare(unsigned char* base, uint64_t mode) {
    if (!(mode & feature::astar_fast)) return true;
    image = base;
    if (!matches(base, 0xCBEE30, "\x48\x89\x54\x24\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xe1\x48\x81") ||
        !matches(base, 0xCC173E, "\xe8\xed\xd6\xff\xff\x0f\xb6\xd8") ||
        !matches(base, 0xCC159C, "\x48\x8d\x05\x4d\xe9\xac\x03\x48\x89\x44\x24\x70") ||
        !matches(base, 0x7DE3F0, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57") ||
        !matches(base, 0x18E72C0, "\x40\x53\x56\x41\x54\x41\x55\x48\x83\xec\x38\x48\x8b\x05\x06\x91") ||
        !matches(base, 0xCBB720, "\x4c\x89\x4c\x24\x20\x53\x56\x57\x41\x54\x41\x55\x48\x83\xec\x50") ||
        !matches(base, 0x1528450, "\x40\x53\x55\x57\x48\x83\xec\x30\x80\xb9\xcc\x00\x00\x00\x01") ||
        !matches(base, 0x15282B0, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57") ||
        !matches(base, 0xCC1A00, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x56\x57\x41\x56\x48\x83") ||
        !matches(base, 0x735760, "\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0") ||
        !matches(base, 0xCEAC20, "\x48\x89\x5c\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\xfa") ||
        !matches(base, 0xCE41B0, "\x48\x3b\xca\x74\x4a\x48\x83\xea\x50\x48\x3b\xca\x74\x41") ||
        !matches(base, 0xCBF1D1, "\x4c\x8b\x0d\x38\x14\xf8\x04")) {
        return false;
    }
    const auto* vt = reinterpret_cast<void* const*>(base + 0x478FEF0);
    if (vt[1] != base + 0xCB4DA0 || vt[2] != base + 0x1528450) return false;

    native_map_slot = reinterpret_cast<MapSlotFn>(base + 0x7DE3F0);
    native_pos_to_prov = reinterpret_cast<PosToProvFn>(base + 0x18E72C0);
    native_prov_to_node = reinterpret_cast<ProvToNodeFn>(base + 0xCBB720);
    native_pass = reinterpret_cast<PassFn>(base + 0x1528450);
    native_state_pass = reinterpret_cast<StatePassFn>(base + 0xCC1A00);
    native_state_get = reinterpret_cast<StateGetFn>(base + 0x735760);
    native_seg_push = reinterpret_cast<SegPushFn>(base + 0xCEAC20);
    native_reverse = reinterpret_cast<ReverseFn>(base + 0xCE41B0);

    return MH_CreateHook(base + 0xCBEE30, reinterpret_cast<void*>(on_astar),
                         reinterpret_cast<void**>(&orig_astar)) == MH_OK;
}

void stats(unsigned long long* out) {
    out[0] = astar_fast_hits.load(std::memory_order_relaxed);
    out[1] = astar_fallbacks.load(std::memory_order_relaxed);
}

void set_updateai_epoch_fn(EpochQueryFn fn) noexcept {
    g_updateai_epoch_fn.store(fn, std::memory_order_release);
}

void enable_epoch_pass_cache(bool enabled) noexcept {
    g_epoch_pass_cache_enabled.store(enabled, std::memory_order_release);
}

uint64_t current_updateai_epoch() noexcept {
    const EpochQueryFn fn = g_updateai_epoch_fn.load(std::memory_order_acquire);
    return fn ? fn() : 0ULL;
}

EpochStatePassCache* tls_epoch_pass_cache() noexcept {
    thread_local EpochStatePassCache* tl_epoch_cache = nullptr;
    thread_local uint64_t seen = 1;
    if (!tl_epoch_cache) {
        tl_epoch_cache = alloc_tls_once<EpochStatePassCache>();
        if (!tl_epoch_cache) return nullptr;
    }
    if (session_reset::changed(seen)) {
        for (auto& entry : tl_epoch_cache->entries) entry.epoch = 0;
    }
    return tl_epoch_cache;
}

} // namespace v3::astar_fast
