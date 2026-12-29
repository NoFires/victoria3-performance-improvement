#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#ifdef V3_PROFILE
#include <cstdio>
#endif
#include "../scheduling/session_reset.hpp"

namespace v3::queue_eval_fast {

constexpr std::uintptr_t kRetDda1c0Site = 0x08f7320u;    // call at 0x08f731b (5B)
constexpr std::uintptr_t kRet1867ba0Site = 0x08f7a48u;   // call at 0x08f7a43 (5B)
constexpr std::uintptr_t kRet8f78f0SiteA = 0x096e8bau;   // call at 0x096e8b5 (5B)
constexpr std::uintptr_t kRet8f78f0SiteB = 0x096ea8du;   // call at 0x096ea88 (5B)

// 0x08f72f4..0x08f7310 initializes only bits 0..39 of flags_r9 (i32 + u8); bits 40..63 are garbage.
constexpr std::uint64_t kFlags40Mask = 0x000000FFFFFFFFFFULL;
constexpr std::size_t kQueueEntryStride = 0x48u;
constexpr std::int64_t kFixedScale = 100000LL;

constexpr std::size_t kCountMapSlots = 16384;    // power of 2; max load 12288
constexpr std::size_t kCountMapMaxLoad = 12288;
constexpr std::size_t kMaxCachedOwners = 32;
constexpr std::size_t kMaxCachedSpans = 8192;
constexpr std::size_t kQueueMapSlots = 8192;     // power of 2; max load 6144
constexpr std::size_t kQueueMapMaxLoad = 6144;
constexpr std::size_t kMaxCachedQueues = 8;
constexpr std::size_t kForeignMapSlots = 8192;   // power of 2; max load 6144
constexpr std::size_t kForeignMapMaxLoad = 6144;
constexpr std::size_t kMaxCachedForeignBuckets = 256;
constexpr std::size_t kDdaMemoSlots = 4096;
constexpr std::size_t kF1867ba0MemoSlots = 4096;

template <typename T>
inline T load_pod(const void* p) noexcept {
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

template <typename T>
inline void store_pod(void* p, T value) noexcept {
    std::memcpy(p, &value, sizeof(value));
}

inline std::uint64_t mask_flags_40(std::uint64_t flags_r9) noexcept {
    return flags_r9 & kFlags40Mask;
}

inline std::size_t mix_u64x3(std::uint64_t a, std::uint64_t b, std::uint64_t c) noexcept {
    std::uint64_t h = a;
    h ^= b + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h ^= c + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31;
    return static_cast<std::size_t>(h);
}

inline std::size_t mix_u64x4(std::uint64_t a, std::uint64_t b,
                             std::uint64_t c, std::uint64_t d) noexcept {
    std::uint64_t h = a;
    h ^= b + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h ^= c + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h ^= d + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31;
    return static_cast<std::size_t>(h);
}

// Exact 32-bit FNV-1a over 4 little-endian bytes of key (0x0964a4d..0x0964a8c).
inline std::uint32_t fnv1a_u32_le(std::uint32_t v) noexcept {
    std::uint32_t h = 0x811c9dc5u;
    h = (h ^ (v & 0xffu)) * 0x01000193u;
    h = (h ^ ((v >> 8u) & 0xffu)) * 0x01000193u;
    h = (h ^ ((v >> 16u) & 0xffu)) * 0x01000193u;
    h = (h ^ ((v >> 24u) & 0xffu)) * 0x01000193u;
    return h;
}

struct DdaOut16 {
    std::int32_t f00 = 0;
    std::int32_t f04 = 0;
    std::int64_t f08 = 0;
};
static_assert(sizeof(DdaOut16) == 16);

struct InvScopeState {
    std::uint32_t depth = 0;
    std::uint64_t inv_epoch = 1;
    std::uint64_t count_epoch = 1;
    std::uint64_t dda_epoch = 1;
    std::uint64_t queue_epoch = 1;
    std::uint64_t foreign_epoch = 1;
    std::uint64_t session = 1;

    void enter() noexcept {
        // A reset inside a live scope disables it until the outer guard exits.
        if (!depth && session_reset::changed(session)) {
            bump_count_epoch();
            bump_queue_epoch();
            bump_foreign_epoch();
        }
        if (++inv_epoch == 0) inv_epoch = 1;
        if (++dda_epoch == 0) dda_epoch = 1;
        ++depth;
    }

    void exit() noexcept {
        if (depth > 0) --depth;
        if (++inv_epoch == 0) inv_epoch = 1;
        if (++dda_epoch == 0) dda_epoch = 1;
    }

    void bump_count_epoch() noexcept {
        if (++count_epoch == 0) count_epoch = 1;
    }

    void bump_dda_epoch() noexcept {
        if (++dda_epoch == 0) dda_epoch = 1;
    }

    void bump_queue_epoch() noexcept {
        if (++queue_epoch == 0) queue_epoch = 1;
    }

    void bump_foreign_epoch() noexcept {
        if (++foreign_epoch == 0) foreign_epoch = 1;
    }

    bool active() const noexcept {
        return depth != 0 && session == session_reset::generation();
    }
};

struct InvScopeGuard {
    InvScopeState& state;

    explicit InvScopeGuard(InvScopeState& s) noexcept : state(s) {
        state.enter();
    }

    ~InvScopeGuard() noexcept {
        state.exit();
    }

    InvScopeGuard(const InvScopeGuard&) = delete;
    InvScopeGuard& operator=(const InvScopeGuard&) = delete;
};

struct QueueSpan {
    std::uintptr_t lo = 0;
    std::uintptr_t hi = 0;
};

struct OwnerEntry {
    const unsigned char* owner = nullptr;
    std::uint32_t span_begin = 0;
    std::uint32_t span_end = 0;
};

// Trivial-POD, zero-alloc multi-owner active-queue count index for 0x0dda628..0x0dda7a5.
// Generation-stamped open-addressed table gives O(1) invalidation across epochs and owners,
// and supports O(1) span-multiplicity delta updates when 0x08f78f0 flips entry[0x40].
struct MultiOwnerCountIndex {
    static_assert((kCountMapSlots & (kCountMapSlots - 1)) == 0);

    struct Slot {
        std::uint64_t gen = 0;
        const unsigned char* owner = nullptr;
        const void* btype = nullptr;
        std::uint32_t state_id = 0;
        std::uint32_t count = 0;
    };

    std::uint64_t bound_inv_epoch = 0;
    std::uint64_t bound_count_epoch = 0;
    std::uint64_t map_gen = 0;
    std::uint32_t map_used = 0;
    std::uint32_t owner_count = 0;
    std::uint32_t span_count = 0;
#ifdef V3_PROFILE
    std::uint64_t evict_resets = 0;
#endif

    OwnerEntry owners[kMaxCachedOwners]{};
    QueueSpan spans[kMaxCachedSpans]{};
    Slot slots[kCountMapSlots]{};

    void reset_for_epoch(std::uint64_t inv_ep, std::uint64_t cnt_ep) noexcept {
        bound_inv_epoch = inv_ep;
        bound_count_epoch = cnt_ep;
        if (++map_gen == 0) {
            for (auto& s : slots) s.gen = 0;
            map_gen = 1;
        }
        map_used = 0;
        owner_count = 0;
        span_count = 0;
    }

    bool matches_epoch(std::uint64_t inv_ep, std::uint64_t cnt_ep) const noexcept {
        return inv_ep != 0 && cnt_ep != 0 &&
               bound_inv_epoch == inv_ep && bound_count_epoch == cnt_ep;
    }

    bool has_owner(const unsigned char* owner) const noexcept {
        for (std::uint32_t i = 0; i < owner_count; ++i) {
            if (owners[i].owner == owner) return true;
        }
        return false;
    }

    bool add_count(const unsigned char* owner, std::uint32_t state_id,
                   const void* btype, std::int32_t delta) noexcept {
        if (delta == 0) return true;
        std::size_t idx = mix_u64x3(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(owner)),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype)),
            static_cast<std::uint64_t>(state_id)) & (kCountMapSlots - 1);
        for (std::size_t probe = 0; probe < kCountMapSlots; ++probe) {
            Slot& s = slots[idx];
            if (s.gen != map_gen) {
                if (delta < 0) return false;
                if (map_used >= kCountMapMaxLoad) return false;
                s.gen = map_gen;
                s.owner = owner;
                s.btype = btype;
                s.state_id = state_id;
                s.count = static_cast<std::uint32_t>(delta);
                ++map_used;
                return true;
            }
            if (s.owner == owner && s.state_id == state_id && s.btype == btype) {
                if (delta > 0) {
                    s.count += static_cast<std::uint32_t>(delta);
                    return true;
                }
                const std::uint32_t dec = static_cast<std::uint32_t>(-delta);
                if (s.count < dec) return false;
                s.count -= dec;
                return true;
            }
            idx = (idx + 1u) & (kCountMapSlots - 1);
        }
        return false;
    }

    std::uint32_t lookup_count(const unsigned char* owner, std::uint32_t state_id,
                               const void* btype) const noexcept {
        std::size_t idx = mix_u64x3(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(owner)),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype)),
            static_cast<std::uint64_t>(state_id)) & (kCountMapSlots - 1);
        for (std::size_t probe = 0; probe < kCountMapSlots; ++probe) {
            const Slot& s = slots[idx];
            if (s.gen != map_gen) return 0u;
            if (s.owner == owner && s.state_id == state_id && s.btype == btype) {
                return s.count;
            }
            idx = (idx + 1u) & (kCountMapSlots - 1);
        }
        return 0u;
    }

    bool scan_single_queue(const unsigned char* owner, const unsigned char* country_obj,
                           std::size_t data_off, std::size_t len_off) noexcept {
        const std::int32_t len = load_pod<std::int32_t>(country_obj + len_off);
        if (len < 0) return false;
        if (len == 0) return true;
        const auto* const data = load_pod<const unsigned char*>(country_obj + data_off);
        if (!data) return false;
        if (span_count >= kMaxCachedSpans) return false;

        const std::uintptr_t lo = reinterpret_cast<std::uintptr_t>(data);
        const std::size_t bytes = static_cast<std::size_t>(len) * kQueueEntryStride;
        spans[span_count++] = QueueSpan{lo, lo + bytes};

        const unsigned char* cur = data;
        const unsigned char* const end = data + bytes;
        for (; cur != end; cur += kQueueEntryStride) {
            if (load_pod<std::uint8_t>(cur + 0x40u) != 0u) {
                const std::uint32_t sid = load_pod<std::uint32_t>(cur + 0x00u);
                const void* const bt = load_pod<const void*>(cur + 0x08u);
                if (!add_count(owner, sid, bt, 1)) return false;
            }
        }
        return true;
    }

    // Lazily scans owner+0xb88, owner+0xc00, and each foreign investor F in owner+0x300
    // (F+0xb88, F+0xc00) — exact replica of 0x0dda689..0x0dda7a5.
    // Sets built_now = true iff a fresh scan was executed (so caller increments owner_scans).
    template <typename GetCountryFn>
    bool ensure_owner(std::uint64_t inv_ep, std::uint64_t cnt_ep,
                      const unsigned char* owner, GetCountryFn get_country,
                      bool& built_now) noexcept {
        built_now = false;
        if (!owner || inv_ep == 0 || cnt_ep == 0) return false;

        if (!matches_epoch(inv_ep, cnt_ep)) {
            reset_for_epoch(inv_ep, cnt_ep);
        } else if (has_owner(owner)) {
            return true;
        }

        const std::int32_t foreign_len = load_pod<std::int32_t>(owner + 0x30cu);
        if (foreign_len < 0) return false;
        const std::uint32_t* foreign_ids = nullptr;
        if (foreign_len > 0) {
            foreign_ids = load_pod<const std::uint32_t*>(owner + 0x300u);
            if (!foreign_ids) return false;
        }

        const std::size_t max_new_spans = 2u + static_cast<std::size_t>(foreign_len) * 2u;
        if (max_new_spans > kMaxCachedSpans) return false;

        // If owner directory, span pool, or count map is near capacity, evict older owners in O(1).
        if (owner_count >= kMaxCachedOwners ||
            static_cast<std::size_t>(span_count) + max_new_spans > kMaxCachedSpans ||
            map_used > (kCountMapMaxLoad - 1024u)) {
#ifdef V3_PROFILE
            if (owner_count > 0) ++evict_resets;
#endif
            reset_for_epoch(inv_ep, cnt_ep);
        }

        const std::uint32_t span_begin = span_count;
        auto scan_all = [&]() noexcept -> bool {
            if (!scan_single_queue(owner, owner, 0xb88u, 0xb94u) ||
                !scan_single_queue(owner, owner, 0xc00u, 0xc0cu)) {
                return false;
            }
            for (std::int32_t i = 0; i < foreign_len; ++i) {
                std::uint32_t fid = foreign_ids[i];
                const unsigned char* const f = get_country(&fid);
                if (!f) return false;
                if (!scan_single_queue(owner, f, 0xb88u, 0xb94u) ||
                    !scan_single_queue(owner, f, 0xc00u, 0xc0cu)) {
                    return false;
                }
            }
            return true;
        };

        if (!scan_all()) {
            // Retry once on an empty index in case multi-owner accumulation caused map overflow.
            if (owner_count > 0) {
#ifdef V3_PROFILE
                ++evict_resets;
#endif
                reset_for_epoch(inv_ep, cnt_ep);
                const std::uint32_t retry_begin = span_count;
                if (!scan_all()) {
                    reset_for_epoch(0, 0);
                    return false;
                }
                owners[owner_count++] = OwnerEntry{owner, retry_begin, span_count};
                built_now = true;
                return true;
            }
            reset_for_epoch(0, 0);
            return false;
        }

        owners[owner_count++] = OwnerEntry{owner, span_begin, span_count};
        built_now = true;
        return true;
    }

    // O(1) span-multiplicity delta update on entry[0x40] flip from 0x096e8ba / 0x096ea8d.
    // Returns false only if an unexpected map overflow/underflow occurs (caller bumps count_epoch).
    bool apply_entry_flip(std::uint64_t inv_ep, std::uint64_t cnt_ep,
                          const unsigned char* entry, bool new_active) noexcept {
        if (!entry || !matches_epoch(inv_ep, cnt_ep) || owner_count == 0) {
            return true;
        }
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(entry);
        const std::uint32_t sid = load_pod<std::uint32_t>(entry + 0x00u);
        const void* const bt = load_pod<const void*>(entry + 0x08u);
        const std::int32_t sign = new_active ? 1 : -1;

        for (std::uint32_t oi = 0; oi < owner_count; ++oi) {
            const OwnerEntry& oe = owners[oi];
            std::int32_t mult = 0;
            for (std::uint32_t si = oe.span_begin; si < oe.span_end; ++si) {
                const QueueSpan& sp = spans[si];
                if (addr >= sp.lo && addr < sp.hi && ((addr - sp.lo) % kQueueEntryStride) == 0u) {
                    ++mult;
                }
            }
            if (mult > 0) {
                if (!add_count(oe.owner, sid, bt, sign * mult)) {
                    return false;
                }
            }
        }
        return true;
    }
};

