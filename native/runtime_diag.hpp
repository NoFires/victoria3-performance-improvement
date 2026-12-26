#pragma once

#include <windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "build_id_parse.hpp"
#include "diag_log.hpp"

namespace v3::diag::runtime {

using StatsFn = void (WINAPI*)(unsigned long long*);
using DiagSummaryFn = size_t (WINAPI*)(char*, size_t, BOOL);
using CaptureBackTraceFn = USHORT (WINAPI*)(ULONG, ULONG, PVOID*, PULONG);

namespace detail {

inline wchar_t g_log_path[MAX_PATH + 64]{};
inline uint64_t g_mode = 0;
inline ULONGLONG g_start_tick = 0;
inline StatsFn g_task_stats = nullptr;
inline StatsFn g_extra_stats = nullptr;
inline DiagSummaryFn g_diag_summary = nullptr;
inline CaptureBackTraceFn g_capture_bt = nullptr;
inline LPTOP_LEVEL_EXCEPTION_FILTER g_prev_uef = nullptr;
inline PVOID g_veh_handle = nullptr;
inline bool g_external_loader = false;

inline std::atomic<bool> g_installed{false};
inline std::atomic<bool> g_tasks_ready{false};
inline std::atomic<bool> g_crash_logged{false};
inline std::atomic<bool> g_exit_logged{false};

inline bool write_raw(const char* data, size_t len) noexcept {
    if (!g_log_path[0] || !data || len == 0) return false;
    HANDLE file = CreateFileW(g_log_path, FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, data, static_cast<DWORD>(len), &written, nullptr);
    CloseHandle(file);
    return ok && written == static_cast<DWORD>(len);
}

inline size_t append_fmt(char* buf, size_t cap, size_t pos, const char* fmt, ...) noexcept {
    if (!buf || pos >= cap) return pos;
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(buf + pos, cap - pos, fmt, args);
    va_end(args);
    if (n <= 0) return pos;
    const size_t avail = cap - pos - 1;
    return pos + (static_cast<size_t>(n) > avail ? avail : static_cast<size_t>(n));
}

inline bool resolve_addr_module(const void* addr, char (&mod_name)[64], uintptr_t& rva) noexcept {
    std::memcpy(mod_name, "unknown", 8);
    rva = reinterpret_cast<uintptr_t>(addr);
    if (!addr) return false;
    HMODULE hm = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(addr), &hm) || !hm) {
        return false;
    }
    rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(hm);
    wchar_t full[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(hm, full, MAX_PATH);
    if (!n || n >= MAX_PATH) return true;
    const wchar_t* base = full;
    for (DWORD i = 0; i < n; ++i) {
        if (full[i] == L'\\' || full[i] == L'/') base = full + i + 1;
    }
    size_t j = 0;
    while (base[j] && j + 1 < sizeof(mod_name)) {
        const wchar_t ch = base[j];
        mod_name[j] = (ch >= 32 && ch < 127) ? static_cast<char>(ch) : '?';
        ++j;
    }
    mod_name[j] = '\0';
    return true;
}

inline size_t append_counter_snapshot(char* buf, size_t cap, size_t pos) noexcept {
    if (!g_tasks_ready.load(std::memory_order_acquire) || !g_task_stats || !g_extra_stats) {
        return pos;
    }
    unsigned long long task[19]{};
    unsigned long long extra[43]{};
    g_task_stats(task);
    g_extra_stats(extra);
    if (pos + 1 >= cap) return pos;
    pos += format_runtime_counters(buf + pos, cap - pos, task, extra);
    return pos;
}

inline size_t append_diag_summary(char* buf, size_t cap, size_t pos, BOOL reset_window) noexcept {
    if (!g_tasks_ready.load(std::memory_order_acquire) || !g_diag_summary) {
        return pos;
    }
    if (!buf || pos + 1 >= cap) return pos;
    const size_t avail = cap - pos;
    size_t n = g_diag_summary(buf + pos, avail, reset_window);
    if (n >= avail) n = avail - 1;
    pos += n;
    buf[pos] = '\0';
    if (n > 0 && buf[pos - 1] != '\n' && pos + 1 < cap) {
        buf[pos++] = '\n';
        buf[pos] = '\0';
    }
    return pos;
}

inline void log_crash_report(const char* source, EXCEPTION_POINTERS* ep,
                             void* const* frames, USHORT frame_count) noexcept {
    if (!ep || !ep->ExceptionRecord) return;
    if (g_crash_logged.exchange(true, std::memory_order_acq_rel)) return;

    const auto* rec = ep->ExceptionRecord;
    const uint32_t code = static_cast<uint32_t>(rec->ExceptionCode);
    SYSTEMTIME st{};
    GetSystemTime(&st);
    const ULONGLONG uptime_ms = g_start_tick ? (GetTickCount64() - g_start_tick) : 0ULL;

    char mod[64]{};
    uintptr_t rva = 0;
    resolve_addr_module(rec->ExceptionAddress, mod, rva);

    // Guarded by g_crash_logged exchange above; static avoids stack pressure on STACK_OVERFLOW.
    static char buf[8192]{};
    size_t pos = 0;
    pos = append_fmt(
        buf, sizeof(buf), pos,
        "===== V3Performance Runtime Crash (%s) =====\n"
        "timestamp_utc=%04u-%02u-%02uT%02u:%02u:%02uZ\n"
        "pid=%lu\ntid=%lu\nuptime_ms=%llu\n"
        "stage=runtime_crash\nreason=%s\n"
        "exception_code=0x%08lx (%s)\n"
        "fault_location=%s+0x%llx\n"
        "fault_ip=0x%llx\n"
        "mode=%llu\n",
        kPatchVersion,
        static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long>(GetCurrentThreadId()),
        static_cast<unsigned long long>(uptime_ms),
        source ? source : "unknown",
        static_cast<unsigned long>(code), exception_code_name(code),
        mod, static_cast<unsigned long long>(rva),
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(rec->ExceptionAddress)),
        static_cast<unsigned long long>(g_mode));

