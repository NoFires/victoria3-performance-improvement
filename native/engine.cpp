#include "build_id.hpp"
#include "scheduling/features.hpp"
#include <cstdint>
#include <cstdio>
#include <cwchar>
#ifdef V3_PROFILE
#include <string>
extern "C" __declspec(dllimport) void WINAPI V3FlushProfile(const wchar_t*);
#endif

extern "C" __declspec(dllimport) unsigned WINAPI V3ScheduleSample();
extern "C" __declspec(dllimport) BOOL WINAPI V3MemorySnapshot(int*);
extern "C" __declspec(dllimport) BOOL WINAPI V3CommitSnapshot(unsigned long long*);
extern "C" __declspec(dllimport) BOOL WINAPI V3StartTasks(uint64_t, BOOL);
extern "C" __declspec(dllimport) void WINAPI V3TaskStats(unsigned long long*);
extern "C" __declspec(dllimport) void WINAPI V3ExtraStats(unsigned long long*);

extern "C" __declspec(dllexport) void WINAPI V3Run() {
    wchar_t exe[32768]{};
    auto n = GetModuleFileNameW(nullptr, exe, 32768);
    if (!n || n >= 32768 || !supported_build(exe)) return;
    wchar_t trace[32768]{};
    n = GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", trace, 32768);
    const bool record = n && n < 32768;
    wchar_t test[22]{};
    uint64_t mode = v3::feature::player;
    const DWORD length = record ? GetEnvironmentVariableW(L"V3PERF_TASK_TEST", test, sizeof(test) / sizeof(*test)) : 0;
    if (length >= sizeof(test) / sizeof(*test)) return;
    if (length) {
        if (std::wcsspn(test, L"0123456789") != length) return;
        wchar_t* end;
        errno = 0;
        mode = std::wcstoull(test, &end, 10);
        if (errno || *end || !v3::feature::valid(mode)) return;
    }
    if (mode != v3::feature::memory_only && !V3StartTasks(mode, record)) return;
#ifdef V3_PROFILE
    const auto profile = std::wstring(trace) + L".timings";
#endif
    for (;;) {
        // Isolated probes change one path at a time. A regular Play launch
        // combines the selected task work with live CPU topology updates.
        const unsigned active = length ? 0 : V3ScheduleSample();
        if (record) {
#ifdef V3_PROFILE
            if (mode & (v3::feature::timing | v3::feature::opt_probe)) V3FlushProfile(profile.c_str());
#endif
            int values[3]{};
            const BOOL ready = V3MemorySnapshot(values);
            if (FILE* file = _wfopen(trace, L"a")) {
                std::fprintf(file, "%lu,%llu,%p,%u,%d,%d,%d,%d", GetCurrentProcessId(),
                             GetTickCount64(), static_cast<void*>(GetModuleHandleW(nullptr)),
                             active, ready, values[0], values[1], values[2]);
                if (mode) {
                    unsigned long long counters[35]{};
                    V3TaskStats(counters);
                    V3CommitSnapshot(counters + 19);
                    V3ExtraStats(counters + 23);
                    std::fprintf(file, ",%llu", static_cast<unsigned long long>(mode));
                    for (auto counter : counters) std::fprintf(file, ",%llu", counter);
                }
                std::fputc('\n', file);
                std::fclose(file);
            }
        }
        Sleep(1000);
    }
}
