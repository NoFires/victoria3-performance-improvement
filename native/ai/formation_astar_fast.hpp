#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "astar_fast.hpp"

namespace v3::formation_astar_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaFindGoal = 0x0cbff00u;
constexpr std::uintptr_t kRvaSiteCc0f45 = 0x0cc0f45u;
constexpr std::uintptr_t kRvaSiteCc0f7b = 0x0cc0f7bu;
constexpr std::uintptr_t kRvaSiteCc11f6 = 0x0cc11f6u;
constexpr std::uintptr_t kRvaSiteCc0c74 = 0x0cc0c74u;
constexpr std::uintptr_t kRvaSiteCc0ca7 = 0x0cc0ca7u;

constexpr std::uintptr_t kRvaVtablePathfinder = 0x478FEF0u;
constexpr std::uintptr_t kRvaVt1MaxCost = 0x0cb4da0u;
constexpr std::uintptr_t kRvaVt2CanPass = 0x1528450u;
constexpr std::uintptr_t kRvaStatePass = 0x0cc1a00u;
constexpr std::uintptr_t kRvaStateGet = 0x0735760u;
constexpr std::uintptr_t kRvaSegPush = 0x0ceac20u;
constexpr std::uintptr_t kRvaSegReverse = 0x0ce41b0u;

constexpr std::uintptr_t kRvaMpFlag = 0x5c9d578u;
constexpr std::uintptr_t kRvaDbInitFlag = 0x54658c8u;
constexpr std::uintptr_t kRvaAppGlobal = 0x5c70d70u;
constexpr std::uintptr_t kRvaNullProv = 0x5c3f180u;
constexpr std::uintptr_t kRvaDefCountry = 0x5ca8f60u;

// Verified signatures for Victoria 3 1.15.3.
inline constexpr char kSigFindGoal[] =
    "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x53"
    "\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\x98\x00";
inline constexpr char kSigSiteCc0f45[] = "\xe8\xb6\xef\xff\xff\x48\x85\xc0\x75\x3f\x48\x8d\x85\x80\x00\x00";
inline constexpr char kSigSiteCc0f7b[] = "\xe8\x80\xef\xff\xff\x48\x85\xc0\x75\x09\x48\x8b\x1d\x7c\x80\xfe";
inline constexpr char kSigSiteCc11f6[] = "\xe8\x05\xed\xff\xff\x48\x85\xc0\x75\x09\x48\x8b\x1d\x01\x7e\xfe";
inline constexpr char kSigSiteCc0c74[] = "\xe8\x87\xf2\xff\xff\x48\x8b\xc8\x48\x85\xc0\x75\x33\x48\x8d\x85";
inline constexpr char kSigSiteCc0ca7[] = "\xe8\x54\xf2\xff\xff\x48\x8b\xc8\x48\x85\xc0\x74\x14\x0f\xb7\x41";
inline constexpr char kSigVt1MaxCost[] = "\x48\x8b\x41\x30\x48\x89\x02\x48\x8b\xc2\xc3\xcc\xcc\xcc\xcc\xcc";
inline constexpr char kSigVt2CanPass[] =
    "\x40\x53\x55\x57\x48\x83\xec\x30\x80\xb9\xcc\x00\x00\x00\x01\x49\x8b\xe8\x4c\x8b\x0d\xf7\x0a\x78";