    if ((code == 0xC0000005u || code == 0xC0000006u) && rec->NumberParameters >= 2) {
        const char* op = rec->ExceptionInformation[0] == 0 ? "read"
                       : rec->ExceptionInformation[0] == 1 ? "write"
                       : rec->ExceptionInformation[0] == 8 ? "exec" : "other";
        pos = append_fmt(buf, sizeof(buf), pos, "access=%s target_addr=0x%llx\n",
                         op, static_cast<unsigned long long>(rec->ExceptionInformation[1]));
    }
#if defined(__x86_64__) || defined(_M_X64)
    if (ep->ContextRecord) {
        const auto* ctx = ep->ContextRecord;
        pos = append_fmt(
            buf, sizeof(buf), pos,
            "regs rip=0x%llx rsp=0x%llx rbp=0x%llx rcx=0x%llx rdx=0x%llx r8=0x%llx r9=0x%llx\n",
            static_cast<unsigned long long>(ctx->Rip),
            static_cast<unsigned long long>(ctx->Rsp),
            static_cast<unsigned long long>(ctx->Rbp),
            static_cast<unsigned long long>(ctx->Rcx),
            static_cast<unsigned long long>(ctx->Rdx),
            static_cast<unsigned long long>(ctx->R8),
            static_cast<unsigned long long>(ctx->R9));
    }
#endif
    if (frames && frame_count > 0) {
        pos = append_fmt(buf, sizeof(buf), pos, "backtrace:\n");
        for (USHORT i = 0; i < frame_count; ++i) {
            char fmod[64]{};
            uintptr_t frva = 0;
            resolve_addr_module(frames[i], fmod, frva);
            pos = append_fmt(buf, sizeof(buf), pos, "  #%02u %s+0x%llx\n",
                             static_cast<unsigned>(i), fmod,
                             static_cast<unsigned long long>(frva));
        }
    }
    pos = append_counter_snapshot(buf, sizeof(buf), pos);
    pos = append_diag_summary(buf, sizeof(buf), pos, FALSE);
    pos = append_fmt(buf, sizeof(buf), pos, "============================================\n\n");
    write_raw(buf, pos);
}

