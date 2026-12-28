// Only run in a disposable fixture directory created by tests/chain.py.
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <thread>

namespace {
bool logged(std::string_view key) {
    std::ifstream file("V3Performance/v3perf_error.log");
    for (std::string line; std::getline(file, line);)
        if (line == key) return true;
    return false;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const std::string_view mode = argv[1];
    const bool delegated = mode == "chain_ready";
    const bool expired = std::string_view(argv[2]) == "expired";
    const bool active = std::string_view(argv[2]) == "active";
    const wchar_t marker = std::string_view(argv[3]) == "two" ? L'?' : L'!';
    const auto path = std::filesystem::absolute(L"version.dll");
    auto entry = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!entry) return 3;
    if (delegated && (!FreeLibrary(entry) || GetModuleHandleW(path.c_str()) != entry)) return 4;
    for (auto name : {
        "GetFileVersionInfoA", "GetFileVersionInfoW", "GetFileVersionInfoByHandle",
        "GetFileVersionInfoExA", "GetFileVersionInfoExW",
        "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeW",
        "GetFileVersionInfoSizeExA", "GetFileVersionInfoSizeExW",
        "VerFindFileA", "VerFindFileW", "VerInstallFileA", "VerInstallFileW",
        "VerLanguageNameA", "VerLanguageNameW", "VerQueryValueA", "VerQueryValueW"
    }) if (!GetProcAddress(entry, name)) return 5;

    auto language = reinterpret_cast<decltype(&VerLanguageNameW)>(
        GetProcAddress(entry, "VerLanguageNameW"));
    auto size = reinterpret_cast<decltype(&GetFileVersionInfoSizeW)>(
        GetProcAddress(entry, "GetFileVersionInfoSizeW"));
    auto fallback = reinterpret_cast<decltype(&GetFileVersionInfoSizeExW)>(
        GetProcAddress(entry, "GetFileVersionInfoSizeExW"));
    wchar_t system[MAX_PATH]{};
    const auto n = GetSystemDirectoryW(system, MAX_PATH);
    if (!n || n >= MAX_PATH) return 6;
    const auto file = std::filesystem::path(system) / L"version.dll";
    const auto query = [&] {
        wchar_t text[128]{};
        DWORD len = language(0x0409, text, 128);
        return len == 1 && text[0] == marker ? 1 : len > 1 ? 0 : -1;
    };
    std::atomic<bool> error{false};
    const auto stress = [&] {
        for (int i = 0; i < 500; ++i)
            if (query() < 0) error = true;
    };
    std::thread a(stress), b(stress), c(stress);
    stress();
    a.join();
    b.join();
    c.join();
    if (error) return 7;

    if (mode == "reject") {
        Sleep(300);
    } else {
        const auto deadline = GetTickCount64() + 5000;
        const std::string key = "reason=" + std::string(mode);
        while (!logged(key) || (active && !logged("stage=v3run")) ||
               (expired && !logged("reason=armed_token_invalid_or_expired"))) {
            if (GetTickCount64() > deadline) return 8;
            Sleep(10);
        }
    }
    if (bool(GetModuleHandleW(L"version_orig.dll")) != delegated) return 9;
    if (query() != int(delegated)) return 10;
    wchar_t nested[128]{};
    if (delegated && language(0x040c, nested, 128) <= 1) return 14;
    DWORD handle = 0;
    const DWORD expected = fallback(FILE_VER_GET_LOCALISED, file.c_str(), &handle);
    if (!expected) return 11; // The partner has no SizeExW export.
    SetLastError(0);
    const DWORD actual = size(file.c_str(), &handle);
    if (delegated) {
        // A deliberately failed call must not be retried against Windows.
        if (actual || GetLastError() != ERROR_CANCELLED) return 12;
    } else if (actual != expected) return 13;
    return 0;
}
