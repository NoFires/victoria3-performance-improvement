#pragma once

#include "scope_group.hpp"

namespace v3::scope_type {
// Only the three verified logical predicates are replaced in fast mode.
// A caller need not have passed through a parent scope check.
struct Operands {
    const Byte* data{};
    int32_t count{};

    Byte* at(int32_t index) const noexcept {
        return field<Byte*>(data, static_cast<size_t>(index) * sizeof(Byte*));
    }
};

inline Operands operands(const Byte* base, const Byte* parent, const Byte* context) noexcept {
    if (!parent || !context || flag(base + 0x5c9d578)) return {};
    const auto* data = field<const Byte*>(parent, 0x28);
    const auto count = field<int32_t>(parent, 0x34);
    const auto address = reinterpret_cast<uintptr_t>(data);
    if (!data || count <= 0 || (address & 7) ||
        static_cast<uintptr_t>(count) > (UINTPTR_MAX - address) / sizeof(Byte*)) return {};
    return {data, count};
}

// A top-level logical predicate can be called directly. Only a verified
// child of that predicate can lend its object check to its own first item.
template<class TLS, class Record, class Original, class Identify>
struct Chain {
    const Catalogue& rules;
    const Byte* base;
    Byte* context;
    TLS tls;
    Record record;
    Original original;
    Identify identify;

    [[gnu::always_inline]] inline Byte visit(Byte* child) const {
        Chosen q;
        if (!eligible(rules, base, child, context, 0, tls, q))
            return original(child, context, Byte{0});
        const auto op = identify(base, q.callback);
        if (op == Logic::other || q.code || !q.kind) return q.callback(child, context);
        return group(child, q, op);
    }

    // Recurse only through a contiguous sequence of verified first items.
    // A sibling is always read after the previous callback, then fully
    // revalidated, even for identical list entries, contexts and IDs.
    Byte group(Byte* parent, const Chosen& q, Logic op) const {
        First head;
        Chosen next;
        if (!first_in_group(rules, base, q, parent, context, op, head, next))
            return q.callback(parent, context);
        record();
        const auto inner = identify(base, next.callback);
        const auto value = (inner == Logic::other || next.code)
            ? next.callback(head.child, context) : group(head.child, next, inner);
        if (bool(value) == (op != Logic::all)) return Byte(op == Logic::any);
        for (int32_t i = 1; i < head.count; ++i) {
            auto* child = field<Byte*>(head.list, size_t(i) * sizeof(Byte*));
            if (bool(visit(child)) == (op != Logic::all)) return Byte(op == Logic::any);
        }
        return Byte(op != Logic::any);
    }
};

template<Logic op, class TLS, class Record, class Original, class Identify>
inline Byte run_chain(const Catalogue& rules, const Byte* base, Byte* parent,
                      Byte* context, TLS tls, Record record, Original original,
                      Invoke original_group, Identify identify) {
    static_assert(op == Logic::all || op == Logic::any || op == Logic::none);
    const auto list = operands(base, parent, context);
    if (!list.data) return original_group(parent, context);
    const Chain<TLS, Record, Original, Identify> chain{
        rules, base, context, tls, record, original, identify};
    for (int32_t i = 0; i < list.count; ++i)
        if (bool(chain.visit(list.at(i))) == (op != Logic::all)) return Byte(op == Logic::any);
    return Byte(op != Logic::any);
}

// Track the *original* operator in check mode. Check membership before
// executing each child, since the child can rewrite the next entry.
struct Walk {
    Operands list;
    const Byte* context;
    Logic op;
    int32_t visits{};
    bool stopped{}, bad{};

    void before(const Byte* child, const Byte* ctx, Byte quiet, uintptr_t site) noexcept {
        const auto expected = op == Logic::all ? 0x35bd38eu :
                              op == Logic::any ? 0x35c957eu : 0x35c99beu;
        if (stopped || visits >= list.count || context != ctx || quiet ||
            site != expected || child != list.at(visits)) bad = true;
        else ++visits;
    }
    void after(Byte value) noexcept { stopped = bool(value) == (op != Logic::all); }
    bool complete(Byte result) const noexcept {
        return !bad && visits && (stopped || visits == list.count) &&
               result == Byte(stopped == (op == Logic::any));
    }
};
} // namespace v3::scope_type
