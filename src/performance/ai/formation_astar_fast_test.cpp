#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "formation_astar_fast.hpp"

namespace {

using namespace v3::formation_astar_fast;
using v3::astar_fast::SearchScratch;
using v3::astar_fast::Seg80;

struct FakeMeta {
    std::uint8_t pad0[4]{};
    std::uint16_t flags = 0;
    std::uint8_t pad1[10]{};
    std::int64_t x = 0;
    std::int64_t y = 0;
};

struct FakeEdgeMeta {
    std::uint8_t pad0[4]{};
    std::uint8_t type = 0;
    std::uint8_t pad1[19]{};
    std::int64_t dist = 0;
};

struct FakeEdge {
    std::uint64_t pad0 = 0;
    const FakeEdgeMeta* meta = nullptr;
    const unsigned char* a = nullptr;
    const unsigned char* b = nullptr;
    std::int64_t cost = 0;
    std::uint8_t pad1[12]{};
    std::int32_t cross_region = 1;
};
static_assert(offsetof(FakeEdge, cross_region) == 0x34);

struct FakeNode {
    std::int32_t id = 0;
    std::uint16_t pad0 = 0;
    std::uint16_t prov = 0;
    const FakeMeta* meta = nullptr;
    std::int32_t region = 0;
    std::uint32_t pad1 = 0;
    const unsigned char* const* edges = nullptr;
    std::uint32_t cap = 0;
    std::int32_t edge_count = 0;
};

struct FakeQuery {
    alignas(16) unsigned char hdr[0x40]{};
    Seg80* arr = nullptr;
    std::int32_t cap = 0;
    std::int32_t len = 0;
    std::uint64_t alloc_pad = 0;
    std::int64_t f58 = 0;
    std::int64_t f60 = 0;
    std::vector<Seg80> storage;

    void push(const Seg80* s) {
        storage.push_back(*s);
        arr = storage.data();
        len = static_cast<std::int32_t>(storage.size());
    }
};
static_assert(offsetof(FakeQuery, arr) == 0x40 && offsetof(FakeQuery, len) == 0x4c &&
              offsetof(FakeQuery, f58) == 0x58 && offsetof(FakeQuery, f60) == 0x60);

void test_env_and_summary() {
    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));
    assert(!parse_shadow_env(nullptr));
    assert(parse_shadow_env("1"));

    char buf[256]{};
    assert(format_summary(buf, sizeof(buf), 1u, 1u, 9ULL, 2ULL, 9ULL, 0ULL, 0x0u) > 0);
    assert(std::strcmp(
        buf,
        "[formation_astar_fast] enabled=1 shadow=1 fast_hits=9 fallbacks=2 "
        "shadow_checked=9 shadow_mismatches=0 mismatch_mask=0x0\n") == 0);
    assert(format_summary(buf, sizeof(buf), 1u, 1u, 7ULL, 1ULL, 7ULL, 1ULL, 0x2u) > 0);
    assert(std::strcmp(
        buf,
        "[formation_astar_fast] enabled=1 shadow=1 fast_hits=7 fallbacks=1 "
        "shadow_checked=7 shadow_mismatches=1 mismatch_mask=0x2\n") == 0);
}

