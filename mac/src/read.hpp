#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3mac {

// Alias-safe read of a field inside a game object.
template<class T>
T read(const void* base, std::size_t offset) {
    T value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(base) + offset, sizeof(T));
    return value;
}

} // namespace v3mac
