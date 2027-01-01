#include "../shared/build_id.hpp"
#include "../shared/diag_log.hpp"
#include "diag/runtime_diag.hpp"
#include "memory/options.hpp"
#include "scheduling/features.hpp"
#include "../framework/include/v3mf.h"
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <string>
#ifdef V3_PROFILE
extern "C" __declspec(dllimport) void WINAPI V3FlushDiagnostics(const wchar_t*, uint64_t);
#endif

extern "C" __declspec(dllimport) unsigned WINAPI V3ScheduleSample();
extern "C" __declspec(dllimport) BOOL WINAPI V3ApplyMemoryDefaults();
extern "C" __declspec(dllimport) BOOL WINAPI V3MemorySnapshot(int*);
extern "C" __declspec(dllimport) BOOL WINAPI V3CommitSnapshot(unsigned long long*);
extern "C" __declspec(dllimport) BOOL WINAPI V3StartTasks(uint64_t, BOOL);
extern "C" __declspec(dllimport) void WINAPI V3TaskStats(unsigned long long*);
extern "C" __declspec(dllimport) void WINAPI V3ExtraStats(unsigned long long*);
extern "C" __declspec(dllimport) size_t WINAPI V3FormatDiagSummary(char*, size_t, BOOL);
extern "C" __declspec(dllimport) BOOL WINAPI V3HasPendingDiagAlert();

namespace {
uint64_t snapshot_fingerprint(const unsigned long long task[19],
                              const unsigned long long extra[43]) noexcept {
    uint64_t h = 14695981039346656037ULL;
    auto mix_u64 = [&](unsigned long long v) noexcept {
        for (int b = 0; b < 8; ++b) {
            h ^= static_cast<uint64_t>((v >> (b * 8)) & 0xffULL);
            h *= 1099511628211ULL;
        }
    };
    for (int i = 0; i < 19; ++i) mix_u64(task[i]);
    // Hash simulation/activity counters only (skip extra[1] frames_rendered and
    // extra[22..23] gui_upd_skips/gui_upd_runs, which tick while idle/paused).
    mix_u64(extra[0]);
    for (int i = 2; i <= 21; ++i) mix_u64(extra[i]);
    for (int i = 24; i <= 42; ++i) mix_u64(extra[i]);
    return h;
}
void signal_tasks_ready_event() noexcept {
    wchar_t name[64]{};
    if (!v3::low_mem_gfx::format_tasks_ready_event_name(GetCurrentProcessId(), name, 64)) return;
    if (HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, name)) {
        SetEvent(h);
        CloseHandle(h);
    }
}
void maybe_load_mod_framework(const std::wstring& log_dir, bool record, const BuildCheck& check) noexcept {
    wchar_t opt[16]{};
    const DWORD n = GetEnvironmentVariableW(L"V3PERF_MOD_FRAMEWORK", opt, 16);
    const bool explicit_on = (n == 1 && opt[0] == L'1');
    const bool explicit_off = (n == 1 && opt[0] == L'0');
    if (explicit_off) return;
    if (record && !explicit_on) return;

    if (GetModuleHandleW(L"V3ModFramework.dll") || GetModuleHandleW(L"v3mod_framework.dll")) {
        v3::diag::append_error_log(log_dir, "mod_framework", "framework_already_loaded", 0, {});
        return;
    }

    const std::wstring fw_path = v3::diag::join_path(log_dir, L"V3ModFramework.dll");
    const DWORD attr = GetFileAttributesW(fw_path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return;
    }

    HMODULE h = LoadLibraryExW(fw_path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!h) {
        v3::diag::append_error_log(log_dir, "mod_framework", "framework_load_failed",
                                   GetLastError(), "dll=V3ModFramework.dll\n");
        return;
    }
    v3::diag::append_error_log(log_dir, "mod_framework", "framework_loaded",
                               0, "dll=V3ModFramework.dll\n");
    const auto early = std::bit_cast<v3mf_host_init_early_sync_fn>(GetProcAddress(h, "v3mf_host_init_early_sync"));
    if (!early) return; // A v1 host must still initialize on its first main-thread poll.
    const auto identify = std::bit_cast<v3mf_set_exe_identity_fn>(GetProcAddress(h, "v3mf_set_exe_identity"));
    if (identify && check.has_hash) identify(check.actual_size, check.actual_sha256);
    const auto publish = std::bit_cast<v3mf_register_host_service_fn>(GetProcAddress(h, "v3mf_register_host_service"));
    const auto post = std::bit_cast<v3mf_post_host_event_main_fn>(GetProcAddress(h, "v3mf_post_host_event_main"));
    using Bind = int (*)(const unsigned char*, v3mf_register_host_service_fn, v3mf_post_host_event_main_fn);
    if (HMODULE tasks = GetModuleHandleW(L"V3TaskQueue.dll")) {
        const auto bind = std::bit_cast<Bind>(GetProcAddress(tasks, "V3BindFrameworkServices"));
        if (bind && publish && post && bind(reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr)),
                                             publish, post) != V3MF_OK)
            v3::diag::append_error_log(log_dir, "mod_framework", "services_unavailable", 0, {});
    }
    if (early() != V3MF_OK)
        v3::diag::append_error_log(log_dir, "mod_framework", "early_init_unavailable", 0, {});
}
} // namespace

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
    } else if (reason == DLL_PROCESS_DETACH) {
        v3::diag::runtime::log_session_exit();
    }
    return TRUE;
}

