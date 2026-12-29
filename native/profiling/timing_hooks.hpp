#pragma once

#include <MinHook.h>
#include <cstring>

namespace v3::profiling {

// All profilers use these same two 1.15.3 entry points and task call site.
// Select the consumer before enabling hooks. Never add a second hook per site.
inline bool tick_signature(const unsigned char* base) noexcept {
    return !std::memcmp(base + 0xcb3dd0, "\x40\x55\x53\x56\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec\xf0\x00\x00\x00\x83", 24);
}

inline bool task_signature(const unsigned char* base) noexcept {
    return !std::memcmp(base + 0x1480100, "\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xe8\xfc\xff\xff\x48\x81\xec", 24) &&
           !std::memcmp(base + 0x1486d62, "\x49\x8b\xd7\x49\x8b\xcd\xe8\x93\x93\xff\xff\xc5\xfb\x10\x74\x24\x48\x80\x7c\x24\x50\x00\x75\x2a", 24);
}

template<class Fn>
bool install_tick(unsigned char* base, Fn callback, Fn& original) {
    return MH_CreateHook(base + 0xcb3dd0, reinterpret_cast<void*>(callback),
                         reinterpret_cast<void**>(&original)) == MH_OK;
}

template<class Fn>
bool install_task(unsigned char* base, Fn callback, Fn& original) {
    return MH_CreateHook(base + 0x1480100, reinterpret_cast<void*>(callback),
                         reinterpret_cast<void**>(&original)) == MH_OK;
}
} // namespace v3::profiling
