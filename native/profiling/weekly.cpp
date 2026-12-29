#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "timing_hooks.hpp"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include "../scheduling/features.hpp"
#include "../diag/seed_trace.hpp"
#include "weekly_trace.hpp"
#include "weekly_cost.hpp"
#include "valuation.hpp"
#include "wave3.hpp"

namespace v3::weekly {
namespace {
using Byte = unsigned char;
using Tick = void (WINAPI*)(Byte*);
using Task = void (WINAPI*)(void*, const Byte*);
Tick original_tick{};
Task original_task{};
Byte* image{};
Window window;
int capacity{};
std::unique_ptr<Frame[]> frames;
profiling::TaskTrace timeline;
int count{};
bool with_valuations{};
long long frequency{};
std::atomic<bool> busy{}, failed{}, sealed{};
thread_local Frame* current{};
thread_local bool inside{};

template<class T> T read(const Byte* p) noexcept {
    T result;
    std::memcpy(&result, p, sizeof result);
    return result;
}
int32_t hour() noexcept {
    const auto app = read<const Byte*>(image + 0x5c70d70);
    const auto logic = app ? read<const Byte*>(app + 0x608) : nullptr;
    return logic ? read<int32_t>(logic + 8) : 0;
}
long long now() noexcept {
    LARGE_INTEGER t{};
    if (!QueryPerformanceCounter(&t)) failed.store(true);
    return t.QuadPart;
}

// Only the simulation thread inside a verified tick owns a frame. Nested
// task calls contribute to their enclosing task and are never charged twice.
void WINAPI task(void* logic, const Byte* item) {
    if (__builtin_return_address(0) != image + 0x1486d6d)
        return original_task(logic, item);
    auto seed_guard = seed_trace::make_guard(static_cast<const Byte*>(logic), item);
    auto* frame = current;
    if (!frame) return original_task(logic, item);
    if (inside) {
        ++frame->nested;
        return original_task(logic, item);
    }
    const auto key = item ? read<uintptr_t>(item + 8) - reinterpret_cast<uintptr_t>(image) : 0;
    Detail detail;
    const bool target = with_valuations && key == 0x5c73650 && frame->hour < window.end - 6;
    valuation::Target selected(target ? count : -1);
    active_detail = &detail;
    inside = true;
    const auto start = now();
    try {
        original_task(logic, item);
    } catch (...) {
        active_detail = nullptr;
        inside = false;
        failed.store(true);
        throw;
    }
    const profiling::TaskSpan span{start, now(), key};
    active_detail = nullptr;
    inside = false;
    // Fan out the same observation. The timeline also covers the guards so
    // an offline reader can independently verify every native frame.
    if (auto* row = frame->record(span, timeline)) {
        row->queue_calls += detail.queue.calls;
        row->queue_ticks += detail.queue.ticks;
        row->score_calls += detail.score.calls;
        row->score_ticks += detail.score.ticks;
        row->mode2_calls += detail.mode2.calls;
        row->mode2_ticks += detail.mode2.ticks;
    } else {
        failed.store(true);
    }
}

void WINAPI tick(Byte* self) {
    if (sealed.load() || failed.load()) return original_tick(self);
    if (busy.exchange(true)) {
        failed.store(true);
        return original_tick(self);
    }
    struct Leave { ~Leave() { current = nullptr; busy.store(false); } } leave;
    const int h = hour();
    // Capture one leading and two trailing boundaries so all three clock
    // alignments have a start and a following tick for every interval.
    if (!count && h < window.start - 6) return original_tick(self);
    if (count >= capacity || h != window.start - 6 + 6 * count ||
        __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED)) {
        failed.store(true);
        return original_tick(self);
    }
    Frame& f = frames[count];
    f.hour = h;
    current = &f;
    f.begin = now();
    const bool observe = with_valuations && h < window.end - 6;
    if (observe) wave3::begin(count);
    try {
        original_tick(self);
    } catch (...) {
        if (observe) wave3::end();
        failed.store(true);
        throw;
    }
    if (observe) wave3::end();
    f.end = now();
    current = nullptr;
    f.after = hour();
    ++count;
    if (h == window.end + 6) sealed.store(true, std::memory_order_release);
}

bool write(FILE* out) {
    return write_trace(out, GetCurrentProcessId(), frequency, window, frames.get(), count);
}
} // namespace

bool active() noexcept { return image != nullptr; }

bool prepare(Byte* base, uint64_t mode) {
    wchar_t value[24]{};
    const auto n = GetEnvironmentVariableW(L"V3PERF_WEEK_WINDOW", value, 24);
    const auto flag = [](const wchar_t* name, bool& enabled) {
        wchar_t text[2]{};
        const auto size = GetEnvironmentVariableW(name, text, 2);
        enabled = size != 0;
        return !enabled || (size == 1 && text[0] == L'1');
    };
    bool with_tasks{};
    if (!flag(L"V3PERF_TASK_TIMING", with_tasks) ||
        !flag(L"V3PERF_INVESTMENT_TIMING", with_valuations)) return false;
    if (!n) return !with_tasks && !with_valuations;
    LARGE_INTEGER freq{};
    if (!base || n >= 24 || mode != feature::player ||
        GetEnvironmentVariableW(L"V3PERF_TASK_TEST", nullptr, 0) ||
        GetEnvironmentVariableW(L"V3PERF_SCHEDULE", nullptr, 0) ||
        !read_window(value, window) ||
        !QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;
    if (!profiling::tick_signature(base) || !profiling::task_signature(base)) return false;
    capacity = (window.end - window.start) / 6 + 3;
    frames.reset(new (std::nothrow) Frame[capacity]);
    if (!frames || (with_tasks && !timeline.reserve(capacity * Frame::capacity))) return false;
    frequency = freq.QuadPart;
    image = base;
    if (with_valuations && !valuation::prepare(base, window.start, window.end, frequency))
        return false;
    return profiling::install_tick(base, tick, original_tick) &&
           profiling::install_task(base, task, original_task);
}

void flush(const wchar_t* path) {
    static bool done{};
    if (done || !sealed.load(std::memory_order_acquire) || failed.load()) return;
    const auto publish = [](const std::wstring& name, bool (*writer)(FILE*)) {
        const auto tmp = name + L".tmp";
        auto* f = _wfopen(tmp.c_str(), L"w");
        if (!f) return false;
        const bool ok = writer(f);
        return !std::fclose(f) && ok &&
               MoveFileExW(tmp.c_str(), name.c_str(), MOVEFILE_REPLACE_EXISTING);
    };
    const std::wstring trace(path);
    const auto write_tasks = [](FILE* f) { return timeline.write(f, frequency); };
    if (timeline.enabled() && !publish(trace + L".timings", write_tasks)) return;
    if (with_valuations && !publish(trace + L".weekly.valuation", valuation::write)) return;
    // The mandatory summary is the completion marker for all requested files.
    done = publish(trace + L".weekly", write);
}
} // namespace v3::weekly
