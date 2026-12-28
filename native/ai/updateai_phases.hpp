#pragma once

#include "updateai_commit_probe.hpp"
#include "mp_unlock.hpp"
#include "../scheduling/features.hpp"
#include <algorithm>

namespace v3::updateai_phases {

constexpr bool selected(std::uint64_t mode, unsigned unlock, bool full_probe) noexcept {
    constexpr auto paired = feature::smart_pace | feature::queue_eval_fast |
                            feature::mp_resync_guard | feature::mp_join_fast;
    return !full_probe && mode == paired &&
           (unlock & mp_unlock::kUnlockShipQueueBatch) != 0;
}

struct Stamp {
    int hour{};
    unsigned role{};
    std::uint64_t generation{};
    bool operator==(const Stamp&) const = default;
    bool valid() const { return hour > 6 && hour % 6 == 0 && (role == 1 || role == 2) && generation; }
};

using Tick = long long;
struct Span {
    Tick sum{}, peak{}, first{}, last{};
    unsigned calls{};
    void add(Tick a, Tick b) {
        if (!calls++ || a < first) first = a;
        last = std::max(last, b);
        sum += b - a;
        peak = std::max(peak, b - a);
    }
};

enum Phase { prep, worker, commit, join, wait, count };
struct Actions {
    unsigned calls{};
    Tick sum{}, peak{};
    int kind{-1};
    bool invalid{};
    void add(int id, Tick a, Tick b) {
        if (a <= 0 || b < a) { invalid = true; return; }
        ++calls;
        sum += b - a;
        if (calls == 1 || b - a > peak) { peak = b - a; kind = id; }
    }
};
struct Row {
    Stamp stamp{};
    Tick wall{};
    Span stages[count]{};
    Actions actions{};
};
struct Snapshot {
    unsigned samples{};
    Row slow[4]{};
};

// Only the owner measures joins and handle waits. Action samples stay local to the range.
struct Thread {
    bool owner{};
    unsigned busy{};
    Actions* actions{};
};
inline thread_local Thread local{};

struct Tracker {
    using Guard = updateai_commit_probe::LeafSpinGuard;
    std::atomic_flag lock{};
    std::atomic<std::uint64_t> active{};
    std::atomic<unsigned> lost{};
    std::uint64_t serial{};
    Row current{};
    Snapshot done{};

    template<class Run, class Clock, class Read>
    void task(Run run, Clock now, Read read) {
        const Stamp stamp = read();
        if (!stamp.valid()) {
            if (stamp.role == 1 || stamp.role == 2) ++lost;
            return run();
        }
        std::uint64_t id = 0;
        {
            Guard guard(lock);
            if (guard.locked && !active.load()) {
                current = {};
                current.stamp = stamp;
                id = ++serial;
                active.store(id, std::memory_order_release);
            }
        }
        if (!id) { ++lost; return run(); }
        struct Exit {
            Tracker& tr;
            bool closed{};
            ~Exit() {
                local.owner = false;
                if (!closed) tr.active.store(0, std::memory_order_release);
            }
        } exit{*this};
        local.owner = true;
        const Tick start = now();
        try { run(); } catch (...) { ++lost; throw; }
        const Tick end = now();
        const Stamp after = read();
        Guard guard(lock);
        if (!guard.locked) { ++lost; return; }
        active.store(0, std::memory_order_release);
        exit.closed = true;
        if (start <= 0 || end < start || after != stamp || current.actions.invalid) {
            ++lost;
            return;
        }
        current.wall = end - start;
        for (const auto& s : current.stages)
            if (s.calls && (s.first < start || s.last > end)) { ++lost; return; }
        ++done.samples;
        for (auto& row : done.slow)
            if (!row.stamp.valid() || current.wall > row.wall) std::swap(current, row);
    }

    template<class Run, class Clock>
    void time(Phase phase, Run run, Clock now) {
        const unsigned bit = 1u << phase;
        if ((local.busy & bit) || ((phase == join || phase == wait) && !local.owner)) return run();
        const auto id = active.load(std::memory_order_acquire);
        if (!id) return run();
        Actions actions{};
        struct Restore {
            Thread saved = local;
            ~Restore() { local = saved; }
        } restore;
        local.busy |= bit;
        if (phase == worker) local.actions = &actions;
        const Tick a = now();
        run();
        const Tick b = now();
        Guard guard(lock);
        if (!guard.locked || id != active.load(std::memory_order_acquire)) { ++lost; return; }
        auto& total = current.actions;
        if (a <= 0 || b < a || actions.invalid) { total.invalid = true; return; }
        current.stages[phase].add(a, b);
        if (actions.calls && (!total.calls || actions.peak > total.peak)) {
            total.peak = actions.peak;
            total.kind = actions.kind;
        }
        total.calls += actions.calls;
        total.sum += actions.sum;
    }

    std::size_t format(char* buf, std::size_t cap, std::uint64_t frequency) {
        if (!buf || !cap || !frequency) return 0;
        Snapshot copy;
        {
            Guard guard(lock);
            if (!guard.locked) { *buf = 0; return 0; }
            copy = done;
        }
        std::size_t n = 0;
        const auto line = [&](const char* fmt, auto... args) {
            const int len = std::snprintf(buf + n, cap - n, fmt, args...);
            if (len < 0 || static_cast<std::size_t>(len) >= cap - n) { buf[n] = 0; return false; }
            n += static_cast<std::size_t>(len);
            return true;
        };
        if (!line("[updateai_phases] ready=1 n=%u lost=%u\n", copy.samples, lost.load())) return 0;
        const auto ms = [frequency](Tick t) { return t * 1000.0 / frequency; };
        unsigned rank = 0;
        for (const auto& row : copy.slow) {
            if (!row.stamp.valid()) break;
            const auto& s = row.stages;
            const auto& a = row.actions;
            if (!line("ai_peak=%u h=%d role=%u gen=%llu wall_ms=%.3f prep_n=%u prep_ms=%.3f "
                      "worker_n=%u worker_span_ms=%.3f worker_sum_ms=%.3f worker_max_ms=%.3f "
                      "action_n=%u action_sum_ms=%.3f action_max_ms=%.3f action_id=%d "
                      "commit_n=%u commit_ms=%.3f join_n=%u join_ms=%.3f wait_n=%u wait_ms=%.3f\n",
                      ++rank, row.stamp.hour - 6, row.stamp.role,
                      static_cast<unsigned long long>(row.stamp.generation), ms(row.wall),
                      s[prep].calls, ms(s[prep].sum), s[worker].calls, ms(s[worker].last - s[worker].first),
                      ms(s[worker].sum), ms(s[worker].peak), a.calls, ms(a.sum), ms(a.peak), a.kind,
                      s[commit].calls, ms(s[commit].sum), s[join].calls, ms(s[join].sum),
                      s[wait].calls, ms(s[wait].sum))) break;
        }
        return n;
    }
};

} // namespace v3::updateai_phases
