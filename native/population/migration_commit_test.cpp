// Offline differential & concurrency test for migration_commit.hpp (no game process or DLL loaded).
#ifdef V3_PROFILE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <new>

static bool deny_work;
static std::atomic<bool> deny_buffer;
static std::atomic<unsigned> refused;

// libstdc++ stable_sort and inplace_merge both request a nothrow temporary buffer.
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    if (deny_buffer.load()) {
        ++refused;
        return nullptr;
    }
    try { return ::operator new(bytes); } catch (...) { return nullptr; }
}

static PTP_WORK test_work(PTP_WORK_CALLBACK fn, void* arg, PTP_CALLBACK_ENVIRON env) {
    return deny_work ? nullptr : CreateThreadpoolWork(fn, arg, env);
}
#define CreateThreadpoolWork test_work
#endif
#include "migration_commit.hpp"
#ifdef V3_PROFILE
#undef CreateThreadpoolWork
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace v3::migration_commit;

namespace {

#ifdef V3_PROFILE
void test_emigrant_sort() {
    // Repeated keys span both halves. Unique pointers witness stable ordering.
    std::vector<unsigned char> tags(parallel_sort_min + 1);
    std::vector<EmigPop> input;
    for (std::uint32_t i = 0; i < tags.size(); ++i)
        input.push_back({&tags[i], std::int64_t(i % 17), i % 7, i % 3});
    auto expected = input;
    std::stable_sort(expected.begin(), expected.end(), [](const EmigPop& a, const EmigPop& b) {
        if (a.culture_id != b.culture_id) return a.culture_id < b.culture_id;
        if (a.avail != b.avail) return a.avail < b.avail;
        return a.pop_id < b.pop_id;
    });
    auto small = input;
    small.resize(parallel_sort_min - 1);
    assert(!try_parallel_sort(small));
    auto rows = input;
    assert(!sorting.test_and_set());
    assert(!try_parallel_sort(rows));
    sorting.clear();
    deny_work = true;
    assert(!try_parallel_sort(rows));
    deny_work = false;
    assert(parallel_sorts.load() == 0);
    for (std::size_t i = 0; i < rows.size(); ++i) assert(rows[i].pop == input[i].pop);
    for (bool fail : {false, true}) {
        rows = input;
        deny_buffer = fail;
        assert(try_parallel_sort(rows));
        deny_buffer = false;
        for (std::size_t i = 0; i < rows.size(); ++i) assert(rows[i].pop == expected[i].pop);
    }
    assert(refused > 0);
    assert(parallel_sorts.load() == 2);
}
#endif

struct MockAlloc {
    const AllocVtable* vtbl = nullptr;
    std::atomic<long long> allocs{0};
    std::atomic<long long> frees{0};
    std::atomic<long long> live_bytes{0};
    std::unordered_map<void*, std::size_t> sizes;
};

thread_local MockAlloc* tls_tracker = nullptr;

void* mock_alloc(void* self, std::size_t bytes, std::size_t) {
    auto* a = static_cast<MockAlloc*>(self);
    void* p = std::malloc(bytes ? bytes : 1);
    assert(p != nullptr);
    a->allocs.fetch_add(1, std::memory_order_relaxed);
    a->live_bytes.fetch_add(static_cast<long long>(bytes), std::memory_order_relaxed);
    if (tls_tracker == a) a->sizes[p] = bytes;
    return p;
}

void mock_free(void* self, void* ptr) {
    if (!ptr) return;
    auto* a = static_cast<MockAlloc*>(self);
    a->frees.fetch_add(1, std::memory_order_relaxed);
    if (tls_tracker == a) {
        auto it = a->sizes.find(ptr);
        assert(it != a->sizes.end());
        a->live_bytes.fetch_sub(static_cast<long long>(it->second), std::memory_order_relaxed);
        a->sizes.erase(it);
    }
    std::free(ptr);
}

const AllocVtable kMockVtbl{nullptr, mock_alloc, mock_free};

struct MockInlineAlloc {
    const AllocVtable* vtbl = nullptr;
    void* inline_buf = nullptr;
    MockAlloc* heap = nullptr;
};

void* mock_inline_alloc(void* self, std::size_t bytes, std::size_t align) {
    return mock_alloc(static_cast<MockInlineAlloc*>(self)->heap, bytes, align);
}

void mock_inline_free(void* self, void* ptr) {
    auto* ia = static_cast<MockInlineAlloc*>(self);
    if (!ptr || ptr == ia->inline_buf) return;
    mock_free(ia->heap, ptr);
}

const AllocVtable kMockInlineVtbl{nullptr, mock_inline_alloc, mock_inline_free};

struct MockEntityTable {
    struct Slot {
        std::uint32_t unused = 0;
        std::uint32_t gen = 0;
        const void* ptr = nullptr;
    };
    std::vector<Slot> slots;
    unsigned char raw[0x30]{};

    explicit MockEntityTable(std::uint32_t cap = 64) : slots(cap) { sync(); }
    void set(std::uint32_t id, const void* ptr) {
        const std::uint32_t idx = id & 0x00ffffffu;
        assert(idx < slots.size());
        slots[idx].gen = id & 0xff000000u;
        slots[idx].ptr = ptr;
    }
    void sync() {
        const void* p = slots.data();
        const auto cap = static_cast<std::uint32_t>(slots.size());
        std::memcpy(raw + 0x20, &p, 8);
        std::memcpy(raw + 0x2c, &cap, 4);
    }
};

struct MockModObj {
    unsigned char pad[0x10]{};
    std::unordered_map<std::uint16_t, std::int64_t> kv;
};

struct MockCulture {
    unsigned char raw[0x20]{};
    std::vector<std::uint64_t> homelands;
    explicit MockCulture(std::uint32_t id) {
        store_u<std::uint32_t>(raw + off_culture_id, id);
    }
};

struct MockCountry {
    unsigned char raw[0xc00]{};
    MockModObj mod{};
    MockCountry(std::uint32_t id, std::int64_t min_accept_raw, std::uint16_t min_key) {
        store_u<std::uint32_t>(raw + off_country_id, id);
        mod.kv[min_key] = min_accept_raw;
        const void* p = &mod;
        store_u<const void*>(raw + off_country_mod_obj, p);
    }
};

struct MockPopType {
    unsigned char raw[0x50]{};
    std::uint16_t block_mod_key = 0;
    MockPopType(std::uint32_t idx, bool restricted_flag, std::uint16_t mod_key)
        : block_mod_key(mod_key) {
        store_u<std::uint32_t>(raw + off_pop_type_idx, idx);
        raw[off_pop_type_flags] = restricted_flag ? 2u : 0u;
    }
};

struct MockPop {
    unsigned char raw[0x60]{};
    std::int64_t size_a = 0;
    std::int64_t size_b = 0;
    std::int32_t can_migrate = 1;
    MockPop(std::uint32_t id, const MockPopType& pt, std::uint32_t state_id,
            std::uint32_t culture_id, std::int64_t a, std::int64_t b, std::int32_t can_mig)
        : size_a(a), size_b(b), can_migrate(can_mig) {
        store_u<std::uint32_t>(raw + off_pop_id, id);
        store_u<const void*>(raw + off_pop_type, pt.raw);
        store_u<std::uint32_t>(raw + off_pop_state_id, state_id);
        store_u<std::uint32_t>(raw + off_pop_culture_id, culture_id);
    }
};

struct MockLinkObj {
    unsigned char raw[0x28]{};
    MockLinkObj(std::uint32_t cult_id, std::uint32_t state_id) {
        store_u<std::uint32_t>(raw + off_a218c0_culture_id, cult_id);
        store_u<std::uint32_t>(raw + off_a218c0_state_id, state_id);
    }
};

struct MockState {
    unsigned char raw[0x1a00]{};
    MockModObj mod{};
    std::vector<std::uint32_t> link_ids;
    std::uint64_t region_90_key = 0;
    std::unordered_map<std::uint32_t, std::int64_t> cult_mult;
    std::unordered_map<std::uint32_t, std::int64_t> cult_pop_count;

    MockState(std::uint32_t id, std::uint32_t owner_id, std::int64_t attraction,
              std::int64_t active_pop, std::uint64_t reg90)
        : region_90_key(reg90) {
        store_u<std::uint32_t>(raw + off_state_id, id);
        store_u<std::uint32_t>(raw + off_state_owner_id, owner_id);
        store_u<std::int64_t>(raw + off_state_attraction, attraction);
        store_u<std::int64_t>(raw + off_state_pop_active, active_pop);
        store_u<std::int64_t>(raw + off_state_pop_a, active_pop);
        const void* p = &mod;
        store_u<const void*>(raw + off_state_mod_obj, p);
    }

    void sync_links() {
        store_u<const void*>(raw + off_state_cult_list_data, link_ids.data());
        store_u<std::int32_t>(raw + off_state_cult_list_count,
                              static_cast<std::int32_t>(link_ids.size()));
    }
};

struct OwnedMap {
    unsigned char bytes[0x28]{};
    std::vector<unsigned char> storage;
    std::size_t stride = 0;
    std::uintptr_t alloc_addr = 0;

