// Offline unit & concurrency test for supply_astar_fast.hpp & EpochStatePassCache.
#include "supply_astar_fast.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <thread>
#include <vector>

using v3::astar_fast::EpochStatePassCache;
using v3::astar_fast::Seg80;
using namespace v3::supply_astar_fast;

static std::size_t alloc_limit = SIZE_MAX;
static int allocations_left = -1;
__attribute__((noinline)) void* operator new(std::size_t n) {
    if (n <= alloc_limit && allocations_left != 0) {
        if (allocations_left > 0) --allocations_left;
        if (auto* p = std::malloc(n ? n : 1)) return p;
    }
    throw std::bad_alloc{};
}
__attribute__((noinline)) void operator delete(void* p) noexcept { std::free(p); }
__attribute__((noinline)) void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

struct FakeMeta {
    std::uint8_t pad0[4]{};
    std::uint16_t flags = 0;
    std::uint8_t pad1[10]{};
    std::int64_t x = 0;
    std::int64_t y = 0;
};
static_assert(offsetof(FakeMeta, flags) == 4 && offsetof(FakeMeta, x) == 0x10 &&
              offsetof(FakeMeta, y) == 0x18);

struct FakeEdgeMeta {
    std::uint8_t pad0[4]{};
    std::uint8_t type = 0;
    std::uint8_t pad1[19]{};
    std::int64_t dist = 0;
};
static_assert(offsetof(FakeEdgeMeta, type) == 4 && offsetof(FakeEdgeMeta, dist) == 0x18);

struct FakeEdge {
    std::uint64_t pad0 = 0;
    const FakeEdgeMeta* meta = nullptr;
    const unsigned char* a = nullptr;
    const unsigned char* b = nullptr;
    std::int64_t cost = 0;
};
static_assert(offsetof(FakeEdge, meta) == 8 && offsetof(FakeEdge, a) == 0x10 &&
              offsetof(FakeEdge, b) == 0x18 && offsetof(FakeEdge, cost) == 0x20);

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
static_assert(offsetof(FakeNode, prov) == 6 && offsetof(FakeNode, meta) == 8 &&
              offsetof(FakeNode, region) == 0x10 && offsetof(FakeNode, edges) == 0x18 &&
              offsetof(FakeNode, edge_count) == 0x24);

} // namespace