// Trivial-POD, zero-alloc per-queue active-entry count index for 0x08c60a0 (and 0x09649b0 Branch A).
// Caches up to kMaxCachedQueues queues per (inv_epoch, queue_epoch), O(1) span delta on flips.
struct QueueCountIndex {
    static_assert((kQueueMapSlots & (kQueueMapSlots - 1)) == 0);

    struct CachedQueue {
        const unsigned char* queue = nullptr;
        std::uintptr_t lo = 0;
        std::uintptr_t hi = 0;
    };

    struct Slot {
        std::uint64_t gen = 0;
        const unsigned char* queue = nullptr;
        const void* btype = nullptr;
        std::uint32_t state_id = 0;
        std::uint32_t count = 0;
    };

    std::uint64_t bound_inv_epoch = 0;
    std::uint64_t bound_queue_epoch = 0;
    std::uint64_t map_gen = 0;
    std::uint32_t map_used = 0;
    std::uint32_t queue_count = 0;

    CachedQueue queues[kMaxCachedQueues]{};
    Slot slots[kQueueMapSlots]{};

    void reset_for_epoch(std::uint64_t inv_ep, std::uint64_t q_ep) noexcept {
        bound_inv_epoch = inv_ep;
        bound_queue_epoch = q_ep;
        if (++map_gen == 0) {
            for (auto& s : slots) s.gen = 0;
            map_gen = 1;
        }
        map_used = 0;
        queue_count = 0;
    }

