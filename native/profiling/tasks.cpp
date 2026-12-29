// Benchmark-only timing for Victoria 3 1.15.3. The game discards sub-ms
// remainders for each task before aggregating its built-in timing table.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include "../diag/seed_trace.hpp"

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
    long long begin, end;
    uintptr_t key;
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
    data[pos % capacity] = {a.QuadPart, b.QuadPart, key - image, sequence};
    head.store(pos + 1, std::memory_order_release);
}
} // namespace

bool prepare_profile(unsigned char* base, unsigned mode) {
    const unsigned char signature[] = {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,
        0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0xe8,0xfc,0xff,0xff,0x48,0x81,0xec};
    const unsigned char site[] = {0x49,0x8b,0xd7,0x49,0x8b,0xcd,0xe8,0x93,0x93,0xff,0xff};
    image = reinterpret_cast<uintptr_t>(base);
    return prepare_handoffs(base, mode) && prepare_dispatch(base, mode) &&
           prepare_calls(base, mode) &&
           !std::memcmp(base + 0x1480100, signature, sizeof(signature)) &&
           !std::memcmp(base + 0x1486d62, site, sizeof(site)) &&
           MH_CreateHook(base + 0x1480100, reinterpret_cast<void*>(timed),
                         reinterpret_cast<void**>(&execute)) == MH_OK;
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
        std::fprintf(f, "%u,%llx,%lld,%lld,%lld\n", row.sequence, row.key,
                     row.begin, row.end, frequency.QuadPart);
    }
    std::fclose(f);
    tail.store(pos, std::memory_order_release);
}
