#include "../shared/build_id.hpp"
#include "../shared/diag_log.hpp"
#include "../shared/plugin_switch.hpp"
#include "play_env.hpp"
#include "../performance/memory/options.hpp"
#include "updater.hpp"
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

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

bool is_process_name_running(const wchar_t* name) noexcept {
    if (!name || !*name) return false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snap, &entry)) {
        do {
            if (v3::play_launch::ascii_iequals(entry.szExeFile, name)) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return found;
}

bool is_launcher_or_game_running() noexcept {
    return is_process_name_running(L"bootstrapper-v2.exe") ||
           is_process_name_running(L"Paradox Launcher.exe") ||
           is_process_name_running(L"victoria3.exe");
}

struct DllCheck {
    bool ok = false;
    const char* subreason = "unknown";
    DWORD win32_error = 0;
    uint64_t size = 0;
    bool has_hash = false;
    char sha256[65]{};
    v3::diag::PeSummary pe{};
};

DllCheck verify_dll_image(const std::filesystem::path& dll_path) {
    DllCheck out{};
    HANDLE file = CreateFileW(dll_path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        out.win32_error = GetLastError();
        out.subreason = (out.win32_error == ERROR_FILE_NOT_FOUND ||
                         out.win32_error == ERROR_PATH_NOT_FOUND)
                            ? "missing"
                            : "open_failed";
        return out;
    }

    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(file, &sz) || sz.QuadPart < 0) {
        out.win32_error = GetLastError();
        out.subreason = "size_query_failed";
        CloseHandle(file);
        return out;
    }
    out.size = static_cast<uint64_t>(sz.QuadPart);
    if (out.size == 0) {
        out.subreason = "empty_0_byte";
        CloseHandle(file);
        return out;
    }
    constexpr uint64_t kMaxDllBytes = 64ULL * 1024ULL * 1024ULL;
    if (out.size > kMaxDllBytes) {
        out.subreason = "oversized_corrupt";
        CloseHandle(file);
        return out;
    }

    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    const DWORD map_err = mapping ? 0u : GetLastError();
    CloseHandle(file);
    if (!mapping) {
        out.win32_error = map_err;
        out.subreason = "file_mapping_failed";
        return out;
    }

    auto* data = static_cast<const BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    const DWORD view_err = data ? 0u : GetLastError();
    CloseHandle(mapping);
    if (!data) {
        out.win32_error = view_err;
        out.subreason = "map_view_failed";
        return out;
    }

    out.pe = v3::diag::parse_pe_summary(data, static_cast<size_t>(out.size));
    BYTE hash[32]{};
    DWORD hlen = sizeof(hash);
    if (CryptHashCertificate2(L"SHA256", 0, nullptr, data, sz.LowPart, hash, &hlen) &&
        hlen == sizeof(hash)) {
        out.has_hash = true;
        v3::diag::bytes_to_hex(hash, sizeof(hash), out.sha256);
    }
    UnmapViewOfFile(data);

    if (!out.pe.valid || out.pe.machine != 0x8664u) {
        out.win32_error = ERROR_BAD_EXE_FORMAT;
        out.subreason = out.pe.valid ? "wrong_pe_machine" : "invalid_pe_header";
        return out;
    }

    HMODULE hm = LoadLibraryExW(dll_path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!hm) {
        out.win32_error = GetLastError();
        out.subreason = "load_image_failed";
        return out;
    }
    FreeLibrary(hm);
    out.ok = true;
    out.subreason = "ok";
    return out;
}

std::string format_dll_check(const char* dll_label, const DllCheck& c) {
    char buf[512]{};
    std::snprintf(buf, sizeof(buf),
                  "dll_name=%s\n"
                  "dll_subreason=%s\n"
                  "dll_size=%llu\n"
                  "dll_sha256=%s\n"
                  "dll_pe_valid=%d\n"
                  "dll_pe_machine=0x%04x\n"
                  "dll_pe_image_size=0x%08lx\n"
                  "dll_pe_checksum=0x%08lx\n"
                  "dll_win32_error=%lu (0x%08lx)\n",
                  dll_label ? dll_label : "unknown",
                  c.subreason ? c.subreason : "unknown",
                  static_cast<unsigned long long>(c.size),
                  c.has_hash ? c.sha256 : "<unavailable>",
                  c.pe.valid ? 1 : 0,
                  static_cast<unsigned>(c.pe.machine),
                  static_cast<unsigned long>(c.pe.image_size),
                  static_cast<unsigned long>(c.pe.checksum),
                  static_cast<unsigned long>(c.win32_error),
                  static_cast<unsigned long>(c.win32_error));
    return std::string(buf);
}

std::int64_t current_utc_sec() noexcept {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return v3::play_launch::filetime_to_unix_sec(u.QuadPart);
}

bool set_env_if_unset(const wchar_t* name, const wchar_t* value) {
    return GetEnvironmentVariableW(name, nullptr, 0) == 0 &&
           GetLastError() == ERROR_ENVVAR_NOT_FOUND && SetEnvironmentVariableW(name, value);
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
    d += std::string("dowser_present=") + (file_exists(paths.dowser_exe.wstring()) ? "1\n" : "0\n");
    d += std::string("steam_running=") + (is_process_name_running(L"steam.exe") ? "1\n" : "0\n");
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
    d += v3::diag::env_line(L"MIMALLOC_ABANDONED_PAGE_DECOMMIT", "env_MIMALLOC_ABANDONED_PAGE_DECOMMIT");
    d += v3::diag::env_line(L"MIMALLOC_DECOMMIT_DELAY", "env_MIMALLOC_DECOMMIT_DELAY");
    d += v3::diag::env_line(L"MIMALLOC_SEGMENT_DECOMMIT_DELAY", "env_MIMALLOC_SEGMENT_DECOMMIT_DELAY");
    return d;
}