    bool matches_epoch(std::uint64_t inv_ep, std::uint64_t q_ep) const noexcept {
        return inv_ep != 0 && q_ep != 0 &&
               bound_inv_epoch == inv_ep && bound_queue_epoch == q_ep;
    }

    bool has_queue(const unsigned char* queue) const noexcept {
        for (std::uint32_t i = 0; i < queue_count; ++i) {
            if (queues[i].queue == queue) return true;
        }
        return false;
    }

    bool add_count(const unsigned char* queue, std::uint32_t state_id,
                   const void* btype, std::int32_t delta) noexcept {
        if (delta == 0) return true;
        std::size_t idx = mix_u64x3(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(queue)),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype)),
            static_cast<std::uint64_t>(state_id)) & (kQueueMapSlots - 1);
        for (std::size_t probe = 0; probe < kQueueMapSlots; ++probe) {
            Slot& s = slots[idx];
            if (s.gen != map_gen) {
                if (delta < 0) return false;
                if (map_used >= kQueueMapMaxLoad) return false;
                s.gen = map_gen;
                s.queue = queue;
                s.btype = btype;
                s.state_id = state_id;
                s.count = static_cast<std::uint32_t>(delta);
                ++map_used;
                return true;
            }
            if (s.queue == queue && s.state_id == state_id && s.btype == btype) {
                if (delta > 0) {
                    s.count += static_cast<std::uint32_t>(delta);
                    return true;
                }
                const std::uint32_t dec = static_cast<std::uint32_t>(-delta);
                if (s.count < dec) return false;
                s.count -= dec;
                return true;
            }
            idx = (idx + 1u) & (kQueueMapSlots - 1);
        }
        return false;
    }

    std::uint32_t lookup_count(const unsigned char* queue, std::uint32_t state_id,
                               const void* btype) const noexcept {
        std::size_t idx = mix_u64x3(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(queue)),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype)),
            static_cast<std::uint64_t>(state_id)) & (kQueueMapSlots - 1);
        for (std::size_t probe = 0; probe < kQueueMapSlots; ++probe) {
            const Slot& s = slots[idx];
            if (s.gen != map_gen) return 0u;
            if (s.queue == queue && s.state_id == state_id && s.btype == btype) {
                return s.count;
            }
            idx = (idx + 1u) & (kQueueMapSlots - 1);
        }
        return 0u;
    }

    bool ensure_queue(std::uint64_t inv_ep, std::uint64_t q_ep,
                      const unsigned char* queue, bool& built_now) noexcept {
        built_now = false;
        if (!queue || inv_ep == 0 || q_ep == 0) return false;
        if (!matches_epoch(inv_ep, q_ep)) {
            reset_for_epoch(inv_ep, q_ep);
        } else if (has_queue(queue)) {
            return true;
        }

        const std::int32_t len = load_pod<std::int32_t>(queue + 0x6cu);
        if (len < 0) return false;
        const unsigned char* data = nullptr;
        if (len > 0) {
            data = load_pod<const unsigned char*>(queue + 0x60u);
            if (!data) return false;
        }

        if (queue_count >= kMaxCachedQueues || map_used > (kQueueMapMaxLoad - 512u)) {
            reset_for_epoch(inv_ep, q_ep);
        }

        auto scan = [&]() noexcept -> bool {
            if (len == 0) return true;
            const std::size_t bytes = static_cast<std::size_t>(len) * kQueueEntryStride;
            const unsigned char* cur = data;
            const unsigned char* const end = data + bytes;
            for (; cur != end; cur += kQueueEntryStride) {
                if (load_pod<std::uint8_t>(cur + 0x40u) != 0u) {
                    const std::uint32_t sid = load_pod<std::uint32_t>(cur + 0x00u);
                    const void* const bt = load_pod<const void*>(cur + 0x08u);
                    if (!add_count(queue, sid, bt, 1)) return false;
                }
            }
            return true;
        };

        if (!scan()) {
            if (queue_count > 0) {
                reset_for_epoch(inv_ep, q_ep);
                if (!scan()) {
                    reset_for_epoch(0, 0);
                    return false;
                }
            } else {
                reset_for_epoch(0, 0);
                return false;
            }
        }

        const std::uintptr_t lo = (len > 0) ? reinterpret_cast<std::uintptr_t>(data) : 0u;
        const std::uintptr_t hi =
            (len > 0) ? (lo + static_cast<std::size_t>(len) * kQueueEntryStride) : 0u;
        queues[queue_count++] = CachedQueue{queue, lo, hi};
        built_now = true;
        return true;
    }

    bool apply_entry_flip(std::uint64_t inv_ep, std::uint64_t q_ep,
                          const unsigned char* entry, bool new_active) noexcept {
        if (!entry || !matches_epoch(inv_ep, q_ep) || queue_count == 0) {
            return true;
        }
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(entry);
        const std::uint32_t sid = load_pod<std::uint32_t>(entry + 0x00u);
        const void* const bt = load_pod<const void*>(entry + 0x08u);
        const std::int32_t delta = new_active ? 1 : -1;

        for (std::uint32_t qi = 0; qi < queue_count; ++qi) {
            const CachedQueue& cq = queues[qi];
            if (cq.lo != 0u && addr >= cq.lo && addr < cq.hi &&
                ((addr - cq.lo) % kQueueEntryStride) == 0u) {
                if (!add_count(cq.queue, sid, bt, delta)) {
                    return false;
                }
            }
        }
        return true;
    }
};

