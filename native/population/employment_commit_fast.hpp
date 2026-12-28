#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>

// Clean-room C++20 implementations inspired by MIT-licensed Victoria 3 hot-path
// ideas (jobs #43 fused sum, single-probe Robin Hood support lookup, dependents
// fixed-point round-trip elimination, and SIMD order-preserving erase_id),
// independently verified against Victoria 3 1.15.3 x64 instructions and ABI.
// Note: jobs #44 (0xe8927f) is intentionally excluded due to an apparent bug.
namespace v3::employment_commit_fast {

constexpr std::int64_t kFixedScale = 100000;
constexpr std::int64_t kMaxUnscaled = 0x53e2d6238da3LL;  // INT64_MAX / 100000
constexpr std::int64_t kMaxRatio = 0xb504f333LL;         // floor(sqrt(INT64_MAX))

// Bit-exact single-probe Robin Hood lookup matching 0xe79b80 layout:
//   +0x08: slots pointer (stride 0x18: +0x04 uint8 dist, +0x08 uint32 key, +0x10 void* val)
//   +0x10: int32 entry count
//   +0x14: int32 mask (power-of-two minus one, >= 0)
//   +0x18: uint8 max_dist (sentinel slot with dist==0xff sits at mask + 1 + max_dist)
inline void* support_map_lookup(const unsigned char* table, std::uint32_t key) noexcept {
    if (!table) return nullptr;
    std::int32_t count = 0;
    std::memcpy(&count, table + 0x10, sizeof(count));
    if (count <= 0) return nullptr;

    const unsigned char* slots = nullptr;
    std::int32_t mask = 0;
    std::uint8_t max_dist = 0;
    std::memcpy(&slots, table + 0x08, sizeof(slots));
    std::memcpy(&mask, table + 0x14, sizeof(mask));
    std::memcpy(&max_dist, table + 0x18, sizeof(max_dist));
    if (!slots || mask < 0) return nullptr;

    // Exact FNV-1a 32-bit over little-endian bytes of key (0xe79b93..0xe79bd0).
    std::uint32_t h = 0x811c9dc5u;
    h = (h ^ (key & 0xffu)) * 0x01000193u;
    h = (h ^ ((key >> 8) & 0xffu)) * 0x01000193u;
    h = (h ^ ((key >> 16) & 0xffu)) * 0x01000193u;
    h = (h ^ ((key >> 24) & 0xffu)) * 0x01000193u;

    const std::size_t idx =
        static_cast<std::size_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(h)) &
                                 static_cast<std::int64_t>(mask));
    const std::size_t end_idx =
        static_cast<std::size_t>(mask) + 1u + static_cast<std::size_t>(max_dist);
    const unsigned char* slot = slots + idx * 0x18u;
    const unsigned char* end_slot = slots + end_idx * 0x18u;
    std::uint8_t dist = 1u;
    while (slot < end_slot) {
        const std::uint8_t slot_dist = slot[4];
        if (slot_dist < dist || slot_dist == 0xffu) return nullptr;
        std::uint32_t slot_key = 0;
        std::memcpy(&slot_key, slot + 8, sizeof(slot_key));
        if (slot_key == key) {
            void* value = nullptr;
            std::memcpy(&value, slot + 0x10, sizeof(value));
            return value;
        }
        slot += 0x18u;
        ++dist;
        if (dist == 0u) return nullptr;
    }
    return nullptr;
}

// Fast-path validation for 0xe709e0:
//   vanilla computes (((s1 * 100000) * r9) / 100000 + s0 * 100000) * 100000 / r11.
// Returns false whenever sign, division, or overflow conditions require original fallback.
inline bool dependents_fast_calc(std::int64_t s0, std::int64_t s1,
                                 std::int64_t r9, std::int64_t r11,
                                 std::int64_t& out) noexcept {
    if (s0 < 0 || s1 < 0 || r9 < 0 || r9 > kMaxRatio || r11 <= 0 || s1 > kMaxUnscaled) {
        return false;
    }
    std::int64_t prod1 = 0;
    std::int64_t scaled0 = 0;
    std::int64_t total = 0;
    std::int64_t scaled_total = 0;
    if (__builtin_mul_overflow(s1, r9, &prod1) ||
        __builtin_mul_overflow(s0, kFixedScale, &scaled0) ||
        __builtin_add_overflow(scaled0, prod1, &total) ||
        __builtin_mul_overflow(total, kFixedScale, &scaled_total)) {
        return false;
    }
    out = scaled_total / r11;
    return true;
}

