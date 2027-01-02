#include "../shared/build_id.hpp"
#include "../shared/diag_log.hpp"
#include "diag/runtime_diag.hpp"
#include "diag/log_counts.hpp"
#include "memory/gfx_driver_opt.hpp"
#include "memory/options.hpp"
#include "memory/token_lookup_fast.hpp"
#include "scheduling/features.hpp"
#include "scheduling/session_reset.hpp"
#include "scheduling/task_selection.hpp"
#include "../framework/include/v3mf.h"
#include "../framework/sdk/v3mf_performance.h"
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <string>
#ifdef V3_PROFILE
extern "C" void WINAPI V3FlushDiagnostics(const wchar_t*, uint64_t);
#endif

extern "C" int V3BindFrameworkServices(const unsigned char*, v3mf_register_host_service_fn,
                                        v3mf_post_host_event_main_fn);
extern "C" void WINAPI V3TaskStats(unsigned long long*);
extern "C" void WINAPI V3ExtraStats(unsigned long long*);
extern "C" size_t WINAPI V3FormatDiagSummary(char*, size_t, BOOL);
extern "C" BOOL WINAPI V3HasPendingDiagAlert();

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
template<class T>
const T* service(const V3MF_API* api, const char* id, const char* name) {
    const auto* table = static_cast<const T*>(api->get_service_from(id, name));
    return table && table->struct_size >= sizeof(T) && table->abi_version == 1 ? table : nullptr;
}