std::wstring log_launch_attempt(const v3::play_launch::LaunchPaths& paths,
                                const char* launch_mode,
                                bool dowser_present,
                                bool token_written,
                                uint64_t version_dll_size,
                                bool steam_running) {
    char header[256]{};
    std::snprintf(header, sizeof(header),
                  "launch_mode=%s\ndowser_present=%d\ntoken_written=%d\n"
                  "version_dll_size=%llu\nsteam_running=%d\n",
                  launch_mode ? launch_mode : "unknown",
                  dowser_present ? 1 : 0,
                  token_written ? 1 : 0,
                  static_cast<unsigned long long>(version_dll_size),
                  steam_running ? 1 : 0);
    std::string details(header);
    details += v3::diag::read_launcher_settings_fields(paths.bin_dir.wstring());
    details += v3::diag::env_line(L"V3PERF_PACE_MS", "env_V3PERF_PACE_MS");
    return v3::diag::append_error_log(paths.play_dir.wstring(), "play_exe",
                                      "launch_attempt", 0, details);
}

std::wstring log_launch_result(const v3::play_launch::LaunchPaths& paths,
                               const char* launch_mode,
                               bool dowser_exited,
                               DWORD dowser_exit_code,
                               bool launcher_alive,
                               bool steam_running,
                               const char* action,
                               DWORD win32_err = 0,
                               const char* extra_line = nullptr) {
    char buf[384]{};
    std::snprintf(buf, sizeof(buf),
                  "launch_mode=%s\ndowser_exited=%d\ndowser_exit_code=%lu (0x%08lx)\n"
                  "launcher_alive=%d\nsteam_running=%d\naction=%s\n%s",
                  launch_mode ? launch_mode : "unknown",
                  dowser_exited ? 1 : 0,
                  static_cast<unsigned long>(dowser_exit_code),
                  static_cast<unsigned long>(dowser_exit_code),
                  launcher_alive ? 1 : 0,
                  steam_running ? 1 : 0,
                  action ? action : "unknown",
                  extra_line ? extra_line : "");
    return v3::diag::append_error_log(paths.play_dir.wstring(), "play_exe",
                                      "launch_result", win32_err, buf);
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

bool prepare_child_env(const v3::play_launch::LaunchPaths& paths, v3::play_launch::LaunchMode mode) {
    if (v3::plugin_enabled(paths.play_dir.wstring(), "v3_memory") && !v3::memory::prepare_environment()) {
        const DWORD err = GetLastError();
        report_and_show(paths.play_dir.wstring(), "prepare_memory_failed", err, build_env_context(paths, mode),
                        L"初始化 mimalloc 内存环境变量失败。",
                        L"Failed to initialize mimalloc environment variables.");
        return false;
    }
    if (!SetEnvironmentVariableW(L"V3PERF_ACTIVE", L"1")) {
        const DWORD err = GetLastError();
        report_and_show(paths.play_dir.wstring(), "set_active_env_failed", err, build_env_context(paths, mode),
                        L"设置启动环境变量 V3PERF_ACTIVE 失败。",
                        L"Failed to set V3PERF_ACTIVE environment variable.");
        return false;
    }
    return true;
}

v3::updater::UpdateJob* start_updater_if_allowed(const v3::play_launch::LaunchPaths& paths,
                                                  bool has_test_trace,
                                                  bool disable_update,
                                                  v3::updater::UpdateJob* existing_job = nullptr,
                                                  bool allow_same_version_repair = false,
                                                  bool suppress_dialog = false,
                                                  bool prelaunch_checked = false) {
    if (existing_job) return existing_job;
    if (has_test_trace || prelaunch_checked) return nullptr;
    return v3::updater::start_background_check(
        paths.bin_dir, paths.play_dir, disable_update,
        v3::diag::kPatchVersion, v3::updater::kExpectedGameVersion,
        allow_same_version_repair, suppress_dialog);
}

void abort_and_destroy_job(v3::updater::UpdateJob* job) noexcept {
    if (!job) return;
    v3::updater::cancel_job(job);
    v3::updater::destroy_job(job);
}

bool is_file_nonzero_regular(const std::filesystem::path& path) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return false;
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        return false;
    }
    ULARGE_INTEGER sz{};
    sz.LowPart = info.nFileSizeLow;
    sz.HighPart = info.nFileSizeHigh;
    return sz.QuadPart > 0u;
}

bool has_complete_sibling_v3mf(const std::filesystem::path& bin_dir) noexcept {
    const std::filesystem::path v3mf = bin_dir / L"V3ModFramework";
    return is_file_nonzero_regular(v3mf / L"Play.exe") &&
           is_file_nonzero_regular(v3mf / L"V3TaskQueue.dll") &&
           is_file_nonzero_regular(v3mf / L"V3ModFramework.dll");
}

int forward_to_play_exe(const std::filesystem::path& target_play,
                        std::wstring_view raw_args,
                        const STARTUPINFOW& start,
                        const wchar_t* guard_env_name) {
    if (guard_env_name && *guard_env_name) {
        SetEnvironmentVariableW(guard_env_name, L"1");
    }
    std::wstring cmd = v3::play_launch::build_process_cmdline(target_play, raw_args);
    PROCESS_INFORMATION child{};
    const std::wstring cwd = target_play.parent_path().wstring();
    if (!CreateProcessW(target_play.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, cwd.empty() ? nullptr : cwd.c_str(),
                        const_cast<LPSTARTUPINFOW>(&start), &child)) {
        return -1;
    }
    DWORD exit_code = 0;
    WaitForSingleObject(child.hProcess, INFINITE);
    GetExitCodeProcess(child.hProcess, &exit_code);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return static_cast<int>(exit_code);
}

std::string wide_path_to_utf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    const int need = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(static_cast<std::size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                        out.data(), need, nullptr, nullptr);
    return out;
}

