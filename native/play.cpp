#include "build_id.hpp"
#include "diag_log.hpp"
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

std::string build_env_context(const std::wstring& play_path,
                              const std::wstring& bin_dir,
                              const std::wstring& exe_path,
                              const std::wstring& version_dll_path) {
    std::string d;
    d += "play_path=" + v3::diag::wide_to_utf8(play_path.c_str()) + "\n";
    d += "bin_dir=" + v3::diag::wide_to_utf8(bin_dir.c_str()) + "\n";
    d += "exe_path=" + v3::diag::wide_to_utf8(exe_path.c_str()) + "\n";
    uint64_t ver_size = 0;
    DWORD ver_err = 0;
    if (query_file_size(version_dll_path, ver_size, ver_err)) {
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
    d += v3::diag::read_launcher_settings_fields(bin_dir);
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
    MessageBoxW(nullptr, msg.c_str(), L"V3 Performance (" L"v0.3.1" L")", MB_ICONERROR);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR arguments, int show) {
    wchar_t path[32768]{};
    const auto n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) return 1;
    const std::filesystem::path play_fs(path);
    const std::filesystem::path play_dir = play_fs.parent_path();
    const std::filesystem::path bin = play_dir.parent_path();
    const std::filesystem::path exe = bin / L"victoria3.exe";
    const std::filesystem::path version_dll = bin / L"version.dll";
    // A play session never inherits a benchmark output path or a probe selection.
    SetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr);
    SetEnvironmentVariableW(L"V3PERF_TASK_TEST", nullptr);

    const BuildCheck check = check_build(exe.c_str());
    if (!check.ok) {
        std::string details = build_env_context(play_fs.wstring(), bin.wstring(),
                                                exe.wstring(), version_dll.wstring());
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
        report_and_show(play_dir.wstring(), check.reason, check.win32_error, details, zh, en);
        return 1;
    }

    uint64_t ver_size = 0;
    DWORD ver_err = 0;
    if (!query_file_size(version_dll.wstring(), ver_size, ver_err) || ver_size == 0) {
        std::string details = build_env_context(play_fs.wstring(), bin.wstring(),
                                                exe.wstring(), version_dll.wstring());
        details += format_build_check(check);
        report_and_show(play_dir.wstring(), "version_dll_missing", ver_err, details,
                        L"未在 Victoria 3\\binaries\\ 下找到 version.dll，补丁无法加载。\n请确认已将压缩包内的 version.dll 与 V3Performance 文件夹一并解压到 binaries 目录。",
                        L"version.dll is missing in Victoria 3\\binaries\\. Extract both version.dll and V3Performance/ into binaries/.");
        return 1;
    }

    if (!V3PrepareMemory()) {
        const DWORD err = GetLastError();
        std::string details = build_env_context(play_fs.wstring(), bin.wstring(),
                                                exe.wstring(), version_dll.wstring());
        report_and_show(play_dir.wstring(), "prepare_memory_failed", err, details,
                        L"初始化 mimalloc 内存环境变量失败。",
                        L"Failed to initialize mimalloc environment variables.");
        return 1;
    }
    if (!SetEnvironmentVariableW(L"V3PERF_ACTIVE", L"1")) {
        const DWORD err = GetLastError();
        std::string details = build_env_context(play_fs.wstring(), bin.wstring(),
                                                exe.wstring(), version_dll.wstring());
        report_and_show(play_dir.wstring(), "set_active_env_failed", err, details,
                        L"设置启动环境变量 V3PERF_ACTIVE 失败。",
                        L"Failed to set V3PERF_ACTIVE environment variable.");
        return 1;
    }

    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    if (arguments && *arguments) {
        cmd += L' ';
        cmd += arguments;
    }
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    if (show == SW_HIDE) {
        start.dwFlags = STARTF_USESHOWWINDOW;
        start.wShowWindow = SW_HIDE;
    }
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        bin.c_str(), &start, &child)) {
        const DWORD err = GetLastError();
        std::string details = build_env_context(play_fs.wstring(), bin.wstring(),
                                                exe.wstring(), version_dll.wstring());
        report_and_show(play_dir.wstring(), "create_process_failed", err, details,
                        L"无法启动 victoria3.exe。",
                        L"Could not start victoria3.exe.");
        return 1;
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return 0;
}
