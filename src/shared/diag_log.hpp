#pragma once

#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include "build_id_parse.hpp"

namespace v3::diag {

using HostLogFn = void (*)(int level, const char* tag, const char* fmt, ...);

inline constexpr int kHostLogError = 1; // V3MF_LOG_ERROR
inline constexpr int kHostLogWarn = 2;  // V3MF_LOG_WARN
inline constexpr int kHostLogInfo = 3;  // V3MF_LOG_INFO
inline constexpr uint64_t kMaxErrorLogBytes = 4ULL * 1024ULL * 1024ULL;

inline std::atomic<HostLogFn> g_host_logger{nullptr};

inline void set_host_logger(HostLogFn fn) noexcept {
    g_host_logger.store(fn, std::memory_order_release);
}

inline HostLogFn get_host_logger() noexcept {
    return g_host_logger.load(std::memory_order_acquire);
}

inline void mirror_to_host_log(int level, const char* stage, const char* reason,
                               DWORD win32_error, const char* details) noexcept {
    const HostLogFn fn = g_host_logger.load(std::memory_order_acquire);
    if (!fn) return;
    char compact[224]{};
    size_t out = 0;
    if (details) {
        for (size_t i = 0; details[i] && out + 1 < sizeof(compact); ++i) {
            const unsigned char ch = static_cast<unsigned char>(details[i]);
            if (ch == '\r' || ch == '\n') {
                if (out > 0 && compact[out - 1] != ';') {
                    compact[out++] = ';';
                    if (out + 1 < sizeof(compact)) compact[out++] = ' ';
                }
            } else if (ch >= 0x20u && ch != 0x7fu) {
                compact[out++] = static_cast<char>(ch);
            }
        }
        while (out > 0 && (compact[out - 1] == ' ' || compact[out - 1] == ';')) --out;
        compact[out] = '\0';
    }
    if (out > 0) {
        fn(level, "v3perf", "stage=%s reason=%s win32=%lu %s",
           stage ? stage : "unknown", reason ? reason : "unknown",
           static_cast<unsigned long>(win32_error), compact);
    } else {
        fn(level, "v3perf", "stage=%s reason=%s win32=%lu",
           stage ? stage : "unknown", reason ? reason : "unknown",
           static_cast<unsigned long>(win32_error));
    }
}

inline std::string wide_to_utf8(const wchar_t* text) {
    if (!text || !*text) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::string module_basename_utf8(const wchar_t* path) {
    if (!path) return {};
    const wchar_t* leaf = path;
    for (; *path; ++path) {
        if (*path == L'\\' || *path == L'/') leaf = path + 1;
    }
    return wide_to_utf8(leaf);
}

inline std::wstring dir_of(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash);
}

inline std::wstring join_path(const std::wstring& a, const wchar_t* b) {
    if (a.empty()) return b ? std::wstring(b) : std::wstring{};
    if (!b || !*b) return a;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L'\\' + b;
}

inline std::wstring default_log_dir_from_exe() {
    wchar_t path[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) return {};
    const std::wstring exe_dir = dir_of(std::wstring(path, n));
    if (exe_dir.empty()) return {};
    const size_t slash = exe_dir.find_last_of(L"\\/");
    const std::wstring leaf = slash == std::wstring::npos ? exe_dir : exe_dir.substr(slash + 1);
    if (_wcsicmp(leaf.c_str(), L"V3Performance") == 0) return exe_dir;
    return join_path(exe_dir, L"V3Performance");
}

inline bool write_bytes_append(const std::wstring& path, const char* data, size_t len) noexcept {
    if (path.empty() || !data || len == 0) return false;
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, data, static_cast<DWORD>(len), &written, nullptr);
    CloseHandle(file);
    return ok && written == static_cast<DWORD>(len);
}

inline bool write_bytes_append(const std::wstring& path, const std::string& content) {
    return write_bytes_append(path, content.data(), content.size());
}

