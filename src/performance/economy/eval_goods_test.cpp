#include "eval_goods.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <thread>

namespace {
using namespace v3::eval_goods;

template<class T>
void put(Byte* p, T value) {
    std::memcpy(p, &value, sizeof(value));
}

void test_gate() {
    alignas(16) Byte out[0xb8]{};
    Byte args[0x41]{}, singleton[8]{}, other[8]{}, table[8]{}, predicate{};
    constexpr uintptr_t site = 0xc8675b;
    for (unsigned off : {0u, 8u, 0x10u, 0x38u}) put(args + off, singleton);
    assert(initialized(-500, -500) && !initialized(-400, -500));
    assert(!initialized(0, 1) && !initialized(-1, 1));
    constexpr uintptr_t caller = 0x164de5b;
    assert(target(false, false, caller, out, args, nullptr));
    assert(!target(true, false, caller, out, args, nullptr));
    assert(!target(false, false, caller - 5, out, args, nullptr));
    assert(!target(false, false, caller, out, args, &predicate));
    assert(!target(false, false, caller, nullptr, args, nullptr));
    assert(!target(false, false, caller, out, nullptr, nullptr));
    Scope scope;
    {
        Scope::Guard outer(scope, args);
        assert(!target(false, scope.busy, caller, out, args, nullptr));
        assert(!scope.claim(other));
        {
            Scope::Guard nested(scope, args);
            assert(!scope.claim(args));
        }
        assert(scope.claim(args) && !scope.claim(args));
        assert(!target(false, scope.busy, caller, out, args, nullptr));
    }
    assert(!scope.busy && !scope.claim(args));
    for (bool supplied : {false, true}) {
        args[0x40] = supplied;
        assert(eligible(false, false, site, out, args) == supplied);
        assert(!eligible(true, false, site, out, args));
        assert(!eligible(false, true, site, out, args));
        assert(!eligible(false, false, site - 5, out, args));
        assert(!eligible(false, false, site, nullptr, args));
        assert(!eligible(false, false, site, out + 8, args));
        assert(!eligible(false, false, site, out, nullptr));
        for (unsigned off : {0u, 8u, 0x10u, 0x38u}) {
            put<const Byte*>(args + off, nullptr);
            assert(!eligible(false, false, site, out, args));
            put(args + off, singleton);
        }
    }
    put(singleton, table);
    put(table, &predicate);
    assert(no_merge(args, singleton, table, &predicate));
    assert(!no_merge(nullptr, singleton, table, &predicate));
    assert(!no_merge(args, nullptr, table, &predicate));
    assert(!no_merge(args, singleton, nullptr, &predicate));
    assert(!no_merge(args, singleton, table, nullptr));
    assert(!no_merge(args, singleton, table, other));
    put(other, table);
    put(args + 0x10, other);
    assert(!no_merge(args, singleton, table, &predicate));
    put(args + 0x10, singleton);
    put(other, &predicate);
    put(singleton, other);
    assert(!no_merge(args, singleton, table, &predicate));
}

struct Orders {
    Byte source[0xa8]{}, manager[0xf0c]{};
    Byte goods[128][0x14]{};
    const Byte* entries[128]{};
    int64_t values[2][128]{};
    Byte* first = source + 8;
    Byte* second = source + 0x58;