inline constexpr char kSigStatePass[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x56\x57\x41\x56\x48\x83";
inline constexpr char kSigStateGet[] =
    "\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0";
inline constexpr char kSigSegPush[] =
    "\x48\x89\x5c\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\xfa";
inline constexpr char kSigSegReverse[] =
    "\x48\x3b\xca\x74\x4a\x48\x83\xea\x50\x48\x3b\xca\x74\x41\xc5\xfc";

template <typename T>
inline T load_u(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template <typename T>
inline void store_u(void* p, const T& v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline const unsigned char* edge_other(const unsigned char* edge,
                                       const unsigned char* cur) noexcept {
    const auto* a = load_u<const unsigned char*>(edge + 0x10u);
    if (a == cur) return load_u<const unsigned char*>(edge + 0x18u);
    const auto* b = load_u<const unsigned char*>(edge + 0x18u);
    return (b == cur) ? a : nullptr;
}

inline astar_fast::Seg80 make_seg80(const unsigned char* from_node,
                                    const unsigned char* to_node,
                                    const unsigned char* edge) noexcept {
    const auto* from_meta = load_u<const unsigned char*>(from_node + 8u);
    const auto* to_meta = load_u<const unsigned char*>(to_node + 8u);
    const auto* edge_meta = load_u<const unsigned char*>(edge + 8u);
    astar_fast::Seg80 seg{};
    std::memcpy(seg.from_pos, from_meta + 0x10u, 16u);
    std::memcpy(seg.to_pos, to_meta + 0x10u, 16u);
    seg.from_prov = load_u<std::uint16_t>(from_node + 6u);
    seg.to_prov = load_u<std::uint16_t>(to_node + 6u);
    seg.edge_meta_dist = load_u<std::int64_t>(edge_meta + 0x18u);
    seg.edge_cost = load_u<std::int64_t>(edge + 0x20u);
    seg.from_node = from_node;
    seg.to_node = to_node;
    seg.edge = edge;
    return seg;
}

enum class SearchStatus : std::uint8_t {
    ok = 0,
    fallback = 1,
};

// Pure testable Dijkstra core matching 0x0cbff00..0x0cc02f9 exactly.
// Reuses caller-supplied astar_fast::SearchScratch (zero additional TLS).
template <typename GoalPredFn, typename CanPassFn, typename SegPushFn, typename ReverseFn>
inline SearchStatus run_dijkstra(unsigned char* self,
                                 const unsigned char* start,
                                 unsigned char* out_query,
                                 std::uint8_t same_region_only,
                                 std::int32_t node_count,
                                 bool is_sea,
                                 std::int64_t max_cost,
                                 astar_fast::SearchScratch& scratch,
                                 GoalPredFn&& goal_pred,
                                 CanPassFn&& can_pass,
                                 SegPushFn&& seg_push,
                                 ReverseFn&& seg_reverse,
                                 const unsigned char*& out_goal) noexcept {
    using astar_fast::HeapNode;
    using astar_fast::heap_pop;
    using astar_fast::heap_push;

    out_goal = nullptr;
    const auto* start_meta = load_u<const unsigned char*>(start + 8u);
    if (!start_meta) return SearchStatus::fallback;
    const bool start_is_sea = (load_u<std::uint8_t>(start_meta + 4u) & 0x7fu) == 0u;
    if (start_is_sea != is_sea || node_count == 0) return SearchStatus::ok;
    if (node_count < 0) return SearchStatus::fallback;

    const std::int32_t start_id = load_u<std::int32_t>(start);
    const std::int32_t start_region = load_u<std::int32_t>(start + 0x10u);
    if (!scratch.begin(static_cast<std::size_t>(node_count), HeapNode{start_id, 0u, start, 0, 0})) {
        return SearchStatus::fallback;
    }

    const std::uint32_t open_mark = scratch.generation;
    const std::uint32_t closed_mark = open_mark + 1u;
    const std::int32_t initial_visited = load_u<std::int32_t>(self + 0x28u);
    // Matches 0xcbff71 -> 0xcbea40 -> 0xcbea57: reset visited count AFTER early exits.
    store_u<std::int32_t>(self + 0x28u, 0);

    while (!scratch.heap.empty()) {
        const HeapNode cur = heap_pop(scratch.heap);
        if (scratch.mark[cur.id] == closed_mark) continue;
        if (cur.g > max_cost) {
            return SearchStatus::ok;
        }

        scratch.mark[cur.id] = closed_mark;
        store_u<std::int32_t>(self + 0x28u, load_u<std::int32_t>(self + 0x28u) + 1);

        if (goal_pred(cur.node)) {
            if (out_query != nullptr) {
                store_u<const unsigned char*>(out_query + 0x18u, start);
                std::memcpy(out_query + 0x00u, start_meta + 0x10u, 16u);
                if (out_query[0x10u] == 0u) out_query[0x10u] = 1u;

                const auto* cur_meta = load_u<const unsigned char*>(cur.node + 8u);
                store_u<const unsigned char*>(out_query + 0x38u, cur.node);
                std::memcpy(out_query + 0x20u, cur_meta + 0x10u, 16u);
                if (out_query[0x30u] == 0u) out_query[0x30u] = 1u;

                const std::int32_t init_count = load_u<std::int32_t>(out_query + 0x4cu);
                const unsigned char* walk = cur.node;
                while (walk != start) {
                    const std::int32_t wid = load_u<std::int32_t>(walk);
                    const unsigned char* e = scratch.came_from[wid];
                    if (!e) break;
                    const unsigned char* prev = edge_other(e, walk);
                    if (!prev) break;
                    const astar_fast::Seg80 seg = make_seg80(prev, walk, e);
                    store_u<std::int64_t>(
                        out_query + 0x60u,
                        load_u<std::int64_t>(out_query + 0x60u) + seg.edge_meta_dist);
                    store_u<std::int64_t>(
                        out_query + 0x58u,
                        load_u<std::int64_t>(out_query + 0x58u) + seg.edge_cost);
                    seg_push(out_query + 0x40u, &seg);
                    walk = prev;
                }
                const std::int32_t final_count = load_u<std::int32_t>(out_query + 0x4cu);
                auto* arr = load_u<astar_fast::Seg80*>(out_query + 0x40u);
                if (arr && final_count > init_count) {
                    seg_reverse(arr + init_count, arr + final_count);
                }
            }
            out_goal = cur.node;
            return SearchStatus::ok;
        }

        const auto* const* edges = load_u<const unsigned char* const*>(cur.node + 0x18u);
        const std::int32_t edge_count = load_u<std::int32_t>(cur.node + 0x24u);
        for (std::int32_t i = 0; i < edge_count; ++i) {
            const unsigned char* edge = edges[i];
            const auto* edge_meta = load_u<const unsigned char*>(edge + 8u);
            const std::uint8_t edge_type = load_u<std::uint8_t>(edge_meta + 4u);
            if (edge_type == 6u) continue;
            if (!is_sea && load_u<std::int32_t>(edge + 0x34u) == 0 &&
                load_u<std::int32_t>(cur.node + 0x10u) != start_region) {
                continue;
            }
            const unsigned char* nbr = edge_other(edge, cur.node);
            if (!nbr) continue;
            if (!is_sea && same_region_only == 1u &&
                load_u<std::int32_t>(nbr + 0x10u) != start_region) {
                continue;
            }
            const std::int32_t nbr_id = load_u<std::int32_t>(nbr);
            if (nbr_id < 0 || nbr_id >= node_count) continue;
            if (scratch.mark[nbr_id] == closed_mark) continue;

            const std::int64_t new_g = cur.g + load_u<std::int64_t>(edge + 0x20u);
            if (scratch.mark[nbr_id] == open_mark && scratch.g_score[nbr_id] <= new_g) continue;
            if (!can_pass(edge, nbr, edge_type)) continue;

            scratch.mark[nbr_id] = open_mark;
            scratch.g_score[nbr_id] = new_g;
            scratch.came_from[nbr_id] = edge;
            if (!heap_push(scratch.heap, HeapNode{nbr_id, 0u, nbr, new_g, new_g})) {
                store_u<std::int32_t>(self + 0x28u, initial_visited);
                scratch = {};
                return SearchStatus::fallback;
            }
        }
    }
    return SearchStatus::ok;
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow,
                                  unsigned long long fast_hits,
                                  unsigned long long fallbacks,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches,
                                  unsigned mismatch_mask = 0u) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[formation_astar_fast] enabled=%u shadow=%u fast_hits=%llu fallbacks=%llu "
        "shadow_checked=%llu shadow_mismatches=%llu mismatch_mask=0x%x\n",
        enabled, shadow, fast_hits, fallbacks, shadow_checked, shadow_mismatches, mismatch_mask);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable);
#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap);
#endif

} // namespace v3::formation_astar_fast
