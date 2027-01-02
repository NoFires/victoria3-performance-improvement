#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace v3::mob_opt_cache {

inline constexpr std::size_t kSize = 2048u;
inline constexpr std::size_t kMask = kSize - 1u;
inline constexpr std::int32_t kMaxActiveOptions = 256;

inline constexpr std::uintptr_t kRvaCanActivate = 0x18a92e0u;
inline constexpr std::uintptr_t kRvaCanDeactivate = 0x18a94d0u;
inline constexpr std::uintptr_t kRvaCheckPossible = 0x18a90b0u;
inline constexpr std::uintptr_t kRvaTriggerEval = 0xbe1770u;
inline constexpr std::uintptr_t kRvaTriggerEmptyCheck = 0xbe179du;
inline constexpr std::uintptr_t kRvaCallCanActivateTrigger = 0x18a93dcu;
inline constexpr std::uintptr_t kRvaCallCanDeactivateTrigger = 0x18a9580u;
inline constexpr std::uintptr_t kRvaGameStateAccess = 0x54658c8u;
inline constexpr std::uintptr_t kRvaAccessCheck1 = 0x1465846u;
inline constexpr std::uintptr_t kRvaAccessCheck2 = 0x146586au;

inline constexpr std::size_t kOffOptCanDeactivate = 0xe0u;
inline constexpr std::size_t kOffOptCanActivate = 0x1d0u;
inline constexpr std::size_t kOffTriggerCount = 0x3cu;
inline constexpr std::size_t kOffFormId = 0x08u;
inline constexpr std::size_t kOffFormCountryId = 0x104u;
inline constexpr std::size_t kOffFormActivePtr = 0x3e8u;
inline constexpr std::size_t kOffFormActiveCount = 0x3f4u;

inline constexpr std::uint8_t kModeCanActivate = 0u;
inline constexpr std::uint8_t kModeCanDeactivate = 1u;
inline constexpr std::uint8_t kModeCheckPossible = 2u;

inline constexpr std::uint64_t kFnvOffset64 = 0xcbf29ce484222325ULL;
inline constexpr std::uint64_t kFnvPrime64 = 0x100000001b3ULL;

constexpr bool hash_active_options(const std::uintptr_t* ptrs, std::int32_t count,
                                   std::uint64_t& out_hash) noexcept {
    if (count < 0 || count > kMaxActiveOptions) return false;
    if (count > 0 && !ptrs) return false;
    std::uint64_t h = kFnvOffset64;
    for (std::int32_t i = 0; i < count; ++i) {
        std::uintptr_t v = ptrs[i];
        for (std::size_t b = 0; b < sizeof(std::uintptr_t); ++b) {
            h ^= static_cast<std::uint64_t>(v & 0xffu);
            h *= kFnvPrime64;
            v >>= 8;
        }
    }
    out_hash = h;
    return true;
}

struct EpochKey {
    std::uint64_t session_gen = 0;
    std::uint64_t reset_epoch = 0;
    std::uintptr_t app_ptr = 0;
    std::uintptr_t logic_ptr = 0;
    std::uint64_t cmd_epoch = 0;
    std::uint64_t sel_epoch = 0;
    std::uint32_t logic_ver = 0;

    constexpr bool operator==(const EpochKey&) const noexcept = default;
};

struct QueryKey {
    std::uintptr_t option_ptr = 0;
    std::uintptr_t formation_ptr = 0;
    std::uint64_t active_hash = 0;
    std::uint32_t formation_id = 0;
    std::uint32_t country_id = 0;
    std::int32_t active_count = 0;
    std::uint8_t mode = 0;
};

struct Entry {
    std::uintptr_t option_ptr = 0;
    std::uintptr_t formation_ptr = 0;
    std::uint64_t active_hash = 0;
    std::uint32_t formation_id = 0;
    std::uint32_t country_id = 0;
    std::int32_t active_count = 0;
    std::uint32_t generation = 0;
    std::uint8_t mode = 0;
    std::uint8_t value = 0;
};

class MobOptCacheTable {
public:
    void init() noexcept {
        epoch_ = EpochKey{};
        has_epoch_ = false;
        generation_ = 1u;
        entries_.fill(Entry{});
    }

