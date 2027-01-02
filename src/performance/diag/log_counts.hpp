// SPDX-License-Identifier: MIT
#pragma once
#include "log_filter.hpp"
#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_log_filter.h"

namespace v3::log_filter {

// Lifetime is independent of filter eviction and the idle window. Keep only
// numeric keys. Bounded probing avoids unbounded work under the sink lock.
struct ErrorCounts {
    static constexpr std::size_t capacity = 65536;
    struct Row {
        V3PerfLogKey key;
        std::uint64_t seen, suppressed;
    };
    Row rows[capacity]{};
    std::uint64_t eligible{}, suppressed{}, untracked{};

    std::size_t find(V3PerfLogKey key) const noexcept {
        for (std::size_t i = 0; i < 32; ++i) {
            const auto n = (key.a + i) & (capacity - 1);
            const auto& r = rows[n];
            if (!r.seen || (r.key.a == key.a && r.key.b == key.b)) return n;
        }
        return capacity;
    }

    // Called only for filter-eligible err(4). Payload and filename have
    // already passed is_exempt's size checks. Reuse the row on repeat hits.
    void record(const LogMsg& msg, Decision d) noexcept {
        if (msg.level != 4 || !d.slot) return;
        ++eligible;
        const bool hidden = d.action == Action::Suppress || d.action == Action::EmitSummary;
        if (hidden) ++suppressed;
        auto& id = d.slot->error_row;
        if (!id) {
            char source[kMaxFileHashBytes + 16]{};
            if (msg.source.filename && *msg.source.filename)
                std::snprintf(source, sizeof(source), "%s:%d", msg.source.filename, msg.source.line);
            const auto key = v3perf_log_key(source, msg.payload.data, msg.payload.size);
            const auto i = find(key);
            if (i < capacity) rows[i].key = key;
            id = static_cast<std::uint32_t>(i + 1);
        }
        if (id > capacity) { ++untracked; return; }
        auto& row = rows[id - 1];
        ++row.seen;
        if (hidden) ++row.suppressed;
    }

    V3PerfLogCounts read(const V3PerfLogKey* key, std::uint64_t exempt, std::uint64_t critical) const noexcept {
        V3PerfLogCounts out{sizeof(V3PerfLogCounts), 0, eligible + exempt, suppressed,
                           exempt, untracked, critical, 0, 0};
        if (key) {
            auto i = find(*key);
            if (i < capacity) {
                out.matches = rows[i].seen;
                out.matches_suppressed = rows[i].suppressed;
            }
        }
        return out;
    }
};

extern const V3PerfLogFilterV1 counts_service;
void enable_counts() noexcept;

} // namespace v3::log_filter
