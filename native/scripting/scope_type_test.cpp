#include "scope_type.hpp"
#include "scope_operators.hpp"

#include <cassert>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <memory>
#include <thread>

namespace {
using namespace v3::scope_type;

Mask native_mask(unsigned type) {
    assert(type <= 128);
    Mask m{};
    if (type) {
        const uint64_t bit = uint64_t{1} << ((type - 1) % 64);
        if (type <= 64) m.lo = bit;
        else m.hi = bit;
    }
    return m;
}

bool reference(Mask allowed, Mask actual) {
    if (!allowed.lo && !allowed.hi) return true;
    return (allowed.lo & actual.lo) != 0 || (allowed.hi & actual.hi) != 0;
}

template<class T>
void set(Byte* p, unsigned offset, T value) {
    std::memcpy(p + offset, &value, sizeof value);
}

void verify_table(const Catalogue& rules, const Byte* base, const Byte* method, unsigned worker) {
    for (unsigned actual = worker; actual <= 128; actual += 4) {
        const auto m = native_mask(actual);
        for (unsigned wanted = 0; wanted <= 128; ++wanted)
            assert(native_mask(wanted).contains(actual) == reference(native_mask(wanted), m));
        unsigned index = 0;
        for (const auto& g : contract::getters) {
            const auto* vt = method + 256 * index++;
            const auto expected = reference(native_mask(g.kind), m) ? g.kind : Catalogue::unknown;
            assert(rules.declaration(base, vt, actual) == expected);
        }
        unsigned code = Catalogue::custom;
        for (const auto& c : contract::constructors) {
            const auto* vt = method + 256 * index++;
            const Mask allowed{c.lo, c.hi};
            const auto expected = reference(allowed, m) ?
                                  (allowed.empty() ? 0u : code) : Catalogue::unknown;
            assert(rules.declaration(base, vt, actual) == expected);
            ++code;
        }
    }
}

void test_rules(Catalogue& rules, Byte* base, Byte* methods) {
    assert(!rules.init(nullptr));
    assert(rules.init(base));
    for (auto rva : {0xcb18f0, 0x693f50}) {
        unsigned index = 0;
        for (const auto& g : contract::getters) {
            auto* vt = methods + 256 * index++;
            set(vt, 0x80, base + rva);
            set(vt, 0x50, base + 0x693ef0);
            set(vt, 0x48, base + g.rva + 1);
            assert(rules.declaration(base, vt, g.kind) == Catalogue::unknown);
            set(vt, 0x48, base + g.rva);
        }
        for (const auto& c : contract::constructors) {
            auto* vt = methods + 256 * index++;
            set(vt, 0x80, base + rva);
            set(vt, 0x50, base + c.rva + 1);
            for (unsigned k = 0; k <= 128; ++k)
                assert(rules.declaration(base, vt, k) == Catalogue::unknown);
            set(vt, 0x50, base + c.rva);
        }
        std::thread workers[4];
        for (unsigned i = 0; i < 4; ++i)
            workers[i] = std::thread(verify_table, std::cref(rules), base, methods, i);
        for (auto& worker : workers) worker.join();
    }
    assert(rules.declaration(base, nullptr, 0) == Catalogue::unknown);
    assert(rules.declaration(base, methods - 8, 0) == Catalogue::unknown);
    assert(rules.declaration(base, methods + 1, 0) == Catalogue::unknown);
    assert(rules.declaration(base, methods + 0x3f6470, 0) == Catalogue::unknown);
    assert(rules.declaration(base, methods, 129) == Catalogue::unknown);
}

unsigned callbacks;
Byte* want_trigger;
Byte* want_context;
unsigned char callback(Byte* a, Byte* b) {
    assert(a == want_trigger && b == want_context);
    ++callbacks;
    // The real result is an unsigned byte, not a normalized bool.
    return 0x93;
}

// Model an opaque parent predicate that changes a live object while
// retaining the same context, scope pointer, reference and generation.
std::function<void()> inside_parent;
unsigned char parent_callback(Byte* trigger, Byte* context) {
    assert(trigger == want_trigger && context == want_context);
    inside_parent();
    return 0xa7;
}

template<class TlsReader, class Record, class Original>
[[gnu::always_inline]] inline unsigned char evaluate(const Catalogue& table, const Byte* base,
                  Byte* trigger, Byte* context, unsigned char quiet, TlsReader&& tls_reader,
                  Record&& record, Original original) {
    Chosen chosen;
    if (!eligible(table, base, trigger, context, quiet, tls_reader, chosen))
        return original(trigger, context, quiet);
    record();
    return chosen.callback(trigger, context);
}

void test_dispatch(const Catalogue& rules, Byte* base, Byte* methods) {
    Byte trigger[128]{}, context[16]{}, scope[16]{}, tls[80]{};
    Byte registry[129 * 80]{}, pool[64]{}, rows[32]{}, object[48]{}, vt[16]{};
    constexpr uint32_t id = 0x7e000001;
    const Byte* block = tls;
    set(trigger, 0, methods);
    set(context, 0, scope);
    set(methods, 0x48, base + 0x681ee0);
    set(methods, 0x50, base + 0x693ef0);
    set(methods, 0x80, base + 0x693f50);
    set(methods, 0xc0, callback);
    set(base, 0x5d2e028, registry);
    set(base, 0x5d2d450, int32_t{-1});
    set(tls, 0x40, int32_t{0});
    set(scope, 8, id);
    set(pool, 0x20, rows);
    set(pool, 0x2c, uint32_t{2});
    set(rows, 20, id & 0xff000000u);
    set(rows, 24, object);
    set(vt, 8, base + 0x728600);
    base[0x5467a20] = 1;
    base[0x5c9d578] = base[0x5cac120] = base[0x5cac0c8] = 0;

    auto run = [&](bool expected, unsigned char quiet = 0) {
        unsigned old = 0, hits = 0;
        callbacks = 0;
        want_trigger = trigger;
        want_context = context;
        auto read_tls = [&] { return block; };
        Chosen proof;
        assert(eligible(rules, base, trigger, context, quiet, read_tls, proof) == expected);
        if (expected)
            assert(proof.methods == methods && proof.scope == scope &&
                   proof.callback == callback && proof.kind == field<uint16_t>(scope) &&
                   proof.code == rules.declaration(base, methods, proof.kind, trigger));
        auto original = [&](Byte* a, Byte* b, unsigned char q) {
            assert(a == trigger && b == context && q == quiet);
            ++old;
            return Byte{0x47};
        };
        auto value = evaluate(rules, base, trigger, context, quiet, read_tls, [&] { ++hits; }, original);
        assert(value == (expected ? 0x93 : 0x47));
        assert(old == !expected && hits == expected && callbacks == expected);
    };

    run(true);
    run(false, 1);
    set(methods, 0xc0, Invoke{});
    run(false);
    set(methods, 0xc0, callback);
    for (auto rva : {0x5c9d578, 0x5cac120, 0x5cac0c8, 0x5467a20}) {
        base[rva] ^= 1;
        run(false);
        base[rva] ^= 1;
        run(true);
    }
    set(context, 0, static_cast<Byte*>(nullptr));
    run(false);
    set(context, 0, scope);
    set(methods, 0x80, base + 0x693f51);
    run(false);
    set(methods, 0x80, base + 0xcb18f0);
    set(methods, 0x50, base + 0x35c7910); // dynamic mask
    run(false);
    set(methods, 0x50, base + 0x693ef0);
    set(methods, 0x48, base + 0x17c0b00); // requires type 5
    run(false);
    set(methods, 0x48, base + 0x681ee0);
    for (unsigned k = 1; k <= UINT16_MAX; ++k) {
        if (k <= 128 && rules.types[k].validator) continue;
        set(scope, 0, static_cast<uint16_t>(k));
        run(false);
    }

    for (const auto& r : contract::references) {
        set(scope, 0, static_cast<uint16_t>(r.kind));
        const unsigned offset = r.kind * 80 + 16;
        set(registry, offset, base + r.validator);
        set(base, r.database, pool);
        Byte* self = object + r.adjustment;
        set(self, 0, vt);
        set(self, 8, uint32_t{0});
        run(true);

        auto* parent_methods = base + 0x46ba990;
        Byte parent[128]{};
        set(parent, 0, parent_methods);
        set(parent_methods, 0x80, base + 0x693f50);
        set(parent_methods, 0x50, base + 0x693ef0);
        set(parent_methods, 0x48, base + 0x681ee0);
        set(parent_methods, 0xc0, parent_callback);
        want_trigger = parent;
        unsigned parents = 0;
        inside_parent = [&] {
            ++parents;
            set(self, 8, UINT32_MAX);
            run(false);
            set(self, 8, uint32_t{0});
            set(registry, offset, base + r.validator + 1);
            run(false);
            set(registry, offset, base + r.validator);
            run(true);
        };
        const auto result = evaluate(rules, base, parent, context, 0, [&] { return block; },
                                     [] {}, [](Byte*, Byte*, Byte) -> Byte { return 0; });
        assert(result == 0xa7 && parents == 1);
        inside_parent = {};

        set(methods, 0x48, base + 0x17c0b00);
        run(r.kind == 5);
        set(methods, 0x48, base + 0x681ee0);
        block = nullptr;
        run(false);
        block = tls;
        set(tls, 0x40, int32_t{-2});
        run(false);
        set(tls, 0x40, int32_t{-1});
        run(true);
        set(base, 0x5d2e028, static_cast<Byte*>(nullptr));
        run(false);
        set(base, 0x5d2e028, registry);
        set(registry, offset, base + r.validator + 1);
        run(false);
        set(registry, offset, base + r.validator);
        set(base, r.database, static_cast<Byte*>(nullptr));
        run(false);
        set(base, r.database, pool);
        set(pool, 0x2c, uint32_t{1});
        run(false);
        set(pool, 0x2c, uint32_t{2});
        set(pool, 0x20, static_cast<Byte*>(nullptr));
        run(false);
        set(pool, 0x20, rows);
        set(scope, 8, id ^ 0x80000000u);
        run(false);
        set(scope, 8, uint32_t{0xffffffff});
        run(false);
        set(scope, 8, id);
        set(rows, 24, static_cast<Byte*>(nullptr));
        run(false);
        set(rows, 24, object);
        set(self, 0, static_cast<Byte*>(nullptr));
        run(false);
        set(self, 0, vt);
        set(vt, 8, base + 0x728601);
        run(false);
        set(vt, 8, base + 0x728600);
        set(self, 8, uint32_t{0xffffffff});
        run(false);
        set(self, 8, uint32_t{0xfffffffe});
        run(true);
    }

    // The list, the first child, its method table and the helper slot
    // can each change independently while the parent address stays fixed.
    methods = base + 0x4aa9e78;
    set(trigger, 0, methods);
    set(methods, 0x50, base + 0x35c7910);
    set(methods, 0x80, base + 0x693f50);
    set(methods, 0xc0, callback);
    set(scope, 0, uint16_t{0});
    assert(rules.declaration(base, methods, 0) == Catalogue::unknown);
    run(true); // zero count, no list
    set(trigger, 0x7c, int32_t{-1});
    run(false);
    set(trigger, 0x7c, int32_t{2});
    run(false);
    Byte first[8]{}, second[8]{};
    const Byte* list[2]{nullptr, second};
    set(trigger, 0x70, list);
    run(false);
    list[0] = first;
    run(false);
    auto* child = base + 0x4929bd8;
    set(first, 0, child + 1);
    run(false);
    set(first, 0, child);
    set(child, 0x30, static_cast<Byte*>(nullptr));
    run(false);
    set(child, 0x30, base + 0x35c7910); // do not recurse
    run(false);
    set(child, 0x30, base + 0x17f2770);
    run(true);
    list[0] = second;
    run(false);
    list[0] = first;
    run(true);
    set(methods, 0x50, base + 0x35c7911);
    run(false);
    set(methods, 0x50, base + 0x35c7910);
    set(methods, 0x80, base + 0x693f51);
    run(false);
    set(methods, 0x80, base + 0x693f50);
    run(true);

    unsigned code = Catalogue::custom;
    for (const auto& c : contract::constructors) {
        const Mask allowed{c.lo, c.hi};
        set(child, 0x30, base + c.rva);
        for (unsigned k = 0; k <= 128; ++k) {
            const auto expected = reference(allowed, native_mask(k)) ?
                                  (allowed.empty() ? 0u : code) : Catalogue::unknown;
            assert(rules.declaration(base, methods, k, trigger) == expected);
        }
        set(child, 0x30, base + c.rva + 1); // same lookup bucket
        for (unsigned k = 0; k <= 128; ++k)
            assert(rules.declaration(base, methods, k, trigger) == Catalogue::unknown);
        ++code;
    }

    set(child, 0x30, base + 0x29b5e90);
    run(false); // typed mask, empty current scope
    for (const auto& r : contract::references) {
        if (r.kind != 5) continue;
        set(scope, 0, uint16_t{5});
        set(base, r.database, pool);
        set(object, r.adjustment, vt);
        set(object, r.adjustment + 8, uint32_t{0});
        run(true);
        set(child, 0x30, base + 0x29a9ae0);
        run(false);
        set(child, 0x30, base + 0x29b5e90);
        set(scope, 8, id ^ 0x80000000u);
        run(false);
        set(scope, 8, id);
        run(true);
    }
}

void test_logical_groups(const Catalogue& rules, Byte* base) {
    Byte parent[128]{}, context[16]{}, scope[16]{}, children[6][128]{};
    auto* methods = base + 0x46ba990;
    Byte* list[6]{};
    auto* vt = base + 0x46b50a8;
    set(context, 0, scope);
    set(scope, 0, uint16_t{5});
    set(scope, 8, uint32_t{0x7e000001});
    set(vt, 0x48, base + 0x681ee0);
    set(vt, 0x50, base + 0x693ef0);
    set(vt, 0x80, base + 0x693f50);
    set(vt, 0xc0, callback);
    for (unsigned i = 0; i < 6; ++i) {
        set(children[i], 0, vt);
        list[i] = children[i];
    }
    set(parent, 0x28, list);
    set(parent, 0, methods);
    Chosen q{reinterpret_cast<Invoke>(base + 0x35bd350), methods, scope, 5, 0, 0x7e000001};
    assert(logic(base, callback) == Logic::other);
    assert(logic(base, q.callback) == Logic::all);
    assert(logic(base, reinterpret_cast<Invoke>(base + 0x35c9540)) == Logic::any);
    assert(logic(base, reinterpret_cast<Invoke>(base + 0x35c9980)) == Logic::none);

    First start;
    Chosen proof;
    auto ready = [&] {
        return first_in_group(rules, base, q, parent, context, logic(base, q.callback), start, proof);
    };
    assert(!ready());
    set(parent, 0x34, int32_t{-1});
    assert(!ready());
    set(parent, 0x34, int32_t{1});
    const auto all = q.callback;
    q.callback = callback;
    assert(!ready());
    q.callback = all;
    list[0] = nullptr;
    assert(!ready());
    list[0] = parent;
    assert(!ready());
    list[0] = children[0];
    assert(ready());
    set(vt, 0xc0, Invoke{});
    assert(!ready());
    set(vt, 0xc0, callback);
    for (auto pos : {0x5c9d578, 0x5cac120, 0x5cac0c8, 0x5467a20}) {
        base[pos] ^= 1;
        assert(!ready());
        base[pos] ^= 1;
    }
    set(vt, 0x80, base + 0x693f51);
    assert(!ready());
    set(vt, 0x80, base + 0x693f50);
    set(scope, 8, uint32_t{1});
    assert(!ready());
    set(scope, 8, q.reference);
    set(scope, 0, uint16_t{8});
    assert(!ready());
    set(scope, 0, uint16_t{5});
    assert(ready() && proof.scope == q.scope && proof.reference == q.reference);
}

// Record each actually executed child. A replay after partial success
// would cause either the visit count or the observed order to differ.
struct Visits {
    Byte* seen[8]{};
    int count{};
    Byte** replace{};
    Byte* target{};
    Byte* multiplayer{};
    unsigned groups{};
};
thread_local Visits visits;
Byte visit_child(Byte* t, Byte*) {
    assert(visits.count < 8);
    visits.seen[visits.count++] = t;
    if (visits.replace) *visits.replace = visits.target;
    if (visits.multiplayer) *visits.multiplayer = 1;
    return t[8];
}
Byte group_fallback(Byte*, Byte*) {
    ++visits.groups;
    return 0x73;
}

template<Logic op>
void test_operator(const Catalogue& rules, Byte* base) {
    Byte parent[64]{}, children[6][32]{}, context[16]{}, scope[16]{};
    Byte* list[6]{};
    auto* vt = base + 0x46ba990;
    set(vt, 0x48, base + 0x681ee0);
    set(vt, 0x50, base + 0x693ef0);
    set(vt, 0x80, base + 0x693f50);
    set(vt, 0xc0, visit_child);
    set(parent, 0x28, list);
    set(context, 0, scope);
    for (unsigned i = 0; i < 6; ++i) {
        set(children[i], 0, vt);
        list[i] = children[i];
    }
    const auto site = op == Logic::all ? 0x35bd38eu :
                      op == Logic::any ? 0x35c957eu : 0x35c99beu;
    unsigned hits, original;
    auto run = [&] {
        hits = original = 0;
        auto slow = [&](Byte* child, Byte* ctx, Byte quiet) {
            assert(quiet == 0 && ctx == context);
            ++original;
            return visit_child(child, ctx);
        };
        return run_chain<op>(rules, base, parent, context,
                             []() -> const Byte* { return nullptr; },
                             [&] { ++hits; }, slow, group_fallback, logic);
    };
    for (int n = 1; n <= 6; ++n) {
        set(parent, 0x34, n);
        for (int bits = 0; bits < (1 << n); ++bits) {
            for (int i = 0; i < n; ++i)
                children[i][8] = (bits >> i) & 1 ? Byte{0x93} : 0;
            visits = {};
            const auto expected = op == Logic::all ? bits == (1 << n) - 1 :
                                  op == Logic::any ? bits != 0 : bits == 0;
            assert(run() == expected && !original && !visits.groups);
            int count = 1;
            while (count < n && bool(children[count - 1][8]) == (op == Logic::all)) ++count;
            assert(visits.count == count && !hits);
            Walk proof{operands(base, parent, context), context, op};
            for (int i = 0; i < count; ++i) {
                assert(visits.seen[i] == children[i]);
                proof.before(visits.seen[i], context, 0, site);
                proof.after(visits.seen[i][8]);
            }
            assert(proof.complete(expected) && !proof.complete(!expected));
            proof.before(children[0], context, 0, site);
            assert(!proof.complete(expected));
        }
    }
    for (int n : {-1, 0, 1}) {
        visits = {};
        set(parent, 0x34, n);
        if (n == 1) set(parent, 0x28, static_cast<Byte**>(nullptr));
        assert(run() == 0x73 && visits.groups == 1 && !hits && !original && !visits.count);
    }
    set(parent, 0x28, list);
    set(parent, 0x34, 2);
    children[0][8] = op == Logic::all ? 0x93 : 0;
    visits = {};
    visits.replace = list + 1;
    visits.target = children[3];
    visits.multiplayer = base + 0x5c9d578;
    run();
    assert(!hits && original == 1 && !visits.groups && visits.count == 2 &&
           visits.seen[0] == children[0] && visits.seen[1] == children[3]);
    visits = {};
    assert(run() == 0x73 && visits.groups == 1 && !visits.count && !hits && !original);
    base[0x5c9d578] = 0;
    visits = {};
    list[1] = list[0];
    run();
    assert(!hits && visits.count == 2 && !original);
    visits = {};
    set(children[0], 0, static_cast<Byte*>(nullptr));
    list[1] = children[2];
    run();
    assert(!hits && original == 1 && visits.count == 2 && !visits.groups);
    Walk wrong{operands(base, parent, context), context, op};
    wrong.before(list[0], context, 0, site + 1);
    assert(wrong.bad);
    for (unsigned i = 0; i != 3; ++i) {
        Walk bad{operands(base, parent, context), context, op};
        bad.before(list[i == 0], i == 1 ? scope : context, i == 2, site);
        assert(bad.bad);
    }

    // An unknown first child can enter another logical predicate. The inner
    // result must resume the outer walk and its edits to the next slot must
    // be observed exactly once, including when a group short-circuits.
    Byte nested[64]{};
    Byte* inner[] = {children[1], children[2]};
    set(nested, 0x28, inner);
    set(nested, 0x34, 2);
    list[0] = nested;
    list[1] = children[4];
    children[1][8] = op == Logic::all ? 0x93 : 0;
    children[2][8] = 0;
    children[3][8] = op == Logic::all ? 0 : 0x93;
    visits = {};
    visits.replace = list + 1;
    visits.target = children[3];
    auto tls = []() -> const Byte* { return nullptr; };
    auto record = [&] { ++hits; };
    auto enter = [&](Byte* child, Byte* ctx, Byte quiet) {
        assert(child == nested && ctx == context && quiet == 0);
        ++original;
        auto fallback = [](Byte*, Byte*, Byte) -> Byte { assert(false); return 0; };
        return run_chain<Logic::any>(rules, base, child, ctx, tls, record, fallback, group_fallback, logic);
    };
    hits = original = 0;
    const Byte result = run_chain<op>(rules, base, parent, context, tls, record, enter, group_fallback, logic);
    const int last = op == Logic::all ? 1 : 2;
    assert(result == Byte(op == Logic::any) && original == 1 && !visits.groups);
    assert(visits.count == last + 1 && !hits);
    assert(visits.seen[0] == children[1] && visits.seen[last] == children[3]);
    if (last == 2) assert(visits.seen[1] == children[2]);
    visits = {};
}

void test_chains(const Catalogue& rules, Byte* base) {
    Byte context[16]{}, scope[16]{}, tls[80]{}, registry[129 * 80]{};
    Byte pool[64]{}, rows[32]{}, object[48]{}, vt[16]{};
    constexpr auto ref = contract::references[0];
    static_assert(ref.kind == 5);
    constexpr uint32_t id = 0x7e000001;
    auto* self = object + ref.adjustment;
    set(context, 0, scope);
    set(scope, 0, uint16_t{5});
    set(scope, 8, id);
    set(base, 0x5d2e028, registry);
    set(base, 0x5d2d450, int32_t{-1});
    set(registry, ref.kind * 80 + 16, base + ref.validator);
    set(base, ref.database, pool);
    set(pool, 0x20, rows);
    set(pool, 0x2c, uint32_t{2});
    set(rows, 20, id & 0xff000000u);
    set(rows, 24, object);
    set(self, 0, vt);
    set(vt, 8, base + 0x728600);
    base[0x5467a20] = 1;
    base[0x5c9d578] = base[0x5cac120] = base[0x5cac0c8] = 0;

    Byte root[64]{}, outer[64]{}, inner[64]{}, leaf[5][64]{};
    Byte* top[] = {outer, leaf[3]};
    Byte* middle[] = {inner, leaf[2]};
    Byte* bottom[] = {leaf[0], leaf[1]};
    auto prepare_list = [](Byte* group, Byte** elements) {
        set(group, 0x28, elements);
        set(group, 0x34, int32_t{2});
    };
    prepare_list(root, top);
    prepare_list(outer, middle);
    prepare_list(inner, bottom);
    auto methods = [&](unsigned i, Invoke fn) {
        auto* m = base + 0x46ba990 + 256 * i;
        set(m, 0x48, base + 0x681ee0);
        set(m, 0x50, base + 0x693ef0);
        set(m, 0x80, base + 0x693f50);
        set(m, 0xc0, fn);
        return m;
    };
    set(outer, 0, methods(0, group_fallback));
    set(inner, 0, methods(1, callback));
    auto* ordinary = methods(2, visit_child);
    for (auto& node : leaf) set(node, 0, ordinary);
    auto identify = [](const Byte*, Invoke fn) {
        if (fn == group_fallback) return Logic::any;
        if (fn == callback) return Logic::none;
        return Logic::other;
    };
    unsigned hits, checks, slow;
    auto run = [&] {
        hits = checks = slow = callbacks = 0;
        want_trigger = inner;
        want_context = context;
        auto read = [&]() -> const Byte* { ++checks; return tls; };
        auto native = [&](Byte* t, Byte* ctx, Byte quiet) {
            assert(ctx == context && quiet == 0);
            ++slow;
            return visit_child(t, ctx);
        };
        return run_chain<Logic::all>(rules, base, root, context, read,
                                    [&] { ++hits; }, native, group_fallback, identify);
    };

    // AND(OR(NOR(A, B), C), D). Entry has no reusable proof. Both
    // inner groups and A share a single validation, even for AL = 0x93.
    for (int bits = 0; bits < 16; ++bits) {
        visits = {};
        for (unsigned i = 0; i < 4; ++i) leaf[i][8] = bits & (1 << i) ? 0x93 : 0;
        const bool any = !(bits & 3) || (bits & 4);
        assert(run() == Byte(any && (bits & 8)));
        assert(hits == 2 && !callbacks && !slow && !visits.groups);
        int n = 0;
        assert(visits.seen[n++] == leaf[0]);
        if (!(bits & 1)) assert(visits.seen[n++] == leaf[1]);
        if (bits & 3) assert(visits.seen[n++] == leaf[2]);
        if (any) assert(visits.seen[n++] == leaf[3]);
        assert(visits.count == n && checks == unsigned(n));
    }

    // An unprovable first child delegates the untouched inner group
    // once. Neither the parent nor the failed child can be replayed.
    visits = {};
    set(leaf[0], 0, static_cast<Byte*>(nullptr));
    assert(run() == 1 && callbacks == 1 && hits == 1 && !slow);
    assert(visits.count == 1 && visits.seen[0] == leaf[3]);
    set(leaf[0], 0, ordinary);

    // A rewrites B and invalidates only the live sentinel. Retain the
    // same scope, type and reference throughout the return to D.
    auto mutate = +[](Byte* t, Byte* ctx) -> Byte {
        set(field<Byte*>(t, 16), 8, UINT32_MAX);
        return visit_child(t, ctx);
    };
    set(leaf[0], 0, methods(3, mutate));
    set(leaf[0], 16, self);
    leaf[0][8] = 0;
    visits = {};
    visits.replace = bottom + 1;
    visits.target = leaf[4];
    assert(run() == 1 && hits == 2 && slow == 2 && !callbacks && !visits.groups);
    assert(visits.count == 3 && visits.seen[0] == leaf[0] &&
           visits.seen[1] == leaf[4] && visits.seen[2] == leaf[3]);
    set(self, 8, uint32_t{0});
    set(leaf[0], 0, ordinary);
    bottom[1] = leaf[1];
    leaf[1][8] = 0;

    visits = {};
    visits.multiplayer = base + 0x5c9d578;
    assert(run() == 1 && hits == 2 && slow == 2 && visits.count == 3 && !visits.groups);
    visits = {};
    assert(run() == 0x73 && !hits && !checks && !slow && visits.groups == 1);
    base[0x5c9d578] = 0;
    visits = {};
}

void test_observations() {
    using O = Observation;
    O proof;
    assert(!proof.complete(0));
    proof.observe(O::flags, true);
    proof.observe(O::type, true);
    assert(proof.complete(0) && !proof.complete(5));
    proof.observe(O::validity, true);
    assert(!proof.complete(0) && proof.complete(5));
    proof.observe(O::validity, true);
    assert(!proof.complete(5));
    O wrong;
    wrong.observe(O::type, true);
    wrong.observe(O::flags, true);
    assert(!wrong.complete(0));
    O failed;
    failed.observe(O::flags, true);
    failed.observe(O::type, false);
    failed.observe(O::type, true);
    assert(!failed.complete(0));

    std::atomic<Hit> hit{Hit::idle};
    capture(hit);
    assert(hit.load() == Hit::idle);
    hit.store(Hit::armed);
    std::thread workers[4];
    for (auto& worker : workers) worker = std::thread([&] { capture(hit); });
    for (auto& worker : workers) worker.join();
    assert(hit.exchange(Hit::closed) == Hit::seen);
    capture(hit);
    assert(hit.load() == Hit::closed);
}

void test_gates() {
    assert(parse(nullptr, 0) == Mode::off);
    assert(parse(L"fast", 4) == Mode::fast);
    assert(parse(L"check", 5) == Mode::check);
    assert(parse(L"Fast", 4) == Mode::invalid);
    assert(parse(L"check ", 6) == Mode::invalid);
    assert(parse(L"ch", 2) == Mode::invalid);
    assert(parse(nullptr, 5) == Mode::invalid);
}

void test_window() {
    Window w;
    Byte table_a{}, table_b{};
    const Chosen initial{nullptr, &table_a, &table_a, 1, 0, 5};
    auto other = initial;
    assert(other == initial);
    other.methods = &table_b;
    assert(other != initial);
    other = initial;
    ++other.code;
    assert(other != initial);
    for (auto* invalid : {L"", L"0,2880", L"024,2904", L"24", L"24,2904 ", L"24,+2904",
                          L"24,02904", L"24,2904,0", L"25,2905", L"24,48", L"48,24", L"24,1464",
                          L"24,2147483648", L"9999999999999999,1464"})
        assert(!read_window(invalid, w));
    assert(!read_window(nullptr, w));
    for (auto* input : {L"24,2904", L"61412688,61415568"}) {
        assert(read_window(input, w));
        std::atomic<Hit> hit{Hit::idle};
        w.visit_entry(w.start - 12);
        w.update_fast(hit, 0);
        assert(hit.load() == Hit::idle);
        assert(!w.ticks && !w.invalid);
        for (int h = w.start; h < w.end; h += 6) {
            const auto before = w.ticks;
            w.visit_entry(h - 6);
            w.update_fast(hit, before);
            if (!before) capture(hit);
            assert(hit.load() == Hit::seen);
        }
        assert(w.entry_start == w.start - 6 && !w.entry_stop);
        assert(!w.closed && w.ticks == (w.end - w.start) / 6);
        w.visit_entry(w.end - 6);
        w.update_fast(hit, w.ticks);
        assert(w.applied && hit.load() == Hit::closed);
        assert(w.closed && w.entry_stop == w.end - 6);
        w.visit_entry(w.end);
        assert(w.closed && !w.invalid && w.ticks == (w.end - w.start) / 6);
    }
    for (int h : {18, 24, 36, 2904}) {
        assert(read_window(L"24,2904", w));
        std::atomic<Hit> hit{Hit::idle};
        w.visit_entry(18);
        w.update_fast(hit, 0);
        assert(hit.load() == Hit::armed);
        capture(hit);
        w.visit_entry(h - 6);
        w.update_fast(hit, 1);
        capture(hit);
        assert(hit.load() == Hit::closed && !w.applied);
        assert(w.invalid && !w.closed);
    }
    assert(read_window(L"24,2904", w));
    w.visit_entry(24);
    assert(w.invalid && !w.closed);
    for (Hit state : {Hit::idle, Hit::armed, Hit::seen}) {
        std::atomic<Hit> hit{state};
        w.update_fast(hit, 0);
        assert(hit.load() == Hit::closed && !w.applied);
    }
}
} // namespace

int main() {
    Catalogue rules;
    // Reserve address space for image-relative fields, touching only the
    // same small set of pages as the native path.
    auto image = std::make_unique_for_overwrite<Byte[]>(0x6000000);
    auto* methods = image.get() + 0x46b50a8;
    test_rules(rules, image.get(), methods);
    test_dispatch(rules, image.get(), methods);
    test_logical_groups(rules, image.get());
    test_operator<Logic::all>(rules, image.get());
    test_operator<Logic::any>(rules, image.get());
    test_operator<Logic::none>(rules, image.get());
    test_chains(rules, image.get());
    test_observations();
    test_gates();
    test_window();
    std::puts("scope_type_test: masks, references, fallback, dispatch and timing checks passed");
}
