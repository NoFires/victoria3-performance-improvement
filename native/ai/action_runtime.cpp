#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "action_runtime.hpp"
#include <windows.h>
#include "action_batch.hpp"
#include "region_batch.hpp"
#include "../scheduling/features.hpp"
#include "../scheduling/session_reset.hpp"
#include <MinHook.h>
#include <cstdio>
#include <cstring>

extern "C" {
void v3_ai_possible_call();
void* v3_ai_possible_next{};
}

namespace v3::action_batch {
namespace {
constexpr unsigned stride = 24;
using Collect = void(WINAPI*)(const Byte*, Byte*, Byte*, int);
using Period = int(WINAPI*)(const Byte*);
using Count = std::atomic<unsigned long long>;
Collect original;
Period period;
Byte* image;
unsigned study;
std::atomic<int> error{};
LARGE_INTEGER clock_rate{};
Slot slots[16];
thread_local bool active{};
Count batches{}, actions{}, micros{}, cold{}, capacity{}, refused{}, failures{};
Count calls[2]{}, checked[2]{}, applied[2]{}, selected[2]{};

template <class T> T read(const Byte* ptr, unsigned off) noexcept {
    T value;
    std::memcpy(&value, ptr + off, sizeof(value));
    return value;
}
template <class T> void write(Byte* ptr, unsigned off, T value) noexcept {
    std::memcpy(ptr + off, &value, sizeof(value));
}
unsigned role() noexcept { return __atomic_load_n(image + 0x5c9d578, __ATOMIC_ACQUIRE); }
int access() noexcept { return __atomic_load_n(reinterpret_cast<int*>(image + 0x54658c8), __ATOMIC_ACQUIRE); }

} // namespace
} // namespace v3::action_batch

