#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "military_cache.hpp"
#include "live_logic.hpp"
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"
#ifdef V3_PROFILE
#include "../diag/frame_telemetry.hpp"
#endif

namespace v3::gui_cache {
namespace {
using QueryFn = int32_t (WINAPI*)(const unsigned char*);
using SelVoidFn = void (WINAPI*)(void*);

QueryFn orig_query[7]{};
SelVoidFn orig_sel_clear = nullptr;
SelVoidFn orig_sel_refresh = nullptr;
unsigned char* image = nullptr;

std::atomic<uint64_t> sel_epoch{1};
std::atomic<unsigned long long> hits{};
std::atomic<unsigned long long> misses{};
std::atomic<unsigned long long> invalidations{};
thread_local MilitaryQueryCache tl_cache{};
thread_local uint64_t tl_session = 1;
thread_local UiLogic tl_owner{};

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

struct SelectionChange {
    SelectionChange() noexcept {
        sel_epoch.fetch_add(1, std::memory_order_release);
        invalidations.fetch_add(1, std::memory_order_relaxed);
    }
    ~SelectionChange() noexcept { sel_epoch.fetch_add(1, std::memory_order_release); }
};

void WINAPI on_sel_clear(void* self) {
#ifdef V3_PROFILE
    if (image && v3::frame_telemetry::enabled()) {
        const uintptr_t ret_rva = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                                  reinterpret_cast<uintptr_t>(image);
        v3::frame_telemetry::on_sel_clear_rva(ret_rva);
    }
#endif
    SelectionChange guard;
    orig_sel_clear(self);
}

void WINAPI on_sel_refresh(void* self) {
    SelectionChange guard;
    orig_sel_refresh(self);
}

UiLogic query_owner() noexcept {
    return v3::mp_state::role_relaxed(image) <= 2 &&
        __atomic_load_n(reinterpret_cast<const int32_t*>(image + 0x54658c8), __ATOMIC_ACQUIRE)
        ? live_logic(image) : UiLogic{};
}

template<uint8_t Mode>
int32_t WINAPI on_query(const unsigned char* formation) {
    QueryFn fn = orig_query[Mode];
    if (!formation) return fn(formation);
    const UiLogic owner = query_owner();
    if (session_reset::changed(tl_session) || tl_owner != owner) {
        tl_cache.clear();
        tl_owner = owner;
    }
    const auto* logic = owner.logic;
    if (!logic) return fn(formation);

    const auto session = tl_session;
    const uintptr_t fptr = reinterpret_cast<uintptr_t>(formation);
    const uint32_t fid = load<uint32_t>(formation + 0x10);
    const uint32_t logic_ver = load<uint32_t>(logic + 0x08);
    const uint64_t ce = v3::pace::command_epoch();
    const uint64_t se = sel_epoch.load(std::memory_order_acquire);

    int32_t cached = 0;
    if (tl_cache.lookup(fptr, fid, Mode, logic_ver, ce, se, cached)) {
        hits.fetch_add(1, std::memory_order_relaxed);
        return cached;
    }
    misses.fetch_add(1, std::memory_order_relaxed);
    const auto generation = tl_cache.generation();
    const int32_t res = fn(formation);
    if (sel_epoch.load(std::memory_order_acquire) != se || v3::pace::command_epoch() != ce) return res;
    if (session != session_reset::generation() || tl_owner != owner || query_owner() != owner) {
        tl_owner = {};
        return res;
    }
    if (tl_cache.generation() == generation && load<uint32_t>(logic + 0x08) == logic_ver) {
        tl_cache.store(fptr, fid, Mode, logic_ver, ce, se, res);
    } else {
        // A nested lookup can leave a different version live even if logic rolled back.
        tl_cache.clear();
    }
    return res;
}
} // namespace

void reset_session() noexcept {
    sel_epoch.fetch_add(1, std::memory_order_release);
}

bool prepare(unsigned char* base, uint64_t mode) {
    if (!(mode & feature::military_gui_cache)) return true;
    image = base;
    constexpr const char kQueryPrologue[] =
        "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x40\x48\x8b\xd9\x33\xff\xe8";
    // 48B unique signatures distinguishing r9d and jump-table variants (cnt_in_text=1 on 1.15.3).
    constexpr const char kInvasionSig48[] =
        "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83"
        "\xec\x40\x48\x8b\xd9\x33\xff\xe8\x14\x61\x95\x00\x48\x85\xc0\x8b"
        "\xcf\x74\x04\x48\x8b\x48\x20\x41\xb9\x03\x00\x00\x00\x44\x8b\x43";
    constexpr const char kObjectiveCountSig48[] =
        "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83"
        "\xec\x40\x48\x8b\xd9\x33\xff\xe8\x54\x59\x95\x00\x48\x85\xc0\x8b"
        "\xcf\x74\x04\x48\x8b\x48\x20\x41\xb9\x05\x00\x00\x00\x44\x8b\x43";
    constexpr const char kObjectiveAltSig48[] =
        "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x54\x41\x56"
        "\x41\x57\x48\x83\xec\x50\x48\x8b\xd9\x33\xff\xe8\x60\x58\x95\x00"
        "\x48\x85\xc0\x8b\xcf\x74\x04\x48\x8b\x48\x20\x41\xb9\x05\x00\x00";
    if (!matches(base, 0x1a86640, kQueryPrologue) ||
        !matches(base, 0x1a86720, kQueryPrologue) ||
        !matches(base, 0x1a86810, kQueryPrologue) ||
        !matches(base, 0x1a86aa0, kQueryPrologue) ||
        !matches(base, 0x1a86b90, kInvasionSig48) ||
        !matches(base, 0x1a87350, kObjectiveCountSig48) ||
        !matches(base, 0x1a87440, kObjectiveAltSig48) ||
        !matches(base, 0x2314460, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\x59\x08\x33\xc0\x48\x89\x01\x48\x8b\xf9\x48\x89") ||
        !matches(base, 0x231b270, "\x48\x89\x5c\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xf9\x48\x83\xc1\x08\xe8\xba\xa5\x14\xff\x84\xc0") ||
        !matches(base, 0x1465846, "\x83\x3d\x7b\x00\x00\x04\x00") ||
        !matches(base, 0x146586a, "\x48\x8b\x05\xff\xb4\x80\x04")) {
        return false;
    }
    return MH_CreateHook(base + 0x1a86640, reinterpret_cast<void*>(on_query<0>),
                         reinterpret_cast<void**>(&orig_query[0])) == MH_OK &&
           MH_CreateHook(base + 0x1a86720, reinterpret_cast<void*>(on_query<1>),
                         reinterpret_cast<void**>(&orig_query[1])) == MH_OK &&
           MH_CreateHook(base + 0x1a86810, reinterpret_cast<void*>(on_query<2>),
                         reinterpret_cast<void**>(&orig_query[2])) == MH_OK &&
           MH_CreateHook(base + 0x1a86aa0, reinterpret_cast<void*>(on_query<3>),
                         reinterpret_cast<void**>(&orig_query[3])) == MH_OK &&
           MH_CreateHook(base + 0x1a86b90, reinterpret_cast<void*>(on_query<4>),
                         reinterpret_cast<void**>(&orig_query[4])) == MH_OK &&
           MH_CreateHook(base + 0x1a87350, reinterpret_cast<void*>(on_query<5>),
                         reinterpret_cast<void**>(&orig_query[5])) == MH_OK &&
           MH_CreateHook(base + 0x1a87440, reinterpret_cast<void*>(on_query<6>),
                         reinterpret_cast<void**>(&orig_query[6])) == MH_OK &&
           MH_CreateHook(base + 0x2314460, reinterpret_cast<void*>(on_sel_clear),
                         reinterpret_cast<void**>(&orig_sel_clear)) == MH_OK &&
           MH_CreateHook(base + 0x231b270, reinterpret_cast<void*>(on_sel_refresh),
                         reinterpret_cast<void**>(&orig_sel_refresh)) == MH_OK;
}

void stats(unsigned long long* out) {
    out[0] = hits.load(std::memory_order_relaxed);
    out[1] = misses.load(std::memory_order_relaxed);
    out[2] = invalidations.load(std::memory_order_relaxed);
}

std::uint64_t current_sel_epoch() noexcept {
    return sel_epoch.load(std::memory_order_acquire);
}

} // namespace v3::gui_cache
