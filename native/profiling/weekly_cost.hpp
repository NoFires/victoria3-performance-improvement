#pragma once

#include <cstdint>

namespace v3::weekly {
struct Sample {
    std::uint64_t calls{}, ticks{};
    void add(std::uint64_t dt) noexcept { ++calls; ticks += dt; }
};
struct Detail { Sample queue, score, mode2; };
inline thread_local Detail* active_detail{};

// Charge only the outermost of the two observed functions on this thread.
struct Child {
    Detail* const parent = active_detail;
    Child() noexcept { active_detail = nullptr; }
    Child(const Child&) = delete;
    ~Child() { active_detail = parent; }
    void score(int mode, std::uint64_t dt) const noexcept {
        if (parent) {
            parent->score.add(dt);
            if (mode == 2) parent->mode2.add(dt);
        }
    }
    void queue(std::uint64_t dt) const noexcept {
        if (parent) parent->queue.add(dt);
    }
};
} // namespace v3::weekly
