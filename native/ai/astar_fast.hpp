#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

namespace v3::astar_fast {

struct Node40 {
    int32_t id;
    uint32_t pad0;
    const unsigned char* node;
    int64_t g;
    int64_t f;
    uint8_t flag;
    uint8_t pad1[7];
};
static_assert(sizeof(Node40) == 40);

struct Seg80 {
    int64_t from_pos[2];
    int64_t to_pos[2];
    uint16_t from_prov;
    uint16_t to_prov;
    uint32_t pad;
    int64_t edge_meta_dist;
    int64_t edge_cost;
    const unsigned char* from_node;
    const unsigned char* to_node;
    const unsigned char* edge;
};
static_assert(sizeof(Seg80) == 80);

// Exact native priority order matching 0xCEE370 & 0xCEAAE0 / 0xD02DC0.
// Returns true iff `a` has strictly lower priority (worse) than `b`.
inline bool node_worse(const Node40& a, const Node40& b) noexcept {
    if (a.flag != b.flag) return a.flag == 1;
    if (a.f != b.f) return a.f > b.f;
    return a.id > b.id;
}

[[nodiscard]] inline bool heap_push(std::vector<Node40>& h, const Node40& v) noexcept {
    size_t idx = h.size();
    try {
        h.push_back(v);
    } catch (const std::bad_alloc&) {
        return false;
    }
    while (idx > 0) {
        const size_t parent = (idx - 1) >> 1;
        if (!node_worse(h[parent], v)) break;
        h[idx] = h[parent];
        idx = parent;
    }
    h[idx] = v;
    return true;
}

struct SearchScratch {
    std::vector<Node40> heap;
    std::vector<uint32_t> mark;
    std::vector<int64_t> g_score;
    std::vector<const unsigned char*> came_from;
    uint32_t generation = 0;

    bool begin(size_t count, const Node40& start) noexcept {
        if (start.id < 0 || static_cast<size_t>(start.id) >= count) return false;
        try {
            if (mark.size() < count) {
                mark.assign(count, 0u);
                g_score.assign(count, 0);
                came_from.assign(count, nullptr);
                generation = 0;
            }
            heap.clear();
            heap.reserve(1024);
            heap.push_back(start);
        } catch (const std::bad_alloc&) {
            // Never let a partially grown mark table certify shorter score or edge arrays.
            *this = {};
            return false;
        }
        generation += 2u;
        if (generation == 0u || generation >= 0xfffffffcu) {
            std::fill(mark.begin(), mark.end(), 0u);
            generation = 2u;
        }
        g_score[start.id] = 0;
        came_from[start.id] = nullptr;
        return true;
    }
};

// Matches MSVC _Pop_heap_hole_by_index: sift-down picks right child on ties.
inline Node40 heap_pop(std::vector<Node40>& h) noexcept {
    const Node40 top = h[0];
    const Node40 val = h.back();
    h.pop_back();
    const size_t bottom = h.size();
    if (bottom > 0) {
        size_t hole = 0;
        const size_t max_hole = (bottom - 1) >> 1;
        while (hole < max_hole) {
            size_t child = (hole << 1) + 2;
            if (node_worse(h[child], h[child - 1])) --child;
            h[hole] = h[child];
            hole = child;
        }
        if ((bottom & 1) == 0 && hole == max_hole) {
            h[hole] = h[bottom - 1];
            hole = bottom - 1;
        }
        while (hole > 0) {
            const size_t parent = (hole - 1) >> 1;
            if (!node_worse(h[parent], val)) break;
            h[hole] = h[parent];
            hole = parent;
        }
        h[hole] = val;
    }
    return top;
}

// Exact fixed-point multiply/divide by 100000 matching 0xCBF1C8..0xCBF26D.
inline int64_t mul_div_100000_exact(int64_t a, int64_t b) noexcept {
    constexpr uint64_t kBias = 0xB504F333ULL;
    constexpr uint64_t kSpan = 0x16A09E666ULL;
    if (static_cast<uint64_t>(a) + kBias <= kSpan &&
        static_cast<uint64_t>(b) + kBias <= kSpan) {
        return (a * b) / 100000LL;
    }
    const int64_t hi = (a >= b) ? a : b;
    const int64_t lo = (a >= b) ? b : a;
    const int64_t q = hi / 100000LL;
    const int64_t rem = hi - q * 100000LL;
    return q * lo + (rem * lo) / 100000LL;
}

// Exact integer sqrt matching 0x3E5F330 for all n >= 0 (and returning n for n <= 1).
inline int64_t isqrt_exact(int64_t n) noexcept {
    if (n <= 1) return n;
    const uint64_t u = static_cast<uint64_t>(n);
    if (u < (1ULL << 62)) {
        uint64_t r = static_cast<uint64_t>(std::sqrt(static_cast<double>(u)));
        while ((r + 1) * (r + 1) <= u) ++r;
        while (r * r > u) --r;
        return static_cast<int64_t>(r);
    }
    const int shift = (64 - std::countl_zero(u) + 1) >> 1;
    uint64_t x = 1ULL << shift;
    for (;;) {
        const uint64_t nx = (x + u / x) >> 1;
        if (nx >= x) return static_cast<int64_t>(x);
        x = nx;
    }
}

// Exact heuristic matching 0xCBF2C2..0xCBF33D and 0xCBF5E0..0xCBF67C.
inline int64_t heuristic_exact(int64_t nx, int64_t ny, int64_t gx, int64_t gy,
                               bool wrap, int64_t half_w_scaled,
                               int64_t neg_half_w_scaled, int64_t full_w_scaled) noexcept {
    const int64_t dx = nx - gx;
    const int64_t dy = ny - gy;
    int64_t wdx = dx;
    if (wrap) {
        if (dx > half_w_scaled) wdx = full_w_scaled - dx;
        else if (dx < neg_half_w_scaled) wdx = full_w_scaled + dx;
    }
    const int64_t sq = dy * dy + wdx * wdx;
    const int64_t root = (sq <= 1) ? sq : isqrt_exact(sq);
    // Matches `movsxd rdi, eax` at 0xCBF33D / `cdqe` at 0xCBF66F.
    return static_cast<int64_t>(static_cast<int32_t>(root));
}

// O(1)-reset per-search cache mapping (state_id, is_sea) -> passable bool.
struct StatePassCache {
    static constexpr uint32_t kSize = 2048;
    static constexpr uint32_t kMask = kSize - 1;
    static constexpr uint32_t kMaxProbe = 64;

