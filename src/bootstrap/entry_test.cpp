// Offline host for tests/bootstrap.py. It loads only the built entry points.
// The real core must reject this small test executable before starting any tasks.
#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <string_view>

namespace {
bool check_entry(bool plugin) {
    const auto path = std::filesystem::absolute(
        plugin ? L"plugins\\V3PerformanceLoader.dll" : L"version.dll");
    const auto module = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        std::fprintf(stderr, "Could not load test entry (%lu)\n", GetLastError());
        return false;
    }
    for (auto name : {
        "GetFileVersionInfoA", "GetFileVersionInfoW", "GetFileVersionInfoByHandle",
        "GetFileVersionInfoExA", "GetFileVersionInfoExW",
        "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeW",
        "GetFileVersionInfoSizeExA", "GetFileVersionInfoSizeExW",
        "VerFindFileA", "VerFindFileW", "VerInstallFileA", "VerInstallFileW",
        "VerLanguageNameA", "VerLanguageNameW", "VerQueryValueA", "VerQueryValueW"
    }) {
        if (bool(GetProcAddress(module, name)) == plugin) {
            std::fprintf(stderr, "Unexpected export status for %s\n", name);
            return false;
        }
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::string_view mode = argv[1];
    if ((mode == "standard" || mode == "both") && !check_entry(false)) return 3;
    if ((mode == "plugin" || mode == "both") && !check_entry(true)) return 4;
    if (std::string_view(argv[2]) == "active") {
        const auto deadline = GetTickCount64() + 5000;
        while (!std::filesystem::exists(L"V3Performance\\v3perf_error.log")
               && GetTickCount64() < deadline) Sleep(10);
    }
    // Let any second activation complete before the parent checks the log.
    Sleep(200);
    return 0;
}
