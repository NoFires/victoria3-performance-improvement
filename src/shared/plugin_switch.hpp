#pragma once

#include "../framework/sdk/v3mf_ini.h"
#include <windows.h>
#include <filesystem>
#include <string>

namespace v3 {

// Early defaults must respect the same per-plugin switches as host discovery.
// Global third-party discovery switches do not turn off bundled optimizations.
inline std::string read_plugin_ini(const std::wstring& perf_dir) {
    std::filesystem::path root(perf_dir);
    wchar_t override_dir[1024]{};
    const DWORD n = GetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", override_dir, 1024);
    if (n && n < 1024) {
        root = override_dir;
    } else {
        if (root.filename().empty()) root = root.parent_path();
        const auto legacy = root.parent_path() / L"V3ModFramework";
        if (GetFileAttributesW(legacy.c_str()) != INVALID_FILE_ATTRIBUTES ||
            GetLastError() != ERROR_FILE_NOT_FOUND) root = legacy;
    }
    HANDLE file = CreateFileW((root / L"framework.ini").c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    std::string text;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 512 * 1024) {
        text.resize(static_cast<size_t>(size.QuadPart));
        DWORD count = 0;
        if (!ReadFile(file, text.data(), size.LowPart, &count, nullptr) || count != size.LowPart)
            text.clear();
    }
    CloseHandle(file);
    return text;
}

inline bool plugin_enabled_in_ini(const std::string& text, const char* id) {
    const bool default_on = !v3mf_ascii_ieq(id, "v3_diagnostics") ||
                            GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr, 0) > 1;
    if (!v3mf_ini_get_bool(text.data(), text.size(), "plugins", id, default_on)) return false;
    char disabled[2048]{};
    v3mf_ini_get_str(text.data(), text.size(), "plugins", "disabled", disabled, sizeof(disabled), "");
    for (const char* p = disabled; *p;) {
        p += strspn(p, ",; \t");
        const size_t len = strcspn(p, ",; \t");
        if (v3mf_ascii_ieq_n(p, len, id, strlen(id))) return false;
        p += len;
    }
    return true;
}

inline bool plugin_enabled(const std::wstring& perf_dir, const char* id) {
    return plugin_enabled_in_ini(read_plugin_ini(perf_dir), id);
}

} // namespace v3
