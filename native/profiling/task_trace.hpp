#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <new>

namespace v3::profiling {

// Shared with the continuous task recorder. The window takes only one pair of
// QPC readings per outer task, independent of how many reports consume it.
struct TaskSpan {
    long long begin, end;
    std::uintptr_t key;

    bool write(FILE* out, unsigned sequence, long long frequency) const noexcept {
        return std::fprintf(out, "%u,%llx,%lld,%lld,%lld\n", sequence,
                            static_cast<unsigned long long>(key), begin, end, frequency) > 0;
    }
};

// Only the simulation thread appends. Publish after the last guard tick. Unlike
// the continuous ring, this log must detect a missing tail without a later row.
class TaskTrace {
    std::unique_ptr<TaskSpan[]> rows;
    unsigned count{}, capacity{};

public:
    bool reserve(unsigned limit) noexcept {
        if (!limit || rows) return false;
        rows.reset(new (std::nothrow) TaskSpan[limit]);
        capacity = limit;
        return rows != nullptr;
    }

    bool enabled() const noexcept { return rows != nullptr; }
    bool ready() const noexcept { return count != 0; }

    bool append(const TaskSpan& span) noexcept {
        if (!rows) return true;
        if (count >= capacity || !span.key || span.begin <= 0 || span.end < span.begin ||
            (count && span.begin < rows[count - 1].end)) return false;
        rows[count++] = span;
        return true;
    }

    bool write(FILE* out, long long frequency) const noexcept {
        if (!ready() || frequency <= 0) return false;
        for (unsigned i = 0; i < count; ++i)
            if (!rows[i].write(out, i + 1, frequency)) return false;
        return true;
    }
};
} // namespace v3::profiling
