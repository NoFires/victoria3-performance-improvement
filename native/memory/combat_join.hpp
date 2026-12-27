#pragma once
#include "combat_leaf.hpp"
#include "../population/cnpm_fast.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::combat_join {
using Byte = unsigned char;
using Ptr = Byte*;
using Word = std::uint16_t;
using Q = std::int64_t;
using U = std::uint64_t;
using combat_leaf::read;
using cnpm_fast::fixed_mul_exact;
struct Range { const Word* first; const Word* last; };
using Eval = Q* (*)(Ptr, Q*, const Range*, const Range*, Ptr, Ptr, int);
using Primary = Q* (*)(Ptr, Q*, Word, Word, Word, Word, Word, Word, Word, Word, Q, Q, Ptr, Ptr);
struct Pair { Q value, extra; };
struct Context { Ptr building, unit; };
inline constexpr session_reset::Signature checks[] = {
#include "combat_signatures.inc"
};
inline bool verified(const Byte* image) noexcept {
    for (const auto& c : checks)
        if (std::memcmp(image+c.rva, c.bytes, 24)) return false;
    return !read<U>(image+0x46b3a70) && !image[0x46bef68] &&
           read<const Byte*>(image+0x46ba240)==image+0x67c300 &&
           read<const Byte*>(image+0x46ba250)==image+0x727c60 &&
           read<const Byte*>(image+0x46e69d8)==image+0x67c300 &&
           read<const Byte*>(image+0x46e69e8)==image+0x72a0e0;
}

inline bool known(uintptr_t ret) noexcept {
    switch (ret) {
        case 0xa9b310: case 0xa9b657: case 0xa9b9d7: case 0xa9c5ce:
        case 0xa9c62b: case 0xa9c688: case 0xa9c6e5: case 0xa9c74f:
        case 0xa9c7b9: case 0xa9c849: case 0xa9f0be: case 0xae92b8:
            return true;
        default: return false;
    }
}

inline bool valid(const Range* r) noexcept {
    if (!r) return false;
    auto first = reinterpret_cast<uintptr_t>(r->first);
    auto last = reinterpret_cast<uintptr_t>(r->last);
    return first && !(first & 1) && last > first && !((last-first) & 1) && last-first <= 128;
}

inline bool has_key(const Range& ids) noexcept {
    for (auto p=ids.first; p!=ids.last; ++p)
        if (*p != 0xffff) return true;
    return false;
}

inline bool primary(uintptr_t ret) noexcept {
    return ret == 0xa9c0ee || ret == 0xa9c1de;
}

// 0xa9ef00 groups alternating keys into two inline vectors. No growth or heap release.
struct Keys {
    Word lhs[3], rhs[5];
    Keys(Word a, Word b, Word c, Word d, Word e, Word f, Word g, Word h) noexcept
        : lhs{a,c,e}, rhs{b,d,f,g,h} {}
    Range left() const noexcept { return {lhs, lhs+3}; }
    Range right() const noexcept { return {rhs, rhs+5}; }
    bool active() const noexcept { return has_key(left()) || has_key(right()); }
};

// 0xa9ecb0 skips multiplication for a neutral scale. 0xa9f0d2 applies the signed floor last.
inline Q scaled(Q value, Q minimum, Q scale) noexcept {
    if (scale != 100000) value = fixed_mul_exact(value, scale);
    return value < minimum ? minimum : value;
}

inline bool table_ok(const Byte* t) noexcept {
    return t && read<const Byte*>(t+8) && read<uint32_t>(t+0x14) <= 0x7ffffeffu;
}

// 0xa9d810 and 0xa9db40: only the hash is reused. Keep duplicate IDs and row order.
struct Tables {
    const Byte *formation, *type, *employer, *unit, *battle, *extra, *terrain, *front;
    Q terrain_weight, front_weight;

    template<bool Second>
    U total(const Range& ids) const noexcept {
        U sum = 0;
        for (auto p=ids.first; p!=ids.last; ++p) {
            const Word key = *p;
            if (key == 0xffff) continue;
            const auto h = combat_leaf::hash(key);
            auto lookup = [=](const Byte* t) { return combat_leaf::lookup_hash(t, key, h); };
            sum += lookup(formation);
            sum += lookup(type);
            sum += lookup(Second ? unit : employer);
            sum += lookup(Second ? employer : unit);
            if (battle) sum += lookup(battle);
            if (extra) sum += lookup(extra);
            if (terrain_weight > 0) {
                if (const Q v = Q(lookup(terrain))) sum += U(fixed_mul_exact(v, terrain_weight));
            }
            if (front_weight > 0) {
                if (const Q v = Q(lookup(front))) sum += U(fixed_mul_exact(v, front_weight));
            }
        }
        return sum;
    }
};

struct Native {
    Ptr image;
    template<class Fn> Fn at(uintptr_t offset) const noexcept {
        return reinterpret_cast<Fn>(image+offset);
    }
};

// The MSVC static default battle handle must already be published. Never bypass its initializer.
inline bool ready(Ptr image) noexcept {
    auto guard = reinterpret_cast<const int32_t*>(image+0x5d08750);
    return __atomic_load_n(guard, __ATOMIC_ACQUIRE) < -1;
}

// Native 0xa9d5c0 takes three independent references. Release in reverse order, even on unwind.
struct Held {
    Ptr value;
    void (*release)(Ptr*);
    Held(Ptr p, void (*fn)(Ptr*)) : value(p), release(fn) {
        if (p) __atomic_fetch_add(reinterpret_cast<uint32_t*>(p+8), 1u, __ATOMIC_SEQ_CST);
    }
    ~Held() { release(&value); }
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
};

