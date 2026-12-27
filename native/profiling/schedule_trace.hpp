#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include "../scheduling/session_reset.hpp"

namespace v3::schedule_trace {
inline bool enabled = false;
using Count = unsigned long long;
struct Task {
    std::uintptr_t key;
    std::atomic<Count> calls{}, lost{}, wall{}, owner{}, process{}, waits{}, wait_ticks{}, after_wait{};
};
inline Task tasks[] = {{0x5c762b0}, {0x5c76310}, {0x5c880c0}, {0x5c73650}};

inline long long now() noexcept {
    LARGE_INTEGER t{};
    return QueryPerformanceCounter(&t) ? t.QuadPart : 0;
}

struct Cpu { Count owner{}, process{}; };
inline bool cpu(Cpu& out) noexcept {
    FILETIME start, end, kernel, user;
    const auto ticks = [](FILETIME t) { return (Count(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    if (!GetThreadTimes(GetCurrentThread(), &start, &end, &kernel, &user)) return false;
    out.owner = ticks(kernel) + ticks(user);
    if (!GetProcessTimes(GetCurrentProcess(), &start, &end, &kernel, &user)) return false;
    out.process = ticks(kernel) + ticks(user);
    return true;
}

// Only waits observed on this task's calling thread belong to its elapsed time.
struct Frame {
    long long last{}, ticks{};
    Count waits{};
    bool waiting{}, invalid{};
};
inline thread_local Frame* current{};

template<class Run, class Clock>
void wait(Run run, Clock clock) {
    auto* frame = current;
    if (!frame || frame->waiting) return run();
    frame->waiting = true;
    const auto start = clock();
    run();
    const auto end = clock();
    frame->waiting = false;
    if (start <= 0 || start < frame->last || end < start) {
        frame->invalid = true;
        return;
    }
    ++frame->waits;
    frame->ticks += end - start;
    frame->last = end;
}

template<class Single, class Run, class Clock, class CpuClock>
void measure(std::uintptr_t key, Single single, Run run, Clock clock, CpuClock read_cpu) {
    if (current) return run();
    for (auto& task : tasks) {
        if (task.key != key) continue;
        if (!single()) return run();
        const auto session = session_reset::generation();
        Cpu before{}, after{};
        const bool valid = read_cpu(before);
        const auto start = clock();
        Frame frame{start};
        {
            struct Reset { ~Reset() { current = nullptr; } } reset;
            current = &frame;
            run();
        }
        const auto end = clock();
        if (!valid || !read_cpu(after) || start <= 0 || frame.invalid || end < frame.last ||
            after.owner < before.owner || after.process < before.process ||
            session != session_reset::generation() || !single()) {
            task.lost.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        task.wall.fetch_add(end - start, std::memory_order_relaxed);
        task.owner.fetch_add(after.owner - before.owner, std::memory_order_relaxed);
        task.process.fetch_add(after.process - before.process, std::memory_order_relaxed);
        if (frame.waits) {
            task.waits.fetch_add(frame.waits, std::memory_order_relaxed);
            task.wait_ticks.fetch_add(frame.ticks, std::memory_order_relaxed);
            task.after_wait.fetch_add(end - frame.last, std::memory_order_relaxed);
        }
        task.calls.fetch_add(1, std::memory_order_release);
        return;
    }
    run();
}

inline std::size_t format(char* buf, std::size_t cap) noexcept {
    LARGE_INTEGER hz{};
    if (!enabled || !buf || !cap || !QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0) return 0;
    const double ms = 1000.0 / hz.QuadPart;
    std::size_t n = 0;
    for (const auto& t : tasks) {
        const int len = std::snprintf(buf + n, cap - n,
            "[diag_task_path] key=%llx n=%llu lost=%llu wall_ms=%.3f owner_ms=%.3f process_ms=%.3f "
            "waits=%llu wait_ms=%.3f after_wait_ms=%.3f\n",
            static_cast<Count>(t.key), t.calls.load(), t.lost.load(), ms * t.wall.load(),
            t.owner.load() / 10000.0, t.process.load() / 10000.0, t.waits.load(),
            ms * t.wait_ticks.load(), ms * t.after_wait.load());
        if (len < 0 || static_cast<std::size_t>(len) >= cap - n) {
            buf[n] = '\0';
            break;
        }
        n += static_cast<std::size_t>(len);
    }
    return n;
}
} // namespace v3::schedule_trace
