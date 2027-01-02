#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <vector>
#include "../scheduling/mp_state.hpp"

namespace v3::pop_set_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t rva_ig_add_pop = 0x0fb4c60;
constexpr std::uintptr_t rva_ig_remove_pop = 0x0fb4e10;
constexpr std::uintptr_t rva_mov_add_pop = 0x0e65b10;
constexpr std::uintptr_t rva_mov_remove_pop = 0x0e65cd0;
constexpr std::uintptr_t rva_get_country = 0x098aee0;
constexpr std::uintptr_t rva_mark_dirty = 0x1465710;
constexpr std::uintptr_t rva_mp_flag = v3::mp_state::kRvaMpRole;

constexpr std::int32_t kSmallArrayLimit = 64;

struct SetLayout {
    std::size_t hash_buckets_off;
    std::size_t hash_count_off;
    std::size_t hash_mask_off;
    std::size_t hash_max_dist_off;
    std::size_t arr_data_off;
    std::size_t arr_len_off;
};

constexpr SetLayout kIgLayout{0x38, 0x40, 0x44, 0x48, 0x1d8, 0x1e4};
constexpr SetLayout kMovLayout{0x100, 0x108, 0x10c, 0x110, 0x160, 0x16c};

struct Bucket8 {
    std::uint8_t dist;
    std::uint8_t pad[3];
    std::uint32_t key;
};
static_assert(sizeof(Bucket8) == 8);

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

// Exact byte-wise 32-bit FNV-1a matching 0x0fb4e24..0x0fb4e67 & 0x0e65ce9..0x0e65d2c.
inline std::uint32_t fnv1a_u32(std::uint32_t v) noexcept {
    std::uint32_t h = 0x811c9dc5u;
    h = (h ^ (v & 0xffu)) * 0x01000193u;
    h = (h ^ ((v >> 8) & 0xffu)) * 0x01000193u;
    h = (h ^ ((v >> 16) & 0xffu)) * 0x01000193u;
    h = (h ^ ((v >> 24) & 0xffu)) * 0x01000193u;
    return h;
}

// Exact Robin-Hood lookup in CPdxHashSet<u32> matching 0x0fb4e67..0x0fb4e9d.
// Returns pointer to matching Bucket8 (guaranteed < sentinel and dist != 0xff), or nullptr if absent.
inline Bucket8* find_robin_bucket(Bucket8* buckets, std::int32_t mask,
                                  std::uint8_t max_dist, std::uint32_t key) noexcept {
    if (!buckets || mask < 0) return nullptr;
    const std::int64_t sentinel_idx =
        static_cast<std::int64_t>(mask) + static_cast<std::int64_t>(max_dist) + 1;
    Bucket8* const sentinel = buckets + sentinel_idx;
    const std::int64_t start_idx =
        static_cast<std::int64_t>(static_cast<std::int32_t>(fnv1a_u32(key))) &
        static_cast<std::int64_t>(mask);
    Bucket8* cur = buckets + start_idx;
    std::uint8_t dist = 1u;
    while (cur < sentinel && cur->dist >= dist) {
        if (cur->dist == 0xffu) return nullptr;
        if (cur->key == key) return cur;
        ++cur;
        if (dist == 0xfeu) return nullptr;
        ++dist;
    }
    return nullptr;
}

// Exact backward-shift erase on an already-located Bucket8 matching 0x0fb4f72..0x0fb4f99.
inline void erase_robin_bucket(Bucket8* cur, Bucket8* buckets, std::int32_t mask,
                               std::uint8_t max_dist, std::int32_t& count) noexcept {
    Bucket8* const sentinel =
        buckets + (static_cast<std::int64_t>(mask) + static_cast<std::int64_t>(max_dist) + 1);
    while (cur + 1 < sentinel && cur[1].dist > 1u && cur[1].dist != 0xffu) {
        cur[0].dist = static_cast<std::uint8_t>(cur[1].dist - 1u);
        cur[0].key = cur[1].key;
        ++cur;
    }
    cur[0].dist = 0u;
    --count;
}

// Exact small-array (<= 64) swap-with-back removal matching 0x0fb4ec0..0x0fb4ef8 / 0x0e65d85..0x0e65dc0.
inline std::int32_t erase_small_array(std::uint32_t* data, std::int32_t len,
                                      std::uint32_t pop_id) noexcept {
    std::int32_t new_len = len;
    for (std::int32_t i = 0; i < new_len;) {
        if (data[i] == pop_id) {
            data[i] = data[--new_len];
        } else {
            ++i;
        }
    }
    return new_len;
}

