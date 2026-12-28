#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include "scope_contract.hpp"

namespace v3::scope_type {
using Byte = unsigned char;
struct Mask {
    uint64_t lo{}, hi{};
    constexpr bool empty() const noexcept { return !(lo | hi); }
    constexpr bool contains(unsigned kind) const noexcept {
        if (kind > 128) return false;
        if (empty()) return true;
        return kind && (((kind <= 64 ? lo : hi) >> ((kind - 1) & 63)) & 1);
    }
};

template<class T>
inline T field(const Byte* p, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, p + offset, sizeof value);
    return value;
}

// Each constant getter maps to a distinct type in 1.15.3. Index by the
// actual type, then compare full addresses. The only other permissible
// getter is the one returning zero. Unknown functions never grant access.
struct Catalogue {
    static constexpr unsigned unknown = 255;
    static constexpr unsigned custom = 129;
    static constexpr uint32_t any_type = 0x681ee0;
    struct Entry { const Byte* fn{}; unsigned index{}; };
    struct Type {
        const Byte* getter{};
        const Byte* source{};
        uintptr_t validator{}; // low bits encode an offset in units of 8 bytes
        uint64_t allowed{};
    };
    alignas(64) Type types[129]{};
    alignas(64) Entry makers[512]{};

    static constexpr unsigned ctor_slot(uintptr_t offset) noexcept {
        // Collision-free for the verified functions. init rejects any collision.
        return ((offset >> 4) + (offset >> 13)) & 511u;
    }
    bool init(const Byte* base) noexcept {
        static_assert(sizeof(contract::constructors) / sizeof(contract::constructors[0]) < 64);
        if (!base) return false;
        for (const auto& g : contract::getters) {
            if (g.kind > 128 || types[g.kind].getter) return false;
            types[g.kind].getter = base + g.rva;
        }
        if (types[0].getter != base + any_type) return false;
        for (auto& t : types)
            if (!t.getter) t.getter = types[0].getter;
        unsigned index = 0;
        for (const auto& c : contract::constructors) {
            auto& entry = makers[ctor_slot(c.rva)];
            if (entry.fn) return false;
            const Mask m{c.lo, c.hi};
            ++index;
            entry = {base + c.rva, m.empty() ? 0u : index};
            for (unsigned k = 0; k <= 128; ++k)
                if (m.contains(k)) types[k].allowed |= uint64_t{1} << entry.index;
        }
        for (const auto& r : contract::references) {
            if (!r.kind || r.kind > 128 || types[r.kind].validator || !r.validator ||
                (r.validator & 3u) || !r.database || (r.adjustment & 7) || r.adjustment > 16)
                return false;
            auto& t = types[r.kind];
            t.validator = reinterpret_cast<uintptr_t>(base + r.validator) | (r.adjustment >> 3);
            t.source = base + r.database;
        }
        return true;
    }

    static bool known_range(const Byte* base, const Byte* table) noexcept {
        const uintptr_t delta = reinterpret_cast<uintptr_t>(table) -
                                reinterpret_cast<uintptr_t>(base + 0x46b50a8);
        return delta <= 0x3f6468 && !(delta & 7);
    }

    // The result describes an accepted declaration, never the result of
    // evaluating the script. Code zero denotes a genuinely empty mask.
    unsigned declaration(const Byte* base, const Byte* table, unsigned kind,
                         const Byte* trigger = nullptr) const noexcept {
        if (kind > 128 || !known_range(base, table)) [[unlikely]] return unknown;
        const auto* required = field<const Byte*>(table, 0x80);
        // The caller checked bit zero. Reject helpers requiring other bits.
        // Sum the two matches to avoid a data-dependent branch on this
        // frequent mix of empty and typed declarations. A nonzero sum
        // means either pointer matches, including when both do.
        const auto cap = unsigned(required == base + 0xcb18f0) + unsigned(required == base + 0x693f50);
        if (!cap) [[unlikely]] return unknown;
        const auto* ctor = field<const Byte*>(table, 0x50);
        if (ctor == base + 0x693ef0) [[likely]] {
            const auto* fn = field<const Byte*>(table, 0x48);
            const bool empty = fn == base + any_type;
            const auto accepted = unsigned(empty) + unsigned(fn == types[kind].getter);
            if (!accepted) [[unlikely]] return unknown;
            return empty ? 0u : kind;
        }
        // Only this list delegates its declaration to slot +0x30 of the
        // first child. Read the list and the slot on every invocation.
        // Never call an unrecognized producer here, even speculatively.
        if (ctor == base + 0x35c7910) {
            if (table != base + 0x4aa9e78 || !trigger) return unknown;
            const auto count = field<int32_t>(trigger, 0x7c);
            if (!count) return 0;
            if (count < 0) return unknown;
            const auto* list = field<const Byte*>(trigger, 0x70);
            const auto* first = list ? field<const Byte*>(list) : nullptr;
            if (!first) return unknown;
            const auto* methods = field<const Byte*>(first);
            if (!known_range(base, methods)) return unknown;
            ctor = field<const Byte*>(methods, 0x30);
        }
        const auto rva = reinterpret_cast<uintptr_t>(ctor) - reinterpret_cast<uintptr_t>(base);
        const auto& entry = makers[ctor_slot(rva)];
        if (!ctor || entry.fn != ctor || !((types[kind].allowed >> entry.index) & 1u))
            return unknown;
        return entry.index ? custom + entry.index - 1 : 0;
    }
};

