#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace v3::gui_cache {

struct Entry {
    uintptr_t formation = 0;
    uint32_t formation_id = 0;
    int32_t value = 0;
    uint32_t generation = 0;
    uint8_t mode = 0;
};

class MilitaryQueryCache {
public:
    static constexpr size_t kSize = 2048;
    static constexpr size_t kMask = kSize - 1;

    bool lookup(uintptr_t formation, uint32_t formation_id, uint8_t mode,
                uint32_t logic_ver, uint64_t cmd_epoch, uint64_t sel_epoch,
                int32_t& out) noexcept {
        select(logic_ver, cmd_epoch, sel_epoch);
        const auto& e = entries_[hash(formation, formation_id, mode)];
        if (e.generation == generation_ && e.formation == formation &&
            e.formation_id == formation_id && e.mode == mode) {
            out = e.value;
            return true;
        }
        return false;
    }

    void store(uintptr_t formation, uint32_t formation_id, uint8_t mode,
               uint32_t logic_ver, uint64_t cmd_epoch, uint64_t sel_epoch,
               int32_t value) noexcept {
        select(logic_ver, cmd_epoch, sel_epoch);
        entries_[hash(formation, formation_id, mode)] = Entry{
            formation, formation_id, value, generation_, mode
        };
    }

    uint32_t generation() const noexcept { return generation_; }

    void clear() noexcept {
        if (++generation_ == 0) {
            entries_.fill(Entry{});
            generation_ = 1;
        }
    }

private:
    // All queries on this thread share a single live version. Even an observed
    // rollback starts a new generation, so it cannot revive a previous result.
    void select(uint32_t logic_ver, uint64_t cmd_epoch, uint64_t sel_epoch) noexcept {
        if (logic_ver_ == logic_ver && cmd_epoch_ == cmd_epoch && sel_epoch_ == sel_epoch) return;
        clear();
        logic_ver_ = logic_ver;
        cmd_epoch_ = cmd_epoch;
        sel_epoch_ = sel_epoch;
    }

    static constexpr size_t hash(uintptr_t formation, uint32_t formation_id, uint8_t mode) noexcept {
        uintptr_t x = (formation >> 4) ^
                      (static_cast<uintptr_t>(formation_id) * 0x9e3779b1ULL) ^
                      (static_cast<uintptr_t>(mode) * 0x85ebca6bULL);
        x ^= x >> 16;
        x *= 0x7feb352dULL;
        x ^= x >> 15;
        return static_cast<size_t>(x) & kMask;
    }

    uint64_t cmd_epoch_ = 0, sel_epoch_ = 0;
    uint32_t logic_ver_ = 0, generation_ = 1;
    std::array<Entry, kSize> entries_{};
};

bool prepare(unsigned char* base, uint64_t mode);
void stats(unsigned long long* out);
std::uint64_t current_sel_epoch() noexcept;

} // namespace v3::gui_cache
