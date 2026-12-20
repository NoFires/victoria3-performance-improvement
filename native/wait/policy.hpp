#pragma once

#include <windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <immintrin.h>

namespace v3::wait {

struct Policy {
    unsigned rounds = 30;
    unsigned cap = 512;
    double pause_ns = 0;
};

// Each schedule spends exactly 11,774 PAUSEs before yielding. Prefer the largest
// batch below 1 us, with a floor of 128 to limit the cost of extra polling.
constexpr Policy choose(double pause_ns) noexcept {
    if (pause_ns * 256 > 1000) return {97, 128, pause_ns};
    if (pause_ns * 512 > 1000) return {52, 256, pause_ns};
    return {30, 512, pause_ns};
}

// Keep both the initial exponential backoff and total spin budget. Probe
// completion about every half microsecond where a long PAUSE batch is expensive.
constexpr Policy quick(Policy policy) noexcept {
    const double ns = policy.pause_ns;
    if (!(ns > 0)) return policy;
    if (ns * 64 > 500) return {371, 32, ns};
    if (ns * 128 > 500) return {188, 64, ns};
    if (ns * 256 > 500) return {97, 128, ns};
    if (ns * 512 > 500) return {52, 256, ns};
    return policy;
}

// Run once before enabling the wait function. Reject scheduling delays by
// taking the fastest of several short trials, never timing an actual game task.
inline Policy calibrate() noexcept {
    LARGE_INTEGER frequency{}, start{}, end{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return {};
    double best = 0;
    for (int trial = 0; trial < 5; ++trial) {
        if (!QueryPerformanceCounter(&start)) return {};
        for (int i = 0; i < 2048; ++i) _mm_pause();
        if (!QueryPerformanceCounter(&end)) return {};
        const double ns = (end.QuadPart - start.QuadPart) * 1e9 / frequency.QuadPart / 2048;
        if (ns > 0 && (!best || ns < best)) best = ns;
    }
    return choose(best);
}

// Keep the first retry immediate. Cap subsequent empty retries near 160 ns.
constexpr unsigned retry_cap(double pause_ns) noexcept {
    if (!(pause_ns > 0 && pause_ns <= 160)) return 0;
    return pause_ns <= 5 ? 32 : static_cast<unsigned>(160 / pause_ns);
}

constexpr unsigned next_retry(unsigned previous, unsigned cap) noexcept {
    const unsigned next = previous ? 2 * previous : 1;
    return next < cap ? next : cap;
}

constexpr bool complete(uint32_t value) noexcept {
    return value - 2u <= 1u;
}

// Victoria 3 1.15.3, RVA 0x237d440 only. The caller owns the task reference.
// This path has no callbacks, task execution or refcount changes.
inline void wait_task(void* handle, const Policy& policy) noexcept {
    std::byte* task = nullptr;
    if (!handle) return;
    std::memcpy(&task, static_cast<std::byte*>(handle) + 0x18, sizeof(task));
    if (!task) return;
    std::atomic_ref<uint32_t> state(*reinterpret_cast<uint32_t*>(task + 0x60));
    static_assert(decltype(state)::is_always_lock_free);
    unsigned count = 1;
    for (unsigned round = 0; round < policy.rounds; ++round) {
        if (complete(state.load(std::memory_order_acquire))) return;
        if (count < policy.cap) count *= 2;
        for (unsigned i = 0; i < count; ++i) _mm_pause();
    }
    while (!complete(state.load(std::memory_order_acquire))) SwitchToThread();
}

} // namespace v3::wait
