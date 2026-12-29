#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace v3::wave3 {
constexpr unsigned capacity = 480, max_helpers = 6;

// Owned by the caller until the pool joins. Each helper publishes once in
// its own slot before decrementing the pool's existing remaining count.
struct Batch {
    unsigned index{}, states{}, retries{}, committed{};
    unsigned helper[max_helpers]{};
    bool candidate{};
    long long start{}, wait_begin{}, wait_end{}, commit{}, finish{};
};

struct Row {
    std::uint64_t calls{}, parallel{}, states{}, helper_states{}, retries{}, helpers{};
    std::uint64_t wait_ticks{}, commit_ticks{}, parallel_ticks{}, committed{};

    // Only the owner of the existing Wave 3 busy guard can reach this point.
    bool add(const Batch& b) noexcept {
        if (b.start <= 0 || b.start > b.wait_begin || b.wait_begin > b.wait_end ||
            b.wait_end > b.commit || b.start == b.commit || b.commit > b.finish ||
            !b.states || b.committed > b.states || b.retries > b.states) return false;
        std::uint64_t work = 0, used = 0;
        for (unsigned n : b.helper) {
            work += n;
            used += n != 0;
        }
        if (work > b.states) return false;
        // Batches cannot overlap. Their combined wall times fit in a single
        // signed QPC interval. Reject inconsistent counters before adding.
        const auto total = static_cast<std::uint64_t>(b.finish - b.start);
        if (parallel_ticks + commit_ticks > INT64_MAX - total) return false;
        ++parallel;
        states += b.states;
        helper_states += work;
        retries += b.retries;
        helpers += used;
        wait_ticks += b.wait_end - b.wait_begin;
        commit_ticks += b.finish - b.commit;
        parallel_ticks += b.commit - b.start;
        committed += b.committed;
        return true;
    }
};

struct Trace {
    // One atomic gate binds each admission to a particular frame. Closing
    // the gate linearizes against entry, including a concurrent fallback.
    // Upper 32 bits: frame + 1, lower 32 bits: admissions this frame.
    std::atomic<std::uint64_t> gate{};
    std::atomic<unsigned> completed{}, sealed{};
    std::atomic<bool> failed{};
    Row rows[capacity]{};

    void begin(unsigned i) noexcept {
        if (failed.load()) return;
        if (i >= capacity || i != sealed.load() || gate.load()) {
            failed.store(true);
            return;
        }
        completed.store(0);
        gate.store(std::uint64_t(i + 1) << 32);
    }
    unsigned enter() noexcept {
        auto state = gate.load();
        const auto frame = state >> 32;
        if (!frame) return capacity;
        do {
            if ((state >> 32) != frame || std::uint32_t(state) == UINT32_MAX) {
                failed.store(true);
                return capacity;
            }
        } while (!gate.compare_exchange_weak(state, state + 1));
        return static_cast<unsigned>(frame - 1);
    }
    void end() noexcept {
        const auto state = gate.exchange(0);
        const unsigned i = sealed.load();
        if (i >= capacity || (state >> 32) != i + 1 || completed.load() != std::uint32_t(state)) {
            failed.store(true);
            return;
        }
        rows[i].calls = std::uint32_t(state);
        sealed.store(i + 1);
    }
    bool ready() const noexcept { return !gate.load() && !failed.load(); }

    bool write(FILE* out, unsigned i) const noexcept {
        if (!out || i >= capacity || i >= sealed.load() || !ready()) return false;
        const auto& r = rows[i];
        return r.parallel <= r.calls &&
            std::fprintf(out, ",%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu",
                         r.calls, r.parallel, r.states, r.states - r.helper_states,
                         r.helper_states, r.retries, r.helpers, r.wait_ticks,
                         r.commit_ticks, r.parallel_ticks, r.committed) > 0;
    }
};

inline Trace trace;
inline std::atomic<bool> hooked{};

struct Call {
    Trace& owner;
    const unsigned index;
    explicit Call(Trace& t = trace) noexcept : owner(t), index(t.enter()) {}
    ~Call() { if (index < capacity) ++owner.completed; }
    Call(const Call&) = delete;
};

inline void begin(unsigned i) noexcept { trace.begin(i); }
inline void end() noexcept { trace.end(); }
inline bool ready() noexcept { return trace.ready(); }
inline bool enabled() noexcept { return hooked.load(); }
inline bool write(FILE* out, unsigned i) noexcept { return trace.write(out, i); }
} // namespace v3::wave3
