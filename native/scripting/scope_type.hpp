#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace v3::scope_type {

bool prepare(unsigned char* base, uint64_t mode_bits, bool record);

enum class Mode { off, check, fast, invalid };

constexpr Mode parse(const wchar_t* s, std::size_t n) noexcept {
    if (!n) return Mode::off;
    if (!s) return Mode::invalid;
    if (n == 5 && s[0] == L'c' && s[1] == L'h' && s[2] == L'e' && s[3] == L'c' && s[4] == L'k')
        return Mode::check;
    if (n == 4 && s[0] == L'f' && s[1] == L'a' && s[2] == L's' && s[3] == L't')
        return Mode::fast;
    return Mode::invalid;
}

enum class Hit : unsigned char { idle, armed, seen, closed };
constexpr bool active(Hit state) noexcept {
    return state == Hit::armed || state == Hit::seen;
}
static_assert(!active(Hit::idle) && active(Hit::armed) && active(Hit::seen) && !active(Hit::closed));
inline void capture(std::atomic<Hit>& hit) noexcept {
    Hit expected = Hit::armed;
    if (hit.load(std::memory_order_relaxed) == expected) [[unlikely]]
        hit.compare_exchange_strong(expected, Hit::seen, std::memory_order_relaxed);
}

struct Window {
    int32_t start{}, end{}, ticks{};
    bool closed{}, invalid{}, applied{};
    int32_t entry_start{}, entry_stop{};

    // A missing clock, repeated tick or skipped tick invalidates the run.
    // Stop admission immediately, even when a worker already recorded a hit.
    void update_fast(std::atomic<Hit>& hit, int32_t previous) noexcept {
        if (invalid) {
            hit.store(Hit::closed);
            applied = false;
        } else if (closed) {
            applied = hit.exchange(Hit::closed) == Hit::seen;
        } else if (!previous && ticks) {
            hit.store(Hit::armed);
        }
    }

    // Called once per execution tick. Observing the excluded endpoint
    // confirms that the last included tick finished.
    void visit_entry(int32_t entry) noexcept {
        // In 1.15.3 Processing Tick reports the clock AFTER the six-hour
        // advance. Compare in the entry domain to avoid overflow.
        if (closed || invalid || (!ticks && entry < start - 6)) return;
        if (entry != start - 6 + ticks * 6) {
            invalid = true;
        } else if (entry == end - 6) {
            entry_stop = entry;
            closed = true;
        } else {
            if (!ticks) entry_start = entry;
            ++ticks;
        }
    }
};

inline bool read_window(const wchar_t* s, Window& out) noexcept {
    if (!s) return false;
    auto number = [&](int32_t& n) {
        if (*s < L'1' || *s > L'9') return false;
        while (*s >= L'0' && *s <= L'9') {
            const auto digit = static_cast<int32_t>(*s++ - L'0');
            if (n > (INT32_MAX - digit) / 10) return false;
            n = n * 10 + digit;
        }
        return n % 24 == 0;
    };
    Window w;
    if (!number(w.start) || *s++ != L',' || !number(w.end) || *s) return false;
    const auto duration = w.end - w.start;
    if (duration != 120 * 24) return false;
    out = w;
    return true;
}

} // namespace v3::scope_type
