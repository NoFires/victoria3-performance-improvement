// Single-player timing build only. Keep nested stages on the game's QPC timeline.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include "predictions.hpp"
#include "formations.hpp"
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"
#include "../population/growth.hpp"
#include "../../shared/diag_log.hpp"
#include "../../framework/src/hook_registry.h"

bool prepare_ai(unsigned char*, unsigned);

void record_stage(int, int, long long, long long);

namespace {
using P = void*;
using Byte = unsigned char;
Byte* image;
long long slow;
bool filter_pulses, apply_rates, spread_countries, spread_prices, spread_markets;
thread_local bool predicted_inactive;
long long now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// Code 58 counts character pulse checks and 59 counts actual pulse dispatches.
// Keep only slow individual calls, plus sharded totals for every category.
struct Pair {
    std::atomic<long long> count{}, ticks{};
};
constexpr int categories = 133;
enum Trial { inactive, missed, skipped, predicted, different, used, trials };
struct alignas(64) Lane {
    Pair items[categories];
    std::atomic<long long> tests[trials]{};
};
Lane lanes[32];
Lane& lane() { return lanes[(GetCurrentThreadId() >> 2) & 31]; }
void count(Trial id) { lane().tests[id].fetch_add(1, std::memory_order_relaxed); }

struct Span {
    int kind, tag;
    long long start = now();
    ~Span() {
        const auto end = now();
        if (kind == 20) {
            auto& sum = lane().items[tag];
            sum.count.fetch_add(1, std::memory_order_relaxed);
            sum.ticks.fetch_add(end - start, std::memory_order_relaxed);
            // Retain the map list comparisons as frame boundaries even when short.
            if (tag == 124 || tag == 125) {
                record_stage(tag == 124 ? 109 : 110, 0, start, end);
                return;
            }
            if (end - start < slow) return;
        }
        record_stage(kind, tag, start, end);
    }
};

template<int kind, unsigned caller, class R, class... Args>
struct Stage {
    static inline R (WINAPI *original)(Args...);
    static R WINAPI run(Args... args) {
        if (caller && __builtin_return_address(0) != image + caller) return original(args...);
        // High-volume inner loops share the slow-call threshold and counters.
        Span timer{kind >= 100 ? 20 : kind, kind >= 100 ? kind - 100 : 0};
        return original(args...);
    }
};

int (WINAPI *clear_registry)();
int WINAPI on_clear_registry() {
    if (__builtin_return_address(0) != image + 0xf9d73d) return clear_registry();
    const auto begin = now();
    const int n = clear_registry();
    record_stage(117, n, begin, now());
    return n;
}
int (WINAPI *clear_country)(P);
int WINAPI on_clear_country(P self) {
    const auto begin = now();
    const int n = clear_country(self);
    record_stage(116, n, begin, now());
    return n;
}

std::atomic<P> moving_map{};
void (WINAPI *map_move)(P, float);
void WINAPI on_map_move(P manager, float delta) {
    if (__builtin_return_address(0) != image + 0x282aebd) return map_move(manager, delta);
    Span timer{111, 0};
    P empty = nullptr;
    const bool unique = moving_map.compare_exchange_strong(empty, manager);
    timer.tag = unique;
    map_move(manager, delta);
    if (unique) moving_map.store(nullptr);
}
using v3::prediction::load;
void (WINAPI *update_fleet)(Byte*);
void WINAPI on_fleet(Byte* manager) {
    if (__builtin_return_address(0) != image + 0x28afb5e || !manager ||
        manager != moving_map.load(std::memory_order_acquire) ||
        v3::mp_state::role_acquire(image) != 0u ||
        load<int>(image + 0x54658c8) != 1) return update_fleet(manager);
    const auto app = load<Byte*>(image + 0x5c70d70);
    const auto game = app ? load<Byte*>(app + 0x608) : nullptr;
    const auto db = game ? load<Byte*>(game + 0x120) : nullptr;
    if (!db) return update_fleet(manager);
    const auto n = load<unsigned>(manager + 0x8c), m = load<unsigned>(db + 0x4514);
    const int size = n > 32767 || m > 65535 ? -1 : int((n << 16) | m);
    using v3::formation::Result;
    Result guess = Result::epoch;
    const auto start = now();
    Byte** tls;
    asm volatile("movq %%gs:0x58, %0" : "=r"(tls));
    const auto epoch = load<int>(image + 0x5c3dfb0);
    if (tls && *tls && epoch && epoch != -1 && epoch <= load<int>(*tls + 0x40))
        guess = v3::formation::check(manager, game, load<Byte*>(image + 0x5caa278),
                load<Byte*>(image + 0x5c3f180), {image + 0x4922a00, image + 0x478e128,
                image + 0x46fd0d0, image + 0x46ade08});
    record_stage(114, int(guess), start, now());
    // This digest audits only. No results or addresses are retained between calls.
    auto audit = [&] {
        const auto list = load<Byte*>(manager + 0x80);
        if (n && !list) return uint64_t{0};
        uint64_t h = uintptr_t(list) ^ load<uint64_t>(manager + 0x88);
        for (unsigned i = 0; i < n; ++i) {
            const auto g = load<Byte*>(list + i * 8);
            if (!g) return uint64_t{0};
            h = (h ^ uintptr_t(g)) * 1099511628211ULL + load<unsigned>(g + 0x18);
            h = (h ^ load<unsigned>(g + 0x6c)) * 1099511628211ULL + load<uint16_t>(g + 0x64);
        }
        return h;
    };
    const auto before = guess == Result::unchanged ? audit() : 0;
    const auto begin = now();
    update_fleet(manager);
    const auto end = now();
    record_stage(113, size, begin, end);
    if (guess == Result::unchanged) {
        const bool same = n == load<unsigned>(manager + 0x8c) && before == audit();
        record_stage(115, same, begin, end);
    }
}

P (WINAPI *map_lookup)(P, P, P, P);
P WINAPI on_map_lookup(P self, P out, P map, P formation) {
    const auto site = __builtin_return_address(0);
    if (site != image + 0x1a9b2db && site != image + 0x1a9b381)
        return map_lookup(self, out, map, formation);
    const auto active = moving_map.load(std::memory_order_acquire);
    const bool shared = active && v3::prediction::load<P>(static_cast<Byte*>(map) + 0x3a0) == active;
    const auto begin = now();
    P result = map_lookup(self, out, map, formation);
    const auto end = now();
    if (end - begin >= slow / 25)
        record_stage(112, (shared ? 2 : 0) | int(site == image + 0x1a9b381), begin, end);
    return result;
}

// Measure only the leaderboard's queries. Other UI users share this cache.
thread_local Byte* ranking_row;
void (WINAPI *read_row)(Byte*);
void WINAPI on_read_row(Byte* row) {
    if (__builtin_return_address(0) != image + 0x1df7949) return read_row(row);
    struct Scope {
        Byte* outer = ranking_row;
        ~Scope() { ranking_row = outer; }
    } scope;
    ranking_row = row;
    Span timer{20, 122};
    read_row(row);
    const auto n = v3::prediction::load<unsigned>(row + 0x1474) +
                   v3::prediction::load<unsigned>(row + 0x1468);
    if (n) timer.tag = n < 32 ? 126 : n < 128 ? 127 : 128;
}
void (WINAPI *refresh_row)(P,P,P,P);
void WINAPI on_refresh_row(P lock, P version, P arg, P context) {
    if (!ranking_row || lock != ranking_row + 0x1458 ||
        __builtin_return_address(0) != image + 0x1dd9a02)
        return refresh_row(lock, version, arg, context);
    Span timer{20, 123};
    refresh_row(lock, version, arg, context);
}

// Compare HQ scores within one AI action. Never substitute a cached result.
struct Score { P hq; int64_t value; };
thread_local Score* scores;
int64_t* (WINAPI *strength)(int64_t*, P);
int64_t* WINAPI on_strength(int64_t* out, P hq) {
    if (__builtin_return_address(0) != image + 0x15fb59b || !scores || !hq || !out)
        return strength(out, hq);
    auto& item = scores[(reinterpret_cast<uintptr_t>(hq) >> 5) & 63];
    const bool repeated = item.hq == hq;
    Span timer{20, repeated ? 74 : 73};
    auto result = strength(out, hq);
    if (result != out || (repeated && item.value != *out)) timer.tag = 75;
    if (result == out) item = {hq, *out};
    return result;
}

void (WINAPI *action)(Byte*, P, P, P);
void observe_scores(Byte* item, P owner, P output, P random) {
    Score local[64]{};
    struct Restore {
        Score* previous = scores;
        ~Restore() { scores = previous; }
    } restore;
    scores = local;
    action(item, owner, output, random);
}
void WINAPI on_action(Byte* item, P owner, P output, P random) {
    if (__builtin_return_address(0) != image + 0x16e1ec8 || !item)
        return action(item, owner, output, random);
    unsigned id;
    std::memcpy(&id, item + 12, sizeof(id));
    if (id >= 58) return action(item, owner, output, random);
    Span timer{20, static_cast<int>(id)};
    if (id == 20) return observe_scores(item, owner, output, random);
    action(item, owner, output, random);
}

void (WINAPI *person)(P, P);
void WINAPI on_person(P context, P character) {
    if (__builtin_return_address(0) != image + 0xbcd7f4) return person(context, character);
    Span timer{20, 58};
    if (v3::mp_state::role_relaxed(image) != 0u || !v3::prediction::inactive(image + 0x46a3fc0,
            static_cast<Byte*>(context), static_cast<Byte*>(character))) return person(context, character);
    count(inactive);
    if (filter_pulses) return count(skipped);
    predicted_inactive = true;
    person(context, character);
    predicted_inactive = false;
}

void (WINAPI *pulse)(P, P, P);
void WINAPI on_pulse(P a, P b, P c) {
    if (__builtin_return_address(0) != image + 0xbce1b6) return pulse(a, b, c);
    Span timer{20, 59};
    if (predicted_inactive) count(missed);
    pulse(a, b, c);
}

int64_t* (WINAPI *rate)(int64_t*, int);
int64_t* WINAPI on_rate(int64_t* out, int level) {
    int64_t expected;
    if (__builtin_return_address(0) != image + 0xe7bc00 || !out || v3::mp_state::role_relaxed(image) != 0u ||
        !v3::prediction::rate(image + 0x5c44900, level, expected)) return rate(out, level);
    count(predicted);
    if (apply_rates) {
        count(used);
        *out = expected;
        return out;
    }
    auto result = rate(out, level);
    if (out != result || *out != expected) count(different);
    return result;
}

template<int id> struct WorkRange {
    static inline void (WINAPI *original)(P, P, const int*, P);
    static void WINAPI run(P fn, P next, const int* range, P last) {
        if (!range || range[0] < 0 || range[1] <= range[0]) return original(fn, next, range, last);
        Span timer{id, range[1] - range[0]};
        original(fn, next, range, last);
    }
};

void (WINAPI *prices)(P, P, P);
void WINAPI on_prices(P flag, P list, P callback) {
    const bool first_prices = __builtin_return_address(0) == image + 0x1489448 && callback == image + 0xdacc60;
    Span timer{54, first_prices};
    prices(flag, list, callback);
}

// Keep all waits, job counts, callback order and shared context intact.
// Tag = count, old grain, new grain.
template<int kind, unsigned caller>
struct CountryRange {
    using Desc = v3::growth::Desc;
    static inline void (WINAPI *original)(Desc*, P, P, P, P);
    static void WINAPI run(Desc* d, P job, P a, P b, P source) {
        if (__builtin_return_address(0) != image + caller || !d || v3::mp_state::role_relaxed(image) != 0u)
            return original(d, job, a, b, source);
        Desc work = *d;
        if constexpr (kind == 56 || kind == 103) {
            const auto base = reinterpret_cast<uintptr_t>(image);
            if (!v3::growth::price_job(base, base + caller, d, job, source, kind == 103))
                return original(d, job, a, b, source);
        }
        if (kind == 56 ? spread_prices : kind == 103 ? spread_markets : spread_countries)
            work.grain = v3::growth::country_grain(*d, kind == 103);
        const int tag = (d->end & 32767) << 16 | (d->grain & 255) << 8 | (work.grain & 255);
        Span timer{kind, tag};
        original(work.grain != d->grain ? &work : d, job, a, b, source);
    }
};

void (WINAPI *parallel)(Byte*, P, P);
void WINAPI on_parallel(Byte* task, P context, P result) {
    if (__builtin_return_address(0) != image + 0x14803b7 || !task)
        return parallel(task, context, result);
    const auto key = v3::prediction::load<uintptr_t>(task + 8) - reinterpret_cast<uintptr_t>(image);
    switch (key) {
        case 0x5c73650: case 0x5c744c0: case 0x5c76310: case 0x5c76ff0:
        case 0x5c77980: case 0x5c877a0: case 0x5c87bc0: case 0x5c880c0: case 0x5c881e0: {
            Span timer{26, static_cast<int>(key)};
            return parallel(task, context, result);
        }
        default: return parallel(task, context, result);
    }
}

P (WINAPI *invest)(P);
P WINAPI on_invest(P country) {
    const auto site = __builtin_return_address(0);
    if (site != image + 0x9fd315 && site != image + 0x9bbec2) return invest(country);
    Span timer{20, site == image + 0x9fd315 ? 62 : 63};
    return invest(country);
}

void (WINAPI *select_priority)(P);
void WINAPI on_priority(P country) {
    const auto site = __builtin_return_address(0);
    if (site != image + 0x1680005 && site != image + 0x9bbd24 && site != image + 0x9bbf38)
        return select_priority(country);
    Span timer{20, site == image + 0x1680005 ? 64 : 65};
    select_priority(country);
}

void (WINAPI *command)(P, unsigned, int);
void WINAPI on_command(P cmd, unsigned id, int nested) {
    if (nested || (id != 0x308a && id != 0x5b22)) return command(cmd, id, nested);
    Span timer{id == 0x308a ? 32 : 33, 0};
    command(cmd, id, nested);
}

P (WINAPI *access_state)(P, int, int, P);
P WINAPI on_access(P state, int mode, int flag, P source) {
    const auto site = __builtin_return_address(0);
    if (site != image + 0x23dc902 && site != image + 0x1097d28)
        return access_state(state, mode, flag, source);
    Span timer{site == image + 0x23dc902 ? 16 : 34, 0};
    return access_state(state, mode, flag, source);
}

void (WINAPI *render_check)();
void WINAPI on_render_check() {
    const auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                      reinterpret_cast<uintptr_t>(image);
    if (site < 0x1464e98 || site > 0x14656dc) return render_check();
    Span timer{37, static_cast<int>(site)};
    render_check();
}

void (WINAPI *pop_update)(P, P, P);
void WINAPI on_pop_update(P pop, P delta, P context) {
    const auto site = __builtin_return_address(0);
    if (site != image + 0xe6c794 && site != image + 0xe873be && site != image + 0xe873cf)
        return pop_update(pop, delta, context);
    Span timer{20, site == image + 0xe6c794 ? 70 : site == image + 0xe873be ? 76 : 77};
    pop_update(pop, delta, context);
}

void (WINAPI *refresh_building)(P);
void WINAPI on_refresh_building(P country) {
    if (!country) return refresh_building(country);
    const auto p = static_cast<const Byte*>(country);
    const bool empty = !v3::prediction::load<int>(p + 0xd9c) &&
                       !v3::prediction::load<int>(p + 0x324) &&
                       !v3::prediction::load<int>(p + 0x298);
    Span timer{20, empty ? 82 : 83};
    refresh_building(country);
}

int (WINAPI *law_group)(P, P, P);
int WINAPI on_law_group(P context, P group, P breakdown) {
    if (__builtin_return_address(0) != image + 0x1492eae)
        return law_group(context, group, breakdown);
    Span timer{20, breakdown ? 106 : 105};
    return law_group(context, group, breakdown);
}

// Size on entry includes IDs which may not be scanned if the hash lookup misses.
template<int first, unsigned move, unsigned cleanup, unsigned size_at>
struct ErasePop {
    static inline void (WINAPI *original)(Byte*, P);
    static void WINAPI run(Byte* owner, P pop) {
        auto site = __builtin_return_address(0);
        if (!owner || (site != image + move && site != image + cleanup))
            return original(owner, pop);
        const int n = v3::prediction::load<int>(owner + size_at);
        Span timer{20, first + 3 * (site == image + cleanup) + (n >= 32) + (n >= 256)};
        original(owner, pop);
    }
};

P (WINAPI *pop_change)(P, P);
P WINAPI on_pop_change(P ctx, P input) {
    const auto site = __builtin_return_address(0);
    const bool jobs = site == image + 0xbc24f0;
    if (!jobs && site != image + 0xe6c786 && site != image + 0xe6c89f &&
        site != image + 0xe6c942 && site != image + 0xe7de7b) return pop_change(ctx, input);
    Span timer{20, jobs ? 71 : 72};
    return pop_change(ctx, input);
}

int (WINAPI *condition)(P, P);
int WINAPI on_condition(P cv, P lock) {
    const auto caller = __builtin_return_address(0);
    const bool app = caller == image + 0x3c80a4f && cv == image + 0x543abb0 && lock == image + 0x543ab60;
    const bool render = caller == image + 0x3c80c3f && cv == image + 0x543ab10 && lock == image + 0x543aac0;
    if (!app && !render) return condition(cv, lock);
    Span timer{app ? 12 : 13, 0};
    return condition(cv, lock);
}

void (WINAPI *update_ui)(Byte*);
void WINAPI on_update_ui(Byte* handler) {
    if (!handler || __builtin_return_address(0) != image + 0x23dc937)
        return update_ui(handler);
    const int before = v3::prediction::load<int>(handler + 0xcc);
    Span timer{75, 0};
    update_ui(handler);
    timer.tag = before != v3::prediction::load<int>(handler + 0xcc);
}

// Extra traversal counters are opt-in. Read the same sizes as the engine,
// and publish once per root instead of touching a clock in each widget.
thread_local unsigned* traversal;
Byte (WINAPI *widget)(P, P, P, P, unsigned, P);
Byte WINAPI on_widget(P manager, P item, P args, P contexts, unsigned flags, P out) {
    const auto site = __builtin_return_address(0);
    const Byte changed = widget(manager, item, args, contexts, flags, out);
    if (traversal && (site == image + 0x38d674c || site == image + 0x38d6487)) {
        ++traversal[0];
        traversal[1] += changed != 0;
    }
    return changed;
}
Byte (WINAPI *bindings)(P, P, Byte*, P, P, P);
Byte WINAPI on_bindings(P data, P item, Byte* list, P args, P contexts, P scratch) {
    if (traversal) {
        const auto site = __builtin_return_address(0);
        const int group = site == image + 0x38d6215 ? 0 : site == image + 0x38d623c ? 1 :
                          site == image + 0x38d62a7 ? 2 : -1;
        if (group >= 0) {
            const int n = v3::prediction::load<int>(list + 0xc);
            ++traversal[2];
            if (n <= 0) ++traversal[3];
            else {
                traversal[4 + group] += n;
                const auto ordinal = traversal[2] - traversal[3] - 1;
                const auto begin = now();
                const auto result = bindings(data, item, list, args, contexts, scratch);
                const auto end = now();
                if (traversal[7])
                    record_stage(105, (ordinal << 2) | group, begin, end);
                if (end - begin >= slow / 10)
                    record_stage(104, (ordinal << 2) | group, begin, end);
                return result;
            }
        }
    }
    return bindings(data, item, list, args, contexts, scratch);
}

// Profile the full getter dispatch, including argument conversion. Never
// record widget addresses, text, or data pointers from a save.
using Eval = Byte (WINAPI*)(Byte*, P, P, P);
Eval getter, localize, convert;
template<int kind> Byte WINAPI evaluate(Byte* call, P context, P output, P args) {
    const auto dispatch = kind == 98 ? getter : kind == 99 ? localize : convert;
    if (!traversal || !call) return dispatch(call, context, output, args);
    const auto caller = __builtin_return_address(0);
    if (kind == 99 && caller != image + 0x38d53a7) return dispatch(call, context, output, args);
    unsigned id = 0;
    if constexpr (kind == 98) {
        const auto type = v3::prediction::load<unsigned>(call + 0x20);
        if (type == 1 || type == 2) {
            const auto rva = v3::prediction::load<uintptr_t>(call + 0x28) - uintptr_t(image);
            if (rva >= 0x1000 && rva < 0x456f000) id = rva;
        }
    }
    if constexpr (kind == 102) id = v3::prediction::load<unsigned>(call + 0xc);
    const auto start = now();
    const Byte result = dispatch(call, context, output, args);
    const auto end = now();
    if (traversal[7]) record_stage(kind == 98 ? 106 : kind == 99 ? 107 : 108, id, start, end);
    if (end - start >= slow / 20) record_stage(kind, id, start, end);
    return result;
}

template<int slot, unsigned ret> struct Generator {
    static inline void (WINAPI *original)(Byte*);
    static void WINAPI run(Byte* args) {
        const auto caller = __builtin_return_address(0);
        int index = slot;
        if (slot == 55 && caller == image + 0x2537918) index = 57;
        else if (slot == 55 && caller == image + 0x2537a68) index = 58;
        else if (caller != image + ret) return original(args);
        Byte* list = v3::prediction::load<Byte*>(args);
        Span timer{100, 0};
        if constexpr (slot == 55) {
            const unsigned flag = __atomic_load_n(image + 0x5c408cd, __ATOMIC_ACQUIRE);
            const auto access = __atomic_load_n(image + 0x54658c8, __ATOMIC_ACQUIRE);
            // The original interface lock sets TLS slot 0 on its own thread.
            const Byte* table;
            asm volatile("movq %%gs:0x58, %0" : "=r"(table));
            const auto tls = table ? v3::prediction::load<Byte*>(table) : nullptr;
            const int held = tls && tls[0x5b70] == 1;
            const auto packed = (held << 24) | (index << 16) | (access << 8) | flag;
            record_stage(101, packed, timer.start, timer.start);
        }
        original(args);
        const auto n = v3::prediction::load<unsigned>(list + 0xc);
        timer.tag = n > 0xffffffu ? -1 : (index << 24) | int(n);
    }
};

void (WINAPI *update_root)(P, P, unsigned short, P);
void WINAPI on_update_root(P manager, P root, unsigned short frame, P out) {
    const auto site = __builtin_return_address(0);
    const bool main = site == image + 0x38cfe8b || site == image + 0x38cfeae;
    unsigned counts[8]{};
    struct Scope {
        unsigned* outer = traversal;
        ~Scope() { traversal = outer; }
    } scope;
    traversal = main && widget ? counts : nullptr;
    if (traversal && site == image + 0x38cfe8b) {
        static thread_local unsigned sample;
        counts[7] = ++sample % 31 == 0;
    }
    if (!main && site != image + 0x252394e) return update_root(manager, root, frame, out);
    Span timer{81, main ? int(site == image + 0x38cfeae) : 2};
    if (!main) return update_root(manager, root, frame, out);
    ULONG64 before = 0, after = 0;
    const bool ok = QueryThreadCycleTime(GetCurrentThread(), &before);
    update_root(manager, root, frame, out);
    const bool valid = ok && QueryThreadCycleTime(GetCurrentThread(), &after) && after - before <= INT_MAX;
    const auto end = now();
    record_stage(85, valid ? int(after - before) : -1, timer.start, end);
    if (traversal)
        for (int i = 0; i < 7; ++i) record_stage(86 + i, counts[i], timer.start, end);
}

void (WINAPI *markers)(Byte*);
void WINAPI on_markers(Byte* handler) {
    if (__builtin_return_address(0) != image + 0x2522e2b) return markers(handler);
    Span timer{93, 0};
    markers(handler);
    for (int i = 0; i < 64; ++i) {
        const auto n = v3::prediction::load<unsigned>(handler + 0x14 + 0x18 * i);
        if (n > 0xffffff) { timer.tag = -1; return; }
        if (n > (timer.tag & 0xffffffu)) timer.tag = (i << 24) | n;
    }
}

void (WINAPI *wait)(P);
void WINAPI on_wait(P p) {
    const auto caller = __builtin_return_address(0);
    if (caller == image + 0x282b0c1) {
        Span timer{95, 0};
        return wait(p);
    }
    const bool before = caller == image + 0x23dcaac;
    if (caller == image + 0x239e8cc || caller == image + 0x239e852 || caller == image + 0x239e9d2 ||
        caller == image + 0x282b5c6 || caller == image + 0x282b5ef || caller == image + 0x282b614 ||
        caller == image + 0x282b642 || caller == image + 0x282b6a5 || caller == image + 0x239d93b) {
        Span timer{82, int(static_cast<Byte*>(caller) - image)};
        return wait(p);
    }
    if (!before && caller != image + 0x3c80adb) return wait(p);
    Span timer{before ? 14 : 15, 0};
    wait(p);
}

std::atomic<unsigned> g_access_hooks_skipped{0};

bool skip_access_hooks_env() noexcept {
    char buf[8]{};
    const DWORD n = GetEnvironmentVariableA("V3PERF_SKIP_ACCESS_HOOKS", buf, sizeof(buf));
    return n == 1u && buf[0] == '1';
}

bool access_hook_claimed(const void* target) noexcept {
    V3MF_HookInfo info{};
    info.struct_size = sizeof(info);
    return v3_hook_query(target, &info) == V3MF_OK;
}

void note_access_hook_skipped(unsigned rva, const char* cause) noexcept {
    g_access_hooks_skipped.fetch_add(1u, std::memory_order_relaxed);
    char detail[96]{};
    std::snprintf(detail, sizeof(detail), "rva=0x%x cause=%s", rva, cause);
    v3::diag::mirror_to_host_log(v3::diag::kHostLogWarn, "stages", "access_hook_skipped", 0, detail);
}

template<class T, size_t N> bool watch(unsigned rva, const char (&bytes)[N], T wrapper, T& original) {
    return !std::memcmp(image + rva, bytes, N - 1) &&
           MH_CreateHook(image + rva, reinterpret_cast<P>(wrapper),
                         reinterpret_cast<P*>(&original)) == MH_OK;
}
template<class T, size_t N> bool watch(unsigned rva, const char (&bytes)[N]) {
    return watch(rva, bytes, T::run, T::original);
}
template<class T, size_t N> bool watch_optional_access(unsigned rva, const char (&bytes)[N],
                                                       T wrapper, T& original) {
    if (skip_access_hooks_env()) {
        note_access_hook_skipped(rva, "env_skip");
        return true;
    }
    if (access_hook_claimed(image + rva)) {
        note_access_hook_skipped(rva, "already_claimed");
        return true;
    }
    if (std::memcmp(image + rva, bytes, N - 1) != 0) return false;
    const MH_STATUS st = MH_CreateHook(image + rva, reinterpret_cast<P>(wrapper),
                                       reinterpret_cast<P*>(&original));
    if (st == MH_OK) return true;
    if (st == MH_ERROR_ALREADY_CREATED) {
        note_access_hook_skipped(rva, "already_created");
        return true;
    }
    return false;
}
} // namespace

