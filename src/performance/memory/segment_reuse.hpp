#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::segment_reuse {
using U = std::uintptr_t;
using Option = int (WINAPI*)(unsigned);
inline Option original;
inline unsigned char* image;
inline std::atomic<U> room_until{};

inline void sample(U now, U physical, U commit, bool normal) noexcept {
    const bool room = normal && physical > (1ull << 30) && commit >= (3ull << 30);
    room_until.store(room ? now + 1500 : 0, std::memory_order_relaxed);
}

struct Admission {
    std::atomic<U> previous{}, selected{1024};

    bool repeat(U slot, U segment, U now) noexcept {
        // A single native cache slot bounds retention even if expiry scans run late.
        if (slot >= 1024 || !segment || (segment & 0x1ffffff)) return false;
        const U key = (now << 32) | (segment >> 25);
        const U last = previous.exchange(key, std::memory_order_relaxed);
        if (unsigned(key) != unsigned(last) || ((key - last) >> 32) > 250) return false;
        U empty = 1024;
        return selected.compare_exchange_strong(empty, slot, std::memory_order_relaxed) || empty == slot;
    }
};
inline Admission admission;

inline U read(const unsigned char* p) {
    U v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

inline bool small_prefix(const unsigned char* mask) noexcept {
    // Only a contiguous prefix of 64..112 committed 64 KiB slices (4..7 MiB).
    const U hi = read(mask + 8);
    if (read(mask) != ~U(0) || hi > 0xffffffffffffull || (hi & (hi + 1))) return false;
    for (unsigned i = 16; i < 64; i += 8)
        if (read(mask + i)) return false;
    return true;
}

inline bool city(const unsigned char* r) noexcept {
    ULONG_PTR low, high;
    GetCurrentThreadStackLimits(&low, &high);
    if (U(r) < low || U(r) + 0x118 > high ||
        read(r + 0x60) != U(image + 0x4402999) || read(r + 0xb0) != U(image + 0x4404854) ||
        read(r + 0xe0) != U(image + 0x29596e0) || read(r + 0x110) != U(image + 0x2945662))
        return false;
    const U slot = read(r + 0x70);
    if (slot >= 1024) return false;
    // The slot is claimed, both masks are copied, publication has not started.
    const auto* entry = image + 0x5bebb00 + slot * 160;
    const U segment = read(entry);
    const U now = GetTickCount64();
    if (read(r + 0x88) != segment + 0x30 || now >= room_until.load(std::memory_order_relaxed))
        return false;
    const auto* mask = entry + 0x18;
    return small_prefix(mask) && admission.repeat(slot, segment, now);
}

// Keep the engine's masks, ownership, expiry clock and forced collection intact.
__attribute__((noinline)) inline int WINAPI get(unsigned key) {
    const int delay = original(key);
    if (key == 23 && !delay && __builtin_return_address(0) == image + 0x440a895 &&
        v3::mp_state::role_acquire(image) == 0u &&
        original(15) == 10 && city(static_cast<const unsigned char*>(__builtin_frame_address(0)) + 8))
        return 80;
    return delay;
}
} // namespace v3::segment_reuse
