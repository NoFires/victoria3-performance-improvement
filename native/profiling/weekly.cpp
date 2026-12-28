#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include "../scheduling/features.hpp"
#include "weekly_trace.hpp"
#include "weekly_cost.hpp"
#include "valuation.hpp"

namespace v3::weekly {
namespace {
using Byte = unsigned char;
using Tick = void (WINAPI*)(Byte*);
using Task = void (WINAPI*)(void*, const Byte*);
Tick original_tick{};
Task original_task{};
Byte* image{};
Window window;
constexpr int capacity = 120 * 4 + 3;
Frame frames[capacity];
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
    auto* frame = current;
    if (!frame || __builtin_return_address(0) != image + 0x1486d6d)
        return original_task(logic, item);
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
    const auto elapsed = now() - start;
    active_detail = nullptr;
    inside = false;
    if (auto* row = frame->add(key < 0x612f000 ? key : 0, elapsed)) {
        row->queue_calls += detail.queue.calls;
        row->queue_ticks += detail.queue.ticks;
        row->score_calls += detail.score.calls;
        row->score_ticks += detail.score.ticks;
        row->mode2_calls += detail.mode2.calls;
        row->mode2_ticks += detail.mode2.ticks;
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
    try {
        original_tick(self);
    } catch (...) {
        failed.store(true);
        throw;
    }
    f.end = now();
    current = nullptr;
    f.after = hour();
    ++count;
    if (h == window.end + 6) sealed.store(true, std::memory_order_release);
}

template<class T> bool hook(unsigned rva, T callback, T& original) {
    return MH_CreateHook(image + rva, reinterpret_cast<void*>(callback),
                         reinterpret_cast<void**>(&original)) == MH_OK;
}

bool write(FILE* out) {
    if (std::fprintf(out, "week,2,%lu,%lld,%d,%d\n", GetCurrentProcessId(),
                     frequency, window.start, window.end) < 0) return false;
    for (int i = 0; i < count; ++i) {
        const auto& f = frames[i];
        if (!f.valid() || std::fprintf(out, "tick,%d,%d,%d,%lld,%lld,%u\n", i,
                f.hour, f.after, f.begin, f.end, f.nested) < 0) return false;
        for (const auto& row : f.rows)
            if (row.key && std::fprintf(out, "task,%d,%llu,%u,%lld,%llu,%llu,%llu,%llu,%llu,%llu\n",
                    i, row.key, row.calls, row.ticks, row.queue_calls, row.queue_ticks,
                    row.score_calls, row.score_ticks, row.mode2_calls, row.mode2_ticks) < 0)
                return false;
    }
    return true;
}
} // namespace

bool prepare(Byte* base, uint64_t mode) {
    wchar_t value[24]{};
    auto n = GetEnvironmentVariableW(L"V3PERF_WEEK_WINDOW", value, 24);
    wchar_t flag[2]{};
    const auto size = GetEnvironmentVariableW(L"V3PERF_INVESTMENT_TIMING", flag, 2);
    if (size && (size != 1 || flag[0] != L'1')) return false;
    if (!n) return !size;
    with_valuations = size != 0;
    LARGE_INTEGER freq{};
    if (!base || n >= 24 || mode != feature::player ||
        GetEnvironmentVariableW(L"V3PERF_TASK_TEST", nullptr, 0) ||
        !read_window(value, window) ||
        !QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;
    if (std::memcmp(base + 0xcb3dd0, "\x40\x55\x53\x56\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec\xf0\x00\x00\x00\x83", 24) ||
        std::memcmp(base + 0x1480100, "\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xe8\xfc\xff\xff\x48\x81\xec", 24) ||
        std::memcmp(base + 0x1486d62, "\x49\x8b\xd7\x49\x8b\xcd\xe8\x93\x93\xff\xff\xc5\xfb\x10\x74\x24\x48\x80\x7c\x24\x50\x00\x75\x2a", 24))
        return false;
    frequency = freq.QuadPart;
    image = base;
    if (with_valuations && !valuation::prepare(base, window.start, window.end, frequency))
        return false;
    return hook(0xcb3dd0, tick, original_tick) && hook(0x1480100, task, original_task);
}

extern "C" __declspec(dllexport) void WINAPI V3FlushWeekly(const wchar_t* path) {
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
    const std::wstring name(path);
    if (with_valuations && !publish(name + L".valuation", valuation::write)) return;
    done = publish(name, write);
}
} // namespace v3::weekly