unsigned stages_access_hooks_skipped() noexcept {
    return g_access_hooks_skipped.load(std::memory_order_relaxed);
}

bool prepare_stages_access_hooks(Byte* base) {
    image = base;
    g_access_hooks_skipped.store(0u, std::memory_order_relaxed);
    return watch_optional_access(
               0x36af840,
               "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\xc6\x01\0\x48\x8d\x05\x74\x60\xdb\x01\x48\x89\x41\x08",
               on_access, access_state) &&
           watch_optional_access(
               0x36af950,
               "\x40\x53\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\x0d\x10\x14\x5c\x02\x48\x8b\x01\x80\x7b\x20\x00\x74",
               Stage<53, 0x23dc948, void, P>::run, Stage<53, 0x23dc948, void, P>::original);
}

bool prepare_stages(Byte* base, unsigned mode, long long hz) {
    g_access_hooks_skipped.store(0u, std::memory_order_relaxed);
    if (!prepare_ai(base, mode)) return false;
    constexpr char range_head[] = "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac";
    image = base;
    spread_countries = mode & v3::feature::country_grain;
    spread_prices = mode & v3::feature::pricing_grain;
    spread_markets = mode & v3::feature::market_grain;
    slow = hz / 4000;
    filter_pulses = mode & v3::feature::pulse_filter;
    apply_rates = mode & v3::feature::fast_rate;
    const bool wait_in_use = mode & (v3::feature::wait | v3::feature::quick_wait);
    if (mode & v3::feature::widget_counts) {
        const bool ready =
            !std::memcmp(base + 0x3d6e44b, "\x83\xf8\x02\x75\x19\x48\x8b\x43\x28", 9) &&
            !std::memcmp(base + 0x3d6ebfe, "\xe8\xed\xf7\xff\xff", 5) &&
            !std::memcmp(base + 0x38d542b, "\xe8\x30\x97\x49\0", 5) &&
            v3::prediction::load<Byte*>(base + 0x4ae1910) == base + 0x39aec20 &&
            watch(0x3d6db70, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x48\x89\x48\x08\x55\x41\x54\x41\x55", evaluate<102>, convert) &&
            watch(0x3d6e3f0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\x6c\x24", evaluate<98>, getter) &&
            watch(0x39aec20, "\x48\x89\x5c\x24\x10\x57\x48\x81\xec\xb0\0\0\0\x49\x8b\xf9\x48\x8b\xc2\x48\x8b\xd9\x48\x8d", evaluate<99>, localize) &&
            !std::memcmp(base + 0x282aeb8, "\xe8\x63\x4c\x08\0", 5) &&
            !std::memcmp(base + 0x1a9b2d6, "\xe8\x05\x01\0\0", 5) &&
            !std::memcmp(base + 0x1a9b37c, "\xe8\x5f\0\0\0", 5) &&
            !std::memcmp(base + 0x28afb59, "\xe8\xa2\x29\0\0", 5) &&
            watch(0x28b2500, "\x48\x8b\xc4\x48\x89\x58\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x28\xff\xff", on_fleet, update_fleet) &&
            watch(0x28afb20, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x40\xc5\xf8\x29\x74\x24\x30", on_map_move, map_move) &&
            watch(0x1a9b3e0, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x48\x89\x4c\x24\x08\x57\x48\x83\xec", on_map_lookup, map_lookup) &&
            v3::prediction::load<Byte*>(base + 0x4852e20) == base + 0x1e46660 &&
            watch(0x1d60ea0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48\x8d\x05\xba\x14\xf5\x03\x48\x89", on_clear_registry, clear_registry) &&
            watch(0x1e46660, "\x48\x83\xec\x48\x48\x8b\x0d\x15\x61\xe6\x03\xc7\x44\x24\x58\0\x00\x00\x00\x48\x85\xc9\x75\x37", on_clear_country, clear_country) &&
            watch<Stage<229, 0x9a8ed3, P, P, unsigned>>(0x1d918c0, "\x48\x89\x5c\x24\x20\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac") &&
            watch<Stage<230, 0x1df7a97, void, P, P, int64_t, P, int64_t, Byte>>(0x1ebd150, "\x40\x56\x57\x41\x56\x41\x57\x48\x83\xec\x48\x4d\x8b\xf9\x49\x8b\xf8\x4c\x8b\xf2\x48\x8b\xf1\x49") &&
            watch<Stage<231, 0x1df7bf7, P, P, P, P>>(0x1d95db0, "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x70\x18\x48\x89\x78\x20\x55\x41\x56\x41\x57\x48\x8d\x68\xc8") &&
            watch<Stage<232, 0x1df7c34, P, P, P, P, P, P, P, P, P>>(0x1e28260, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x48\x89\x4c\x24\x08\x55\x41\x56\x41") &&
            watch<Stage<221, 0x1df7640, int, P, P>>(0x1df7750, "\x48\x89\x54\x24\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xc8\xef\xff") &&
            !std::memcmp(base + 0x1df7944, "\xe8\x37\x20\xfe\xff\x44\x8b\xa3\x74\x14\0\0\x44\x03\xa3\x68\x14\0\0", 19) &&
            !std::memcmp(base + 0x1dd99fd, "\xe8\x0e\0\0\0", 5) &&
            watch(0x1dd9980, "\x40\x53\x48\x83\xec\x40\x48\x8d\x99\x58\x14\0\0\x48\x89\x5c\x24\x20\x48\x89\x4c\x24\x28\x48", on_read_row, read_row) &&
            watch(0x1dd9a10, "\x48\x89\x5c\x24\x10\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec", on_refresh_row, refresh_row) &&
            watch<Stage<224, 0x25355b8, void, P, P, P>>(0x2547700, "\x40\x53\x56\x57\x41\x54\x41\x57\x48\x83\xec\x30\x8b\x42\x0c\x4d\x8b\xe0\x83\xe8\x01\x48\x8b\xf2") &&
            watch<Stage<225, 0x252251c, void, P, P, P>>(0x2545e10, "\x40\x53\x56\x57\x41\x54\x41\x57\x48\x83\xec\x30\x8b\x42\x0c\x4d\x8b\xe0\x83\xe8\x01\x48\x8b\xf2") &&
            watch<Generator<37, 0x25355a8>>(0x2535620, "\x48\x89\x5c\x24\x18\x48\x89\x74\x24\x20\x41\x56\x48\x83\xec\x30\x83\x3d\x91\x02\xf3\x02\x01\x4c") &&
            watch<Generator<40, 0x2521a17>>(0x2530cc0, "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x68\x18\x48\x89\x70\x20\x57\x41\x54\x41\x55\x41\x56\x41\x57") &&
            watch<Generator<50, 0x2522106>>(0x2531410, "\x48\x89\x5c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd0\x48\x81\xec") &&
            watch<Generator<51, 0x252216f>>(0x25317a0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd0\x48\x81\xec") &&
            watch<Generator<55, 0x25357d8>>(0x2535850, "\x40\x53\x57\x41\x54\x41\x56\x41\x57\x48\x83\xec\x30\x48\x8b\xd9\xc7\x44\x24\x20\x00\x00\x00\x00") &&
            watch<Generator<56, 0x2535a68>>(0x2535ae0, "\x48\x89\x5c\x24\x18\x57\x48\x83\xec\x40\x48\x8b\xd9\xc7\x44\x24\x20\x00\x00\x00\x00\x48\x8b\x0d") &&
            v3::prediction::load<Byte*>(base + 0x4af9218) == base + 0x3afe960 &&
            watch<Stage<219, 0x282ab8c, P, P, unsigned>>(0x3afe960, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x83\xec\x20\x8b\xf2\x48\x8b") &&
            watch<Stage<220, 0x3afe9c5, void, P>>(0x3b47060, "\x48\x85\xc9\x0f\x84\xd0\x01\0\0\x53\x48\x83\xec\x20\x48\x89\x6c\x24\x30\x48\x8b\xd9\x48\x89") &&
            watch(0x38d6110, "\x48\x89\x5c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56", on_widget, widget) &&
            watch(0x38d52b0, "\x48\x89\x5c\x24\x10\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x4c\x24\x08\x55\x56\x57\x41", on_bindings, bindings);
        if (!ready) return false;
    }
    return !std::memcmp(base + 0x16194d3, "\x49\x63\x47\x0c\x83\xf8\x39", 7) &&
           !std::memcmp(base + 0x16e1ec3, "\xe8\xb8\x75\xf3\xff", 5) &&
           !std::memcmp(base + 0x3c80a4a, "\xe8\x5d\x10\x79\0", 5) &&
           !std::memcmp(base + 0x3c80c3a, "\xe8\x6d\x0e\x79\0", 5) &&
           !std::memcmp(base + 0x3e1fbb0, "\xe9\x8b\xd8\x55\xfe", 5) &&
           !std::memcmp(base + 0xe7bbfb, "\xe8\x90\x0c\0\0", 5) &&
           !std::memcmp(base + 0xbcd7ef, "\xe8\x4c\x08\0\0", 5) &&
           !std::memcmp(base + 0xbce1b1, "\xe8\x2a\x8c\xce\0", 5) &&
           !std::memcmp(base + 0xbce19d, "\xf7\xf1\x85\xd2\x75\x13", 6) &&
           !std::memcmp(base + 0xe79b5c, "\xe8\x6f\xc1\xfe\xff", 5) &&
           !std::memcmp(base + 0xe77936, "\xe8\x95\xe3\xfe\xff", 5) &&
           !std::memcmp(base + 0xe78f63, "\xe8\xa8\xbe\x13\0", 5) &&
           !std::memcmp(base + 0xe778a6, "\xe8\x65\xd5\x13\0", 5) &&
           !std::memcmp(base + 0xe65dae, "\x41\x8b\x89\x6c\x01\0\0", 7) &&
           !std::memcmp(base + 0xfb4ee6, "\x41\x8b\x89\xe4\x01\0\0", 7) &&
           watch<ErasePop<107, 0xe79b61, 0xe7793b, 0x16c>>(0xe65cd0, "\x48\x89\x5c\x24\x10\x8b\x42\x08\x4c\x8b\xc9\x48\x63\x99\x0c\x01\0\0\x4c\x8b\x99\x00\x01\x00") &&
           watch<ErasePop<113, 0xe78f68, 0xe778ab, 0x1e4>>(0xfb4e10, "\x40\x53\x48\x83\xec\x20\x8b\x42\x08\x4c\x8b\xc9\x48\x63\x59\x44\x4c\x8b\x59\x38\x8b\xc8\xc1\xe9") &&
           watch(0xe7c890, "\x48\xc7\x01\0\0\0\0\x4c\x8b\xc9\x3b\x15\x78\x82\xdc\x04\x0f\x8d\xcb\x00\x00\x00\x4c\x8b", on_rate, rate) &&
           watch(0x1619480, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x48\x89\x48\x08\x55\x41\x54\x41\x55", on_action, action) &&
           watch(0xbce040, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x54\x41\x55\x41\x56\x41\x57", on_person, person) &&
           watch(0x18b6de0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x30\x83\x3d\xd2\xea\xba\x03\x00\x49\x8b", on_pulse, pulse) &&
           watch<Stage<4, 0xcb4230, void, P>>(0xbcd490, "\x40\x53\x56\x41\x56\x48\x83\xec\x30\x8b\xb1\x24\x01\0\0\x48\x8b\xd9\x83\xee\x01\x4c\x63\xf6") &&
           watch<Stage<5, 0xbce607, void, P, P, P, P, P>>(0xbe9680, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac") &&
           watch<Stage<6, 0, void, Byte>>(0x1567710, "\x88\x4c\x24\x08\x53\x56\x57\x48\x83\xec\x70\x48\x8d\x35\x5f\x7c\x74\x04\x83\x3d\x9f\xe1\xef\x03") &&
           watch<Stage<7, 0xe6bc8e, void, P>>(0xe6cbd0, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x30\x83\x3d\xdd\x8c") &&
           watch<Stage<8, 0xe6bc97, void, P>>(0xe6bef0, "\x40\x55\x53\x56\x57\x41\x54\x41\x57\x48\x8d\x6c\x24\xd1\x48\x81\xec\xb8\x00\x00\x00\x48\x8b\xf9") &&
           watch<Stage<9, 0xe6bca0, void, P>>(0xe6c580, "\x4c\x8b\xdc\x55\x56\x41\x54\x41\x57\x49\x8d\x6b\xa1\x48\x81\xec\xd8\x00\x00\x00\x33\xf6\x4c\x8b") &&
           watch(0x4411aac, "\x40\x53\x48\x83\xec\x20\xff\x4a\x4c\x48\x8b\xda\xc7\x42\x48\xff\xff\xff\xff\x48\x83\xc1\x08\x48", on_condition, condition) &&
           !std::memcmp(base + 0x23dc92d, "\x48\x8b\x4d\x20\x48\x8b\x01\xff\x50\x10", 10) &&
           v3::prediction::load<Byte*>(base + 0x48845a0) == base + 0x239d620 &&
           !std::memcmp(base + 0x239e994, "\x48\x89\x86\xcc\0\0\0", 7) &&
           watch(0x239d620, "\x48\x8b\xc4\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x18\xff", on_update_ui, update_ui) &&
           watch<Stage<76, 0x239e88d, void, P>>(0x38cfe00, "\x40\x53\x55\x56\x57\x41\x56\x41\x57\x48\x81\xec\x98\0\0\0\x48\x8b\xf9\x66\xff\x81\xbc\x04") &&
           watch<Stage<77, 0x239e8c4, void, P, float>>(0x39403f0, "\x48\x85\xc9\x0f\x84\x1c\x02\0\0\x48\x8b\xc4\x56\x48\x83\xec\x70\x48\x89\x58\x10\x48\x8b\xf1") &&
           watch<Stage<78, 0x239e8a4, void, P, P>>(0x2522b70, "\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x98\xef\xff") &&
           watch<Stage<79, 0x239e919, void, P>>(0x282b550, "\x4c\x8b\xdc\x57\x48\x83\xec\x50\x80\xb9\xe0\x0a\0\0\0\x48\x8b\xf9\x0f\x84\x79\x01\x00\x00") &&
           watch<Stage<80, 0x239e82c, void, P, P, float>>(0x282a600, "\x48\x8b\xc4\x48\x89\x58\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x68\xa1\x48\x81") &&
           v3::prediction::load<Byte*>(base + 0x4883088) == base + 0x23d63b0 &&
           watch<Stage<84, 0x239e7a7, void, P, P, P, P, P, P, P>>(0x23c3bb0, "\x40\x53\x55\x57\x41\x56\x41\x57\x48\x83\xec\x40\x65\x48\x8b\x04\x25\x58\x00\x00\x00\x4c\x8b\xf2") &&
           watch<Stage<83, 0, void, P>>(0x23d63b0, "\x4c\x8b\x41\x10\x4d\x85\xc0\x74\x1b\x48\x8b\x41\x08\x49\x8b\xc8\xc5\xfa\x10\x90\x84\x00\x00\x00") &&
           !std::memcmp(base + 0x2522e26, "\xe8\xb5\xd3\xff\xff", 5) &&
           watch(0x25201e0, "\x48\x8b\xc4\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x68\xa8\x48", on_markers, markers) &&
           watch<Stage<96, 0x282ae7f, void, P, float>>(0x293f1b0, "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec") &&
           watch<Stage<97, 0x293f3e1, void, P>>(0x2942ca0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
           v3::prediction::load<Byte*>(base + 0x4803ae0) == base + 0x19d8320 &&
           watch<Stage<94, 0, void, P, float>>(0x19d1cb0, "\x40\x53\x48\x83\xec\x50\x48\x8b\x05\xb3\xf0\x29\x04\x48\x8b\xd9\xc5\xf8\x29\x74\x24\x40\xc5\xf8") &&
           watch(0x38d6550, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x70\xf9\xff\xff", on_update_root, update_root) &&
           (wait_in_use || watch(0x237d440, "\x40\x53\x48\x83\xec\x20\x48\x8b\x59\x18\x48\x85\xdb\x74\x73\x8b\x43\x60\x83\xf8\x02\x74\x6b\x33", on_wait, wait)) &&
           !std::memcmp(base + 0xfe1e13, "\xba\x8a\x30\0\0\xe9\x53\x5e\x0b\0", 10) &&
           !std::memcmp(base + 0xceaef3, "\xba\x22\x5b\0\0\xe9\x73\xcd\x3a\0", 10) &&
           !std::memcmp(base + 0x15fb596, "\xe8\xd5\x42\xf5\xff", 5) &&
           watch(0x1097c70, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd0\x48", on_command, command) &&
           prepare_stages_access_hooks(base) &&
           watch<Stage<35, 0x1097f1b, void, P>>(0x1464db0, "\x48\x8b\xc4\x48\x89\x58\x18\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") &&
           watch<Stage<36, 0x1097f5b, void, P, P, P>>(0x1567590, "\x48\x89\x6c\x24\x10\x4c\x89\x44\x24\x18\x56\x57\x41\x56\x48\x83\xec\x20\x48\x8b\xea\x4c\x8d\x81") &&
           watch(0x147be00, "\x48\x81\xec\xa8\0\0\0\x80\x3d\xbf\x45\x7c\x04\0\x74\x0d\x80\x3d\x5d\xe7\xfb\x03\x00\x74", on_render_check, render_check) &&
           watch<Stage<38, 0x36afb0a, void>>(0x36af660, "\x40\x53\x48\x83\xec\x20\x48\x8d\x0d\xeb\xdd\xd9\x01\xff\x15\xd5\x01\xec\x00\x48\x8d\x0d\x26\xda") &&
           watch<Stage<39, 0x1480483, void, P, P>>(0x15d9be0, "\x40\x56\x41\x55\x41\x57\x48\x83\xec\x30\x48\x8b\x41\x18\x48\x8b\x71\x10\x4c\x8b\x69\x08\x48\x2b") &&
           watch<Stage<40, 0x1480483, void, P, P>>(0xf89bc0, "\x48\x89\x74\x24\x20\x41\x56\x48\x83\xec\x20\x48\x8b\x41\x18\x48\x8b\x71\x10\x4c\x8b\x72\x08\x48") &&
           watch(0xe7db70, "\x48\x89\x54\x24\x10\x55\x53\x56\x57\x41\x54\x41\x57\x48\x8d\x6c\x24\xd1\x48\x81\xec\xa8\x00\x00", on_pop_update, pop_update) &&
           watch<Stage<41, 0x14654bd, void, P>>(0x8e8f00, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xb0\x48\x81\xec") &&
           watch<CountryRange<42, 0x8e924c>>(0x99b360, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x81") &&
           watch<Stage<43, 0x8e92af, void, P>>(0x8eed00, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\x6c\x24") &&
           watch<CountryRange<44, 0x8eedc6>>(0x99c180, range_head) &&
           watch<CountryRange<45, 0x8eee94>>(0x99c3e0, range_head) &&
           watch<CountryRange<46, 0x8eef62>>(0x99c640, range_head) &&
           watch<CountryRange<47, 0x8ef030>>(0x99c8a0, range_head) &&
           watch<CountryRange<48, 0x8ef0fe>>(0x99cb00, range_head) &&
           watch<CountryRange<49, 0x8ef1cc>>(0x99cd60, range_head) &&
           watch<Stage<50, 0x1464f81, void, Byte>>(0x14893d0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x30\x83\x3d\xe2\xc4\xfd\x03\x02\x0f\xb6") &&
           watch<Stage<51, 0x14ec87a, int, P, P>>(0x1575070, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec\x48\x81\xec\x80\x00") &&
           watch<Stage<52, 0x14ec8ab, void, P>>(0x14ee2b0, "\x48\x8b\xc4\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x98\xfe") &&
           !std::memcmp(base + 0x1489443, "\xe8\x58\0\0\0", 5) &&
           !std::memcmp(base + 0x148957c, "\xe8\x1f\x77\x02\0", 5) &&
           watch(0x14894a0, "\x48\x89\x5c\x24\x10\x48\x89\x7c\x24\x20\x4c\x89\x44\x24\x18\x55\x48\x8d\x6c\x24\xa9\x48\x81\xec", on_prices, prices) &&
           watch<CountryRange<56, 0x1489581>>(0x14b0ca0, range_head) &&
           !std::memcmp(base + 0x14896bc, "\xe8\x3f\x78\x02\0", 5) &&
           watch<CountryRange<103, 0x14896c1>>(0x14b0f00, range_head) &&
           watch<Stage<55, 0, void, P, P, P>>(0x14895e0, "\x48\x89\x5c\x24\x10\x48\x89\x7c\x24\x20\x4c\x89\x44\x24\x18\x55\x48\x8d\x6c\x24\xa9\x48\x81\xec") &&
           watch<Stage<186, 0x8e900b, void, P>>(0x903370, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
           watch<Stage<187, 0x8e9013, void, P>>(0x9030e0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\xac\x24") &&
           watch<Stage<188, 0x8e901d, void, P, Byte>>(0x902760, "\x4c\x8b\xdc\x49\x89\x5b\x10\x49\x89\x6b\x20\x56\x57\x41\x56\x48\x81\xec\x90\x00\x00\x00\x0f\xb6") &&
           watch<Stage<189, 0x8e9088, void, P>>(0x902990, "\x48\x89\x5c\x24\x10\x56\x48\x83\xec\x30\x83\x3d\x27\x2f\xb6\x04\x00\x48\x8b\xf1\x48\x8b\x1d\x45") &&
           watch<Stage<190, 0x8e9090, void, P>>(0x903620, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x81\xec\xb0\x00\x00\x00\x48\x8b\xe9") &&
           watch<Stage<191, 0x8e909a, void, P, Byte>>(0x92bb10, "\x4c\x8b\xdc\x49\x89\x4b\x08\x53\x55\x48\x81\xec\x08\x01\x00\x00\x8b\x41\x18\x48\x8b\xe9\x49\x8d") &&
           watch<Stage<192, 0x8e90a2, void, P>>(0x90ac60, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\xac\x24\x60\xff") &&
           watch<Stage<193, 0x8e90aa, void, P>>(0x92c0a0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec") &&
           watch<Stage<194, 0x8e90b2, void, P>>(0x914bb0, "\x48\x89\x5c\x24\x20\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac") &&
           // Stage 195 includes 196. Pass RDX and R9 through as raw argument slots.
           watch<Stage<195, 0xe8733a, void, P, uintptr_t, P, uintptr_t, P, P>>(0xe869c0, "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56") &&
           watch<Stage<196, 0xe86c42, void, P, P>>(0xea1d20, "\x48\x89\x4c\x24\x08\x53\x55\x41\x55\x41\x57\x48\x83\xec\x48\x4c\x8b\xea\x48\x8b\xd9\xe8\xc6\x19") &&
           watch<Stage<197, 0xe873ad, void, P, P, P>>(0xe861b0, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x60\xf7\xff\xff") &&
           watch<Stage<198, 0xe8730f, void, P, P>>(0xe865a0, "\x40\x57\x41\x54\x41\x57\x48\x83\xec\x30\x4c\x8b\x79\x08\x48\x89\x5c\x24\x50\x48\x8b\xda\x48\x89") &&
           // Stage 200 tail-calls 0x148d1b0 and includes 201 and 202. Stage 202 includes 203 and 204.
           !std::memcmp(base + 0x902814, "\xe8\xe7\x14\x03\0", 5) &&
           !std::memcmp(base + 0x902822, "\xe8\x49\xdf\xb8\0", 5) &&
           !std::memcmp(base + 0x14907d0, "\xe8\x0b\x66\x44\xff", 5) &&
           !std::memcmp(base + 0x149080d, "\xe9\x9e\xc9\xff\xff", 5) &&
           !std::memcmp(base + 0x148dc7b, "\xe8\0\x25\0\0", 5) &&
           !std::memcmp(base + 0x148ddc4, "\xe8\x67\x57\0\0", 5) &&
           !std::memcmp(base + 0x149033d, "\xe8\xbe\x2a\0\0", 5) &&
           watch<Stage<199, 0x902819, P, P, P>>(0x933d00, "\x48\x89\x54\x24\x10\x53\x55\x56\x57\x41\x56\x48\x81\xec\xd0\0\0\0\x48\x8b\xfa\x48\x8b\xe9") &&
           watch<Stage<200, 0x902827, void, P, unsigned>>(0x1490770, "\x48\x89\x5c\x24\x08\x89\x54\x24\x10\x57\x48\x83\xec\x50\x48\x8b\xf9\x83\x3d\x40\x51\xfd\x03\x00") &&
           watch<Stage<201, 0x14907d5, P, P, P, P>>(0x8d6de0, "\x48\x89\x5c\x24\x08\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec") &&
           watch<Stage<202, 0x148dc80, int, P, P>>(0x1490180, "\x48\x89\x5c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xc0\xfd\xff\xff") &&
           watch<Stage<203, 0x148ddc9, P, P>>(0x1493530, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
           watch<Stage<204, 0x1490342, int, P, P>>(0x1492e00, "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x30\xff\xff\xff") &&
           !std::memcmp(base + 0x1492ea0, "\x4c\x8b\xc6\x48\x8b\x13\x49\x8b\xce\xe8\x32\xf1\xff\xff\x03\xf8", 16) &&
           watch(0x1491fe0, "\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41", on_law_group, law_group) &&
           watch<Stage<178, 0xdce231, Byte, P, P, P, P>>(0xdff3b0, "\x40\x53\x41\x57\x48\x83\xec\x38\x4d\x8b\xf9\x49\x8b\xd8\xe8\xad\x1f\x09\x00\x48\x8b\xd0\x48\x63") &&
           watch<Stage<179, 0xdce4c9, P, P, P, P>>(0xe87190, "\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c") &&
           watch<Stage<180, 0xe87321, void, P, P, P, P>>(0xe83730, "\x48\x89\x5c\x24\x20\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56") &&
           watch<Stage<181, 0xa40dd9, void, P, P>>(0xa39bd0, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x54\x41\x55\x41\x56\x41\x57") &&
           watch(0x918940, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xd0\xbf", on_refresh_building, refresh_building) &&
           watch<Stage<184, 0x918cbb, void, P, P>>(0x918870, "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x70\x48\x8b\xda\x48\x8b\xf9\x48\x8d\x4c\x24\x40\xe8\x26\x53") &&
           watch<Stage<185, 0x9188a1, void, P, P>>(0x8fdc50, "\x40\x53\x55\x56\x41\x56\x41\x57\x48\x83\xec\x40\x8b\x41\x10\x4c\x8b\xfa\x4c\x8b\x41\x08\x48\x8b") &&
           watch(0xdcdf90, "\x48\x8b\xc4\x48\x89\x58\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xb0\x48", on_pop_change, pop_change) &&
           watch(0x154f870, "\x48\x8b\xc4\x53\x55\x56\x57\x48\x83\xec\x68\x33\xed\x48\x8b\xf2\x39\x2d\x42\x60\xf1\x03\x48\x8b", on_strength, strength) &&
           watch<Stage<17, 0x37c0a77, Byte, P>>(0x3c80900, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x83\xec\x60\x48\x8b\xf9\x48") &&
           watch<Stage<18, 0, void, P>>(0x239f010, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x56\x48\x8d\x6c\x24\xb9\x48\x81\xec\xc0\x00") &&
           watch<Stage<19, 0, void, P>>(0x3c80b80, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\x01\x48\x8b\xf9\xff\x50\x38\x48\x8d\x0d\xc6\x9f") &&
           watch<Stage<21, 0x23dcafb, void, P>>(0x37c0a00, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x41\x56\x48\x81\xec\x90\x00\x00\x00") &&
           watch<WorkRange<22>>(0xe31330, "\x48\x83\xec\x38\x48\x8b\x41\x10\x48\x8b\x49\x08\x45\x0f\xb6\x09\x48\x89\x44\x24\x20\xe8\xc6\xd7") &&
           watch<WorkRange<23>>(0xe31170, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x41\x8b\x18\x41\x8b\x78\x04\x48\x8b") &&
           watch<Stage<24, 0, void, P, P, P, P>>(0xe31200, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x70\x48\x8b\x71\x08") &&
           watch<Stage<25, 0xa20d7d, void, P, P, P>>(0x9bbbc0, "\x4c\x8b\xdc\x4d\x89\x43\x18\x49\x89\x4b\x08\x56\x41\x54\x48\x81\xec\xe8\x00\x00\x00\x4c\x8b\x02") &&
           watch(0x147fa50, "\x4c\x89\x44\x24\x18\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x08\xfe\xff", on_parallel, parallel) &&
           watch<Stage<27, 0x14801e1, void, P, P>>(0x16b0220, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x54\x41\x56") &&
           watch<WorkRange<28>>(0x16eecc0, "\x48\x89\x5c\x24\x10\x4c\x89\x4c\x24\x20\x55\x57\x41\x56\x48\x83\xec\x30\xc5\xf8\x10\x41\x10\x41") &&
           watch<WorkRange<29>>(0x15d3c10, "\x4c\x8b\xdc\x49\x89\x53\x10\x55\x41\x54\x41\x55\x41\x57\x49\x8d\x6b\xa1\x48\x81\xec\xb8\x00\x00") &&
           watch<WorkRange<30>>(0x15d3df0, "\x4c\x8b\xdc\x49\x89\x53\x10\x55\x41\x54\x41\x55\x41\x57\x49\x8d\x6b\xa1\x48\x81\xec\xb8\x00\x00") &&
           watch<WorkRange<31>>(0xf841e0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57\x48\x83\xec\x70\xc5\xf8\x10\x41\x10\x41\x8b\x18") &&
           watch<Stage<160, 0xbc0aca, void, P, P>>(0xbbd2d0, "\x48\x89\x4c\x24\x08\x41\x54\x41\x57\x48\x83\xec\x28\x4c\x8b\x02\x4c\x8b\xf9\x48\x63\x42\x0c\x4d") &&
           watch<Stage<161, 0xbbf405, Byte, P, P, P, P>>(0xbbdf20, "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57") &&
           watch(0x9292a0, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x81\xec\x70\x01\x00\x00\x48", on_invest, invest) &&
           watch(0x1681e50, "\x40\x56\x48\x83\xec\x30\x8b\x41\x50\x48\x8b\xf1\xc7\x81\x50\x02\x00\x00\xff\xff\xff\xff\x48\x8d", on_priority, select_priority) &&
           watch<Stage<166, 0x9bbeae, Byte, P, P, P>>(0x8e3930, "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x56\x41\x57\x48\x83\xec\x60\x41\x0f\xb6\x40\x28\x49\x8b\xf0") &&
           watch<Stage<167, 0x167ff4c, void, P, P, P, P, P>>(0x16bc650, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x81") &&
           watch<Stage<168, 0x167fffd, void, P, P, P, P, P>>(0x16bc800, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x81") &&
           watch<Stage<169, 0x8e3e37, void, P, int>>(0x167fca0, "\x48\x8b\xc4\x48\x89\x58\x20\x89\x50\x10\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41");
}

void flush_actions(const wchar_t* path) {
    if (auto f = _wfopen(path, L"a")) {
        std::fprintf(f, "%lld", now());
        for (int i = 0; i < categories; ++i) {
            long long n = 0, ticks = 0;
            for (auto& lane : lanes) {
                n += lane.items[i].count.load(std::memory_order_relaxed);
                ticks += lane.items[i].ticks.load(std::memory_order_relaxed);
            }
            std::fprintf(f, ",%lld,%lld", n, ticks);
        }
        for (int i = 0; i < trials; ++i) {
            long long n = 0;
            for (auto& group : lanes) n += group.tests[i].load(std::memory_order_relaxed);
            std::fprintf(f, ",%lld", n);
        }
        std::fputc('\n', f);
        std::fclose(f);
    }
}
