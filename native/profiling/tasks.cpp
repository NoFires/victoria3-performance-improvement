// Benchmark-only timing for Victoria 3 1.15.3. The game discards sub-ms
// remainders for each task before aggregating its built-in timing table.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "timing_hooks.hpp"
#include "task_trace.hpp"
#include "../scheduling/features.hpp"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include "../diag/seed_trace.hpp"

namespace v3::weekly {
bool active() noexcept;
void flush(const wchar_t*);
}

bool prepare_handoffs(unsigned char*, unsigned);
void flush_handoffs(const wchar_t*);
bool prepare_dispatch(unsigned char*, unsigned);
void flush_dispatch(const wchar_t*);
bool prepare_calls(unsigned char*, unsigned);
void flush_calls(const wchar_t*);
namespace v3::migration { void flush_lookup(const wchar_t*); }
namespace v3::wall_profile { void flush(const wchar_t*); }
void flush_save(const wchar_t*);
void flush_opt_probe(const wchar_t*);

namespace {
using Execute = void (WINAPI*)(void*, const unsigned char*);
Execute execute;
uintptr_t image;
struct Row {
    v3::profiling::TaskSpan span;
    unsigned sequence;
};
constexpr unsigned capacity = 8192;
Row data[capacity];
std::atomic<unsigned> head{}, tail{};
std::atomic<DWORD> writer{};
unsigned sequence{};

void WINAPI timed(void* logic, const unsigned char* task) {
    if (reinterpret_cast<uintptr_t>(__builtin_return_address(0)) != image + 0x1486d6d)
        return execute(logic, task);
    auto seed_guard = v3::seed_trace::make_guard(static_cast<const unsigned char*>(logic), task);
    const auto id = GetCurrentThreadId();
    DWORD previous = 0;
    if (writer.load(std::memory_order_relaxed) != id &&
        !writer.compare_exchange_strong(previous, id)) return execute(logic, task);
    uintptr_t key;
    std::memcpy(&key, task + 8, sizeof(key));
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    execute(logic, task);
    QueryPerformanceCounter(&b);
    ++sequence;
    const unsigned pos = head.load(std::memory_order_relaxed);
    if (pos - tail.load(std::memory_order_acquire) == capacity) return;
    data[pos % capacity] = {{a.QuadPart, b.QuadPart, key - image}, sequence};
    head.store(pos + 1, std::memory_order_release);
}
} // namespace

bool prepare_profile(unsigned char* base, unsigned mode) {
    image = reinterpret_cast<uintptr_t>(base);
    return v3::profiling::task_signature(base) &&
           prepare_handoffs(base, mode) && prepare_dispatch(base, mode) &&
           prepare_calls(base, mode) && v3::profiling::install_task(base, timed, execute);
}

// Only the controller touches disk. A sequence gap invalidates a timing report.
extern "C" __declspec(dllexport) void WINAPI V3FlushProfile(const wchar_t* path) {
    v3::wall_profile::flush((std::wstring(path) + L".wall_profile").c_str());
    flush_opt_probe((std::wstring(path) + L".opt_probe").c_str());
    v3::migration::flush_lookup((std::wstring(path) + L".lookup").c_str());
    flush_save((std::wstring(path) + L".save").c_str());
    unsigned pos = tail.load(std::memory_order_relaxed);
    const unsigned limit = head.load(std::memory_order_acquire);
    if (limit == pos) return;
    flush_handoffs((std::wstring(path) + L".sync").c_str());
    flush_dispatch((std::wstring(path) + L".dispatch").c_str());
    flush_calls((std::wstring(path) + L".calls").c_str());
    auto f = _wfopen(path, L"a");
    if (!f) return;
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    while (pos != limit) {
        const auto& row = data[pos++ % capacity];
        row.span.write(f, row.sequence, frequency.QuadPart);
    }
    std::fclose(f);
    tail.store(pos, std::memory_order_release);
}

// Keep the existing continuous profiler ABI and file formats for explicit
// experiments. A single-player window owns its own complete, bounded trace.
extern "C" __declspec(dllexport) void WINAPI V3FlushDiagnostics(const wchar_t* path, uint64_t mode) {
    if (v3::weekly::active()) {
        v3::weekly::flush(path);
    } else if (mode & (v3::feature::timing | v3::feature::opt_probe | v3::feature::wall_profile)) {
        V3FlushProfile((std::wstring(path) + L".timings").c_str());
    }
}