inline void rotate_log_if_large(const std::wstring& path, uint64_t max_bytes = kMaxErrorLogBytes) {
    if (path.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return;
    ULARGE_INTEGER sz{};
    sz.LowPart = info.nFileSizeLow;
    sz.HighPart = info.nFileSizeHigh;
    if (sz.QuadPart <= max_bytes) return;
    std::wstring prev = path;
    const size_t dot = prev.find_last_of(L'.');
    if (dot != std::wstring::npos) prev.insert(dot, L".prev");
    else prev += L".prev";
    MoveFileExW(path.c_str(), prev.c_str(), MOVEFILE_REPLACE_EXISTING);
}

inline std::wstring resolve_writable_log_path(const std::wstring& primary_dir) {
    if (!primary_dir.empty()) {
        CreateDirectoryW(primary_dir.c_str(), nullptr);
        const std::wstring primary = join_path(primary_dir, L"v3perf_error.log");
        HANDLE f = CreateFileW(primary.c_str(), FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            CloseHandle(f);
            return primary;
        }
    }
    wchar_t temp[MAX_PATH + 16]{};
    const DWORD tn = GetTempPathW(MAX_PATH, temp);
    if (tn > 0 && tn < MAX_PATH) {
        return join_path(std::wstring(temp, tn), L"v3perf_error.log");
    }
    return {};
}

inline std::string read_launcher_settings_fields(const std::wstring& bin_dir) {
    if (bin_dir.empty()) return {};
    const std::wstring parent = dir_of(bin_dir);
    const std::wstring candidates[2] = {
        join_path(join_path(parent, L"launcher"), L"launcher-settings.json"),
        join_path(bin_dir, L"launcher-settings.json"),
    };
    for (const auto& candidate : candidates) {
        HANDLE file = CreateFileW(candidate.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) continue;
        char buf[4096]{};
        DWORD got = 0;
        const BOOL ok = ReadFile(file, buf, sizeof(buf) - 1, &got, nullptr);
        CloseHandle(file);
        if (!ok || got == 0) continue;
        const std::string json(buf, got);
        const std::string ver = extract_json_string(json, "version");
        const std::string raw = extract_json_string(json, "rawVersion");
        const std::string dist = extract_json_string(json, "distPlatform");
        std::string summary;
        if (!ver.empty()) summary += "launcher_version=" + ver + "\n";
        if (!raw.empty()) summary += "launcher_raw_version=" + raw + "\n";
        if (!dist.empty()) summary += "launcher_platform=" + dist + "\n";
        if (!summary.empty()) return summary;
    }
    return {};
}

inline std::string env_line(const wchar_t* name, const char* label) {
    wchar_t buf[256]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, 256);
    if (!n || n >= 256) return std::string(label) + "=<unset>\n";
    return std::string(label) + "=" + wide_to_utf8(buf) + "\n";
}

inline std::wstring append_error_log(const std::wstring& primary_dir,
                                     const char* stage,
                                     const char* reason,
                                     DWORD win32_error,
                                     const std::string& details) {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char header[512]{};
    std::snprintf(header, sizeof(header),
                  "===== V3Performance Error Report (%s) =====\n"
                  "timestamp_utc=%04u-%02u-%02uT%02u:%02u:%02uZ\n"
                  "pid=%lu\n"
                  "stage=%s\n"
                  "reason=%s\n"
                  "win32_error=%lu (0x%08lx)\n",
                  kPatchVersion,
                  static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
                  static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
                  static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
                  static_cast<unsigned long>(GetCurrentProcessId()),
                  stage ? stage : "unknown",
                  reason ? reason : "unknown",
                  static_cast<unsigned long>(win32_error),
                  static_cast<unsigned long>(win32_error));
    std::string payload(header);
    payload += details;
    if (!payload.empty() && payload.back() != '\n') payload.push_back('\n');
    payload += "===============================================\n\n";

    mirror_to_host_log(kHostLogError, stage, reason, win32_error, details.c_str());

    if (!primary_dir.empty()) {
        CreateDirectoryW(primary_dir.c_str(), nullptr);
        const std::wstring primary_path = join_path(primary_dir, L"v3perf_error.log");
        rotate_log_if_large(primary_path, kMaxErrorLogBytes);
        if (write_bytes_append(primary_path, payload)) return primary_path;
    }
    wchar_t temp[MAX_PATH + 16]{};
    const DWORD tn = GetTempPathW(MAX_PATH, temp);
    if (tn > 0 && tn < MAX_PATH) {
        const std::wstring fallback = join_path(std::wstring(temp, tn), L"v3perf_error.log");
        rotate_log_if_large(fallback, kMaxErrorLogBytes);
        if (write_bytes_append(fallback, payload)) return fallback;
    }
    return {};
}

} // namespace v3::diag
