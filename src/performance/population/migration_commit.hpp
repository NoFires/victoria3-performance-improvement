#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <vector>
#include "../scheduling/mp_state.hpp"
#ifdef V3_PROFILE
#include <iterator>
#include <windows.h>
#include "../scheduling/features.hpp"
#endif

namespace v3::migration_commit {

#ifdef V3_PROFILE
inline std::atomic<unsigned long long> sorted_skips{};
inline std::atomic<unsigned long long> order_reuses{};
inline std::atomic<unsigned long long> parallel_sorts{};
inline std::atomic<unsigned long long> rows_skipped{};
#endif

// Victoria 3 1.15.3 RVAs and layout constants (base 0x140000000).
constexpr std::uintptr_t rva_market_walk = 0x15997f0;
constexpr std::uintptr_t rva_market_walk_site = 0x14ec999;
constexpr std::uintptr_t rva_market_walk_ret = 0x14ec9a8;

constexpr std::uintptr_t rva_state_commit = 0x14ecae0;
constexpr std::uintptr_t rva_state_commit_site = 0x15a72b0;
constexpr std::uintptr_t rva_state_commit_ret = 0x15a72bf;

constexpr std::uintptr_t rva_calc_shares = 0x14ef070;
constexpr std::uintptr_t rva_calc_shares_site = 0x14ed4bb;
constexpr std::uintptr_t rva_calc_shares_ret = 0x14ed4cd;

constexpr std::uintptr_t rva_is_discrim = 0x14efab0;
constexpr std::uintptr_t rva_calc_pair_share = 0x14efcf0;
constexpr std::uintptr_t rva_prng_step = 0x14edcf0;
constexpr std::uintptr_t rva_insert_b1700 = 0x15b1700;
constexpr std::uintptr_t rva_ecae0_insert_arg6 = 0x14ed770;
constexpr std::uintptr_t rva_b1700_read_arg6 = 0x15b17bd;
constexpr std::uintptr_t rva_destroy_local_map = 0x158ce60;
constexpr std::uintptr_t rva_sort_out_small = 0x15a76f0;
constexpr std::uintptr_t rva_sort_out_large = 0x15a77c0;
constexpr std::uintptr_t rva_dst_culture_mult = 0xdcde70;
constexpr std::uintptr_t rva_state_pop_groups = 0xe91370;
constexpr std::uintptr_t rva_pop_size_pair = 0xe7a330;
constexpr std::uintptr_t rva_pop_can_migrate = 0xe805a0;
constexpr std::uintptr_t rva_lookup_state = 0x735760;
constexpr std::uintptr_t rva_pop_type_mod_key = 0x1716480;
constexpr std::uintptr_t rva_lookup_a218c0 = 0xa218c0;
constexpr std::uintptr_t rva_state_region_obj = 0xddaf00;
constexpr std::uintptr_t rva_culture_has_homeland = 0xb633f0;
constexpr std::uintptr_t rva_read_modifier = 0x850830;
constexpr std::uintptr_t rva_find_src_cult_pop = 0x680260;

constexpr std::uintptr_t rva_mp_flag = v3::mp_state::kRvaMpRole;
constexpr std::uintptr_t rva_cultures_tbl = 0x5cabfc0;
constexpr std::uintptr_t rva_null_culture = 0x5ca7800;
constexpr std::uintptr_t rva_countries_tbl = 0x5c3e220;
constexpr std::uintptr_t rva_null_country = 0x5ca8f60;
constexpr std::uintptr_t rva_states_tbl = 0x5c3fa90;
constexpr std::uintptr_t rva_null_state = 0x5ca9008;
constexpr std::uintptr_t rva_a218c0_tbl = 0x5cac900;
constexpr std::uintptr_t rva_null_a218c0 = 0x5c3e400;

constexpr std::uintptr_t rva_allocator = 0x5439dc0;
constexpr std::uintptr_t rva_alloc_vtable = 0x46ab458;
constexpr std::uintptr_t rva_alloc_fn = 0x67bfe0;
constexpr std::uintptr_t rva_free_fn = 0x67c020;
constexpr std::uintptr_t rva_local_map_sentinel = 0x546ba28;

constexpr std::uintptr_t rva_min_accept_key = 0x54550ec;
constexpr std::uintptr_t rva_default_accept = 0x5c45364;
constexpr std::uintptr_t rva_min_state_pop = 0x5c44528;
constexpr std::uintptr_t rva_min_move_frac = 0x5c44480;
constexpr std::uintptr_t rva_discrim_bonus = 0x5c444d0;
constexpr std::uintptr_t rva_homeland_bonus = 0x5c444f8;
constexpr std::uintptr_t rva_min_attr_diff = 0x5c44428;
constexpr std::uintptr_t rva_base_mig_mul = 0x5c44448;
constexpr std::uintptr_t rva_pop_mig_div = 0x5c444b8;

constexpr std::uint32_t expected_load_factor = 0x3f666666u; // 0.9f

// Offsets inside ctx / entities verified from 1.15.3 disassembly.
constexpr std::size_t off_ctx_country0 = 0x00;
constexpr std::size_t off_ctx_prng = 0x10;
constexpr std::size_t off_ctx_dst_map = 0x140;     // HashMap<KeyPair8, NativeVec<CState*>>, stride 0x28
constexpr std::size_t off_ctx_budget_map = 0x168;  // HashMap<u32 state_id, {i64 immig, i64 emig}>, stride 0x20
constexpr std::size_t off_ctx_accept_map = 0x190;  // HashMap<u32 country_id, Map12>, stride 0x38

constexpr std::size_t off_country0_market = 0x120;
constexpr std::size_t off_market_pop_index = 0x1580;

constexpr std::size_t off_state_id = 0x08;
constexpr std::size_t off_state_pop_active = 0x58;
constexpr std::size_t off_state_cult_list_data = 0xc78;
constexpr std::size_t off_state_cult_list_count = 0xc84;
constexpr std::size_t off_state_attraction = 0xc98;
constexpr std::size_t off_state_owner_id = 0xeb0;
constexpr std::size_t off_state_pop_a = 0x1240;
constexpr std::size_t off_state_pop_b = 0x1248;
constexpr std::size_t off_state_pop_c = 0x1250;
constexpr std::size_t off_state_cult_pop_map = 0x1390; // stride 0x18 (0x680260)
constexpr std::size_t off_state_mod_obj = 0x1928;

constexpr std::size_t off_country_id = 0x18;
constexpr std::size_t off_country_mod_obj = 0xa28;

constexpr std::size_t off_culture_id = 0x08;

constexpr std::size_t off_pop_id = 0x08;
constexpr std::size_t off_pop_type = 0x10;
constexpr std::size_t off_pop_state_id = 0x40;
constexpr std::size_t off_pop_culture_id = 0x48;
constexpr std::size_t off_pop_type_idx = 0x10;
constexpr std::size_t off_pop_type_flags = 0x40;

constexpr std::size_t off_a218c0_culture_id = 0x14;
constexpr std::size_t off_a218c0_state_id = 0x18;

constexpr std::size_t stride_map12 = 0x0c;
constexpr std::size_t stride_map18 = 0x18;
constexpr std::size_t stride_map20 = 0x20;
constexpr std::size_t stride_map28 = 0x28;
constexpr std::size_t stride_map38 = 0x38;

struct MapHeader {
    std::uintptr_t slots;
    std::int32_t count;
    std::uint32_t mask;
    std::uint8_t probe;
    std::uint8_t padding[3];
    std::uint32_t load;
    std::uintptr_t allocator;
};
static_assert(sizeof(MapHeader) == 32 && offsetof(MapHeader, allocator) == 24);

struct NativeVec {
    void* data;
    std::int32_t cap;
    std::int32_t count;
    void* alloc;
};
static_assert(sizeof(NativeVec) == 24 && offsetof(NativeVec, count) == 12 && offsetof(NativeVec, alloc) == 16);

struct AllocVtable {
    void* slot0;
    void* (*alloc)(void*, std::size_t, std::size_t);
    void (*free)(void*, void*);
};

struct InsertResult {
    unsigned char* slot;
    std::uint8_t inserted;
    std::uint8_t pad[7];
};
static_assert(sizeof(InsertResult) == 16);

struct DstShare {
    const unsigned char* dst;
    std::int64_t share;
};
static_assert(sizeof(DstShare) == 16);

struct MoveItem24 {
    const unsigned char* pop;
    std::int64_t move_amt;
    std::uint32_t dst_id;
    std::uint32_t pad;
};
static_assert(sizeof(MoveItem24) == 24 && offsetof(MoveItem24, dst_id) == 16);

struct MigRec32 {
    std::uint32_t pop_id;
    std::uint32_t src_id;
    std::uint32_t dst_id;
    std::uint32_t pad0;
    std::int64_t move_amt;
    std::uint32_t flags;
    std::uint32_t pad1;
};
static_assert(sizeof(MigRec32) == 32 && offsetof(MigRec32, move_amt) == 16 && offsetof(MigRec32, flags) == 24);

struct CultureTarget {
    std::uint32_t culture_id;
    std::uint32_t country_id;
    std::int32_t tiebreak;
};
static_assert(sizeof(CultureTarget) == 12);

struct EmigPop {
    const unsigned char* pop;
    std::int64_t avail;
    std::uint32_t culture_id;
    // The ID is only a sort key. After the sort joins, each row caches its eligibility.
    union {
        std::uint32_t pop_id;
        std::int32_t mig_state; // 0 = unchecked, 1 = allowed, -1 = blocked (0xe805a0 < 0)
    };
};
static_assert(sizeof(EmigPop) == 24);

// Exact 0x14ecdd7..0x14ecdee order. Compare copied values only, never the game objects.
inline constexpr auto emigrant_less = [](const EmigPop& a, const EmigPop& b) noexcept {
    if (a.culture_id != b.culture_id) return a.culture_id < b.culture_id;
    if (a.avail != b.avail) return a.avail < b.avail;
    return a.pop_id < b.pop_id;
};

#ifdef V3_PROFILE
constexpr std::size_t parallel_sort_min = 2048;
inline std::atomic_flag sorting{};

inline bool try_parallel_sort(std::vector<EmigPop>& rows) {
    // Markets can already run concurrently. Admit at most one extra worker.
    if (rows.size() < parallel_sort_min || sorting.test_and_set(std::memory_order_acquire)) return false;
    struct Release { ~Release() { sorting.clear(std::memory_order_release); } } release;
    struct Half {
        EmigPop* first;
        EmigPop* last;
        bool failed = false;
        void sort() noexcept {
            try { std::stable_sort(first, last, emigrant_less); }
            catch (const std::bad_alloc&) { failed = true; }
        }
    };
    auto* first = rows.data();
    auto* mid = first + rows.size() / 2;
    auto* last = first + rows.size();
    Half left{first, mid}, right{mid, last};
    auto work = CreateThreadpoolWork([](PTP_CALLBACK_INSTANCE, void* arg, PTP_WORK) {
        static_cast<Half*>(arg)->sort();
    }, &right, nullptr);
    if (!work) return false;
    SubmitThreadpoolWork(work);
    left.sort();
    WaitForThreadpoolWorkCallbacks(work, FALSE);
    CloseThreadpoolWork(work);
    // Let the caller restore the original PRNG before retrying the native path.
    if (left.failed || right.failed) throw std::bad_alloc{};
    if (emigrant_less(*mid, mid[-1])) std::inplace_merge(first, mid, last, emigrant_less);
    parallel_sorts.fetch_add(1, std::memory_order_relaxed);
    return true;
}
#endif

struct CultureRange {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
#ifdef V3_PROFILE
    std::uint32_t first = begin;
#endif
};

struct SortedDst {
    const unsigned char* dst;
    std::int64_t score_or_share;
    std::uint32_t dst_id;
    std::uint32_t input_index;
};
static_assert(sizeof(SortedDst) == 24);

#ifdef V3_PROFILE
struct DstOrder {
    static constexpr int capacity = 64;
    std::uint64_t included{};
    std::uint32_t culture{};
    std::int32_t count{};
    std::uint32_t ids[capacity]{};
    std::int64_t scores[capacity]{};
    std::uint8_t indices[capacity]{};
};
#endif

struct InnerMapSlot {
    MapHeader hdr{};
    bool has = false;
};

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

inline std::int64_t wrap_add_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
}