void test_sea_path_and_filters_and_tiebreak() {
    FakeMeta sea_m0{}, sea_m1{}, sea_m2{}, sea_m3{}, land_m{};
    sea_m0.flags = 0; sea_m0.x = 1; sea_m0.y = 2;
    sea_m1.flags = 0; sea_m1.x = 3; sea_m1.y = 4;
    sea_m2.flags = 0; sea_m2.x = 5; sea_m2.y = 6;
    sea_m3.flags = 0; sea_m3.x = 7; sea_m3.y = 8;
    land_m.flags = 1;

    FakeNode n0{0, 0, 10, &sea_m0, 1, 0, nullptr, 0, 0};
    FakeNode n1{1, 0, 11, &sea_m1, 1, 0, nullptr, 0, 0};
    FakeNode n2{2, 0, 12, &sea_m2, 1, 0, nullptr, 0, 0};
    FakeNode n3{3, 0, 13, &sea_m3, 1, 0, nullptr, 0, 0};
    FakeNode n_land{0, 0, 14, &land_m, 1, 0, nullptr, 0, 0};

    FakeEdgeMeta sea_em{ {}, 1, {}, 100 };
    FakeEdgeMeta port_em{ {}, 6, {}, 999 };
    FakeEdge e01{0, &sea_em, reinterpret_cast<const unsigned char*>(&n0),
                 reinterpret_cast<const unsigned char*>(&n1), 50, {}, 1};
    FakeEdge e02{0, &sea_em, reinterpret_cast<const unsigned char*>(&n0),
                 reinterpret_cast<const unsigned char*>(&n2), 50, {}, 1};
    FakeEdge e_port{0, &port_em, reinterpret_cast<const unsigned char*>(&n0),
                    reinterpret_cast<const unsigned char*>(&n3), 1, {}, 1};
    FakeEdge e13{0, &sea_em, reinterpret_cast<const unsigned char*>(&n1),
                 reinterpret_cast<const unsigned char*>(&n3), 20, {}, 1};
    const unsigned char* adj0[3] = {
        reinterpret_cast<const unsigned char*>(&e_port), // skipped (type 6)
        reinterpret_cast<const unsigned char*>(&e02),
        reinterpret_cast<const unsigned char*>(&e01),
    };
    const unsigned char* adj1[1] = {reinterpret_cast<const unsigned char*>(&e13)};
    n0.edges = adj0; n0.edge_count = 3;
    n1.edges = adj1; n1.edge_count = 1;

    alignas(16) unsigned char self[0x40]{};
    SearchScratch scratch;
    const unsigned char* goal = nullptr;

    // Sea/land mismatch and node_count==0 early exits must preserve self+0x28.
    store_u<std::int32_t>(self + 0x28u, 99);
    SearchStatus st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n_land), nullptr, 0, 4, true, 1000, scratch,
        [](const unsigned char*) { return true; },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [](unsigned char*, const Seg80*) {},
        [](Seg80*, Seg80*) {},
        goal);
    assert(st == SearchStatus::ok && goal == nullptr);
    assert(load_u<std::int32_t>(self + 0x28u) == 99);

    st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n0), nullptr, 0, 0, true, 1000, scratch,
        [](const unsigned char*) { return true; },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [](unsigned char*, const Seg80*) {},
        [](Seg80*, Seg80*) {},
        goal);
    assert(st == SearchStatus::ok && goal == nullptr);
    assert(load_u<std::int32_t>(self + 0x28u) == 99);

    // Regression (0xcbea57): consecutive calls on same self reset self+0x28 before popping.
    // Tie-break: n1 (id=1, cost=50) pops before n2 (id=2, cost=50).
    st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n0), nullptr, 0, 4, true, 1000, scratch,
        [&](const unsigned char* cur) { return cur == reinterpret_cast<const unsigned char*>(&n1) ||
                                               cur == reinterpret_cast<const unsigned char*>(&n2); },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [](unsigned char*, const Seg80*) {},
        [](Seg80*, Seg80*) {},
        goal);
    assert(st == SearchStatus::ok && goal == reinterpret_cast<const unsigned char*>(&n1));
    assert(load_u<std::int32_t>(self + 0x28u) == 2); // n0, n1 (reset from 99!)

    // Second consecutive call on same self must reset visited from 2 -> 2 (not 4).
    st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n0), nullptr, 0, 4, true, 1000, scratch,
        [&](const unsigned char* cur) { return cur == reinterpret_cast<const unsigned char*>(&n1); },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [](unsigned char*, const Seg80*) {},
        [](Seg80*, Seg80*) {},
        goal);
    assert(st == SearchStatus::ok && goal == reinterpret_cast<const unsigned char*>(&n1));
    assert(load_u<std::int32_t>(self + 0x28u) == 2);

    // Path reconstruction with out_query (n0 -> n1 -> n3, port skipped).
    FakeQuery q{};
    store_u<std::int32_t>(self + 0x28u, 0);
    st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n0), reinterpret_cast<unsigned char*>(&q),
        0, 4, true, 1000, scratch,
        [&](const unsigned char* cur) { return cur == reinterpret_cast<const unsigned char*>(&n3); },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [&](unsigned char*, const Seg80* s) { q.push(s); },
        [](Seg80* b, Seg80* e) { std::reverse(b, e); },
        goal);
    assert(st == SearchStatus::ok && goal == reinterpret_cast<const unsigned char*>(&n3));
    assert(q.len == 2 && q.f58 == 70 && q.f60 == 200);
    assert(q.storage[0].from_node == reinterpret_cast<const unsigned char*>(&n0));
    assert(q.storage[0].to_node == reinterpret_cast<const unsigned char*>(&n1));
    assert(q.storage[1].from_node == reinterpret_cast<const unsigned char*>(&n1));
    assert(q.storage[1].to_node == reinterpret_cast<const unsigned char*>(&n3));
    assert(q.hdr[0x10] == 1 && q.hdr[0x30] == 1);
    assert(load_u<const unsigned char*>(q.hdr + 0x18) == reinterpret_cast<const unsigned char*>(&n0));
    assert(load_u<const unsigned char*>(q.hdr + 0x38) == reinterpret_cast<const unsigned char*>(&n3));

    // Losing the first edge must not publish the final segment as a complete route.
    FakeQuery partial{};
    partial.hdr[0] = 17;
    partial.push(&q.storage[0]);
    partial.f58 = 50;
    partial.f60 = 100;
    unsigned char before[0x68];
    std::memcpy(before, &partial, sizeof(before));
    const auto expect_fallback = [&](const unsigned char* predecessor, bool stale = false) {
        store_u<std::int32_t>(self + 0x28, 99);
        const auto result = run_dijkstra(
            self, e01.a, reinterpret_cast<unsigned char*>(&partial), 0, 4, true, 1000, scratch,
            [&](const unsigned char* cur) {
                if (cur != e13.b) return false;
                scratch.came_from[1] = predecessor;
                if (stale) scratch.mark[1] = scratch.generation - 1; // closed in the previous search
                return true;
            },
            [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
            [](unsigned char*, const Seg80*) { assert(false); },
            [](Seg80*, Seg80*) { assert(false); }, goal);
        assert(result == SearchStatus::fallback && !goal);
        assert(load_u<std::int32_t>(self + 0x28) == 99);
        assert(!std::memcmp(before, &partial, sizeof(before)));
    };
    expect_fallback(nullptr);
    expect_fallback(adj0[1]); // disconnected predecessor
    expect_fallback(adj1[0]); // cycle n3 -> n1 -> n3
    expect_fallback(adj0[2], true); // valid edge, stale intermediate node
    FakeEdge detached = e01;
    detached.meta = nullptr;
    expect_fallback(reinterpret_cast<const unsigned char*>(&detached));

    // Skip empty slots and incomplete objects, but do not infer a route from a missing table.
    FakeEdge missing = e01;
    missing.meta = nullptr;
    const unsigned char* sparse[] = {nullptr, reinterpret_cast<const unsigned char*>(&missing),
                                     adj0[1], adj0[2]};
    n0.edges = sparse;
    n0.edge_count = 4;
    n2.meta = nullptr;
    int predicates = 0;
    const auto search = [&] {
        return run_dijkstra(
            self, e01.a, nullptr, 0, 4, true, 1000, scratch,
            [&](const unsigned char* cur) { ++predicates; return cur == e13.b; },
            [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
            [](unsigned char*, const Seg80*) { assert(false); },
            [](Seg80*, Seg80*) { assert(false); }, goal);
    };
    assert(search() == SearchStatus::ok && goal == e13.b && predicates == 3);
    n0.edges = nullptr;
    expect_fallback(nullptr);
    n0.edge_count = -1;
    expect_fallback(nullptr);
    n0.edge_count = 0;
    assert(search() == SearchStatus::ok && !goal && predicates == 4);
    n0.edges = adj0;
    n0.edge_count = 3;
    n2.meta = &sea_m2;

    // max_cost cutoff stops before incrementing visited for pruned goal.
    store_u<std::int32_t>(self + 0x28u, 0);
    st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n0), nullptr, 0, 4, true, 60, scratch,
        [&](const unsigned char* cur) { return cur == reinterpret_cast<const unsigned char*>(&n3); },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [](unsigned char*, const Seg80*) {},
        [](Seg80*, Seg80*) {},
        goal);
    assert(st == SearchStatus::ok && goal == nullptr);
    assert(load_u<std::int32_t>(self + 0x28u) == 3); // n0, n1, n2 popped; n3 (g=70) pruned.
}

