#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::migration {

// Victoria 3 1.15.3 only. The caller checks the PE and complete call-site signatures.
// Both native helpers use RCX=destination, RDX=source and return a pointer in RAX.
using Copy = const void* (*)(void*, const void*);
constexpr std::uintptr_t copy_rva = 0x1592910;
constexpr std::uintptr_t empty_rva = 0x15bbed0;
constexpr std::uintptr_t outer_return = 0x14ee548;
constexpr std::uintptr_t inner_return = 0x14eea3f;
using Reserve = void (*)(void*, int);
constexpr std::uintptr_t reserve_rva = 0x9c0530;

struct Fields {
    std::uintptr_t slots;
    std::int32_t count;
    std::uint32_t mask;
    std::uint8_t probe;
    std::uint8_t padding[3];
    std::uint32_t load;
    std::uintptr_t allocator;
};
static_assert(sizeof(Fields) == 32 && offsetof(Fields, allocator) == 24);

inline bool read_fields(std::uintptr_t image, const void* dst, const void* src,
                        Fields& f) noexcept {
    if (!image || !dst || !src) return false;
    const auto a = reinterpret_cast<std::uintptr_t>(dst);
    const auto b = reinterpret_cast<std::uintptr_t>(src);
    if ((a | b) & 7 || (a > b ? a - b : b - a) < 40) return false;
    std::memcpy(&f, static_cast<const unsigned char*>(src) + 8, sizeof(f));
    if (f.count <= 0 || static_cast<std::uint32_t>(f.count) > f.mask ||
        f.mask > 0x3fffffff || !std::has_single_bit(f.mask + 1) ||
        f.probe != std::bit_width(f.mask) + 2 || f.load != 0x3f666666 ||
        f.allocator != image + 0x5439dc0 || !f.slots || (f.slots & 3) ||
        f.slots == image + 0x5cac448) return false;
    // 0x9c0530 reserves mask+1 buckets, a probe tail and one sentinel.
    const auto bytes = (std::uintptr_t(f.mask) + f.probe + 2) * 12;
    auto separate = [&](std::uintptr_t p) {
        return p >= f.slots ? p - f.slots >= bytes : f.slots - p >= 40;
    };
    return f.slots <= UINTPTR_MAX - bytes && separate(a) && separate(b);
}

inline bool eligible(std::uintptr_t image, std::uintptr_t ret_rva,
                     const void* dst, const void* src) noexcept {
    Fields f;
    return (ret_rva == outer_return || ret_rva == inner_return) &&
           read_fields(image, dst, src, f);
}

// Audit and direct lookup must accept exactly the same set of layouts.
inline unsigned layout_bits(const Fields& f) {
    const auto need = static_cast<unsigned>(1.9f * static_cast<float>(f.count) + 1.0f);
    const auto requested = need <= 8 ? 3u : std::bit_width(need - 1);
    const unsigned bits = std::bit_width(f.mask);
    if (bits < 3 || requested > 30 || bits > requested ||
        static_cast<float>(f.count) / f.mask > 0.9f) return 0;
    const auto* tail = reinterpret_cast<const unsigned char*>(f.slots) +
                       (std::size_t(f.mask) + f.probe) * 12;
    return tail[0] == 0 && tail[12] == 0xff ? requested : 0;
}

// Only the final, read-once lookup table. Its lookup and end iterator use
// the destination's own mask. Keep the source layout if it needs no more
// storage than a fresh native rehash, including probe tail and sentinel.
inline bool copy_slots(std::uintptr_t image, std::uintptr_t ret_rva, void* dst,
                       const void* src, Copy empty, Reserve reserve,
                       std::size_t* saved_bytes = nullptr) {
    Fields f;
    if ((ret_rva != 0x14ee575 && ret_rva != 0x14eea73) || !empty || !reserve ||
        !read_fields(image, dst, src, f)) return false;
    const unsigned requested = layout_bits(f);
    if (!requested) return false;
    const unsigned bits = std::bit_width(f.mask);
    empty(dst, src);
    reserve(dst, bits);
    auto* header = static_cast<unsigned char*>(dst);
    void* slots;
    std::memcpy(&slots, header + 8, sizeof(slots));
    std::memcpy(slots, reinterpret_cast<const void*>(f.slots),
                (std::size_t(f.mask) + f.probe + 2) * 12);
    std::memcpy(header + 16, &f.count, sizeof(f.count));
    if (saved_bytes)
        *saved_bytes = (std::size_t((1u << requested) - (1u << bits)) + requested - bits) * 12;
    return true;
}

// Only the first temporary is empty. Its normal destructor still runs. RAX is
// consumed immediately as the source of the second, independently owned copy.
inline const void* copy_or_forward(std::uintptr_t image, std::uintptr_t ret_rva,
                                  void* dst, const void* src, Copy original, Copy empty) {
    if (!empty || !eligible(image, ret_rva, dst, src)) return original(dst, src);
    empty(dst, src);
    return src;
}

} // namespace v3::migration
