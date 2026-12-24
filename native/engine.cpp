#include "build_id.hpp"
#include "diag_log.hpp"
#include "scheduling/features.hpp"
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <string>
#ifdef V3_PROFILE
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
    if (!n || n >= 32768) return;
    const std::wstring exe_dir = v3::diag::dir_of(std::wstring(exe, n));
    const std::wstring log_dir = v3::diag::join_path(exe_dir, L"V3Performance");
    const BuildCheck check = check_build(exe);
    if (!check.ok) {
        std::string details = "exe_path=" + v3::diag::wide_to_utf8(exe) + "\n";
        details += v3::diag::read_launcher_settings_fields(exe_dir);
        details += format_build_check(check);
        v3::diag::append_error_log(log_dir, "v3run", check.reason, check.win32_error, details);
        return;
    }
    wchar_t trace[32768]{};
    n = GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", trace, 32768);
    const bool record = n && n < 32768;
    wchar_t test[22]{};
    uint64_t mode = v3::feature::player;
    const DWORD length = record ? GetEnvironmentVariableW(L"V3PERF_TASK_TEST", test, sizeof(test) / sizeof(*test)) : 0;
    if (length >= sizeof(test) / sizeof(*test)) {
        v3::diag::append_error_log(log_dir, "v3run", "task_test_env_too_long", 0, {});
        return;
    }
    if (length) {
        if (std::wcsspn(test, L"0123456789") != length) {
            v3::diag::append_error_log(log_dir, "v3run", "task_test_env_non_numeric", 0,
                                       "V3PERF_TASK_TEST=" + v3::diag::wide_to_utf8(test) + "\n");
            return;
        }
        wchar_t* end;
        errno = 0;
        mode = std::wcstoull(test, &end, 10);
        if (errno || *end || !v3::feature::valid(mode)) {
            v3::diag::append_error_log(log_dir, "v3run", "task_test_mode_invalid", 0,
                                       "V3PERF_TASK_TEST=" + v3::diag::wide_to_utf8(test) + "\n");
            return;
        }
    }
    if (mode != v3::feature::memory_only && !V3StartTasks(mode, record)) {
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "mode=%llu\nrecord=%d\n",
                      static_cast<unsigned long long>(mode), record ? 1 : 0);
        v3::diag::append_error_log(log_dir, "v3run", "v3start_tasks_failed", GetLastError(), buf);
        return;
    }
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
                    unsigned long long counters[39]{};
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