int launch_direct_game(const v3::play_launch::LaunchPaths& paths,
                       std::wstring_view passthrough_args,
                       const STARTUPINFOW& start,
                       bool has_test_trace,
                       bool dowser_present,
                       uint64_t ver_size,
                       bool disable_update,
                       const char* mode_label,
                       v3::updater::UpdateJob* prelaunch_job = nullptr,
                       bool suppress_dialog = false,
                       bool prelaunch_checked = false) {
    const bool steam_running = is_process_name_running(L"steam.exe");
    if (!has_test_trace) {
        log_launch_attempt(paths, mode_label, dowser_present, false, ver_size, steam_running);
    }
    std::wstring cmd = v3::play_launch::build_process_cmdline(paths.victoria3_exe, passthrough_args);
    PROCESS_INFORMATION child{};
    if (!prepare_child_env(paths, v3::play_launch::LaunchMode::Direct)) {
        abort_and_destroy_job(prelaunch_job);
        return 1;
    }
    if (!CreateProcessW(paths.victoria3_exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, paths.bin_dir.c_str(), const_cast<LPSTARTUPINFOW>(&start), &child)) {
        abort_and_destroy_job(prelaunch_job);
        const DWORD err = GetLastError();
        std::string details = build_env_context(paths, v3::play_launch::LaunchMode::Direct);
        report_and_show(paths.play_dir.wstring(), "create_process_failed", err, details,
                        L"无法直接启动 victoria3.exe。",
                        L"Could not start victoria3.exe.");
        return 1;
    }
    if (!has_test_trace) {
        log_launch_result(paths, mode_label, false, 0, true, steam_running, "direct_launched");
    }
    v3::updater::UpdateJob* update_job =
        start_updater_if_allowed(paths, has_test_trace, disable_update, prelaunch_job,
                                 false, suppress_dialog, prelaunch_checked);
    CloseHandle(child.hThread);
    v3::updater::finish_and_apply(update_job, child.hProcess, false);
    v3::updater::destroy_job(update_job);
    CloseHandle(child.hProcess);
    return 0;
}

int run_steam_wrap(const v3::play_launch::LaunchPaths& paths,
                   const v3::updater::WrapArgs& wrap,
                   const STARTUPINFOW& start,
                   bool has_test_trace,
                   bool dowser_present,
                   uint64_t ver_size,
                   bool disable_update,
                   v3::updater::UpdateJob* prelaunch_job = nullptr,
                   bool suppress_dialog = false,
                   bool prelaunch_checked = false) {
    if (!prepare_child_env(paths, v3::play_launch::LaunchMode::Launcher)) {
        abort_and_destroy_job(prelaunch_job);
        return 1;
    }

    DWORD token_err = 0;
    const bool token_written = write_armed_token(paths.armed_token, token_err);
    if (!token_written && !has_test_trace) {
        v3::diag::append_error_log(paths.play_dir.wstring(), "play_exe",
                                   "write_armed_token_failed", token_err,
                                   build_env_context(paths, v3::play_launch::LaunchMode::Launcher));
    }

    const bool steam_running = is_process_name_running(L"steam.exe");
    if (!has_test_trace) {
        log_launch_attempt(paths, "steam_wrap", dowser_present, token_written, ver_size, steam_running);
    }

    const std::filesystem::path target_path(wrap.target_exe);
    const std::wstring target_dir = target_path.parent_path().wstring();
    std::wstring cmd = v3::play_launch::build_process_cmdline(target_path, wrap.target_args);
    PROCESS_INFORMATION child{};
    // Pass nullptr for bare executables (e.g. chained PATH wrapper `OtherTool.exe %command%`).
    if (!CreateProcessW(target_path.has_parent_path() ? target_path.c_str() : nullptr,
                        cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        target_dir.empty() ? nullptr : target_dir.c_str(),
                        const_cast<LPSTARTUPINFOW>(&start), &child)) {
        abort_and_destroy_job(prelaunch_job);
        const DWORD err = GetLastError();
        std::string details = build_env_context(paths, v3::play_launch::LaunchMode::Launcher);
        report_and_show(paths.play_dir.wstring(), "steam_wrap_create_failed", err, details,
                        L"Steam 一键启动转发目标程序失败。",
                        L"Failed to launch wrapped Steam target executable.");
        return 1;
    }

    if (!has_test_trace) {
        log_launch_result(paths, "steam_wrap", false, 0, true, steam_running, "wrap_launched");
    }
    v3::updater::UpdateJob* update_job =
        start_updater_if_allowed(paths, has_test_trace, disable_update, prelaunch_job,
                                 false, suppress_dialog, prelaunch_checked);

    const bool target_is_game =
        v3::play_launch::is_victoria3_basename(target_path.filename().wstring());
    DWORD exit_code = 0;
    WaitForSingleObject(child.hProcess, INFINITE);
    GetExitCodeProcess(child.hProcess, &exit_code);
    CloseHandle(child.hThread);
    if (target_is_game) {
        v3::updater::finish_and_apply(update_job, child.hProcess, false);
        CloseHandle(child.hProcess);
    } else {
        CloseHandle(child.hProcess);
        v3::updater::finish_and_apply(update_job, nullptr, true);
    }
    v3::updater::destroy_job(update_job);
    return static_cast<int>(exit_code);
}