    void init(std::uintptr_t alloc, std::size_t s, std::uint32_t cap = 0) {
        stride = s;
        alloc_addr = alloc;
        std::memset(bytes, 0, sizeof(bytes));
        MapHeader h{};
        h.load = expected_load_factor;
        h.allocator = alloc;
        if (cap == 0) {
            storage.assign(stride * 2, 0);
            storage[stride + (s == stride_map12 ? 0 : 4)] = 0xff;
            h.slots = reinterpret_cast<std::uintptr_t>(storage.data());
        } else {
            assert(std::has_single_bit(cap));
            h.mask = cap - 1;
            h.probe = static_cast<std::uint8_t>(std::bit_width(h.mask) + 2);
            storage.assign((static_cast<std::size_t>(h.mask) + h.probe + 2u) * stride, 0);
            storage[(static_cast<std::size_t>(h.mask) + h.probe + 1u) * stride +
                    (s == stride_map12 ? 0 : 4)] = 0xff;
            h.slots = reinterpret_cast<std::uintptr_t>(storage.data());
        }
        std::memcpy(bytes + 8, &h, sizeof(h));
    }

    MapHeader header() const { return load_u<MapHeader>(bytes + 8); }

    void rehash(std::uint32_t new_cap) {
        std::vector<unsigned char> old;
        old.swap(storage);
        const MapHeader oh = header();
        const std::size_t total = (oh.count == 0 && oh.mask == 0)
                                      ? 0u
                                      : static_cast<std::size_t>(oh.mask) + oh.probe + 1u;
        init(alloc_addr, stride, new_cap);
        for (std::size_t i = 0; i < total; ++i) {
            const unsigned char* s = old.data() + i * stride;
            const std::uint8_t p = (stride == stride_map12) ? s[0] : s[4];
            if (p == 0 || p == 0xff) continue;
            insert_raw(s);
        }
    }

    void insert_raw(const unsigned char* payload) {
        MapHeader h = header();
        if (h.mask == 0 || static_cast<float>(h.count + 1) / static_cast<float>(h.mask) > 0.9f) {
            rehash(h.mask == 0 ? 8u : (h.mask + 1u) * 2u);
            h = header();
        }
        std::uint32_t hash = 0;
        if (stride == stride_map12) hash = fnv1a_4(load_u<std::uint32_t>(payload + 4));
        else if (stride == stride_map28) hash = fnv1a_8(payload + 8);
        else hash = fnv1a_4(load_u<std::uint32_t>(payload + 8));

        std::vector<unsigned char> cur(payload, payload + stride);
        std::uint8_t dist = 1;
        std::size_t pos = hash & h.mask;
        const std::size_t poff = (stride == stride_map12) ? 0 : 4;
        for (;;) {
            unsigned char* slot = storage.data() + pos * stride;
            if (slot[poff] == 0) {
                cur[poff] = dist;
                std::memcpy(slot, cur.data(), stride);
                ++h.count;
                std::memcpy(bytes + 8, &h, sizeof(h));
                return;
            }
            if (slot[poff] < dist) {
                cur[poff] = dist;
                std::vector<unsigned char> tmp(slot, slot + stride);
                std::memcpy(slot, cur.data(), stride);
                cur.swap(tmp);
                dist = cur[poff];
            }
            ++dist;
            ++pos;
            assert(dist <= h.probe);
        }
    }

    void put_map12(std::uint32_t k, std::int32_t v) {
        unsigned char item[stride_map12]{};
        store_u<std::uint32_t>(item + 4, k);
        store_u<std::int32_t>(item + 8, v);
        insert_raw(item);
    }
    void put_map38(std::uint32_t k, const OwnedMap& inner) {
        unsigned char item[stride_map38]{};
        store_u<std::uint32_t>(item + 0, fnv1a_4(k));
        store_u<std::uint32_t>(item + 8, k);
        std::memcpy(item + 0x10, inner.bytes, sizeof(inner.bytes));
        insert_raw(item);
    }
    void put_map20(std::uint32_t k, std::int64_t immig, std::int64_t emig) {
        unsigned char item[stride_map20]{};
        store_u<std::uint32_t>(item + 0, fnv1a_4(k));
        store_u<std::uint32_t>(item + 8, k);
        store_u<std::int64_t>(item + 0x10, immig);
        store_u<std::int64_t>(item + 0x18, emig);
        insert_raw(item);
    }
    void put_map28(std::uint32_t cult, std::uint32_t ctry, const void* data, std::int32_t count,
                   void* alloc) {
        unsigned char item[stride_map28]{};
        const std::uint32_t k[2] = {cult, ctry};
        store_u<std::uint32_t>(item + 0, fnv1a_8(k));
        std::memcpy(item + 8, k, 8);
        NativeVec v{const_cast<void*>(data), count, count, alloc};
        std::memcpy(item + 0x10, &v, sizeof(v));
        insert_raw(item);
    }
};

// Native-accurate mock for rbp-0x18 (HashMap<u32 culture_id, NativeVec<MoveItem24>>).
struct NativeLocalMapHost {
    alignas(8) unsigned char sentinel[stride_map28 * 2]{};
    MockAlloc* alloc = nullptr;
    std::int64_t insert_calls = 0;

    explicit NativeLocalMapHost(MockAlloc* a) : alloc(a) {
        sentinel[4] = 0xff;
    }

    static void rehash(unsigned char* map_ptr, std::uint32_t new_cap, NativeLocalMapHost* self) {
        const MapHeader old_h = load_u<MapHeader>(map_ptr + 8);
        auto* old_slots = reinterpret_cast<unsigned char*>(old_h.slots);
        const std::size_t old_total = (old_h.count == 0 && old_h.mask == 0)
                                          ? 0u
                                          : static_cast<std::size_t>(old_h.mask) + old_h.probe + 1u;

        MapHeader nh{};
        nh.mask = new_cap - 1;
        nh.probe = static_cast<std::uint8_t>(std::bit_width(nh.mask) + 2);
        nh.load = expected_load_factor;
        nh.allocator = old_h.allocator;
        const std::size_t new_slots_cnt = static_cast<std::size_t>(nh.mask) + nh.probe + 2u;
        auto* new_buf = static_cast<unsigned char*>(mock_alloc(self->alloc, new_slots_cnt * stride_map28, 8));
        std::memset(new_buf, 0, new_slots_cnt * stride_map28);
        new_buf[(static_cast<std::size_t>(nh.mask) + nh.probe + 1u) * stride_map28 + 4] = 0xff;
        nh.slots = reinterpret_cast<std::uintptr_t>(new_buf);
        std::memcpy(map_ptr + 8, &nh, sizeof(nh));

        for (std::size_t i = 0; i < old_total; ++i) {
            unsigned char* s = old_slots + i * stride_map28;
            if (s[4] == 0 || s[4] == 0xff) continue;
            const auto k = load_u<std::uint32_t>(s + 8);
            const auto h = load_u<std::uint32_t>(s + 0);
            const auto v = load_u<NativeVec>(s + 0x10);
            InsertResult tmp{};
            insert(map_ptr, &tmp, h, &k, &v, self, false);
        }
        if (old_slots != self->sentinel) {
            mock_free(self->alloc, old_slots);
        }
    }

    static void insert(unsigned char* map_ptr, InsertResult* out, std::uint32_t hash,
                       const std::uint32_t* key, const NativeVec* val,
                       NativeLocalMapHost* self, bool count_call = true) {
        if (count_call) ++self->insert_calls;
        MapHeader h = load_u<MapHeader>(map_ptr + 8);
        // Probe existing key first (matches 0x15b1739..0x15b1746).
        if (h.count > 0) {
            auto* base = reinterpret_cast<unsigned char*>(h.slots);
            auto* slot = base + (hash & h.mask) * stride_map28;
            for (std::uint32_t d = 1; d <= h.probe && d <= slot[4]; ++d, slot += stride_map28) {
                if (load_u<std::uint32_t>(slot + 8) == *key) {
                    out->slot = slot;
                    out->inserted = 0;
                    return;
                }
            }
        }
        if (h.mask == 0 || static_cast<float>(h.count + 1) / static_cast<float>(h.mask) > 0.9f) {
            rehash(map_ptr, h.mask == 0 ? 8u : (h.mask + 1u) * 2u, self);
            h = load_u<MapHeader>(map_ptr + 8);
        }
        unsigned char cur[stride_map28]{};
        store_u<std::uint32_t>(cur + 0, hash);
        store_u<std::uint32_t>(cur + 8, *key);
        std::memcpy(cur + 0x10, val, sizeof(NativeVec));
        std::uint8_t dist = 1;
        std::size_t pos = hash & h.mask;
        auto* base = reinterpret_cast<unsigned char*>(h.slots);
        unsigned char* placed = nullptr;
        for (;;) {
            unsigned char* s = base + pos * stride_map28;
            if (s[4] == 0) {
                cur[4] = dist;
                std::memcpy(s, cur, stride_map28);
                if (!placed) placed = s;
                ++h.count;
                std::memcpy(map_ptr + 8, &h, sizeof(h));
                out->slot = placed;
                out->inserted = 1;
                return;
            }
            if (s[4] < dist) {
                cur[4] = dist;
                unsigned char tmp[stride_map28];
                std::memcpy(tmp, s, stride_map28);
                std::memcpy(s, cur, stride_map28);
                if (!placed) placed = s;
                std::memcpy(cur, tmp, stride_map28);
                dist = cur[4];
            }
            ++dist;
            ++pos;
            if (dist > h.probe) {
                // Rehash on probe overflow (matching 0x15b18e8..0x15b1924).
                // First undo/re-insert cleanly via rehash.
                rehash(map_ptr, (h.mask + 1u) * 2u, self);
                insert(map_ptr, out, hash, key, val, self, false);
                return;
            }
        }
    }

