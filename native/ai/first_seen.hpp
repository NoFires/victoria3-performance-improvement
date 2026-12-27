#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace v3::ai {

// One scratch table per caller. At most Capacity inserts between resets.
template <std::size_t Capacity>
class FirstSeen {
    static_assert(std::has_single_bit(Capacity));
    static_assert(Capacity <= (std::size_t{1} << 30));

    // Keep the load factor at or below 1/2, even for all-distinct inputs.
    static constexpr std::size_t kSlots = 2 * Capacity;
    static constexpr int kShift = 32 - std::countr_zero(kSlots);

    struct Slot {
        std::uint32_t id;
        std::uint16_t epoch;
    };

    std::array<Slot, kSlots> slots_{};
    std::uint16_t epoch_ = 1;

public:
    void reset() noexcept {
        if (++epoch_ == 0) {
            for (auto& slot : slots_) slot.epoch = 0;
            epoch_ = 1;
        }
    }

    bool insert(std::uint32_t id) noexcept {
        // Use the upper bits of the product so high ID bits affect placement.
        std::size_t index = (id * 2654435769u) >> kShift;
        for (std::size_t probes = 0; probes < kSlots; ++probes) {
            auto& slot = slots_[index];
            if (slot.epoch != epoch_) {
                slot = {id, epoch_};
                return true;
            }
            if (slot.id == id) return false;
            index = (index + 1) & (kSlots - 1);
        }
        return false;  // Unreachable within the caller's insert budget.
    }
};

}  // namespace v3::ai