inline std::int64_t wrap_sub_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) - static_cast<std::uint64_t>(b));
}

inline std::int64_t wrap_mul_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) * static_cast<std::uint64_t>(b));
}

inline std::uint32_t fnv1a_4(std::uint32_t x) noexcept {
    std::uint32_t h = 0x811c9dc5u;
    h = (h ^ (x & 0xffu)) * 0x1000193u;
    h = (h ^ ((x >> 8) & 0xffu)) * 0x1000193u;
    h = (h ^ ((x >> 16) & 0xffu)) * 0x1000193u;
    h = (h ^ ((x >> 24) & 0xffu)) * 0x1000193u;
    return h;
}

inline std::uint32_t fnv1a_8(const void* key_bytes) noexcept {
    const auto* p = static_cast<const unsigned char*>(key_bytes);
    std::uint32_t h = 0x811c9dc5u;
    for (int i = 0; i < 8; ++i) {
        h = (h ^ p[i]) * 0x1000193u;
    }
    return h;
}

inline std::int32_t trunc_div_100000_i32(std::int64_t raw) noexcept {
    return static_cast<std::int32_t>(raw / 100000LL);
}

// Exact match to 0x14ed6b7..0x14ed6f5 / 0x14eff62..0x14effa0 / 0x14f0150..0x14f0190:
// half-away-from-zero rounding by 100000.
inline std::int64_t round_div_100000(std::int64_t x) noexcept {
    const std::int64_t adj = (x < 0) ? wrap_sub_i64(x, 50000LL) : wrap_add_i64(x, 50000LL);
    return adj / 100000LL;
}

// Exact match to 0x14ef9e9..0x14efa17: floor division by 100000 (toward -infinity).
inline std::int64_t floor_div_100000(std::int64_t x) noexcept {
    std::int64_t q = x / 100000LL;
    if (wrap_mul_i64(q, 100000LL) != x && x < 0) {
        --q;
    }
    return q;
}

// Exact UB-free replica of 0x14ef276..0x14ef30b / 0x14efdb3..0x14efec8:
// overflow-safe fixed-point multiply (a * b) / 100000.
inline std::int64_t fixed_mul_exact(std::int64_t a, std::int64_t b) noexcept {
    constexpr std::uint64_t kBias = 0xb504f333ULL;
    constexpr std::uint64_t kLim = 0x16a09e666ULL;
    if (static_cast<std::uint64_t>(a) + kBias <= kLim &&
        static_cast<std::uint64_t>(b) + kBias <= kLim) {
        return wrap_mul_i64(a, b) / 100000LL;
    }
    const std::int64_t hi = (a < b) ? b : a;
    const std::int64_t lo = (a > b) ? b : a;
    const std::int64_t q = hi / 100000LL;
    const std::int64_t rem = wrap_sub_i64(hi, wrap_mul_i64(q, 100000LL));
    const std::int64_t p1 = wrap_mul_i64(rem, lo) / 100000LL;
    const std::int64_t p2 = wrap_mul_i64(lo, q);
    return wrap_add_i64(p1, p2);
}