    static void destroy(unsigned char* map_ptr, NativeLocalMapHost* self) {
        const MapHeader h = load_u<MapHeader>(map_ptr + 8);
        auto* slots = reinterpret_cast<unsigned char*>(h.slots);
        if (!slots || slots == self->sentinel) return;
        const std::size_t total = static_cast<std::size_t>(h.mask) + h.probe + 1u;
        for (std::size_t i = 0; i < total; ++i) {
            unsigned char* s = slots + i * stride_map28;
            if (s[4] == 0 || s[4] == 0xff) continue;
            auto* v = reinterpret_cast<NativeVec*>(s + 0x10);
            if (v->data) {
                mock_free(v->alloc, v->data);
                v->data = nullptr;
                v->cap = 0;
                v->count = 0;
            }
        }
        mock_free(self->alloc, slots);
    }
};

struct TestWorld {
    MockAlloc alloc{};
    NativeLocalMapHost local_host{&alloc};
    MockEntityTable cultures{64};
    MockEntityTable countries{64};
    MockEntityTable states{256};
    MockEntityTable links{64};
    MockCulture null_culture{0xffffffffu};
    MockCountry null_country{0xffffffffu, 0, 0x111};
    MockState null_state{0xffffffffu, 0xffffffffu, 0, 0, 0};
    MockLinkObj null_link{0xffffffffu, 0xffffffffu};

    std::unordered_map<const void*, const MockCulture*> cult_by_ptr;
    std::unordered_map<const void*, const MockState*> state_by_ptr;
    std::unordered_map<const void*, const MockPop*> pop_by_ptr;
    std::unordered_map<const void*, const MockPopType*> ptype_by_ptr;
    std::unordered_map<const void*, const unsigned char*> groups_by_state;

    std::int64_t mult_calls = 0;
    std::int64_t homeland_calls = 0;
    std::int64_t pop_mig_calls = 0;
    std::int64_t mod_calls = 0;

    TestWorld() { alloc.vtbl = &kMockVtbl; }

    void add_culture(const MockCulture& c) {
        cultures.set(load_u<std::uint32_t>(c.raw + off_culture_id), c.raw);
        cult_by_ptr[c.raw] = &c;
    }
    void add_country(const MockCountry& c) {
        countries.set(load_u<std::uint32_t>(c.raw + off_country_id), c.raw);
    }
    void add_state(MockState& s) {
        s.sync_links();
        states.set(load_u<std::uint32_t>(s.raw + off_state_id), s.raw);
        state_by_ptr[s.raw] = &s;
    }
    void add_link(std::uint32_t id, const MockLinkObj& l) {
        links.set(id, l.raw);
    }
    void add_pop(const MockPop& p) { pop_by_ptr[p.raw] = &p; }
    void add_pop_type(const MockPopType& pt) { ptype_by_ptr[pt.raw] = &pt; }