int offer_direct_fallback_prompt(const v3::play_launch::LaunchPaths& paths,
                                 std::wstring_view passthrough_args,
                                 const STARTUPINFOW& start,
                                 bool has_test_trace,
                                 bool dowser_present,
                                 bool token_written,
                                 uint64_t ver_size,
                                 bool disable_update,
                                 const std::wstring& log_path,
                                 const std::wstring& cause_zh,
                                 const std::wstring& cause_en,
                                 bool from_steam = false,
                                 v3::updater::UpdateJob* prelaunch_job = nullptr,
                                 bool suppress_dialog = false,
                                 bool prelaunch_checked = false) {
    const std::wstring header_zh = from_steam
        ? L"无法通过 Steam 启动游戏。"
        : L"Paradox 启动器未能正常打开。";
    const std::wstring skip_zh = from_steam
        ? L"是否跳过 Steam，直接启动游戏（保留当前已启用 Mod 与全部性能优化）？"
        : L"是否跳过启动器，直接启动游戏（保留当前已启用 Mod 与全部性能优化）？";
    const std::wstring header_en = from_steam
        ? L"Could not launch Victoria 3 via Steam."
        : L"Paradox Launcher did not start normally.";
    const std::wstring skip_en = from_steam
        ? L"Skip Steam and start Victoria 3 directly (keeps your active mod playset and all optimizations)?"
        : L"Skip the launcher and start Victoria 3 directly (keeps your active mod playset and all optimizations)?";
    std::wstring msg =
        header_zh + L"\n" + cause_zh +
        L"\n\n" + skip_zh + L"\n"
        L"• 点击 [是(Y)]：直接启动 victoria3.exe\n"
        L"• 点击 [否(N)]：取消\n\n" +
        header_en + L"\n" + cause_en +
        L"\n\n" + skip_en + L"\n"
        L"• [Yes]: Launch victoria3.exe directly\n"
        L"• [No]: Cancel";
    if (!log_path.empty()) {
        msg += L"\n\n诊断日志 / Log:\n" + log_path;
    }
    if (token_written && !DeleteFileW(paths.armed_token.c_str())) {
        const DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
            v3::diag::append_error_log(paths.play_dir.wstring(), "play_exe", "armed_token_cleanup_failed", err, "");
            msg += L"\n\n未能清除启动凭证，15 分钟内再次启动游戏可能仍会启用优化。"
                   L"\nCould not remove the activation token. Another launch within 15 minutes may enable optimizations.";
        }
    }
    const int choice = MessageBoxW(nullptr, msg.c_str(), L"V3 Performance",
                                   MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON1);
    if (choice == IDYES) {
        if (!has_test_trace) {
            v3::diag::append_error_log(paths.play_dir.wstring(), "play_exe",
                                       "fallback_choice", 0, "fallback_choice=direct\n");
        }
        return launch_direct_game(paths, passthrough_args, start, has_test_trace,
                                  dowser_present, ver_size, disable_update, "direct_fallback",
                                  prelaunch_job, suppress_dialog, prelaunch_checked);
    }
    abort_and_destroy_job(prelaunch_job);
    if (!has_test_trace) {
        v3::diag::append_error_log(paths.play_dir.wstring(), "play_exe",
                                   "fallback_choice", 0, "fallback_choice=cancel\n");
    }
    return 1;
}