// Positions are stable across a native vector reallocation. Only single-player
// uses the current vector to resolve keys; network sessions keep the owned IDs.
template<bool Compact, class Row = std::uint32_t>
class FlatIndex {
public:
    static constexpr std::uint32_t kEmpty = std::numeric_limits<Row>::max();

    struct Pair {
        std::uint32_t key = 0;
        std::uint32_t val = kEmpty;
    };
    struct Position { Row val = kEmpty; };
    using Slot = std::conditional_t<Compact, Position, Pair>;

    std::size_t bytes() const noexcept { return slots_.capacity() * sizeof(Slot); }
    bool oversized() const noexcept { return slots_.capacity() > 8 * count_; }

    void clear() noexcept {
        if (!slots_.empty()) {
            for (auto& s : slots_) s.val = kEmpty;
        }
        count_ = 0;
    }

    void reset_capacity(std::size_t expected_entries) {
        std::size_t cap = 16;
        if constexpr (Compact) {
            while (expected_entries * 10 >= cap * 7) cap <<= 1;
        } else {
            while (cap < expected_entries * 2 + 1) cap <<= 1;
        }
        if (slots_.size() < cap || slots_.size() > cap * 4) {
            std::vector<Slot>(cap).swap(slots_);
            count_ = 0;
        } else clear();
    }

    // Inserts (key, val) iff key is not already present; returns false if key already exists.
    bool insert_unique(std::uint32_t key, std::uint32_t val, const std::uint32_t* data) {
        if (val >= kEmpty) return false;
        if (slots_.empty() || (count_ + 1) * 10 >= slots_.size() * 7) {
            rehash(slots_.empty() ? 16 : slots_.size() * 2, data);
        }
        const std::uint32_t mask = static_cast<std::uint32_t>(slots_.size() - 1);
        std::uint32_t idx = mix(key) & mask;
        for (;;) {
            Slot& s = slots_[idx];
            if (s.val == kEmpty) {
                if constexpr (!Compact) s.key = key;
                s.val = val;
                ++count_;
                return true;
            }
            if (key_of(s, data) == key) return false;
            idx = (idx + 1u) & mask;
        }
    }

    bool find(std::uint32_t key, std::uint32_t& out_val, const std::uint32_t* data) const noexcept {
        if (count_ == 0 || slots_.empty()) return false;
        const std::uint32_t mask = static_cast<std::uint32_t>(slots_.size() - 1);
        std::uint32_t idx = mix(key) & mask;
        for (;;) {
            const Slot& s = slots_[idx];
            if (s.val == kEmpty) return false;
            if (key_of(s, data) == key) {
                out_val = s.val;
                return true;
            }
            idx = (idx + 1u) & mask;
        }
    }

    bool assign_existing(std::uint32_t key, std::uint32_t new_val, const std::uint32_t* data) noexcept {
        if (new_val >= kEmpty || count_ == 0 || slots_.empty()) return false;
        const std::uint32_t mask = static_cast<std::uint32_t>(slots_.size() - 1);
        std::uint32_t idx = mix(key) & mask;
        for (;;) {
            Slot& s = slots_[idx];
            if (s.val == kEmpty) return false;
            if (key_of(s, data) == key) {
                // After erasing one row the old tail must be at index count_.
                if constexpr (Compact) {
                    if (s.val != count_) return false;
                }
                s.val = new_val;
                return true;
            }
            idx = (idx + 1u) & mask;
        }
    }

    bool erase(std::uint32_t key, const std::uint32_t* data) noexcept {
        if (count_ == 0 || slots_.empty()) return false;
        const std::uint32_t mask = static_cast<std::uint32_t>(slots_.size() - 1);
        std::uint32_t idx = mix(key) & mask;
        for (;;) {
            const Slot& s = slots_[idx];
            if (s.val == kEmpty) return false;
            if (key_of(s, data) == key) break;
            idx = (idx + 1u) & mask;
        }
        std::uint32_t hole = idx;
        std::uint32_t cur = (hole + 1u) & mask;
        while (slots_[cur].val != kEmpty) {
            const std::uint32_t home = mix(key_of(slots_[cur], data)) & mask;
            if (((cur - home) & mask) >= ((cur - hole) & mask)) {
                slots_[hole] = slots_[cur];
                hole = cur;
            }
            cur = (cur + 1u) & mask;
        }
        slots_[hole].val = kEmpty;
        --count_;
        return true;
    }