// Portable SSE2 first-match scan + order-preserving memmove matching 0x95b640.
// Returns 1 if an element was erased (decrementing count), 0 otherwise.
inline std::uint8_t erase_u32_first_sse2(std::uint32_t* data, std::int32_t& count,
                                         std::uint32_t target) noexcept {
    if (count <= 0 || !data) return 0;
    const __m128i needle = _mm_set1_epi32(static_cast<int>(target));
    std::int32_t i = 0;
    std::int32_t found = -1;
    for (; i + 4 <= count; i += 4) {
        const __m128i chunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i));
        const int mask = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(chunk, needle)));
        if (mask != 0) {
            found = i + __builtin_ctz(static_cast<unsigned>(mask));
            break;
        }
    }
    if (found < 0) {
        for (; i < count; ++i) {
            if (data[i] == target) {
                found = i;
                break;
            }
        }
    }
    if (found < 0) return 0;
    const std::int32_t tail = count - found - 1;
    if (tail > 0) {
        std::memmove(data + found, data + found + 1,
                     static_cast<std::size_t>(tail) * sizeof(std::uint32_t));
    }
    --count;
    return 1;
}

// Pop-DB slot bitset & paged lookup helper shared by jobs (#43) and support.
inline bool pop_db_has_id(const unsigned char* pop_db, std::uint32_t id) noexcept {
    if (!pop_db) return false;
    std::uint64_t cap = 0;
    const std::uint32_t* bits = nullptr;
    std::memcpy(&cap, pop_db + 0x18, sizeof(cap));
    std::memcpy(&bits, pop_db, sizeof(bits));
    if (!bits || id >= cap) return false;
    return ((bits[id >> 5] >> (id & 31u)) & 1u) != 0u;
}

inline const unsigned char* pop_db_lookup_paged(const unsigned char* pop_db,
                                                std::size_t pages_off,
                                                std::size_t stride,
                                                std::uint32_t id) noexcept {
    if (!pop_db_has_id(pop_db, id)) return nullptr;
    const unsigned char* const* pages = nullptr;
    std::memcpy(&pages, pop_db + pages_off, sizeof(pages));
    if (!pages) return nullptr;
    const unsigned char* page = pages[id >> 10];
    if (!page) return nullptr;
    return page + static_cast<std::size_t>(id & 0x3ffu) * stride;
}

// Fused pop-bucket accumulation and total sum matching jobs (#43, 0xa39bd0).
// Returns false if any index or pointer violates bounds (caller falls back to original).
template<typename PopSizeFn>
inline bool jobs_accumulate_fused(void* const* pops, std::int32_t pops_count,
                                  std::int64_t* buckets, std::int32_t buckets_count,
                                  std::int64_t& total_out, PopSizeFn&& read_size) noexcept {
    if (pops_count < 0 || buckets_count < 0) return false;
    if (pops_count > 0 && (!pops || !buckets)) return false;
    std::uint64_t total = 0;
    for (std::int32_t i = 0; i < pops_count; ++i) {
        const auto* pop = static_cast<const unsigned char*>(pops[i]);
        if (!pop) return false;
        const unsigned char* type_obj = nullptr;
        std::memcpy(&type_obj, pop + 0x10, sizeof(type_obj));
        if (!type_obj) return false;
        std::int32_t type_idx = -1;
        std::memcpy(&type_idx, type_obj + 0x10, sizeof(type_idx));
        if (type_idx < 0 || type_idx >= buckets_count) return false;
        const std::int64_t sz = read_size(const_cast<unsigned char*>(pop));
        buckets[type_idx] = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(buckets[type_idx]) + static_cast<std::uint64_t>(sz));
        total += static_cast<std::uint64_t>(sz);
    }
    total_out = static_cast<std::int64_t>(total);
    return true;
}

bool prepare(unsigned char* base, bool enabled);

}  // namespace v3::employment_commit_fast
