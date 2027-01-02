#pragma once

#include "employment_candidates.hpp"

#include <cstddef>
#include <cstring>
#ifdef V3_PROFILE
#include "../ai/mp_unlock.hpp"
#include "../scheduling/mp_state.hpp"
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"
#include <MinHook.h>
#endif

namespace v3::employment_runtime {

// Only the prefixes used by the original adjustment loop. The array headers
// borrow native storage and must never escape this call.
struct Pop { unsigned char pad[0x44]; std::uint32_t workplace; };
struct Building { unsigned char pad[0x10]; std::uint32_t id; };
struct Person { unsigned char pad[0x28]; const Pop* pop; };
struct Job {
    unsigned char pad[0x10];
    std::int64_t current, target;
    unsigned char gap[0x10];
    const Building* owner;
};
template<class T>
struct View { T* const* data; int capacity, count; };
static_assert(sizeof(View<Person>) == 16 && offsetof(Person, pop) == 0x28 &&
              offsetof(Job, owner) == 0x30 && offsetof(Job, current) == 0x10);

enum class Outcome { invalid, idle, mismatch, stale, shadow, applied };
struct Sample {
    Outcome outcome{Outcome::invalid};
    unsigned full{}, kept{}, runs{};
    bool eligible{};
};

struct Worker {
    employment_candidates::Candidates<Person, Job> filter;
    bool running{};