inline bool resolves(const Byte* pool, uint32_t id, unsigned adjustment,
                     const Byte* predicate) noexcept {
    const unsigned index = id & 0x00ffffffu;
    if (!pool || index >= field<uint32_t>(pool, 0x2c)) return false;
    auto* array = field<const Byte*>(pool, 0x20);
    if (!array) return false;
    const auto* row = array + index * 16;
    auto* object = field<const Byte*>(row, 8);
    if (!object || field<uint32_t>(row, 4) != (id & 0xff000000u)) return false;
    auto* self = object + adjustment;
    auto* methods = field<const Byte*>(self);
    return methods && field<const Byte*>(methods, 8) == predicate &&
           field<uint32_t>(self, 8) != std::numeric_limits<uint32_t>::max();
}

using Invoke = unsigned char (*)(Byte*, Byte*);
struct Chosen {
    Invoke callback{};
    const Byte* methods{};
    const Byte* scope{};
    unsigned kind{}, code{};
    uint32_t reference{};
    bool operator==(const Chosen&) const = default;
};
inline unsigned char flag(const Byte* p) noexcept {
    return __atomic_load_n(p, __ATOMIC_RELAXED);
}

// The original first computes script capability bits. In this subset the
// first bit comes from the global context, and no rule needs the second bit.
// Delegate all TLS-dependent capability decisions to the engine.
template<class TlsReader>
[[gnu::always_inline]] inline bool eligible(const Catalogue& table, const Byte* base,
                                           const Byte* trigger, const Byte* context,
                                           unsigned char quiet, TlsReader&& tls_reader,
                                           Chosen& proof) noexcept {
    if (quiet || flag(base + 0x5c9d578) || flag(base + 0x5cac120) ||
        flag(base + 0x5cac0c8) || !flag(base + 0x5467a20)) [[unlikely]] return false;
    if (!trigger || !context) [[unlikely]] return false;
    // The engine reads the current type before its first capability
    // call. No script function has run when a check below fails.
    const auto* methods = field<const Byte*>(trigger);
    const auto* scope = field<const Byte*>(context);
    if (!scope) [[unlikely]] return false;
    const unsigned kind = field<uint16_t>(scope);
    const unsigned code = table.declaration(base, methods, kind, trigger);
    if (code == Catalogue::unknown) return false;
    uint32_t id = 0;
    if (kind) [[likely]] {
        const auto& info = table.types[kind];
        if (!info.validator) [[unlikely]] return false;
        const auto* tls = tls_reader();
        // The engine initializes the registry on first use per thread.
        if (!tls || field<int32_t>(base, 0x5d2d450) > field<int32_t>(tls, 0x40))
            return false;
        const auto* registry = field<const Byte*>(base, 0x5d2e028);
        if (!registry || field<uintptr_t>(registry, kind * 80 + 16) != (info.validator & ~uintptr_t{3}))
            return false;
        const auto* pool = field<const Byte*>(info.source);
        id = field<uint32_t>(scope, 8);
        if (!resolves(pool, id, (info.validator & 3u) * 8, base + 0x728600))
            return false;
    }
    const auto callback = field<Invoke>(methods, 0xc0);
    if (!callback) [[unlikely]] return false;
    proof = {callback, methods, scope, kind, code, id};
    return true;
}

struct Observation {
    // The native gate must accept the same candidate in this precise order.
    enum Step : unsigned char { flags, type, validity, done } next = flags;
    bool bad{};
    void observe(Step step, bool ok) noexcept {
        if (step != next || !ok) bad = true;
        else next = static_cast<Step>(static_cast<unsigned>(next) + 1);
    }
    bool complete(unsigned kind) const noexcept {
        return !bad && next == (kind ? done : validity);
    }
};
} // namespace v3::scope_type
