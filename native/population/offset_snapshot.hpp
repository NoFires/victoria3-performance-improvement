#pragma once
#include "api.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace v3 {
// Offline V3C2 only. The caller verifies the source and payload digests before use.
inline std::vector<V3Totals> snapshot_totals(std::span<const uint8_t> data) {
    static_assert(sizeof(size_t) >= 8 && std::endian::native == std::endian::little);
    static_assert(sizeof(V3Pop) == 16);
    auto require = [](bool valid) {
        if (!valid) throw std::invalid_argument("invalid V3C2 projection");
    };
    auto u32 = [&](size_t pos) {
        uint32_t value;
        std::memcpy(&value, data.data() + pos, 4);
        return value;
    };
    constexpr size_t header = 80;
    require(data.size() >= header && data.size() <= UINT32_MAX && std::memcmp(data.data(), "V3C2", 4) == 0);
    const size_t n = u32(4), buildings = u32(8), pops = u32(12);
    const size_t states = header + pops * sizeof(V3Pop);
    const size_t jobs = states + n * 4, cold = jobs + buildings * 12;
    require(n && pops && buildings <= UINT16_MAX && cold + pops * 8 == data.size());
    auto index = [&](size_t offset) {
        require(offset >= states && offset < jobs && (offset - states) % 4 == 0);
        return (offset - states) / 4;
    };
    for (size_t pos = jobs; pos < cold; pos += 12) index(u32(pos + 4));
    std::vector<V3Totals> totals(n);
    for (size_t i = 0; i < n; ++i) {
        totals[i].state = u32(states + i * 4);
        require(totals[i].state != UINT32_MAX);
    }
    for (size_t i = 0; i < pops; ++i) {
        V3Pop row;
        std::memcpy(&row, data.data() + header + i * sizeof(row), sizeof(row));
        const size_t job = u32(cold + i * 8 + 4) >> 16;
        require(row.literate <= row.workforce && job <= buildings);
        if (job) require(u32(jobs + (job - 1) * 12 + 4) == row.state);
        auto& sum = totals[index(row.state)];
        sum.population += uint64_t(row.workforce) + row.dependents;
        sum.workforce += row.workforce;
        sum.literate += row.literate;
    }
    std::sort(totals.begin(), totals.end(), [](const auto& a, const auto& b) { return a.state < b.state; });
    for (size_t i = 1; i < n; ++i) require(totals[i - 1].state != totals[i].state);
    return totals;
}
} // namespace v3
