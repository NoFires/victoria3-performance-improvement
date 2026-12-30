#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include "astar_fast.hpp"
#ifdef V3_PROFILE
#include "../scheduling/features.hpp"
#endif

namespace v3::supply_astar_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t rva_cbe060 = 0x0cbe060;
constexpr std::uintptr_t rva_cbe4a0 = 0x0cbe4a0;
constexpr std::uintptr_t rva_cbebd0 = 0x0cbebd0;
constexpr std::uintptr_t rva_site_cbcef0 = 0x0cbcef0;
constexpr std::uintptr_t rva_ret_cbcefd = 0x0cbcefd;
constexpr std::uintptr_t rva_site_cbd012 = 0x0cbd012;
constexpr std::uintptr_t rva_ret_cbd01f = 0x0cbd01f;
constexpr std::uintptr_t rva_site_cc144f = 0x0cc144f;
constexpr std::uintptr_t rva_ret_cc145d = 0x0cc145d;
constexpr std::uintptr_t rva_site_1558175 = 0x1558175;
constexpr std::uintptr_t rva_ret_1558183 = 0x1558183;

constexpr std::uintptr_t rva_cc14c0 = 0x0cc14c0;
constexpr std::uintptr_t rva_165c4c0 = 0x165c4c0;
constexpr std::uintptr_t rva_16e1e40 = 0x16e1e40;

constexpr std::uintptr_t rva_vtable_pathfinder = 0x478FEF0;
constexpr std::uintptr_t rva_vt1_max_cost = 0x0cb4da0;
constexpr std::uintptr_t rva_vt2_can_pass = 0x1528450;
constexpr std::uintptr_t rva_15282b0 = 0x15282b0;

constexpr std::uintptr_t rva_map_slot = 0x07de3f0;
constexpr std::uintptr_t rva_pos_to_prov = 0x18e72c0;
constexpr std::uintptr_t rva_prov_to_node = 0x0cbb720;
constexpr std::uintptr_t rva_state_pass = 0x0cc1a00;
constexpr std::uintptr_t rva_state_get = 0x0735760;
constexpr std::uintptr_t rva_seg_push = 0x0ceac20;
constexpr std::uintptr_t rva_seg_reverse = 0x0ce41b0;

constexpr std::uintptr_t rva_mp_flag = 0x5c9d578;
constexpr std::uintptr_t rva_db_init_flag = 0x54658c8;
constexpr std::uintptr_t rva_app_global = 0x5c70d70;
constexpr std::uintptr_t rva_null_prov = 0x5c3f180;
constexpr std::uintptr_t rva_def_country = 0x5ca8f60;
constexpr std::uintptr_t rva_prov_mgr = 0x5c403d8;      // 0xcbe105 / 0xcbe26d / 0xcc1603
constexpr std::uintptr_t rva_null_prov_vt = 0x5c40148;  // 0xcbe12a / 0xcbe292 / 0xcc162c

constexpr std::uintptr_t rva_cbe105_site = 0x0cbe105;
constexpr std::uintptr_t rva_cbe12a_site = 0x0cbe12a;
constexpr std::uintptr_t rva_cbe26d_site = 0x0cbe26d;
constexpr std::uintptr_t rva_cbe292_site = 0x0cbe292;
constexpr std::uintptr_t rva_cc1603_site = 0x0cc1603;