    Orders() {
        for (int i = 0; i < 128; ++i) {
            entries[i] = goods[i];
            put(goods[i] + 0x10, int32_t(i));
        }
        put(manager + 0x80, entries);
        put(manager + 0x8c, int32_t{128});
        put(first + 8, values[0]);
        put(second + 8, values[1]);
        for (auto* p : {first, second}) {
            put(p + 0x10, int32_t{128});
            put(p + 0x14, int32_t{128});
        }
    }
};

void mark(Byte* orders, unsigned id) {
    auto* word = orders + 0x20 + (id / 64) * 8;
    put(word, read<uint64_t>(word) | (uint64_t{1} << (id % 64)));
}

void test_list() {
    Orders o;
    GoodsList list{};
    auto build = [&] { return list.build(o.first, o.second, o.manager); };
    assert(build() && !list.count);
    assert(!list.build(nullptr, o.second, o.manager));
    assert(!list.build(o.first, nullptr, o.manager));
    assert(!list.build(o.first, o.second, nullptr));
    for (unsigned i = 0; i < 128; ++i) {
        auto* const a = i % 2 ? o.first : o.second;
        auto* const b = i % 2 ? o.second : o.first;
        mark(a, i);
        if (i == 127) {
            assert(!build());
        } else {
            assert(build() && list.count == 1 && list.items[0] == o.goods[i]);
            mark(b, i);
            assert(build());
            assert(list.count == 1 && list.items[0] == o.goods[i]);
        }
        std::memset(a + 0x20, 0, 16);
        std::memset(b + 0x20, 0, 16);
    }

    for (unsigned i = 0; i < 32; ++i) mark(i % 2 ? o.first : o.second, 4 * i);
    assert(build() && list.count == 32);
    for (unsigned i = 0; i < 32; ++i) assert(list.items[i] == o.goods[4 * i]);
    mark(o.first, 126);
    assert(!build());
    std::memset(o.first + 0x20, 0, 16);
    std::memset(o.second + 0x20, 0, 16);
    assert(build() && !list.count); // reset after an incomplete scan

    mark(o.first, 64);
    mark(o.second, 63);
    for (auto* table : {o.first, o.second}) {
        const int32_t id = table == o.first ? 64 : 63;
        put(table + 0x14, id);
        assert(!build());
        put(table + 0x14, id + 1);
        assert(build());
        auto* data = read<const Byte*>(table + 8);
        put<const Byte*>(table + 8, nullptr);
        assert(!build());
        put(table + 8, data);
    }
    for (int32_t size : {-1, 0, 64}) {
        put(o.manager + 0x8c, size);
        assert(!build());
    }
    put(o.manager + 0x8c, int32_t{65});
    assert(build());
    o.entries[64] = nullptr;
    assert(!build());
    o.entries[64] = o.goods[63];
    assert(!build());
    o.entries[64] = o.goods[64];
    put(o.manager + 0xf08, uint32_t{0x100});
    assert(!build());
    put(o.manager + 0xf08, uint32_t{0});
    put<const Byte*>(o.manager + 0x80, nullptr);
    assert(!build());
}

void test_overlap() {
    Orders o;
    GoodsList list{};
    auto build = [&] { return list.build(o.first, o.second, o.manager); };
    for (auto* table : {o.first, o.second}) {
        mark(table, 63);
        mark(table, 64);
        mark(table, 126);
    }
    mark(o.second, 1);
    mark(o.first, 65);
    o.values[0][63] = o.values[1][63] = -1;
    o.values[0][64] = 7;
    o.values[1][64] = (int64_t{1} << 32) + 7;
    o.values[1][126] = -3;
    assert(build() && list.count == 7);
    unsigned pos = 0;
    for (int id : {1, 63, 64, 64, 65, 126, 126}) assert(list.items[pos++] == o.goods[id]);
    for (auto* table : {o.first, o.second}) {
        put(table + 0x10, int32_t{127});
        assert(!build());
        put(table + 0x10, int32_t{128});
    }
    // Keep only shared IDs so neither pointer can be validated by an unshared bit.
    put(o.second + 0x20, uint64_t{1} << 63);
    put(o.first + 0x28, read<uint64_t>(o.second + 0x28));
    assert(build() && list.count == 5);
    for (auto* table : {o.first, o.second}) {
        put(table + 0x14, int32_t{126});
        assert(!build());
        put(table + 0x14, int32_t{127});
        auto* values = read<const Byte*>(table + 8);
        put<const Byte*>(table + 8, nullptr);
        assert(!build());
        put(table + 8, values);
        assert(build());
    }

    // A shared ID can use the final slot only if the amounts match.
    Orders full;
    auto expand = [&] { return list.build(full.first, full.second, full.manager); };
    for (int i = 0; i < 31; ++i) mark(full.first, i);
    mark(full.first, 126);
    mark(full.second, 126);
    assert(expand() && list.count == 32 && list.items[31] == full.goods[126]);
    full.values[0][126] = 1;
    assert(!expand());
    put(full.first + 0x20, (uint64_t{1} << 30) - 1);
    assert(expand() && list.count == 32);
    assert(list.items[30] == full.goods[126] && list.items[31] == full.goods[126]);
    // Reaching 32 through duplicates must also block a subsequent single ID.
    mark(full.second, 0);
    full.values[1][0] = 1;
    put(full.second + 0x28, uint64_t{});
    mark(full.second, 125);
    assert(!expand());
}

// Check source lifetime and exact call order, including the reversal of
// the two maps when the native constructor consumes its scratch copies.
struct Native : Orders {
    alignas(16) Byte out[0xb8]{};
    Byte args[0x41]{}, bld[0x1f8]{}, state[1]{}, type{}, owner{};
    Byte* tmp[2]{};
    Path path;
    bool owned, empty;
    unsigned step{};

