#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace v3::employment_soa_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaAdjustEmployment = 0x0bbd2d0u;
constexpr std::uintptr_t kRvaGateSig = 0x0bbd340u;
constexpr std::uintptr_t kRvaKeySig = 0x0bbd430u;
constexpr std::uintptr_t kRvaDefProfSig = 0x0bbd47eu;
constexpr std::uintptr_t kRvaCapSig = 0x0bbd538u;
constexpr std::uintptr_t kRvaDefaultProf = 0x5caac90u;
constexpr std::uintptr_t kRvaMpFlag = 0x5c9d578u;

// Verified 1.15.3 struct offsets for 0xbbd2d0.
constexpr std::size_t kPopFlagsOff = 0x00u;
constexpr std::size_t kPopSizeOff = 0x08u;
constexpr std::size_t kPopOut18Off = 0x18u;
constexpr std::size_t kPopOut20Off = 0x20u;
constexpr std::size_t kPopWorkplaceOff = 0x28u;
constexpr std::size_t kPopProfOff = 0x30u;
constexpr std::size_t kWorkplaceBuildingIdOff = 0x44u;

constexpr std::size_t kJobCurrentOff = 0x10u;
constexpr std::size_t kJobTargetOff = 0x18u;
constexpr std::size_t kJobCapBaseOff = 0x20u;
constexpr std::size_t kJobBuildingOff = 0x30u;
constexpr std::size_t kJobProfOff = 0x38u;
constexpr std::size_t kJobMaxFireFracOff = 0x58u;

constexpr std::size_t kBuildingIdOff = 0x10u;
constexpr std::size_t kBuildingTypeOff = 0xf0u;
constexpr std::size_t kBtSubOff = 0x168u;
constexpr std::size_t kBtSubFlagsOff = 0x40u;
constexpr std::size_t kBtAltProfOff = 0x4d8u;

constexpr std::int64_t kFixedOne = 100000LL;
constexpr std::int64_t kFixedHalf = 50000LL;
constexpr std::int64_t kMagicDiv100k = 0x29f16b11c6d1e109LL;
constexpr std::uint32_t kInvalidIndex = 0xffffffffu;

// Per-worker dynamic scratch caps (0 B static BSS; bounds peak memory on 16 GB systems).
constexpr std::uint32_t kMaxPopCap = 65536u;
constexpr std::uint32_t kMaxJobCap = 16384u;
constexpr std::uint32_t kMaxHashCap = 131072u;
constexpr std::int32_t kMinPeopleFast = 32;
constexpr std::uint32_t kMinActiveJobsFast = 2u;

// Native PdxArray view header (16 bytes).
template <typename T>
struct ArrayView {
    T* const* data = nullptr;
    std::int32_t capacity = 0;
    std::int32_t count = 0;
};
static_assert(sizeof(ArrayView<unsigned char>) == 16);

template <typename T>
inline T load_u(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template <typename T>
inline void store_u(void* p, T v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

inline std::int64_t add_wrap_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
}

inline std::int64_t sub_wrap_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) - static_cast<std::uint64_t>(b));
}

inline std::int64_t mul_wrap_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) * static_cast<std::uint64_t>(b));
}

// Exact replica of `imul 0x29f16b11c6d1e109; sar rdx, 14; shr rax, 63; add rdx, rax`.
inline std::int64_t div_100k_trunc(std::int64_t x) noexcept {
    __extension__ using i128 = __int128;
    const auto hi = static_cast<std::int64_t>((static_cast<i128>(x) * static_cast<i128>(kMagicDiv100k)) >> 64);
    return (hi >> 14) + static_cast<std::int64_t>(static_cast<std::uint64_t>(hi) >> 63);
}