// Exact UB-free replica of 0x14ef8c5..0x14ef9b1 / 0x14f0055..0x14f0150:
// overflow-safe fixed-point divide (num * 100000) / den (returns 0xffffffffLL when den == 0).
inline std::int64_t fixed_div_exact(std::int64_t num, std::int64_t den) noexcept {
    if (den == 0) return 0xffffffffLL;
    constexpr std::uint64_t kBias = 0x53e2d6238da3ULL;
    constexpr std::uint64_t kLim = 0xa7c5ac471b46ULL;
    if (static_cast<std::uint64_t>(num) + kBias <= kLim) {
        return wrap_mul_i64(num, 100000LL) / den;
    }
    const std::int64_t abs_den =
        (den == std::numeric_limits<std::int64_t>::min()) ? den : (den < 0 ? -den : den);
    if (abs_den >= 0x2540be400LL) {
        const std::int64_t scaled_den = den / 100000LL;
        return num / scaled_den;
    }
    const std::int64_t q1 = num / 100000LL;
    const std::int64_t hi = wrap_mul_i64(q1, 100000LL);
    const std::int64_t lo = wrap_sub_i64(num, hi);
    const std::int64_t q2 = hi / den;
    const std::int64_t r2 = hi % den;
    const std::int64_t t1 = wrap_mul_i64(lo, 100000LL) / den;
    const std::int64_t t2 = wrap_mul_i64(r2, 100000LL) / den;
    const std::int64_t t3 = wrap_mul_i64(q2, 100000LL);
    return wrap_add_i64(wrap_add_i64(t1, t2), t3);
}

// Exact replica of 0x14edd4a..0x14edd95 country-local PRNG step (ctx+0x10).
inline std::int32_t next_prng_tiebreak(std::uint32_t* rng) noexcept {
    const std::uint32_t r8 = rng[0];
    std::uint32_t ecx = rng[1];
    rng[0] = r8 + 1u;
    ecx -= r8 * 0x4ad685b3u;
    std::uint32_t eax = (ecx >> 8) ^ ecx;
    eax += 0x68e31da4u;
    ecx = (eax << 8) ^ eax;
    eax = ecx * 0x1b56c4e9u;
    ecx = (eax >> 8) ^ eax;
    const std::uint32_t edx = ecx * 0x92d68ca2u;
    const std::uint32_t ebx = ((edx >> 8) ^ edx) & 0x7fffffffu;
    return static_cast<std::int32_t>(ebx);
}

inline bool valid_map_header(const void* map_ptr, std::uintptr_t expected_alloc,
                             std::size_t stride, MapHeader& out) noexcept {
    if (!map_ptr || (reinterpret_cast<std::uintptr_t>(map_ptr) & 7)) return false;
    std::memcpy(&out, static_cast<const unsigned char*>(map_ptr) + 8, sizeof(out));
    if (out.count < 0 || out.load != expected_load_factor ||
        out.allocator != expected_alloc || !out.slots || (out.slots & 3)) {
        return false;
    }
    if (out.count == 0) {
        if (out.mask == 0 && out.probe == 0) return true;
    } else if (out.mask == 0 || static_cast<std::uint32_t>(out.count) > out.mask) {
        return false;
    }
    if (out.mask > 0x3fffffffu || !std::has_single_bit(out.mask + 1u) ||
        out.probe != static_cast<std::uint8_t>(std::bit_width(out.mask) + 2)) {
        return false;
    }
    const std::size_t slot_count = static_cast<std::size_t>(out.mask) + out.probe + 2u;
    if (slot_count > std::numeric_limits<std::size_t>::max() / stride) return false;
    const std::size_t bytes = slot_count * stride;
    return out.slots <= std::numeric_limits<std::uintptr_t>::max() - bytes;
}

inline const unsigned char* probe_map38(const MapHeader& hdr, std::uint32_t key) noexcept {
    if (hdr.count <= 0) return nullptr;
    const auto* base = reinterpret_cast<const unsigned char*>(hdr.slots);
    const std::size_t idx = fnv1a_4(key) & hdr.mask;
    const auto* slot = base + idx * stride_map38;
    for (std::uint32_t d = 1; d <= hdr.probe && d <= slot[4]; ++d, slot += stride_map38) {
        if (load_u<std::uint32_t>(slot + 8) == key) return slot + 0x10;
    }
    return nullptr;
}

inline std::int32_t probe_map12(const MapHeader& hdr, std::uint32_t key,
                                std::int32_t default_val) noexcept {
    if (hdr.count <= 0) return default_val;
    const auto* base = reinterpret_cast<const unsigned char*>(hdr.slots);
    const std::size_t idx = fnv1a_4(key) & hdr.mask;
    const auto* slot = base + idx * stride_map12;
    for (std::uint32_t d = 1; d <= hdr.probe && d <= slot[0]; ++d, slot += stride_map12) {
        if (load_u<std::uint32_t>(slot + 4) == key) return load_u<std::int32_t>(slot + 8);
    }
    return default_val;
}

inline std::int64_t* probe_map20(const MapHeader& hdr, std::uint32_t key) noexcept {
    if (hdr.count <= 0) return nullptr;
    auto* base = reinterpret_cast<unsigned char*>(hdr.slots);
    const std::size_t idx = fnv1a_4(key) & hdr.mask;
    auto* slot = base + idx * stride_map20;
    for (std::uint32_t d = 1; d <= hdr.probe && d <= slot[4]; ++d, slot += stride_map20) {
        if (load_u<std::uint32_t>(slot + 8) == key) {
            return reinterpret_cast<std::int64_t*>(slot + 0x10);
        }
    }
    return nullptr;
}

inline const unsigned char* probe_map28(const MapHeader& hdr, const void* key8) noexcept {
    if (hdr.count <= 0) return nullptr;
    const auto* base = reinterpret_cast<const unsigned char*>(hdr.slots);
    const std::size_t idx = fnv1a_8(key8) & hdr.mask;
    const auto* slot = base + idx * stride_map28;
    const auto k0 = load_u<std::uint32_t>(key8);
    const auto k1 = load_u<std::uint32_t>(static_cast<const unsigned char*>(key8) + 4);
    for (std::uint32_t d = 1; d <= hdr.probe && d <= slot[4]; ++d, slot += stride_map28) {
        if (load_u<std::uint32_t>(slot + 8) == k0 && load_u<std::uint32_t>(slot + 12) == k1) {
            return slot;
        }
    }
    return nullptr;
}

inline const unsigned char* lookup_id_table(const void* table_ptr, std::uint32_t id,
                                            const void* fallback) noexcept {
    if (table_ptr) {
        const auto* tbl = static_cast<const unsigned char*>(table_ptr);
        const std::uint32_t cap = load_u<std::uint32_t>(tbl + 0x2c);
        const std::uint32_t idx = id & 0x00ffffffu;
        if (idx < cap) {
            const auto* arr = load_u<const unsigned char*>(tbl + 0x20);
            if (arr) {
                const auto* slot = arr + static_cast<std::size_t>(idx) * 16u;
                const auto* obj = load_u<const unsigned char*>(slot + 8);
                if (obj && load_u<std::uint32_t>(slot + 4) == (id & 0xff000000u)) {
                    return obj;
                }
            }
        }
    }
    return static_cast<const unsigned char*>(fallback);
}

inline bool validate_accept_map_full(const unsigned char* accept_map,
                                     std::uintptr_t expected_alloc,
                                     MapHeader& accept_hdr) noexcept {
    if (!valid_map_header(accept_map, expected_alloc, stride_map38, accept_hdr)) return false;
    if (accept_hdr.count > 0) {
        const auto* slot = reinterpret_cast<const unsigned char*>(accept_hdr.slots);
        const std::size_t total = static_cast<std::size_t>(accept_hdr.mask) + accept_hdr.probe + 1u;
        std::int32_t seen = 0;
        for (std::size_t i = 0; i < total && seen < accept_hdr.count; ++i, slot += stride_map38) {
            if (slot[4] == 0xff) return false;
            if (slot[4] == 0) continue;
            MapHeader inner{};
            if (!valid_map_header(slot + 0x10, expected_alloc, stride_map12, inner)) return false;
            ++seen;
        }
        if (seen != accept_hdr.count) return false;
    }
    return true;
}

template<typename Key, typename Val, std::size_t InitialCap = 256>
struct GenFlatMap {
    struct Entry {
        Key key{};
        std::uint32_t gen = 0;
        Val val{};
    };

    std::vector<Entry> table;
    std::uint32_t gen = 1;
    std::size_t size = 0;

    static std::size_t mix_key(std::uint32_t k) noexcept {
        return fnv1a_4(k);
    }
    static std::size_t mix_key(std::uint64_t k) noexcept {
        std::uint64_t x = k;
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdULL;
        x ^= x >> 33;
        x *= 0xc4ceb9fe1a85ec53ULL;
        x ^= x >> 33;
        return static_cast<std::size_t>(x);
    }

