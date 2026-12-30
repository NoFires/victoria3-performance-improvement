#pragma once

#include <atomic>
#include <bitset>
#include <cstdint>
#include <cstdio>
#include "../economy/invest_priority_fast.hpp"
#include "wave3.hpp"

namespace v3::valuation {
constexpr unsigned capacity = 480, max_lanes = 256;
struct Counts {
    uint64_t evals{}, kind1{}, estimates{}, ticks{}, candidates{};
    void add(const Counts& c) noexcept {
        evals += c.evals;
        kind1 += c.kind1;
        estimates += c.estimates;
        ticks += c.ticks;
        candidates += c.candidates;
    }
};

// Publish one pool at a time. A task stolen by another thread cannot
// rely on thread-local state from the parent scoring call.
struct Trace {
    struct alignas(64) Lane { Counts row; };
    Lane lanes[max_lanes]{};
    Counts sums[capacity]{};
    std::bitset<max_lanes> workers[capacity]{};
    unsigned passes[capacity]{}, serial{};
    std::atomic<unsigned> next{}, running{};
    std::atomic<void*> pool{};
    std::atomic<uint64_t> token{};
    std::atomic<bool> failed{};

    void start(unsigned i, void* owner) noexcept {
        if (i >= capacity || !owner || token.load() || running.load()) {
            failed.store(true);
            return;
        }
        ++passes[i];
        pool.store(owner);
        token.store((uint64_t(++serial) << 32) | i);
    }
    void stop() noexcept {
        const auto id = token.exchange(0);
        const auto n = next.load();
        if (!id || running.load() || n > max_lanes) {
            failed.store(true);
            return;
        }
        // All candidates have joined. A worker can contribute to multiple
        // passes in one tick, but counts only once in the published total.
        const auto i = uint32_t(id);
        for (unsigned j = 0; j < n; ++j) {
            auto& row = lanes[j].row;
            if (!row.candidates) continue;
            sums[i].add(row);
            workers[i].set(j);
            row = {};
        }
    }
    Counts* enter(uint64_t id, void* owner, bool expected, unsigned& lane) noexcept {
        if (!id || owner != pool.load()) return nullptr;
        running.fetch_add(1);
        if (lane == max_lanes) lane = next.fetch_add(1);
        if (!expected || id != token.load() || lane >= max_lanes) {
            failed.store(true);
            running.fetch_sub(1);
            return nullptr;
        }
        auto& c = lanes[lane].row;
        ++c.candidates;
        return &c;
    }
    void leave(uint64_t id) noexcept {
        if (id != token.load()) failed.store(true);
        running.fetch_sub(1);
    }
    bool ready() const noexcept {
        return !token.load() && !running.load() && !failed.load();
    }
};
inline Trace trace;
inline bool ready(unsigned ticks) noexcept {
    if (!ticks || ticks > capacity || ticks > wave3::capacity || !trace.ready() ||
        trace.next.load() > max_lanes || !wave3::ready() || wave3::trace.sealed.load() != ticks)
        return false;
    for (unsigned i = 0; i < ticks; ++i) {
        const auto& row = wave3::trace.rows[i];
        if (row.parallel > row.calls) return false;
    }
    return true;
}

inline thread_local int selected = -1;
struct Target {
    int saved = selected;
    explicit Target(int frame) noexcept { selected = frame; }
    ~Target() { selected = saved; }
    Target(const Target&) = delete;
};
struct Pass {
    bool enabled;
    Pass(bool outer_mode2, void* pool) noexcept : enabled(outer_mode2 && selected >= 0) {
        if (enabled) trace.start(selected, pool);
    }
    ~Pass() { if (enabled) trace.stop(); }
    Pass(const Pass&) = delete;
};

struct Context {
    Counts* row{};
    bool kind1{}, estimating{};
};
inline thread_local Context context;

// Only the submitting thread knows whether a job belongs to the selected
// candidate. A concurrent pass alone is not evidence of ownership. Never
// hand a pointer to a caller's lane to a helper.
inline bool capture_candidate() noexcept { return context.row != nullptr; }

struct alignas(64) HelperLane {
    Counts matched[capacity]{}, other[capacity]{};
};
inline HelperLane helper_lanes[invest_priority_fast::kMaxHelpers];

// Wave 3 uses a fixed pool of persistent workers. Keep each worker's
// counters private until the job has joined and the window is sealed.
struct HelperScope {
    bool active{};
    Context saved{};
    HelperScope(bool enabled, unsigned index, bool matched, unsigned tid) noexcept {
        if (!enabled) return;
        if (index >= capacity || !tid || tid > invest_priority_fast::kMaxHelpers || context.row) {
            trace.failed.store(true);
            return;
        }
        if (matched) {
            const auto id = trace.token.load();
            if (!id || uint32_t(id) != index) {
                trace.failed.store(true);
                return;
            }
        }
        auto& h = helper_lanes[tid - 1];
        saved = context;
        context = {matched ? &h.matched[index] : &h.other[index]};
        active = true;
    }
    ~HelperScope() { if (active) context = saved; }
    HelperScope(const HelperScope&) = delete;
};

inline void helper_totals(unsigned i, Counts& all, Counts& matched) noexcept {
    for (const auto& lane : helper_lanes) {
        matched.add(lane.matched[i]);
        all.add(lane.other[i]);
    }
    all.add(matched);
}

struct Evaluation {
    bool saved = context.kind1;
    explicit Evaluation(uint32_t kind) noexcept {
        context.kind1 = kind == 1;
        if (context.row) {
            ++context.row->evals;
            if (context.kind1) ++context.row->kind1;
        }
    }
    ~Evaluation() { context.kind1 = saved; }
    Evaluation(const Evaluation&) = delete;
};

bool prepare(unsigned char* base, int start, int end, long long qpf);
bool write(FILE* out);
} // namespace v3::valuation
