#pragma once

#include <atomic>
#include <bit>
#include <cstdint>
#include "first_seen.hpp"

namespace v3::ai::command_ids {

bool prepare(unsigned char* base, std::uint64_t mode, bool record);
// Published before enabling hooks. No TLS on the normal player path.
inline bool active = false;

inline thread_local bool in_command = false;

class CommandScope {
    const bool previous = in_command;
public:
    CommandScope(unsigned id, int nested, unsigned role) noexcept {
        in_command = id == 0x604d && nested && !role;
    }
    CommandScope(const CommandScope&) = delete;
    ~CommandScope() { in_command = previous; }
};

using Word = std::int64_t;
struct Pair { Word first, second; };
constexpr int limit = 32768;

inline bool eligible(int count, unsigned disabled, int size, int capacity) noexcept {
    return count >= 128 && count <= limit && !disabled && !size && capacity >= 0;
}

// 0xD80190 constructs a vector with inline storage for thirteen pairs.
// A reserved, reused or externally allocated vector takes the original path.
inline bool inline_output(const unsigned char* out, const void* data, const void* allocator,
                          int capacity) noexcept {
    return out && capacity == 13 && data == out + 0x20 && allocator == out + 0x18;
}

// Observe completed calls, including small-list fallbacks. Mix call boundaries
// and ordered native pairs. Never evaluate twice or read unvisited item IDs.
struct Audit {
    static constexpr std::uint64_t basis = 14695981039346656037ULL;
    std::uint64_t calls{}, inputs{}, outputs{}, shape = basis, values = basis;

    static constexpr std::uint64_t mix(std::uint64_t state, std::uint64_t word) noexcept {
        return (state ^ word) * 1099511628211ULL;
    }

    template<class Read>
    bool observe(int n, int size, int capacity, Read read) noexcept {
        if (n < 0 || size < 0 || size > n || size > capacity) return false;
        shape = mix(mix(shape, n), size);
        values = mix(mix(values, n), size);
        for (int i = 0; i < size; ++i) {
            const auto pair = read(i);
            values = mix(mix(values, pair.first), pair.second);
        }
        ++calls;
        inputs += n;
        outputs += size;
        return true;
    }
};

// One fixed workspace per process. Concurrent and recursive visits never wait.
struct Workspace {
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    FirstSeen<limit> seen;
};

struct Lease {
    Workspace& workspace;
    const bool acquired;
    explicit Lease(Workspace& w) : workspace(w), acquired(!w.busy.test_and_set(std::memory_order_acquire)) {}
    Lease(const Lease&) = delete;
    ~Lease() { if (acquired) workspace.busy.clear(std::memory_order_release); }
};

inline Word subtract(Word a, Word b) noexcept {
    return std::bit_cast<Word>(std::uint64_t(a) - std::uint64_t(b));
}

// The index is used for membership only. Do not visit the tail after exhaustion.
// A duplicate must still emit a zero pair at its original position.
template<class At, class Key, class Evaluate, class Append>
unsigned process(FirstSeen<limit>& seen, int n, Word left,
                 At at, Key key, Evaluate evaluate, Append append) {
    seen.reset();
    unsigned repeats = 0;
    for (int i = 0; i < n && left > 0; ++i) {
        auto item = at(i);
        Pair value{};
        if (seen.insert(key(item))) value = evaluate(item, left);
        else ++repeats;
        append(value);
        left = subtract(left, value.first);
    }
    return repeats;
}

}  // namespace v3::ai::command_ids
