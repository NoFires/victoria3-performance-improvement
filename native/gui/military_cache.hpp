#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace v3::gui_cache {

struct Entry {
    uintptr_t formation = 0;
    uint64_t cmd_epoch = 0;
    uint64_t sel_epoch = 0;
    uint32_t formation_id = 0;
    uint32_t logic_ver = 0;
    int32_t value = 0;
    uint8_t mode = 0;
    uint8_t valid = 0;
};

class MilitaryQueryCache {
public:
    static constexpr size_t kSize = 2048;
    static constexpr size_t kMask = kSize - 1;

    bool lookup(uintptr_t formation, uint32_t formation_id, uint8_t mode,
                uint32_t logic_ver, uint64_t cmd_epoch, uint64_t sel_epoch,
                int32_t& out) const noexcept {
        const auto& e = entries_[hash(formation, formation_id, mode)];
        if (e.valid && e.formation == formation && e.formation_id == formation_id &&
            e.mode == mode && e.logic_ver == logic_ver &&
            e.cmd_epoch == cmd_epoch && e.sel_epoch == sel_epoch) {
            out = e.value;
            return true;
        }
        return false;
    }

    void store(uintptr_t formation, uint32_t formation_id, uint8_t mode,
               uint32_t logic_ver, uint64_t cmd_epoch, uint64_t sel_epoch,
               int32_t value) noexcept {
        entries_[hash(formation, formation_id, mode)] = Entry{
            formation, cmd_epoch, sel_epoch, formation_id, logic_ver, value, mode, 1
        };
    }

    void clear() noexcept {
        entries_.fill(Entry{});
    }

private:
    static constexpr size_t hash(uintptr_t formation, uint32_t formation_id, uint8_t mode) noexcept {
        uintptr_t x = (formation >> 4) ^
                      (static_cast<uintptr_t>(formation_id) * 0x9e3779b1ULL) ^
                      (static_cast<uintptr_t>(mode) * 0x85ebca6bULL);
        x ^= x >> 16;
        x *= 0x7feb352dULL;
        x ^= x >> 15;
        return static_cast<size_t>(x) & kMask;
    }

    std::array<Entry, kSize> entries_{};
};

bool prepare(unsigned char* base, uint64_t mode);
void stats(unsigned long long* out);

} // namespace v3::gui_cache
