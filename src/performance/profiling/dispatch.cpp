// Diagnostic build for 1.15.3. Only the opt-in single-player trials signal
// the session thread. No writes to game state or disk I/O in hooks.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include "timing_hooks.hpp"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"

bool prepare_stages(unsigned char*, unsigned, long long);
void flush_actions(const wchar_t*);

namespace {
using Object = void (WINAPI*)(unsigned char*);
using SleepFor = void (WINAPI*)(const int64_t*);
Object poll, execute, graphics;
SleepFor sleep_for;
unsigned char* image;
long long hz;
HANDLE wake;
std::atomic<long long> active{};

// CSV starts with sample QPC, frequency, then these cumulative columns in order.
// All durations use raw QPC ticks. Overlaps are part of queue time, not extra time.
enum Column {
    polls, advances, single, commands, speed5, paired, queue_ticks, queue_ge1ms,
    queue_ge5ms, command_ticks, sleep1, sleep1_ticks, sleep5, sleep5_ticks,
    overlap1, overlap5, gfx, gfx_ticks, armed, interrupts, count
};
std::atomic<long long> totals[count]{};
std::atomic<long long> sent{};
std::atomic<int32_t> date{};
thread_local struct { long long stamp, one, five; } slept{};
// Multiple producers, one file writer. A long war run can exceed 130k records.
struct Step {
    long long start, end, submitted;
    int date, type;
    std::atomic<bool> ready{};
};
constexpr unsigned capacity = 32768;
Step steps[capacity];
std::atomic<unsigned> next_step{}, flushed{};
std::atomic<bool> overflow{};
Object events[3]{};

long long now() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
void add(Column column, long long delta = 1) {
    totals[column].fetch_add(delta, std::memory_order_relaxed);
}
template<class T> T load(const unsigned char* p) {
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}
bool local_game() { return v3::mp_state::role_relaxed(image) == 0u; }
unsigned char* game_logic() {
    const auto app = load<unsigned char*>(image + 0x5c70d70);
    return app ? load<unsigned char*>(app + 0x608) : nullptr;
}
void step(int type, int frame, long long start, long long end, long long submitted = 0) {
    const auto i = next_step.fetch_add(1, std::memory_order_relaxed);
    if (i - flushed.load(std::memory_order_acquire) >= capacity) {
        overflow.store(true, std::memory_order_relaxed);
        return;
    }
    auto& row = steps[i % capacity];
    row.start = start;
    row.end = end;
    row.submitted = submitted;
    row.type = type;
    row.date = frame;
    row.ready.store(true, std::memory_order_release);
}
template<int id> void WINAPI on_event(unsigned char* p) {
    auto* logic = local_game() ? game_logic() : nullptr;
    if (!logic) return events[id](p);
    const int frame = load<int32_t>(logic + 8);
    const auto begin = now();
    events[id](p);
    step(id + 1, frame, begin, now());
}

// A. The original writes the signed 32-bit game date after submitting a tick.
void WINAPI on_poll(unsigned char* p) {
    if (__builtin_return_address(0) != image + 0xf9d874) return poll(p);
    const auto before = load<int32_t>(p + 0xd8);
    poll(p);
    const auto after = load<int32_t>(p + 0xd8);
    add(polls);
    if (after <= before) return;
    add(advances);
    if (!local_game()) return;
    const auto logic = wake ? game_logic() : nullptr;
    const bool signal = logic && load<int32_t>(logic + 0x70) == 4;
    const auto stamp = now();
    date.store(after, std::memory_order_relaxed);
    active.store(signal ? stamp : 0, std::memory_order_relaxed);
    sent.store(stamp, std::memory_order_release);
    if (signal) SetEvent(wake);
    add(single);
}

// B. If the consumer beat the producer's timestamp, discard that pair.
void WINAPI on_execute(unsigned char* p) {
    if (!local_game()) return execute(p);
    const auto start = now();
    const auto stamp = sent.exchange(0, std::memory_order_acquire);
    if (stamp && wake) ResetEvent(wake);
    const auto logic = game_logic();
    const bool five = logic && load<int32_t>(logic + 0x70) == 4;
    const int frame = five ? load<int32_t>(logic + 8) : 0;
    const bool match = five && stamp && stamp <= start && frame == date.load(std::memory_order_relaxed);
    execute(p);
    const auto end = now();
    add(commands);
    if (!five) return;
    if (events[0]) step(0, frame, start, end, match ? stamp : 0);
    add(speed5);
    add(command_ticks, end - start);
    if (!match) return;
    const auto delay = start - stamp;
    add(paired);
    add(queue_ticks, delay);
    if (delay * 1000 >= hz) add(queue_ge1ms);
    if (delay * 200 >= hz) add(queue_ge5ms);
    if (slept.stamp == stamp) {
        add(overlap1, slept.one);
        add(overlap5, slept.five);
    }
}

// C. Clip sleeps to the queue interval, counting only the consumer's own thread.
void WINAPI on_sleep(const int64_t* ms) {
    if (__builtin_return_address(0) != image + 0x3677837 || !local_game())
        return sleep_for(ms);
    const auto length = *ms;
    const auto start = now();
    const auto last = active.load(std::memory_order_acquire);
    if (wake && length == 1 && last && start >= last && start - last < hz / 4) {
        add(armed);
        const DWORD result = WaitForSingleObject(wake, 1);
        if (result == WAIT_OBJECT_0) add(interrupts);
        else if (result != WAIT_TIMEOUT) sleep_for(ms);
    } else sleep_for(ms);
    const auto end = now();
    if (length != 1 && length != 5) return;
    add(length == 1 ? sleep1 : sleep5);
    add(length == 1 ? sleep1_ticks : sleep5_ticks, end - start);
    const auto stamp = sent.load(std::memory_order_acquire);
    if (!stamp || stamp >= end) return;
    if (slept.stamp != stamp) slept = {stamp, 0, 0};
    (length == 1 ? slept.one : slept.five) += end - (stamp > start ? stamp : start);
}

// D. Inclusive Gfx idler time can overlap simulation and is not CPU time.
void WINAPI on_graphics(unsigned char* p) {
    if (__builtin_return_address(0) != image + 0x36ace86 || !local_game()) return graphics(p);
    const auto start = now();
    graphics(p);
    const auto end = now();
    if (events[0] && totals[commands].load(std::memory_order_relaxed))
        step(10, 0, start, end, GetCurrentThreadId());
    add(gfx_ticks, end - start);
    add(gfx);
}
} // namespace

