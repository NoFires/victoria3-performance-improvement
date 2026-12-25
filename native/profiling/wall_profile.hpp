#pragma once

#include <atomic>
#include <cstdint>

namespace v3::wall_profile {

#ifdef V3_PROFILE
extern std::atomic<bool> active;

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