    void reset() noexcept {
        ++gen;
        if (gen == 0) {
            for (auto& e : table) e.gen = 0;
            gen = 1;
        }
        size = 0;
    }

    void rehash(std::size_t new_cap) {
        std::vector<Entry> next(new_cap);
        const std::size_t mask = new_cap - 1;
        for (const auto& e : table) {
            if (e.gen != gen) continue;
            std::size_t i = mix_key(e.key) & mask;
            while (next[i].gen == gen) i = (i + 1) & mask;
            next[i] = e;
        }
        table.swap(next);
    }

    Val* find(Key k) noexcept {
        if (table.empty()) return nullptr;
        const std::size_t mask = table.size() - 1;
        std::size_t i = mix_key(k) & mask;
        for (;;) {
            auto& e = table[i];
            if (e.gen != gen) return nullptr;
            if (e.key == k) return &e.val;
            i = (i + 1) & mask;
        }
    }

    Val& get_or_insert(Key k, bool& inserted) {
        if (table.empty()) table.resize(InitialCap);
        if ((size + 1) * 10 > table.size() * 7) {
            if (auto* existing = find(k)) {
                inserted = false;
                return *existing;
            }
            rehash(table.size() * 2);
        }
        const std::size_t mask = table.size() - 1;
        std::size_t i = mix_key(k) & mask;
        for (;;) {
            auto& e = table[i];
            if (e.gen != gen) {
                e.gen = gen;
                e.key = k;
                e.val = Val{};
                ++size;
                inserted = true;
                return e.val;
            }
            if (e.key == k) {
                inserted = false;
                return e.val;
            }
            i = (i + 1) & mask;
        }
    }
};

struct MarketCache {
    bool active = false;
    const unsigned char* validated_accept_map = nullptr;
    MapHeader accept_hdr{};

    // Market-scoped read-only caches (immutable across one 0x15997f0 call).
    GenFlatMap<std::uint64_t, std::int32_t, 512> country_min_accept;
    GenFlatMap<std::uint32_t, InnerMapSlot, 512> country_inner_map;
    GenFlatMap<std::uint64_t, std::uint8_t, 2048> discrim_cache;
    GenFlatMap<std::uint64_t, std::int64_t, 4096> dst_score_cache;
    GenFlatMap<std::uint64_t, std::uint64_t, 1024> state_90_cache;
    GenFlatMap<std::uint64_t, std::uint8_t, 4096> homeland_cache;
    GenFlatMap<std::uint64_t, std::uint8_t, 512> pop_block_cache;

    // Reusable per-state scratch buffers (zero steady-state heap churn).
    std::vector<EmigPop> emig_pops;
    GenFlatMap<std::uint32_t, CultureRange, 256> culture_ranges;
    std::vector<CultureTarget> culture_targets;
    std::vector<SortedDst> sorted_dsts;
#ifdef V3_PROFILE
    DstOrder dst_orders[8]{};
#endif
    std::vector<MigRec32> sort_scratch;

    void begin_market() noexcept {
        active = false;
        validated_accept_map = nullptr;
        accept_hdr = {};
        country_min_accept.reset();
        country_inner_map.reset();
        discrim_cache.reset();
        dst_score_cache.reset();
#ifdef V3_PROFILE
        for (auto& order : dst_orders) order.included = 0;
#endif
        state_90_cache.reset();
        homeland_cache.reset();
        pop_block_cache.reset();
        active = true;
    }

    void end_market() noexcept {
        active = false;
        validated_accept_map = nullptr;
    }
};

struct CommitGlobals {
    std::int64_t min_state_pop = 0;
    std::int64_t min_move_frac = 0;
    std::int64_t discrim_bonus = 0;
    std::int64_t homeland_bonus = 0;
    std::int64_t min_attr_diff = 0;
    std::int64_t base_mig_mul = 0;
    std::int64_t pop_mig_div = 0;
    std::uint16_t min_accept_key = 0;
    std::int32_t default_accept = 0;
};

struct CommitEnv {
    bool single_player = false;
    const void* cultures_tbl = nullptr;
    const void* null_culture = nullptr;
    const void* countries_tbl = nullptr;
    const void* null_country = nullptr;
    const void* states_tbl = nullptr;
    const void* null_state = nullptr;
    const void* a218c0_tbl = nullptr;
    const void* null_a218c0 = nullptr;
    std::uintptr_t expected_alloc = 0;
    std::uintptr_t local_map_sentinel = 0;
    CommitGlobals g{};

    const unsigned char* (*get_pop_groups)(const unsigned char* market_plus_1580,
                                           const unsigned char* src_state, void* user) = nullptr;
    void (*get_pop_size_pair)(const unsigned char* pop, std::int64_t& a, std::int64_t& b,
                              void* user) = nullptr;
    std::uint16_t (*get_pop_type_mod_key)(const unsigned char* pop_type, void* user) = nullptr;
    std::int64_t (*read_modifier)(const void* mod_map_plus10, std::uint16_t key, void* user) = nullptr;
    std::int32_t (*pop_can_migrate)(const unsigned char* pop, void* user) = nullptr;
    std::int64_t (*dst_culture_mult)(const unsigned char* dst_state, std::uint32_t culture_id,
                                     void* user) = nullptr;
    std::uint64_t (*get_state_90_key)(const unsigned char* state, void* user) = nullptr;
    bool (*culture_has_homeland)(const unsigned char* culture, std::uint64_t state_90_key,
                                 void* user) = nullptr;
    std::int64_t (*find_src_cult_pop)(const unsigned char* src_state, std::uint32_t culture_id,
                                      void* user) = nullptr;
    void (*insert_b1700)(unsigned char* local_map, InsertResult* out, std::uint32_t hash,
                         const std::uint32_t* key, const NativeVec* empty_vec, void* user) = nullptr;
    void (*destroy_local_map)(unsigned char* local_map, void* user) = nullptr;
    void (*sort_out_records)(MigRec32* first, std::int64_t count, MigRec32* buf,
                             std::int64_t buf_cap, void* user) = nullptr;
    void* (*native_alloc)(void* alloc_obj, std::size_t bytes, std::size_t align, void* user) = nullptr;
    void (*native_free)(void* alloc_obj, void* ptr, void* user) = nullptr;
    void* user = nullptr;
};

inline void* alloc_via_vtable(const CommitEnv& env, void* alloc_obj, std::size_t bytes) try {
    if (env.native_alloc) return env.native_alloc(alloc_obj, bytes, 8, env.user);
    if (!alloc_obj) return nullptr;
    auto* vtbl = load_u<const AllocVtable*>(alloc_obj);
    if (!vtbl || !vtbl->alloc) return nullptr;
    return vtbl->alloc(alloc_obj, bytes, 8);
} catch (const std::bad_alloc&) {
    return nullptr;
}

inline void free_via_vtable(const CommitEnv& env, void* alloc_obj, void* ptr) {
    if (!ptr) return;
    if (env.native_free) {
        env.native_free(alloc_obj, ptr, env.user);
        return;
    }
    if (!alloc_obj) return;
    auto* vtbl = load_u<const AllocVtable*>(alloc_obj);
    if (!vtbl || !vtbl->free) return;
    vtbl->free(alloc_obj, ptr);
}