    Native(Path p, bool retain_owner, bool empty) : path(p), owned(retain_owner), empty(empty) {
        put(args, state);
        put(args + 8, &type);
        put(args + 0x10, &owner);
        put(args + 0x38, source);
        args[0x40] = 1;
        put(source, owned ? &owner : nullptr);
        put(bld + 0x1e8, empty ? uintptr_t{} : uintptr_t{0x100000008});
        put(bld + 0x1f4, empty ? 0 : 3);
        first[0] = 1;
        second[0] = 2;
        if (!empty) {
            mark(first, 64);
            mark(first, 0);
            mark(second, 63);
            mark(second, 126);
            if (path == Path::supplied) mark(second, 127);
        }
    }
    Byte* building(const Byte* s, const Byte* t) {
        assert(step++ == 0 && s == state && t == &type);
        return bld;
    }
    bool exists(Byte* b) {
        assert(step++ == 1 && b == bld);
        return path == Path::existing;
    }
    void range(Byte* dst, const uintptr_t* bounds) {
        assert(step++ == 2 && dst == out && path == Path::existing);
        assert(bounds[0] == (empty ? 0 : uintptr_t{0x100000008}));
        assert(bounds[1] == bounds[0] + (empty ? 0 : 24));
    }
    void merge(Byte*, const Byte*) { assert(false); }
    void retain(Byte* o) {
        assert(owned && step++ == 2 && o == &owner);
        ++owner;
    }
    void copy(Byte* dst, const Byte* src) {
        const auto i = step++ - (2u + owned);
        assert(i < 2 && owner == owned && src == source + (i ? 0x58 : 8));
        if (path == Path::direct) assert(dst == out + (i ? 0 : 0x50));
        else {
            assert(path == Path::supplied);
            assert(dst != out && dst != out + 0x50 && dst != source + 8 && dst != source + 0x58);
            tmp[i] = dst;
        }
        std::memcpy(dst, src, 0x50);
    }
    void finish(Byte* dst, Byte* right, Byte* left) {
        assert(path == Path::supplied);
        assert(step++ == 4u + owned && dst == out);
        assert(left == tmp[0] && right == tmp[1] && left != right);
        assert(left[0] == 1 && right[0] == 2);
        std::memset(left, 0, 0x50);
        std::memset(right, 0, 0x50);
    }
    void init(Byte* vector) {
        assert(path == Path::direct && vector == out + 0xa0 && step++ == 4u + owned);
        assert(out[0] == 2 && out[0x50] == 1);
    }
    void append(Byte* vector, int index, const Byte* const* items, int count) {
        assert(path == Path::direct && !empty && step++ == 5u + owned);
        assert(vector == out + 0xa0 && !index && count == 4);
        assert(items[0] == goods[0] && items[1] == goods[63] && items[2] == goods[64] && items[3] == goods[126]);
    }
    void release(Byte** o) {
        assert(step++ == 5u + owned + (path == Path::direct && !empty));
        assert(owner == owned && *o == (owned ? &owner : nullptr));
        if (*o) --owner;
        *o = nullptr;
    }
};

void test_construction() {
    for (auto path : {Path::existing, Path::supplied, Path::direct}) {
        for (bool owned : {false, true}) {
            for (bool empty : {false, true}) {
                Native f(path, owned, empty);
                Byte before[sizeof(f.source)];
                std::memcpy(before, f.source, sizeof(before));
                // A missing manager must also use owned copies, even with no active goods.
                auto* manager = empty && path == Path::supplied ? nullptr : f.manager;
                Scratch local;
                assert(construct(f, f.out, f.args, manager, local) == path);
                assert(f.step == (path == Path::existing ? 3u : 6u + owned + (path == Path::direct && !empty)));
                assert(f.owner == 0 && !std::memcmp(f.source, before, sizeof(before)));
            }
        }
    }
    Scratch scratch;
    // Without a supplied order the native query might either find an existing
    // building or generate orders. Neither case may run the query twice.
    for (auto path : {Path::existing, Path::supplied}) {
        Native f(path, false, false);
        f.args[0x40] = 0;
        for (bool stale : {true, false}) {
            if (!stale) put<const Byte*>(f.args + 0x38, nullptr);
            if (eligible(false, false, 0xc8675b, f.out, f.args))
                construct(f, f.out, f.args, f.manager, scratch);
            assert(f.step == 0);
        }
    }
}

void test_constructor_fallbacks() {
    // #20: a shared good with a distinct 64-bit amount needs a 33rd slot.
    // Discard the partial list and let the native constructor consume two copies.
    Native f(Path::supplied, true, true);
    for (unsigned i = 0; i < 31; ++i) mark(f.first, i);
    mark(f.first, 64);
    mark(f.second, 64);
    f.values[1][64] = INT64_MIN;
    Byte before[sizeof(f.source)];
    std::memcpy(before, f.source, sizeof(before));
    Scratch scratch;
    assert(construct(f, f.out, f.args, f.manager, scratch) == Path::supplied);
    assert(f.step == 7 && !f.owner && !scratch.inlined && !scratch.transferred);
    assert(!std::memcmp(before, f.source, sizeof(before)));

    // Even with the pool available, a short capacity must take the original
    // range path exactly once, before the first merge or owner acquisition.
    Native existing(Path::existing, true, false);
    put(existing.bld + 0x1f0, int32_t{2}); // three entries
    scratch.pool = &existing.owner;
    assert(construct(existing, existing.out, existing.args, existing.manager, scratch) == Path::existing);
    assert(existing.step == 3 && !existing.owner && !scratch.transferred);
}

void test_copy_failure() {
    struct CopyFailure : Native {
        CopyFailure() : Native(Path::supplied, true, false) {}
        void copy(Byte*, const Byte*) { throw 1; }
        void release(Byte** o) {
            assert(*o == &owner && owner == 1);
            --owner;
            *o = nullptr;
        }
    } f;
    Scratch scratch;
    try {
        construct(f, f.out, f.args, f.manager, scratch);
        assert(false);
    } catch (int e) {
        assert(e == 1 && !f.owner);
    }
}

constexpr unsigned fields[]{8, 0x30, 0x58, 0x80, 0xa0};
constexpr unsigned strides[]{8, 32, 8, 32, 8};
constexpr int limits[]{512, 128, 512, 128, 256};
Byte allocator{};

void test_supplied_inline() {
    // The direct path may not hand an order owned by the caller to the
    // consuming native constructor. Both arrays stay valid after release.
    struct Input : Native {
        Input() : Native(Path::direct, true, false) {}
        void copy(Byte*, const Byte*) { assert(false); }
        void finish(Byte*, Byte*, Byte*) { assert(false); }
        void release(Byte** o) {
            assert(step++ == 3 && *o == &owner && owner == 1);
            --owner;
            *o = nullptr;
        }
    } f;
    Byte pool{}, amounts{}, items{};
    Scratch s;
    s.allocator = &allocator;
    s.pool = &pool;
    s.amount_table = &amounts;
    s.list_table = &items;
    put(f.first, s.pool);
    put(f.second, s.pool);
    f.values[0][0] = 23;
    f.values[1][63] = -19;
    assert(construct(f, f.out, f.args, f.manager, s) == Path::direct);
    assert(f.step == 4 && !f.owner && s.inlined);
    f.values[0][0] = f.values[1][63] = 0;
    assert(read<int64_t>(read<const Byte*>(f.out + 8) + 63 * 8) == -19);
    assert(read<int64_t>(read<const Byte*>(f.out + 0x58)) == 23);
    assert(read<Vector>(f.out + 0xa0).data == s.goods.data);
    assert(read<Vector>(f.out + 0xa0).size == 4);
}

struct Result {
    alignas(16) Byte raw[0xb8]{};
    Byte data[5][4096]{};

