#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "diorama_opt.hpp"
#include "../gui/live_logic.hpp"
#include "../scheduling/features.hpp"
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::map_opt {
namespace {
using MapFn = void (WINAPI*)(unsigned char*, void*, float);
using NavalSideFn = void (WINAPI*)(unsigned char*, unsigned char*, unsigned char, unsigned char*, unsigned char);
using Map430Fn = void (WINAPI*)(unsigned char*);
using DirFn = float* (WINAPI*)(const void*, float*);

MapFn orig_map = nullptr;
NavalSideFn orig_naval_side = nullptr;
Map430Fn orig_map430 = nullptr;
unsigned char* image = nullptr;

thread_local bool in_map_update = false;
thread_local bool cur_cam_valid = false;
thread_local float cur_cam_h = 0.0f;
thread_local const unsigned char* cur_fow = nullptr;
thread_local NavalSideCache naval_cache{};
thread_local uint64_t tl_session = 1;
thread_local UiLogic tl_owner{};
thread_local const unsigned char* tl_map = nullptr;

std::atomic<unsigned long long> naval_cam_skips{};
std::atomic<unsigned long long> naval_fow_skips{};
std::atomic<unsigned long long> naval_dedup_skips{};
std::atomic<unsigned long long> map430_cam_skips{};

template<class T>
T load(const void* p) noexcept {
    T val;
    std::memcpy(&val, p, sizeof(val));
    return val;
}

template<size_t N>
bool matches(const unsigned char* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

struct MapFrameGuard {
    bool active = false;
    explicit MapFrameGuard(unsigned char* map) noexcept {
        in_map_update = true;
        cur_cam_valid = false;
        cur_cam_h = 0.0f;
        cur_fow = nullptr;
        active = true;
        if (map) {
            const auto* cam = load<const unsigned char*>(map + 0x480);
            if (cam) {
                auto get_dir = reinterpret_cast<DirFn>(image + 0x369ae80);
                float tmp[4]{};
                const float* d = get_dir(cam + 0x4c, tmp);
                const float h = load<float>(cam + 0x44) - d[1] * load<float>(cam + 0x4c);
                if (std::isfinite(h)) {
                    cur_cam_valid = true;
                    cur_cam_h = h;
                }
            }
            cur_fow = load<const unsigned char*>(map + 0x400);
        }
    }
    ~MapFrameGuard() noexcept {
        if (active) {
            cur_cam_valid = false;
            cur_cam_h = 0.0f;
            cur_fow = nullptr;
            in_map_update = false;
        }
    }
};

UiLogic map_owner() noexcept {
    return __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == 0 ? live_logic(image) : UiLogic{};
}

bool live_frame() noexcept {
    return tl_owner.logic && tl_session == session_reset::generation() && tl_owner == map_owner();
}

void WINAPI on_map_update(unsigned char* map, void* view, float dt) {
    if (in_map_update || !map) {
        // A nested map can retire the outer camera and FOW even without a session reset.
        tl_owner = {};
        orig_map(map, view, dt);
        return;
    }
    const auto owner = map_owner();
    if (session_reset::changed(tl_session) || tl_owner != owner || tl_map != map) {
        naval_cache.clear();
        tl_owner = owner;
        tl_map = map;
    }
    if (!owner.logic) return orig_map(map, view, dt);
    MapFrameGuard guard(map);
    orig_map(map, view, dt);
}

void WINAPI on_naval_side(unsigned char* side, unsigned char* battle, unsigned char side_index,
                          unsigned char* shared, unsigned char update) {
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                     reinterpret_cast<uintptr_t>(image);
    if (!in_map_update || update != 1 || !side || !battle || side_index > 1 ||
        (ret != 0x28b35a5 && ret != 0x28b35c3) ||
        !live_frame()) {
        orig_naval_side(side, battle, side_index, shared, update);
        return;
    }

    const float fleet_cut = load<float>(image + 0x5c412e4);
    if (is_height_dormant(cur_cam_valid, cur_cam_h, fleet_cut, true)) {
        naval_cam_skips.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    if (cur_fow) {
        const unsigned char* diorama = side - (side_index ? 0xa0u : 0x40u);
        const uint16_t prov = load<uint16_t>(diorama + 2);
        const int32_t idx = load<int32_t>(cur_fow + 0x118);
        const auto* tbl = load<const unsigned char*>(cur_fow + 8);
        if (tbl && idx >= 0) {
            const auto* entry = tbl + static_cast<size_t>(idx) * 0x78u;
            const int32_t cnt = load<int32_t>(entry + 0xc);
            const auto* arr = load<const unsigned char*>(entry);
            const bool fow_vis = cnt > 0 && static_cast<uint32_t>(prov) < static_cast<uint32_t>(cnt) &&
                                 arr && arr[prov] != 0;
            if (!fow_vis) {
                naval_fow_skips.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
    }

    const auto* logic = tl_owner.logic;
    const uint32_t logic_ver = load<uint32_t>(logic + 0x114);
    const uint64_t ce = v3::pace::command_epoch();
    if (naval_cache.is_synced(reinterpret_cast<uintptr_t>(side),
                              reinterpret_cast<uintptr_t>(battle),
                              side_index, logic_ver, ce)) {
        naval_dedup_skips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    orig_naval_side(side, battle, side_index, shared, update);
    if (live_frame() && v3::pace::command_epoch() == ce && load<uint32_t>(logic + 0x114) == logic_ver) {
        naval_cache.mark_synced(reinterpret_cast<uintptr_t>(side),
                                reinterpret_cast<uintptr_t>(battle),
                                side_index, logic_ver, ce);
    }
}

void WINAPI on_map430(unsigned char* self) {
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                     reinterpret_cast<uintptr_t>(image);
    if (in_map_update && ret == 0x282b0a0 && live_frame()) {
        const float cut = load<float>(image + 0x5c4184c);
        if (is_height_dormant(cur_cam_valid, cur_cam_h, cut, false)) {
            map430_cam_skips.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
    orig_map430(self);
}
} // namespace

bool prepare(unsigned char* base, uint64_t mode) {
    if (!(mode & feature::map_diorama_opt)) return true;
    image = base;
    if (!matches(base, 0x282a600, "\x48\x8b\xc4\x48\x89\x58\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x68\xa1\x48\x81") ||
        !matches(base, 0x369ae80, "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x70\x10\x57\x48\x81\xec\xb0") ||
        !matches(base, 0x28a3ec0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") ||
        !matches(base, 0x28b35a0, "\xe8\x1b\x09\xff\xff") ||
        !matches(base, 0x28b35be, "\xe8\xfd\x08\xff\xff") ||
        !matches(base, 0x28b2cd0, "\xc5\xf8\x2f\x05\x0c\xe6\x38\x03\x41\x0f") ||
        !matches(base, 0x28b2df1, "\x48\x63\x8f\x18\x01\x00\x00\x4c\x8b\x57\x08\x41\x0f\xb7\x51\x02\x48\x6b\xc9\x78\x42\x3b\x54\x11\x0c\x7d\x0b\x4a\x8b\x0c\x11\x44") ||
        !matches(base, 0x28b81a0, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x90\xd8\xff\xff") ||
        !matches(base, 0x282b09b, "\xe8\x00\xd1\x08\x00") ||
        !matches(base, 0x28b895c, "\xc5\xfa\x10\x05\xe8\x8e\x38\x03") ||
        !matches(base, 0x146586a, "\x48\x8b\x05\xff\xb4\x80\x04\x8b\x0b\x48\x8b\x80\x08\x06\x00\x00")) {
        return false;
    }
    return MH_CreateHook(base + 0x282a600, reinterpret_cast<void*>(on_map_update),
                         reinterpret_cast<void**>(&orig_map)) == MH_OK &&
           MH_CreateHook(base + 0x28a3ec0, reinterpret_cast<void*>(on_naval_side),
                         reinterpret_cast<void**>(&orig_naval_side)) == MH_OK &&
           MH_CreateHook(base + 0x28b81a0, reinterpret_cast<void*>(on_map430),
                         reinterpret_cast<void**>(&orig_map430)) == MH_OK;
}

void stats(unsigned long long* out) {
    out[0] = naval_cam_skips.load(std::memory_order_relaxed);
    out[1] = naval_fow_skips.load(std::memory_order_relaxed);
    out[2] = naval_dedup_skips.load(std::memory_order_relaxed);
    out[3] = map430_cam_skips.load(std::memory_order_relaxed);
}

} // namespace v3::map_opt
