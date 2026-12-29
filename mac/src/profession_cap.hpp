#pragma once
// Lock-free cache for CBuilding::CalculateMaxPopsPerProfession (1.15.3 arm64), whose result depends
// only on one integer of the building (+0x38, apparently a head count, often above 4096) and two
// NEconomy defines. Free of game dependencies.
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace v3mac::profession_cap {

struct Defines {
    std::int32_t log_base, minimum;  // POPS_PER_PROFESSION_LOG_BASE, MIN_POPS_PER_PROFESSION
};

// Key and value share one word, so a reader never sees half of an update.
class Cache {
public:
    // False means: call the native function and do not store. The first defines seen are the only
    // ones served; they change only when a developer reloads them.
    bool covers(std::int64_t people, Defines d) {
        const auto wanted = std::uint64_t{static_cast<std::uint32_t>(d.log_base)} << 32 | static_cast<std::uint32_t>(d.minimum);
        auto known = defines_.load(std::memory_order_relaxed);
        if (known == kUnset && defines_.compare_exchange_strong(known, wanted, std::memory_order_relaxed)) known = wanted;
        return known == wanted && wanted != kUnset && people >= 0 && people <= UINT32_MAX;
    }
    // find and store take covered arguments only.
    bool find(std::int64_t people, std::int32_t& value) const {
        const auto word = slot(people).load(std::memory_order_relaxed);
        if (!(word & 1) || word >> 32 != static_cast<std::uint64_t>(people)) return false;
        value = static_cast<std::int32_t>(static_cast<std::uint32_t>(word) >> 1);
        return true;
    }
    void store(std::int64_t people, std::int32_t value) {
        if (value < 0) return;
        slot(people).store(static_cast<std::uint64_t>(people) << 32 | std::uint64_t{static_cast<std::uint32_t>(value)} << 1 | 1,
                           std::memory_order_relaxed);
    }

private:
    static constexpr unsigned kBits = 15;
    static constexpr std::uint64_t kUnset = ~std::uint64_t{0};
    static std::size_t index(std::int64_t people) { return static_cast<std::uint64_t>(people) * 0x9e3779b97f4a7c15u >> (64 - kBits); }
    std::atomic<std::uint64_t>& slot(std::int64_t people) { return slots_[index(people)]; }
    const std::atomic<std::uint64_t>& slot(std::int64_t people) const { return slots_[index(people)]; }

    std::atomic<std::uint64_t> defines_{kUnset};
    std::atomic<std::uint64_t> slots_[std::size_t{1} << kBits]{};
};

} // namespace v3mac::profession_cap