    Byte* field(unsigned i) { return raw + fields[i]; }
    void set(unsigned i, int size, int capacity) {
        put(field(i), capacity ? data[i] : nullptr);
        put(field(i) + 8, int32_t(capacity));
        put(field(i) + 12, int32_t(size));
        put(field(i) + 16, &allocator);
    }
    Result() {
        for (unsigned i = 0; i < 5; ++i) set(i, 2, 4);
    }
};

void test_inline() {
    Byte pool{}, vt_amount{}, vt_list{};
    for (unsigned n : {0u, 1u, 32u, 128u}) {
        Scratch s;
        s.pool = &pool;
        s.allocator = &allocator;
        s.amount_table = &vt_amount;
        s.list_table = &vt_list;
        Result expected, trial;
        std::memset(trial.raw, 0, sizeof(trial.raw));
        GoodsList list;
        list.count = n > 32 ? 32 : n;
        for (unsigned i = 0; i < list.count; ++i) list.items[i] = expected.data[1] + i;
        for (unsigned i : {0u, 2u}) {
            auto* map = expected.raw + i / 2 * 0x50;
            put(map, &pool);
            expected.set(i, n, n);
            expected.set(i + 1, 0, 0);
            std::memset(expected.data[i], int(17 + i), n * 8);
            map[0x48] = Byte(i + 1);
            map[0x28] = Byte(i + 7);
        }
        expected.set(4, list.count, list.count);
        std::memcpy(expected.data[4], list.items, list.count * 8);
        auto make = [&] { return s.inline_orders(trial.raw, expected.raw, expected.raw + 0x50, list); };
        expected.set(3, 1, 1);
        assert(!make() && !s.inlined);
        expected.set(3, 0, 0);
        expected.set(2, 129, 129);
        assert(!make() && !s.inlined);
        expected.set(2, n, n);
        for (auto b : trial.raw) assert(!b);
        assert(make() && s.inlined);
        auto valid = [&] { return equivalent(expected.raw, trial.raw, &s); };
        assert(valid());
        if (!n) continue;
        assert(!equivalent(expected.raw, trial.raw));
        for (auto* v : {&s.amounts[0], &s.amounts[1]}) {
            assert(reinterpret_cast<const Byte*>(v) + 8 == v->data);
            v->data[n * 8 - 1] ^= 1;
            assert(!valid());
            v->data[n * 8 - 1] ^= 1;
            v->fallback = &pool;
            assert(!valid());
            v->fallback = &allocator;
        }
        assert(reinterpret_cast<const Byte*>(&s.goods) + 8 == s.goods.data);
        s.goods.table = &vt_amount;
        assert(!valid());
        s.goods.table = &vt_list;
        assert(valid());
        put(trial.field(4), expected.data[4]);
        assert(!valid());
    }
}

struct Aggregate : Orders {
    Byte entries_data[2][0xe8]{};
    const Byte* inputs[2]{entries_data[0], entries_data[1]};
    unsigned merges{}, appends{}, finishes{};
    bool spare{};