// Exact inline replica of 0x14efcf0 arithmetic with pre-fetched homelands & src culture pop.
inline std::int64_t compute_pair_share_math(std::int64_t src_attr, std::int64_t dst_attr,
                                            bool src_discrim, bool dst_discrim,
                                            bool src_homeland, bool dst_homeland,
                                            std::int64_t src_cult_pop,
                                            const CommitGlobals& g) noexcept {
    std::int64_t src_mult = 100000LL;
    std::int64_t dst_mult = 100000LL;
    if (src_discrim) {
        if (!dst_discrim) dst_mult = wrap_add_i64(dst_mult, g.discrim_bonus);
    } else if (dst_discrim) {
        src_mult = wrap_add_i64(src_mult, g.discrim_bonus);
    }
    if (!src_homeland) {
        if (dst_homeland) dst_mult = wrap_add_i64(dst_mult, g.homeland_bonus);
    } else if (!dst_homeland) {
        src_mult = wrap_add_i64(src_mult, g.homeland_bonus);
    }

    const std::int64_t src_adj = fixed_mul_exact(src_attr, src_mult);
    const std::int64_t dst_adj = fixed_mul_exact(dst_attr, dst_mult);
    const std::int64_t diff = wrap_sub_i64(dst_adj, src_adj);
    if (diff <= g.min_attr_diff) return 0;

    const std::int64_t base_raw = fixed_mul_exact(diff, g.base_mig_mul);
    const std::int64_t base_part = round_div_100000(base_raw);

    const std::int64_t cult_pop_scaled = wrap_mul_i64(src_cult_pop, 100000LL);
    const std::int64_t pop_num = fixed_mul_exact(cult_pop_scaled, diff);
    const std::int64_t pop_scaled = fixed_div_exact(pop_num, g.pop_mig_div);
    const std::int64_t pop_part = round_div_100000(pop_scaled);

    const std::int64_t total = wrap_add_i64(base_part, pop_part);
    return (total > 0) ? total : 0;
}

inline bool ensure_accept_map_validated(MarketCache& mc, const unsigned char* accept_map,
                                        std::uintptr_t expected_alloc) noexcept {
    if (accept_map && mc.validated_accept_map == accept_map &&
        mc.accept_hdr.allocator == expected_alloc &&
        std::memcmp(&mc.accept_hdr, accept_map + 8, sizeof(MapHeader)) == 0) return true;
    // Both caches depend on the backing table. Only reset populated maps here (no allocation).
    mc.validated_accept_map = nullptr;
    if (mc.country_inner_map.size) mc.country_inner_map.reset();
    if (mc.discrim_cache.size) mc.discrim_cache.reset();
    MapHeader hdr{};
    if (!validate_accept_map_full(accept_map, expected_alloc, hdr)) return false;
    mc.validated_accept_map = accept_map;
    mc.accept_hdr = hdr;
    return true;
}

inline bool cached_is_discriminated(const CommitEnv& env, MarketCache& mc,
                                    const unsigned char* state, std::uint32_t culture_id) {
    const auto owner_id = load_u<std::uint32_t>(state + off_state_owner_id);
    const auto* country = lookup_id_table(env.countries_tbl, owner_id, env.null_country);
    const auto cid = load_u<std::uint32_t>(country + off_country_id);
    const std::uint64_t key = (static_cast<std::uint64_t>(cid) << 32) | culture_id;
    bool inserted = false;
    auto& cached = mc.discrim_cache.get_or_insert(key, inserted);
    if (!inserted) return cached != 0;

    bool min_ins = false;
    auto& min_accept = mc.country_min_accept.get_or_insert(
        reinterpret_cast<std::uintptr_t>(country), min_ins);
    if (min_ins) {
        const auto* mod_obj = load_u<const unsigned char*>(country + off_country_mod_obj);
        const std::int64_t raw = mod_obj ? env.read_modifier(mod_obj + 0x10, env.g.min_accept_key, env.user) : 0;
        min_accept = trunc_div_100000_i32(raw);
    }

    bool inner_ins = false;
    auto& inner_slot = mc.country_inner_map.get_or_insert(cid, inner_ins);
    if (inner_ins) {
        if (const auto* inner_ptr = probe_map38(mc.accept_hdr, cid)) {
            std::memcpy(&inner_slot.hdr, inner_ptr + 8, sizeof(MapHeader));
            inner_slot.has = true;
        } else {
            inner_slot.has = false;
        }
    }

    const std::int32_t acc = inner_slot.has
        ? probe_map12(inner_slot.hdr, culture_id, env.g.default_accept)
        : env.g.default_accept;
    const bool is_disc = (acc < min_accept);
    cached = is_disc ? 1u : 0u;
    return is_disc;
}

inline bool cached_has_homeland(const CommitEnv& env, MarketCache& mc,
                                const unsigned char* culture, std::uint32_t culture_id,
                                const unsigned char* state) {
    const auto state_id = load_u<std::uint32_t>(state + off_state_id);
    const std::uint64_t hkey = (static_cast<std::uint64_t>(state_id) << 32) | culture_id;
    bool ins = false;
    auto& cached = mc.homeland_cache.get_or_insert(hkey, ins);
    if (!ins) return cached != 0;

    bool s90_ins = false;
    auto& s90 = mc.state_90_cache.get_or_insert(reinterpret_cast<std::uintptr_t>(state), s90_ins);
    if (s90_ins) {
        s90 = env.get_state_90_key(state, env.user);
    }
    const bool ok = env.culture_has_homeland(culture, s90, env.user);
    cached = ok ? 1u : 0u;
    return ok;
}

