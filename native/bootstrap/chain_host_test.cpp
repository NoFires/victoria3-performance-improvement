// Only run in a disposable fixture directory created by tests/chain.py.
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>

namespace {
bool logged(std::string_view key) {
    std::ifstream file("V3Performance/v3perf_error.log");
    for (std::string line; std::getline(file, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == key) return true;
    }
    return false;
}

std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 5) return 2;
    const std::string_view mode = argv[1];
    const bool delegated = mode == "chain_ready";
    const bool loaded_no_overrides = mode == "chain_loaded_no_overrides";
    const bool expired = std::string_view(argv[2]) == "expired";
    const bool active = std::string_view(argv[2]) == "active";
    const wchar_t marker = std::string_view(argv[3]) == "two" ? L'?' : L'!';
    const std::wstring partner_name = utf8_to_wide(argv[4]);
    const auto path = std::filesystem::absolute(L"version.dll");
    auto entry = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!entry) return 3;
    if ((delegated || loaded_no_overrides) &&
        (!FreeLibrary(entry) || GetModuleHandleW(path.c_str()) != entry)) return 4;
    for (auto name : {
        "GetFileVersionInfoA", "GetFileVersionInfoW", "GetFileVersionInfoByHandle",
        "GetFileVersionInfoExA", "GetFileVersionInfoExW",
        "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeW",
        "GetFileVersionInfoSizeExA", "GetFileVersionInfoSizeExW",
        "VerFindFileA", "VerFindFileW", "VerInstallFileA", "VerInstallFileW",
        "VerLanguageNameA", "VerLanguageNameW", "VerQueryValueA", "VerQueryValueW"
    }) if (!GetProcAddress(entry, name)) return 5;

    auto language = reinterpret_cast<decltype(&VerLanguageNameW)>(
        reinterpret_cast<void*>(GetProcAddress(entry, "VerLanguageNameW")));
    auto size = reinterpret_cast<decltype(&GetFileVersionInfoSizeW)>(
        reinterpret_cast<void*>(GetProcAddress(entry, "GetFileVersionInfoSizeW")));
    auto fallback = reinterpret_cast<decltype(&GetFileVersionInfoSizeExW)>(
        reinterpret_cast<void*>(GetProcAddress(entry, "GetFileVersionInfoSizeExW")));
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

    if (mode == "reject" || mode == "none") {
        const auto deadline = GetTickCount64() + 5000;
        if (active) {
            while (!logged("stage=v3run")) {
                if (GetTickCount64() > deadline) return 8;
                Sleep(10);
            }
        } else if (expired) {
            while (!logged("reason=armed_token_invalid_or_expired")) {
                if (GetTickCount64() > deadline) return 8;
                Sleep(10);
            }
        }
        Sleep(250);
    } else {
        const auto deadline = GetTickCount64() + 5000;
        const std::string key = "reason=" + std::string(mode);
        while (!logged(key) || (active && !logged("stage=v3run")) ||
               (expired && !logged("reason=armed_token_invalid_or_expired"))) {
            if (GetTickCount64() > deadline) return 8;
            Sleep(10);
        }
    }

    const bool expect_loaded = delegated || loaded_no_overrides;
    if (!partner_name.empty() && bool(GetModuleHandleW(partner_name.c_str())) != expect_loaded) {
        return 9;
    }
    if (loaded_no_overrides) {
        wchar_t ran[4]{};
        if (GetEnvironmentVariableW(L"V3_CHAIN_NO_EXPORTS_RAN", ran, 4) != 1 || ran[0] != L'1') {
            return 15;
        }
    }
    if (query() != int(delegated)) return 10;
    wchar_t nested[128]{};
    if (delegated && language(0x040c, nested, 128) <= 1) return 14;
    DWORD handle = 0;
    const DWORD expected = fallback(FILE_VER_GET_LOCALISED, file.c_str(), &handle);
    if (!expected) return 11;  // Partners do not export SizeExW.
    SetLastError(0);
    const DWORD actual = size(file.c_str(), &handle);
    if (delegated) {
        // A deliberately failed call must not be retried against Windows.
        if (actual || GetLastError() != ERROR_CANCELLED) return 12;
    } else if (actual != expected) {
        return 13;
    }
    return 0;
}
