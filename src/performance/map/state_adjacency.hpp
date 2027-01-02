#pragma once

#include <windows.h>
#include <MinHook.h>
#include <cstdint>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::state_adjacency {

struct Scratch {
    std::uintptr_t data;
    int capacity, size;
    std::uintptr_t owner;
};
static_assert(sizeof(Scratch) == 24);

// The constructor only sorts this list of borrowed edge pointers to reserve
// the current state's capacity. Actual edges are appended in a later pass.
inline void reset_candidates(std::uintptr_t sp, void* out, const void* key,
                             std::uintptr_t owner, unsigned role) noexcept {
    if (role || reinterpret_cast<std::uintptr_t>(out) != sp + 0x60 ||
        reinterpret_cast<std::uintptr_t>(key) != sp + 0x70) return;
    Scratch scratch;
    std::memcpy(&scratch, reinterpret_cast<const void*>(sp + 0x40), sizeof(scratch));
    if (scratch.owner == owner && scratch.data && scratch.size > 0 && scratch.size <= scratch.capacity)
        std::memset(reinterpret_cast<void*>(sp + 0x4c), 0, sizeof(scratch.size));
}

using Lookup = void* (WINAPI*)(void*, void*, unsigned, const void*);
inline Lookup original;
inline unsigned char* image;

__attribute__((noinline)) inline void* WINAPI lookup(void* table, void* out, unsigned hash, const void* key) {
    if (__builtin_return_address(0) == image + 0xcb70c3) {
        const auto sp = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0)) + 16;
        reset_candidates(sp, out, key, reinterpret_cast<std::uintptr_t>(image + 0x5439dc0),
                         v3::mp_state::role_acquire(image));
    }
    return original(table, out, hash, key);
}

inline void prepare(unsigned char* base) noexcept {
    const auto matches = [base]<size_t N>(unsigned rva, const char (&pattern)[N]) {
        return std::memcmp(base + rva, pattern, N - 1) == 0;
    };
    // Gate the lookup, frame layout, scratch use, two growth checks and destructor.
    if (!base ||
        !matches(0xcf73c0, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x20\x56\x57\x41\x54\x41\x56\x41\x57\x48\x81\xec\xa0\0\0\0") ||
        !matches(0xcb6f85, "\x33\xf6\x48\x89\x74\x24\x40\x48\x89\x74\x24\x48") ||
        !matches(0xcb6fa6, "\x48\x8d\x05\x13\x2e\x78\x04\x48\x89\x44\x24\x50") ||
        !matches(0xcb70b1, "\x4c\x8d\x4c\x24\x70\x48\x8d\x54\x24\x60\x48\x8b\xcf\xe8\xfd\x02\x04\0\x4c\x8b\x6c\x24\x60\x49\x83\xc5\x10") ||
        !matches(0xcb717b, "\x8b\x54\x24\x4c\x48\x8d\x4c\x24\x40\xe8\x27\x14\xcf\xff") ||
        !matches(0xcb7324, "\x89\x5c\x24\x4c\x45\x3b\x65\x08\x7e\x29") ||
        !matches(0xcb7353, "\x8b\x5c\x24\x4c\x41\x3b\x5d\x20\x7e\x25\x49\x8b\x4d\x28") ||
        !matches(0xcb7709, "\x8b\x4f\x30\x48\x63\x47\x34\x3b\xc1\x0f\x85\x8e\0\0\0") ||
        !matches(0xcb7864, "\x8b\x4f\x30\x48\x63\x47\x34\x3b\xc1\x75\x7e") ||
        !matches(0xcb7c04, "\x4c\x8b\x5c\x24\x40\x4d\x85\xdb\x74\x15\x33\xc0\x89\x44\x24\x4c\x48\x8b\x4c\x24\x50"))
        return;
    image = base;
    MH_CreateHook(base + 0xcf73c0, reinterpret_cast<void*>(lookup), reinterpret_cast<void**>(&original));
}

} // namespace v3::state_adjacency