// Trivial-POD, zero-alloc index for 0x09649b0 Branch B (investor+0x290 Robin-Hood map).
// Keyed strictly on (investor, target_id, state_id, btype) so multiple foreign investors
// sharing the same target_id/state_id/btype never alias!
struct ForeignBucketIndex {
    static_assert((kForeignMapSlots & (kForeignMapSlots - 1)) == 0);

    struct CachedBucket {
        const unsigned char* investor = nullptr;
        std::uint32_t target_id = 0;
    };

    struct Slot {
        std::uint64_t gen = 0;
        const unsigned char* investor = nullptr;
        const void* btype = nullptr;
        std::uint32_t target_id = 0;
        std::uint32_t state_id = 0;
        std::uint32_t count = 0;
    };

    std::uint64_t bound_inv_epoch = 0;
    std::uint64_t bound_foreign_epoch = 0;
    std::uint64_t map_gen = 0;
    std::uint32_t map_used = 0;
    std::uint32_t bucket_count = 0;

    CachedBucket buckets[kMaxCachedForeignBuckets]{};
    Slot slots[kForeignMapSlots]{};

    void reset_for_epoch(std::uint64_t inv_ep, std::uint64_t f_ep) noexcept {
        bound_inv_epoch = inv_ep;
        bound_foreign_epoch = f_ep;
        if (++map_gen == 0) {
            for (auto& s : slots) s.gen = 0;
            map_gen = 1;
        }
        map_used = 0;
        bucket_count = 0;
    }