    std::size_t size() const noexcept { return count_; }

private:
    static std::uint32_t key_of(const Slot& s, const std::uint32_t* data) noexcept {
        if constexpr (Compact) return data[s.val];
        else return s.key;
    }

    static std::uint32_t mix(std::uint32_t k) noexcept {
        k ^= k >> 16;
        k *= 0x7feb352du;
        k ^= k >> 15;
        k *= 0x846ca68bu;
        k ^= k >> 16;
        return k;
    }

    void rehash(std::size_t new_cap, const std::uint32_t* data) {
        std::vector<Slot> next(new_cap);
        const std::uint32_t mask = static_cast<std::uint32_t>(new_cap - 1);
        for (const Slot& s : slots_) {
            if (s.val == kEmpty) continue;
            std::uint32_t idx = mix(key_of(s, data)) & mask;
            while (next[idx].val != kEmpty) idx = (idx + 1u) & mask;
            next[idx] = s;
        }
        slots_.swap(next);
    }

    std::vector<Slot> slots_{};
    std::size_t count_ = 0;
};

using FlatU32Map = FlatIndex<false>;

template<bool Compact, class Row = std::uint32_t>
struct PopulationIndex {
    std::uint32_t id_lo = 0;
    const std::uint32_t* arr_data = nullptr;
    std::int32_t len = 0;
    bool valid = false;
    FlatIndex<Compact, Row> pos{};

    bool matches_header(std::uint32_t cur_id_lo, const std::uint32_t* cur_data,
                        std::int32_t cur_len) const noexcept {
        return valid && id_lo == cur_id_lo && arr_data == cur_data && len == cur_len;
    }

    bool rebuild(std::uint32_t cur_id_lo, const std::uint32_t* cur_data, std::int32_t cur_len) {
        valid = false;
        if (!cur_data || cur_len < 0 || static_cast<std::uint32_t>(cur_len) > pos.kEmpty) return false;
        pos.reset_capacity(static_cast<std::size_t>(cur_len));
        for (std::int32_t i = 0; i < cur_len; ++i) {
            if (!pos.insert_unique(cur_data[i], static_cast<std::uint32_t>(i), cur_data)) {
                pos.clear();
                return false;
            }
        }
        id_lo = cur_id_lo;
        arr_data = cur_data;
        len = cur_len;
        valid = true;
        return true;
    }

    void on_post_add(std::uint32_t cur_id_lo, const std::uint32_t* cur_data,
                     std::int32_t prev_len, std::int32_t new_len) {
        if (new_len == prev_len) return;
        if (prev_len >= 0 && new_len > prev_len && new_len - prev_len == 1 &&
            cur_data && valid && id_lo == cur_id_lo && len == prev_len) {
            if (pos.insert_unique(cur_data[prev_len], static_cast<std::uint32_t>(prev_len), cur_data)) {
                arr_data = cur_data;
                len = new_len;
                return;
            }
        }
        valid = false;
    }

    // Performs bit-exact swap-with-back removal in O(1); returns false if shadow is inconsistent.
    bool remove_o1(std::uint32_t cur_id_lo, std::uint32_t* cur_data, std::int32_t& io_len,
                   std::uint32_t pop_id) {
        if (!matches_header(cur_id_lo, cur_data, io_len)) {
            if (!rebuild(cur_id_lo, cur_data, io_len)) return false;
        }
        std::uint32_t idx = 0;
        if (!pos.find(pop_id, idx, cur_data) || idx >= static_cast<std::uint32_t>(io_len) ||
            cur_data[idx] != pop_id) {
            valid = false;
            return false;
        }
        const std::uint32_t last = static_cast<std::uint32_t>(io_len - 1);
        const std::uint32_t back = cur_data[last];
        // Backward shifting needs the old keys. Complete every fallible step
        // before changing the game's vector, including the moved tail's slot.
        if (!pos.erase(pop_id, cur_data) ||
            (idx != last && !pos.assign_existing(back, idx, cur_data))) {
            valid = false;
            return false;
        }
        cur_data[idx] = back;
        io_len = static_cast<std::int32_t>(last);
        len = io_len;
        return true;
    }
};

using ShadowIndex = PopulationIndex<false>;
using OffsetIndex = PopulationIndex<true>;
using NarrowIndex = PopulationIndex<true, std::uint16_t>;

// Runtime hook lifecycle (implemented in pop_set_fast.cpp).
bool prepare(unsigned char* base, bool enabled);
// Writes: out[0]=ig_o1_hits, out[1]=ig_fb, out[2]=mov_o1_hits, out[3]=mov_fb.
void stats(unsigned long long* out);

} // namespace v3::pop_set_fast