    bool lookup(const EpochKey& ek, const QueryKey& qk, std::uint8_t& out_value) noexcept {
        ensure_initialized();
        select(ek);
        const auto& e = entries_[hash_slot(qk)];
        if (e.generation != 0u && e.generation == generation_ &&
            e.option_ptr == qk.option_ptr &&
            e.formation_ptr == qk.formation_ptr &&
            e.formation_id == qk.formation_id &&
            e.country_id == qk.country_id &&
            e.active_count == qk.active_count &&
            e.active_hash == qk.active_hash &&
            e.mode == qk.mode) {
            out_value = e.value;
            return true;
        }
        return false;
    }

    bool store_if_gen(std::uint32_t expected_gen, const EpochKey& ek,
                      const QueryKey& qk, std::uint8_t value) noexcept {
        ensure_initialized();
        if (!has_epoch_ || epoch_ != ek || generation_ != expected_gen) return false;
        entries_[hash_slot(qk)] = Entry{
            qk.option_ptr,
            qk.formation_ptr,
            qk.active_hash,
            qk.formation_id,
            qk.country_id,
            qk.active_count,
            generation_,
            qk.mode,
            value ? static_cast<std::uint8_t>(1u) : static_cast<std::uint8_t>(0u)
        };
        return true;
    }

    std::uint32_t generation() const noexcept {
        return generation_ == 0u ? 1u : generation_;
    }

    void clear() noexcept {
        ensure_initialized();
        if (++generation_ == 0u) {
            entries_.fill(Entry{});
            generation_ = 1u;
        }
    }

private:
    void ensure_initialized() noexcept {
        if (generation_ == 0u) generation_ = 1u;
    }

    void select(const EpochKey& ek) noexcept {
        if (has_epoch_ && epoch_ == ek) return;
        clear();
        epoch_ = ek;
        has_epoch_ = true;
    }

    static constexpr std::size_t hash_slot(const QueryKey& qk) noexcept {
        std::uint64_t x = (static_cast<std::uint64_t>(qk.option_ptr) >> 4) * 0x9e3779b97f4a7c15ULL;
        x ^= (static_cast<std::uint64_t>(qk.formation_ptr) >> 4) * 0xbf58476d1ce4e5b9ULL;
        x ^= qk.active_hash;
        x ^= static_cast<std::uint64_t>(qk.formation_id) * 0x94d049bb133111ebULL;
        x ^= static_cast<std::uint64_t>(qk.country_id) * 0xd6e8feb86659fd93ULL;
        x ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(qk.active_count)) * 0x517cc1b727220a95ULL;
        x ^= static_cast<std::uint64_t>(qk.mode) * 0x85ebca6bULL;
        x ^= x >> 30;
        x *= 0xbf58476d1ce4e5b9ULL;
        x ^= x >> 27;
        x *= 0x94d049bb133111ebULL;
        x ^= x >> 31;
        return static_cast<std::size_t>(x) & kMask;
    }

    EpochKey epoch_{};
    std::uint32_t generation_ = 1u;
    bool has_epoch_ = false;
    std::array<Entry, kSize> entries_{};
};

struct Stats {
    std::uint8_t enabled = 0;
    std::uint8_t hooked = 0;
    std::uint8_t shadow = 0;
    std::uint8_t tripped = 0;
    unsigned long long hits = 0;
    unsigned long long misses = 0;
    unsigned long long bypass = 0;
    unsigned long long empty = 0;
    unsigned long long shadow_chk = 0;
    unsigned long long shadow_diff = 0;
};

inline std::size_t format_summary(const Stats& s, char* buf, std::size_t cap) noexcept {
    if (!buf || cap == 0u) return 0u;
    const int n = std::snprintf(
        buf, cap,
        "[mob_opt_cache] enabled=%u hooked=%u shadow=%u tripped=%u "
        "hits=%llu misses=%llu bypass=%llu empty=%llu shadow_chk=%llu shadow_diff=%llu\n",
        static_cast<unsigned>(s.enabled),
        static_cast<unsigned>(s.hooked),
        static_cast<unsigned>(s.shadow),
        static_cast<unsigned>(s.tripped),
        s.hits, s.misses, s.bypass, s.empty, s.shadow_chk, s.shadow_diff);
    if (n <= 0) {
        buf[0] = '\0';
        return 0u;
    }
    return static_cast<std::size_t>(n) >= cap ? cap - 1u : static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable) noexcept;
void reset_session() noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::mob_opt_cache