// With no tooltip, 0xcc95d0 sets a zero base, neutral multiplier, no bounds and null text.
// 0xcc9dc0 keeps one signed unit when two nonzero factors truncate to zero, before scaling.
inline Q finish_score(U sum, U modifier, Q scale) noexcept {
    const Q factor = Q(modifier + 100000u);
    if (factor <= 0 || !sum) return 0;
    Q value = fixed_mul_exact(Q(sum), factor);
    if (!value) value = Q(sum) > 0 ? 1 : -1;
    return fixed_mul_exact(value, scale);
}

template<class Api>
Q* calculate(const Api& api, Ptr unit, Q* output, const Range& left, const Range& right,
             Ptr extra, int skip_battle) {
    using Unary = Ptr (*)(Ptr);
    const auto unit_type = read<Ptr>(unit+0x30);
    if (!unit_type || (extra && !read<Ptr>(extra))) return nullptr;
    const auto type = read<Ptr>(unit_type+0xf0);
    const auto formation = api.template at<Unary>(0x80f450);
    const auto battle = api.template at<Unary>(0xaaeb40);
    const auto building = api.template at<Unary>(0x98bb30);
    const auto fighting = api.template at<bool (*)(Ptr)>(0xa9bc60);
    const auto globals = api.template at<Ptr (*)()>(0x192b810);
    const auto release = api.template at<void (*)(Ptr*)>(0x798590);
    auto fid = read<uint32_t>(unit+0x58);
    const auto army_owner = formation(reinterpret_cast<Ptr>(&fid));
    if (!army_owner) return nullptr;
    Held army(read<Ptr>(army_owner+0x398), release);
    Ptr current = api.image+0x5d08350;
    if (fighting(unit)) {
        auto bid = read<uint32_t>(unit+0x50);
        Ptr b = battle(reinterpret_cast<Ptr>(&bid));
        if (!b) return nullptr;
        auto id = read<uint32_t>(unit+8);
        auto side = api.template at<bool (*)(Ptr, uint32_t*)>(0x6c28b0)(b+0x1c8, &id);
        bid = read<uint32_t>(unit+0x50);
        b = battle(reinterpret_cast<Ptr>(&bid));
        if (!b) return nullptr;
        current = b + (side ? 0x288 : 0x4c0);
    }
    Held combat(read<Ptr>(current), release);
    auto employer = building(unit+0x4c);
    if (!employer || !read<Ptr>(employer+0x260)) return nullptr;
    Held job(read<Ptr>(read<Ptr>(employer+0x260)+0x50), release);
    // 0xa9d722 resolves the personal table after the employer lookup.
    const auto own = read<Ptr>(unit+0x40);
    if (!own || !army.value || !job.value || (!skip_battle && !combat.value)) return nullptr;
    const auto personal = read<Ptr>(own+0x50);
    fid = read<uint32_t>(unit+0x58);
    const auto leader = formation(reinterpret_cast<Ptr>(&fid));
    if (!leader) return nullptr;
    auto location = api.template at<Unary>(0x1546080)(leader);
    if (!location) return nullptr;
    auto region = api.template at<Unary>(0xa9fe00)(location);
    if (!region) return nullptr;
    Q terrain_weight{}, front_weight{};
    api.template at<Q* (*)(Ptr, Q*, bool)>(0x148a380)(region, &terrain_weight, false);
    auto db = globals();
    if (!db) return nullptr;
    auto terrain = read<Ptr>(db+0x320);
    if (fighting(unit)) {
        auto active = battle(unit+0x50);
        if (!active) return nullptr;
        auto id = read<uint32_t>(active+0x1c);
        auto front = api.template at<Unary>(0x988a20)(reinterpret_cast<Ptr>(&id));
        if (!front || !read<Ptr>(front)) return nullptr;
        if (read<bool (*)(Ptr)>(read<Ptr>(front)+8)(front))
            api.template at<Q* (*)(Ptr,Q*,uint32_t)>(0xd0ede0)(front, &front_weight, read<uint32_t>(unit+0x48));
    }
    db = globals();
    if (!db) return nullptr;
    auto front = read<Ptr>(db+0x340);
    const auto more = extra ? read<Ptr>(extra) : nullptr;
    if (extra && !more) return nullptr;
    const Tables data{army.value+0x10, type, job.value+0x10, personal,
                      skip_battle ? nullptr : combat.value+0x10,
                      more ? more+0x10 : nullptr, terrain ? terrain+0x48 : nullptr,
                      front ? front+0x48 : nullptr,
                      terrain_weight, front_weight};
    if (!table_ok(data.formation) || !table_ok(data.type) || !table_ok(data.employer) ||
        !table_ok(data.unit) || (data.battle && !table_ok(data.battle)) ||
        (data.extra && !table_ok(data.extra)) || (terrain_weight>0 && !table_ok(data.terrain)) ||
        (front_weight>0 && !table_ok(data.front))) return nullptr;
    const U sum = data.total<false>(left);
    const U modifier = data.total<true>(right);
    Context context{building(unit+0x4c), unit};
    Pair scale{};
    api.template at<Pair* (*)(Context*, Pair*)>(0xa9e540)(&context, &scale);
    *output = finish_score(sum, modifier, scale.value);
    return output;
}
} // namespace v3::combat_join
