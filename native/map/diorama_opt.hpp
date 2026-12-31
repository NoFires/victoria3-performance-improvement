#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::map_opt {

template<class T>
inline T load(const void* p) noexcept {
    T val;
    std::memcpy(&val, p, sizeof(val));
    return val;
}

enum class NavalFog : uint8_t { visible, hidden, invalid };

inline NavalFog naval_fog(const unsigned char* captured, const unsigned char* current,
                          const unsigned char* side, uint8_t side_index) noexcept {
    // A map update may replace its visibility data without changing the session.
    if (current != captured) return NavalFog::invalid;
    if (!current) return NavalFog::visible;
    const auto* tbl = load<const unsigned char*>(current + 8);
    const int32_t idx = load<int32_t>(current + 0x118);
    if (!tbl || idx < 0) return NavalFog::invalid;
    const auto* entry = tbl + static_cast<size_t>(idx) * 0x78u;
    const int32_t cnt = load<int32_t>(entry + 0xc);
    const auto* arr = load<const unsigned char*>(entry);
    const unsigned char* diorama = side - (side_index ? 0xa0u : 0x40u);
    const uint16_t prov = load<uint16_t>(diorama + 2);
    if (!arr || prov >= cnt) return NavalFog::invalid;
    return arr[prov] ? NavalFog::visible : NavalFog::hidden;
}

struct NavalSideKey {
    uintptr_t side = 0;
    uintptr_t battle = 0;
    uint64_t cmd_epoch = 0;
    uint32_t logic_ver = 0;
    uint8_t side_index = 0;
    uint8_t valid = 0;
};

class NavalSideCache {
public:
    static constexpr size_t kSize = 64;
    static constexpr size_t kMask = kSize - 1;
    static constexpr size_t kWays = 4;

    void begin_frame(const unsigned char* fog) noexcept {
        if (fog != fog_) clear();
        fog_ = fog;
    }

    const unsigned char* fog() const noexcept { return fog_; }

    bool is_synced(uintptr_t side, uintptr_t battle, uint8_t side_index,
                   uint32_t logic_ver, uint64_t cmd_epoch) const noexcept {
        const size_t base = hash(side, side_index) & kMask;
        for (size_t i = 0; i < kWays; ++i) {
            const auto& e = entries_[(base + i) & kMask];
            if (e.valid && e.side == side && e.battle == battle &&
                e.side_index == side_index && e.logic_ver == logic_ver &&
                e.cmd_epoch == cmd_epoch) {
                return true;
            }
        }
        return false;
    }

    void mark_synced(uintptr_t side, uintptr_t battle, uint8_t side_index,
                     uint32_t logic_ver, uint64_t cmd_epoch) noexcept {
        populated_ = true;
        const size_t base = hash(side, side_index) & kMask;
        for (size_t i = 0; i < kWays; ++i) {
            auto& e = entries_[(base + i) & kMask];
            if (!e.valid || (e.side == side && e.side_index == side_index)) {
                e = NavalSideKey{side, battle, cmd_epoch, logic_ver, side_index, 1};
                return;
            }
        }
        // Evict one slot in the 4-way window when saturated.
        const size_t victim = (base + (evict_cursor_++ & (kWays - 1))) & kMask;
        entries_[victim] = NavalSideKey{side, battle, cmd_epoch, logic_ver, side_index, 1};
    }

    void clear() noexcept {
        if (!populated_) return;
        entries_.fill(NavalSideKey{});
        evict_cursor_ = 0;
        populated_ = false;
    }

private:
    static constexpr size_t hash(uintptr_t side, uint8_t side_index) noexcept {
        uintptr_t x = (side >> 4) ^ (static_cast<uintptr_t>(side_index) * 0x9e3779b9ULL);
        x ^= x >> 16;
        x *= 0x7feb352dULL;
        x ^= x >> 15;
        return static_cast<size_t>(x);
    }

    std::array<NavalSideKey, kSize> entries_{};
    size_t evict_cursor_ = 0;
    const unsigned char* fog_ = nullptr;
    bool populated_ = false;
};

constexpr bool is_height_dormant(bool cam_valid, float cam_h, float cutoff, bool strict_gt) noexcept {
    if (!cam_valid || !(cutoff > 0.0f) || !(cam_h == cam_h)) return false;
    return strict_gt ? (cam_h > cutoff) : (cam_h >= cutoff);
}

// 10% zoom hysteresis on the hidden side [cutoff, 1.1 * cutoff]:
// enter dormant only above 1.1 * cutoff, wake immediately upon crossing back into
// visible range (cutoff) so visible entities never freeze and hovering does not thrash.
struct HysteresisState {
    bool dormant = false;

    constexpr void reset() noexcept { dormant = false; }

    constexpr bool update(bool cam_valid, float cam_h, float cutoff, bool strict_gt) noexcept {
        if (!cam_valid || !(cutoff > 0.0f) || !(cam_h == cam_h)) {
            dormant = false;
            return false;
        }
        if (!dormant) {
            const float sleep_cut = cutoff * 1.1f;
            dormant = strict_gt ? (cam_h > sleep_cut) : (cam_h >= sleep_cut);
        } else {
            dormant = strict_gt ? (cam_h > cutoff) : (cam_h >= cutoff);
        }
        return dormant;
    }
};

bool prepare(unsigned char* base, uint64_t mode);
void stats(unsigned long long* out);

} // namespace v3::map_opt
