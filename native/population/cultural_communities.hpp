#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

// Offline snapshots only. The native population statistics task can rebuild the list.
namespace v3::cultural_communities {
struct State {
    std::vector<uint32_t> types, communities;
};
using Matches = std::vector<size_t>;

[[nodiscard]] inline bool lookup(std::span<const State> states, std::span<Matches> hits,
                                 unsigned worker, unsigned count) noexcept {
    if (worker >= count || states.size() != hits.size()) return false;
    for (size_t i = worker; i < states.size(); i += count) {
        const auto& s = states[i];
        auto& out = hits[i];
        if (out.size() != s.types.size()) return false;
        for (size_t j = 0; j < s.types.size(); ++j) {
            const auto it = std::find(s.communities.begin(), s.communities.end(), s.types[j]);
            out[j] = it == s.communities.end() ? SIZE_MAX : size_t(it - s.communities.begin());
        }
    }
    return true;
}

// Preserve the input state and type order even for repeated matches.
template<class Write>
void commit(std::span<const Matches> hits, Write&& write) {
    for (size_t i = 0; i < hits.size(); ++i)
        for (size_t j = 0; j < hits[i].size(); ++j)
            if (hits[i][j] != SIZE_MAX) write(i, j, hits[i][j]);
}
} // namespace v3::cultural_communities
