#pragma once

#include <atomic>
#include <cstdint>

namespace v3::wall_profile {

#ifdef V3_PROFILE
extern std::atomic<bool> active;
extern bool score_profile;

// Fold only calls on the same worker. The dispatcher's wall time is separate.
struct ScoreBatch {
    enum Slot { loop, eval, loop_self, eval_self, queue, investor, other_queue, other_investor,
                domestic, foreign, kind0, kind1, kind2, check, repeat, changed,
                estimate, estimate_empty, market_init, market_direct, need_delta, count };
    struct Frame {
        uint64_t completed;
        Slot parent;
    };
    struct Sample {
        uint64_t calls = 0, ticks = 0, max_ticks = 0;
        void add(uint64_t dt) noexcept {
            ++calls;
            ticks += dt;
            if (dt > max_ticks) max_ticks = dt;
        }
    };
    Sample samples[count]{};
    unsigned depth = 0, workers = 0;
    uint64_t completed = 0;
    Slot current = count;
    bool domestic_loop = false;
    const void* country = nullptr;
    const void* type = nullptr;
    uint8_t result = 0;

    // These samples overlap loop_self. Never substitute a previous result.
    void observe(const void* c, const void* t, uint8_t value, uint64_t dt) noexcept {
        samples[check].add(dt);
        if (c && t && c == country && t == type) {
            samples[repeat].add(dt);
            if (value != result) samples[changed].add(dt);
        }
        country = c;
        type = t;
        result = value;
    }

    Frame enter(Slot slot, Slot detail = count) noexcept {
        const Frame before{completed, current};
        current = slot == eval ? detail : slot;
        if (slot == loop) {
            domestic_loop = !depth && detail == domestic;
            country = nullptr;
        }
        ++depth;
        if (slot == loop || slot == eval) ++workers;
        return before;
    }

    bool leave(Slot slot, Frame before, uint64_t elapsed, Slot detail = count) noexcept {
        current = before.parent;
        const auto children = completed - before.completed;
        const auto self = elapsed > children ? elapsed - children : 0;
        // All remain in kind1. Both market_init and need_delta also stay in estimate.
        if (slot == estimate || slot == market_init || slot == market_direct || slot == need_delta) {
            samples[slot].add(self);
            if (detail != count) samples[detail].add(self);
            return --depth == 0;
        }
        completed += self;
        if (slot == loop) domestic_loop = false;
        if (slot == loop || slot == eval) {
            --workers;
            samples[slot].add(elapsed);
            if (detail != count) samples[detail].add(self);
            slot = slot == loop ? loop_self : eval_self;
        } else if (!workers) {
            slot = slot == queue ? other_queue : other_investor;
        }
        samples[slot].add(self);
        return --depth == 0;
    }
};

struct ScoreTimer {
    ScoreBatch::Slot slot, detail;
    ScoreBatch::Frame before;
    long long start;
    explicit ScoreTimer(ScoreBatch::Slot s, ScoreBatch::Slot detail = ScoreBatch::count) noexcept;
    ~ScoreTimer();
};

bool prepare(unsigned char* base, bool enabled, bool hook_inner_stages,
             uint64_t active_mode = 0);
void flush(const wchar_t* path);

long long record_graphics_enter() noexcept;
void record_graphics_exit(long long t0) noexcept;
long long record_command_enter() noexcept;
void record_command_exit(unsigned id, int nested, long long t0) noexcept;
void record_poll_advance(long long qpc) noexcept;
void record_poll_no_advance(bool queue_busy, bool pending_10a) noexcept;
void record_yield_begin_enter(uintptr_t site, unsigned char enabled, unsigned char limited) noexcept;
void record_yield_begin_exit(uintptr_t site, unsigned char active_flag) noexcept;
long long record_map_enter() noexcept;
void record_map_exit(long long t0) noexcept;

inline long long on_graphics_enter() noexcept {
    return active.load(std::memory_order_relaxed) ? record_graphics_enter() : 0LL;
}

inline void on_graphics_exit(long long t0) noexcept {
    if (t0 != 0LL) record_graphics_exit(t0);
}

inline long long on_command_enter() noexcept {
    return active.load(std::memory_order_relaxed) ? record_command_enter() : 0LL;
}

inline void on_command_exit(unsigned id, int nested, long long t0) noexcept {
    if (t0 != 0LL) record_command_exit(id, nested, t0);
}

inline void on_poll_advance(long long qpc) noexcept {
    if (active.load(std::memory_order_relaxed)) record_poll_advance(qpc);
}

inline void on_poll_no_advance(bool queue_busy, bool pending_10a) noexcept {
    if (active.load(std::memory_order_relaxed)) {
        record_poll_no_advance(queue_busy, pending_10a);
    }
}

inline void on_yield_begin_enter(uintptr_t site, unsigned char enabled,
                                 unsigned char limited) noexcept {
    if (active.load(std::memory_order_relaxed)) {
        record_yield_begin_enter(site, enabled, limited);
    }
}

inline void on_yield_begin_exit(uintptr_t site, unsigned char active_flag) noexcept {
    if (active.load(std::memory_order_relaxed)) {
        record_yield_begin_exit(site, active_flag);
    }
}

inline long long on_map_enter() noexcept {
    return active.load(std::memory_order_relaxed) ? record_map_enter() : 0LL;
}

inline void on_map_exit(long long t0) noexcept {
    if (t0 != 0LL) record_map_exit(t0);
}
#else
inline bool prepare(unsigned char*, bool, bool, uint64_t = 0) noexcept { return true; }
inline void flush(const wchar_t*) noexcept {}
inline long long on_graphics_enter() noexcept { return 0LL; }
inline void on_graphics_exit(long long) noexcept {}
inline long long on_command_enter() noexcept { return 0LL; }
inline void on_command_exit(unsigned, int, long long) noexcept {}
inline void on_poll_advance(long long) noexcept {}
inline void on_poll_no_advance(bool, bool) noexcept {}
inline void on_yield_begin_enter(uintptr_t, unsigned char, unsigned char) noexcept {}
inline void on_yield_begin_exit(uintptr_t, unsigned char) noexcept {}
inline long long on_map_enter() noexcept { return 0LL; }
inline void on_map_exit(long long) noexcept {}
#endif

} // namespace v3::wall_profile
