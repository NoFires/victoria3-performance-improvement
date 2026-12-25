#include "build_id.hpp"
#include "diag_log.hpp"
#include "play_launch.hpp"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

extern "C" __declspec(dllimport) BOOL WINAPI V3PrepareMemory();

namespace {

bool query_file_size(const std::wstring& path, uint64_t& out_size, DWORD& out_err) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) {
        out_err = GetLastError();
        return false;
    }
    ULARGE_INTEGER sz{};
    sz.LowPart = info.nFileSizeLow;
    sz.HighPart = info.nFileSizeHigh;
    out_size = sz.QuadPart;
    out_err = 0;
    return true;
}

bool file_exists(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::int64_t current_utc_sec() noexcept {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return v3::play_launch::filetime_to_unix_sec(u.QuadPart);
}

void set_env_if_unset(const wchar_t* name, const wchar_t* value) {
    if (GetEnvironmentVariableW(name, nullptr, 0) == 0 &&
        GetLastError() == ERROR_ENVVAR_NOT_FOUND) {
        SetEnvironmentVariableW(name, value);
    }
}

bool write_file_exact(const std::wstring& path, const std::string& data, DWORD& out_err) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        out_err = GetLastError();
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(f, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    const DWORD write_err = ok ? 0 : GetLastError();
    CloseHandle(f);
    if (!ok || written != static_cast<DWORD>(data.size())) {
        out_err = write_err ? write_err : ERROR_WRITE_FAULT;
        DeleteFileW(path.c_str());
        return false;
    }
    out_err = 0;
    return true;
}

bool write_armed_token(const std::filesystem::path& token_path, DWORD& out_err) {
    const std::string payload = v3::play_launch::serialize_armed_token(current_utc_sec());
    if (payload.empty()) {
        out_err = ERROR_INVALID_DATA;
        return false;
    }
    const std::wstring tmp_path = token_path.wstring() + L".tmp";
    if (write_file_exact(tmp_path, payload, out_err)) {
        if (MoveFileExW(tmp_path.c_str(), token_path.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            out_err = 0;
            return true;
        }
        DeleteFileW(tmp_path.c_str());
    }
    return write_file_exact(token_path.wstring(), payload, out_err);
}

bool launch_steam_uri(int show, DWORD& out_err) {
    out_err = 0;
    HMODULE shell32 = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!shell32) {
        out_err = GetLastError();
        return false;
    }
    using ShellExecuteWFn = HINSTANCE (WINAPI*)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
    const auto fn = reinterpret_cast<ShellExecuteWFn>(
        reinterpret_cast<void*>(GetProcAddress(shell32, "ShellExecuteW")));
    if (!fn) {
        out_err = GetLastError();
        FreeLibrary(shell32);
        return false;
    }
    const int nshow = (show == SW_HIDE) ? SW_SHOWNORMAL : (show ? show : SW_SHOWNORMAL);
    const HINSTANCE res = fn(nullptr, L"open", v3::play_launch::kSteamRunUri, nullptr, nullptr, nshow);
    const auto code = reinterpret_cast<std::intptr_t>(res);
    const DWORD last_err = GetLastError();
    FreeLibrary(shell32);
    if (code <= 32) {
        out_err = last_err ? last_err : static_cast<DWORD>(code);
        return false;
    }
    return true;
}

std::string build_env_context(const v3::play_launch::LaunchPaths& paths,
                              v3::play_launch::LaunchMode mode) {
    std::string d;
    const char* mode_str = (mode == v3::play_launch::LaunchMode::Direct)
        ? "direct"
        : (mode == v3::play_launch::LaunchMode::Steam ? "steam" : "launcher");
    d += std::string("launch_mode=") + mode_str + "\n";
    d += "play_path=" + v3::diag::wide_to_utf8(paths.play_exe.c_str()) + "\n";
    d += "bin_dir=" + v3::diag::wide_to_utf8(paths.bin_dir.c_str()) + "\n";
    d += "exe_path=" + v3::diag::wide_to_utf8(paths.victoria3_exe.c_str()) + "\n";
    d += "dowser_path=" + v3::diag::wide_to_utf8(paths.dowser_exe.c_str()) + "\n";
    d += std::string("dowser_present=") + (file_exists(paths.dowser_exe.wstring()) ? "1\n" : "0\n");
    uint64_t ver_size = 0;
    DWORD ver_err = 0;
    if (query_file_size(paths.version_dll.wstring(), ver_size, ver_err)) {
        char line[128]{};
        std::snprintf(line, sizeof(line), "version_dll_present=1\nversion_dll_size=%llu\n",
                      static_cast<unsigned long long>(ver_size));
        d += line;
    } else {
        char line[128]{};
        std::snprintf(line, sizeof(line), "version_dll_present=0\nversion_dll_error=%lu\n",
                      static_cast<unsigned long>(ver_err));
        d += line;
    }
    d += v3::diag::read_launcher_settings_fields(paths.bin_dir.wstring());
    d += v3::diag::env_line(L"V3PERF_PACE_MS", "env_V3PERF_PACE_MS");
    d += v3::diag::env_line(L"MIMALLOC_EAGER_COMMIT", "env_MIMALLOC_EAGER_COMMIT");
    d += v3::diag::env_line(L"MIMALLOC_DECOMMIT_DELAY", "env_MIMALLOC_DECOMMIT_DELAY");
    d += v3::diag::env_line(L"MIMALLOC_SEGMENT_DECOMMIT_DELAY", "env_MIMALLOC_SEGMENT_DECOMMIT_DELAY");
    return d;
}

void report_and_show(const std::wstring& log_dir,
                     const char* reason,
                     DWORD win32_err,
                     const std::string& details,
                     const std::wstring& headline_zh,
                     const std::wstring& headline_en) {
    const std::wstring written = v3::diag::append_error_log(log_dir, "play_exe", reason, win32_err, details);
    std::wstring msg = headline_zh + L"\n\n" + headline_en;
    if (!written.empty()) {
        msg += L"\n\n已生成诊断日志 / Error log written to:\n" + written +
               L"\n\n请将该日志文件直接发送给作者排查。\nPlease send this log file to the author.";
    } else {
        msg += L"\n\n(未能写入错误日志 / Could not write v3perf_error.log)";
    }
    MessageBoxW(nullptr, msg.c_str(), L"V3 Performance", MB_ICONERROR);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR arguments, int show) {
    wchar_t path[32768]{};
    const auto n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) return 1;
    const v3::play_launch::LaunchPaths paths =
        v3::play_launch::resolve_launch_paths(std::filesystem::path(path));
    const v3::play_launch::ParsedArgs parsed =
        v3::play_launch::parse_launch_args(arguments ? arguments : L"");

    // A play session never inherits a benchmark output path or a probe selection.
    SetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr);
    SetEnvironmentVariableW(L"V3PERF_TASK_TEST", nullptr);

    const BuildCheck check = check_build(paths.victoria3_exe.c_str());
    if (!check.ok) {
        std::string details = build_env_context(paths, parsed.mode);
        details += format_build_check(check);
        std::wstring zh, en;
        if (std::strcmp(check.reason, "exe_not_found") == 0) {
            zh = L"未在预期位置找到 victoria3.exe。\n请确认已将 version.dll 和 V3Performance 文件夹直接解压到 Victoria 3\\binaries\\ 目录下（不要多套一层压缩包文件夹）。";
            en = L"victoria3.exe was not found next to V3Performance/. Extract version.dll and V3Performance/ directly into Victoria 3\\binaries\\.";
        } else if (std::strcmp(check.reason, "size_mismatch") == 0 ||
                   std::strcmp(check.reason, "sha256_mismatch") == 0) {
            zh = L"当前 victoria3.exe 版本或文件哈希与本补丁不匹配（仅支持 Steam 正版 1.15.3）。";
            en = L"victoria3.exe build or SHA-256 mismatch (Steam Windows x64 1.15.3 required).";
        } else {
            zh = L"无法读取或校验 victoria3.exe（可能被杀毒软件/其他进程占用或权限不足）。";
            en = L"Failed to read or verify victoria3.exe (file locked, permission denied, or crypto error).";
        }
        report_and_show(paths.play_dir.wstring(), check.reason, check.win32_error, details, zh, en);
        return 1;
    }

    uint64_t ver_size = 0;
    DWORD ver_err = 0;
    if (!query_file_size(paths.version_dll.wstring(), ver_size, ver_err) || ver_size == 0) {
        std::string details = build_env_context(paths, parsed.mode);
        details += format_build_check(check);
        report_and_show(paths.play_dir.wstring(), "version_dll_missing", ver_err, details,
                        L"未在 Victoria 3\\binaries\\ 下找到 version.dll，补丁无法加载。\n请确认已将压缩包内的 version.dll 与 V3Performance 文件夹一并解压到 binaries 目录。",
                        L"version.dll is missing in Victoria 3\\binaries\\. Extract both version.dll and V3Performance/ into binaries/.");
        return 1;
    }

    if (!V3PrepareMemory()) {
        const DWORD err = GetLastError();
        std::string details = build_env_context(paths, parsed.mode);
        report_and_show(paths.play_dir.wstring(), "prepare_memory_failed", err, details,
                        L"初始化 mimalloc 内存环境变量失败。",
                        L"Failed to initialize mimalloc environment variables.");
        return 1;
    }
    if (!SetEnvironmentVariableW(L"V3PERF_ACTIVE", L"1")) {
        const DWORD err = GetLastError();
        std::string details = build_env_context(paths, parsed.mode);
        report_and_show(paths.play_dir.wstring(), "set_active_env_failed", err, details,
                        L"设置启动环境变量 V3PERF_ACTIVE 失败。",
                        L"Failed to set V3PERF_ACTIVE environment variable.");
        return 1;
    }

    STARTUPINFOW start{};
    start.cb = sizeof(start);
    if (show == SW_HIDE) {
        start.dwFlags = STARTF_USESHOWWINDOW;
        start.wShowWindow = SW_HIDE;
    }

    // Reserved quick-launch mode (--direct / --quick): directly launch victoria3.exe.
    if (parsed.mode == v3::play_launch::LaunchMode::Direct) {
        std::wstring cmd =
            v3::play_launch::build_process_cmdline(paths.victoria3_exe, parsed.passthrough_args);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(paths.victoria3_exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                            nullptr, paths.bin_dir.c_str(), &start, &child)) {
            const DWORD err = GetLastError();
            std::string details = build_env_context(paths, parsed.mode);
            report_and_show(paths.play_dir.wstring(), "create_process_failed", err, details,
                            L"无法直接启动 victoria3.exe。",
                            L"Could not start victoria3.exe.");
            return 1;
        }
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        return 0;
    }

    // Launcher (default) and Steam modes: set Steam app env and write one-shot .launch_armed token.
    set_env_if_unset(L"SteamAppId", v3::play_launch::kSteamAppId);
    set_env_if_unset(L"SteamGameId", v3::play_launch::kSteamAppId);

    DWORD token_err = 0;
    const bool token_written = write_armed_token(paths.armed_token, token_err);

    if (parsed.mode == v3::play_launch::LaunchMode::Launcher &&
        file_exists(paths.dowser_exe.wstring())) {
        std::wstring cmd =
            v3::play_launch::build_process_cmdline(paths.dowser_exe, parsed.passthrough_args);
        PROCESS_INFORMATION child{};
        if (CreateProcessW(paths.dowser_exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                           nullptr, paths.dowser_dir.c_str(), &start, &child)) {
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);
            return 0;
        }
        const DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
            if (token_written) DeleteFileW(paths.armed_token.c_str());
            std::string details = build_env_context(paths, parsed.mode);
            report_and_show(paths.play_dir.wstring(), "create_dowser_failed", err, details,
                            L"无法启动 Paradox 启动器 (launcher\\dowser.exe)。\n可尝试使用 Play.exe --direct 直接启动游戏。",
                            L"Could not start Paradox Launcher (launcher\\dowser.exe). Try Play.exe --direct to launch victoria3.exe directly.");
            return 1;
        }
    }

    // --steam mode, or automatic fallback when launcher\dowser.exe is missing.
    if (!token_written) {
        std::string details = build_env_context(paths, parsed.mode);
        report_and_show(paths.play_dir.wstring(), "write_armed_token_failed", token_err, details,
                        L"无法写入一次性启动激活凭证 V3Performance\\.launch_armed。\n请确认游戏目录可写，或使用 Play.exe --direct 直接启动。",
                        L"Failed to write one-shot activation token V3Performance\\.launch_armed. Check directory permissions or use Play.exe --direct.");
        return 1;
    }

    DWORD steam_err = 0;
    if (!launch_steam_uri(show, steam_err)) {
        DeleteFileW(paths.armed_token.c_str());
        std::string details = build_env_context(paths, parsed.mode);
        report_and_show(paths.play_dir.wstring(), "steam_uri_launch_failed", steam_err, details,
                        L"无法通过 Steam 协议 (steam://rungameid/529340) 启动游戏。\n请确认已安装 Steam，或使用 Play.exe --direct 直接启动。",
                        L"Could not launch via Steam URI (steam://rungameid/529340). Verify Steam is installed or use Play.exe --direct.");
        return 1;
    }
    return 0;
}