// Types 0..3 use the date and submission time. Other stages use tag and thread ID.
void record_stage(int type, int tag, long long start, long long end) {
    if (totals[commands].load(std::memory_order_relaxed))
        step(type, tag, start, end, GetCurrentThreadId());
}

bool prepare_dispatch(unsigned char* base, unsigned mode) {
    const auto check = [base]<size_t N>(unsigned rva, const char (&bytes)[N]) {
        return !std::memcmp(base + rva, bytes, N - 1);
    };
    LARGE_INTEGER q;
    if (!QueryPerformanceFrequency(&q) || q.QuadPart <= 0 ||
        !check(0xf9ecf0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x48\x8d\x6c\x24\xb9\x48\x81\xec\x90\x00\x00\x00\xc5\xf8\x29\xb4") ||
        !check(0xf9d86f, "\xe8\x7c\x14\x00\x00") ||
        !check(0xf9ed4d, "\x0f\xb6\x05\x24\xe8\xcf\x04\xa8\xfd") ||
        !check(0xf9ee09, "\x8b\x70\x08\x39\xb3\xd8\x00\x00\x00") ||
        !check(0xf9eead, "\x89\xbb\xd0\x00\x00\x00\x89\xb3\xd8\x00\x00\x00") ||
        !v3::profiling::tick_signature(base) ||
        !check(0x1479945, "\x48\x8b\x05\x24\x74\x7f\x04\x48\x8b\x80\x08\x06\x00\x00") ||
        !check(0xf9ede4, "\x48\x63\x48\x70") ||
        !check(0x6c2360, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xf9\x48\x8d\x4c\x24\x30\xe8") ||
        !check(0x3677832, "\xe8\x29\xab\x04\xfd\xb0\x01") ||
        !check(0x23dc8b0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57\x48\x81\xec\xb0\x00\x00\x00\xc5\xf8\x29\xb4\x24") ||
        !check(0x36ace83, "\xff\x50\x20\x48\x8b\x9e\x18\x05\x00\x00")) return false;
    image = base;
    hz = q.QuadPart;
    if (mode & v3::feature::wake) {
        wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!wake) return false;
    }
    const auto hook = [base]<class T>(unsigned rva, T wrapper, T& original) {
        return MH_CreateHook(base + rva, reinterpret_cast<void*>(wrapper),
                             reinterpret_cast<void**>(&original)) == MH_OK;
    };
    if (mode & v3::feature::observe_calls) {
        if (load<unsigned char*>(base + 0x4701bb8) != base + 0xcb41d0 ||
            !check(0xcb41d0, "\x40\x53\x55\x57\x48\x83\xec\x30\x83\x3d\xe9\x16\x7b\x04\x02\x74\x21\x83\x3d\xd0\x16\x7b\x04\x01") ||
            !check(0xcb42e3, "\xe8\xe8\x92\xf1\xff\x48\x8b\xcd\xe8\x20\x9f\xf1\xff") ||
            !check(0xbcd5d0, "\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x98\xfc\xff") ||
            !check(0xbce210, "\x48\x8b\xc4\x48\x89\x58\x20\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") ||
            !hook(0xcb41d0, on_event<0>, events[0]) ||
            !hook(0xbcd5d0, on_event<1>, events[1]) ||
            !hook(0xbce210, on_event<2>, events[2]) ||
            !prepare_stages(base, mode, hz)) return false;
    }
    return hook(0xf9ecf0, on_poll, poll) && v3::profiling::install_tick(base, on_execute, execute) &&
           hook(0x6c2360, on_sleep, sleep_for) && hook(0x23dc8b0, on_graphics, graphics);
}

void flush_dispatch(const wchar_t* path) {
    if (events[0]) flush_actions((std::wstring(path) + L".ai").c_str());
    unsigned pos = flushed.load(std::memory_order_relaxed);
    const auto limit = next_step.load(std::memory_order_relaxed);
    if (events[0] && pos != limit) {
        if (auto f = _wfopen((std::wstring(path) + L".steps").c_str(), L"a")) {
            while (pos != limit && steps[pos % capacity].ready.load(std::memory_order_acquire)) {
                auto& s = steps[pos++ % capacity];
                std::fprintf(f, "%d,%d,%lld,%lld,%lld\n", s.type, s.date, s.start, s.end, s.submitted);
                s.ready.store(false, std::memory_order_relaxed);
            }
            if (overflow.exchange(false)) std::fputs("-1,0,0,0,0\n", f);
            std::fclose(f);
            flushed.store(pos, std::memory_order_release);
        }
    }
    if (auto f = _wfopen(path, L"a")) {
        std::fprintf(f, "%lld,%lld", now(), hz);
        for (const auto& value : totals)
            std::fprintf(f, ",%lld", value.load(std::memory_order_relaxed));
        std::fputc('\n', f);
        std::fclose(f);
    }
}