// 0x14ef070: each surviving destination reuses its score slot for the final share.
// Failure leaves native output untouched. A partial cache entry invalidates this market.
inline bool compute_ef070_into_vec(const CommitEnv& env, MarketCache& mc,
                                   const unsigned char* culture,
                                   const unsigned char* src_state,
                                   std::int64_t rem_emig,
                                   const unsigned char* dst_vec_ptr,
                                   const unsigned char* accept_map,
                                   std::int64_t& total_out) try {
    if (!culture || !src_state || !dst_vec_ptr || !accept_map) return false;
    const auto* dst_data = load_u<const unsigned char* const*>(dst_vec_ptr);
    const auto dst_count = load_u<std::int32_t>(dst_vec_ptr + 12);
    if (dst_count < 0 || (dst_count > 0 && !dst_data)) return false;
    if (!ensure_accept_map_validated(mc, accept_map, env.expected_alloc)) return false;

    total_out = 0;
    mc.sorted_dsts.clear();
    if (dst_count == 0) return true;

    const auto culture_id = load_u<std::uint32_t>(culture + off_culture_id);
    const auto src_attr = load_u<std::int64_t>(src_state + off_state_attraction);

    // The input index preserves the stable order of ties without a temporary sort buffer.
    const auto precedes = [](const SortedDst& a, const SortedDst& b) noexcept {
        if (a.score_or_share != b.score_or_share) return a.score_or_share > b.score_or_share;
        if (a.dst_id != b.dst_id) return a.dst_id < b.dst_id;
        return a.input_index < b.input_index;
    };
#ifdef V3_PROFILE
    bool ordered = feature::combined_schedule();
    DstOrder* order = ordered && mc.active && dst_count >= 2 && dst_count <= DstOrder::capacity
        ? &mc.dst_orders[culture_id % std::size(mc.dst_orders)] : nullptr;
    bool reuse = order && order->included && order->culture == culture_id && order->count == dst_count;
    std::uint64_t included = 0;
#endif
    // Precompute sort score ONCE per unique (dst_id, culture_id) across the entire market.
    for (std::int32_t i = 0; i < dst_count; ++i) {
        const auto* dst = dst_data[i];
        const auto dst_id = load_u<std::uint32_t>(dst + off_state_id);
        const std::uint64_t skey = (static_cast<std::uint64_t>(dst_id) << 32) | culture_id;
        bool ins = false;
        auto& score = mc.dst_score_cache.get_or_insert(skey, ins);
        const auto dst_attr = load_u<std::int64_t>(dst + off_state_attraction);
        if (ins) {
            const auto mult = env.dst_culture_mult(dst, culture_id, env.user);
            score = fixed_mul_exact(dst_attr, mult);
        }
        // Preserve score-cache insertions. Stable sorting a subsequence keeps every surviving tie.
        if (dst_attr <= src_attr) continue;
        SortedDst item{dst, score, dst_id, static_cast<std::uint32_t>(i)};
#ifdef V3_PROFILE
        if (order) {
            const auto bit = 1ULL << i;
            included |= bit;
            if (reuse && (!(order->included & bit) || order->ids[i] != dst_id || order->scores[i] != score))
                reuse = false;
        }
        if (ordered && !mc.sorted_dsts.empty() && precedes(item, mc.sorted_dsts.back()))
            ordered = false;
#endif
        mc.sorted_dsts.push_back(item);
    }

#ifdef V3_PROFILE
    if (ordered) {
        if (mc.sorted_dsts.size() >= 2) sorted_skips.fetch_add(1, std::memory_order_relaxed);
    } else if (reuse) {
        // A subsequence of the previous stable order preserves ties. Always use current pointers.
        mc.sorted_dsts.clear();
        const auto n = std::popcount(order->included);
        for (int rank = 0; rank < n; ++rank) {
            const auto i = order->indices[rank];
            if (included & (1ULL << i))
                mc.sorted_dsts.push_back({dst_data[i], order->scores[i], order->ids[i], i});
        }
        order_reuses.fetch_add(1, std::memory_order_relaxed);
    } else
#endif
    {
        std::sort(mc.sorted_dsts.begin(), mc.sorted_dsts.end(), precedes);
#ifdef V3_PROFILE
        if (order) {
            order->included = included;
            order->culture = culture_id;
            order->count = dst_count;
            unsigned rank = 0;
            for (const auto& row : mc.sorted_dsts) {
                const auto i = row.input_index;
                order->ids[i] = row.dst_id;
                order->scores[i] = row.score_or_share;
                order->indices[rank++] = static_cast<std::uint8_t>(i);
            }
        }
#endif
    }

    bool have_src_meta = false;
    bool src_discrim = false;
    bool src_homeland = false;
    std::int64_t src_cult_pop = 0;
    std::int64_t total_unscaled = 0;

    for (auto& sd : mc.sorted_dsts) {
        const auto dst_attr = load_u<std::int64_t>(sd.dst + off_state_attraction);
        if (!have_src_meta) {
            src_discrim = cached_is_discriminated(env, mc, src_state, culture_id);
            src_homeland = cached_has_homeland(env, mc, culture, culture_id, src_state);
            src_cult_pop = env.find_src_cult_pop(src_state, culture_id, env.user);
            have_src_meta = true;
        }
        const bool dst_discrim = cached_is_discriminated(env, mc, sd.dst, culture_id);
        const bool dst_homeland = cached_has_homeland(env, mc, culture, culture_id, sd.dst);
        const std::int64_t share = compute_pair_share_math(
            src_attr, dst_attr, src_discrim, dst_discrim, src_homeland, dst_homeland,
            src_cult_pop, env.g);
        sd.score_or_share = share;
        total_unscaled = wrap_add_i64(total_unscaled, share);
    }

    // Exact 0x14ef8aa..0x14efa2c cap & floor-scale math.
    std::int64_t scale = 0;
    if (total_unscaled > 0) {
        const std::int64_t num = wrap_mul_i64(rem_emig, 100000LL);
        const std::int64_t den = wrap_mul_i64(total_unscaled, 100000LL);
        const std::int64_t ratio = (den == 0) ? 0xffffffffLL : fixed_div_exact(num, den);
        scale = (ratio < 100000LL) ? ratio : 100000LL;
    }

    std::int64_t out_sum = 0;
    for (auto& item : mc.sorted_dsts) {
        const std::int64_t scaled = floor_div_100000(wrap_mul_i64(scale, item.score_or_share));
        item.score_or_share = scaled;
        out_sum = wrap_add_i64(out_sum, scaled);
    }
    total_out = out_sum;
    return true;
} catch (const std::bad_alloc&) {
    mc.end_market();
    return false;
}

// Standalone 0x14ef070 fast path writing into native dst_shares vector via its allocator vtable.
inline bool run_ef070_fast(const CommitEnv& env, MarketCache& mc,
                           const unsigned char* culture,
                           const unsigned char* src_state,
                           std::int64_t rem_emig,
                           const unsigned char* dst_vec_ptr,
                           const unsigned char* accept_map,
                           std::int64_t* total_out_ptr,
                           unsigned char* dst_shares_vec_ptr) {
    if (!total_out_ptr || !dst_shares_vec_ptr) return false;
    auto* dst_vec = reinterpret_cast<NativeVec*>(dst_shares_vec_ptr);
    if (dst_vec->cap < 0 || !dst_vec->alloc) return false;

    std::int64_t total = 0;
    if (!compute_ef070_into_vec(env, mc, culture, src_state, rem_emig, dst_vec_ptr,
                                accept_map, total)) {
        return false;
    }

    const std::size_t n = mc.sorted_dsts.size();
    if (n > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) return false;
    const auto n32 = static_cast<std::int32_t>(n);

    void* data = dst_vec->data;
    if (n32 > dst_vec->cap) data = alloc_via_vtable(env, dst_vec->alloc, n * sizeof(DstShare));
    if (n && !data) return false;
    auto* out = static_cast<unsigned char*>(data);
    for (const auto& row : mc.sorted_dsts) {
        const DstShare share{row.dst, row.score_or_share};
        std::memcpy(out, &share, sizeof(share));
        out += sizeof(share);
    }
    if (n32 > dst_vec->cap) {
        dst_vec->count = 0;
        if (dst_vec->data) free_via_vtable(env, dst_vec->alloc, dst_vec->data);
        dst_vec->data = data;
        dst_vec->cap = n32;
    }
    dst_vec->count = n32;
    *total_out_ptr = total;
    return true;
}

inline std::int32_t grown_capacity(std::int32_t cap, std::int32_t required) noexcept {
    const auto grown = static_cast<std::int64_t>(static_cast<float>(cap) * 1.5f);
    if (grown > std::numeric_limits<std::int32_t>::max()) return 0;
    return std::max(required, static_cast<std::int32_t>(grown));
}

inline bool append_move_item24(const CommitEnv& env, NativeVec* vec, const MoveItem24& item) {
    if (!vec || vec->count < 0 || vec->count > vec->cap || (vec->cap && !vec->data)) return false;
    if (vec->count == vec->cap) {
        if (!vec->alloc || vec->count == std::numeric_limits<std::int32_t>::max()) return false;
        const auto new_cap = grown_capacity(vec->cap, vec->count + 1);
        if (!new_cap) return false;
        const std::size_t new_bytes = static_cast<std::size_t>(new_cap) * sizeof(MoveItem24);
        void* new_buf = alloc_via_vtable(env, vec->alloc, new_bytes);
        if (!new_buf) return false;
        if (vec->count > 0 && vec->data) {
            std::memcpy(new_buf, vec->data, static_cast<std::size_t>(vec->count) * sizeof(MoveItem24));
        }
        auto* arr = static_cast<MoveItem24*>(new_buf);
        arr[vec->count] = item;
        const std::int32_t next_count = vec->count + 1;
        vec->count = 0;
        if (vec->data) free_via_vtable(env, vec->alloc, vec->data);
        vec->data = new_buf;
        vec->cap = new_cap;
        vec->count = next_count;
        return true;
    }
    static_cast<MoveItem24*>(vec->data)[vec->count] = item;
    ++vec->count;
    return true;
}