// Each of the six undirected edges is absent or costs 0, 1 or 3. Reuse scratch
// across all graphs, including after a failed reconstruction in the previous one.
void test_four_node_routes() {
    constexpr int inf = 1000, costs[] = {inf, 0, 1, 3};
    SearchScratch scratch;
    FakeMeta sea{};
    FakeEdgeMeta water{{}, 1, {}, 7};
    for (int graph = 0; graph < 4096; ++graph) {
        FakeNode nodes[4]{};
        FakeEdge edges[6]{};
        const unsigned char* adj[4][3]{};
        const auto node = [&](int i) { return reinterpret_cast<const unsigned char*>(&nodes[i]); };
        int weight[4][4]{}, slot = 0;
        for (int i = 0; i < 4; ++i) {
            nodes[i].id = nodes[i].prov = i;
            nodes[i].meta = &sea;
            nodes[i].edges = adj[i];
            for (int j = i + 1; j < 4; ++j) {
                const int cost = costs[(graph >> (2 * slot)) & 3];
                weight[i][j] = weight[j][i] = cost;
                auto& edge = edges[slot++];
                if (cost == inf) continue;
                edge = FakeEdge{0, &water, node(i), node(j), cost};
                for (int k : {i, j})
                    adj[k][nodes[k].edge_count++] = reinterpret_cast<const unsigned char*>(&edge);
            }
        }
        // Independent shortest cost by relaxing all edges for up to three hops.
        int dist[] = {0, inf, inf, inf};
        for (int pass = 0; pass < 3; ++pass)
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j)
                    dist[j] = std::min(dist[j], dist[i] + weight[i][j]);

        int broken = -1;
        const auto check = [&](bool ok) {
            if (ok) return;
            std::fprintf(stderr, "formation graph=%d broken_predecessor=%d\n", graph, broken);
            std::abort();
        };
        const auto run = [&](FakeQuery& q) {
            unsigned char self[0x40]{}, before[0x68];
            store_u<std::int32_t>(self + 0x28, 91);
            std::memcpy(before, &q, sizeof(before));
            const unsigned char* goal = nullptr;
            const auto status = run_dijkstra(
                self, node(0), reinterpret_cast<unsigned char*>(&q), 0, 4, true, dist[3], scratch,
                [&](const unsigned char* cur) {
                    if (cur != node(3)) return false;
                    if (broken >= 0) scratch.came_from[broken] = nullptr;
                    return true;
                },
                [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
                [&](unsigned char*, const Seg80* s) { check(broken < 0); q.push(s); },
                [&](Seg80* b, Seg80* e) { check(broken < 0); std::reverse(b, e); }, goal);
            if (broken >= 0) {
                check(status == SearchStatus::fallback && !goal && load_u<int>(self + 0x28) == 91);
            } else {
                check(status == SearchStatus::ok && goal == (dist[3] < inf ? node(3) : nullptr));
            }
            if (!goal) check(!std::memcmp(before, &q, sizeof(before)));
        };
        FakeQuery q{};
        run(q);
        if (dist[3] == inf) continue;
        check(q.len >= 1 && q.len <= 3 && q.storage.size() == static_cast<std::size_t>(q.len));
        int last = 0, total = 0;
        for (const auto& seg : q.storage) {
            const int next = seg.to_prov;
            check(next < 4 && next != last && seg.from_node == node(last) && seg.to_node == node(next));
            check(seg.from_prov == last && weight[last][next] == seg.edge_cost);
            total += weight[last][next];
            last = next;
        }
        check(last == 3 && total == dist[3] && q.f58 == total && q.f60 == 7 * q.len);
        for (const auto& seg : q.storage) {
            broken = seg.to_prov;
            run(q); // The prior successful result must survive a break at any depth.
        }
    }
}