    void init(Byte* v) { put(v, Vector{nullptr, 0, 0, &allocator}); }
    void merge(Byte* map, const Byte* src) {
        unsigned i = merges++ % 2;
        assert(src == inputs[(merges - 1) / 2] + (i ? 0x48 : 0x98));
        if (merges <= 2)
            put(map + 8, Vector{values[i], spare ? 128u : 100u, 100, &allocator});
        else assert(read<const void*>(map + 8) == values[i]);
        mark(map, 64 + i);
    }
    void append(Byte*, int index, const Byte* const* list, int n) {
        assert(!index && n == 2 && list[0] == goods[64] && list[1] == goods[65]);
        ++appends;
    }
    void finish(Byte*, Byte* left, Byte* right) {
        assert(read<const void*>(left + 8) == (merges ? values[0] : nullptr));
        assert(read<const void*>(right + 8) == (merges ? values[1] : nullptr));
        ++finishes;
    }
};

void test_transfer() {
    for (unsigned n : {0u, 2u}) {
        for (unsigned option : {0u, 1u, 2u, 3u}) {
            Aggregate a;
            a.spare = option == 1;
            Scratch s;
            s.pool = &allocator;
            s.allocator = option == 3 ? a.source : &allocator;
            Byte out[0xb8]{};
            const auto first = reinterpret_cast<uintptr_t>(a.inputs);
            const uintptr_t bounds[]{first, first + 8 * n};
            aggregate(a, out, bounds, option == 2 ? nullptr : a.manager, s);
            assert(a.merges == n * 2);
            assert(s.transferred == (option < 2 && (!n || !a.spare)));
            assert(a.finishes == !s.transferred && a.appends == (n && s.transferred));
            if (s.transferred) {
                assert(read<const Byte*>(out) == &allocator && read<const Byte*>(out + 0x50) == &allocator);
                assert(read<const void*>(out + 8) == (n ? a.values[0] : nullptr));
                assert(read<const void*>(out + 0x58) == (n ? a.values[1] : nullptr));
            }
        }
    }
}

void test_equivalence() {
    Result a, b;
    auto equal = [&] { return equivalent(a.raw, b.raw); };
    assert(equal() && !equivalent(a.raw, a.raw));
    for (unsigned i : {1u, 3u}) {
        for (unsigned j = 0; j < 32; ++j) {
            b.data[i][32 + j] = 0xa5;
            assert(equal() == (j >= 2 && j < 8));
            b.data[i][32 + j] = 0;
        }
    }
    for (auto* r : {&a, &b}) {
        put(b.field(0), r->raw + 0x20);
        assert(!equal());
    }
    Scratch s{};
    put(b.field(0), s.amounts[0].data);
    assert(!equivalent(a.raw, b.raw, &s));
    b.set(0, 2, 4);
    for (auto* r : {&a, &b}) r->set(4, 130, 130);
    assert(equal()); // 65 goods with two distinct amounts each
    for (auto* r : {&a, &b}) r->set(4, 2, 4);
    assert(!equivalent(nullptr, b.raw) && !equivalent(a.raw, nullptr));
    for (unsigned i = 0; i < 5; ++i) {
        b.data[i][2 * strides[i]] = 1;
        assert(equal()); // spare bytes can differ
        b.data[i][2 * strides[i]] = 0;
        b.set(i, 1, 4);
        assert(!equal());
        b.set(i, 2, 3);
        assert(!equal());
        b.set(i, 2, 4);
        put(b.field(i) + 16, &b);
        assert(!equal());
        for (auto* obj : {&a, &b}) obj->set(i, limits[i], limits[i]);
        assert(equal());
        auto& last = b.data[i][limits[i] * strides[i] - 1];
        last = 1;
        assert(!equal());
        last = 0;

        // Matching malformed metadata must fail before reading either span.
        for (auto* obj : {&a, &b}) obj->set(i, limits[i] + 1, limits[i] + 1);
        assert(!equal());
        for (auto* obj : {&a, &b}) obj->set(i, 3, 2);
        assert(!equal());
        for (auto* obj : {&a, &b}) obj->set(i, 2, -1);
        assert(!equal());
        for (auto* obj : {&a, &b}) {
            obj->set(i, 2, 4);
            put<const void*>(obj->field(i) + 16, nullptr);
        }
        assert(!equal());
        a.set(i, 2, 4);
        b.set(i, 2, 4);
        put(b.field(i), uintptr_t{});
        assert(!equal());
        put(b.field(i), UINTPTR_MAX - 1);
        assert(!equal());
        b.set(i, 2, 4);
    }
    for (auto base : {0u, 0x50u}) {
        for (auto offset : {0u, 7u, 0x20u, 0x2fu, 0x48u, 0x4bu}) {
            b.raw[base + offset] = 1;
            assert(!equal());
            b.raw[base + offset] = 0;
        }
    }
    put(b.field(0), a.data[2] + 16);
    assert(!equal()); // only spare capacity overlaps
    put(b.field(0), a.data[2] + 32);
    assert(equal()); // touching spans
    put(b.field(0), b.data[4]);
    assert(!equal()); // internal alias
    for (unsigned i = 0; i < 5; ++i) {
        a.set(i, 0, 0);
        b.set(i, 0, 0);
    }
    assert(equal());
    for (auto* r : {&a, &b}) {
        put(r->field(0), r->raw + 0x20);
        assert(!equal());
        r->set(0, 0, 0);
    }
    alignas(16) Byte trial[0xc0]{};
    std::memcpy(trial, b.raw, sizeof(b.raw));
    assert(equivalent(a.raw, trial, &s, sizeof(trial)));
    assert(!equivalent(a.raw, trial, &s, sizeof(b.raw) - 1));
    put(trial + fields[0], trial + sizeof(b.raw));
    assert(!equivalent(a.raw, trial, &s, sizeof(trial)));
}
} // namespace

int main() {
    test_gate();
    test_list();
    test_overlap();
    test_constructor_fallbacks();
    test_copy_failure();
    test_supplied_inline();
    test_equivalence();
    test_inline();
    test_transfer();
    std::thread workers[4];
    for (auto& worker : workers)
        worker = std::thread([] {
            for (int i = 0; i < 128; ++i) test_construction();
        });
    for (auto& worker : workers) worker.join();
    std::puts("PASS evaluation goods gates, masks, construction order, owner lifetime and independent results");
}