inline void collect_emigrants(const CommitEnv& env, MarketCache& mc, const unsigned char* src_state,
                              const unsigned char* market, const MapHeader& dst_hdr, std::uint32_t* prng,
                              const std::uint32_t* cult_list_data, std::int32_t cult_list_count) {
    // Step 1 (0x14ecfbe..0x14ed26a): Build & stable-sort culture_targets with EXACT 0x14edcf0 PRNG.
    mc.emig_pops.clear();
    mc.culture_targets.clear();
    // Empty ranges mark target cultures until the sorted population fills them.
    mc.culture_ranges.reset();
    for (std::int32_t i = 0; i < cult_list_count; ++i) {
        const auto* link = lookup_id_table(env.a218c0_tbl, cult_list_data[i], env.null_a218c0);
        const auto st_id = load_u<std::uint32_t>(link + off_a218c0_state_id);
        const auto cult_id = load_u<std::uint32_t>(link + off_a218c0_culture_id);
        const auto* st = lookup_id_table(env.states_tbl, st_id, env.null_state);
        const auto country_id = load_u<std::uint32_t>(st + off_state_owner_id);
        const std::uint32_t key8[2] = {cult_id, country_id};
        if (probe_map28(dst_hdr, key8) != nullptr) {
            const std::int32_t tb = next_prng_tiebreak(prng);
            mc.culture_targets.push_back(CultureTarget{cult_id, country_id, tb});
            const auto* culture_ptr = lookup_id_table(env.cultures_tbl, cult_id, env.null_culture);
            const auto map_key = load_u<std::uint32_t>(culture_ptr + off_culture_id);
            bool ins = false;
            mc.culture_ranges.get_or_insert(map_key, ins);
        }
    }
    if (mc.culture_targets.empty()) return;

    // Exact 0x14ed077..0x14ed085 stable-sort: (tiebreak < signed, culture_id < unsigned).
    std::stable_sort(mc.culture_targets.begin(), mc.culture_targets.end(),
                     [](const CultureTarget& a, const CultureTarget& b) noexcept {
                         if (a.tiebreak != b.tiebreak) return a.tiebreak < b.tiebreak;
                         return a.culture_id < b.culture_id;
                     });

    // Step 2 (0x14eccfc..0x14ecece + hoisted 0x14ed629..0x14ed6a8):
    // Build, filter ONCE per pop (only target cultures!), stable-sort emig_pops, and index [begin, end).
    const auto* groups_vec = env.get_pop_groups(market + off_market_pop_index, src_state, env.user);
    if (groups_vec) {
        const auto* groups_data = load_u<const unsigned char*>(groups_vec);
        const auto groups_count = load_u<std::int32_t>(groups_vec + 12);
        for (std::int32_t gi = 0; gi < groups_count; ++gi) {
            const auto* inner = groups_data + static_cast<std::size_t>(gi) * 0x18u;
            const auto* pops = load_u<const unsigned char* const*>(inner);
            const auto pop_count = load_u<std::int32_t>(inner + 12);
            for (std::int32_t pi = 0; pi < pop_count; ++pi) {
                const auto* pop = pops[pi];
                const auto pop_cult = load_u<std::uint32_t>(pop + off_pop_culture_id);
                if (!mc.culture_ranges.find(pop_cult)) continue;

                const auto* pop_type = load_u<const unsigned char*>(pop + off_pop_type);
                if ((pop_type[off_pop_type_flags] >> 1) & 1u) continue;

                std::int64_t pa = 0, pb = 0;
                env.get_pop_size_pair(pop, pa, pb, env.user);
                const std::int64_t avail = wrap_add_i64(pa, pb);
                if (avail <= 0) continue;

                const auto pop_st_id = load_u<std::uint32_t>(pop + off_pop_state_id);
                const auto pop_type_idx = load_u<std::uint32_t>(pop_type + off_pop_type_idx);
                const std::uint64_t blk_key = (static_cast<std::uint64_t>(pop_st_id) << 32) | pop_type_idx;
                bool blk_ins = false;
                auto& blocked = mc.pop_block_cache.get_or_insert(blk_key, blk_ins);
                if (blk_ins) {
                    const auto* pop_st = lookup_id_table(env.states_tbl, pop_st_id, env.null_state);
                    const auto mod_key = env.get_pop_type_mod_key(pop_type, env.user);
                    const auto* mod_obj = load_u<const unsigned char*>(pop_st + off_state_mod_obj);
                    const std::int64_t v = mod_obj ? env.read_modifier(mod_obj + 0x10, mod_key, env.user) : 0;
                    blocked = (v > 0) ? 1u : 0u;
                }
                if (blocked) continue;

                const auto pop_id = load_u<std::uint32_t>(pop + off_pop_id);
                mc.emig_pops.push_back(EmigPop{pop, avail, pop_cult, pop_id});
            }
        }
    }

    if (mc.emig_pops.empty()) return;

#ifdef V3_PROFILE
    if (!env.single_player || !try_parallel_sort(mc.emig_pops))
#endif
        std::stable_sort(mc.emig_pops.begin(), mc.emig_pops.end(), emigrant_less);

    const auto count = static_cast<std::uint32_t>(mc.emig_pops.size());
    for (std::uint32_t i = 0; i < count; ) {
        const std::uint32_t cid = mc.emig_pops[i].culture_id;
        std::uint32_t j = i;
        do {
            mc.emig_pops[j++].mig_state = 0;
        } while (j < count && mc.emig_pops[j].culture_id == cid);
        *mc.culture_ranges.find(cid) = CultureRange{i, j};
        i = j;
    }
}