    CommitEnv make_env() {
        cultures.sync();
        countries.sync();
        states.sync();
        links.sync();
        CommitEnv env{};
        env.cultures_tbl = cultures.raw;
        env.null_culture = null_culture.raw;
        env.countries_tbl = countries.raw;
        env.null_country = null_country.raw;
        env.states_tbl = states.raw;
        env.null_state = null_state.raw;
        env.a218c0_tbl = links.raw;
        env.null_a218c0 = null_link.raw;
        env.expected_alloc = reinterpret_cast<std::uintptr_t>(&alloc);
        env.local_map_sentinel = reinterpret_cast<std::uintptr_t>(local_host.sentinel);

        env.g.min_state_pop = 50;
        env.g.min_move_frac = 10000;   // 10%
        env.g.discrim_bonus = 50000;   // +0.5
        env.g.homeland_bonus = 25000;  // +0.25
        env.g.min_attr_diff = 50000;   // 0.5
        env.g.base_mig_mul = 20000;    // 0.2
        env.g.pop_mig_div = 500000;    // 5.0
        env.g.min_accept_key = 0x111;
        env.g.default_accept = 50;

        env.get_pop_groups = [](const unsigned char*, const unsigned char* st, void* u) -> const unsigned char* {
            auto* w = static_cast<TestWorld*>(u);
            auto it = w->groups_by_state.find(st);
            return it == w->groups_by_state.end() ? nullptr : it->second;
        };
        env.get_pop_size_pair = [](const unsigned char* p, std::int64_t& a, std::int64_t& b, void* u) {
            const auto* mp = static_cast<TestWorld*>(u)->pop_by_ptr.at(p);
            a = mp->size_a;
            b = mp->size_b;
        };
        env.get_pop_type_mod_key = [](const unsigned char* pt, void* u) -> std::uint16_t {
            return static_cast<TestWorld*>(u)->ptype_by_ptr.at(pt)->block_mod_key;
        };
        env.read_modifier = [](const void* mod_p10, std::uint16_t k, void* u) -> std::int64_t {
            auto* w = static_cast<TestWorld*>(u);
            ++w->mod_calls;
            const auto* m = reinterpret_cast<const MockModObj*>(
                static_cast<const unsigned char*>(mod_p10) - 0x10);
            auto it = m->kv.find(k);
            return it == m->kv.end() ? 0 : it->second;
        };
        env.pop_can_migrate = [](const unsigned char* p, void* u) -> std::int32_t {
            auto* w = static_cast<TestWorld*>(u);
            ++w->pop_mig_calls;
            return w->pop_by_ptr.at(p)->can_migrate;
        };
        env.dst_culture_mult = [](const unsigned char* st, std::uint32_t cid, void* u) -> std::int64_t {
            auto* w = static_cast<TestWorld*>(u);
            ++w->mult_calls;
            const auto* ms = w->state_by_ptr.at(st);
            auto it = ms->cult_mult.find(cid);
            return it == ms->cult_mult.end() ? 100000LL : it->second;
        };
        env.get_state_90_key = [](const unsigned char* st, void* u) -> std::uint64_t {
            return static_cast<TestWorld*>(u)->state_by_ptr.at(st)->region_90_key;
        };
        env.culture_has_homeland = [](const unsigned char* c, std::uint64_t r90, void* u) -> bool {
            auto* w = static_cast<TestWorld*>(u);
            ++w->homeland_calls;
            const auto* mc = w->cult_by_ptr.at(c);
            return std::find(mc->homelands.begin(), mc->homelands.end(), r90) != mc->homelands.end();
        };
        env.find_src_cult_pop = [](const unsigned char* st, std::uint32_t cid, void* u) -> std::int64_t {
            const auto* ms = static_cast<TestWorld*>(u)->state_by_ptr.at(st);
            auto it = ms->cult_pop_count.find(cid);
            return it == ms->cult_pop_count.end() ? 0 : it->second;
        };
        env.insert_b1700 = [](unsigned char* lm, InsertResult* out, std::uint32_t h,
                              const std::uint32_t* k, const NativeVec* ev, void* u) {
            NativeLocalMapHost::insert(lm, out, h, k, ev, &static_cast<TestWorld*>(u)->local_host);
        };
        env.destroy_local_map = [](unsigned char* lm, void* u) {
            NativeLocalMapHost::destroy(lm, &static_cast<TestWorld*>(u)->local_host);
        };
        env.sort_out_records = [](MigRec32* first, std::int64_t count, MigRec32*, std::int64_t, void*) {
            std::stable_sort(first, first + count,
                             [](const MigRec32& a, const MigRec32& b) noexcept {
                                 return a.pop_id < b.pop_id;
                             });
        };
        env.user = this;
        return env;
    }
};

// Faithful vanilla reference of 0x14ecae0 + 0x14ef070 (with un-hoisted pop scans and per-move 0x15b1700).
void run_vanilla_ecae0(const CommitEnv& env, const unsigned char* src_state,
                       unsigned char* ctx, unsigned char* out_vec_ptr) {
    const std::int64_t pop_sum = load_u<std::int64_t>(src_state + off_state_pop_a) +
                                 load_u<std::int64_t>(src_state + off_state_pop_b) +
                                 load_u<std::int64_t>(src_state + off_state_pop_c);
    if (pop_sum < env.g.min_state_pop) return;
    if (load_u<std::int64_t>(src_state + off_state_pop_active) <= 0) return;

    const MapHeader dst_hdr = load_u<MapHeader>(ctx + off_ctx_dst_map + 8);
    const MapHeader budget_hdr = load_u<MapHeader>(ctx + off_ctx_budget_map + 8);
    const MapHeader accept_hdr = load_u<MapHeader>(ctx + off_ctx_accept_map + 8);

    const auto src_id = load_u<std::uint32_t>(src_state + off_state_id);
    std::int64_t* src_budget = probe_map20(budget_hdr, src_id);
    assert(src_budget != nullptr);
    if (src_budget[1] <= 0) return;

    const auto* country0 = load_u<const unsigned char*>(ctx + off_ctx_country0);
    const auto* market = load_u<const unsigned char*>(country0 + off_country0_market);
    const auto* groups_vec = env.get_pop_groups(market + off_market_pop_index, src_state, env.user);

    std::vector<EmigPop> emig_pops;
    if (groups_vec) {
        const auto* gd = load_u<const unsigned char*>(groups_vec);
        const auto gc = load_u<std::int32_t>(groups_vec + 12);
        for (std::int32_t gi = 0; gi < gc; ++gi) {
            const auto* inner = gd + static_cast<std::size_t>(gi) * 0x18u;
            const auto* pops = load_u<const unsigned char* const*>(inner);
            const auto pc = load_u<std::int32_t>(inner + 12);
            for (std::int32_t pi = 0; pi < pc; ++pi) {
                std::int64_t a = 0, b = 0;
                env.get_pop_size_pair(pops[pi], a, b, env.user);
                emig_pops.push_back(EmigPop{pops[pi], a + b,
                                            load_u<std::uint32_t>(pops[pi] + off_pop_culture_id),
                                            load_u<std::uint32_t>(pops[pi] + off_pop_id)});
            }
        }
    }
    std::stable_sort(emig_pops.begin(), emig_pops.end(),
                     [](const EmigPop& a, const EmigPop& b) {
                         if (a.culture_id != b.culture_id) return a.culture_id < b.culture_id;
                         if (a.avail != b.avail) return a.avail < b.avail;
                         return a.pop_id < b.pop_id;
                     });

    auto* prng = load_u<std::uint32_t*>(ctx + off_ctx_prng);
    std::vector<CultureTarget> targets;
    const auto cl_cnt = load_u<std::int32_t>(src_state + off_state_cult_list_count);
    const auto* cl_data = load_u<const std::uint32_t*>(src_state + off_state_cult_list_data);
    for (std::int32_t i = 0; i < cl_cnt; ++i) {
        const auto* link = lookup_id_table(env.a218c0_tbl, cl_data[i], env.null_a218c0);
        const auto st_id = load_u<std::uint32_t>(link + off_a218c0_state_id);
        const auto cid = load_u<std::uint32_t>(link + off_a218c0_culture_id);
        const auto* st = lookup_id_table(env.states_tbl, st_id, env.null_state);
        const auto ctry_id = load_u<std::uint32_t>(st + off_state_owner_id);
        const std::uint32_t key8[2] = {cid, ctry_id};
        if (probe_map28(dst_hdr, key8) != nullptr) {
            targets.push_back(CultureTarget{cid, ctry_id, next_prng_tiebreak(prng)});
        }
    }
    std::stable_sort(targets.begin(), targets.end(),
                     [](const CultureTarget& a, const CultureTarget& b) {
                         if (a.tiebreak != b.tiebreak) return a.tiebreak < b.tiebreak;
                         return a.culture_id < b.culture_id;
                     });

    alignas(8) unsigned char local_map[0x28]{};
    MapHeader lh{};
    lh.slots = env.local_map_sentinel;
    lh.load = expected_load_factor;
    lh.allocator = env.expected_alloc;
    std::memcpy(local_map + 8, &lh, sizeof(lh));

    auto is_discrim_ref = [&](const unsigned char* st, std::uint32_t cid) {
        const auto* ctry = lookup_id_table(env.countries_tbl, load_u<std::uint32_t>(st + off_state_owner_id), env.null_country);
        const auto ctry_id = load_u<std::uint32_t>(ctry + off_country_id);
        std::int32_t acc = env.g.default_accept;
        if (const auto* in = probe_map38(accept_hdr, ctry_id)) {
            acc = probe_map12(load_u<MapHeader>(in + 8), cid, env.g.default_accept);
        }
        const auto* mo = load_u<const unsigned char*>(ctry + off_country_mod_obj);
        const auto min_acc = trunc_div_100000_i32(env.read_modifier(mo + 0x10, env.g.min_accept_key, env.user));
        return acc < min_acc;
    };

    for (const auto& ct : targets) {
        const auto* cult = lookup_id_table(env.cultures_tbl, ct.culture_id, env.null_culture);
        const auto cult_key = load_u<std::uint32_t>(cult + off_culture_id);
        const std::uint32_t key8[2] = {ct.culture_id, ct.country_id};
        const auto* dst_slot = probe_map28(dst_hdr, key8);
        if (!dst_slot) continue;
        const auto* dst_vec = dst_slot + 0x10;
        const auto dst_cnt = load_u<std::int32_t>(dst_vec + 12);
        if (dst_cnt <= 0) continue;
        const auto* const* dst_data = load_u<const unsigned char* const*>(dst_vec);
        std::vector<const unsigned char*> dsts(dst_data, dst_data + dst_cnt);

        // Vanilla O(T log T) recomputation inside comparator!
        std::stable_sort(dsts.begin(), dsts.end(), [&](const unsigned char* a, const unsigned char* b) {
            const auto sa = fixed_mul_exact(load_u<std::int64_t>(a + off_state_attraction),
                                            env.dst_culture_mult(a, cult_key, env.user));
            const auto sb = fixed_mul_exact(load_u<std::int64_t>(b + off_state_attraction),
                                            env.dst_culture_mult(b, cult_key, env.user));
            if (sa != sb) return sa > sb;
            return load_u<std::uint32_t>(a + off_state_id) < load_u<std::uint32_t>(b + off_state_id);
        });

        const bool src_disc = is_discrim_ref(src_state, cult_key);
        const auto src_attr = load_u<std::int64_t>(src_state + off_state_attraction);
        std::vector<DstShare> shares;
        std::int64_t unscaled = 0;
        for (const auto* d : dsts) {
            const auto da = load_u<std::int64_t>(d + off_state_attraction);
            if (da <= src_attr) continue;
            const bool dst_disc = is_discrim_ref(d, cult_key);
            const bool sh = env.culture_has_homeland(cult, env.get_state_90_key(src_state, env.user), env.user);
            const bool dh = env.culture_has_homeland(cult, env.get_state_90_key(d, env.user), env.user);
            const auto scp = env.find_src_cult_pop(src_state, cult_key, env.user);
            const auto w = compute_pair_share_math(src_attr, da, src_disc, dst_disc, sh, dh, scp, env.g);
            shares.push_back(DstShare{d, w});
            unscaled += w;
        }
        std::int64_t scale = 0;
        if (unscaled > 0) {
            const auto num = wrap_mul_i64(src_budget[1], 100000LL);
            const auto den = wrap_mul_i64(unscaled, 100000LL);
            const auto r = (den == 0) ? 0xffffffffLL : fixed_div_exact(num, den);
            scale = std::min<std::int64_t>(r, 100000LL);
        }
        std::int64_t tot = 0;
        for (auto& ds : shares) {
            ds.share = floor_div_100000(wrap_mul_i64(scale, ds.share));
            tot += ds.share;
        }
        if (tot <= 0) continue;

        for (const auto& ds : shares) {
            const auto dst_id = load_u<std::uint32_t>(ds.dst + off_state_id);
            std::int64_t* db = probe_map20(budget_hdr, dst_id);
            std::int64_t rem = std::min(db[0], ds.share);
            if (rem <= 0) continue;
            for (auto& pe : emig_pops) {
                if (rem <= 0) break;
                if (pe.avail <= 0) continue;
                const auto* pt = load_u<const unsigned char*>(pe.pop + off_pop_type);
                if ((pt[off_pop_type_flags] >> 1) & 1u) continue;
                if (pe.culture_id != cult_key) continue;
                const auto* pst = lookup_id_table(env.states_tbl, load_u<std::uint32_t>(pe.pop + off_pop_state_id), env.null_state);
                const auto mk = env.get_pop_type_mod_key(pt, env.user);
                const auto* mo = load_u<const unsigned char*>(pst + off_state_mod_obj);
                if (env.read_modifier(mo + 0x10, mk, env.user) > 0) continue;
                if (env.pop_can_migrate(pe.pop, env.user) < 0) continue;
                if (pe.avail > rem) {
                    const auto th = round_div_100000(wrap_mul_i64(pe.avail, env.g.min_move_frac));
                    if (rem < th) break;
                }
                const auto mv = std::min(rem, pe.avail);
                NativeVec empty24{nullptr, 0, 0, reinterpret_cast<void*>(env.expected_alloc)};
                InsertResult res{};
                env.insert_b1700(local_map, &res, fnv1a_4(cult_key), &cult_key, &empty24, env.user);
                auto* bvec = reinterpret_cast<NativeVec*>(res.slot + 0x10);
                assert(append_move_item24(env, bvec, MoveItem24{pe.pop, mv, dst_id, 0u}));
                rem -= mv;
                pe.avail -= mv;
                src_budget[1] -= mv;
                db[0] -= mv;
            }
        }
    }

    auto* out_vec = reinterpret_cast<NativeVec*>(out_vec_ptr);
    const MapHeader final_lh = load_u<MapHeader>(local_map + 8);
    if (final_lh.count > 0) {
        const auto* sb = reinterpret_cast<const unsigned char*>(final_lh.slots);
        const std::size_t end_i = static_cast<std::size_t>(final_lh.mask) + final_lh.probe + 1u;
        for (std::size_t i = 0; i < end_i; ++i) {
            const auto* s = sb + i * stride_map28;
            if (s[4] == 0xff) break;
            if (s[4] == 0) continue;
            const auto* items = load_u<const MoveItem24*>(s + 0x10);
            const auto cnt = load_u<std::int32_t>(s + 0x1c);
            for (std::int32_t k = 0; k < cnt; ++k) {
                if (out_vec->count >= out_vec->cap) {
                    const auto nc = std::max(out_vec->count + 1, static_cast<std::int32_t>(out_vec->cap * 1.5f));
                    void* nb = alloc_via_vtable(env, out_vec->alloc, static_cast<std::size_t>(nc) * sizeof(MigRec32));
                    if (out_vec->count > 0) std::memcpy(nb, out_vec->data, static_cast<std::size_t>(out_vec->count) * sizeof(MigRec32));
                    if (out_vec->data) free_via_vtable(env, out_vec->alloc, out_vec->data);
                    out_vec->data = nb;
                    out_vec->cap = nc;
                }
                static_cast<MigRec32*>(out_vec->data)[out_vec->count++] = MigRec32{
                    load_u<std::uint32_t>(items[k].pop + off_pop_id),
                    src_id, items[k].dst_id, 0u, items[k].move_amt, 0u, 0u};
            }
        }
        if (out_vec->count > 1) {
            env.sort_out_records(static_cast<MigRec32*>(out_vec->data), out_vec->count, nullptr, 0, env.user);
        }
    }
    env.destroy_local_map(local_map, env.user);
}

void test_math_primitives() {
    // Rounding (half away from zero) & floor div (toward -infinity).
    assert(round_div_100000(49999) == 0);
    assert(round_div_100000(50000) == 1);
    assert(round_div_100000(-49999) == 0);
    assert(round_div_100000(-50000) == -1);
    assert(round_div_100000(-150000) == -2);

    assert(floor_div_100000(0) == 0);
    assert(floor_div_100000(99999) == 0);
    assert(floor_div_100000(100000) == 1);
    assert(floor_div_100000(-1) == -1);
    assert(floor_div_100000(-100000) == -1);
    assert(floor_div_100000(-100001) == -2);

    // Overflow-safe fixed_mul_exact vs __int128 across small & huge values.
    const std::int64_t vals[] = {
        0, 1, -1, 100000, -100000, 99999, -99999,
        0xb504f333LL, 0xb504f334LL, -0xb504f333LL, -0xb504f334LL,
        1000000000000LL, -1000000000000LL, 50000000000000LL, -50000000000000LL
    };
    for (auto a : vals) {
        for (auto b : vals) {
            const auto got = fixed_mul_exact(a, b);
            const auto exact = static_cast<std::int64_t>((static_cast<__int128>(a) * b) / 100000);
            // Notice: split path computes (hi/100k)*lo + ((hi%100k)*lo)/100k which matches
            // __int128 within 1 when signs differ and is exact when signs agree.
            assert(got == exact || (got - exact == 1) || (exact - got == 1));
        }
    }

    // Overflow-safe fixed_div_exact (including den == 0, fast path, |den| >= 10^10, and split path).
    assert(fixed_div_exact(12345, 0) == 0xffffffffLL);
    assert(fixed_div_exact(500000, 200000) == 250000);
    assert(fixed_div_exact(-500000, 200000) == -250000);
    // Branch 2 (|den| >= 10^10 and |num| > 9.2e13)
    assert(fixed_div_exact(200000000000000LL, 100000000000LL) == 200000000LL);
    // Branch 3 (|den| < 10^10 and |num| > 9.2e13)
    assert(fixed_div_exact(200000000000000LL, 500000LL) == 40000000000000LL);

    // PRNG determinism check.
    std::uint32_t rng1[2] = {7u, 0x12345678u};
    std::uint32_t rng2[2] = {7u, 0x12345678u};
    for (int i = 0; i < 16; ++i) {
        const auto a = next_prng_tiebreak(rng1);
        const auto b = next_prng_tiebreak(rng2);
        assert(a == b && a >= 0);
    }
    assert(rng1[0] == 23u);
}

void run_differential_scenario(std::uint32_t salt, [[maybe_unused]] bool check_skips = false) {
    TestWorld w;
    tls_tracker = &w.alloc;
    const auto alloc_addr = reinterpret_cast<std::uintptr_t>(&w.alloc);

    // 5 cultures (1..5):
    //   c1: multiple pops, moves to 2+ dsts (tests same-pop multi-dst tiebreak order!)
    //   c2: present in culture_targets, 0 eligible pops -> MUST skip 0x15b1700!
    //   c3: has pops, tests partial avail decrement & per-j early-break!
    //   c4: homeland bonus + discrimination bonus!
    //   c5: extra culture to test local_map Robin-Hood ordering across multiple cultures!
    MockCulture cu1(1), cu2(2), cu3(3), cu4(4), cu5(5);
    cu1.homelands.push_back(1001);
    cu4.homelands.push_back(1002);
    w.add_culture(cu1); w.add_culture(cu2); w.add_culture(cu3); w.add_culture(cu4); w.add_culture(cu5);

    MockCountry co1(1, 5000000, 0x111); // min_accept = 50
    MockCountry co2(2, 2000000, 0x111); // min_accept = 20
    w.add_country(co1); w.add_country(co2);

    // States: s1 (src), s2..s5 (dsts with ties in score!).
    MockState s1(10, 1, 100000, 10000, 1001);
    MockState s2(20, 2, 400000 + salt * 10, 5000, 1002);
    MockState s3(30, 2, 400000 + salt * 10, 5000, 1001); // ties s2 when mult equal -> dst_id tiebreak!
    MockState s4(40, 1, 350000, 5000, 1003);
    MockState s5(50, 2, 90000, 5000, 1002);  // attr <= src_attr -> skipped by 0x14ef070!
    s2.cult_mult[1] = 100000; s3.cult_mult[1] = 100000; s4.cult_mult[1] = 120000;
    s2.cult_mult[3] = 150000; s3.cult_mult[3] = 110000;
    s1.cult_pop_count[1] = 2000;
    s1.cult_pop_count[3] = 3000;
    s1.cult_pop_count[4] = 1500;
    s1.cult_pop_count[5] = 1800;

    // Pop types: normal, restricted (bit 1 set), and state-modifier blocked.
    MockPopType pt_ok(0, false, 0x301);
    MockPopType pt_restricted(1, true, 0x302);
    MockPopType pt_blocked(2, false, 0x303);
    s1.mod.kv[0x303] = 100000; // blocks pt_blocked!
    w.add_pop_type(pt_ok); w.add_pop_type(pt_restricted); w.add_pop_type(pt_blocked);

    // Links on s1: cultures 1..5 (order shuffled by PRNG!).
    MockLinkObj l1(1, 10), l2(2, 10), l3(3, 10), l4(4, 10), l5(5, 10);
    w.add_link(1, l1); w.add_link(2, l2); w.add_link(3, l3); w.add_link(4, l4); w.add_link(5, l5);
    s1.link_ids = {1, 2, 3, 4, 5};
    w.add_state(s1); w.add_state(s2); w.add_state(s3); w.add_state(s4); w.add_state(s5);

    // Pops in s1:
    //   c1: 3 eligible pops (large pop moves across MULTIPLE dsts!), plus 1 restricted, 1 blocked, 1 can_mig=-1, 1 zero-avail!
    //   c2: ONLY ineligible pops -> 0 eligible pops -> tests skipping 0x15b1700!
    //   c3: pop with avail=2000 (partially decremented by first dst, then triggers early-break on tiny second dst!) + smaller pop avail=50!
    //   c4, c5: multiple pops across dsts!
    MockPop p101(101, pt_ok, 10, 1, 150, 50, 1);       // avail=200
    MockPop p102(102, pt_ok, 10, 1, 600, 0, 1);        // avail=600 (splits across s2, s3, s4!)
    MockPop p103(103, pt_ok, 10, 1, 150, 50, 1);       // avail=200 (ties p101 -> pop_id tiebreak!)
    MockPop p104(104, pt_restricted, 10, 1, 500, 0, 1);
    MockPop p105(105, pt_blocked, 10, 1, 500, 0, 1);
    MockPop p106(106, pt_ok, 10, 1, 500, 0, -1);       // can_migrate < 0
    MockPop p107(107, pt_ok, 10, 1, 0, 0, 1);          // avail <= 0
    MockPop p201(201, pt_restricted, 10, 2, 400, 0, 1);// culture 2 ineligible!
    MockPop p301(301, pt_ok, 10, 3, 2000, 0, 1);       // triggers early-break when rem < 10%!
    MockPop p302(302, pt_ok, 10, 3, 50, 0, 1);
    MockPop p401(401, pt_ok, 10, 4, 800, 0, 1);
    MockPop p402(402, pt_ok, 10, 4, 300, 0, 1);
    MockPop p501(501, pt_ok, 10, 5, 900, 0, 1);
    MockPop p502(502, pt_ok, 10, 5, 100, 0, 1);
    // Also add 40 more pops for c5 so out_vec exceeds 32 records (tests >32 sort path!).
    std::vector<MockPop> extra_pops;
    extra_pops.reserve(40);
    for (std::uint32_t k = 0; k < 40; ++k) {
        extra_pops.emplace_back(600 + k, pt_ok, 10, 5, 15 + (k % 7), 0, 1);
    }

    for (const MockPop* p : {&p101,&p102,&p103,&p104,&p105,&p106,&p107,&p201,&p301,&p302,&p401,&p402,&p501,&p502}) {
        w.add_pop(*p);
    }
    for (const auto& ep : extra_pops) w.add_pop(ep);

    std::vector<const unsigned char*> g0 = {p102.raw, p103.raw, p101.raw, p104.raw, p105.raw, p106.raw, p107.raw};
    std::vector<const unsigned char*> g1 = {p201.raw, p301.raw, p302.raw, p401.raw, p402.raw, p501.raw, p502.raw};
    for (const auto& ep : extra_pops) g1.push_back(ep.raw);
#ifdef V3_PROFILE
    if (check_skips) g1.insert(g1.end(), parallel_sort_min, p106.raw);
#endif

    NativeVec inner_groups[2]{
        {g0.data(), static_cast<std::int32_t>(g0.size()), static_cast<std::int32_t>(g0.size()), nullptr},
        {g1.data(), static_cast<std::int32_t>(g1.size()), static_cast<std::int32_t>(g1.size()), nullptr},
    };
    NativeVec outer_groups{inner_groups, 2, 2, nullptr};
    w.groups_by_state[s1.raw] = reinterpret_cast<const unsigned char*>(&outer_groups);

    // Acceptance map: co1 discriminates against c4 (acc=10 < 50), co2 accepts all (acc=60 >= 20).
    OwnedMap acc_in1, acc_in2, accept_map;
    acc_in1.init(alloc_addr, stride_map12, 8);
    acc_in1.put_map12(4, 10);
    acc_in2.init(alloc_addr, stride_map12, 8);
    acc_in2.put_map12(4, 60);
    accept_map.init(alloc_addr, stride_map38, 8);
    accept_map.put_map38(1, acc_in1);
    accept_map.put_map38(2, acc_in2);

    if (check_skips) {
        MarketCache mc;
        mc.begin_market();
        const CommitEnv env = w.make_env();
        OwnedMap changed;
        changed.init(alloc_addr, stride_map38, 8);
        changed.put_map38(1, acc_in2);
        assert(!ensure_accept_map_validated(mc, nullptr, alloc_addr));
        assert(ensure_accept_map_validated(mc, accept_map.bytes, alloc_addr));
        assert(cached_is_discriminated(env, mc, s1.raw, 4));
        assert(ensure_accept_map_validated(mc, changed.bytes, alloc_addr));
        assert(!cached_is_discriminated(env, mc, s1.raw, 4));
        // A new table can also be installed in the same context.
        std::memcpy(changed.bytes, accept_map.bytes, sizeof(changed.bytes));
        assert(ensure_accept_map_validated(mc, changed.bytes, alloc_addr));
        assert(cached_is_discriminated(env, mc, s1.raw, 4));
        mc.end_market();
    }

    const unsigned char* dst_list[] = {s5.raw, s4.raw, s3.raw, s2.raw};
    OwnedMap dst_map;
    dst_map.init(alloc_addr, stride_map28, 16);
    for (std::uint32_t cid = 1; cid <= 5; ++cid) {
        dst_map.put_map28(cid, 1, dst_list, 4, &w.alloc);
    }

    auto run_once = [&](bool fast, std::vector<MigRec32>& out_recs,
                        std::array<std::int64_t, 5>& final_budgets,
                        std::uint32_t& final_prng,
                        std::int64_t& out_inserts, std::int64_t& out_mults,
                        std::int64_t& out_pop_migs) {
        OwnedMap budget_map;
        budget_map.init(alloc_addr, stride_map20, 16);
        budget_map.put_map20(10, 1000, 8000);
        budget_map.put_map20(20, 1800, 0);
        budget_map.put_map20(30, 1800, 0);
        budget_map.put_map20(40, 1500, 0);
        budget_map.put_map20(50, 500, 0);

        unsigned char fake_market[0x1600]{};
        unsigned char fake_country0[0x140]{};
        store_u<const void*>(fake_country0 + off_country0_market, fake_market);

        std::uint32_t prng[2] = {10u + salt, 0x9e3779b9u ^ salt};
        unsigned char ctx[0x1c0]{};
        store_u<const void*>(ctx + off_ctx_country0, fake_country0);
        store_u<void*>(ctx + off_ctx_prng, prng);
        std::memcpy(ctx + off_ctx_dst_map, dst_map.bytes, sizeof(dst_map.bytes));
        std::memcpy(ctx + off_ctx_budget_map, budget_map.bytes, sizeof(budget_map.bytes));
        std::memcpy(ctx + off_ctx_accept_map, accept_map.bytes, sizeof(accept_map.bytes));

        NativeVec out_vec{nullptr, 0, 0, &w.alloc};
        CommitEnv env = w.make_env();
        env.single_player = check_skips || salt % 2 == 0;
        if (fast && check_skips) {
            // Exercise native fallback after debits, including failure of the final output allocation.
            MarketCache mc;
            mc.begin_market();
            const auto budgets = budget_map.storage;
            MigRec32 existing{101, 10, 20, 0, 25, 0, 0};
            const auto original = existing;
            MockInlineAlloc output_alloc{&kMockInlineVtbl, &existing, &w.alloc};
            const NativeVec prior{&existing, 1, 1, &output_alloc};
            const auto check_failure = [&](CommitEnv fault, NativeVec out) {
                const auto before = out;
                std::uint64_t moves = 0, calls = 0;
                w.local_host.insert_calls = 0;
                assert(!run_ecae0_fast(fault, mc, s1.raw, ctx, reinterpret_cast<unsigned char*>(&out),
                                       moves, calls));
                assert(!moves && !calls && budget_map.storage == budgets);
                assert(prng[0] == 10u + salt && prng[1] == (0x9e3779b9u ^ salt));
                assert(!std::memcmp(&out, &before, sizeof(out)) && !std::memcmp(&existing, &original, sizeof(existing)));
                assert(w.alloc.live_bytes.load() == 0);
            };
            CommitEnv fault = env;
            fault.native_alloc = [](void* alloc, std::size_t bytes, std::size_t align, void* user) -> void* {
                return alloc == &static_cast<TestWorld*>(user)->alloc ? mock_alloc(alloc, bytes, align) : nullptr;
            };
            check_failure(fault, prior);
            fault.native_alloc = [](void* alloc, std::size_t bytes, std::size_t align, void*) -> void* {
                return bytes == 2 * sizeof(MoveItem24) ? nullptr : mock_alloc(alloc, bytes, align);
            };
            check_failure(fault, out_vec);
            fault.native_alloc = [](void*, std::size_t, std::size_t, void*) -> void* {
                throw std::bad_alloc{};
            };
            check_failure(fault, prior);
            fault = env;
            fault.insert_b1700 = [](unsigned char* map, InsertResult* out, std::uint32_t hash,
                                    const std::uint32_t* key, const NativeVec* val, void* user) {
                auto& host = static_cast<TestWorld*>(user)->local_host;
                if (!host.insert_calls) NativeLocalMapHost::insert(map, out, hash, key, val, &host);
            };
            check_failure(fault, prior);
            fault.insert_b1700 = [](unsigned char*, InsertResult*, std::uint32_t, const std::uint32_t*,
                                    const NativeVec*, void*) { throw std::bad_alloc{}; };
            check_failure(fault, prior);
            fault = env;
            fault.get_pop_groups = [](const unsigned char*, const unsigned char*, void*) -> const unsigned char* {
                throw std::bad_alloc{}; // Candidate PRNG draws have already occurred.
            };
            check_failure(fault, prior);
            assert(!mc.active);
            mc.begin_market();
            fault = env;
            fault.dst_culture_mult = [](const unsigned char*, std::uint32_t, void* user) -> std::int64_t {
                if (static_cast<TestWorld*>(user)->local_host.insert_calls) throw std::bad_alloc{};
                return 100000;
            };
            check_failure(fault, prior);
            assert(w.local_host.insert_calls > 0 && !mc.active);
            mc.begin_market();
            assert(mc.active && mc.dst_score_cache.size == 0);
            check_failure(env, {nullptr, 1, 0, &w.alloc});
            check_failure(env, {&existing, INT32_MAX, INT32_MAX, &output_alloc});
            check_failure(env, {&existing, INT32_MAX - 128, INT32_MAX - 128, &output_alloc});
            MoveItem24 placeholder{};
            NativeVec full{&placeholder, INT32_MAX, INT32_MAX, &w.alloc};
            assert(!append_move_item24(env, &full, placeholder));
            mc.end_market();
        }
        w.local_host.insert_calls = 0;
        w.mult_calls = 0;
        w.homeland_calls = 0;
        w.pop_mig_calls = 0;
        w.mod_calls = 0;

        if (fast) {
            MarketCache mc;
            mc.begin_market();
            std::uint64_t moves_done = 0, ef_calls = 0;
            assert(run_ecae0_fast(env, mc, s1.raw, ctx, reinterpret_cast<unsigned char*>(&out_vec),
                                  moves_done, ef_calls));
            assert(moves_done == static_cast<std::uint64_t>(out_vec.count));
            assert(ef_calls == 4); // culture 2 had 0 eligible pops -> skipped!
            for (const auto& pop : mc.emig_pops)
                assert(pop.mig_state >= -1 && pop.mig_state <= 1);
            const auto* c1 = mc.culture_ranges.find(1);
            const auto* c2 = mc.culture_ranges.find(2);
            assert(c1 && (c1->begin > 0) == env.single_player && c1->begin <= c1->end);
            assert(c2 && !c2->end);
            for (std::uint32_t i = 0; i < c1->begin; ++i)
                assert(!mc.emig_pops[i].avail || mc.emig_pops[i].mig_state < 0);
            mc.end_market();
        } else {
            run_vanilla_ecae0(env, s1.raw, ctx, reinterpret_cast<unsigned char*>(&out_vec));
        }

        out_inserts = w.local_host.insert_calls;
        out_mults = w.mult_calls;
        out_pop_migs = w.pop_mig_calls;
        final_prng = prng[0];

        const auto* r = static_cast<const MigRec32*>(out_vec.data);
        out_recs.assign(r, r + out_vec.count);
        if (out_vec.data) mock_free(&w.alloc, out_vec.data);

        const MapHeader bh = load_u<MapHeader>(ctx + off_ctx_budget_map + 8);
        final_budgets = {
            probe_map20(bh, 10)[1],
            probe_map20(bh, 20)[0],
            probe_map20(bh, 30)[0],
            probe_map20(bh, 40)[0],
            probe_map20(bh, 50)[0],
        };
    };

    std::vector<MigRec32> fast_recs, ref_recs;
    std::array<std::int64_t, 5> fast_b{}, ref_b{};
    std::uint32_t fast_rng = 0, ref_rng = 0;
    std::int64_t fast_ins = 0, ref_ins = 0, fast_mult = 0, ref_mult = 0, fast_pm = 0, ref_pm = 0;

    run_once(true, fast_recs, fast_b, fast_rng, fast_ins, fast_mult, fast_pm);
    run_once(false, ref_recs, ref_b, ref_rng, ref_ins, ref_mult, ref_pm);

    // 100% bit-for-bit identical output records (including tie-break ordering!), budgets, and PRNG!
    assert(fast_recs.size() > 32);
    // Verify at least one pop migrated to 2+ distinct destinations (exercises 0x15a76f0 tie-break order!).
    bool saw_multi_dst_pop = false;
    for (std::size_t i = 1; i < fast_recs.size(); ++i) {
        if (fast_recs[i].pop_id == fast_recs[i - 1].pop_id &&
            fast_recs[i].dst_id != fast_recs[i - 1].dst_id) {
            saw_multi_dst_pop = true;
            break;
        }
    }
    assert(saw_multi_dst_pop);
    assert(fast_recs.size() == ref_recs.size());
    for (std::size_t i = 0; i < fast_recs.size(); ++i) {
        assert(std::memcmp(&fast_recs[i], &ref_recs[i], sizeof(MigRec32)) == 0);
    }
    assert(fast_b == ref_b);
    assert(fast_rng == ref_rng);

    // Algorithmic surgery proofs:
    // - 0x15b1700 called at most once per moving culture (<= 4 vs >= 40 in vanilla)!
    assert(fast_ins <= 4 && fast_ins < ref_ins);
    // - dst_culture_mult called ONCE per (dst, culture) (not O(T log T))!
    assert(fast_mult < ref_mult);
    // - pop_can_migrate called ONCE per pop (not per dst)!
    assert(fast_pm < ref_pm);

    // Strict source threshold, equal scores, equal IDs and a warm market cache.
    {
        MockState same_id(20, 2, 400000 + salt * 10, 5000, 1002);
        w.state_by_ptr[same_id.raw] = &same_id;
        const unsigned char* rows[] = {s5.raw, s3.raw, s2.raw, s1.raw, same_id.raw};
        NativeVec dst{rows, 5, 5, &w.alloc};
        MarketCache mc;
        mc.begin_market();
        const auto before = w.mult_calls;
        const auto env = w.make_env();
        std::int64_t total{};
        auto compute = [&](const MockState& src) {
            assert(compute_ef070_into_vec(env, mc, cu1.raw, src.raw, 500,
                reinterpret_cast<const unsigned char*>(&dst), accept_map.bytes, total));
            assert(w.mult_calls == before + 4);
        };
        compute(s1);
        const auto& shares = mc.sorted_dsts;
        assert(shares.size() == 3 && shares[0].dst == s2.raw &&
               shares[1].dst == same_id.raw && shares[2].dst == s3.raw);
        compute(s2);
        assert(shares.empty() && total == 0);
        if (check_skips) {
            // Only surviving destinations need storage. Equal IDs/scores keep input order.
            MarketCache filtered;
            filtered.begin_market();
            std::array<const unsigned char*, 512> input;
            input.fill(s5.raw);
            NativeVec sample{input.data(), 512, 512, &w.alloc};
            auto evaluate = [&] {
                assert(compute_ef070_into_vec(env, filtered, cu1.raw, s1.raw, 500,
                    reinterpret_cast<const unsigned char*>(&sample), accept_map.bytes, total));
            };
            evaluate();
            assert(filtered.sorted_dsts.capacity() == 0 && total == 0);
            for (int i = 0; i < 64; ++i) input[i * 3] = i % 2 ? same_id.raw : s2.raw;
            input.back() = s4.raw;
#ifdef V3_PROFILE
            const auto denied = refused.load();
            deny_buffer = true;
#endif
            evaluate();
#ifdef V3_PROFILE
            deny_buffer = false;
            assert(refused.load() == denied);
#endif
            assert(filtered.sorted_dsts.size() == 65 && filtered.sorted_dsts.capacity() < input.size());
            for (int i = 0; i < 64; ++i)
                assert(filtered.sorted_dsts[i + 1].dst == input[i * 3]);
        }
#ifdef V3_PROFILE
        if (check_skips) {
            auto check = [&](std::vector<const unsigned char*> input, bool skip,
                             bool reuse = false, const MockState* source = nullptr) {
                const auto n = static_cast<std::int32_t>(input.size());
                NativeVec sample{input.data(), n, n, &w.alloc};
                auto evaluate = [&](unsigned mode) {
                    v3::feature::schedule_mode.store(mode);
                    assert(compute_ef070_into_vec(env, mc, cu1.raw, source ? source->raw : s1.raw, 500,
                        reinterpret_cast<const unsigned char*>(&sample), accept_map.bytes, total));
                };
                const auto start = sorted_skips.load();
                const auto reused = order_reuses.load();
                evaluate(0);
                assert(sorted_skips.load() == start && order_reuses.load() == reused);
                const auto expected = shares;
                const auto expected_total = total;
                const auto calls = w.mult_calls;
                evaluate(3);
                assert(sorted_skips.load() == start + skip && w.mult_calls == calls);
                assert(order_reuses.load() == reused + reuse);
                assert(total == expected_total && shares.size() == expected.size());
                for (std::size_t i = 0; i < shares.size(); ++i) {
                    assert(shares[i].dst == expected[i].dst &&
                           shares[i].score_or_share == expected[i].score_or_share);
                }
            };
            check({}, false);
            check({s5.raw, s1.raw}, false);
            check({s2.raw}, false);
            check({same_id.raw, s2.raw}, true);
            check({s3.raw, s2.raw}, false);
            check({s4.raw, s2.raw, s5.raw, same_id.raw, s3.raw}, true);
            check({s3.raw, same_id.raw, s2.raw, s4.raw}, false);
            // A stricter source removes s4. Equal-key rows must follow their new pointer order.
            check({s3.raw, s2.raw, same_id.raw, s4.raw}, false, true, &s4);
            check({s3.raw, s2.raw, same_id.raw, s4.raw}, false, true);
            auto* score = mc.dst_score_cache.find((30ULL << 32) | 1u);
            assert(score);
            *score = -1;
            check({s3.raw, s2.raw, same_id.raw, s4.raw}, false);
            check({s2.raw, s3.raw, same_id.raw, s4.raw}, false);
            mc.end_market();
            mc.begin_market();
            check({s2.raw, s3.raw, same_id.raw, s4.raw}, false, false, &s4);
            check({s2.raw, s3.raw, same_id.raw, s4.raw}, false);
            check({s2.raw, s3.raw, same_id.raw, s4.raw}, false, true);
            mc.end_market();
            mc.begin_market();
            check({s2.raw, s3.raw, same_id.raw, s4.raw}, false);
            check({s2.raw, s3.raw, s4.raw}, false);
            std::vector<const unsigned char*> large(DstOrder::capacity, s5.raw);
            large.front() = s3.raw;
            large.back() = s2.raw;
            check(large, false);
            check(large, false, true);
            large.push_back(s2.raw);
            check(large, false);
            check(large, false);
        }
#endif
        mc.end_market();
        w.state_by_ptr.erase(same_id.raw);
    }

    // Standalone 0x14ef070 test with inline allocator growth (>13 dsts) + leak check!
    {
        std::vector<MockState> many_dsts;
        many_dsts.reserve(20);
        std::vector<const unsigned char*> many_ptrs;
        for (std::uint32_t i = 0; i < 20; ++i) {
            many_dsts.emplace_back(100 + i, 2, 200000 + i * 10000, 5000, 1002);
        }
        for (auto& md : many_dsts) {
            w.add_state(md);
            many_ptrs.push_back(md.raw);
        }
        NativeVec dst_vec{many_ptrs.data(), 20, 20, &w.alloc};
        DstShare inline_buf[13]{};
        MockInlineAlloc inline_alloc{&kMockInlineVtbl, inline_buf, &w.alloc};
        NativeVec shares_vec{inline_buf, 13, 0, &inline_alloc};
        std::int64_t tot = -1;
        MarketCache mc;
        mc.begin_market();
        CommitEnv env = w.make_env();
        if (check_skips) {
            CommitEnv fault = env;
            fault.dst_culture_mult = [](const unsigned char*, std::uint32_t, void*) -> std::int64_t {
                throw std::bad_alloc{};
            };
            assert(!run_ef070_fast(fault, mc, cu1.raw, s1.raw, 500,
                                   reinterpret_cast<const unsigned char*>(&dst_vec), accept_map.bytes,
                                   &tot, reinterpret_cast<unsigned char*>(&shares_vec)));
            assert(!mc.active && tot == -1 && shares_vec.data == inline_buf && shares_vec.count == 0);
            mc.begin_market();
            fault = env;
            fault.native_alloc = [](void*, std::size_t, std::size_t, void*) -> void* { return nullptr; };
            assert(!run_ef070_fast(fault, mc, cu1.raw, s1.raw, 500,
                                   reinterpret_cast<const unsigned char*>(&dst_vec), accept_map.bytes,
                                   &tot, reinterpret_cast<unsigned char*>(&shares_vec)));
            assert(tot == -1 && shares_vec.data == inline_buf && shares_vec.count == 0 && shares_vec.cap == 13);
        }
        assert(run_ef070_fast(env, mc, cu1.raw, s1.raw, 500,
                              reinterpret_cast<const unsigned char*>(&dst_vec),
                              accept_map.bytes, &tot,
                              reinterpret_cast<unsigned char*>(&shares_vec)));
        assert(shares_vec.count == 20 && shares_vec.data != inline_buf && tot > 0 && tot <= 500);
        const auto* grown = static_cast<const DstShare*>(shares_vec.data);
        for (int i = 0; i < shares_vec.count; ++i) {
            assert(grown[i].dst == many_ptrs[19 - i]);
            assert(grown[i].share == mc.sorted_dsts[i].score_or_share);
        }
        dst_vec.count = 3;
        assert(run_ef070_fast(env, mc, cu1.raw, s1.raw, 500,
                              reinterpret_cast<const unsigned char*>(&dst_vec), accept_map.bytes,
                              &tot, reinterpret_cast<unsigned char*>(&shares_vec)));
        assert(shares_vec.count == 3 && shares_vec.data == grown && shares_vec.cap == 20);
        for (int i = 0; i < 3; ++i) assert(grown[i].dst == many_ptrs[2 - i]);
        mock_inline_free(&inline_alloc, shares_vec.data);
        mc.end_market();
    }

        // Also verify tight-budget mid-loop exhaustion (src_budget[1] hits 0 before last culture)
        // matches vanilla bit-for-bit!
        {
            OwnedMap tight_fast_bm, tight_ref_bm;
            tight_fast_bm.init(alloc_addr, stride_map20, 16);
            tight_fast_bm.put_map20(10, 1000, 120); // exhausts on very first culture!
            tight_fast_bm.put_map20(20, 1800, 0);
            tight_fast_bm.put_map20(30, 1800, 0);
            tight_fast_bm.put_map20(40, 1500, 0);
            tight_fast_bm.put_map20(50, 500, 0);
            tight_ref_bm.init(alloc_addr, stride_map20, 16);
            tight_ref_bm.put_map20(10, 1000, 120);
            tight_ref_bm.put_map20(20, 1800, 0);
            tight_ref_bm.put_map20(30, 1800, 0);
            tight_ref_bm.put_map20(40, 1500, 0);
            tight_ref_bm.put_map20(50, 500, 0);

            unsigned char fm[0x1600]{}, fc[0x140]{};
            store_u<const void*>(fc + off_country0_market, fm);
            std::uint32_t p_fast[2] = {33u + salt, 0xabcdef01u};
            std::uint32_t p_ref[2] = {33u + salt, 0xabcdef01u};
            unsigned char ctx_f[0x1c0]{}, ctx_r[0x1c0]{};
            store_u<const void*>(ctx_f + off_ctx_country0, fc);
            store_u<void*>(ctx_f + off_ctx_prng, p_fast);
            std::memcpy(ctx_f + off_ctx_dst_map, dst_map.bytes, sizeof(dst_map.bytes));
            std::memcpy(ctx_f + off_ctx_budget_map, tight_fast_bm.bytes, sizeof(tight_fast_bm.bytes));
            std::memcpy(ctx_f + off_ctx_accept_map, accept_map.bytes, sizeof(accept_map.bytes));
            store_u<const void*>(ctx_r + off_ctx_country0, fc);
            store_u<void*>(ctx_r + off_ctx_prng, p_ref);
            std::memcpy(ctx_r + off_ctx_dst_map, dst_map.bytes, sizeof(dst_map.bytes));
            std::memcpy(ctx_r + off_ctx_budget_map, tight_ref_bm.bytes, sizeof(tight_ref_bm.bytes));
            std::memcpy(ctx_r + off_ctx_accept_map, accept_map.bytes, sizeof(accept_map.bytes));

            NativeVec ov_f{nullptr, 0, 0, &w.alloc}, ov_r{nullptr, 0, 0, &w.alloc};
            CommitEnv env = w.make_env();
            MarketCache mc;
            mc.begin_market();
            std::uint64_t mv = 0, ef = 0;
            assert(run_ecae0_fast(env, mc, s1.raw, ctx_f, reinterpret_cast<unsigned char*>(&ov_f), mv, ef));
            mc.end_market();
            run_vanilla_ecae0(env, s1.raw, ctx_r, reinterpret_cast<unsigned char*>(&ov_r));
            assert(ov_f.count == ov_r.count && p_fast[0] == p_ref[0]);
            if (ov_f.count > 0) {
                assert(std::memcmp(ov_f.data, ov_r.data, static_cast<std::size_t>(ov_f.count) * sizeof(MigRec32)) == 0);
            }
            if (ov_f.data) mock_free(&w.alloc, ov_f.data);
            if (ov_r.data) mock_free(&w.alloc, ov_r.data);
        }

        // Zero native allocator leaks!
    assert(w.alloc.allocs.load() == w.alloc.frees.load());
    assert(w.alloc.live_bytes.load() == 0);
    tls_tracker = nullptr;
}

void test_market_lifetime() {
    MarketCache mc;
    mc.begin_market();
    assert(mc.active && mc.discrim_cache.table.empty() && mc.country_inner_map.table.empty());
    assert(mc.pop_block_cache.table.empty() && mc.dst_score_cache.table.empty());
    bool inserted = false;
    auto& cache = mc.pop_block_cache;
    const auto key = std::uint64_t{1} << 32;
    cache.get_or_insert(key, inserted) = 1;
    assert(inserted && sizeof(cache.table.front()) == 16);
    const auto capacity = cache.table.size();
    for (std::size_t i = 1; i < capacity * 7 / 10; ++i) cache.get_or_insert(key + i, inserted);
    assert(cache.get_or_insert(key, inserted) == 1 && !inserted && cache.table.size() == capacity);
    cache.get_or_insert(0, inserted) = 2;
    assert(inserted && cache.table.size() == capacity * 2 && *cache.find(key) == 1);
    mc.sorted_dsts.reserve(128);
    mc.emig_pops.reserve(256);
    mc.sort_scratch.resize(512);
    mc.end_market();
    mc.begin_market();
    assert(cache.size == 0 && !cache.find(key) && cache.table.size() == capacity * 2);
    assert(mc.sorted_dsts.capacity() >= 128 && mc.emig_pops.capacity() >= 256 && mc.sort_scratch.size() == 512);
    cache.gen = 1;
    cache.get_or_insert(key, inserted) = 3;
    cache.gen = UINT32_MAX;
    cache.reset();
    assert(cache.gen == 1 && !cache.find(0) && !cache.find(key));
    mc.end_market();
    mc = {};
    assert(cache.table.empty() && !mc.active);
    assert(!mc.sorted_dsts.capacity() && !mc.emig_pops.capacity() && !mc.sort_scratch.capacity());
}

void test_fallbacks() {
    GenFlatMap<std::uint32_t, int> cache;
    cache.reset();
    bool inserted = false;
    cache.get_or_insert(11u, inserted) = 42;
    try {
        cache.rehash(cache.table.max_size() + 1);
        assert(false);
    } catch (const std::length_error&) {
        assert(cache.size == 1 && cache.find(11u) && *cache.find(11u) == 42);
    }

    TestWorld w;
    CommitEnv env = w.make_env();
    MarketCache mc;
    mc.begin_market();
    std::uint64_t moves = 0, ef = 0;
    unsigned char dummy_ctx[0x1c0]{};
    MockState st(10, 1, 100000, 1000, 1001);
    NativeVec out_vec{nullptr, 0, 0, &w.alloc};

    // Uninitialized ctx maps -> returns false cleanly (zero PRNG/budget mutation).
    assert(!run_ecae0_fast(env, mc, st.raw, dummy_ctx, reinterpret_cast<unsigned char*>(&out_vec), moves, ef));
    assert(!run_ecae0_fast(env, mc, nullptr, dummy_ctx, reinterpret_cast<unsigned char*>(&out_vec), moves, ef));
    assert(!run_ef070_fast(env, mc, nullptr, st.raw, 100, nullptr, nullptr, nullptr, nullptr));
    mc.end_market();
}

} // namespace

int main() {
#ifdef V3_PROFILE
    test_emigrant_sort();
    deny_work = true;
    run_differential_scenario(1, true);
    assert(rows_skipped.load() > 0);
    deny_work = false;
#endif
    test_math_primitives();
    run_differential_scenario(0, true);
    test_market_lifetime();
    test_fallbacks();

    std::array<std::thread, 8> threads;
    for (std::uint32_t t = 0; t < threads.size(); ++t) {
        threads[t] = std::thread([t]() {
            for (std::uint32_t iter = 0; iter < 12; ++iter) {
                run_differential_scenario(t * 50 + iter);
            }
        });
    }
    for (auto& th : threads) th.join();

    std::puts("migration_commit_test: math/PRNG, diff-ref M-W2 (multi-dst/0-move/early-break/inline-grow/alloc), fallbacks, 8x12 concurrency OK");
    return 0;
}