inline LONG WINAPI veh_handler(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    const uint32_t code = static_cast<uint32_t>(ep->ExceptionRecord->ExceptionCode);
    if (!is_fatal_exception_code(code)) return EXCEPTION_CONTINUE_SEARCH;
    if (g_crash_logged.load(std::memory_order_acquire)) return EXCEPTION_CONTINUE_SEARCH;

    char mod[64]{};
    uintptr_t rva = 0;
    resolve_addr_module(ep->ExceptionRecord->ExceptionAddress, mod, rva);
    bool involves_v3perf = is_v3perf_module_name(mod, g_external_loader);

    void* frames[16]{};
    USHORT count = 0;
    if (g_capture_bt) {
        count = g_capture_bt(1, 16, frames, nullptr);
        if (!involves_v3perf) {
            const USHORT check_n = count < 8 ? count : 8;
            for (USHORT i = 0; i < check_n; ++i) {
                char fmod[64]{};
                uintptr_t frva = 0;
                resolve_addr_module(frames[i], fmod, frva);
                if (is_v3perf_module_name(fmod, g_external_loader)) {
                    involves_v3perf = true;
                    break;
                }
            }
        }
    }
    if (involves_v3perf) {
        log_crash_report("veh_v3perf_fatal", ep, frames, count);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

inline LONG WINAPI uef_handler(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord) {
        void* frames[16]{};
        USHORT count = g_capture_bt ? g_capture_bt(1, 16, frames, nullptr) : 0;
        log_crash_report("unhandled_exception", ep, frames, count);
    }
    if (g_prev_uef) return g_prev_uef(ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace detail

inline void install(const std::wstring& primary_dir, uint64_t mode,
                    StatsFn task_stats, StatsFn extra_stats,
                    DiagSummaryFn diag_summary = nullptr) {
    if (detail::g_installed.exchange(true, std::memory_order_acq_rel)) return;
    detail::g_mode = mode;
    detail::g_start_tick = GetTickCount64();
    detail::g_task_stats = task_stats;
    detail::g_extra_stats = extra_stats;
    detail::g_diag_summary = diag_summary;
    detail::g_crash_logged.store(false, std::memory_order_release);
    detail::g_exit_logged.store(false, std::memory_order_release);
    // Resolve outside the exception handler. A third-party version.dll is not ours.
    detail::g_external_loader = GetModuleHandleW(L"V3PerformanceLoader.dll") != nullptr;

    const std::wstring resolved = resolve_writable_log_path(primary_dir);
    if (!resolved.empty() && resolved.size() < (sizeof(detail::g_log_path) / sizeof(wchar_t))) {
        rotate_log_if_large(resolved);
        std::memcpy(detail::g_log_path, resolved.c_str(), (resolved.size() + 1) * sizeof(wchar_t));
    }
    if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
        detail::g_capture_bt = reinterpret_cast<CaptureBackTraceFn>(
            reinterpret_cast<void*>(GetProcAddress(k32, "RtlCaptureStackBackTrace")));
    }
    detail::g_veh_handle = AddVectoredExceptionHandler(0, detail::veh_handler);
    detail::g_prev_uef = SetUnhandledExceptionFilter(detail::uef_handler);
}

inline void uninstall() noexcept {
    if (!detail::g_installed.exchange(false, std::memory_order_acq_rel)) return;
    if (detail::g_veh_handle) {
        RemoveVectoredExceptionHandler(detail::g_veh_handle);
        detail::g_veh_handle = nullptr;
    }
    SetUnhandledExceptionFilter(detail::g_prev_uef);
    detail::g_prev_uef = nullptr;
    detail::g_diag_summary = nullptr;
    detail::g_tasks_ready.store(false, std::memory_order_release);
}

inline void mark_tasks_ready() noexcept {
    detail::g_tasks_ready.store(true, std::memory_order_release);
}

inline void log_session_active(void* image_base, unsigned ideal_cores,
                               bool mem_ready, const int mem_vals[3],
                               const std::wstring& exe_dir) {
    if (!detail::g_log_path[0]) return;
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[2048]{};
    size_t pos = 0;
    pos = detail::append_fmt(
        buf, sizeof(buf), pos,
        "===== V3Performance Runtime Session (%s) =====\n"
        "timestamp_utc=%04u-%02u-%02uT%02u:%02u:%02uZ\n"
        "pid=%lu\nstage=runtime\nreason=session_active\n"
        "image_base=%p\nmode=%llu\nideal_cores=%u\n"
        "mem_ready=%d\nmimalloc_opts=%d,%d,%d\n",
        kPatchVersion,
        static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
        static_cast<unsigned long>(GetCurrentProcessId()),
        image_base, static_cast<unsigned long long>(detail::g_mode), ideal_cores,
        mem_ready ? 1 : 0, mem_vals[0], mem_vals[1], mem_vals[2]);
    if (detail::g_external_loader) {
        pos = detail::append_fmt(buf, sizeof(buf), pos, "bootstrap=plugin_entry\n");
    }
    const std::string extra = env_line(L"V3PERF_ACTIVATE_VIA", "activate_via") +
                              read_launcher_settings_fields(exe_dir) +
                              env_line(L"V3PERF_PACE_MS", "env_V3PERF_PACE_MS");
    if (!extra.empty()) {
        pos = detail::append_fmt(buf, sizeof(buf), pos, "%s", extra.c_str());
    }
    pos = detail::append_fmt(buf, sizeof(buf), pos, "===============================================\n\n");
    detail::write_raw(buf, pos);
}

inline void log_runtime_warning(const char* reason, const char* details) noexcept {
    if (!detail::g_log_path[0]) return;
    SYSTEMTIME st{};
    GetSystemTime(&st);
    const ULONGLONG uptime_ms = detail::g_start_tick ? (GetTickCount64() - detail::g_start_tick) : 0ULL;
    char buf[1024]{};
    size_t pos = 0;
    pos = detail::append_fmt(
        buf, sizeof(buf), pos,
        "===== V3Performance Runtime Warning (%s) =====\n"
        "timestamp_utc=%04u-%02u-%02uT%02u:%02u:%02uZ\n"
        "pid=%lu\nuptime_ms=%llu\nstage=runtime\nreason=%s\n%s"
        "===============================================\n\n",
        kPatchVersion,
        static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long long>(uptime_ms),
        reason ? reason : "unknown",
        details ? details : "");
    detail::write_raw(buf, pos);
}

inline void log_diag_snapshot(const char* reason, BOOL reset_window = FALSE) noexcept {
    if (!detail::g_installed.load(std::memory_order_acquire) || !detail::g_log_path[0]) return;
    SYSTEMTIME st{};
    GetSystemTime(&st);
    const ULONGLONG uptime_ms = detail::g_start_tick ? (GetTickCount64() - detail::g_start_tick) : 0ULL;
    char buf[8192]{};
    size_t pos = 0;
    pos = detail::append_fmt(
        buf, sizeof(buf), pos,
        "===== V3Performance Runtime Snapshot (%s) =====\n"
        "timestamp_utc=%04u-%02u-%02uT%02u:%02u:%02uZ\n"
        "pid=%lu\nuptime_ms=%llu\nstage=runtime\nreason=%s\nmode=%llu\n",
        kPatchVersion,
        static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long long>(uptime_ms),
        reason ? reason : "snapshot",
        static_cast<unsigned long long>(detail::g_mode));
    pos = detail::append_counter_snapshot(buf, sizeof(buf), pos);
    pos = detail::append_diag_summary(buf, sizeof(buf), pos, reset_window);
    pos = detail::append_fmt(buf, sizeof(buf), pos, "===============================================\n\n");
    detail::write_raw(buf, pos);
}

inline void log_session_exit() noexcept {
    if (!detail::g_installed.load(std::memory_order_acquire) || !detail::g_log_path[0]) return;
    if (detail::g_exit_logged.exchange(true, std::memory_order_acq_rel)) return;
    SYSTEMTIME st{};
    GetSystemTime(&st);
    const ULONGLONG uptime_ms = detail::g_start_tick ? (GetTickCount64() - detail::g_start_tick) : 0ULL;
    static char buf[8192]{};
    size_t pos = 0;
    pos = detail::append_fmt(
        buf, sizeof(buf), pos,
        "===== V3Performance Runtime Exit (%s) =====\n"
        "timestamp_utc=%04u-%02u-%02uT%02u:%02u:%02uZ\n"
        "pid=%lu\nuptime_ms=%llu\nstage=runtime\nreason=%s\nmode=%llu\n",
        kPatchVersion,
        static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long long>(uptime_ms),
        detail::g_crash_logged.load(std::memory_order_acquire) ? "process_exit_after_crash" : "session_exit",
        static_cast<unsigned long long>(detail::g_mode));
    pos = detail::append_counter_snapshot(buf, sizeof(buf), pos);
    pos = detail::append_diag_summary(buf, sizeof(buf), pos, FALSE);
    pos = detail::append_fmt(buf, sizeof(buf), pos, "===========================================\n\n");
    detail::write_raw(buf, pos);
}

inline const wchar_t* active_log_path() noexcept {
    return detail::g_log_path;
}

} // namespace v3::diag::runtime
