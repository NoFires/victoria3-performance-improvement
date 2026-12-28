#pragma once

#include "scope_policy.hpp"

namespace v3::scope_type {
// Only these three fully verified predicates enter the first child without
// doing anything else. In particular, empty/non-empty masks say nothing
// about a predicate's side effects.
enum class Logic : unsigned char { other, all, any, none };
inline Logic logic(const Byte* base, Invoke callback) noexcept {
    const auto fn = reinterpret_cast<const Byte*>(callback);
    if (fn == base + 0x35bd350) return Logic::all;
    if (fn == base + 0x35c9540) return Logic::any;
    if (fn == base + 0x35c9980) return Logic::none;
    return Logic::other;
}

struct First {
    const Byte* list{};
    int32_t count{};
    Byte* child{};
};

// Must run immediately after the parent's live validation. No call into
// the game, hook or user code may separate the two sets of preconditions.
inline bool first_in_group(const Catalogue& table, const Byte* base, const Chosen& q,
                           Byte* parent, Byte* context, Logic op, First& out,
                           Chosen& proof) noexcept {
    if (!q.kind || q.code || op == Logic::other) return false;
    const auto count = field<int32_t>(parent, 0x34);
    if (count <= 0) return false;
    const auto* list = field<const Byte*>(parent, 0x28);
    const auto address = reinterpret_cast<uintptr_t>(list);
    if (!list || (address & 7) ||
        static_cast<uintptr_t>(count) > (UINTPTR_MAX - address) / sizeof(Byte*)) return false;
    auto* child = field<Byte*>(list);
    if (!child || child == parent) return false;
    if (flag(base + 0x5c9d578) || flag(base + 0x5cac120) ||
        flag(base + 0x5cac0c8) || !flag(base + 0x5467a20)) return false;
    const auto* scope = field<const Byte*>(context);
    if (scope != q.scope || field<uint16_t>(scope) != q.kind ||
        field<uint32_t>(scope, 8) != q.reference) return false;
    const auto* methods = field<const Byte*>(child);
    const auto code = table.declaration(base, methods, q.kind, child);
    if (code == Catalogue::unknown) return false;
    auto callback = field<Invoke>(methods, 0xc0);
    if (!callback) return false;
    out = {list, count, child};
    proof = {callback, methods, scope, q.kind, code, q.reference};
    return true;
}

} // namespace v3::scope_type