    struct Entry {
        uint32_t gen;
        uint32_t state_id;
        uint8_t is_sea;
        uint8_t result;
        uint16_t pad;
    };

    Entry entries[kSize]{};
    uint32_t gen = 0;

    void reset() noexcept {
        if (++gen == 0) {
            std::memset(entries, 0, sizeof(entries));
            gen = 1;
        }
    }

    static uint32_t slot_hash(uint32_t state_id, uint8_t is_sea) noexcept {
        return ((state_id * 2654435761u) ^ (static_cast<uint32_t>(is_sea) * 1021u)) & kMask;
    }

    bool lookup(uint32_t state_id, uint8_t is_sea, bool& out) const noexcept {
        uint32_t idx = slot_hash(state_id, is_sea);
        for (uint32_t p = 0; p < kMaxProbe; ++p) {
            const Entry& e = entries[idx];
            if (e.gen != gen) return false;
            if (e.state_id == state_id && e.is_sea == is_sea) {
                out = e.result != 0;
                return true;
            }
            idx = (idx + 1u) & kMask;
        }
        return false;
    }

    void insert(uint32_t state_id, uint8_t is_sea, bool res) noexcept {
        uint32_t idx = slot_hash(state_id, is_sea);
        for (uint32_t p = 0; p < kMaxProbe; ++p) {
            Entry& e = entries[idx];
            if (e.gen != gen || (e.state_id == state_id && e.is_sea == is_sea)) {
                e.gen = gen;
                e.state_id = state_id;
                e.is_sea = is_sea;
                e.result = res ? 1u : 0u;
                return;
            }
            idx = (idx + 1u) & kMask;
        }
    }
};

// O(1) epoch-stamped persistent per-worker passability cache shared across 0x0cbee30 & 0x0cbe060
// during UpdateAI's read-only parallel phase (0x16e1e40).
// Keyed strictly on (epoch, land_country, sea_country, state_id, is_sea).
struct EpochStatePassCache {
    static constexpr uint32_t kSize = 16384;
    static constexpr uint32_t kMask = kSize - 1;
    static constexpr uint32_t kMaxProbe = 32;

    struct Entry {
        uint64_t epoch;
        const void* land_country;
        const void* sea_country;
        uint32_t state_id;
        uint8_t is_sea;
        uint8_t result;
        uint16_t pad;
    };

    Entry entries[kSize]{};

    static uint32_t slot_hash(const void* land_c, const void* sea_c,
                              uint32_t state_id, uint8_t is_sea) noexcept {
        uint64_t h = reinterpret_cast<uintptr_t>(land_c) * 0x9e3779b97f4a7c15ULL;
        h ^= reinterpret_cast<uintptr_t>(sea_c) * 0xbf58476d1ce4e5b9ULL;
        h ^= (static_cast<uint64_t>(state_id) << 1) | static_cast<uint64_t>(is_sea & 1u);
        h ^= h >> 30;
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27;
        return static_cast<uint32_t>(h) & kMask;
    }

    bool lookup(uint64_t epoch, const void* land_c, const void* sea_c,
                uint32_t state_id, uint8_t is_sea, bool& out) const noexcept {
        if (epoch == 0) return false;
        uint32_t idx = slot_hash(land_c, sea_c, state_id, is_sea);
        for (uint32_t p = 0; p < kMaxProbe; ++p) {
            const Entry& e = entries[idx];
            if (e.epoch != epoch) return false;
            if (e.land_country == land_c && e.sea_country == sea_c &&
                e.state_id == state_id && e.is_sea == is_sea) {
                out = e.result != 0;
                return true;
            }
            idx = (idx + 1u) & kMask;
        }
        return false;
    }

    void insert(uint64_t epoch, const void* land_c, const void* sea_c,
                uint32_t state_id, uint8_t is_sea, bool res) noexcept {
        if (epoch == 0) return;
        uint32_t idx = slot_hash(land_c, sea_c, state_id, is_sea);
        for (uint32_t p = 0; p < kMaxProbe; ++p) {
            Entry& e = entries[idx];
            if (e.epoch != epoch ||
                (e.land_country == land_c && e.sea_country == sea_c &&
                 e.state_id == state_id && e.is_sea == is_sea)) {
                e.epoch = epoch;
                e.land_country = land_c;
                e.sea_country = sea_c;
                e.state_id = state_id;
                e.is_sea = is_sea;
                e.result = res ? 1u : 0u;
                return;
            }
            idx = (idx + 1u) & kMask;
        }
    }
};

// Internal cross-TU hooks (registered by supply_astar_fast when bit 58 or bit 61 is enabled).
using EpochQueryFn = uint64_t (*)() noexcept;
void set_updateai_epoch_fn(EpochQueryFn fn) noexcept;
void enable_epoch_pass_cache(bool enabled) noexcept;
uint64_t current_updateai_epoch() noexcept;
EpochStatePassCache* tls_epoch_pass_cache() noexcept;

} // namespace v3::astar_fast
