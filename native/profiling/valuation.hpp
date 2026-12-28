#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>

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
    struct alignas(64) Lane { Counts row[capacity]; };
    Lane lanes[max_lanes]{};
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
        if (!token.exchange(0) || running.load()) failed.store(true);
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
        auto& c = lanes[lane].row[uint32_t(id)];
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