// Exact replica of 0xbbd35d..0xbbd404 (`(current - target) * 100000 / current`).
// Caller ensures `current != 0 && current > target`. Returns false on signed division overflow.
inline bool calc_fire_ratio(std::int64_t current, std::int64_t target, std::int64_t& out) noexcept {
    if (current == 0 || current <= target) return false;
    const std::int64_t diff = sub_wrap_i64(current, target);
    const std::uint64_t shifted = static_cast<std::uint64_t>(diff) + 0x53e2d6238da3ULL;
    if (shifted <= 0xa7c5ac471b46ULL) {
        out = (diff * kFixedOne) / current;
        return true;
    }
    if (current == INT64_MIN) return false;
    const std::int64_t abs_cur = (current < 0) ? -current : current;
    if (abs_cur >= 0x2540be400LL) {
        const std::int64_t q = div_100k_trunc(current);
        if (q == 0 || (diff == INT64_MIN && q == -1)) return false;
        out = diff / q;
        return true;
    }
    const std::int64_t k = div_100k_trunc(diff);
    const std::int64_t c = mul_wrap_i64(k, kFixedOne);
    const std::int64_t rem_diff = sub_wrap_i64(diff, c);
    if (c == INT64_MIN && current == -1) return false;
    const std::int64_t q1 = c / current;
    const std::int64_t r1 = c % current;
    const std::int64_t t1_num = mul_wrap_i64(rem_diff, kFixedOne);
    const std::int64_t t2_num = mul_wrap_i64(r1, kFixedOne);
    if ((t1_num == INT64_MIN && current == -1) || (t2_num == INT64_MIN && current == -1)) return false;
    const std::int64_t t1 = t1_num / current;
    const std::int64_t t2 = t2_num / current;
    const std::int64_t t3 = mul_wrap_i64(q1, kFixedOne);
    out = add_wrap_i64(add_wrap_i64(t1, t2), t3);
    return true;
}

// Exact replica of 0xbbd492..0xbbd531 and 0xbbd549..0xbbd5f7 (multiply scaled LHS by RHS,
// divide by 100000, round half-away-from-zero, divide by 100000).
inline std::int64_t mul_div_100k_round(std::int64_t scaled_lhs, std::int64_t rhs) noexcept {
    const bool fast_l = (static_cast<std::uint64_t>(scaled_lhs) + 0xb504f333ULL) <= 0x16a09e666ULL;
    const bool fast_r = (static_cast<std::uint64_t>(rhs) + 0xb504f333ULL) <= 0x16a09e666ULL;
    std::int64_t prod = 0;
    if (fast_l && fast_r) {
        prod = div_100k_trunc(mul_wrap_i64(scaled_lhs, rhs));
    } else {
        const std::int64_t hi_arg = (rhs < scaled_lhs) ? scaled_lhs : rhs;
        const std::int64_t lo_arg = (rhs > scaled_lhs) ? scaled_lhs : rhs;
        const std::int64_t q = div_100k_trunc(hi_arg);
        const std::int64_t rem = sub_wrap_i64(hi_arg, mul_wrap_i64(q, kFixedOne));
        prod = add_wrap_i64(div_100k_trunc(mul_wrap_i64(rem, lo_arg)), mul_wrap_i64(q, lo_arg));
    }
    const std::int64_t adj = (prod < 0) ? sub_wrap_i64(prod, kFixedHalf) : add_wrap_i64(prod, kFixedHalf);
    return div_100k_trunc(adj);
}

inline std::uint32_t next_pow2_u32(std::uint32_t x) noexcept {
    std::uint32_t p = 16u;
    while (p < x) {
        if (p >= kMaxHashCap) return kMaxHashCap;
        p <<= 1u;
    }
    return p;
}

