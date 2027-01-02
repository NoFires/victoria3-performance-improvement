#pragma once

#include <windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "../../shared/build_id_parse.hpp"
#include "../../shared/diag_log.hpp"

namespace v3::diag::runtime {

using StatsFn = void (WINAPI*)(unsigned long long*);
using DiagSummaryFn = size_t (WINAPI*)(char*, size_t, BOOL);
using CaptureBackTraceFn = USHORT (WINAPI*)(ULONG, ULONG, PVOID*, PULONG);

namespace detail {

// Full day and freeze tables plus 16 long PDX entries exceed 8 KiB.
inline constexpr size_t kReportBytes = 16 * 1024;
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

#ifdef V3_PROFILE
// A first-chance exception can be handled by the game. It must not consume g_crash_logged.
namespace fault_note {
struct Image { const wchar_t* name; char id; uintptr_t base{}; uint32_t size{}; };
inline Image images[] = {
    {nullptr, 'E'}, {L"V3TaskQueue.dll", 'T'}, {L"V3ModFramework.dll", 'F'},
    {L"v3_scheduler.dll", 'S'}, {L"v3_memory.dll", 'M'}, {L"version.dll", 'V'},
    {L"v3_simulation.dll", 'A'}, {L"v3_rendering.dll", 'R'}, {L"v3_diagnostics.dll", 'D'}
};
inline HANDLE file = INVALID_HANDLE_VALUE;
inline SRWLOCK gate = SRWLOCK_INIT;
inline std::atomic<bool> enabled{false};
inline std::atomic<DWORD> reporting[8]{};

inline void open() noexcept {
    wchar_t opt[2]{};
    const DWORD trace = GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr, 0);
    if (!g_log_path[0] || trace <= 1 || trace > 32768 ||
        GetEnvironmentVariableW(L"V3PERF_FAULT_NOTE", opt, 2) != 1 || opt[0] != L'1') return;
    AcquireSRWLockExclusive(&gate);
    for (auto& m : images) {
        const auto* p = reinterpret_cast<const uint8_t*>(GetModuleHandleW(m.name));
        m.base = reinterpret_cast<uintptr_t>(p);
        m.size = p ? parse_pe_summary(p, 4096).image_size : 0;
    }
    file = CreateFileW(g_log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE |
                       FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    enabled.store(file != INVALID_HANDLE_VALUE, std::memory_order_release);
    ReleaseSRWLockExclusive(&gate);
}

inline void close() noexcept {
    enabled.store(false, std::memory_order_release);
    AcquireSRWLockExclusive(&gate);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    file = INVALID_HANDLE_VALUE;
    ReleaseSRWLockExclusive(&gate);
}

inline void write(const EXCEPTION_RECORD& rec, bool first) noexcept {
    const uintptr_t ip = reinterpret_cast<uintptr_t>(rec.ExceptionAddress);
    uint32_t rva = 0;
    char id = 'X', op = '-';
    for (const auto& m : images) {
        if (ip - m.base < m.size) {
            id = m.id;
            rva = static_cast<uint32_t>(ip - m.base);
            break;
        }
    }
    if ((rec.ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
         rec.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && rec.NumberParameters >= 2) {
        const auto kind = rec.ExceptionInformation[0];
        op = kind == 0 ? 'R' : kind == 1 ? 'W' : kind == 8 ? 'X' : '-';
    }
    char line[96];
    char* p = line;
    auto text = [&]<size_t N>(const char (&s)[N]) {
        std::memcpy(p, s, N - 1);
        p += N - 1;
    };
    auto hex = [&](uint32_t x) {
        for (int i = 28; i >= 0; i -= 4) *p++ = "0123456789abcdef"[(x >> i) & 15];
    };
    text("[fault_note] stage=");
    if (first) text("first_chance"); else text("unhandled");
    text(" code=0x"); hex(rec.ExceptionCode);
    text(" op="); *p++ = op;
    text(" image="); *p++ = id;
    text(" rva=0x"); hex(rva);
    *p++ = '\n';
    DWORD written = 0;
    WriteFile(file, line, static_cast<DWORD>(p - line), &written, nullptr);
}

// Don't allocate TLS on a faulting thread or hold the file gate across native callbacks.
struct Scope {
    std::atomic<DWORD>* slot = nullptr;
    bool enter(const EXCEPTION_RECORD& rec, bool first) noexcept {
        if (!enabled.load(std::memory_order_acquire)) return true;
        const DWORD tid = GetCurrentThreadId();
        for (auto& owner : reporting)
            if (owner.load(std::memory_order_relaxed) == tid) return false;
        for (auto& owner : reporting) {
            DWORD empty = 0;
            if (owner.compare_exchange_strong(empty, tid, std::memory_order_relaxed)) {
                slot = &owner;
                break;
            }
        }
        if (!slot) return true; // Saturated: preserve the original filter without new I/O.
        if (TryAcquireSRWLockShared(&gate)) {
            if (file != INVALID_HANDLE_VALUE) write(rec, first);
            ReleaseSRWLockShared(&gate);
        }
        return true;
    }
    ~Scope() { if (slot) slot->store(0, std::memory_order_relaxed); }
};
} // namespace fault_note
#endif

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
    static char buf[kReportBytes]{};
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
    // Full diagnostics require additional stack frames on the faulting thread.
    if (code != EXCEPTION_STACK_OVERFLOW) {
        pos = append_counter_snapshot(buf, sizeof(buf), pos);
        pos = append_diag_summary(buf, sizeof(buf), pos, FALSE);
    }
    pos = append_fmt(buf, sizeof(buf), pos, "============================================\n\n");
    write_raw(buf, pos);
}

inline LONG WINAPI veh_handler(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    const uint32_t code = static_cast<uint32_t>(ep->ExceptionRecord->ExceptionCode);
    if (!is_fatal_exception_code(code)) return EXCEPTION_CONTINUE_SEARCH;
#ifdef V3_PROFILE
    fault_note::Scope note;
    if (!note.enter(*ep->ExceptionRecord, true)) return EXCEPTION_CONTINUE_SEARCH;
#endif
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
#ifdef V3_PROFILE
        fault_note::Scope note;
        if (!is_fatal_exception_code(ep->ExceptionRecord->ExceptionCode) ||
            note.enter(*ep->ExceptionRecord, false))
#endif
        {
            void* frames[16]{};
            USHORT count = g_capture_bt ? g_capture_bt(1, 16, frames, nullptr) : 0;
            log_crash_report("unhandled_exception", ep, frames, count);
        }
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
#ifdef V3_PROFILE
    detail::fault_note::open();
#endif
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
#ifdef V3_PROFILE
    detail::fault_note::close();
#endif
    detail::g_prev_uef = nullptr;
    detail::g_diag_summary = nullptr;
    detail::g_tasks_ready.store(false, std::memory_order_release);
}

inline void mark_tasks_ready() noexcept {
    detail::g_tasks_ready.store(true, std::memory_order_release);
}

inline std::string extract_taskthreads_arg() noexcept {
    const wchar_t* cmd = GetCommandLineW();
    if (!cmd) return "<unset>";
    constexpr wchar_t kKey[] = L"taskthreads";
    constexpr size_t kKeyLen = sizeof(kKey) / sizeof(wchar_t) - 1;
    bool in_quotes = false;
    bool at_token = true;
    for (size_t i = 0; cmd[i] != L'\0'; ++i) {
        const wchar_t c = cmd[i];
        if (c == L'"') {
            in_quotes = !in_quotes;
            at_token = false;
            continue;
        }
        if (!in_quotes && (c == L' ' || c == L'\t')) {
            at_token = true;
            continue;
        }
        if (!in_quotes && at_token && c == L'-') {
            size_t p = i + 1;
            if (cmd[p] == L'-') ++p;
            bool match = true;
            for (size_t j = 0; j < kKeyLen; ++j) {
                wchar_t wc = cmd[p + j];
                if (wc == L'\0') { match = false; break; }
                if (wc >= L'A' && wc <= L'Z') wc = static_cast<wchar_t>(wc - L'A' + L'a');
                if (wc != kKey[j]) { match = false; break; }
            }
            if (match) {
                const wchar_t* v = cmd + p + kKeyLen;
                if (*v == L'=' || *v == L' ' || *v == L'\t') {
                    ++v;
                    while (*v == L' ' || *v == L'\t') ++v;
                    std::string digits;
                    while (*v >= L'0' && *v <= L'9' && digits.size() < 8) {
                        digits.push_back(static_cast<char>(*v++));
                    }
                    if (!digits.empty() &&
                        (*v == L'\0' || *v == L' ' || *v == L'\t' || *v == L'"')) {
                        return digits;
                    }
                }
            }
        }
        at_token = false;
    }
    return "<unset>";
}

inline std::string collect_v3perf_env_overrides() noexcept {
    static constexpr const wchar_t* kKeys[] = {
        L"V3PERF_LOW_MEM", L"V3PERF_MP_NET_OPT", L"V3PERF_MP_PACE_MS",
        L"V3PERF_INFRA_SERIAL", L"V3PERF_OOS_CHECKSUM_FAST", L"V3PERF_OOS_FLETCHER",
        L"V3PERF_MULTICORE_BOOST", L"V3PERF_LOAD_CRASH_GUARD", L"V3PERF_BUILDING_EVAL_FAST",
        L"V3PERF_SHADER_REFLECT_MINI", L"V3PERF_FONT_MAP_RO", L"V3PERF_TEX_SHARE",
        L"V3PERF_NO_UPDATE", L"V3PERF_FORCE_TEX_STREAM",
        L"V3PERF_TRADE_GRAIN", L"V3PERF_AI_LPT", L"V3PERF_POOL_REBALANCE",
        L"V3PERF_FORMATION_ASTAR_FAST", L"V3PERF_NAVY_AI_PREP_FAST",
        L"V3PERF_TEX_UPLOAD_BUDGET_MB",
        L"V3PERF_PACE_MS", L"V3PERF_PACE_MAX_MS", L"V3PERF_GUI_TICKS",
        L"V3PERF_AUTO_TASKTHREADS", L"V3PERF_DXGI_TRIM", L"V3PERF_TEX_STREAM_MB",
        L"V3PERF_INVEST_EVAL_FAST", L"V3PERF_INVEST_EVAL_SHADOW",
        L"V3PERF_MOD_FRAMEWORK",
        L"V3PERF_STATE_TRADES_SOA", L"V3PERF_STATE_TRADES_SOA_SHADOW",
        L"V3PERF_EMPLOYMENT_SOA", L"V3PERF_EMPLOYMENT_SOA_SHADOW",
        L"V3PERF_AI_ACTION_BATCH",
        L"V3PERF_DX11_NO_DRIVER_MT", L"V3PERF_VFS_NEG_CACHE", L"V3PERF_VFS_NEG_CACHE_MODE",
        L"V3PERF_MI_WORKER_COLLECT", L"V3PERF_STREAM_SAVE", L"V3PERF_TOKEN_LOOKUP_FAST",
        L"V3PERF_GUI_ANIM_ARENA", L"V3PERF_SKIP_DEBUG_MESH",
        L"V3PERF_LOG_FILTER", L"V3PERF_LOG_FILTER_KEEP", L"V3PERF_LOG_FILTER_SUMMARY",
        L"V3PERF_CHECK_RESYNC", L"V3PERF_REGION_ORDER",
        L"V3PERF_SPIN_PARK_US", L"V3PERF_STATE_TRADES_INLINE_MAX",
        L"V3PERF_BUILDING_EVAL_SHADOW",
        L"V3PERF_INVEST_STAGE2_FAST", L"V3PERF_INVEST_STAGE2_INLINE_MAX",
        L"V3PERF_POST_CMD_REFRESH_FAST", L"V3PERF_POST_CMD_REFRESH_SHADOW",
        L"V3PERF_POP_AUX_FAST", L"V3PERF_POP_AUX_SHADOW",
        L"V3PERF_POP_REWRITE_FAST", L"V3PERF_POP_REWRITE_SHADOW",
        L"V3PERF_AI_A39_DOT_FAST", L"V3PERF_AI_A39_DOT_SHADOW",
        L"V3PERF_AI_A39_FAST", L"V3PERF_AI_A39_SHADOW",
        L"V3PERF_MOB_OPT_CACHE", L"V3PERF_MOB_OPT_SHADOW",
        L"V3PERF_MOB_AI_FAST", L"V3PERF_MOB_AI_SHADOW",
        L"V3PERF_FORMATION_ASTAR_SHADOW", L"V3PERF_NAVY_AI_PREP_SHADOW",
        L"V3PERF_SKIP_ACCESS_HOOKS", L"V3PERF_FRAME_TRACE", L"V3PERF_WALL_WIN",
        L"V3PERF_WEEK_WINDOW", L"V3PERF_INNER_HOOKS", L"V3PERF_INFRA_PARALLEL",
        L"V3PERF_SCHEDULE",
    };
    std::string out;
    wchar_t wval[64]{};
    for (const wchar_t* wk : kKeys) {
        const DWORD n = GetEnvironmentVariableW(wk, wval, 64);
        if (n == 0 || n >= 64) continue;
        if (!out.empty()) out.push_back(' ');
        // Strip leading "V3PERF_" to keep the summary compact.
        const wchar_t* short_k = wk + 7;
        for (size_t i = 0; short_k[i]; ++i) out.push_back(static_cast<char>(short_k[i]));
        out.push_back('=');
        const size_t limit = n < 24 ? n : 24;
        for (size_t i = 0; i < limit; ++i) {
            const wchar_t ch = wval[i];
            const bool safe = (ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') ||
                              (ch >= L'a' && ch <= L'z') || ch == L'_' || ch == L'.' ||
                              ch == L',' || ch == L'+' || ch == L'-';
            out.push_back(safe ? static_cast<char>(ch) : '?');
        }
    }
    return out.empty() ? "none" : out;
}

inline int resolve_low_mem_mode_for_diag(uint64_t total_phys_bytes) noexcept {
    wchar_t buf[16]{};
    const DWORD n = GetEnvironmentVariableW(L"V3PERF_LOW_MEM", buf, 16);
    if (n > 0 && n < 16) {
        if (_wcsicmp(buf, L"1") == 0 || _wcsicmp(buf, L"on") == 0 ||
            _wcsicmp(buf, L"true") == 0) {
            return 1;
        }
        if (_wcsicmp(buf, L"0") == 0 || _wcsicmp(buf, L"off") == 0 ||
            _wcsicmp(buf, L"false") == 0) {
            return 0;
        }
    }
    constexpr uint64_t kAutoThresholdBytes = 17ULL * 1024ULL * 1024ULL * 1024ULL;
    return (total_phys_bytes > 0 && total_phys_bytes <= kAutoThresholdBytes) ? 1 : 0;
}

inline void log_session_active(void* image_base, unsigned ideal_cores,
                               bool mem_ready, const int mem_vals[3],
                               const std::wstring& exe_dir) {
    if (!detail::g_log_path[0]) return;
    SYSTEMTIME st{};
    GetSystemTime(&st);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    const BOOL have_mem = GlobalMemoryStatusEx(&ms);
    const uint64_t ram_total_mb = have_mem ? (ms.ullTotalPhys / (1024ULL * 1024ULL)) : 0ULL;
    const uint64_t ram_avail_mb = have_mem ? (ms.ullAvailPhys / (1024ULL * 1024ULL)) : 0ULL;
    const int low_mem_mode = resolve_low_mem_mode_for_diag(have_mem ? ms.ullTotalPhys : 0ULL);
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    const unsigned cpu_logical = si.dwNumberOfProcessors;
    const std::string taskthreads = extract_taskthreads_arg();
    const std::string env_overrides = collect_v3perf_env_overrides();

    char buf[2048]{};
    size_t pos = 0;
    pos = detail::append_fmt(
        buf, sizeof(buf), pos,
        "===== V3Performance Runtime Session (%s) =====\n"
        "timestamp_utc=%04u-%02u-%02uT%02u:%02u:%02uZ\n"
        "pid=%lu\nstage=runtime\nreason=session_active\n"
        "image_base=%p\nmode=%llu\nideal_cores=%u\n"
        "mem_ready=%d\nmimalloc_opts=%d,%d,%d\n"
        "ram_total_mb=%llu\nram_avail_mb=%llu\n"
        "low_mem_mode=%d\ncpu_logical=%u\ncmd_taskthreads=%s\nenv_overrides=%s\n",
        kPatchVersion,
        static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
        static_cast<unsigned long>(GetCurrentProcessId()),
        image_base, static_cast<unsigned long long>(detail::g_mode), ideal_cores,
        mem_ready ? 1 : 0, mem_vals[0], mem_vals[1], mem_vals[2],
        static_cast<unsigned long long>(ram_total_mb),
        static_cast<unsigned long long>(ram_avail_mb),
        low_mem_mode, cpu_logical, taskthreads.c_str(), env_overrides.c_str());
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
    mirror_to_host_log(kHostLogWarn, "runtime", reason, 0, details);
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
    char buf[detail::kReportBytes]{};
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
    static char buf[detail::kReportBytes]{};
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