const V3MF_API* load_framework(const std::wstring& log_dir, const BuildCheck& check,
                               const V3PerfBootV1& boot) noexcept {
    if (GetModuleHandleW(L"V3ModFramework.dll") || GetModuleHandleW(L"v3mod_framework.dll")) {
        v3::diag::append_error_log(log_dir, "mod_framework", "framework_already_loaded", 0, {});
        return nullptr;
    }

    const std::wstring fw_path = v3::diag::join_path(log_dir, L"V3ModFramework.dll");
    const DWORD attr = GetFileAttributesW(fw_path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return nullptr;
    }

    HMODULE h = LoadLibraryExW(fw_path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!h) {
        v3::diag::append_error_log(log_dir, "mod_framework", "framework_load_failed",
                                   GetLastError(), "dll=V3ModFramework.dll\n");
        return nullptr;
    }
    v3::diag::append_error_log(log_dir, "mod_framework", "framework_loaded",
                               0, "dll=V3ModFramework.dll\n");
    const auto early = std::bit_cast<v3mf_host_init_early_sync_fn>(GetProcAddress(h, "v3mf_host_init_early_sync"));
    const auto identify = std::bit_cast<v3mf_set_exe_identity_fn>(GetProcAddress(h, "v3mf_set_exe_identity"));
    const auto publish = std::bit_cast<v3mf_register_host_service_fn>(GetProcAddress(h, "v3mf_register_host_service"));
    const auto post = std::bit_cast<v3mf_post_host_event_main_fn>(GetProcAddress(h, "v3mf_post_host_event_main"));
    const auto api = std::bit_cast<v3mf_get_api_fn>(GetProcAddress(h, "v3mf_get_api"));
    if (!early || !identify || !publish || !post || !api || !GetProcAddress(h, "v3mf_bundled_plugins_v1") ||
        !check.has_hash || identify(check.actual_size, check.actual_sha256) != V3MF_OK ||
        publish(V3PERF_BOOT_SERVICE, &boot) != V3MF_OK) return nullptr;
    // Optional telemetry must never block startup or enable a disabled hook.
    (void)publish(V3PERF_LOG_FILTER_SERVICE, &v3::log_filter::counts_service);
    if (V3BindFrameworkServices(reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr)),
                                publish, post) != V3MF_OK || early() != V3MF_OK) return nullptr;
    return api();
}
} // namespace

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
    } else if (reason == DLL_PROCESS_DETACH) {
        v3::diag::set_host_logger(nullptr);
        v3::diag::runtime::log_session_exit();
        if (!reserved) {
            v3::gfx_driver_opt::rollback();
        }
        v3::token_lookup_fast::shutdown();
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
#ifdef V3_PROFILE
    constexpr int profile = 1;
#else
    constexpr int profile = 0;
#endif
    static const V3PerfBootV1 boot{sizeof(boot), 1, mode, record, length != 0, profile};
    const auto* api = load_framework(log_dir, check, boot);
    if (!V3MF_HAS(api, get_service_from)) {
        v3::diag::append_error_log(log_dir, "mod_framework", "early_init_unavailable", 0, {});
        signal_tasks_ready_event();
        return;
    }
    if (V3MF_HAS(api, log)) {
        v3::diag::set_host_logger(api->log);
    }
    auto* const exe_image = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    // Install the 5 public session_reset hooks unconditionally so v3perf.session.v1
    // and V3MF_EVENT_SESSION_RESET remain live even when all 5 built-in plugins are
    // disabled or memory_only skips V3StartTasks.
    if (!v3::session_reset::install_standalone(exe_image)) {
        v3::diag::append_error_log(log_dir, "v3run", "session_reset_install_failed", GetLastError(), {});
    }
    const auto* memory = service<V3PerfMemoryV1>(api, "v3_memory", V3PERF_MEMORY_SERVICE);
    const auto* simulation = service<V3PerfSimulationV1>(api, "v3_simulation", V3PERF_SIMULATION_SERVICE);
    const auto* rendering = service<V3PerfRenderingV1>(api, "v3_rendering", V3PERF_RENDERING_SERVICE);
    const auto* diagnostics = service<V3PerfDiagnosticsV1>(api, "v3_diagnostics", V3PERF_DIAGNOSTICS_SERVICE);
    mode = v3::feature::sanitize_subset(
        boot.requested & ((memory ? memory->mask : 0) | (simulation ? simulation->mask : 0) |
                          (rendering ? rendering->mask : 0) | (diagnostics ? diagnostics->mask : 0)));
    const bool run_tasks = mode && mode != v3::feature::memory_only;
    v3::diag::runtime::install(log_dir, mode, &V3TaskStats, &V3ExtraStats, &V3FormatDiagSummary);
    const v3::TaskSelection selected{memory != nullptr, diagnostics != nullptr, simulation,
                                     rendering && rendering->scene_caches ? rendering : nullptr,
                                     boot.requested};
    if (run_tasks && !V3StartTasks(mode, record, selected)) {
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "mode=%llu\nrecord=%d\n",
                      static_cast<unsigned long long>(mode), record ? 1 : 0);
        v3::diag::append_error_log(log_dir, "v3run", "v3start_tasks_failed", GetLastError(), buf);
        signal_tasks_ready_event();
        return;
    }
    if (run_tasks) v3::log_filter::enable_counts();
    signal_tasks_ready_event();
    if (run_tasks) v3::diag::runtime::mark_tasks_ready();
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
        // Tables are borrowed. A provider may have been retired since the previous sample.
        const auto* scheduler = service<V3PerfSchedulerV1>(api, "v3_scheduler", V3PERF_SCHEDULER_SERVICE);
        memory = service<V3PerfMemoryV1>(api, "v3_memory", V3PERF_MEMORY_SERVICE);
        const bool run_scheduler = scheduler && scheduler->active && scheduler->sample;
        const unsigned active = run_scheduler ? scheduler->sample() : 0;
        const auto read_memory = [memory](int* values) {
            return memory && memory->snapshot && memory->snapshot(values);
        };
        if (!logged_session) {
            int init_vals[3]{};
            const BOOL init_ready = read_memory(init_vals);
            v3::diag::runtime::log_session_active(
                static_cast<void*>(GetModuleHandleW(nullptr)), active,
                init_ready != FALSE, init_vals, exe_dir);
            if (memory && (!init_ready || init_vals[0] != 0 || init_vals[1] != 10 || init_vals[2] != segment_delay)) {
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
        if ((sample_tick++ % 10u) == 0u && run_tasks) {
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
            if (memory && !logged_mem_warn && sample_tick == 11u) {
                int chk[3]{};
                const BOOL ok = read_memory(chk);
                if (!ok || chk[0] != 0 || chk[1] != 10 || chk[2] != segment_delay) {
                    char wbuf[128]{};
                    std::snprintf(wbuf, sizeof(wbuf), "mem_ready=%d\nmimalloc_opts=%d,%d,%d\n",
                                  ok ? 1 : 0, chk[0], chk[1], chk[2]);
                    v3::diag::runtime::log_runtime_warning("mimalloc_opts_mismatch", wbuf);
                    logged_mem_warn = true;
                }
            }
        }
        if (!record && run_tasks) {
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
        diagnostics = service<V3PerfDiagnosticsV1>(api, "v3_diagnostics", V3PERF_DIAGNOSTICS_SERVICE);
        if (record && diagnostics && diagnostics->write) {
#ifdef V3_PROFILE
            if ((mode & v3::feature::mp_resync_guard) && sample_tick % 60u == 0u)
                v3::diag::runtime::log_diag_snapshot("mp_snapshot", FALSE);
            V3FlushDiagnostics(trace, mode);
#endif
            int values[3]{};
            const BOOL ready = read_memory(values);
            unsigned long long counters[66]{};
            if (mode) {
                V3TaskStats(counters);
                if (memory && memory->commit) memory->commit(counters + 19);
                V3ExtraStats(counters + 23);
            }
            diagnostics->write(trace, mode, active, ready, values, counters);
        }
        Sleep(1000);
    }
}