    bool matches_epoch(std::uint64_t inv_ep, std::uint64_t f_ep) const noexcept {
        return inv_ep != 0 && f_ep != 0 &&
               bound_inv_epoch == inv_ep && bound_foreign_epoch == f_ep;
    }

    bool has_bucket(const unsigned char* investor, std::uint32_t target_id) const noexcept {
        for (std::uint32_t i = 0; i < bucket_count; ++i) {
            if (buckets[i].investor == investor && buckets[i].target_id == target_id) return true;
        }
        return false;
    }

    bool add_one(const unsigned char* investor, std::uint32_t target_id,
                 std::uint32_t state_id, const void* btype) noexcept {
        std::size_t idx = mix_u64x4(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(investor)),
            static_cast<std::uint64_t>(target_id),
            static_cast<std::uint64_t>(state_id),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype))) &
            (kForeignMapSlots - 1);
        for (std::size_t probe = 0; probe < kForeignMapSlots; ++probe) {
            Slot& s = slots[idx];
            if (s.gen != map_gen) {
                if (map_used >= kForeignMapMaxLoad) return false;
                s.gen = map_gen;
                s.investor = investor;
                s.btype = btype;
                s.target_id = target_id;
                s.state_id = state_id;
                s.count = 1u;
                ++map_used;
                return true;
            }
            if (s.investor == investor && s.target_id == target_id &&
                s.state_id == state_id && s.btype == btype) {
                ++s.count;
                return true;
            }
            idx = (idx + 1u) & (kForeignMapSlots - 1);
        }
        return false;
    }

    std::uint32_t lookup_count(const unsigned char* investor, std::uint32_t target_id,
                               std::uint32_t state_id, const void* btype) const noexcept {
        std::size_t idx = mix_u64x4(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(investor)),
            static_cast<std::uint64_t>(target_id),
            static_cast<std::uint64_t>(state_id),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype))) &
            (kForeignMapSlots - 1);
        for (std::size_t probe = 0; probe < kForeignMapSlots; ++probe) {
            const Slot& s = slots[idx];
            if (s.gen != map_gen) return 0u;
            if (s.investor == investor && s.target_id == target_id &&
                s.state_id == state_id && s.btype == btype) {
                return s.count;
            }
            idx = (idx + 1u) & (kForeignMapSlots - 1);
        }
        return 0u;
    }

    // Exact Robin-Hood lookup in investor+0x290/+0x29c/+0x2a0 (0x0964a3b..0x0964b30).
    // Caches empty misses too so repeated misses stay O(1).
    bool ensure_bucket(std::uint64_t inv_ep, std::uint64_t f_ep,
                       const unsigned char* investor, std::uint32_t target_id,
                       bool& built_now) noexcept {
        built_now = false;
        if (!investor || inv_ep == 0 || f_ep == 0) return false;
        if (!matches_epoch(inv_ep, f_ep)) {
            reset_for_epoch(inv_ep, f_ep);
        } else if (has_bucket(investor, target_id)) {
            return true;
        }

        const auto* const data = load_pod<const unsigned char*>(investor + 0x290u);
        const std::int32_t mask = load_pod<std::int32_t>(investor + 0x29cu);
        const std::uint8_t max_probe = load_pod<std::uint8_t>(investor + 0x2a0u);
        if (!data || mask < 0) return false;

        const std::uint32_t h = fnv1a_u32_le(target_id);
        const std::size_t start_idx =
            static_cast<std::size_t>(h & static_cast<std::uint32_t>(mask));
        const std::size_t end_idx =
            static_cast<std::size_t>(mask) + 1u + static_cast<std::size_t>(max_probe);
        const unsigned char* slot = data + start_idx * 0x28u;
        const unsigned char* const end = data + end_idx * 0x28u;
        const unsigned char* found = nullptr;

        if (slot < end && load_pod<std::uint8_t>(slot + 4u) >= 1u) {
            std::uint32_t cl = 1u;
            while (slot < end && cl <= 255u &&
                   cl <= static_cast<std::uint32_t>(load_pod<std::uint8_t>(slot + 4u))) {
                if (load_pod<std::uint32_t>(slot + 8u) == target_id) {
                    found = slot;
                    break;
                }
                slot += 0x28u;
                ++cl;
            }
        }

        const unsigned char* const* vec_data = nullptr;
        std::int32_t vec_len = 0;
        if (found != nullptr) {
            vec_data = load_pod<const unsigned char* const*>(found + 0x10u);
            vec_len = load_pod<std::int32_t>(found + 0x1cu);
            if (vec_len < 0 || (vec_len > 0 && !vec_data)) return false;
        }

        if (bucket_count >= kMaxCachedForeignBuckets || map_used > (kForeignMapMaxLoad - 512u)) {
            reset_for_epoch(inv_ep, f_ep);
        }

        auto scan = [&]() noexcept -> bool {
            for (std::int32_t i = 0; i < vec_len; ++i) {
                const unsigned char* const e = vec_data[i];
                if (!e) return false;
                if (load_pod<std::uint8_t>(e + 0x40u) != 0u) {
                    const std::uint32_t sid = load_pod<std::uint32_t>(e + 0x00u);
                    const void* const bt = load_pod<const void*>(e + 0x08u);
                    if (!add_one(investor, target_id, sid, bt)) return false;
                }
            }
            return true;
        };

        if (!scan()) {
            if (bucket_count > 0) {
                reset_for_epoch(inv_ep, f_ep);
                if (!scan()) {
                    reset_for_epoch(0, 0);
                    return false;
                }
            } else {
                reset_for_epoch(0, 0);
                return false;
            }
        }

        buckets[bucket_count++] = CachedBucket{investor, target_id};
        built_now = true;
        return true;
    }
};

