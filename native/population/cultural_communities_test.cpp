#ifdef NDEBUG
#undef NDEBUG
#endif
#include "cultural_communities.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <random>
#include <thread>

using namespace v3::cultural_communities;

static void verify(const std::vector<State>& states) {
    using Write = std::array<size_t, 3>;
    std::vector<Write> expected, actual;
    size_t queries = 0;
    for (size_t i = 0; i < states.size(); ++i) {
        const auto& s = states[i];
        queries += s.types.size();
        for (size_t j = 0; j < s.types.size(); ++j) {
            for (size_t k = 0; k < s.communities.size(); ++k) {
                if (s.types[j] != s.communities[k]) continue;
                expected.push_back({i, j, k});
                break;
            }
        }
    }
    for (unsigned count : {1u, 2u, 4u, 8u}) {
        std::vector<Matches> hits;
        for (const auto& s : states) hits.emplace_back(s.types.size(), 0);
        {
            std::vector<std::jthread> workers;
            for (unsigned worker = 0; worker < count; ++worker)
                workers.emplace_back([&, worker] { assert(lookup(states, hits, worker, count)); });
        }
        actual.clear();
        commit(hits, [&](size_t i, size_t j, size_t k) { actual.push_back({i, j, k}); });
        assert(actual == expected);
    }
    std::printf("PASS culture: states=%zu queries=%zu ordered writes=%zu (1/2/4/8 threads)\n",
                states.size(), queries, expected.size());
}

int main(int argc, char** argv) {
    std::vector<Matches> invalid(1);
    std::vector<State> one = {{{5}, {5}}};
    assert(!lookup(one, invalid, 0, 1));
    assert(!lookup({}, invalid, 0, 1));
    assert(!lookup({}, {}, 0, 0));
    assert(!lookup({}, {}, 2, 2));
    verify({});
    verify({{{5, 69, 5, 2, 133, 5, 69}, {5, 5, 69, 133}},
            {{5, 5, UINT32_MAX, 0, UINT32_MAX}, {0, UINT32_MAX, 5}},
            {{4, 7}, {}}, {{}, {7}}});
    std::mt19937 rng(123);
    std::vector<State> stress(1025);
    for (auto& s : stress) {
        s.types.resize(rng() % 250);
        s.communities.resize(rng() % 170);
        for (auto& id : s.communities) id = (rng() % 80) * 64;
        for (auto& id : s.types) id = (rng() % 100) * 64;
    }
    verify(stress);

    for (int arg = 1; arg < argc; ++arg) {
        std::ifstream in(argv[arg]);
        size_t n, p, c;
        assert(in >> n && n && n <= 10000);
        std::vector<State> states(n);
        for (auto& s : states) {
            assert(in >> p >> c && p <= 100000 && c <= 10000);
            s.types.resize(p);
            s.communities.resize(c);
            for (auto& id : s.types) assert(in >> id);
            for (auto& id : s.communities) assert(in >> id);
        }
        assert((in >> std::ws).eof());
        verify(states);
    }
}