// Fast exact implementation of 0x14ecae0(src_state, ctx, out_vec).
// On false, the native caller must see the original PRNG, budgets and output.
inline bool run_ecae0_fast(const CommitEnv& env, MarketCache& mc,
                           const unsigned char* src_state,
                           unsigned char* ctx,
                           unsigned char* out_vec_ptr,
                           std::uint64_t& moves_done,
                           std::uint64_t& ef070_calls) {
    moves_done = 0;
    ef070_calls = 0;
    if (!src_state || !ctx || !out_vec_ptr) return false;

    // Exact early exits matching 0x14ecb2e..0x14ecb54 (before touching any maps).
    const std::int64_t pop_sum = wrap_add_i64(
        wrap_add_i64(load_u<std::int64_t>(src_state + off_state_pop_c),
                     load_u<std::int64_t>(src_state + off_state_pop_b)),
        load_u<std::int64_t>(src_state + off_state_pop_a));
    if (pop_sum < env.g.min_state_pop) return true;
    if (load_u<std::int64_t>(src_state + off_state_pop_active) <= 0) return true;

    MapHeader dst_hdr{}, budget_hdr{};
    if (!valid_map_header(ctx + off_ctx_dst_map, env.expected_alloc, stride_map28, dst_hdr) ||
        !valid_map_header(ctx + off_ctx_budget_map, env.expected_alloc, stride_map20, budget_hdr) ||
        !ensure_accept_map_validated(mc, ctx + off_ctx_accept_map, env.expected_alloc)) {
        return false;
    }

    auto* out_vec = reinterpret_cast<NativeVec*>(out_vec_ptr);
    if (out_vec->count < 0 || out_vec->cap < out_vec->count || !out_vec->alloc ||
        (out_vec->cap > 0 && !out_vec->data)) {
        return false;
    }

    const auto src_state_id = load_u<std::uint32_t>(src_state + off_state_id);
    std::int64_t* src_budget = probe_map20(budget_hdr, src_state_id);
    if (!src_budget) return false; // let vanilla log its missing-budget assert
    if (src_budget[1] <= 0) return true;

    const auto* country0 = load_u<const unsigned char*>(ctx + off_ctx_country0);
    if (!country0) return false;
    const auto* market = load_u<const unsigned char*>(country0 + off_country0_market);
    if (!market) return false;
    auto* prng = load_u<std::uint32_t*>(ctx + off_ctx_prng);
    if (!prng) return false;

    const auto cult_list_count = load_u<std::int32_t>(src_state + off_state_cult_list_count);
    const auto* cult_list_data = load_u<const std::uint32_t*>(src_state + off_state_cult_list_data);
    if (cult_list_count < 0 || (cult_list_count > 0 && !cult_list_data)) return false;
    if (cult_list_count == 0) return true;

    const auto initial_prng = prng[0];
    try {
        collect_emigrants(env, mc, src_state, market, dst_hdr, prng, cult_list_data, cult_list_count);
    } catch (const std::bad_alloc&) {
        prng[0] = initial_prng;
        mc.end_market();
        return false;
    }
    if (mc.emig_pops.empty()) return true;

    // Step 3 (0x14eced4..0x14ed962): Native local_map (rbp-0x18), keyed by culture_id [culture+8].
    alignas(8) unsigned char local_map[0x28]{};
    {
        MapHeader lh{};
        lh.slots = env.local_map_sentinel;
        lh.count = 0;
        lh.mask = 0;
        lh.probe = 0;
        lh.load = expected_load_factor;
        lh.allocator = env.expected_alloc;
        std::memcpy(local_map + 8, &lh, sizeof(lh));
    }
    struct LocalMapGuard {
        const CommitEnv& env;
        unsigned char* map;
        ~LocalMapGuard() { env.destroy_local_map(map, env.user); }
    } local_map_guard{env, local_map};

    const auto for_each_move = [&](auto visit) {
        const MapHeader lh = load_u<MapHeader>(local_map + 8);
        const auto* slots = reinterpret_cast<const unsigned char*>(lh.slots);
        const auto end = static_cast<std::size_t>(lh.mask) + lh.probe + 1u;
        for (std::size_t i = 0; i < end; ++i) {
            const auto* s = slots + i * stride_map28;
            if (s[4] == 0xff) break;
            if (s[4] == 0) continue;
            const auto* items = load_u<const MoveItem24*>(s + 0x10);
            const auto count = load_u<std::int32_t>(s + 0x1c);
            for (std::int32_t k = 0; k < count; ++k) visit(items[k]);
        }
    };
    // Each successful append below has exactly one matching pair of budget debits.
    const auto rollback = [&]() {
        if (moves_done) for_each_move([&](const MoveItem24& item) {
            auto* dst = probe_map20(budget_hdr, item.dst_id);
            dst[0] = wrap_add_i64(dst[0], item.move_amt);
            src_budget[1] = wrap_add_i64(src_budget[1], item.move_amt);
        });
        prng[0] = initial_prng;
        moves_done = ef070_calls = 0;
        return false;
    };

    for (const auto& ct : mc.culture_targets) {
        if (src_budget[1] <= 0) break;
        const auto* culture_ptr = lookup_id_table(env.cultures_tbl, ct.culture_id, env.null_culture);
        const auto map_key = load_u<std::uint32_t>(culture_ptr + off_culture_id);
        auto* range = mc.culture_ranges.find(map_key);
        if (!range || !range->end) continue; // No eligible pop at collection time.

        const std::uint32_t key8[2] = {ct.culture_id, ct.country_id};
        const auto* dst_slot = probe_map28(dst_hdr, key8);
        if (!dst_slot) continue;
        const auto* dst_vec_ptr = dst_slot + 0x10;
        if (load_u<std::int32_t>(dst_vec_ptr + 12) == 0) continue;

        std::int64_t total_shares = 0;
        ++ef070_calls;
        if (!compute_ef070_into_vec(env, mc, culture_ptr, src_state, src_budget[1],
                                    dst_vec_ptr, ctx + off_ctx_accept_map,
                                    total_shares)) {
            return rollback();
        }
        if (total_shares <= 0 || mc.sorted_dsts.empty()) continue;

        NativeVec* culture_bucket = nullptr;

        for (const auto& ds : mc.sorted_dsts) {
            const auto dst_id = load_u<std::uint32_t>(ds.dst + off_state_id);
            std::int64_t* dst_budget = probe_map20(budget_hdr, dst_id);
            if (!dst_budget) continue;
            std::int64_t rem_want = std::min(ds.score_or_share, dst_budget[0]);
            if (rem_want <= 0) continue;

#ifdef V3_PROFILE
            if (range->begin != range->first)
                rows_skipped.fetch_add(range->begin - range->first, std::memory_order_relaxed);
#endif
            // Only depleted or permanently blocked rows can leave this state's prefix.
            // A fractional transfer or threshold break must revisit the same pop next time.
            for (std::uint32_t idx = range->begin; idx < range->end; ++idx) {
                if (rem_want <= 0) break;
                auto& pe = mc.emig_pops[idx];
                if (pe.avail <= 0) continue;
                if (pe.mig_state == 0) {
                    pe.mig_state = (env.pop_can_migrate(pe.pop, env.user) >= 0) ? 1 : -1;
                }
                if (pe.mig_state < 0) {
                    if (env.single_player) range->begin = idx + 1;
                    continue;
                }

                // Exact 0x14ed6b2..0x14ed6fb per-j early-break check.
                if (pe.avail > rem_want) {
                    const std::int64_t thresh = round_div_100000(
                        wrap_mul_i64(pe.avail, env.g.min_move_frac));
                    if (rem_want < thresh) break;
                }

                const std::int64_t move_amt = (pe.avail < rem_want) ? pe.avail : rem_want;
                if (!culture_bucket) {
                    // Lazy insert ONCE on first actual move of this culture_target (preserving
                    // exact 0x15b1700 insertion/rehash/bucket order!).
                    NativeVec empty24{nullptr, 0, 0, reinterpret_cast<void*>(env.expected_alloc)};
                    InsertResult res{};
                    try {
                        env.insert_b1700(local_map, &res, fnv1a_4(map_key), &map_key, &empty24, env.user);
                    } catch (const std::bad_alloc&) {
                        return rollback();
                    }
                    if (!res.slot) return rollback();
                    culture_bucket = reinterpret_cast<NativeVec*>(res.slot + 0x10);
                }

                if (!append_move_item24(env, culture_bucket,
                                        MoveItem24{pe.pop, move_amt, dst_id, 0u})) {
                    return rollback();
                }
                rem_want = wrap_sub_i64(rem_want, move_amt);
                pe.avail = wrap_sub_i64(pe.avail, move_amt);
                if (env.single_player && pe.avail == 0) range->begin = idx + 1;
                src_budget[1] = wrap_sub_i64(src_budget[1], move_amt);
                dst_budget[0] = wrap_sub_i64(dst_budget[0], move_amt);
                ++moves_done;
            }
        }
    }

    // Step 4 (0x14ed968..0x14edb95): Drain local_map in exact bucket order into out_vec & sort.
    if (!moves_done) return true;
    const auto room = std::numeric_limits<std::int32_t>::max() - out_vec->count;
    if (moves_done > static_cast<std::uint64_t>(room)) return rollback();
    const auto final_count = out_vec->count + static_cast<std::int32_t>(moves_done);
    const auto new_cap = final_count > out_vec->cap ? grown_capacity(out_vec->cap, final_count) : out_vec->cap;
    if (!new_cap) return rollback();
    const auto half = (static_cast<std::size_t>(final_count) + 1) / 2;
    if (final_count > 32 && mc.sort_scratch.size() < half) {
        try {
            mc.sort_scratch.resize(half);
        } catch (const std::bad_alloc&) {
            return rollback();
        }
    }
    if (new_cap > out_vec->cap) {
        const std::size_t new_bytes = static_cast<std::size_t>(new_cap) * sizeof(MigRec32);
        void* new_buf = alloc_via_vtable(env, out_vec->alloc, new_bytes);
        if (!new_buf) return rollback();
        if (out_vec->count > 0) {
            std::memcpy(new_buf, out_vec->data, static_cast<std::size_t>(out_vec->count) * sizeof(MigRec32));
        }
        const std::int32_t saved_count = out_vec->count;
        out_vec->count = 0;
        if (out_vec->data) free_via_vtable(env, out_vec->alloc, out_vec->data);
        out_vec->data = new_buf;
        out_vec->cap = new_cap;
        out_vec->count = saved_count;
    }

    auto* dst_rec = static_cast<MigRec32*>(out_vec->data) + out_vec->count;
    for_each_move([&](const MoveItem24& item) {
        const auto pid = load_u<std::uint32_t>(item.pop + off_pop_id);
        *dst_rec++ = MigRec32{pid, src_state_id, item.dst_id, 0u, item.move_amt, 0u, 0u};
    });
    out_vec->count = final_count;
    if (final_count > 1) {
        env.sort_out_records(static_cast<MigRec32*>(out_vec->data), final_count,
                             mc.sort_scratch.empty() ? nullptr : mc.sort_scratch.data(),
                             static_cast<std::int64_t>(mc.sort_scratch.size()), env.user);
    }

    return true;
}

// Runtime hook lifecycle (implemented in migration_commit.cpp).
bool prepare(unsigned char* base, bool enabled);
#ifdef V3_PROFILE
unsigned long long skipped_rows() noexcept;
#endif
// Writes: out[0]=states_fast, out[1]=fallbacks, out[2]=moves_fast, out[3]=ef070_fast.
void stats(unsigned long long* out);

} // namespace v3::migration_commit
