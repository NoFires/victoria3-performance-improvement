#pragma once

#include <cstdint>

namespace v3::weekly {

struct Window { std::int32_t start{}, end{}; };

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
    if (duration != 60 * 24 && duration != 120 * 24) return false;
    // The final guard begins at end + 6 and advances another six hours.
    if (w.end > INT32_MAX - 12) return false;
    out = w;
    return true;
}

struct Row {
    std::uintptr_t key{};
    std::uint32_t calls{};
    std::int64_t ticks{};
    std::uint64_t queue_ticks{}, queue_calls{};
    std::uint64_t score_ticks{}, score_calls{}, mode2_ticks{}, mode2_calls{};
};

// One writer per command. Only outer task spans are charged to rows.
struct Frame {
    static constexpr unsigned index_bits = 9;
    static constexpr unsigned capacity = 1u << index_bits;
    Row rows[capacity]{};
    std::int32_t hour{}, after{};
    std::int64_t begin{}, end{};
    std::uint32_t lost{}, nested{};

    Row* add(std::uintptr_t key, std::int64_t ticks) noexcept {
        if (!key || ticks < 0) return reject();
        // Task registration RVAs are aligned. Use the high bits of the
        // mixed RVA for placement and the full key for equality.
        const std::uint32_t mixed = static_cast<std::uint32_t>(key) * 2654435761u;
        unsigned pos = mixed >> (32 - index_bits);
        for (unsigned i = 0; i < capacity; ++i) {
            auto& row = rows[pos];
            if (!row.key || row.key == key) {
                if (row.calls == UINT32_MAX || row.ticks > INT64_MAX - ticks)
                    return reject();
                row.key = key;
                ++row.calls;
                row.ticks += ticks;
                return &row;
            }
            pos = (pos + 1) & (capacity - 1);
        }
        return reject();
    }

    bool valid() const noexcept {
        if (lost || begin <= 0 || end <= begin) return false;
        // Subtract to avoid overflowing when several rows are corrupt.
        auto remaining = end - begin;
        for (const auto& row : rows) {
            if (!row.key) {
                if (row.calls || row.ticks || row.queue_ticks || row.queue_calls ||
                    row.score_ticks || row.score_calls || row.mode2_ticks || row.mode2_calls)
                    return false;
                continue;
            }
            if (!row.calls || row.ticks < 0 || row.ticks > remaining) return false;
            if ((!row.queue_calls && row.queue_ticks) || (!row.score_calls && row.score_ticks) ||
                (!row.mode2_calls && row.mode2_ticks)) return false;
            // Queue and score spans are disjoint. Mode 2 is included in score.
            const auto budget = static_cast<std::uint64_t>(row.ticks);
            if (row.queue_ticks > budget || row.score_ticks > budget - row.queue_ticks ||
                row.mode2_ticks > row.score_ticks || row.mode2_calls > row.score_calls)
                return false;
            remaining -= row.ticks;
        }
        return true;
    }

private:
    Row* reject() noexcept {
        if (lost != UINT32_MAX) ++lost;
        return nullptr;
    }
};

} // namespace v3::weekly
