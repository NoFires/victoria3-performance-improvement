#pragma once
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace ship_dedup {

// One non-reentrant queue pass. Reject oversize queues before writing output.
// Call first() at most count times after a successful reset(count).
template<std::size_t N>
class Seen {
    static_assert(std::has_single_bit(N) && N <= (1u << 29));
    static constexpr std::size_t slots = 2 * N;
    std::array<std::uint32_t, slots> ids{};
    std::array<std::uint16_t, slots> tags{};
    std::uint16_t pass = 0;

public:
    [[nodiscard]] bool reset(std::int32_t count) noexcept {
        if (count < 0 || static_cast<std::size_t>(count) > N) return false;
        if (++pass == 0) {
            tags.fill(0);
            pass = 1;
        }
        return true;
    }

    [[nodiscard]] bool first(std::uint32_t id) noexcept {
        std::size_t i = (id * 0x9e3779b9u) >> (32 - std::countr_zero(slots));
        while (tags[i] == pass) {
            if (ids[i] == id) return false;
            i = (i + 1) & (slots - 1);
        }
        ids[i] = id;
        tags[i] = pass;
        return true;
    }
};

} // namespace ship_dedup