template <std::size_t Slots>
struct Dda1c0Cache {
    static_assert(Slots > 0 && (Slots & (Slots - 1)) == 0);

    struct Slot {
        std::uint64_t epoch = 0;
        const void* state = nullptr;
        const void* btype = nullptr;
        std::uint64_t flags40 = 0;
        DdaOut16 value{};
    };

    Slot slots[Slots]{};

    bool lookup(std::uint64_t epoch, const void* state, const void* btype,
                std::uint64_t flags_r9, DdaOut16& out) const noexcept {
        if (epoch == 0) return false;
        const std::uint64_t f40 = mask_flags_40(flags_r9);
        const std::size_t idx = mix_u64x3(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(state)),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype)),
            f40) & (Slots - 1);
        const Slot& s = slots[idx];
        if (s.epoch == epoch && s.state == state && s.btype == btype && s.flags40 == f40) {
            out = s.value;
            return true;
        }
        return false;
    }

    void store(std::uint64_t epoch, const void* state, const void* btype,
               std::uint64_t flags_r9, const DdaOut16& value) noexcept {
        if (epoch == 0) return;
        const std::uint64_t f40 = mask_flags_40(flags_r9);
        const std::size_t idx = mix_u64x3(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(state)),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype)),
            f40) & (Slots - 1);
        Slot& s = slots[idx];
        s.epoch = epoch;
        s.state = state;
        s.btype = btype;
        s.flags40 = f40;
        s.value = value;
    }
};

template <std::size_t Slots>
struct F1867ba0Cache {
    static_assert(Slots > 0 && (Slots & (Slots - 1)) == 0);

    struct Slot {
        std::uint64_t epoch = 0;
        const void* btype = nullptr;
        const void* state = nullptr;
        std::uint64_t in_err = 0;
        std::uint64_t out_err = 0;
    };

    Slot slots[Slots]{};

    bool lookup(std::uint64_t epoch, const void* btype, const void* state,
                std::uint64_t in_err, std::uint64_t& out_err) const noexcept {
        if (epoch == 0) return false;
        const std::size_t idx = mix_u64x3(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype)),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(state)),
            in_err) & (Slots - 1);
        const Slot& s = slots[idx];
        if (s.epoch == epoch && s.btype == btype && s.state == state && s.in_err == in_err) {
            out_err = s.out_err;
            return true;
        }
        return false;
    }

    void store(std::uint64_t epoch, const void* btype, const void* state,
               std::uint64_t in_err, std::uint64_t out_err) noexcept {
        if (epoch == 0) return;
        const std::size_t idx = mix_u64x3(
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(btype)),
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(state)),
            in_err) & (Slots - 1);
        Slot& s = slots[idx];
        s.epoch = epoch;
        s.btype = btype;
        s.state = state;
        s.in_err = in_err;
        s.out_err = out_err;
    }
};

inline bool gate_dda1c0(bool inv_active, std::uint8_t mp_flag,
                        const void* state_rcx, const void* out_rdx,
                        const void* btype_r8, const void* tooltip_arg5) noexcept {
    return inv_active && mp_flag <= 2 && tooltip_arg5 == nullptr &&
           state_rcx != nullptr && out_rdx != nullptr && btype_r8 != nullptr;
}

inline bool gate_1867ba0(bool inv_active, std::uint8_t mp_flag, std::uintptr_t ret_rva,
                         const void* btype_rcx, const void* state_r8,
                         std::uint32_t r9d, std::uint32_t arg5,
                         const void* err_arg6, const void* tooltip_arg7) noexcept {
    return inv_active && mp_flag <= 2 && ret_rva == kRet1867ba0Site &&
           r9d == 1u && arg5 == 1u &&
           btype_rcx != nullptr && state_r8 != nullptr &&
           err_arg6 != nullptr && tooltip_arg7 == nullptr;
}

inline bool is_known_queue_loop_ret(std::uintptr_t ret_rva) noexcept {
    return ret_rva == kRet8f78f0SiteA || ret_rva == kRet8f78f0SiteB;
}

inline bool check_btype_valid(const unsigned char* btype, bool& valid_out) noexcept {
    const auto* const vtbl = load_pod<const void* const*>(btype);
    if (!vtbl || !vtbl[0]) return false;
    using Fn = std::uint8_t (*)(const void*);
    valid_out = (reinterpret_cast<Fn>(const_cast<void*>(vtbl[0]))(btype) != 0u);
    return true;
}

inline bool check_state_valid(const unsigned char* state, bool& valid_out) noexcept {
    const auto* const vtbl = load_pod<const void* const*>(state);
    if (!vtbl || !vtbl[1]) return false;
    using Fn = std::uint8_t (*)(const void*);
    valid_out = (reinterpret_cast<Fn>(const_cast<void*>(vtbl[1]))(state) != 0u);
    return true;
}

inline bool gate_8f72b0(bool inv_active, std::uint8_t mp_flag,
                        const void* state_rcx, const void* btype_rdx,
                        const void* err_arg5, const void* tooltip_arg6) noexcept {
    return inv_active && mp_flag <= 2 && tooltip_arg6 == nullptr &&
           state_rcx != nullptr && btype_rdx != nullptr && err_arg5 != nullptr;
}