template<class T>
inline T load_u(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template<class T>
inline void store_u(void* p, const T& v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

inline bool is_cbe060_caller_ret(std::uintptr_t ret_rva) noexcept {
    return ret_rva == rva_ret_cbcefd || ret_rva == rva_ret_cbd01f ||
           ret_rva == rva_ret_cc145d || ret_rva == rva_ret_1558183;
}

#ifdef V3_PROFILE
inline std::int64_t ai_elapsed_us(std::int64_t begin, std::int64_t end, std::uint64_t frequency,
                                  std::uint64_t gen_before, std::uint64_t gen_after) noexcept {
    if (begin <= 0 || end < begin || !frequency || gen_before != gen_after) return -1;
    const long double us = static_cast<long double>(end - begin) * 1000000.0L / frequency;
    return us < 0x1p63L ? static_cast<std::int64_t>(us) : -1;
}

// The country pair and epoch are fixed for one search. Reuse only the probe index, never a result.
struct SearchPassProbe {
    using Cache = astar_fast::EpochStatePassCache;
    const std::uint64_t epoch;
    const void* const land;
    const void* const sea;
    std::atomic<unsigned long long>& total;
    const unsigned role;
    const bool enabled = !role && epoch && feature::combined_schedule();
    std::uint64_t last_key = UINT64_MAX;
    std::uint32_t first = 0;
    unsigned long long reused = 0;

    ~SearchPassProbe() {
        if (reused) total.fetch_add(reused, std::memory_order_relaxed);
    }

    bool lookup(const Cache& cache, std::uint32_t state, std::uint8_t sea_key, bool& out) noexcept {
        if (!enabled) return cache.lookup(epoch, land, sea, state, sea_key, out);
        const auto key = (static_cast<std::uint64_t>(state) << 8) | sea_key;
        const bool repeated = key == last_key;
        if (!repeated) {
            first = Cache::slot_hash(land, sea, state, sea_key);
            last_key = key;
        }
        const auto& entry = cache.entries[first];
        if (cache.current != epoch || entry.stamp != cache.stamp) return false;
        if (entry.land_country != land || entry.sea_country != sea ||
            entry.state_id != state || entry.is_sea != sea_key)
            return cache.lookup(epoch, land, sea, state, sea_key, out);
        reused += repeated;
        out = entry.result != 0;
        return true;
    }
};

unsigned long long schedule_reuses() noexcept;
#endif

inline const unsigned char* edge_other(const unsigned char* edge,
                                       const unsigned char* cur) noexcept {
    const auto* a = load_u<const unsigned char*>(edge + 0x10);
    if (a == cur) return load_u<const unsigned char*>(edge + 0x18);
    const auto* b = load_u<const unsigned char*>(edge + 0x18);
    return (b == cur) ? a : nullptr;
}

// Resolves port jump for 0x0cbe060 (0xcbe160..0xcbe1dc / 0xcbe2cb..0xcbe33b).
// When is_sea && node is land ((flags & 0x7f) != 0), scans incident edges for first edge_type == 6.
// Returns resolved node (or nullptr on mismatch/no port) and writes optional port edge to out_port.
inline const unsigned char* resolve_endpoint_node(const unsigned char* raw_node,
                                                  bool is_sea,
                                                  const unsigned char*& out_port) noexcept {
    out_port = nullptr;
    if (!raw_node) return nullptr;
    const auto* meta = load_u<const unsigned char*>(raw_node + 8);
    if (!meta) return nullptr;
    const std::uint32_t land_bits = load_u<std::uint16_t>(meta + 4) & 0x7fu;
    if (land_bits != 0u && is_sea) {
        const auto* const* edges = load_u<const unsigned char* const*>(raw_node + 0x18);
        const std::int32_t edge_count = load_u<std::int32_t>(raw_node + 0x24);
        if (!edges || edge_count <= 0) return nullptr;
        for (std::int32_t i = 0; i < edge_count; ++i) {
            const unsigned char* e = edges[i];
            const auto* em = load_u<const unsigned char*>(e + 8);
            if (load_u<std::uint8_t>(em + 4) == 6u) {
                out_port = e;
                return edge_other(e, raw_node);
            }
        }
        return nullptr;
    }
    const bool raw_is_sea = (land_bits == 0u);
    if (raw_is_sea != is_sea) return nullptr;
    return raw_node;
}

// Builds exact Seg80 matching 0xcbe370..0xcbe3e5 / 0xcbe408..0xcbe476 / 0xcbed5d..0xcbeda5.
inline v3::astar_fast::Seg80 make_seg80(const unsigned char* from_node,
                                        const unsigned char* to_node,
                                        const unsigned char* edge) noexcept {
    const auto* from_meta = load_u<const unsigned char*>(from_node + 8);
    const auto* to_meta = load_u<const unsigned char*>(to_node + 8);
    const auto* edge_meta = load_u<const unsigned char*>(edge + 8);
    v3::astar_fast::Seg80 seg{};
    std::memcpy(seg.from_pos, from_meta + 0x10, 16);
    std::memcpy(seg.to_pos, to_meta + 0x10, 16);
    seg.from_prov = load_u<std::uint16_t>(from_node + 6);
    seg.to_prov = load_u<std::uint16_t>(to_node + 6);
    seg.edge_meta_dist = load_u<std::int64_t>(edge_meta + 0x18);
    seg.edge_cost = load_u<std::int64_t>(edge + 0x20);
    seg.from_node = from_node;
    seg.to_node = to_node;
    seg.edge = edge;
    return seg;
}

// Strict live-field key for 0x0cc14c0 (0xcc15dd..0xcc160f): NO raw 32-byte padding!
struct SupplyRouteKey {
    const void* country = nullptr;
    std::uint64_t from_lo = 0;
    std::uint64_t from_hi = 0;
    std::uint64_t to_lo = 0;
    std::uint64_t to_hi = 0;
    std::uint16_t to_prov = 0;

    static SupplyRouteKey make(const void* country_ptr,
                               const unsigned char* from_ptr,
                               const unsigned char* to_ptr) noexcept {
        SupplyRouteKey k{};
        k.country = country_ptr;
        k.from_lo = load_u<std::uint64_t>(from_ptr);
        k.from_hi = load_u<std::uint64_t>(from_ptr + 8);
        k.to_lo = load_u<std::uint64_t>(to_ptr);
        k.to_hi = load_u<std::uint64_t>(to_ptr + 8);
        k.to_prov = load_u<std::uint16_t>(to_ptr + 0x10);
        return k;
    }

    bool equals(const SupplyRouteKey& o) const noexcept {
        return country == o.country && from_lo == o.from_lo && from_hi == o.from_hi &&
               to_lo == o.to_lo && to_hi == o.to_hi && to_prov == o.to_prov;
    }

    std::uint64_t hash() const noexcept {
        std::uint64_t h = reinterpret_cast<std::uintptr_t>(country) * 0x9e3779b97f4a7c15ULL;
        h ^= from_lo + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h ^= from_hi + 0xbf58476d1ce4e5b9ULL + (h << 6) + (h >> 2);
        h ^= to_lo + 0x94d049bb133111ebULL + (h << 6) + (h >> 2);
        h ^= to_hi + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h ^= static_cast<std::uint64_t>(to_prov) * 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 30;
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27;
        return h;
    }
};

// Precondition check for caching 0x0cc14c0 output struct (0x68 bytes).
inline bool is_clean_supply_route_out(const unsigned char* out) noexcept {
    if (!out) return false;
    return load_u<std::uint8_t>(out + 0x10) <= 1u &&
           load_u<const void*>(out + 0x18) == nullptr &&
           load_u<std::uint8_t>(out + 0x30) <= 1u &&
           load_u<const void*>(out + 0x38) == nullptr &&
           load_u<std::int32_t>(out + 0x4c) == 0 &&
           load_u<std::int64_t>(out + 0x58) == 0 &&
           load_u<std::int64_t>(out + 0x60) == 0;
}

// Replays ONLY live header fields of CSupplyRoute[0x00..0x3f], preserving caller padding bytes
// at [0x11..0x17] and [0x31..0x37].
inline void replay_supply_route_hdr(unsigned char* dst, const unsigned char* src) noexcept {
    std::memcpy(dst + 0x00, src + 0x00, 0x11); // from_pos[16] + from_has_pos[1]
    std::memcpy(dst + 0x18, src + 0x18, 0x19); // from_node[8] + to_pos[16] + to_has_pos[1]
    std::memcpy(dst + 0x38, src + 0x38, 0x08); // to_node[8]
}

// Route rows and segments grow in place. Keep the last two epoch sizes so
// alternating workloads do not free and reallocate pages on every update.
template<class T, std::size_t Limit, std::size_t Rows>
class RoutePages {
    static_assert(Limit % Rows == 0);
    std::unique_ptr<T[]> pages_[Limit / Rows];
    std::size_t count_ = 0, previous_ = 0;

    void trim(std::size_t keep) noexcept {
        while (count_ > keep) pages_[--count_].reset();
    }

public:
    bool ensure(std::size_t n) noexcept {
        if (n > Limit) return false;
        const auto old = count_;
        while (count_ * Rows < n) {
            pages_[count_].reset(new (std::nothrow) T[Rows]);
            if (!pages_[count_]) {
                trim(old);
                return false;
            }
            ++count_;
        }
        return true;
    }

    void finish(std::size_t used) noexcept {
        const auto n = (used + Rows - 1) / Rows;
        trim(std::max(n, previous_));
        previous_ = n;
    }

    T& operator[](std::size_t i) noexcept { return pages_[i / Rows][i % Rows]; }
    const T& operator[](std::size_t i) const noexcept { return pages_[i / Rows][i % Rows]; }
};

// Per-worker TLS open-addressed route cache.
class SupplyRouteCache {
public:
    static constexpr std::uint32_t kSlots = 4096;
    static constexpr std::uint32_t kMask = kSlots - 1;
    static constexpr std::uint32_t kMaxProbe = 32;
    static constexpr std::uint32_t kMaxEntries = 2048;
    static constexpr std::size_t kMaxArenaSegs = 65536;
    static constexpr std::size_t kSegmentPage = 256;
    static_assert(kSlots <= UINT16_MAX && kMaxEntries <= UINT16_MAX);

    struct Slot {
        SupplyRouteKey key{};
        std::uint16_t bucket = 0;
        bool found = false;
        unsigned char out_hdr[0x40]{};  // exact out[0x00..0x3f] written by 0x0cc14c0
        std::int64_t f58 = 0;
        std::int64_t f60 = 0;
        std::uint32_t seg_offset = 0;
        std::uint32_t seg_count = 0;
    };

    void begin_epoch(std::uint64_t epoch) noexcept {
        if (cur_epoch_ != epoch) {
            slots_.finish(entry_count_);
            seg_arena_.finish(seg_count_);
            cur_epoch_ = epoch;
            entry_count_ = 0;
            seg_count_ = 0;
        }
    }

    void reset_session() noexcept {
        // The session can change before UpdateAI advances its epoch.
        cur_epoch_ = 0;
        entry_count_ = seg_count_ = 0;
        slots_ = {};
        seg_arena_ = {};
    }

    const Slot* lookup(std::uint64_t epoch, const SupplyRouteKey& key) const noexcept {
        if (epoch == 0 || epoch != cur_epoch_) return nullptr;
        std::uint32_t idx = static_cast<std::uint32_t>(key.hash()) & kMask;
        for (std::uint32_t p = 0; p < kMaxProbe; ++p) {
            const Slot* s = slot_at(idx);
            if (!s) return nullptr;
            if (s->key.equals(key)) return s;
            idx = (idx + 1u) & kMask;
        }
        return nullptr;
    }

    bool insert(std::uint64_t epoch, const SupplyRouteKey& key, bool found,
                const unsigned char* out_hdr_64,
                const v3::astar_fast::Seg80* segs, std::uint32_t seg_count,
                std::int64_t f58, std::int64_t f60) noexcept {
        if (epoch == 0) return false;
        begin_epoch(epoch);
        if (entry_count_ >= kMaxEntries) return false;
        if (!found) seg_count = 0;
        if (seg_count > 0 && (!segs || seg_count > kMaxArenaSegs - seg_count_)) {
            return false;
        }
        std::uint32_t idx = static_cast<std::uint32_t>(key.hash()) & kMask;
        for (std::uint32_t p = 0; p < kMaxProbe; ++p) {
            const Slot* occupied = slot_at(idx);
            if (!occupied) {
                // Reserve both ranges before publishing a bucket or touching a segment.
                if (!slots_.ensure(entry_count_ + 1) || !seg_arena_.ensure(seg_count_ + seg_count))
                    return false;
                for (std::size_t i = 0; i < seg_count;) {
                    const auto pos = seg_count_ + i;
                    const auto n = std::min(seg_count - i, kSegmentPage - pos % kSegmentPage);
                    std::memcpy(&seg_arena_[pos], segs + i, n * sizeof(*segs));
                    i += n;
                }
                Slot& s = slots_[entry_count_];
                buckets_[idx] = static_cast<std::uint16_t>(entry_count_);
                s.bucket = static_cast<std::uint16_t>(idx);
                s.key = key;
                s.found = found;
                std::memcpy(s.out_hdr, out_hdr_64, 0x40);
                s.f58 = f58;
                s.f60 = f60;
                s.seg_offset = seg_count_;
                s.seg_count = seg_count;
                seg_count_ += seg_count;
                ++entry_count_;
                return true;
            }
            if (occupied->key.equals(key)) return false;
            idx = (idx + 1u) & kMask;
        }
        return false;
    }

    template<class Push>
    void replay(const Slot& hit, Push push) const {
        std::size_t pos = hit.seg_offset;
        const auto end = pos + hit.seg_count;
        while (pos < end) {
            const auto n = std::min(end - pos, kSegmentPage - pos % kSegmentPage);
            const auto* first = &seg_arena_[pos];
            for (std::size_t i = 0; i < n; ++i) push(first + i);
            pos += n;
        }
    }

    std::uint32_t entry_count() const noexcept { return entry_count_; }
    std::size_t arena_size() const noexcept { return seg_count_; }

private:
    // A stale bucket cannot match a row reused by a different bucket after an epoch reset.
    const Slot* slot_at(std::uint32_t idx) const noexcept {
        const auto row = buckets_[idx];
        return row < entry_count_ && slots_[row].bucket == idx ? &slots_[row] : nullptr;
    }

    std::uint64_t cur_epoch_ = 0;
    std::uint32_t entry_count_ = 0;
    std::uint32_t seg_count_ = 0;
    std::uint16_t buckets_[kSlots]{};
    RoutePages<Slot, kMaxEntries, 128> slots_;
    RoutePages<v3::astar_fast::Seg80, kMaxArenaSegs, kSegmentPage> seg_arena_;
};

// Runtime hook lifecycle (implemented in supply_astar_fast.cpp).
// Idempotently installs ONLY the UpdateAI epoch scope hooks (0x165c4c0, 0x16e1e40) and registers
// current_updateai_epoch() so bit 61 can share UpdateAI scope even when bit 58 is off.
bool ensure_updateai_scope(unsigned char* base);
bool prepare(unsigned char* base, bool enabled);
// Writes: out[0]=fast_cbe060, out[1]=fb_cbe060, out[2]=cache_hits_cc14c0, out[3]=cache_misses_cc14c0.
void stats(unsigned long long* out);

} // namespace v3::supply_astar_fast