int main() {
    // Both A* paths must be able to retry after partial allocation or heap growth failure.
    {
        using v3::astar_fast::HeapNode;
        using v3::astar_fast::SearchScratch;
        using v3::astar_fast::heap_push;
        const HeapNode start{7, 0, nullptr, 0, 4};
        SearchScratch scratch;
        assert(!scratch.begin(7, start));
        for (auto limit : {0u, 256u, 512u}) {
            scratch = {};
            alloc_limit = limit;
            assert(!scratch.begin(64, start));
            assert(scratch.mark.empty() && scratch.g_score.empty() && scratch.came_from.empty());
            alloc_limit = SIZE_MAX;
            assert(scratch.begin(64, start));
            assert(scratch.heap.size() == 1 && scratch.heap.front().id == 7);
            assert(scratch.mark.size() == 64 && scratch.g_score.size() == 64 &&
                   scratch.came_from.size() == 64);
        }
        scratch.heap.resize(scratch.heap.capacity());
        alloc_limit = 0;
        assert(!heap_push(scratch.heap, start));
        assert(scratch.heap.size() == scratch.heap.capacity());
        scratch.generation = 0xfffau;
        scratch.mark[1] = 2;
        assert(scratch.begin(64, start));
        assert(scratch.begin(64, start));
        assert(scratch.generation == 2 && scratch.mark[1] == 0 && scratch.heap.size() == 1);
        alloc_limit = SIZE_MAX;
    }
#ifdef V3_PROFILE
    assert(ai_elapsed_us(20, 70, 10000000, 1, 1) == 5);
    assert(ai_elapsed_us(20, 20, 10000000, 1, 1) == 0);
    assert(ai_elapsed_us(0, 70, 10000000, 1, 1) < 0);
    assert(ai_elapsed_us(70, 20, 10000000, 1, 1) < 0);
    assert(ai_elapsed_us(20, 70, 0, 1, 1) < 0);
    assert(ai_elapsed_us(20, INT64_MAX, 1, 1, 1) < 0);
    assert(ai_elapsed_us(20, 70, 10000000, 1, 2) < 0);
#endif

    // 1. Caller return-address gating (all 4 direct callers of 0x0cbe060).
    assert(is_cbe060_caller_ret(rva_ret_cbcefd));
    assert(is_cbe060_caller_ret(rva_ret_cbd01f));
    assert(is_cbe060_caller_ret(rva_ret_cc145d));
    assert(is_cbe060_caller_ret(rva_ret_1558183));
    assert(!is_cbe060_caller_ret(0x0cc1743u));
    assert(!is_cbe060_caller_ret(0u));

    // 2. Port-jump endpoint resolution (0xcbe160..0xcbe1dc / 0xcbe2cb..0xcbe33b) & Seg80 construction.
    {
        FakeMeta land_m{}, sea_m{};
        land_m.flags = 1; // land ((flags & 0x7f) != 0)
        land_m.x = 100000;
        land_m.y = 200000;
        sea_m.flags = 0;  // sea ((flags & 0x7f) == 0)
        sea_m.x = 300000;
        sea_m.y = 400000;

        FakeEdgeMeta land_em{}, port_em{};
        land_em.type = 3;
        land_em.dist = 111;
        port_em.type = 6;
        port_em.dist = 777;

        FakeNode land_n{}, sea_n{};
        land_n.id = 10;
        land_n.prov = 55;
        land_n.meta = &land_m;
        sea_n.id = 20;
        sea_n.prov = 88;
        sea_n.meta = &sea_m;

        FakeEdge e_land{}, e_port{};
        e_land.meta = &land_em;
        e_land.a = reinterpret_cast<const unsigned char*>(&land_n);
        e_land.b = reinterpret_cast<const unsigned char*>(&land_n);
        e_land.cost = 50;

        e_port.meta = &port_em;
        e_port.a = reinterpret_cast<const unsigned char*>(&land_n);
        e_port.b = reinterpret_cast<const unsigned char*>(&sea_n);
        e_port.cost = 999;

        const unsigned char* land_edges[2] = {
            reinterpret_cast<const unsigned char*>(&e_land),
            reinterpret_cast<const unsigned char*>(&e_port),
        };
        land_n.edges = land_edges;
        land_n.edge_count = 2;

        const unsigned char* port = nullptr;
        // Land search on land node -> returns land_n with no port jump.
        const unsigned char* r1 =
            resolve_endpoint_node(reinterpret_cast<const unsigned char*>(&land_n), false, port);
        assert(r1 == reinterpret_cast<const unsigned char*>(&land_n) && port == nullptr);

        // Land search on sea node -> fails (nullptr).
        const unsigned char* r2 =
            resolve_endpoint_node(reinterpret_cast<const unsigned char*>(&sea_n), false, port);
        assert(r2 == nullptr && port == nullptr);

        // Sea search on sea node -> returns sea_n directly, no port jump.
        const unsigned char* r3 =
            resolve_endpoint_node(reinterpret_cast<const unsigned char*>(&sea_n), true, port);
        assert(r3 == reinterpret_cast<const unsigned char*>(&sea_n) && port == nullptr);

        // Sea search on land node with port edge -> jumps to sea_n and records e_port!
        const unsigned char* r4 =
            resolve_endpoint_node(reinterpret_cast<const unsigned char*>(&land_n), true, port);
        assert(r4 == reinterpret_cast<const unsigned char*>(&sea_n));
        assert(port == reinterpret_cast<const unsigned char*>(&e_port));

        // Verify Seg80 direction for start_port (land -> sea) and goal_port (sea -> land).
        const Seg80 s_start = make_seg80(reinterpret_cast<const unsigned char*>(&land_n),
                                         reinterpret_cast<const unsigned char*>(&sea_n), port);
        assert(s_start.from_pos[0] == 100000 && s_start.from_pos[1] == 200000);
        assert(s_start.to_pos[0] == 300000 && s_start.to_pos[1] == 400000);
        assert(s_start.from_prov == 55 && s_start.to_prov == 88);
        assert(s_start.edge_meta_dist == 777 && s_start.edge_cost == 999);
        assert(s_start.from_node == reinterpret_cast<const unsigned char*>(&land_n));
        assert(s_start.to_node == reinterpret_cast<const unsigned char*>(&sea_n));
        assert(s_start.edge == port);

        // Sea search on land node WITHOUT port edge -> fails (nullptr).
        land_n.edge_count = 1;
        const unsigned char* r5 =
            resolve_endpoint_node(reinterpret_cast<const unsigned char*>(&land_n), true, port);
        assert(r5 == nullptr && port == nullptr);

        // Do not publish a port edge without a usable opposite endpoint.
        land_n.edge_count = 2;
        e_port.b = nullptr;
        assert(!resolve_endpoint_node(e_port.a, true, port) && !port);
        e_port.b = reinterpret_cast<const unsigned char*>(&sea_n);
        sea_n.meta = nullptr;
        assert(!resolve_endpoint_node(e_port.a, true, port) && !port);
        sea_n.meta = &land_m;
        assert(!resolve_endpoint_node(e_port.a, true, port) && !port);
        sea_n.meta = &sea_m;
        land_edges[0] = nullptr;
        assert(resolve_endpoint_node(e_port.a, true, port) == e_port.b && port == land_edges[1]);
        land_edges[0] = reinterpret_cast<const unsigned char*>(&e_land);
        e_land.meta = nullptr;
        assert(resolve_endpoint_node(e_port.a, true, port) == e_port.b && port == land_edges[1]);

        // Mixed graphs index each partition locally, even if one partition is empty.
        using v3::astar_fast::node_index;
        land_n.id = sea_n.id = 0;
        assert(node_index(e_port.a, 1, 0) == -1 && node_index(e_port.b, 1, 0) == 0);
        assert(node_index(e_port.a, 1, 1) == 0 && node_index(e_port.b, 1, 1) == -1);
        assert(node_index(e_port.a, 2, 1) == 0 && node_index(e_port.b, 2, 1) == 1);
        sea_n.id = -1;
        assert(node_index(e_port.b, 2, 1) == -1);
        sea_n.id = INT32_MAX;
        assert(node_index(e_port.b, 2, 1) == -1);
        sea_n.id = 0;
        v3::astar_fast::SearchScratch scratch;
        assert(scratch.begin(2, {0, 0, e_port.a, 0, 0}));
        scratch.mark[1] = scratch.generation;
        scratch.came_from[1] = port;
        alloc_limit = 0;
        assert(scratch.complete_path(e_port.a, e_port.b, 2, 1));
        assert(!scratch.complete_path(e_port.a, e_port.b, 1, 1));
        assert(scratch.begin(2, {0, 0, e_port.a, 0, 0}));
        assert(!scratch.complete_path(e_port.a, e_port.b, 2, 1)); // stale edge
        alloc_limit = SIZE_MAX;

        // Land 0 -> sea 0 -> land 1. Only the goal may still be open during A* reconstruction.
        FakeNode dest = land_n;
        dest.id = 1;
        FakeEdge arrival = e_port;
        arrival.a = reinterpret_cast<const unsigned char*>(&dest);
        assert(scratch.begin(3, {0, 0, e_port.a, 0, 0}));
        scratch.came_from[1] = reinterpret_cast<const unsigned char*>(&arrival);
        scratch.came_from[2] = port;
        scratch.mark[1] = scratch.mark[2] = scratch.generation;
        assert(!scratch.complete_path(e_port.a, arrival.a, 3, 2));
        scratch.mark[2] = scratch.generation + 1;
        assert(scratch.complete_path(e_port.a, arrival.a, 3, 2));
        e_port.a = arrival.a; // stale port references another valid land node
        assert(!resolve_endpoint_node(reinterpret_cast<const unsigned char*>(&land_n), true, port) && !port);
    }

    // 3. EpochStatePassCache isolation across epoch, land_country, sea_country, state_id, is_sea.
    {
        EpochStatePassCache cache{};
        int c1 = 1, c2 = 2, cdef = 3;
        bool out = false;
        assert(!cache.lookup(0, &c1, &cdef, 100, 0, out)); // epoch 0 never hits
        cache.insert(1, &c1, &cdef, 100, 0, true);
        cache.insert(1, &c1, &cdef, 100, 1, false);
        cache.insert(1, &c2, &cdef, 100, 0, false);
        cache.insert(1, &c1, &c1, 100, 0, false);

        assert(cache.lookup(1, &c1, &cdef, 100, 0, out) && out == true);
        assert(cache.lookup(1, &c1, &cdef, 100, 1, out) && out == false);
        assert(cache.lookup(1, &c2, &cdef, 100, 0, out) && out == false);
        assert(cache.lookup(1, &c1, &c1, 100, 0, out) && out == false);
        // New epoch invalidates in O(1).
        assert(!cache.lookup(2, &c1, &cdef, 100, 0, out));
        cache.insert(2, &c1, &cdef, 100, 0, false);
        assert(cache.lookup(2, &c1, &cdef, 100, 0, out) && out == false);
        // Equal low bits must not alias even after all short slot stamps wrap.
        cache.insert(2, &c1, &cdef, 42, 1, true);
        for (std::uint64_t i = 1; i <= 65536; ++i) {
            const auto epoch = 2 + (i << 32);
            cache.insert(epoch, &c1, &cdef, 100, 0, false);
            assert(cache.lookup(epoch, &c1, &cdef, 100, 0, out) && !out);
            assert(!cache.lookup(epoch, &c1, &cdef, 42, 1, out));
        }
        cache.insert(2, &c1, &cdef, 100, 0, false);
        assert(!cache.lookup(2, &c1, &cdef, 42, 1, out));
#ifdef V3_PROFILE
        std::atomic<unsigned long long> total{};
        auto compare = [&](SearchPassProbe& probe, std::uint32_t state, std::uint8_t sea) {
            bool expected = false, actual = true;
            const bool hit = cache.lookup(probe.epoch, probe.land, probe.sea, state, sea, expected);
            assert(probe.lookup(cache, state, sea, actual) == hit);
            if (hit) assert(actual == expected);
        };
        for (unsigned mode : {0u, 3u}) {
            v3::feature::schedule_mode.store(mode);
            for (unsigned role : {1u, 2u, 0u}) {
                SearchPassProbe probe{2, &c1, &cdef, total, role};
                compare(probe, 100, 0);
                compare(probe, 100, 0);
                assert(probe.reused == (mode == 3 && role == 0));
                assert(total.load() == 0);
            }
        }
        assert(total.load() == 1);
        {
            SearchPassProbe inactive{0, &c1, &cdef, total, 0};
            compare(inactive, UINT32_MAX, 1);
            compare(inactive, UINT32_MAX, 1);
            SearchPassProbe probe{3, &c1, &cdef, total, 0};
            compare(probe, UINT32_MAX, 1);
            cache.insert(3, &c1, &cdef, UINT32_MAX, 1, true);
            compare(probe, UINT32_MAX, 1);
            cache.insert(3, &c1, &cdef, UINT32_MAX, 1, false);
            compare(probe, UINT32_MAX, 1);
            compare(probe, UINT32_MAX, 0);
            compare(probe, UINT32_MAX, 1);
            assert(probe.reused == 2);

            // Displace the live key, then invalidate the head. Both must follow the normal probe chain.
            auto& head = cache.entries[EpochStatePassCache::slot_hash(&c1, &cdef, UINT32_MAX, 1)];
            head.land_country = &c2;
            head.result = 1;
            cache.insert(3, &c1, &cdef, UINT32_MAX, 1, false);
            compare(probe, UINT32_MAX, 1);
            head.land_country = &c1;
            head.sea_country = &c2;
            compare(probe, UINT32_MAX, 1);
            head.stamp = 0;
            compare(probe, UINT32_MAX, 1);
            assert(probe.reused == 2);
        }
        assert(total.load() == 3);
        v3::feature::schedule_mode.store(0);
#endif
    }

    // 4. SupplyRouteKey live-field hashing (NO padding sensitivity!) & clean out precondition.
    {
        unsigned char from_a[0x20], from_b[0x20], to_a[0x20], to_b[0x20];
        std::memset(from_a, 0xAA, sizeof(from_a));
        std::memset(from_b, 0x55, sizeof(from_b));
        std::memset(to_a, 0xCC, sizeof(to_a));
        std::memset(to_b, 0x33, sizeof(to_b));
        // Same live fields: from[0..15], to[0..15], u16 to[0x10]; DIFFERENT padding bytes!
        for (int i = 0; i < 16; ++i) {
            from_a[i] = from_b[i] = static_cast<unsigned char>(i + 1);
            to_a[i] = to_b[i] = static_cast<unsigned char>(i + 33);
        }
        store_u<std::uint16_t>(to_a + 0x10, 421u);
        store_u<std::uint16_t>(to_b + 0x10, 421u);

        int ctry = 1;
        const SupplyRouteKey ka = SupplyRouteKey::make(&ctry, from_a, to_a);
        const SupplyRouteKey kb = SupplyRouteKey::make(&ctry, from_b, to_b);
        assert(ka.equals(kb) && ka.hash() == kb.hash());

        // Changing u16 to[0x10] MUST change key!
        store_u<std::uint16_t>(to_b + 0x10, 422u);
        const SupplyRouteKey kc = SupplyRouteKey::make(&ctry, from_b, to_b);
        assert(!ka.equals(kc));

        // Clean out precondition checks.
        unsigned char out_buf[0x68]{};
        assert(is_clean_supply_route_out(out_buf));
        out_buf[0x10] = 1;
        out_buf[0x30] = 1;
        assert(is_clean_supply_route_out(out_buf));
        out_buf[0x10] = 2;
        assert(!is_clean_supply_route_out(out_buf));
        out_buf[0x10] = 0;
        store_u<const void*>(out_buf + 0x18, &ctry);
        assert(!is_clean_supply_route_out(out_buf));
        store_u<const void*>(out_buf + 0x18, nullptr);
        store_u<std::int32_t>(out_buf + 0x4c, 1);
        assert(!is_clean_supply_route_out(out_buf));
        store_u<std::int32_t>(out_buf + 0x4c, 0);
        store_u<std::int64_t>(out_buf + 0x60, 10);
        assert(!is_clean_supply_route_out(out_buf));
    }

    // 5. SupplyRouteCache positive + negative caching, exact 64B header + Seg80 replay, epoch reset.
    {
        alloc_limit = 0;
        SupplyRouteCache cache;
        alloc_limit = SIZE_MAX;
        int ctry = 1;
        unsigned char from[0x20]{}, to[0x20]{};
        store_u<std::uint64_t>(from, 100);
        store_u<std::uint64_t>(to, 200);
        store_u<std::uint16_t>(to + 0x10, 77);
        const SupplyRouteKey k_pos = SupplyRouteKey::make(&ctry, from, to);

        store_u<std::uint16_t>(to + 0x10, 78);
        const SupplyRouteKey k_neg = SupplyRouteKey::make(&ctry, from, to);

        unsigned char hdr_pos[0x40]{}, hdr_neg[0x40]{};
        for (int i = 0; i < 0x40; ++i) {
            hdr_pos[i] = static_cast<unsigned char>(i ^ 0x5A);
            hdr_neg[i] = static_cast<unsigned char>(i ^ 0xA5);
        }
        Seg80 segs[2]{};
        segs[0].from_prov = 10;
        segs[0].to_prov = 11;
        segs[0].edge_cost = 123;
        segs[0].edge_meta_dist = 456;
        segs[1].from_prov = 11;
        segs[1].to_prov = 12;
        segs[1].edge_cost = 789;
        segs[1].edge_meta_dist = 1011;

        assert(cache.insert(1, k_neg, false, hdr_neg, nullptr, 0, 0, 0));
        alloc_limit = 0;
        assert(!cache.insert(1, k_pos, true, hdr_pos, segs, 2, 912, 1467));
        alloc_limit = SIZE_MAX;
        assert(cache.entry_count() == 1 && cache.arena_size() == 0);
        assert(!cache.lookup(1, k_pos) && cache.lookup(1, k_neg));
        assert(cache.insert(1, k_pos, true, hdr_pos, segs, 2, 912, 1467));
        assert(!cache.insert(0, k_pos, true, hdr_pos, segs, 2, 912, 1467));
        assert(!cache.lookup(0, k_pos) && !cache.lookup(0, k_neg));

        const auto* h1 = cache.lookup(1, k_pos);
        assert(h1 && h1->found && h1->seg_count == 2 && h1->f58 == 912 && h1->f60 == 1467);
        assert(std::memcmp(h1->out_hdr, hdr_pos, 0x40) == 0);
        unsigned copied = 0;
        cache.replay(*h1, [&](const Seg80* seg) { assert(!std::memcmp(seg, &segs[copied++], sizeof(*seg))); });
        assert(copied == 2);

        const auto* h2 = cache.lookup(1, k_neg);
        assert(h2 && !h2->found && h2->seg_count == 0);
        assert(std::memcmp(h2->out_hdr, hdr_neg, 0x40) == 0);

        // Live-field-only replay preserves caller stack padding at [0x11..0x17] and [0x31..0x37].
        unsigned char dst_out[0x40];
        std::memset(dst_out, 0xEE, sizeof(dst_out));
        replay_supply_route_hdr(dst_out, h1->out_hdr);
        assert(std::memcmp(dst_out + 0x00, hdr_pos + 0x00, 0x11) == 0);
        assert(std::memcmp(dst_out + 0x18, hdr_pos + 0x18, 0x19) == 0);
        assert(std::memcmp(dst_out + 0x38, hdr_pos + 0x38, 0x08) == 0);
        for (int i = 0x11; i < 0x18; ++i) assert(dst_out[i] == 0xEE);
        for (int i = 0x31; i < 0x38; ++i) assert(dst_out[i] == 0xEE);

        // Epoch bump resets arena & invalidates all prior entries in O(1).
        cache.begin_epoch(2);
        assert(cache.entry_count() == 0 && cache.arena_size() == 0);
        assert(!cache.lookup(1, k_pos) && !cache.lookup(1, k_neg));
        assert(cache.lookup(2, k_pos) == nullptr);
        assert(cache.lookup(2, k_neg) == nullptr);

        assert(cache.insert(2, k_pos, true, hdr_pos, segs, 2, 912, 1467));
        cache.reset_session();
        cache.begin_epoch(2);
        assert(!cache.lookup(2, k_pos) && cache.arena_size() == 0);
        assert(cache.insert(2, k_pos, true, hdr_pos, segs, 2, 912, 1467));

        // Fill a wraparound probe chain, then reuse its dense rows in another epoch.
        SupplyRouteKey key{};
        unsigned collisions = 0;
        while (collisions <= SupplyRouteCache::kMaxProbe) {
            ++key.from_lo;
            if ((key.hash() & SupplyRouteCache::kMask) != SupplyRouteCache::kMask) continue;
            const bool fits = collisions++ < SupplyRouteCache::kMaxProbe;
            assert(cache.insert(3, key, false, hdr_neg, nullptr, 0, 0, 0) == fits);
            assert((cache.lookup(3, key) != nullptr) == fits);
        }
        assert(cache.insert(4, key, false, hdr_neg, nullptr, 0, 0, 0));
        for (unsigned i = 0; i < SupplyRouteCache::kMaxEntries; ++i) {
            ++key.from_lo;
            assert(cache.insert(4, key, false, hdr_neg, nullptr, 0, 0, 0) ==
                   (i + 1 < SupplyRouteCache::kMaxEntries));
        }
        assert(cache.entry_count() == SupplyRouteCache::kMaxEntries);

        // A final growth from 75% must fit the segment budget without overshooting it.
        constexpr auto limit = SupplyRouteCache::kMaxArenaSegs;
        std::vector<Seg80> route(3 * limit / 4);
        assert(cache.insert(5, k_pos, true, hdr_pos, route.data(), route.size(), 0, 0));
        alloc_limit = limit * sizeof(Seg80);
        assert(cache.insert(5, k_neg, true, hdr_pos, route.data(), limit / 4, 0, 0));
        alloc_limit = SIZE_MAX;
        assert(cache.arena_size() == limit);
        assert(!cache.insert(5, key, true, hdr_pos, segs, 1, 0, 0));
    }

    // Grow across page boundaries under a per-allocation ceiling. A partial failure
    // must keep the old route readable without publishing the new key or offset.
    {
        SupplyRouteCache cache;
        SupplyRouteKey first{}, next{};
        next.to_prov = 1;
        unsigned char hdr[64]{};
        std::vector<Seg80> route(1301);
        for (unsigned i = 0; i < route.size(); ++i) {
            route[i].to_prov = i;
            route[i].edge_cost = -static_cast<std::int64_t>(i);
            route[i].pad = ~i;
        }
        alloc_limit = 0;
        assert(!cache.insert(1, first, false, hdr, nullptr, 0, 0, 0));
        assert(!cache.entry_count());
        alloc_limit = 32 * 1024;
        assert(cache.insert(1, first, true, hdr, route.data(), 255, 0, 0));
        allocations_left = 1;
        assert(!cache.insert(1, next, true, hdr, route.data(), route.size(), 0, 0));
        assert(cache.entry_count() == 1 && cache.arena_size() == 255);
        assert(cache.lookup(1, first) && !cache.lookup(1, next));
        allocations_left = -1;
        assert(cache.insert(1, next, true, hdr, route.data(), route.size(), 0, 0));
        const auto* hit = cache.lookup(1, next);
        assert(hit && hit->seg_offset == 255 && hit->seg_count == route.size());
        for (const auto* s : {cache.lookup(1, first), hit}) {
            unsigned copied = 0;
            cache.replay(*s, [&](const Seg80* seg) {
                assert(copied < s->seg_count && !std::memcmp(seg, &route[copied++], sizeof(*seg)));
            });
            assert(copied == s->seg_count);
        }
        alloc_limit = 0;
        assert(cache.insert(2, next, true, hdr, route.data(), route.size(), 0, 0));
        for (unsigned epoch = 3; epoch < 6; ++epoch)
            assert(cache.insert(epoch, first, true, hdr, route.data(), 1, 0, 0));
        assert(!cache.insert(5, next, true, hdr, route.data(), route.size(), 0, 0));

        // Same key, new epoch. Failed growth must not resurrect the previous route.
        assert(!cache.insert(6, first, true, hdr, route.data(), route.size(), 0, 0));
        assert(!cache.lookup(6, first) && !cache.entry_count() && !cache.arena_size());
        assert(cache.insert(6, first, false, hdr, nullptr, 0, 0, 0));
        const auto* miss = cache.lookup(6, first);
        assert(miss && !miss->found && !miss->seg_count);
        cache.replay(*miss, [](const Seg80*) { assert(false); });
        cache.reset_session();
        assert(!cache.insert(6, first, true, hdr, route.data(), 1, 0, 0));
        alloc_limit = SIZE_MAX;
    }

    // 6. 8-thread independent TLS cache stress test.
    {
        std::vector<std::thread> ts;
        for (int t = 0; t < 8; ++t) {
            ts.emplace_back([t]() {
                SupplyRouteCache cache;
                EpochStatePassCache pcache;
                int ctry = t + 1;
                for (std::uint64_t ep = 1; ep <= 4; ++ep) {
                    cache.begin_epoch(ep);
                    for (std::uint16_t p = 1; p <= 64; ++p) {
                        unsigned char from[0x20]{}, to[0x20]{};
                        store_u<std::uint64_t>(from, static_cast<std::uint64_t>(t * 1000 + p));
                        store_u<std::uint16_t>(to + 0x10, p);
                        const SupplyRouteKey k = SupplyRouteKey::make(&ctry, from, to);
                        unsigned char hdr[0x40]{};
                        store_u<std::uint16_t>(hdr, p);
                        Seg80 seg{};
                        seg.from_prov = p;
                        seg.edge_cost = static_cast<std::int64_t>(p * 10);
                        assert(cache.insert(ep, k, (p & 1) != 0, hdr, &seg, 1, p * 10, p * 20));
                        pcache.insert(ep, &ctry, &ctry, p, 0, (p & 1) != 0);
                    }
                    for (std::uint16_t p = 1; p <= 64; ++p) {
                        unsigned char from[0x20]{}, to[0x20]{};
                        store_u<std::uint64_t>(from, static_cast<std::uint64_t>(t * 1000 + p));
                        store_u<std::uint16_t>(to + 0x10, p);
                        const SupplyRouteKey k = SupplyRouteKey::make(&ctry, from, to);
                        const auto* hit = cache.lookup(ep, k);
                        assert(hit && hit->found == ((p & 1) != 0));
                        bool pass = false;
                        assert(pcache.lookup(ep, &ctry, &ctry, p, 0, pass) && pass == ((p & 1) != 0));
                    }
                }
            });
        }
        for (auto& th : ts) th.join();
    }

    std::puts("supply_astar_fast_test: gating, port-jump, Seg80, EpochStatePassCache, SupplyRouteCache, 8-thread OK");
    return 0;
}
