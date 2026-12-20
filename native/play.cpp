#include "build_id.hpp"
#include <filesystem>
#include <string>

extern "C" __declspec(dllimport) BOOL WINAPI V3PrepareMemory();

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR arguments, int show) {
    wchar_t path[32768]{};
    const auto n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) return 1;
    const auto bin = std::filesystem::path(path).parent_path().parent_path();
    const auto exe = bin / L"victoria3.exe";
    // A play session never inherits a benchmark output path or a probe selection.
    SetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr);
    SetEnvironmentVariableW(L"V3PERF_TASK_TEST", nullptr);
    if (!supported_build(exe.c_str()) || !V3PrepareMemory() ||
        !SetEnvironmentVariableW(L"V3PERF_ACTIVE", L"1")) {
        MessageBoxW(nullptr, L"Victoria 3 1.15.3 build or allocator setup mismatch.",
                    L"V3 Performance", MB_ICONERROR);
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
        MessageBoxW(nullptr, L"Could not start Victoria 3.", L"V3 Performance", MB_ICONERROR);
        return 1;
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return 0;
}
