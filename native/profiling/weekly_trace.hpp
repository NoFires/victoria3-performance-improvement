#pragma once

#include <cstdint>
#include "task_trace.hpp"
#include "valuation.hpp"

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

    Row* record(const profiling::TaskSpan& span, profiling::TaskTrace& timeline) noexcept {
        if (span.key >= 0x612f000 || span.begin < begin || span.begin <= 0 ||
            span.end < span.begin || !timeline.append(span)) return reject();
        return add(span.key, span.end - span.begin);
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
                row.mode2_ticks > row.score_ticks || row.mode2_calls > row.score_calls ||
                (row.mode2_calls == row.score_calls && row.mode2_ticks != row.score_ticks))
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

// Only the controller publishes a sealed window. Invalid observations cannot
// recover. For an I/O failure, resume at the first unpublished file.
struct Publication {
    bool timings{}, valuations{}, stopped{};

    template<class Tasks, class Values, class Summary>
    void flush(Window window, std::unique_ptr<Frame[]>& frames, int count, profiling::TaskTrace& timeline,
               Tasks write_tasks, Values write_values, Summary write_summary) {
        if (stopped) return;
        const auto stop = [&] {
            stopped = true;
            frames.reset();
            timeline = {};
        };
        const auto ticks = (window.end - window.start) / 6;
        if (!frames || count != ticks + 3 || (!timings && !timeline.ready()) || !valuation::ready(ticks))
            return stop();
        for (int i = 0; i < count; ++i)
            if (!frames[i].valid()) return stop();
        if (!timings) {
            if (!write_tasks()) return;
            timings = true;
            timeline = {};
        }
        if (!valuations) valuations = write_values();
        if (!valuations) return;
        // The summary is the completion marker for the whole group.
        if (write_summary()) stop();
    }
};

inline bool write_trace(FILE* out, unsigned long pid, long long frequency, Window window,
                        const Frame* frames, int count) {
    if (std::fprintf(out, "week,2,%lu,%lld,%d,%d\n", pid,
                     frequency, window.start, window.end) < 0) return false;
    for (int i = 0; i < count; ++i) {
        const auto& f = frames[i];
        if (!f.valid() || std::fprintf(out, "tick,%d,%d,%d,%lld,%lld,%u\n", i,
                f.hour, f.after, f.begin, f.end, f.nested) < 0) return false;
        for (const auto& row : f.rows)
            if (row.key && std::fprintf(out, "task,%d,%llu,%u,%lld,%llu,%llu,%llu,%llu,%llu,%llu\n",
                    i, row.key, row.calls, row.ticks, row.queue_calls, row.queue_ticks,
                    row.score_calls, row.score_ticks, row.mode2_calls, row.mode2_ticks) < 0)
                return false;
    }
    return true;
}

} // namespace v3::weekly