inline std::uint32_t hash_u32(std::uint32_t x) noexcept {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

inline std::uint32_t hash_building_prof(std::uint32_t building_id, const void* prof) noexcept {
    std::uint64_t h = static_cast<std::uint64_t>(building_id) * 0x9e3779b97f4a7c15ULL;
    h ^= reinterpret_cast<std::uintptr_t>(prof) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
    h = (h ^ (h >> 27)) * 0x94d049bb133111ebULL;
    return static_cast<std::uint32_t>(h ^ (h >> 31));
}

template <typename T>
inline bool ensure_malloc_cap(T*& ptr, std::uint32_t& cap, std::uint32_t need) noexcept {
    if (need <= cap) return true;
    T* const np = static_cast<T*>(std::realloc(ptr, static_cast<std::size_t>(need) * sizeof(T)));
    if (!np) return false;
    ptr = np;
    cap = need;
    return true;
}

// Unlimited-bucket (up to kMaxPopCap), generation-stamped flat CSR SoA index grouped by
// building_id. Strictly preserves original forward pop order inside every building group.
// Zero static BSS; intended as one reusable instance per worker thread.
class FlatPopCsr {
public:
    struct GroupView {
        unsigned char* const* pops = nullptr;
        const void* const* profs = nullptr;
        const std::uint8_t* flags = nullptr;
        std::uint32_t count = 0;
    };

    FlatPopCsr() noexcept = default;
    ~FlatPopCsr() noexcept { release(); }

    FlatPopCsr(const FlatPopCsr&) = delete;
    FlatPopCsr& operator=(const FlatPopCsr&) = delete;

    void release() noexcept {
        std::free(slots_);
        std::free(group_begin_);
        std::free(group_count_);
        std::free(group_cursor_);
        std::free(pop_group_);
        std::free(pop_ptrs_);
        std::free(profs_);
        std::free(flags_);
        slots_ = nullptr;
        group_begin_ = group_count_ = group_cursor_ = pop_group_ = nullptr;
        pop_ptrs_ = nullptr;
        profs_ = nullptr;
        flags_ = nullptr;
        hash_cap_ = pop_cap_ = gen_ = group_total_ = 0u;
    }

    bool build(unsigned char* const* src_pops, std::uint32_t count) noexcept {
        group_total_ = 0u;
        if (count == 0u) return true;
        if (!src_pops || count > kMaxPopCap) return false;

        // Guarantee hash load factor <= 0.5 for any number of distinct building IDs <= count.
        const std::uint32_t need_hash = next_pow2_u32(count * 2u);
        if (need_hash > kMaxHashCap || need_hash < count) return false;
        const bool grew_hash = (need_hash > hash_cap_);
        if (!ensure_malloc_cap(slots_, hash_cap_, need_hash)) return false;
        if (grew_hash) {
            std::memset(slots_, 0, static_cast<std::size_t>(hash_cap_) * sizeof(HashSlot));
            gen_ = 1u;
        } else {
            ++gen_;
            if (gen_ == 0u) {
                std::memset(slots_, 0, static_cast<std::size_t>(hash_cap_) * sizeof(HashSlot));
                gen_ = 1u;
            }
        }

        if (count > pop_cap_) {
            const std::uint32_t new_cap = (count < 256u) ? 256u : count;
            if (!ensure_pop_buffers(new_cap)) return false;
        }

        const std::uint32_t mask = hash_cap_ - 1u;
        std::uint32_t groups = 0u;

        // Pass 1: validate pointers, assign building_id -> group, count group sizes.
        for (std::uint32_t i = 0u; i < count; ++i) {
            unsigned char* const pop = src_pops[i];
            if (!pop) return false;
            const auto* const workplace = load_u<const unsigned char*>(pop + kPopWorkplaceOff);
            if (!workplace) return false;
            const std::uint32_t b_id = load_u<std::uint32_t>(workplace + kWorkplaceBuildingIdOff);

            std::uint32_t pos = hash_u32(b_id) & mask;
            for (;;) {
                HashSlot& slot = slots_[pos];
                if (slot.gen != gen_) {
                    slot.gen = gen_;
                    slot.key = b_id;
                    slot.group = groups;
                    group_count_[groups] = 1u;
                    pop_group_[i] = groups;
                    ++groups;
                    break;
                }
                if (slot.key == b_id) {
                    const std::uint32_t g = slot.group;
                    ++group_count_[g];
                    pop_group_[i] = g;
                    break;
                }
                pos = (pos + 1u) & mask;
            }
        }

        // Prefix sum for contiguous building groups.
        std::uint32_t running = 0u;
        for (std::uint32_t g = 0u; g < groups; ++g) {
            group_begin_[g] = running;
            group_cursor_[g] = running;
            running += group_count_[g];
        }

        // Pass 2: scatter forward so original pop order is preserved within each group.
        for (std::uint32_t i = 0u; i < count; ++i) {
            unsigned char* const pop = src_pops[i];
            const std::uint32_t dst = group_cursor_[pop_group_[i]]++;
            pop_ptrs_[dst] = pop;
            profs_[dst] = load_u<const void*>(pop + kPopProfOff);
            flags_[dst] = static_cast<std::uint8_t>(pop[kPopFlagsOff] & 1u);
        }

        group_total_ = groups;
        return true;
    }

    GroupView find(std::uint32_t building_id) const noexcept {
        if (group_total_ == 0u || !slots_) return {};
        const std::uint32_t mask = hash_cap_ - 1u;
        std::uint32_t pos = hash_u32(building_id) & mask;
        for (;;) {
            const HashSlot& slot = slots_[pos];
            if (slot.gen != gen_) return {};
            if (slot.key == building_id) {
                const std::uint32_t g = slot.group;
                const std::uint32_t begin = group_begin_[g];
                return {pop_ptrs_ + begin, profs_ + begin, flags_ + begin, group_count_[g]};
            }
            pos = (pos + 1u) & mask;
        }
    }

    std::uint32_t group_count() const noexcept { return group_total_; }

private:
    struct HashSlot {
        std::uint32_t gen;
        std::uint32_t key;
        std::uint32_t group;
    };

    bool ensure_pop_buffers(std::uint32_t need) noexcept {
        std::uint32_t c1 = pop_cap_, c2 = pop_cap_, c3 = pop_cap_, c4 = pop_cap_;
        std::uint32_t c5 = pop_cap_, c6 = pop_cap_, c7 = pop_cap_;
        const bool ok =
            ensure_malloc_cap(group_begin_, c1, need) &&
            ensure_malloc_cap(group_count_, c2, need) &&
            ensure_malloc_cap(group_cursor_, c3, need) &&
            ensure_malloc_cap(pop_group_, c4, need) &&
            ensure_malloc_cap(pop_ptrs_, c5, need) &&
            ensure_malloc_cap(profs_, c6, need) &&
            ensure_malloc_cap(flags_, c7, need);
        if (ok) pop_cap_ = need;
        return ok;
    }

    HashSlot* slots_ = nullptr;
    std::uint32_t* group_begin_ = nullptr;
    std::uint32_t* group_count_ = nullptr;
    std::uint32_t* group_cursor_ = nullptr;
    std::uint32_t* pop_group_ = nullptr;
    unsigned char** pop_ptrs_ = nullptr;
    const void** profs_ = nullptr;
    std::uint8_t* flags_ = nullptr;
    std::uint32_t hash_cap_ = 0u;
    std::uint32_t pop_cap_ = 0u;
    std::uint32_t gen_ = 0u;
    std::uint32_t group_total_ = 0u;
};

// Reusable (building_id, prof) -> first_job_idx open-addressing index for the next stage
// (0xbbe860: 0xbbf2a0 & 0xbbf614). First inserted index wins; zero static BSS.
class FlatJobIndex {
public:
    FlatJobIndex() noexcept = default;
    ~FlatJobIndex() noexcept { release(); }

    FlatJobIndex(const FlatJobIndex&) = delete;
    FlatJobIndex& operator=(const FlatJobIndex&) = delete;

    void release() noexcept {
        std::free(slots_);
        slots_ = nullptr;
        cap_ = 0u;
        gen_ = 0u;
        count_ = 0u;
    }

    bool reset(std::uint32_t expected_jobs) noexcept {
        if (expected_jobs > kMaxJobCap) return false;
        const std::uint32_t need = next_pow2_u32(expected_jobs == 0u ? 16u : expected_jobs * 2u);
        if (need > kMaxHashCap) return false;
        const bool grew = (need > cap_);
        if (!ensure_malloc_cap(slots_, cap_, need)) return false;
        if (grew) {
            std::memset(slots_, 0, static_cast<std::size_t>(cap_) * sizeof(Slot));
            gen_ = 1u;
        } else {
            ++gen_;
            if (gen_ == 0u) {
                std::memset(slots_, 0, static_cast<std::size_t>(cap_) * sizeof(Slot));
                gen_ = 1u;
            }
        }
        count_ = 0u;
        return true;
    }

    bool insert_first(std::uint32_t building_id, const void* prof, std::uint32_t job_idx) noexcept {
        if (!slots_ || count_ >= cap_ / 2u) return false;
        const std::uint32_t mask = cap_ - 1u;
        std::uint32_t pos = hash_building_prof(building_id, prof) & mask;
        for (;;) {
            Slot& s = slots_[pos];
            if (s.gen != gen_) {
                s.gen = gen_;
                s.building_id = building_id;
                s.prof = prof;
                s.job_idx = job_idx;
                ++count_;
                return true;
            }
            if (s.building_id == building_id && s.prof == prof) {
                return true; // Preserve first matching job index (exact 0xbbf2a0 semantics).
            }
            pos = (pos + 1u) & mask;
        }
    }

    std::uint32_t find(std::uint32_t building_id, const void* prof) const noexcept {
        if (!slots_ || count_ == 0u) return kInvalidIndex;
        const std::uint32_t mask = cap_ - 1u;
        std::uint32_t pos = hash_building_prof(building_id, prof) & mask;
        for (;;) {
            const Slot& s = slots_[pos];
            if (s.gen != gen_) return kInvalidIndex;
            if (s.building_id == building_id && s.prof == prof) return s.job_idx;
            pos = (pos + 1u) & mask;
        }
    }

private:
    struct Slot {
        std::uint32_t gen;
        std::uint32_t building_id;
        const void* prof;
        std::uint32_t job_idx;
    };

    Slot* slots_ = nullptr;
    std::uint32_t cap_ = 0u;
    std::uint32_t gen_ = 0u;
    std::uint32_t count_ = 0u;
};

// Pure core replica of 0xbbd2d0 using hoisted per-job invariants and FlatPopCsr.
// Validates inputs and overflow conditions before the first write to any pop.
inline bool adjust_employment_soa(const ArrayView<unsigned char>& people,
                                  const ArrayView<unsigned char>& jobs,
                                  FlatPopCsr& csr,
                                  const void* default_prof,
                                  std::uint32_t* active_out = nullptr) noexcept {
    if (people.count < 0 || people.count > people.capacity ||
        jobs.count < 0 || jobs.count > jobs.capacity) {
        return false;
    }
    if (people.count == 0 || jobs.count == 0) {
        if (active_out) *active_out = 0u;
        return true;
    }
    if (!people.data || !jobs.data ||
        static_cast<std::uint32_t>(people.count) > kMaxPopCap ||
        static_cast<std::uint32_t>(jobs.count) > kMaxJobCap) {
        return false;
    }

    // Pre-validate job entries & count active jobs before touching CSR or pops.
    std::uint32_t active_jobs = 0u;
    for (std::int32_t j = 0; j < jobs.count; ++j) {
        const unsigned char* const job = jobs.data[j];
        if (!job) return false;
        const std::int64_t current = load_u<std::int64_t>(job + kJobCurrentOff);
        if (current == 0) continue;
        const std::int64_t target = load_u<std::int64_t>(job + kJobTargetOff);
        if (current <= target) continue;
        std::int64_t ratio = 0;
        if (!calc_fire_ratio(current, target, ratio)) return false;
        if (!load_u<const unsigned char*>(job + kJobBuildingOff)) return false;
        ++active_jobs;
    }
    if (active_out) *active_out = active_jobs;
    if (active_jobs == 0u) return true;

    if (!csr.build(people.data, static_cast<std::uint32_t>(people.count))) return false;

    for (std::int32_t j = 0; j < jobs.count; ++j) {
        const unsigned char* const job = jobs.data[j];
        const std::int64_t current = load_u<std::int64_t>(job + kJobCurrentOff);
        if (current == 0) continue;
        const std::int64_t target = load_u<std::int64_t>(job + kJobTargetOff);
        if (current <= target) continue;

        std::int64_t fire_ratio = 0;
        (void)calc_fire_ratio(current, target, fire_ratio);

        const auto* const building = load_u<const unsigned char*>(job + kJobBuildingOff);
        const std::uint32_t building_id = load_u<std::uint32_t>(building + kBuildingIdOff);
        const auto group = csr.find(building_id);
        if (group.count == 0u) continue;

        // Hoist per-job profession and max-fire-cap invariants out of the inner pop loop.
        const void* const job_prof = load_u<const void*>(job + kJobProfOff);
        bool alt_ready = false;
        const void* alt_prof = nullptr;

        const std::int64_t max_fire_frac = load_u<std::int64_t>(job + kJobMaxFireFracOff);
        const bool has_cap = (max_fire_frac < kFixedOne);
        const std::int64_t fire_cap = has_cap
            ? mul_div_100k_round(mul_wrap_i64(load_u<std::int64_t>(job + kJobCapBaseOff), kFixedOne),
                                 max_fire_frac)
            : 0LL;

        for (std::uint32_t i = 0u; i < group.count; ++i) {
            if (group.profs[i] != job_prof) {
                if ((group.flags[i] & 1u) == 0u) continue;
                if (!alt_ready) {
                    alt_ready = true;
                    const auto* const bt = load_u<const unsigned char*>(building + kBuildingTypeOff);
                    const auto* const sub = bt ? load_u<const unsigned char*>(bt + kBtSubOff) : nullptr;
                    if (sub) {
                        const std::uint32_t sub_flags = load_u<std::uint32_t>(sub + kBtSubFlagsOff);
                        alt_prof = ((sub_flags >> 10) & 1u) != 0u
                            ? load_u<const void*>(bt + kBtAltProfOff)
                            : default_prof;
                    } else {
                        alt_prof = nullptr;
                    }
                }
                if (!alt_prof || job_prof != alt_prof) continue;
            }
            unsigned char* const pop = group.pops[i];
            const std::int64_t pop_size = load_u<std::int64_t>(pop + kPopSizeOff);
            const std::int64_t fired = mul_div_100k_round(mul_wrap_i64(pop_size, kFixedOne), fire_ratio);
            store_u<std::int64_t>(pop + kPopOut18Off, fired);
            if (has_cap) {
                const std::int64_t rem = sub_wrap_i64(pop_size, fire_cap);
                store_u<std::int64_t>(pop + kPopOut20Off, rem > 0 ? rem : 0LL);
            }
        }
    }
    return true;
}

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool parse_shadow_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned enabled, unsigned shadow, unsigned tripped,
                                  unsigned long long fast_hits,
                                  unsigned long long fallbacks,
                                  unsigned long long shadow_checked,
                                  unsigned long long shadow_mismatches) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[employment_soa_fast] enabled=%u shadow=%u tripped=%u fast_hits=%llu "
        "fallbacks=%llu shadow_checked=%llu shadow_mismatches=%llu\n",
        enabled, shadow, tripped, fast_hits, fallbacks, shadow_checked, shadow_mismatches);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::employment_soa_fast
