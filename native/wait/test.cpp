#include "policy.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace v3::wait;

struct Task {
    std::byte padding[0x60]{};
    uint32_t state = 0;
};
struct Handle {
    std::byte padding[0x18]{};
    Task* task = nullptr;
};
static_assert(offsetof(Task, state) == 0x60 && offsetof(Handle, task) == 0x18);

constexpr unsigned budget(Policy policy) {
    unsigned count = 1, total = 0;
    for (unsigned i = 0; i < policy.rounds; ++i) {
        if (count < policy.cap) count *= 2;
        total += count;
    }
    return total;
}
static_assert(choose(1).cap == 512 && budget(choose(1)) == 11774);
static_assert(choose(3).cap == 256 && budget(choose(3)) == 11774);
static_assert(choose(8).cap == 128 && budget(choose(8)) == 11774);
static_assert(quick(choose(12)).cap == 32 && budget(quick(choose(12))) == 11774);
static_assert(quick(choose(5)).cap == 64 && budget(quick(choose(5))) == 11774);
static_assert(quick(choose(1)).cap == 256 && budget(quick(choose(1))) == 11774);
static_assert(quick(Policy{}).cap == 512);
static_assert(!retry_cap(0) && !retry_cap(161) && retry_cap(0.1) == 32);
static_assert(retry_cap(10) == 16 && retry_cap(15) == 10 && retry_cap(160) == 1);
static_assert(next_retry(0, 0) == 0 && next_retry(0, 5) == 1 && next_retry(1, 5) == 2);
static_assert(next_retry(2, 5) == 4 && next_retry(4, 5) == 5 && next_retry(5, 5) == 5);
static_assert(complete(2) && complete(3) && !complete(0) && !complete(1) &&
              !complete(4) && !complete(0x102) && !complete(UINT32_MAX));

void check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL wait %s\n", message);
        std::exit(1);
    }
}

void test_states(const Policy& policy) {
    Handle handle;
    wait_task(nullptr, policy);
    wait_task(&handle, policy);
    Task task;
    handle.task = &task;
    std::atomic_ref state(task.state);
    for (uint32_t done : {2u, 3u}) {
        state.store(done);
        wait_task(&handle, policy);
        check(state.load() == done, "changed completed task");
        for (auto initial : {0u, 1u, 0x102u}) {
            state.store(initial);
            std::jthread writer([&] {
                Sleep(3); // Exercise the yield path, not just the PAUSE loop.
                state.store(done, std::memory_order_release);
            });
            wait_task(&handle, policy);
            check(state.load() == done, "returned before 32-bit completion");
        }
    }
}

// Alternate policies on a persistent producer. The measured interval includes
// the producer's publication and the consumer's observation, not the task work.
void measure(const Policy& policy) {
    Task task;
    Handle handle{{}, &task};
    std::atomic_ref state(task.state);
    constexpr unsigned samples = 256;
    std::array<double, samples> delays[2]{};
    alignas(64) std::atomic<unsigned> start{0};
    LARGE_INTEGER frequency{}, published{}, observed{};
    QueryPerformanceFrequency(&frequency);
    std::jthread producer([&] {
        for (unsigned i = 0; i < samples * 2; ++i) {
            while (start.load(std::memory_order_acquire) != i + 1) _mm_pause();
            const unsigned work = 1024 + ((i / 2 * 73) % 1024);
            for (unsigned j = 0; j < work; ++j) _mm_pause();
            QueryPerformanceCounter(&published);
            state.store(2, std::memory_order_release);
        }
    });
    for (unsigned i = 0; i < samples * 2; ++i) {
        state.store(1);
        start.store(i + 1, std::memory_order_release);
        wait_task(&handle, (i & 1) ? policy : Policy{});
        QueryPerformanceCounter(&observed);
        check(state.load() == 2, "premature observation");
        delays[i & 1][i / 2] = 1e9 * (observed.QuadPart - published.QuadPart) / frequency.QuadPart;
    }
    for (unsigned i = 0; i < 2; ++i) {
        auto& times = delays[i];
        std::sort(times.begin(), times.end());
        std::printf("wait model %s handoff_ns p50=%.0f p95=%.0f n=%u\n",
                    i ? "selected" : "original", times[samples / 2], times[samples * 95 / 100], samples);
    }
}

int main() {
    const auto policy = calibrate();
    check(budget(policy) == 11774, "changed PAUSE budget");
    test_states(policy);
    test_states(quick(policy));
    measure(policy);
    std::printf("PASS wait pause_ns=%.2f rounds=%u cap=%u budget=%u\n",
                policy.pause_ns, policy.rounds, policy.cap, budget(policy));
}
