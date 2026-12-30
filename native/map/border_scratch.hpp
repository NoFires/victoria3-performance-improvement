#pragma once

#include <windows.h>
#include <MinHook.h>
#include <cstring>

namespace v3::border_scratch {
using Byte = unsigned char;
struct Array {
    void* data;
    int capacity, size;
    void* owner;
};
static_assert(sizeof(Array) == 24);
using Construct = void* (WINAPI*)(void*);
using Reserve = void (WINAPI*)(void*, int);
using Generate = void (WINAPI*)(void*, const void*, float, float, Byte, void*, void*);
inline Byte* image;
inline Construct create_original, array_init;
inline Generate generate_original;
inline Reserve reserve;

__attribute__((noinline)) inline void* WINAPI create(void* slot) {
    if (__builtin_return_address(0) != image + 0x2f47038 ||
        __atomic_load_n(image + 0x5c9d578, __ATOMIC_ACQUIRE) != 0)
        return create_original(slot);
    // Original two array ctors, omitting only the two eager 128-element reserves.
    array_init(slot);
    array_init(static_cast<Byte*>(slot) + sizeof(Array));
    return slot;
}

inline void reserve_empty(void* dst, const void* src, const void* owner) {
    if (!src || static_cast<const Byte*>(src) + sizeof(Array) != dst) return;
    Array a, b;
    std::memcpy(&a, src, sizeof a);
    std::memcpy(&b, dst, sizeof b);
    if (a.data && a.owner == owner && b.owner == a.owner &&
        a.size > 0 && a.size <= a.capacity && !b.size && b.capacity >= 0 &&
        (b.data != nullptr) == (b.capacity != 0) && a.size > b.capacity)
        reserve(dst, a.size);
}

__attribute__((noinline)) inline void WINAPI generate(void* dst, const void* src, float x, float y,
                                                      Byte mode, void* transform, void* style) {
    // The engine clears the destination and appends one output per filtered source.
    if (__builtin_return_address(0) == image + 0x2ec7133 &&
        __atomic_load_n(image + 0x5c9d578, __ATOMIC_ACQUIRE) == 0)
        reserve_empty(dst, src, image + 0x5439dc0);
    generate_original(dst, src, x, y, mode, transform, style);
}

inline bool prepare(Byte* base) noexcept {
    const auto matches = [base]<size_t N>(unsigned rva, const char (&pattern)[N]) {
        return std::memcmp(base + rva, pattern, N - 1) == 0;
    };
    if (!base ||
        !matches(0x2ec6dd0, "\x48\x89\x5c\x24\x10\x48\x89\x4c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\xd9\xe8\x59\x55\x7b\xfd\x90\x48\x8d\x4b\x18\xe8\x4f\x55\x7b\xfd\x90\x81\x7b\x08") ||
        !matches(0x2ec6e02, "\xba\x00\xc0\x04\x00\x41\xb8\x08\x00\x00\x00\xff\x50\x08") ||
        !matches(0x2ec6e21, "\xba\x80\x00\x00\x00\x48\x8d\x4b\x18\xe8\x71\xb7\x07\x00\x90\x48\x8b\xc3\x48") ||
        !matches(0x2f47030, "\x48\x8b\xcb\xe8\x98\xfd\xf7\xff\x48\x83\xc3\x30\x48\x89\x5c\x24\x28\xff") ||
        !matches(0x67c340, "\x40\x53\x48\x83\xec\x20\x33\xc0\x48\x8b\xd9\x48\x89\x01\x48\x89\x41\x08\x65\x48\x8b\x04\x25\x58") ||
        !matches(0x2ec63b8, "\x8b\x5a\x0c\x3b\x59\x08\x7e\x25\x48\x8b\x49\x10\x48\x69\xd3\x80\x09\x00\x00\x48\x8b\x01\x41\xb8\x08\x00\x00\x00\xff\x50\x08\x44\x8b\xc3\x48\x8b\xd0\x48\x8b\xce\xe8\x3b\x93\x08\x00") ||
        !matches(0x2f39c80, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x48\x89\x48\x08\x55\x41\x54\x41\x55") ||
        !matches(0x2ec70de, "\x4c\x8d\x60\x18\x49\x8b\xcc\xe8\x86\x87\x08\x00\x33\xf6\x48\x89\x5c\x24\x30\x41\x89\x74\x24\x0c") ||
        !matches(0x2ec711b, "\x0f\x94\xc1\x49\x8b\xd7\x88\x4c\x24\x20\x49\x8b\xcc\xc5\xf8\x11\x44\x24\x40\xe8\x4d\x2b\x07\x00\x49\x8b\x0c\x24") ||
        !matches(0x2f39fde, "\x48\x8b\x8d\xf0\x00\x00\x00\xe8\x06\xfa\x00\x00") ||
        !matches(0x2f3a1b4, "\x49\x81\xc6\x80\x09\x00\x00\x4d\x3b\xf4\x48\x8b\x9d\x20\x01\x00\x00\x49\x8d\x7d\x18\xb9\x30\x64\x00\x00\x0f\x85\xbf\xfb\xff\xff") ||
        !matches(0x2f425a0, "\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xf9\x8b\xf2\x3b\x51\x08\x7e\x54\x48\x8b\x49\x10\x41\xb8\x08\x00\x00\x00\x48\x69\xd6\x70\x24\x00\x00\x48\x8b\x01") ||
        !matches(0x2f751c0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x33\xf6\x48\x8b\xd9\x48\x39\x71\x18\x74\x27\x44\x8b\x41\x24\x33\xd2") ||
        !matches(0x2f75201, "\x48\x39\x33\x74\x1b\x48\x8b\xcb\xe8\x32\xd3\xfc\xff\x48\x8b\x4b\x10\x48\x8b"))
        return false;
    image = base;
    array_init = reinterpret_cast<Construct>(base + 0x67c340);
    reserve = reinterpret_cast<Reserve>(base + 0x2f425a0);
    if (MH_CreateHook(base + 0x2f39c80, reinterpret_cast<void*>(generate),
                      reinterpret_cast<void**>(&generate_original)) != MH_OK) return false;
    if (MH_CreateHook(base + 0x2ec6dd0, reinterpret_cast<void*>(create),
                      reinterpret_cast<void**>(&create_original)) == MH_OK) return true;
    MH_RemoveHook(base + 0x2f39c80);
    return false;
}
} // namespace v3::border_scratch