    template<class Stable, class Original>
    Sample run(const void* people, const void* jobs, unsigned role, bool apply,
               Stable stable, Original original) {
        Sample result;
        auto fallback = [&](Outcome why) {
            original(people, jobs);
            return Sample{why};
        };
        if (running || role > 2 || !people || !jobs || people == jobs) return fallback(Outcome::invalid);
        running = true;
        struct Reset { bool& flag; ~Reset() { flag = false; } } reset{running};
        View<Person> p;
        View<Job> j;
        std::memcpy(&p, people, sizeof(p));
        std::memcpy(&j, jobs, sizeof(j));
        if (p.count < 0 || p.count > p.capacity || p.count > 8192 ||
            j.count < 0 || j.count > j.capacity || j.count > 512) return fallback(Outcome::invalid);
        if (!p.count || !j.count) return fallback(Outcome::idle);
        if (!p.data || !j.data || p.data == static_cast<const void*>(j.data))
            return fallback(Outcome::invalid);

        const bool commit = apply && !role;
        employment_candidates::Review review{!commit};
        unsigned consumed = 0;
        auto observe = [&](std::span<Person* const> subset, std::span<Job* const> run) {
            if (!result.runs && !stable()) result.outcome = Outcome::stale;
            if (result.outcome == Outcome::stale) return;
            if (run.data() != j.data + consumed) review.mismatch = true;
            consumed += static_cast<unsigned>(run.size());
            ++result.runs;
            if (commit) {
                const auto n = static_cast<int>(subset.size()), m = static_cast<int>(run.size());
                const View<Person> rows{subset.data(), n, n};
                const View<Job> group{run.data(), m, m};
                original(&rows, &group);
            }
        };
        const bool ok = filter.grouped({p.data, static_cast<unsigned>(p.count)},
                                       {j.data, static_cast<unsigned>(j.count)},
                                       observe, &review);
        if (result.outcome == Outcome::stale) return fallback(Outcome::stale);
        if (!ok) return fallback(review.mismatch ? Outcome::mismatch :
                                 review.idle ? Outcome::idle : Outcome::invalid);
        // No retry after a grouped write, even if the session changes.
        result.eligible = p.count > 512 && review.active >= 6;
        result.full = review.active * p.count;
        result.kept = review.kept;
        result.outcome = commit ? Outcome::applied : Outcome::shadow;
        if (!commit) {
            if (review.mismatch || consumed != static_cast<unsigned>(j.count))
                return fallback(Outcome::mismatch);
            original(people, jobs);
        }
        return result;
    }
};

#ifdef V3_PROFILE
using Original = void (WINAPI*)(const void*, const void*);
inline Original adjust{};
inline unsigned char* image{};
inline std::atomic<unsigned> option{};
inline std::atomic<bool> seen_mp{};
inline thread_local Worker worker;

using Count = std::atomic<unsigned long long>;
struct Totals {
    Count calls{}, native{}, invalid{}, idle{}, mismatch{}, stale{}, shadow{}, applied{}, other{};
    Count hits{}, full{}, kept{}, hit_full{}, hit_kept{}, runs{}, probe_ticks{}, native_ticks{};
};
inline Totals totals[4];
inline long long hz{};

inline unsigned role() {
    return v3::mp_state::role_acquire(image);
}

inline bool settled_solo() {
    // Never turn a transition back to role zero into permission to write.
    if (seen_mp.load() || session_reset::active_hotjoins.load() ||
        session_reset::generation() >= session_reset::history_size ||
        !__atomic_load_n(image + 0x5c9d6db, __ATOMIC_ACQUIRE)) return false;
    for (const auto& event : session_reset::history) {
        using Reset = session_reset::Reset;
        const auto why = static_cast<Reset>(event.load() & 0xff);
        if (why == Reset::hotjoin || why == Reset::resync) return false;
    }
    const unsigned char* app;
    std::memcpy(&app, image + 0x5c70d70, sizeof(app));
    return app && pace::settled_game_phase(__atomic_load_n(
        reinterpret_cast<const std::uint64_t*>(app + 0x588), __ATOMIC_ACQUIRE));
}

inline long long now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

inline void dispatch(const void* people, const void* jobs, bool collect) {
    const unsigned who = role();
    auto& t = totals[who <= 2 ? who : 3];
    if (option == 2 && who) seen_mp.store(true);
    if (!collect) {
        adjust(people, jobs);
        ++t.other;
        ++t.native;
        ++t.calls;
        return;
    }
    const auto gen = session_reset::generation();
    const bool apply = option == 2 && !who && settled_solo();
    auto stable = [&] {
        return session_reset::generation() == gen && role() == who && (!apply || settled_solo());
    };
    long long split = 0;
    auto invoke = [&](const void* p, const void* j) {
        if (p == people) split = now();
        adjust(p, j);
    };
    const auto start = now();
    auto r = worker.run(people, jobs, who, apply, stable, invoke);
    if (split) {
        t.native_ticks += now() - split;
        t.probe_ticks += split - start;
        ++t.native;
    }
    if (!stable()) {
        if (r.outcome == Outcome::applied) ++t.applied;
        r = Sample{Outcome::stale};
    }
    switch (r.outcome) {
    case Outcome::shadow: ++t.shadow; break;
    case Outcome::applied: ++t.applied; break;
    case Outcome::idle: ++t.idle; break;
    case Outcome::mismatch: ++t.mismatch; break;
    case Outcome::stale: ++t.stale; break;
    default: ++t.invalid; break;
    }
    if (r.runs) {
        t.full += r.full;
        t.kept += r.kept;
        t.runs += r.runs;
        if (r.eligible) {
            ++t.hits;
            t.hit_full += r.full;
            t.hit_kept += r.kept;
        }
    }
    ++t.calls;
}

inline void WINAPI on_adjust(const void* people, const void* jobs) {
    dispatch(people, jobs, __builtin_return_address(0) == image + 0xbc0aca);
}

inline bool prepare(unsigned char* base, std::uint64_t mode, bool record) {
    wchar_t value[22]{};
    if (!record || !(mode & feature::mp_resync_guard) || (mode & feature::timing) ||
        !feature::valid(mode) || GetEnvironmentVariableW(L"V3PERF_EMPLOYMENT", value, 22) != 1 ||
        (value[0] != L'1' && value[0] != L'2')) return true;
    const unsigned requested = value[0] - L'0';
    const auto n = GetEnvironmentVariableW(L"V3PERF_TASK_TEST", value, 22);
    std::uint64_t selected{};
    if (!n || n >= 22 || !mp_unlock::parse_unlock_env_digits(value, selected, 21) ||
        selected != mode) return true;
    constexpr char entry[] = "\x48\x89\x4c\x24\x08\x41\x54\x41\x57\x48\x83\xec\x28\x4c\x8b\x02\x4c\x8b\xf9\x48\x63\x42\x0c\x4d";
    constexpr char caller[] = "\x48\x8d\x54\x24\x30\x48\x8d\x8d\x60\x1f\0\0\xe8\x06\xc8\xff\xff\x90\x48";
    constexpr char gate[] = "\x49\x8b\x30\x48\x8b\x5e\x10\x48\x85\xdb\x0f\x84\xdb\x02\0\0\x48\x8b\x46\x18\x48\x3b\xd8\x0f\x8e\xce\x02\0\0";
    constexpr char key[] = "\x48\x8b\x39\x4c\x8b\x4e\x30\x48\x8b\x57\x28\x41\x8b\x41\x10\x39\x42\x44\x0f\x85\xc2\x01\0\0";
    LARGE_INTEGER freq;
    if (std::memcmp(base + 0xbbd2d0, entry, sizeof(entry) - 1) ||
        std::memcmp(base + 0xbc0ab9, caller, sizeof(caller) - 1) ||
        std::memcmp(base + 0xbbd340, gate, sizeof(gate) - 1) ||
        std::memcmp(base + 0xbbd430, key, sizeof(key) - 1) ||
        !QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;
    if (MH_CreateHook(base + 0xbbd2d0, reinterpret_cast<void*>(on_adjust),
                      reinterpret_cast<void**>(&adjust)) != MH_OK) return false;
    image = base;
    hz = freq.QuadPart;
    option = mode == feature::mp_resync_guard ? requested : 1;
    return true;
}

inline std::size_t summary(char* buf, std::size_t cap) {
    const unsigned mode = option.load();
    if (!mode) return 0;
    const unsigned current = role();
    const auto ms = [](const Count& ticks) {
        return static_cast<double>(ticks.load()) * 1000.0 / static_cast<double>(hz);
    };
    std::size_t pos = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const auto& t = totals[i];
        if (!t.calls && i != current) continue;
        const auto n = std::snprintf(buf + pos, cap - pos,
            "[employment_candidates] mode=%u role=%u calls=%llu native=%llu other=%llu "
            "invalid=%llu idle=%llu stale=%llu mismatch=%llu shadow=%llu applied=%llu "
            "runs=%llu full=%llu kept=%llu hits=%llu hit_full=%llu hit_kept=%llu "
            "probe_ms=%.3f native_ms=%.3f\n",
            mode, i, t.calls.load(), t.native.load(), t.other.load(), t.invalid.load(),
            t.idle.load(), t.stale.load(), t.mismatch.load(), t.shadow.load(), t.applied.load(),
            t.runs.load(), t.full.load(), t.kept.load(), t.hits.load(), t.hit_full.load(),
            t.hit_kept.load(), ms(t.probe_ticks), ms(t.native_ticks));
        if (n < 0 || static_cast<std::size_t>(n) >= cap - pos) {
            if (pos < cap) buf[pos] = 0;
            break;
        }
        pos += static_cast<std::size_t>(n);
    }
    return pos;
}
#endif
} // namespace v3::employment_runtime