// Exact tooltip==nullptr switch of 0x08f72b0 (0x08f7320..0x08f7673 + jump table 0x08f76e0).
// Returns false iff uint32_t(out.f04) > 6u (caller falls back to orig_08f72b0).
inline bool apply_8f72b0_result(const DdaOut16& out, std::int32_t total_levels,
                                std::uint64_t& err_val) noexcept {
    if (out.f04 == 4) {
        return true;
    }
    if (total_levels <= out.f00 && out.f08 > 0) {
        return true;
    }
    const std::uint32_t kind = static_cast<std::uint32_t>(out.f04);
    if (kind > 6u) {
        return false;
    }
    if (kind == 6u) {
        if (static_cast<std::uint32_t>(err_val) < 0xfa0u) {
            err_val = 0x500000fa0ULL;
        }
        return true;
    }
    // kind in {0, 1, 2, 3, 5}
    if (static_cast<std::uint32_t>(err_val) < 0xbb8u) {
        err_val = 0x400000bb8ULL;
    }
    return true;
}

// Pure testable 0x08c60a0 fast path (0x08c60a0..0x08c61f6).
inline bool try_eval_08c60a0(const unsigned char* queue_rcx,
                             const unsigned char* btype_rdx,
                             const unsigned char* state_r8,
                             std::uint64_t inv_ep,
                             std::uint64_t q_ep,
                             QueueCountIndex& qindex,
                             std::uint32_t& out_count,
                             bool& scanned_queue) noexcept {
    scanned_queue = false;
    bool bt_ok = false;
    bool st_ok = false;
    if (!check_btype_valid(btype_rdx, bt_ok) || !check_state_valid(state_r8, st_ok)) {
        return false;
    }
    if (!bt_ok || !st_ok) {
        out_count = 0u;
        return true;
    }
    if (!qindex.ensure_queue(inv_ep, q_ep, queue_rcx, scanned_queue)) {
        return false;
    }
    const std::uint32_t state_id = load_pod<std::uint32_t>(state_r8 + 0x08u);
    out_count = qindex.lookup_count(queue_rcx, state_id, btype_rdx);
    return true;
}

// Pure testable 0x09649b0 fast path (Branch A domestic + Branch B foreign Robin-Hood).
template <typename GetCountryFn>
inline bool try_eval_09649b0(const unsigned char* investor_rcx,
                             const unsigned char* btype_rdx,
                             const unsigned char* state_r8,
                             std::uint64_t inv_ep,
                             std::uint64_t q_ep,
                             std::uint64_t f_ep,
                             QueueCountIndex& qindex,
                             ForeignBucketIndex& findex,
                             GetCountryFn get_country,
                             std::uint32_t& out_count,
                             std::uint32_t& q_scans_out,
                             bool& f_scanned_out) noexcept {
    q_scans_out = 0u;
    f_scanned_out = false;
    bool st_ok = false;
    bool bt_ok = false;
    if (!check_state_valid(state_r8, st_ok)) return false;
    if (!st_ok) {
        out_count = 0u;
        return true;
    }
    if (!check_btype_valid(btype_rdx, bt_ok)) return false;
    if (!bt_ok) {
        out_count = 0u;
        return true;
    }

    const std::uint32_t state_owner_id = load_pod<std::uint32_t>(state_r8 + 0xeb0u);
    const std::uint32_t investor_id = load_pod<std::uint32_t>(investor_rcx + 0x18u);
    const std::uint32_t state_id = load_pod<std::uint32_t>(state_r8 + 0x08u);

    if (state_owner_id == investor_id) {
        // Branch A (0x09649f6..0x0964a2a): sum investor+0xba0 + investor+0xb28
        bool s1 = false;
        bool s2 = false;
        const auto* priv = investor_rcx + 0xba0u;
        const auto* govt = investor_rcx + 0xb28u;
        if (!qindex.ensure_queue(inv_ep, q_ep, priv, s1)) return false;
        // Building the second queue may reset the entire index, even in the same epoch.
        const auto private_count = qindex.lookup_count(priv, state_id, btype_rdx);
        if (!qindex.ensure_queue(inv_ep, q_ep, govt, s2)) return false;
        q_scans_out = (s1 ? 1u : 0u) + (s2 ? 1u : 0u);
        out_count = private_count + qindex.lookup_count(govt, state_id, btype_rdx);
        return true;
    }

    // Branch B (0x0964a2b..0x0964b30): investor+0x290 Robin-Hood map keyed by target->[0x18]
    std::uint32_t owner_id_copy = state_owner_id;
    const unsigned char* const target = get_country(&owner_id_copy);
    if (!target) return false;
    const std::uint32_t target_id = load_pod<std::uint32_t>(target + 0x18u);
    if (!findex.ensure_bucket(inv_ep, f_ep, investor_rcx, target_id, f_scanned_out)) {
        return false;
    }
    out_count = findex.lookup_count(investor_rcx, target_id, state_id, btype_rdx);
    return true;
}

// Pure testable 0x0dda628..0x0dda7de exact computation helper.
inline DdaOut16 compute_dda628_out(std::uint64_t flags_r9,
                                   std::uint32_t active_queued_count,
                                   std::int32_t existing_levels) noexcept {
    const std::uint32_t init_ebx_u = static_cast<std::uint32_t>(flags_r9 & 0xFFFFFFFFULL);
    const std::uint32_t total_ebx_u = init_ebx_u + active_queued_count;
    const std::int32_t total_ebx = static_cast<std::int32_t>(total_ebx_u);
    DdaOut16 out{};
    out.f00 = static_cast<std::int32_t>(static_cast<std::uint32_t>(existing_levels) + total_ebx_u);
    out.f04 = 0;
    out.f08 = static_cast<std::int64_t>(total_ebx) * kFixedScale;
    return out;
}

struct NativeDda628 {
    std::uint8_t (*can_expand)(const unsigned char* state, const unsigned char* btype) = nullptr; // 0x0ddad80
    std::uint8_t (*is_special_a)(const unsigned char* btype) = nullptr;                           // 0x1867a70
    std::uint8_t (*is_special_b)(const unsigned char* btype) = nullptr;                           // 0x1867b40
    std::uint8_t (*group_ok)(const unsigned char* group) = nullptr;                               // 0x0864020
    const unsigned char* (*get_country)(const std::uint32_t* cid) = nullptr;                      // 0x0735ba0
    unsigned char* (*get_building)(const unsigned char* state, const unsigned char* btype) = nullptr; // 0x0ddae80
};