// Resource IDs are defined in licenses.rc. Only --licenses reads the notices.
INT_PTR CALLBACK license_dialog(HWND dialog, UINT message, WPARAM wp, LPARAM) {
    if (message == WM_INITDIALOG) {
        std::wstring text;
        for (int id : {101, 102, 105}) {
            const auto resource = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
            const auto data = resource ? LoadResource(nullptr, resource) : nullptr;
            const auto bytes = data ? static_cast<const char*>(LockResource(data)) : nullptr;
            const int size = bytes ? static_cast<int>(SizeofResource(nullptr, resource)) : 0;
            std::wstring decoded(size, L'\0');
            const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, size,
                                              decoded.data(), size);
            if (!n) {
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            }
            if (!text.empty()) text += L"\r\n\r\n";
            for (int i = 0; i < n; ++i) {
                if (decoded[i] == L'\r' || (i == 0 && decoded[i] == 0xfeff)) continue;
                if (decoded[i] == L'\n') text += L'\r';
                text += decoded[i];
            }
        }
        SetDlgItemTextW(dialog, 104, text.c_str());
        return TRUE;
    }
    if (message == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
        EndDialog(dialog, IDOK);
        return TRUE;
    }
    return FALSE;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR arguments, int show) {
    if (arguments && v3::play_launch::ascii_iequals(arguments, L"--licenses"))
        return DialogBoxW(instance, MAKEINTRESOURCEW(103), nullptr, license_dialog) == IDOK ? 0 : 1;

    wchar_t path[32768]{};
    const auto n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) return 1;
    const v3::play_launch::LaunchPaths paths =
        v3::play_launch::resolve_launch_paths(std::filesystem::path(path));
    v3::updater::cleanup_old_launcher(paths.play_exe);

    std::wstring folder_label = paths.play_dir.filename().wstring();
    if (folder_label.empty()) folder_label = L"V3Performance";
    const std::string folder_utf8 = wide_path_to_utf8(folder_label);

    STARTUPINFOW start{};
    start.cb = sizeof(start);
    if (show == SW_HIDE) {
        start.dwFlags = STARTF_USESHOWWINDOW;
        start.wShowWindow = SW_HIDE;
    }

    const bool has_test_trace = GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr, 0) > 0;
    const bool has_no_dialog = GetEnvironmentVariableW(L"V3PERF_NO_DIALOG", nullptr, 0) > 0;
    const bool suppress_dialog = has_no_dialog || has_test_trace;

    // Read V3PERF_CROSS_ROOT_FORWARDED / V3PERF_POST_UPDATE_RELAUNCH / V3PERF_NO_UPDATE
    // before clear_experiment_env() strips non-allowlisted V3PERF_* vars.
    wchar_t fwd_env[8]{};
    const DWORD fwd_len = GetEnvironmentVariableW(L"V3PERF_CROSS_ROOT_FORWARDED", fwd_env, 8);
    const bool cross_root_forwarded = (fwd_len == 1 && fwd_env[0] == L'1');

    wchar_t relaunch_env[8]{};
    const DWORD relaunch_len = GetEnvironmentVariableW(L"V3PERF_POST_UPDATE_RELAUNCH", relaunch_env, 8);
    const bool post_update_relaunch = (relaunch_len == 1 && relaunch_env[0] == L'1');

    // Thin forwarder: when running from V3Performance/ and sibling V3ModFramework/ is complete,
    // finish any pending deferred Steam switch (when Steam is closed) and forward verbatim.
    if (v3::play_launch::ascii_iequals(folder_label, L"V3Performance") &&
        !cross_root_forwarded && has_complete_sibling_v3mf(paths.bin_dir)) {
        const std::filesystem::path target_dir = paths.bin_dir / L"V3ModFramework";
        if (!has_test_trace && !is_process_name_running(L"steam.exe") &&
            GetFileAttributesW((target_dir / L".pending_steam_switch").c_str()) != INVALID_FILE_ATTRIBUTES) {
            v3::updater::try_complete_pending_steam_switch(paths.bin_dir, paths.play_dir, target_dir);
        }
        const int rc = forward_to_play_exe(target_dir / L"Play.exe",
                                           arguments ? arguments : L"",
                                           start, L"V3PERF_CROSS_ROOT_FORWARDED");
        if (rc >= 0) return rc;
    }
    // Direct launch of V3ModFramework/Play.exe after exiting Steam also completes any pending switch.
    if (v3::play_launch::ascii_iequals(folder_label, L"V3ModFramework") &&
        !has_test_trace && !is_process_name_running(L"steam.exe") &&
        GetFileAttributesW((paths.play_dir / L".pending_steam_switch").c_str()) != INVALID_FILE_ATTRIBUTES) {
        v3::updater::try_complete_pending_steam_switch(
            paths.bin_dir, paths.bin_dir / L"V3Performance", paths.play_dir);
    }

    wchar_t no_update_env[16]{};
    const DWORD no_update_len = GetEnvironmentVariableW(L"V3PERF_NO_UPDATE", no_update_env, 16);
    const bool env_no_update = (no_update_len > 0 && no_update_len < 16 &&
                                v3::updater::env_disables_update(no_update_env));
    const v3::updater::WrapArgs wrap = v3::updater::parse_wrap_args(arguments ? arguments : L"");
    const auto plugin_loader = paths.bin_dir / L"plugins" / L"V3PerformanceLoader.dll";
    const bool disable_update = wrap.no_update || env_no_update ||
                                !v3::play_launch::can_apply_standard_update(plugin_loader);
    const v3::play_launch::ParsedArgs parsed =
        v3::play_launch::parse_launch_args(wrap.remaining_args);

    if (const DWORD err = v3::play_launch::clear_experiment_env()) {
        report_and_show(paths.play_dir.wstring(), "clear_experiment_env_failed", err, {},
                        L"无法清除继承的实验环境变量。",
                        L"Could not clear inherited experiment settings.");
        return 1;
    }

    if (wrap.has_wrap && !wrap.wrap_valid()) {
        report_and_show(paths.play_dir.wstring(), "steam_wrap_missing_target", 0, {},
                        L"Steam 启动参数 --steam-wrap 缺少 `-- <目标程序>`。",
                        L"Steam launch argument --steam-wrap is missing `-- <target executable>`.");
        return 1;
    }

    const BuildCheck check = check_build(paths.victoria3_exe.c_str());
    if (!check.ok) {
        if ((std::strcmp(check.reason, "size_mismatch") == 0 ||
             std::strcmp(check.reason, "sha256_mismatch") == 0) &&
            !has_test_trace && !disable_update && !post_update_relaunch) {
            v3::updater::UpdateJob* repair_job = v3::updater::start_background_check(
                paths.bin_dir, paths.play_dir, disable_update,
                v3::diag::kPatchVersion, v3::updater::kExpectedGameVersion, true, suppress_dialog);
            const auto res = v3::updater::wait_and_try_apply_prelaunch(repair_job, 5000u);
            if (res == v3::updater::PrelaunchApplyResult::RepairedInPlace) {
                const int rc = forward_to_play_exe(paths.play_exe, arguments ? arguments : L"",
                                                   start, L"V3PERF_POST_UPDATE_RELAUNCH");
                if (rc >= 0) return rc;
            } else if (res == v3::updater::PrelaunchApplyResult::RepairedCrossRoot) {
                const int rc = forward_to_play_exe(paths.bin_dir / L"V3ModFramework" / L"Play.exe",
                                                   arguments ? arguments : L"",
                                                   start, L"V3PERF_CROSS_ROOT_FORWARDED");
                if (rc >= 0) return rc;
            }
            abort_and_destroy_job(repair_job);
        }
        std::string details = build_env_context(paths, parsed.mode);
        details += format_build_check(check);
        std::wstring zh, en;
        if (std::strcmp(check.reason, "exe_not_found") == 0) {
            zh = L"未在预期位置找到 victoria3.exe。\n请确认已将 version.dll 和 " + folder_label +
                 L" 文件夹直接解压到 Victoria 3\\binaries\\ 目录下（不要多套一层压缩包文件夹）。";
            en = L"victoria3.exe was not found next to " + folder_label +
                 L"/. Extract version.dll and " + folder_label +
                 L"/ directly into Victoria 3\\binaries\\.";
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

    // Check layout completeness: attempt 5 s prelaunch sync repair if incomplete,
    // otherwise run pure-offline cleanup of the 4 retired legacy files.
    v3::updater::UpdateJob* prelaunch_job = nullptr;
    bool prelaunch_checked = false;
    bool still_incomplete = v3::updater::has_missing_required_files(paths.bin_dir, paths.play_dir);
    if (still_incomplete) {
        if (!has_test_trace && !disable_update) {
            prelaunch_job = v3::updater::start_background_check(
                paths.bin_dir, paths.play_dir, disable_update,
                v3::diag::kPatchVersion, v3::updater::kExpectedGameVersion, true, suppress_dialog);
            const auto res = v3::updater::wait_and_try_apply_prelaunch(prelaunch_job, 5000u);
            if (res == v3::updater::PrelaunchApplyResult::RepairedCrossRoot) {
                const int rc = forward_to_play_exe(paths.bin_dir / L"V3ModFramework" / L"Play.exe",
                                                   arguments ? arguments : L"",
                                                   start, L"V3PERF_CROSS_ROOT_FORWARDED");
                if (rc >= 0) return rc;
            }
            if (res == v3::updater::PrelaunchApplyResult::NoUpdate ||
                res == v3::updater::PrelaunchApplyResult::RepairedInPlace ||
                res == v3::updater::PrelaunchApplyResult::Failed) {
                prelaunch_checked = true;
            }
            still_incomplete = v3::updater::has_missing_required_files(paths.bin_dir, paths.play_dir);
        }
    } else {
        v3::updater::cleanup_retired_legacy_files(paths.bin_dir, paths.play_dir);
    }

    // Only check the bundled files. Third-party discovery and policy belong to the host.
    struct RequiredDll {
        std::filesystem::path file;
        std::string label_utf8;
        std::wstring label_w;
        const char* plugin_id = nullptr;
        bool mandatory = true;
    };
    std::vector<RequiredDll> required_dlls = {
        {paths.version_dll, "binaries/version.dll", L"binaries\\version.dll", nullptr, true},
        {paths.play_dir / L"V3TaskQueue.dll", folder_utf8 + "/V3TaskQueue.dll",
         folder_label + L"\\V3TaskQueue.dll", nullptr, true},
        {paths.play_dir / L"V3ModFramework.dll", folder_utf8 + "/V3ModFramework.dll",
         folder_label + L"\\V3ModFramework.dll", nullptr, false},
    };
    if (file_exists(plugin_loader.wstring()))
        required_dlls.push_back({plugin_loader, "plugins/V3PerformanceLoader.dll",
                                 L"plugins\\V3PerformanceLoader.dll", nullptr, true});
    const auto ini = v3::read_plugin_ini(paths.play_dir.wstring());
    for (const auto id : {"v3_scheduler", "v3_memory", "v3_simulation", "v3_rendering", "v3_diagnostics"}) {
        if (!v3::plugin_enabled_in_ini(ini, id)) continue;
        const auto rel = std::filesystem::path("plugins") / id / (std::string(id) + ".dll");
        required_dlls.push_back({paths.play_dir / rel, folder_utf8 + "/" + rel.generic_string(),
                                 folder_label + L"\\" + rel.wstring(), id, false});
    }
    uint64_t ver_size = 0;
    for (size_t i = 0; i < required_dlls.size(); ++i) {
        const auto& dll = required_dlls[i];
        const DllCheck dc = verify_dll_image(dll.file);
        if (i == 0) ver_size = dc.size;
        if (!dc.ok && !dll.mandatory && still_incomplete &&
            std::strcmp(dc.subreason, "missing") == 0) {
            v3::updater::append_updater_log(paths.play_dir, "degraded_missing_plugin",
                                            "file=" + dll.label_utf8);
            continue;
        }
        if (dll.plugin_id && dc.ok) {
            const auto manifest = dll.file.parent_path() / L"plugin.json";
            uint64_t size = 0;
            DWORD err = 0;
            if (!query_file_size(manifest.wstring(), size, err) || !size) {
                if (still_incomplete && (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)) {
                    v3::updater::append_updater_log(paths.play_dir, "degraded_missing_manifest",
                                                    "plugin=" + std::string(dll.plugin_id));
                    continue;
                }
                abort_and_destroy_job(prelaunch_job);
                report_and_show(paths.play_dir.wstring(), "plugin_manifest_missing", err,
                                "plugin=" + std::string(dll.plugin_id) + "\n",
                                L"缺少或损坏的官方插件清单，请重新完整解压补丁。\n" + manifest.wstring(),
                                L"Missing or empty plugin manifest. Extract the complete archive.\n" + manifest.wstring());
                return 1;
            }
        }
        if (!dc.ok) {
            abort_and_destroy_job(prelaunch_job);
            std::string details = build_env_context(paths, parsed.mode);
            details += format_dll_check(dll.label_utf8.c_str(), dc);
            details += format_build_check(check);
            wchar_t err_hex[32]{};
            std::swprintf(err_hex, 32, L"0x%08lX", static_cast<unsigned long>(dc.win32_error));
            if (v3::play_launch::is_smart_app_control_error(static_cast<std::uint32_t>(dc.win32_error))) {
                std::wstring zh =
                    std::wstring(L"文件 ") + dll.label_w +
                    L" 被 Windows 应用控制策略拦截（Win32 " + err_hex +
                    L"）。\n请核对下载来源和同版本 SHA256SUMS.txt，查看 Windows 安全中心的保护历史记录。"
                    L"若仍无法启动，请反馈错误码和相关日志。";
                std::wstring en =
                    std::wstring(L"Windows application control blocked ") + dll.label_w +
                    L" (Win32 " + err_hex +
                    L").\nVerify the download source and the release's SHA256SUMS.txt. Check Windows Security protection history. "
                    L"If the problem persists, report the error code and relevant log entries.";
                report_and_show(paths.play_dir.wstring(), "smart_app_control_blocked",
                                dc.win32_error, details, zh, en);
                return 1;
            }
            std::wstring zh =
                std::wstring(L"补丁关键文件异常或被拦截：") + dll.label_w +
                L"\n（文件缺失、0 字节损坏、PE 结构无效，或被 Windows Defender / 360 / 火绒等安全软件隔离/阻止；Win32 错误 " +
                err_hex + L"）\n\n解决方法：\n"
                L"1. 请勿在压缩包预览窗口中直接双击运行；请使用 7-Zip 或 WinRAR 重新完整解压到 Victoria 3\\binaries\\ 目录。\n"
                L"2. 核对同版本 SHA256SUMS.txt 并查看安全软件的保护历史记录。";
            std::wstring en =
                std::wstring(L"Required patch DLL is missing, corrupted, or blocked: ") +
                dll.label_w + L" (Win32 error " + err_hex +
                L").\nThis is typically caused by incomplete archive extraction, running inside a zip preview, "
                L"or antivirus quarantine (Windows Defender / 360 / Huorong).\n"
                L"Check the release hashes in SHA256SUMS.txt and your protection history. Extract the full verified archive.";
            report_and_show(paths.play_dir.wstring(), "dll_corrupt_or_blocked",
                            dc.win32_error, details, zh, en);
            return 1;
        }
    }

    const bool dowser_present = file_exists(paths.dowser_exe.wstring());

    // Steam one-click wrapper mode (--steam-wrap -- <target> [args...]).
    if (wrap.wrap_valid()) {
        return run_steam_wrap(paths, wrap, start, has_test_trace,
                              dowser_present, ver_size, disable_update, prelaunch_job,
                              suppress_dialog, prelaunch_checked);
    }

    // Reserved quick-launch mode (--direct / --quick): directly launch victoria3.exe
    // (SteamAppId/SteamGameId intentionally left unset to match double-clicking victoria3.exe).
    if (parsed.mode == v3::play_launch::LaunchMode::Direct) {
        return launch_direct_game(paths, parsed.passthrough_args, start,
                                  has_test_trace, dowser_present, ver_size,
                                  disable_update, "direct", prelaunch_job,
                                  suppress_dialog, prelaunch_checked);
    }

    // The fixed Steam URI cannot forward game arguments. Do not arm an unused launch.
    const bool via_steam = parsed.mode == v3::play_launch::LaunchMode::Steam;
    if (v3::play_launch::needs_argument_fallback(parsed, dowser_present)) {
        const auto log_path = log_launch_result(
            paths, via_steam ? "steam" : "launcher", false, 0, false,
            is_process_name_running(L"steam.exe"), "offer_direct_fallback_with_args");
        return offer_direct_fallback_prompt(
            paths, parsed.passthrough_args, start, has_test_trace, dowser_present, false, ver_size,
            disable_update, log_path,
            via_steam ? L"Steam 启动链接无法传递游戏参数。直接启动可保留这些参数。"
                      : L"未找到 launcher\\dowser.exe。直接启动可保留游戏参数。",
            via_steam ? L"The Steam launch link cannot forward game arguments. Direct launch keeps them."
                      : L"Could not find launcher\\dowser.exe. Direct launch keeps the game arguments.",
            via_steam, prelaunch_job, suppress_dialog, prelaunch_checked);
    }
    if (!via_steam && dowser_present && !prepare_child_env(paths, parsed.mode)) {
        abort_and_destroy_job(prelaunch_job);
        return 1;
    }

    // Default Steam mode (--steam) and backup Launcher mode (--launcher / --dowser):
    // write one-shot 15-minute .launch_armed token before handing off.
    DWORD token_err = 0;
    const bool token_written = write_armed_token(paths.armed_token, token_err);
    const bool steam_running_before = is_process_name_running(L"steam.exe");

    if (via_steam) {
        if (!token_written) {
            const std::string details = build_env_context(paths, parsed.mode);
            const std::wstring log_path = v3::diag::append_error_log(
                paths.play_dir.wstring(), "play_exe", "write_armed_token_failed", token_err, details);
            wchar_t detail_zh[256]{};
            wchar_t detail_en[256]{};
            std::swprintf(detail_zh, 256,
                          L"（无法写入一次性启动激活凭证 %ls\\.launch_armed，Win32 错误 %lu / 0x%08lX）",
                          folder_label.c_str(),
                          static_cast<unsigned long>(token_err),
                          static_cast<unsigned long>(token_err));
            std::swprintf(detail_en, 256,
                          L"(Failed to write one-shot activation token %ls\\.launch_armed: Win32 error %lu / 0x%08lX)",
                          folder_label.c_str(),
                          static_cast<unsigned long>(token_err),
                          static_cast<unsigned long>(token_err));
            return offer_direct_fallback_prompt(
                paths, parsed.passthrough_args, start, has_test_trace, dowser_present,
                false, ver_size, disable_update, log_path, detail_zh, detail_en, true,
                prelaunch_job, suppress_dialog, prelaunch_checked);
        }

        if (!has_test_trace) {
            log_launch_attempt(paths, "steam", dowser_present, token_written,
                               ver_size, steam_running_before);
        }

        DWORD steam_err = 0;
        if (!launch_steam_uri(show, steam_err)) {
            const std::string details = build_env_context(paths, parsed.mode);
            const std::wstring log_path = v3::diag::append_error_log(
                paths.play_dir.wstring(), "play_exe", "steam_uri_launch_failed", steam_err, details);
            wchar_t detail_zh[192]{};
            wchar_t detail_en[192]{};
            std::swprintf(detail_zh, 192,
                          L"（通过 Steam 协议 steam://rungameid/529340 启动失败，Win32 错误 %lu / 0x%08lX）",
                          static_cast<unsigned long>(steam_err),
                          static_cast<unsigned long>(steam_err));
            std::swprintf(detail_en, 192,
                          L"(ShellExecuteW on steam://rungameid/529340 failed: Win32 error %lu / 0x%08lX)",
                          static_cast<unsigned long>(steam_err),
                          static_cast<unsigned long>(steam_err));
            return offer_direct_fallback_prompt(
                paths, parsed.passthrough_args, start, has_test_trace, dowser_present,
                token_written, ver_size, disable_update, log_path, detail_zh, detail_en, true,
                prelaunch_job, suppress_dialog, prelaunch_checked);
        }

        if (!has_test_trace) {
            log_launch_result(paths, "steam", false, 0, false,
                              is_process_name_running(L"steam.exe"),
                              "ok_steam_uri", 0, "steam_uri_ok=1\n");
        }
        v3::updater::UpdateJob* update_job =
            start_updater_if_allowed(paths, has_test_trace, disable_update, prelaunch_job,
                                     false, suppress_dialog, prelaunch_checked);
        v3::updater::finish_and_apply(update_job, nullptr, true);
        v3::updater::destroy_job(update_job);
        return 0;
    }

    // Backup Launcher mode (--launcher / --dowser): spawn launcher\dowser.exe directly.
    if (!has_test_trace) {
        log_launch_attempt(paths, "launcher", dowser_present, token_written,
                           ver_size, steam_running_before);
    }
    if (dowser_present) {
        std::wstring cmd =
            v3::play_launch::build_process_cmdline(paths.dowser_exe, parsed.passthrough_args);
        PROCESS_INFORMATION child{};
        const bool added_app_id = set_env_if_unset(L"SteamAppId", v3::play_launch::kSteamAppId);
        const bool added_game_id = set_env_if_unset(L"SteamGameId", v3::play_launch::kSteamAppId);
        const BOOL created = CreateProcessW(paths.dowser_exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                                            nullptr, paths.dowser_dir.c_str(), &start, &child);
        const DWORD create_err = created ? 0 : GetLastError();
        if (added_app_id) SetEnvironmentVariableW(L"SteamAppId", nullptr);
        if (added_game_id) SetEnvironmentVariableW(L"SteamGameId", nullptr);
        if (created) {
            const DWORD wait_res = WaitForSingleObject(child.hProcess, 5000);
            const bool exited = (wait_res == WAIT_OBJECT_0);
            DWORD exit_code = 0;
            if (exited) GetExitCodeProcess(child.hProcess, &exit_code);
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);

            bool launcher_alive = false;
            if (exited && exit_code == 0) {
                launcher_alive = is_launcher_or_game_running();
                for (int poll = 0; !launcher_alive && poll < 12; ++poll) {
                    Sleep(250);
                    launcher_alive = is_launcher_or_game_running();
                }
            }
            const bool steam_now = is_process_name_running(L"steam.exe");
            const auto action = v3::play_launch::decide_post_dowser_action(
                exited, static_cast<std::uint32_t>(exit_code), launcher_alive);
            const char* action_str = (action == v3::play_launch::PostDowserAction::Ok)
                ? (exited ? "ok_launcher_alive" : "ok_dowser_running")
                : "offer_direct_fallback";
            std::wstring log_path;
            if (!has_test_trace) {
                log_path = log_launch_result(paths, "launcher", exited, exit_code,
                                             launcher_alive, steam_now, action_str);
            }
            if (action == v3::play_launch::PostDowserAction::Ok) {
                v3::updater::UpdateJob* update_job =
                    start_updater_if_allowed(paths, has_test_trace, disable_update, prelaunch_job,
                                             false, suppress_dialog, prelaunch_checked);
                v3::updater::finish_and_apply(update_job, nullptr, true);
                v3::updater::destroy_job(update_job);
                return 0;
            }
            wchar_t detail_zh[192]{};
            wchar_t detail_en[192]{};
            if (exit_code != 0) {
                std::swprintf(detail_zh, 192, L"（dowser.exe 异常退出，退出码 %lu / 0x%08lX）",
                              static_cast<unsigned long>(exit_code),
                              static_cast<unsigned long>(exit_code));
                std::swprintf(detail_en, 192, L"(dowser.exe exited with code %lu / 0x%08lX)",
                              static_cast<unsigned long>(exit_code),
                              static_cast<unsigned long>(exit_code));
            } else {
                std::swprintf(detail_zh, 192,
                              L"（dowser.exe 已退出但未检测到 Paradox Launcher / 游戏进程）");
                std::swprintf(detail_en, 192,
                              L"(dowser.exe exited 0 but no Paradox Launcher or game process was detected)");
            }
            return offer_direct_fallback_prompt(
                paths, parsed.passthrough_args, start, has_test_trace, dowser_present,
                token_written, ver_size, disable_update, log_path, detail_zh, detail_en,
                false, prelaunch_job, suppress_dialog, prelaunch_checked);
        }

        // ANY CreateProcessW(dowser.exe) failure: log & offer direct fallback (never dead-end!).
        const bool steam_now = is_process_name_running(L"steam.exe");
        const std::wstring log_path = log_launch_result(
            paths, "launcher", true, 0, false, steam_now,
            "offer_direct_fallback_create_failed", create_err);
        wchar_t detail_zh[160]{};
        wchar_t detail_en[160]{};
        std::swprintf(detail_zh, 160,
                      L"（启动 launcher\\dowser.exe 失败，Win32 错误 %lu / 0x%08lX）",
                      static_cast<unsigned long>(create_err),
                      static_cast<unsigned long>(create_err));
        std::swprintf(detail_en, 160,
                      L"(CreateProcessW on launcher\\dowser.exe failed: Win32 error %lu / 0x%08lX)",
                      static_cast<unsigned long>(create_err),
                      static_cast<unsigned long>(create_err));
        return offer_direct_fallback_prompt(
            paths, parsed.passthrough_args, start, has_test_trace, dowser_present,
            token_written, ver_size, disable_update, log_path, detail_zh, detail_en,
            false, prelaunch_job, suppress_dialog, prelaunch_checked);
    }

    // dowser.exe not present in --launcher mode: attempt steam:// fallback if token written, else offer direct.
    if (token_written) {
        DWORD steam_err = 0;
        if (launch_steam_uri(show, steam_err)) {
            if (!has_test_trace) {
                log_launch_result(paths, "launcher_fallback_steam", false, 0, false,
                                  is_process_name_running(L"steam.exe"),
                                  "ok_steam_uri", 0, "steam_uri_ok=1\n");
            }
            v3::updater::UpdateJob* update_job =
                start_updater_if_allowed(paths, has_test_trace, disable_update, prelaunch_job,
                                         false, suppress_dialog, prelaunch_checked);
            v3::updater::finish_and_apply(update_job, nullptr, true);
            v3::updater::destroy_job(update_job);
            return 0;
        }
        const std::wstring log_path = log_launch_result(
            paths, "launcher_fallback_steam", false, 0, false,
            is_process_name_running(L"steam.exe"), "offer_direct_fallback_steam_failed", steam_err);
        wchar_t detail_zh[160]{};
        wchar_t detail_en[160]{};
        std::swprintf(detail_zh, 160,
                      L"（未找到 dowser.exe 且 Steam 协议启动失败，Win32 错误 %lu / 0x%08lX）",
                      static_cast<unsigned long>(steam_err),
                      static_cast<unsigned long>(steam_err));
        std::swprintf(detail_en, 160,
                      L"(dowser.exe missing and Steam URI launch failed: Win32 error %lu / 0x%08lX)",
                      static_cast<unsigned long>(steam_err),
                      static_cast<unsigned long>(steam_err));
        return offer_direct_fallback_prompt(
            paths, parsed.passthrough_args, start, has_test_trace, dowser_present,
            token_written, ver_size, disable_update, log_path, detail_zh, detail_en,
            false, prelaunch_job, suppress_dialog, prelaunch_checked);
    }

    const std::wstring log_path = log_launch_result(
        paths, "launcher", false, 0, false, steam_running_before,
        "offer_direct_fallback_no_dowser_no_token", token_err);
    return offer_direct_fallback_prompt(
        paths, parsed.passthrough_args, start, has_test_trace, dowser_present,
        token_written, ver_size, disable_update, log_path,
        L"（未找到 launcher\\dowser.exe 且无法写入 .launch_armed）",
        L"(launcher\\dowser.exe missing and could not write .launch_armed)",
        false, prelaunch_job, suppress_dialog, prelaunch_checked);
}
