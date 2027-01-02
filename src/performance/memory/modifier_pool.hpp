#pragma once

#include <cstdint>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::modifier_pool {

// The 4096-slot request already occupies seven 512 KiB units in 1.15.3.
inline constexpr unsigned slots = (7 * 512 * 1024) / 800;
static_assert(slots == 4587);

inline bool expand_if_empty(unsigned char* pool, std::uintptr_t vtable,
                            const unsigned char* role) noexcept {
    const auto load = [pool](int off) {
        return __atomic_load_n(reinterpret_cast<std::uintptr_t*>(pool + off), __ATOMIC_ACQUIRE);
    };
    if (load(0) != vtable || load(0x58) != (std::uintptr_t{1024} << 32 | 2048) ||
        __atomic_load_n(role, __ATOMIC_ACQUIRE)) return false;

    // Take the native grower's exclusive bit without waiting. Never resize a live pool.
    auto* lock = reinterpret_cast<unsigned*>(pool + 0x38);
    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(lock, &expected, 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return false;
    expected = 4096;
    const bool ok = !load(0x18) && !load(0x20) && !load(0x30) &&
        !__atomic_load_n(role, __ATOMIC_ACQUIRE) &&
        __atomic_compare_exchange_n(reinterpret_cast<unsigned*>(pool + 8), &expected, slots,
                                    false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    __atomic_fetch_and(lock, ~1u, __ATOMIC_RELEASE);
    return ok;
}

inline bool configure(unsigned char* image) noexcept {
    if (!image) return false;
    const auto at = [image](auto rva, const auto& sig) {
        return std::memcmp(image + rva, sig, sizeof(sig) - 1) == 0;
    };
    if (!at(0x6c61d4,
            "\xf0\x0f\xba\x6b\x38\x00\x73\x0e\x0f\x1f\x40\x00\xf3\x90\xf0\x0f\xba\x6b\x38\x00"
            "\x72\xf6\x8b\x43\x38\x83\xf8\x01\x76\x0a\xf3\x90\x8b\x43\x38\x83\xf8\x01\x77\xf6"
            "\x48\xc7\x44\x24\x30\x00\x00\x00\x00\x4c\x8d\x44\x24\x30\x48\x8b\xd3\x48\x8b\xcb"
            "\xe8\x7b\x83\x08\x00\xf0\x83\x63\x38\xfe") ||
        !at(0x74e590,
            "\x48\x89\x5c\x24\x20\x55\x41\x56\x41\x57\x48\x83\xec\x40\x48\x8b\xda\x48\x8b\xe9"
            "\x48\x63\x51\x08\xb8\x20\x03\x00\x00\x48\xf7\xe2\x48\xc7\xc1\xff\xff\xff\xff\x4d"
            "\x8b\xf0\x48\x0f\x42\xc1\x48\x8b\xc8\xe8\x7a\x1d\xcb\x03") ||
        !at(0x74e68e,
            "\x48\x8b\x45\x18\x49\x63\xcf\x48\x8b\x54\xc8\xf8\x48\x63\x45\x08\x48\x69\xc8\x20"
            "\x03\x00\x00\x48\x03\xca\x4d\x85\xf6\x74\x0a\x49\x89\x16\x48\x81\xc2\x20\x03\x00"
            "\x00") ||
        !at(0x794044,
            "\x48\x63\x71\x0c\x48\x85\xf6\x7e\x25\x48\x89\x5c\x24\x30\x33\xdb\x48\x8b\x07\x48"
            "\x8b\x0c\xd8\x48\x85\xc9\x74\x05\xe8\xcb\xc1\xc6\x03\x48\xff\xc3\x48\x3b\xde\x7c"
            "\xe7") ||
        !at(0x4403adc,
            "\xb8\x00\x00\x08\x00\x4c\x3b\xc0\x4c\x8b\xf9\xb9\x00\x00\x01\x00\x4d\x8b\xe9\x0f"
            "\x47\xc8") ||
        !at(0x4408fca,
            "\x48\x81\xf9\x00\x00\x80\x00\x73\x0f\xb8\xff\xff\x03\x00\x48\x03\xc8\x48\xf7\xd0"
            "\x48\x23\xc1\xc3")) return false;
    return expand_if_empty(image + 0x5462450, reinterpret_cast<std::uintptr_t>(image + 0x46ac878),
                           image + v3::mp_state::kRvaMpRole);
}

} // namespace v3::modifier_pool