#ifdef V3_PROFILE
enum class Dda628MissReason : std::uint8_t {
    none = 0,
    flags_hi0,
    btype_x10,
    group_null_or_x40,
    can_expand0,
    special_a,
    special_b,
    group_ok0,
    ensure_fail,
};
#endif

// Evaluates the 0x0dda628..0x0dda7de O(1) fast path when ALL guards hold.
// Returns true iff handled (out_rdx written); false means caller uses Dda1c0Cache / orig_dda1c0.
inline bool try_eval_dda628_o1(const unsigned char* state_rcx,
                               DdaOut16* out_rdx,
                               const unsigned char* btype_r8,
                               std::uint64_t flags_r9,
                               std::uint64_t inv_ep,
                               std::uint64_t cnt_ep,
                               MultiOwnerCountIndex& index,
                               const NativeDda628& native,
                               bool& scanned_owner
#ifdef V3_PROFILE
                               , Dda628MissReason* reason_out = nullptr,
                               std::uint64_t (*qpc_now)() noexcept = nullptr,
                               std::uint64_t* ensure_ticks_out = nullptr
#endif
                               ) noexcept {
    scanned_owner = false;
#ifdef V3_PROFILE
    auto set_reason = [&](Dda628MissReason r) noexcept {
        if (reason_out) *reason_out = r;
    };
    set_reason(Dda628MissReason::none);
    if (ensure_ticks_out) *ensure_ticks_out = 0;
#endif
    // Fast cheap guards first (avoid native calls on non-0xdda628 paths):
    if (((flags_r9 >> 32u) & 0xffULL) == 0ULL) {
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::flags_hi0);
#endif
        return false;
    }
    if ((load_pod<std::uint8_t>(btype_r8 + 0x40u) & 0x10u) != 0u) { // 0x0dda493
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::btype_x10);
#endif
        return false;
    }
    const auto* const group = load_pod<const unsigned char*>(btype_r8 + 0x168u);
    if (!group || (load_pod<std::uint8_t>(group + 0x40u) & 0x40u) != 0u) { // 0x0dda638
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::group_null_or_x40);
#endif
        return false;
    }

    if (!native.can_expand || !native.is_special_a || !native.is_special_b ||
        !native.group_ok || !native.get_country || !native.get_building) {
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::ensure_fail);
#endif
        return false;
    }
    if (native.can_expand(state_rcx, btype_r8) == 0u) {
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::can_expand0);
#endif
        return false;
    }
    if (native.is_special_a(btype_r8) != 0u) {
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::special_a);
#endif
        return false;
    }
    if (native.is_special_b(btype_r8) != 0u) {
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::special_b);
#endif
        return false;
    }
    if (native.group_ok(group) == 0u) {
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::group_ok0);
#endif
        return false;
    }

    std::uint32_t cid = load_pod<std::uint32_t>(state_rcx + 0xeb0u);
    const unsigned char* const owner = native.get_country(&cid);
    if (!owner) {
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::ensure_fail);
#endif
        return false;
    }

#ifdef V3_PROFILE
    const std::uint64_t t_ens0 = qpc_now ? qpc_now() : 0ULL;
#endif
    const bool ens_ok = index.ensure_owner(inv_ep, cnt_ep, owner, native.get_country, scanned_owner);
#ifdef V3_PROFILE
    if (qpc_now && ensure_ticks_out) {
        *ensure_ticks_out = qpc_now() - t_ens0;
    }
#endif
    if (!ens_ok) {
#ifdef V3_PROFILE
        set_reason(Dda628MissReason::ensure_fail);
#endif
        return false;
    }

    const std::uint32_t state_id = load_pod<std::uint32_t>(state_rcx + 0x08u);
    const std::uint32_t active_queued = index.lookup_count(owner, state_id, btype_r8);

    unsigned char* const b = native.get_building(state_rcx, btype_r8);
    std::int32_t existing = 0;
    if (b) {
        unsigned char* const b_plus_8 = b + 8u;
        const auto* const vtbl = load_pod<const void* const*>(b_plus_8);
        if (!vtbl || !vtbl[1]) {
#ifdef V3_PROFILE
            set_reason(Dda628MissReason::ensure_fail);
#endif
            return false;
        }
        using IsValidBldgFn = std::uint8_t (*)(void*);
        if (reinterpret_cast<IsValidBldgFn>(const_cast<void*>(vtbl[1]))(b_plus_8) != 0u) {
            existing = load_pod<std::int32_t>(b + 0xe8u);
        }
    }

    *out_rdx = compute_dda628_out(flags_r9, active_queued, existing);
    return true;
}

struct QevDiagSnapshot {
    std::uint64_t on_0918e00_calls = 0;
    std::uint64_t on_0918e00_qpc_total = 0;
    std::uint64_t on_0918e00_qpc_max = 0;
    std::uint64_t mp_bypass_calls = 0;
    std::uint64_t tooltip_bypass_calls = 0;
    std::uint64_t ungated_08c60a0_calls = 0;
    std::uint64_t ungated_09649b0_calls = 0;
    std::uint64_t ungated_0dda1c0_calls = 0;
};

bool prepare(unsigned char* base, bool enabled);
// out[0] = dda628_o1_hits, out[1] = owner_scans, out[2] = dda_memo_hits,
// out[3] = f1867ba0_hits,  out[4] = valid_flips
void stats(unsigned long long* out);
void diag_snapshot(QevDiagSnapshot& out) noexcept;
std::uint64_t qev_0918_qpc_total() noexcept;
#ifdef V3_PROFILE
void dump_profile(std::FILE* f) noexcept;
#endif

} // namespace v3::queue_eval_fast