void test_same_region_only_land() {
    FakeMeta lm{}; lm.flags = 1;
    FakeNode n0{0, 0, 1, &lm, 10, 0, nullptr, 0, 0};
    FakeNode n1{1, 0, 2, &lm, 20, 0, nullptr, 0, 0};
    FakeEdgeMeta em{ {}, 3, {}, 10 };
    FakeEdge e{0, &em, reinterpret_cast<const unsigned char*>(&n0),
               reinterpret_cast<const unsigned char*>(&n1), 5, {}, 1};
    const unsigned char* adj0[1] = {reinterpret_cast<const unsigned char*>(&e)};
    n0.edges = adj0; n0.edge_count = 1;

    alignas(16) unsigned char self[0x40]{};
    SearchScratch scratch;
    const unsigned char* goal = nullptr;

    // same_region_only == 1 blocks edge to n1 (region 20 != 10).
    SearchStatus st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n0), nullptr, 1, 2, false, 100, scratch,
        [&](const unsigned char* cur) { return cur == reinterpret_cast<const unsigned char*>(&n1); },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [](unsigned char*, const Seg80*) {},
        [](Seg80*, Seg80*) {},
        goal);
    assert(st == SearchStatus::ok && goal == nullptr);

    // same_region_only == 0 allows crossing to n1.
    st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n0), nullptr, 0, 2, false, 100, scratch,
        [&](const unsigned char* cur) { return cur == reinterpret_cast<const unsigned char*>(&n1); },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [](unsigned char*, const Seg80*) {},
        [](Seg80*, Seg80*) {},
        goal);
    assert(st == SearchStatus::ok && goal == reinterpret_cast<const unsigned char*>(&n1));

    // cross_region == 0 edge from different-region cur is skipped (but from start_region allowed).
    e.cross_region = 0;
    st = run_dijkstra(
        self, reinterpret_cast<const unsigned char*>(&n0), nullptr, 0, 2, false, 100, scratch,
        [&](const unsigned char* cur) { return cur == reinterpret_cast<const unsigned char*>(&n1); },
        [](const unsigned char*, const unsigned char*, std::uint8_t) { return true; },
        [](unsigned char*, const Seg80*) {},
        [](Seg80*, Seg80*) {},
        goal);
    assert(st == SearchStatus::ok && goal == reinterpret_cast<const unsigned char*>(&n1));
}

} // namespace

int main() {
    test_env_and_summary();
    test_sea_path_and_filters_and_tiebreak();
    test_four_node_routes();
    test_same_region_only_land();
    std::printf("formation_astar_fast_test PASS\n");
    return 0;
}