extern "C" __declspec(dllexport) void WINAPI V3Run() {
    // All entry points resolve this same DLL. Even a duplicate load must not
    // initialize the task hooks or start a second scheduler loop.
    static std::atomic_flag started = ATOMIC_FLAG_INIT;
    if (started.test_and_set(std::memory_order_relaxed)) return;

    wchar_t exe[32768]{};
    auto n = GetModuleFileNameW(nullptr, exe, 32768);
    if (!n || n >= 32768) {
        signal_tasks_ready_event();
        return;
    }
    const std::wstring exe_dir = v3::diag::dir_of(std::wstring(exe, n));
    const std::wstring log_dir = v3::diag::join_path(exe_dir, L"V3Performance");
    const BuildCheck check = check_build(exe);
    if (!check.ok) {
        std::string details = "exe_name=" + v3::diag::module_basename_utf8(exe) + "\n";
        details += v3::diag::read_launcher_settings_fields(exe_dir);
        details += format_build_check(check);
        v3::diag::append_error_log(log_dir, "v3run", check.reason, check.win32_error, details);
        signal_tasks_ready_event();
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
        signal_tasks_ready_event();
        return;
    }
    if (length) {
        if (std::wcsspn(test, L"0123456789") != length) {
            v3::diag::append_error_log(log_dir, "v3run", "task_test_env_non_numeric", 0,
                                       "V3PERF_TASK_TEST=" + v3::diag::wide_to_utf8(test) + "\n");
            signal_tasks_ready_event();
            return;
        }
        wchar_t* end;
        errno = 0;
        mode = std::wcstoull(test, &end, 10);
        if (errno || *end || !v3::feature::valid(mode)) {
            v3::diag::append_error_log(log_dir, "v3run", "task_test_mode_invalid", 0,
                                       "V3PERF_TASK_TEST=" + v3::diag::wide_to_utf8(test) + "\n");
            signal_tasks_ready_event();
            return;
        }
    }
    v3::memory::prepare_environment();
    V3ApplyMemoryDefaults();
    v3::diag::runtime::install(log_dir, mode, &V3TaskStats, &V3ExtraStats, &V3FormatDiagSummary);
    if (mode != v3::feature::memory_only && !V3StartTasks(mode, record)) {
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "mode=%llu\nrecord=%d\n",
                      static_cast<unsigned long long>(mode), record ? 1 : 0);
        v3::diag::append_error_log(log_dir, "v3run", "v3start_tasks_failed", GetLastError(), buf);
        signal_tasks_ready_event();
        return;
    }
    maybe_load_mod_framework(log_dir, record, check);
    signal_tasks_ready_event();
    if (mode != v3::feature::memory_only) v3::diag::runtime::mark_tasks_ready();
    bool run_scheduler = !length;
    if (record && length && (mode & v3::feature::mp_resync_guard)) {
        wchar_t opt[2]{};
        run_scheduler = GetEnvironmentVariableW(L"V3PERF_TEST_SCHEDULER", opt, 2) == 1 && opt[0] == L'1';
    }
    bool logged_session = false;
    bool logged_mem_warn = false;
    bool logged_zero_cores = false;
    const int segment_delay = v3::memory::expected_segment_delay();
    bool logged_astar_fb = false;
    unsigned zero_core_streak = 0;
    unsigned sample_tick = 0;
    unsigned periodic_ticks = 0;
    uint64_t last_snap_fp = 0;
    bool has_snap_fp = false;
    for (;;) {
        const unsigned active = run_scheduler ? V3ScheduleSample() : 0;
        if (!logged_session) {
            int init_vals[3]{};
            const BOOL init_ready = V3MemorySnapshot(init_vals);
            v3::diag::runtime::log_session_active(
                static_cast<void*>(GetModuleHandleW(nullptr)), active,
                init_ready != FALSE, init_vals, exe_dir);
            if (!init_ready || init_vals[0] != 0 || init_vals[1] != 10 || init_vals[2] != segment_delay) {
                char wbuf[128]{};
                std::snprintf(wbuf, sizeof(wbuf), "mem_ready=%d\nmimalloc_opts=%d,%d,%d\n",
                              init_ready ? 1 : 0, init_vals[0], init_vals[1], init_vals[2]);
                v3::diag::runtime::log_runtime_warning("mimalloc_opts_mismatch", wbuf);
                logged_mem_warn = true;
            }
            logged_session = true;
        }
        if (run_scheduler) {
            if (active == 0) {
                if (++zero_core_streak == 5 && !logged_zero_cores) {
                    v3::diag::runtime::log_runtime_warning(
                        "scheduler_zero_cores",
                        "detail=V3ScheduleSample returned 0 active ideal cores for 5 consecutive samples\n");
                    logged_zero_cores = true;
                }
            } else {
                zero_core_streak = 0;
            }
        }
        if ((sample_tick++ % 10u) == 0u && mode != v3::feature::memory_only) {
            if (!logged_astar_fb && (mode & v3::feature::astar_fast)) {
                unsigned long long extra[43]{};
                V3ExtraStats(extra);
                if (extra[13] > 0) {
                    char wbuf[128]{};
                    std::snprintf(wbuf, sizeof(wbuf), "astar_hits=%llu\nastar_fallbacks=%llu\n",
                                  extra[12], extra[13]);
                    v3::diag::runtime::log_runtime_warning("astar_fallback_detected", wbuf);
                    logged_astar_fb = true;
                }
            }
            if (!logged_mem_warn && sample_tick == 11u) {
                int chk[3]{};
                const BOOL ok = V3MemorySnapshot(chk);
                if (!ok || chk[0] != 0 || chk[1] != 10 || chk[2] != segment_delay) {
                    char wbuf[128]{};
                    std::snprintf(wbuf, sizeof(wbuf), "mem_ready=%d\nmimalloc_opts=%d,%d,%d\n",
                                  ok ? 1 : 0, chk[0], chk[1], chk[2]);
                    v3::diag::runtime::log_runtime_warning("mimalloc_opts_mismatch", wbuf);
                    logged_mem_warn = true;
                }
            }
        }
        if (!record && mode != v3::feature::memory_only) {
            if (!has_snap_fp) {
                unsigned long long task[19]{};
                unsigned long long extra[43]{};
                V3TaskStats(task);
                V3ExtraStats(extra);
                last_snap_fp = snapshot_fingerprint(task, extra);
                has_snap_fp = true;
            }
            if (V3HasPendingDiagAlert()) {
                v3::diag::runtime::log_diag_snapshot("diag_alert", FALSE);
                unsigned long long task[19]{};
                unsigned long long extra[43]{};
                V3TaskStats(task);
                V3ExtraStats(extra);
                last_snap_fp = snapshot_fingerprint(task, extra);
                periodic_ticks = 0;
            } else if (++periodic_ticks >= 60u) {
                periodic_ticks = 0;
                unsigned long long task[19]{};
                unsigned long long extra[43]{};
                V3TaskStats(task);
                V3ExtraStats(extra);
                const uint64_t fp = snapshot_fingerprint(task, extra);
                if (fp != last_snap_fp) {
                    v3::diag::runtime::log_diag_snapshot("periodic_snapshot", FALSE);
                    last_snap_fp = fp;
                }
            }
        }
        if (record) {
#ifdef V3_PROFILE
            if ((mode & v3::feature::mp_resync_guard) && sample_tick % 60u == 0u)
                v3::diag::runtime::log_diag_snapshot("mp_snapshot", FALSE);
            V3FlushDiagnostics(trace, mode);
#endif
            int values[3]{};
            const BOOL ready = V3MemorySnapshot(values);
            if (FILE* file = _wfopen(trace, L"a")) {
                std::fprintf(file, "%lu,%llu,%p,%u,%d,%d,%d,%d", GetCurrentProcessId(),
                             GetTickCount64(), static_cast<void*>(GetModuleHandleW(nullptr)),
                             active, ready, values[0], values[1], values[2]);
                if (mode) {
                    unsigned long long counters[66]{};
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