namespace v3::action_batch::region {
constexpr unsigned pool_limit = 4096;
using P = Byte*;
using PairFn = void(WINAPI*)(P, P);
using OneFn = void(WINAPI*)(P);
using Effect = void(WINAPI*)(P, P, P);
using Eligibility = Byte(WINAPI*)(P, P, P, P);
using Manager = P*(WINAPI*)();
using Rank = P(WINAPI*)(P);
using Subject = Byte(WINAPI*)(P, unsigned);

namespace {
PairFn post, sync_items, pending_a, pending_b;
OneFn begin_actions;
Effect apply_effect;
Eligibility possible;

struct Snapshot {
    Input data;
    P regions[width]{};
    P objects[capacity]{};
    unsigned index[pool_limit]{};
    unsigned handles[capacity]{};
    RegionIndex lookup{};
    unsigned size{}, count{};
    bool gather() noexcept {
        if (role() || !access()) return false;
        // is_subject: trigger 0x27b55d0 resolves the current diplomacy
        // manager and passes the full handle (including its generation).
        auto app = read<P>(image, 0x5c70d70);
        auto logic = app ? read<P>(app, 0x608) : nullptr;
        auto world = logic ? read<P>(logic, 0x120) : nullptr;
        if (!world) return false;
        const auto subject = reinterpret_cast<Subject>(image + 0xc25d40);
        const auto source = reinterpret_cast<Manager>(image + 0x7a24e0)();
        const auto pool = read<P>(image, 0x5c3e220);
        if (!source || !*source || !pool) return false;
        const auto table = read<P*>(*source, 0xf60);
        count = read<unsigned>(*source, 0xf6c);
        const auto cap = read<unsigned>(pool, 0x2c);
        const auto entries = read<P>(pool, 0x20);
        if (!count || count > width || !table || !cap || cap > pool_limit || !entries) return false;
        lookup = {};
        for (unsigned i = 0; i < count; ++i) {
            if (!lookup.insert(reinterpret_cast<std::uintptr_t>(table[i]), i)) return false;
            regions[i] = table[i];
        }
        size = 0;
        for (unsigned i = 0; i < cap; ++i) {
            auto entry = entries + 16 * i;
            auto c = read<P>(entry, 8);
            if (!c) continue;
            if (size == capacity) return false;
            const unsigned handle = read<unsigned>(c, 0x18);
            if ((handle & 0xffffff) != i || (handle & 0xff000000) != read<unsigned>(entry, 4)) return false;
            const auto rank_object = reinterpret_cast<Rank>(image + 0x920800)(c);
            if (!rank_object) return false;
            const auto rank = read<unsigned>(rank_object, 0x48);
            if (rank >= levels) return false;
            const auto n = read<unsigned>(c, 0x628);
            Bits membership = 0;
            if (n) {
                const auto slots = read<P>(c, 0x620);
                const auto mask = read<unsigned>(c, 0x62c);
                const auto span = mask + read<Byte>(c, 0x630) + 1;
                if (n > count || !slots || mask >= 2048 || span > 2048) return false;
                for (unsigned k = 0; k < span; ++k) {
                    const auto bucket = slots + k * 16;
                    if (!bucket[4]) continue;
                    const auto key = read<P>(bucket, 8);
                    const unsigned j = lookup.find(reinterpret_cast<std::uintptr_t>(key));
                    if (j >= count) return false;
                    membership |= Bits{1} << j;
                }
                if (unsigned(std::popcount(membership)) != n) return false;
            }
            objects[size] = c;
            handles[size] = handle;
            data.subject[size] = subject(world + 0x1e38, handle);
            index[i] = size;
            data.local[size] = membership;
            data.rank[size] = static_cast<Byte>(rank);
            ++size;
        }
        return size != 0;
    }
    bool same(const Snapshot& other) const noexcept {
        return count == other.count && size == other.size &&
               !std::memcmp(regions, other.regions, count * sizeof(P)) &&
               !std::memcmp(objects, other.objects, size * sizeof(P)) &&
               !std::memcmp(handles, other.handles, size * sizeof(unsigned)) &&
               !std::memcmp(data.subject, other.data.subject, size) &&
               !std::memcmp(data.rank, other.data.rank, size) &&
               !std::memcmp(data.local, other.data.local, size * sizeof(Bits));
    }
};

Output masks;
Snapshot current, audit;
std::atomic_flag owner = ATOMIC_FLAG_INIT;
std::atomic<unsigned long long> serial{};
thread_local unsigned long long generation{}, ticket{};
thread_local bool scope{}, inside{};
thread_local SnapshotState snapshot{};
Count expired{};
Count rounds{}, work{}, elapsed{}, changed{}, fallback{}, claims{}, ranks{}, tests{}, passed{}, wrong{}, rechecks{};
Count considered{}, subjects{}, unknown{}, gather_ticks{}, recheck_ticks{}, final_ticks{};
using Ticks = unsigned long long;
Ticks clock_ticks() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
bool timed_gather(Snapshot& snapshot, Count& ticks) noexcept {
    auto t = clock_ticks();
    const bool ok = snapshot.gather();
    ticks += clock_ticks() - t;
    return ok;
}

// Stock 1.15.3: the five names were independently witnessed at +0x18.
// A matching ordinal alone is insufficient, especially for modified content.
bool known(P objective, unsigned kind, unsigned stance) noexcept {
    constexpr const char* keys[] = {"ai_regional_objective_acquire_states", "ai_regional_objective_recover_claims",
                                    "ai_regional_objective_subjugate_country",
                                    "ai_regional_objective_befriend_countries",
                                    "ai_regional_objective_protect_country"};
    constexpr unsigned allowed[] = {10, 14, 10, 4, 4};
    if (kind >= 5 || stance >= 4 || !(allowed[kind] & (1u << stance))) return false;
    auto key = read<const char*>(objective, 0x18);
    return key && std::strcmp(key, keys[kind]) == 0;
}

bool safe() noexcept {
    return !snapshot.invalid && !role() && access() && !error.load(std::memory_order_relaxed) &&
           ticket == serial.load(std::memory_order_acquire) && generation == session_reset::generation();
}

bool submit() noexcept {
    if (!timed_gather(current, gather_ticks) || !safe()) return false;
    const auto start = clock_ticks();
    if (!reduce(current.data, masks, current.size)) return false;
    elapsed += clock_ticks() - start;
    ++work;
    return true;
}

void WINAPI on_post(P task, P args) {
    if (role() || !access() || !task || !args || error.load()) return post(task, args);
    if (owner.test_and_set(std::memory_order_acquire)) {
        ++serial;
        ++fallback;
        return post(task, args);
    }
    struct Release {
        ~Release() {
            scope = false;
            inside = false;
            owner.clear(std::memory_order_release);
        }
    } release;
    ticket = ++serial;
    generation = session_reset::generation();
    snapshot = {};
    scope = submit();
    if (scope)
        ++rounds;
    else
        ++fallback;
    post(task, args);
    if (scope && safe() &&
        !snapshot.exit_ok([] { return timed_gather(audit, final_ticks) && current.same(audit); })) {
        ++changed;
        error = -11;
    }
}

void WINAPI on_sync(P ai, P seed) {
    const bool previous = inside;
    inside = scope && !previous && __builtin_return_address(0) == image + 0x165d035;
    if (previous) snapshot.invalid = true;
    sync_items(ai, seed);
    inside = previous;
}

// Possible mutations in the three native passes. Any effects force an
// exact re-read before reusing the precomputed masks, even in the same day.
void WINAPI on_begin(P ai) {
    const bool dirty = scope && (!ai || ai[0x9c]);
    if (dirty) snapshot.dirty = true;
    begin_actions(ai);
    if (dirty) snapshot.dirty = true;
}
template <PairFn* Fn> void WINAPI on_pending(P item, P seed) {
    if (scope) snapshot.dirty = true;
    (*Fn)(item, seed);
    if (scope) snapshot.dirty = true;
}
void WINAPI on_effect(P event, P context, P item) {
    if (scope) snapshot.dirty = true;
    apply_effect(event, context, item);
    if (scope) snapshot.dirty = true;
}

Decision reject_region(P country, P region, unsigned kind) noexcept {
    if (kind < 2 || kind > 4) return Decision::native;
    const auto check = snapshot.before_reuse(
        [] {
            ++rechecks;
            return timed_gather(audit, recheck_ticks);
        },
        [] { return current.same(audit); });
    if (check != Check::unchanged) {
        if (check == Check::expired)
            ++expired;
        else
            ++changed;
        return Decision::native;
    }
    const unsigned handle = read<unsigned>(country, 0x18);
    const unsigned id = handle & 0xffffff;
    if (id >= pool_limit) return Decision::native;
    const unsigned row = current.index[id];
    if (row >= current.size || current.objects[row] != country || current.handles[row] != handle)
        return Decision::native;
    const auto key = reinterpret_cast<std::uintptr_t>(region);
    // An unchanged snapshot permits reuse across consecutive objective
    // kinds for the same region. Never cache the objective decision.
    struct Last {
        Ticks ticket;
        std::uintptr_t key;
        unsigned index;
    };
    static thread_local Last last{};
    if (last.ticket != ticket || last.key != key) last = {ticket, key, current.lookup.find(key)};
    const unsigned j = last.index;
    return decide(kind, 0, j, current.data.rank[row], masks);
}

extern "C" Byte WINAPI v3_ai_possible(P objective, P country, P region, P stance) {
    if (!inside || !objective || !country || !region || !stance || !safe())
        return possible(objective, country, region, stance);
    ++considered;
    const auto kind = read<unsigned>(objective, 0x10);
    if (!known(objective, kind, read<unsigned>(stance, 0x10))) {
        ++unknown;
        return possible(objective, country, region, stance);
    }
    const auto skip =
        kind == 1 ? decide(1, read<int>(country, 0xdb4), 0, 0, masks) : reject_region(country, region, kind);
    if (skip == Decision::native || !safe()) return possible(objective, country, region, stance);
    if (skip == Decision::no_claim)
        ++claims;
    else if (skip == Decision::subjects_only)
        ++subjects;
    else
        ++ranks;
    if (study & feature::ai_check) {
        const Byte native = possible(objective, country, region, stance);
        ++tests;
        if (native) {
            ++wrong;
            error = -12;
        }
        return native;
    }
    ++passed;
    return 0;
}

template <class Fn> bool hook(unsigned rva, Fn wrapper, Fn& original) {
    return MH_CreateHook(image + rva, reinterpret_cast<void*>(wrapper), reinterpret_cast<void**>(&original)) ==
           MH_OK;
}
} // namespace

bool prepare() noexcept {
    if (std::memcmp(
            image + 0xc25d40,
            "\x48\x83\xec\x28\x8b\xc2\x4c\x8b\xc9\x25\xff\xff\xff\x00\x3b\x81\x2c\x01\x00\x00\x73\x2b\x44\x8b",
            24) ||
        std::memcmp(
            image + 0x27b561b,
            "\x48\x8b\x05\x4e\xb7\x4b\x03\x8b\x53\x18\x48\x8b\x88\x08\x06\x00\x00\x48\x8b\x89\x20\x01\x00\x00",
            24) ||
        std::memcmp(image + 0x27b5633, "\x48\x81\xc1\x38\x1e\x00\x00\x48\x83\xc4\x30\x5b\xe9\xfc\x06\x47\xfe",
                    17) ||
        std::memcmp(
            image + 0x165cfa0,
            "\x48\x89\x5c\x24\x18\x56\x48\x83\xec\x40\x48\x8d\x05\xc7\xc6\x13\x03\xc7\x44\x24\x20\x4f\x02\x00",
            24) ||
        std::memcmp(
            image + 0x165d01b,
            "\xe8\x20\xf3\x01\x00\x48\x8b\xcf\xe8\x18\xf5\x01\x00\x48\x8d\x54\x24\x58\x48\x8b\xcf\xe8\x2b\x01",
            24) ||
        std::memcmp(
            image + 0x167d160,
            "\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x48\x8d\x6c\x24",
            24) ||
        std::memcmp(
            image + 0x167d3cf,
            "\x4c\x8b\x4d\x6f\x4d\x8b\xc7\x48\x8b\xd6\x49\x8b\xce\xe8\xaf\xfb\xff\xff\x4c\x8b\xf0\x48\x8b\x08",
            24) ||
        std::memcmp(
            image + 0x167cf90,
            "\x48\x89\x5c\x24\x10\x4c\x89\x4c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec",
            24) ||
        std::memcmp(
            image + 0x167d061,
            "\x4c\x8b\xcf\x4c\x8b\xc5\x49\x8b\xd4\x48\x8b\xce\xe8\xbe\x04\x1d\x00\x84\xc0\x0f\x84\xba\x00\x00",
            24) ||
        std::memcmp(
            image + 0x184d530,
            "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x64\x24\x20\x55\x41\x56\x41",
            24) ||
        std::memcmp(
            image + 0x920800,
            "\x40\x53\x48\x83\xec\x30\x83\x3d\xbb\x50\xb4\x04\x00\x48\x8b\xd9\x75\x18\x48\x8d\x05\x67\xeb\x38",
            24) ||
        std::memcmp(
            image + 0x8f6080,
            "\x48\x83\xec\x28\x4c\x8b\xc9\x8b\xc2\x25\xff\xff\xff\x00\x3b\x41\x44\x73\x2d\x44\x8b\xc0\x48\x8b",
            24) ||
        std::memcmp(
            image + 0x7a24e0,
            "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57",
            24) ||
        std::memcmp(
            image + 0x92ff00,
            "\x48\x89\x7c\x24\x08\x48\x63\xb9\x2c\x06\x00\x00\x4c\x8b\xd9\x4c\x8b\xd2\x0f\xb6\xc2\x35\xc5\x9d",
            24) ||
        std::memcmp(
            image + 0x277f8d2,
            "\xe8\x29\xb6\x65\xfe\x4c\x8b\x80\x90\x00\x00\x00\x48\x63\x86\xb4\x0d\x00\x00\x85\xc0\x7e\x1f\x48",
            24) ||
        std::memcmp(
            image + 0x27a6020,
            "\x48\x83\xec\x28\x48\x8b\x02\x66\x83\x38\x05\x75\x05\x8b\x40\x08\xeb\x05\xb8\xff\xff\xff\xff\x48",
            24) ||
        std::memcmp(
            image + 0x27aea7e,
            "\x48\x8b\xd7\x48\x8b\xce\xe8\x77\x14\x18\xfe\x4c\x8d\x9c\x24\x40\x02\x00\x00\x49\x8b\x5b\x10\x49",
            24) ||
        std::memcmp(
            image + 0x167c340,
            "\x48\x8b\xc4\x48\x89\x58\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\xa0\x00\x00",
            24) ||
        std::memcmp(
            image + 0x15e38f0,
            "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x56\x41\x57\x48\x83\xec\x50",
            24) ||
        std::memcmp(
            image + 0x15e3a50,
            "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x56\x41\x57\x48\x83\xec\x40",
            24) ||
        std::memcmp(
            image + 0x184daf0,
            "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x4c\x24\x08\x55\x57\x41\x54\x41\x56\x41\x57\x48",
            24) ||
        std::memcmp(
            image + 0x167c8d0,
            "\x48\x8d\x95\x80\x11\x00\x00\x48\x8b\x0b\xe8\x11\x70\xf6\xff\x48\x83\xc3\x08\x48\x3b\xdf\x75\xe8",
            24) ||
        std::memcmp(
            image + 0x167c900,
            "\x48\x8d\x95\x80\x11\x00\x00\x48\x8b\x0f\xe8\x41\x71\xf6\xff\x48\x83\xc7\x08\x48\x3b\xfe\x75\xe8", 24))
        return false;
    possible = reinterpret_cast<Eligibility>(image + 0x184d530);
    v3_ai_possible_next = image + 0x167d072;
    void* displaced{};
    if (MH_CreateHook(image + 0x167d06d, reinterpret_cast<void*>(v3_ai_possible_call), &displaced) != MH_OK)
        return false;
    return hook(0x165cfa0, on_post, post) && hook(0x167d160, on_sync, sync_items) &&
           hook(0x167c340, on_begin, begin_actions) && hook(0x15e38f0, on_pending<&pending_a>, pending_a) &&
           hook(0x15e3a50, on_pending<&pending_b>, pending_b) && hook(0x184daf0, on_effect, apply_effect);
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    const auto us = [&](const Count& ticks) { return ticks.load() * 1000000 / clock_rate.QuadPart; };
    const int n = std::snprintf(buf, cap,
                                "[region_batch] rounds=%llu work=%llu us=%llu changed=%llu fallback=%llu "
                                "claims=%llu ranks=%llu checked=%llu applied=%llu mismatch=%llu rechecks=%llu "
                                "calls=%llu subjects=%llu unknown=%llu gather_us=%llu recheck_us=%llu "
                                "final_us=%llu expired=%llu\n",
                                rounds.load(), work.load(), us(elapsed), changed.load(), fallback.load(),
                                claims.load(), ranks.load(), tests.load(), passed.load(), wrong.load(),
                                rechecks.load(), considered.load(), subjects.load(), unknown.load(),
                                us(gather_ticks), us(recheck_ticks), us(final_ticks), expired.load());
    return n > 0 && std::size_t(n) < cap ? std::size_t(n) : 0;
}
} // namespace v3::action_batch::region
namespace v3::action_batch {
namespace {
// Match the complete sequence of IDs on every call. Published tables
// contain no game addresses. Only the caller follows object links.
const Slot* find(const Byte* data, unsigned count, const Byte* owner) noexcept {
    for (Slot& s : slots) {
        auto state = s.state.load(std::memory_order_acquire);
        if (state == State::empty) {
            Layout key;
            for (unsigned i = 0; i < count; i++) {
                if (!key.append(read<unsigned>(data + i * stride, 12)) ||
                    read<const Byte*>(data + i * stride, 16) != owner) {
                    ++refused;
                    return nullptr;
                }
            }
            if (s.claim()) {
                s.submit(key);
                LARGE_INTEGER from{}, to{};
                QueryPerformanceCounter(&from);
                cpu_table(key.input, s.table);
                QueryPerformanceCounter(&to);
                if (!s.finish(true)) {
                    error = -3;
                    return nullptr;
                }
                ++batches;
                actions += key.count;
                micros += (to.QuadPart - from.QuadPart) * 1000000 / clock_rate.QuadPart;
                return &s;
            }
            ++cold;
            return nullptr;
        }
        if (state == State::filling) {
            ++cold;
            return nullptr;
        }
        if (state == State::failed || s.layout.count != count) continue;
        unsigned i = 0;
        while (i < count && read<unsigned>(data + i * stride, 12) == s.layout.ids[i] &&
               read<const Byte*>(data + i * stride, 16) == owner)
            ++i;
        if (i != count) continue;
        if (state == State::ready) return &s;
        ++cold;
        return nullptr;
    }
    ++refused;
    return nullptr;
}

// 0x165be55 observes only two action kinds. 0x165c565 consumes both
// vectors, including the 32-bit value from action+8, in original order.
bool compare(const Byte* data, const Byte* ptrs, const Byte* ids, int first, int second, bool navy,
             Mask due) noexcept {
    const auto p = read<const Byte*>(ptrs, 0);
    const auto v = read<const Byte*>(ids, 0);
    const int stop = read<int>(ptrs, 12), end = read<int>(ids, 12);
    if (stop < first || end < second || stop - first != end - second || stop - first > int(limit) ||
        (stop > first && (!p || !v)))
        return false;
    for (int j = first; j < stop; j++) {
        auto a = read<const Byte*>(p, j * 8);
        if (!a || read<unsigned>(v, (second + j - first) * 4) != read<unsigned>(a, 8)) return false;
        const unsigned id = read<unsigned>(a, 12);
        if (navy && id != navy_a && id != navy_b) continue;
        if (!due || data + std::countr_zero(due) * stride != a) return false;
        due &= due - 1;
    }
    return !due;
}

void WINAPI collect(const Byte* ai, Byte* ptrs, Byte* ids, int tick) {
    const auto caller =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<std::uintptr_t>(image);
    if (!eligible(role(), caller, active, access()) || !ai || !ptrs || !ids ||
        error.load(std::memory_order_relaxed))
        return original(ai, ptrs, ids, tick);
    active = true;
    struct Guard {
        ~Guard() { active = false; }
    } guard;
    const auto generation = session_reset::generation();
    const bool navy = caller == 0x165be55;
    ++calls[navy];
    const auto data = read<const Byte*>(ai, 0xf0);
    const auto n = read<unsigned>(ai, 0xfc);
    const int phase = phase_of(read<unsigned>(ai, 0x50), tick, n);
    const int first = read<int>(ptrs, 12), second = read<int>(ids, 12);
    if (!data || phase < 0 || !fits(int(n), read<int>(ai, 0xf8), 0) || !fits(first, read<int>(ptrs, 8), 0) ||
        !fits(second, read<int>(ids, 8), 0) || (navy && (first || second)) ||
        !read<const Byte*>(image, 0x5c3e220) || !read<const Byte*>(image, 0x5cabd88)) {
        ++refused;
        return original(ai, ptrs, ids, tick);
    }
    const auto s = find(data, n, ai);
    if (!s) return original(ai, ptrs, ids, tick);
    Mask due{};
    if (!select(
            s->layout, s->table.rows[phase], navy, [&](unsigned i) { return period(data + i * stride); }, due) ||
        role() || !access() || generation != session_reset::generation()) {
        ++refused;
        return original(ai, ptrs, ids, tick);
    }
    if (study & feature::ai_check) {
        original(ai, ptrs, ids, tick);
        ++checked[navy];
        if (!compare(data, ptrs, ids, first, second, navy, due)) {
            ++failures;
            error = -6;
        }
        return;
    }
    const unsigned count = std::popcount(due);
    auto p = read<Byte*>(ptrs, 0);
    auto v = read<Byte*>(ids, 0);
    if (!fits(first, read<int>(ptrs, 8), count) || (!navy && !fits(second, read<int>(ids, 8), count)) ||
        (count && (!p || (!navy && !v)))) {
        ++capacity;
        return original(ai, ptrs, ids, tick);
    }
    // No failure path after the first write. The navy caller resets and
    // discards its temporary second vector without consuming its contents.
    for (unsigned j = 0; due; ++j, due &= due - 1) {
        const auto a = data + std::countr_zero(due) * stride;
        write(p, (first + j) * 8, a);
        if (!navy) write(v, (second + j) * 4, read<unsigned>(a, 8));
    }
    write(ptrs, 12, first + int(count));
    if (!navy) write(ids, 12, second + int(count));
    ++applied[navy];
    selected[navy] += count;
}
} // namespace

bool prepare(Byte* base, std::uint64_t mode, bool record) noexcept {
    // Never arm on a player launch, a timing build or an unrelated trace.
    if (!record || !feature::player_paths(mode)) return true;
    wchar_t env[4]{};
    const auto length = GetEnvironmentVariableW(L"V3PERF_TEST_AI", env, 4);
    if (!length) return true;
    const auto option = feature::ai_trial(env, length);
    if (!option || !GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr, 0)) return false;
    if (std::memcmp(
            base + 0x167e0f0,
            "\x44\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x53\x55\x56\x57\x41\x54\x41\x55\x48\x83\xec\x38\x48\x8b",
            24) ||
        std::memcmp(
            base + 0x165be4b,
            "\x48\x8d\x54\x24\x50\xe8\x9b\x22\x02\x00\x48\x8b\x4c\x24\x50\x48\x63\x44\x24\x5c\x4c\x8d\x04\xc1",
            24) ||
        std::memcmp(
            base + 0x165be72,
            "\x48\x8b\x01\x8b\x50\x0c\x83\xfa\x16\x75\x06\x41\x0f\xb6\xf7\xeb\x0b\x40\x0f\xb6\xff\x83\xfa\x26",
            24) ||
        std::memcmp(
            base + 0x165c555,
            "\x4c\x8d\x46\x28\x45\x8b\xcf\x48\x8d\x56\x10\xe8\x8b\x1b\x02\x00\x48\x83\xc3\x08\x48\x3b\xdf\x75",
            24) ||
        std::memcmp(
            base + 0x167e148,
            "\x48\x8b\xce\xe8\x20\xc5\xf9\xff\x44\x8b\xc0\x41\x8b\x45\x50\x03\xc5\xff\xc5\x03\xc3\x99\x41\xf7",
            24) ||
        std::memcmp(
            base + 0x167e20a,
            "\x8b\x46\x08\x48\x8d\x54\x24\x70\x48\x8b\x8c\x24\x80\x00\x00\x00\x89\x44\x24\x70\xe8\x4d\x80\x0b",
            24) ||
        std::memcmp(
            base + 0x161a670,
            "\x48\x89\x5c\x24\x18\x48\x89\x6c\x24\x20\x56\x57\x41\x56\x48\x81\xec\xb0\x00\x00\x00\x48\x8b\xd9",
            24) ||
        std::memcmp(
            base + 0x161a6db,
            "\x48\x63\x4b\x0c\x83\xf9\x3a\x0f\x87\xb1\x02\x00\x00\x48\x8d\x05\x11\x59\x9e\xfe\x0f\xb6\x8c\x08",
            24) ||
        std::memcmp(
            base + 0x161a719,
            "\x48\x8b\x43\x10\x8b\x48\x48\x89\x8c\x24\xd0\x00\x00\x00\x48\x8d\x8c\x24\xd0\x00\x00\x00\xe8\xfc",
            24) ||
        std::memcmp(
            base + 0x161a765,
            "\x48\x8b\x43\x10\x8b\x48\x48\x89\x8c\x24\xd0\x00\x00\x00\x48\x8d\x8c\x24\xd0\x00\x00\x00\xe8\xb0",
            24) ||
        std::memcmp(
            base + 0x161a9b4,
            "\x99\xa9\x61\x01\x4f\xa7\x61\x01\x9b\xa7\x61\x01\x03\xa7\x61\x01\xbd\xa8\x61\x01\x65\xa7\x61\x01\xb1\xa7\x61\x01\xf4\xa8\x61\x01\xa6\xa7\x61\x01\x5a\xa7\x61\x01\x19\xa7\x61\x01\x0e\xa7\x61\x01",
            48) ||
        std::memcmp(base + 0x161a9e4, dispatch, sizeof(dispatch)))
        return false;
    image = base;
    if (!QueryPerformanceFrequency(&clock_rate) || clock_rate.QuadPart <= 0) return false;
    if (!region::prepare()) return false;
    study = option;
    period = reinterpret_cast<Period>(base + 0x161a670);
    return MH_CreateHook(base + 0x167e0f0, reinterpret_cast<void*>(collect), reinterpret_cast<void**>(&original)) ==
           MH_OK;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!study || !buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[action_batch] mode=%u batches=%llu actions=%llu us=%llu cold=%llu capacity=%llu refused=%llu "
        "calls=%llu navy=%llu checked=%llu navy_checked=%llu applied=%llu navy_applied=%llu "
        "selected=%llu navy_selected=%llu mismatch=%llu error=%d\n",
        study, batches.load(), actions.load(), micros.load(), cold.load(), capacity.load(), refused.load(),
        calls[0].load(), calls[1].load(), checked[0].load(), checked[1].load(), applied[0].load(),
        applied[1].load(), selected[0].load(), selected[1].load(), failures.load(), error.load());
    if (n <= 0 || std::size_t(n) >= cap) {
        buf[0] = 0;
        return 0;
    }
    return n + region::summary(buf + n, cap - n);
}
} // namespace v3::action_batch
