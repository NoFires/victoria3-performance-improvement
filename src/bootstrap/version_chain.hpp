#pragma once
// Built-in opt-in forwarding for Victoria 3's binaries\version.dll.
// Pre-resolves System32\version.dll before loading any partner DLL so partner
// DllMain queries never invoke LoadLibraryW under the loader lock.
#include <windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include "../shared/diag_log.hpp"
#include "../shared/play_launch.hpp"

namespace v3::chain {

inline constexpr wchar_t kDefaultPartnerName[] = L"version_orig.dll";
inline constexpr wchar_t kConfigFileName[] = L"chain_dll.txt";
inline constexpr std::size_t kMaxConfigBytes = 4096;
inline constexpr std::size_t kMaxPartnerNameChars = 128;

inline constexpr const char* api_names[] = {
#define V3_API(name) #name,
#include "chain_exports.inc"
#undef V3_API
};
inline constexpr std::size_t count = sizeof(api_names) / sizeof(*api_names);
static_assert(count == 17);

inline INIT_ONCE system_init_once = INIT_ONCE_STATIC_INIT;
inline FARPROC system_procs[count]{};
inline constinit std::atomic<bool> system_ready{false};

inline BOOL CALLBACK load_system_callback(PINIT_ONCE, PVOID, PVOID*) noexcept {
    wchar_t sys[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    constexpr wchar_t kSuffix[] = L"\\version.dll";
    constexpr std::size_t kSuffixLen = (sizeof(kSuffix) / sizeof(wchar_t)) - 1;
    if (!n || n + kSuffixLen + 1 > MAX_PATH) return FALSE;
    for (std::size_t i = 0; i <= kSuffixLen; ++i) sys[n + i] = kSuffix[i];
    HMODULE mod = LoadLibraryW(sys);
    if (!mod) return FALSE;
    for (std::size_t i = 0; i < count; ++i) {
        system_procs[i] = GetProcAddress(mod, api_names[i]);
    }
    system_ready.store(true, std::memory_order_release);
    return TRUE;
}

inline bool ensure_system_procs() noexcept {
    const DWORD saved = GetLastError();
    const BOOL ok = InitOnceExecuteOnce(&system_init_once, &load_system_callback, nullptr, nullptr);
    SetLastError(saved);
    return ok != FALSE;
}

struct Routes {
    DWORD guard = TLS_OUT_OF_INDEXES;
    FARPROC partner[count]{};
};
inline Routes routes{};
inline constinit std::atomic<const Routes*> published{nullptr};
static_assert(decltype(published)::is_always_lock_free);

// Every call has a pre-resolved System32 implementation once ensure_system_procs() runs
// (always called before LoadLibraryExW on any partner DLL).
// A nested call from a partner on the same thread goes straight to Windows.
template <class Fn>
class Call {
    Fn fn_ = nullptr;
    DWORD guard_ = TLS_OUT_OF_INDEXES;

public:
    explicit Call(std::string_view name) noexcept {
        if (!system_ready.load(std::memory_order_acquire)) {
            ensure_system_procs();
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (name != api_names[i]) continue;
            fn_ = reinterpret_cast<Fn>(reinterpret_cast<void*>(system_procs[i]));
            const Routes* r = published.load(std::memory_order_acquire);
            if (r && r->partner[i]) {
                const DWORD saved = GetLastError();
                if (!TlsGetValue(r->guard) && TlsSetValue(r->guard, this)) {
                    guard_ = r->guard;
                    fn_ = reinterpret_cast<Fn>(reinterpret_cast<void*>(r->partner[i]));
                }
                SetLastError(saved);
            }
            return;
        }
    }
    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;
    operator Fn() const noexcept { return fn_; }
    ~Call() {
        if (guard_ != TLS_OUT_OF_INDEXES) {
            const DWORD saved = GetLastError();
            TlsSetValue(guard_, nullptr);
            SetLastError(saved);
        }
    }
};

struct File {
    HANDLE h;
    ~File() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
};

inline bool pin(HMODULE mod) noexcept {
    HMODULE pinned = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCWSTR>(mod), &pinned) &&
           pinned == mod;
}

inline bool same_file(HANDLE file, HMODULE module) {
    wchar_t path[32768]{};
    const DWORD n = GetModuleFileNameW(module, path, 32768);
    if (!n || n >= 32768) return false;
    File actual{CreateFileW(path, FILE_READ_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION a{}, b{};
    return actual.h != INVALID_HANDLE_VALUE &&
           GetFileInformationByHandle(file, &a) &&
           GetFileInformationByHandle(actual.h, &b) &&
           a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh &&
           a.nFileIndexLow == b.nFileIndexLow;
}

inline bool is_safe_partner_dll_name(std::wstring_view name) noexcept {
    if (name.empty() || name.size() > kMaxPartnerNameChars) return false;
    if (name == L"." || name == L".." || name.find(L"..") != std::wstring_view::npos) return false;
    for (const wchar_t c : name) {
        if (c < 0x20 || c == L'\\' || c == L'/' || c == L':' || c == L'*' ||
            c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|') {
            return false;
        }
    }
    if (name.size() <= 4 || !play_launch::ascii_iequals(name.substr(name.size() - 4), L".dll")) {
        return false;
    }
    constexpr std::wstring_view kReserved[] = {
        L"version.dll",
        L"V3Performance.dll",
        L"V3Scheduler.dll",
        L"V3TaskQueue.dll",
        L"V3Memory.dll",
        L"V3ModFramework.dll",
        L"v3mod_framework.dll",
        L"V3PerformanceLoader.dll",
        L"v3_scheduler.dll",
        L"v3_memory.dll",
        L"v3_simulation.dll",
        L"v3_rendering.dll",
        L"v3_diagnostics.dll",
        L"steam_api64.dll",
    };
    for (const std::wstring_view r : kReserved) {
        if (play_launch::ascii_iequals(name, r)) return false;
    }
    return true;
}

inline bool parse_chain_config(std::string_view raw,
                               std::wstring& out_name,
                               bool& out_explicit) {
    out_name = kDefaultPartnerName;
    out_explicit = false;
    if (raw.size() >= 3 &&
        static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB &&
        static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.remove_prefix(3);
    }
    if (raw.find('\0') != std::string_view::npos) return false;

    std::size_t pos = 0;
    while (pos < raw.size()) {
        const std::size_t nl = raw.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
            ? raw.substr(pos)
            : raw.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? raw.size() : (nl + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.remove_prefix(1);
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        if (line.empty() || line.front() == '#') continue;

        const int needed = MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), static_cast<int>(line.size()), nullptr, 0);
        if (needed <= 0 || static_cast<std::size_t>(needed) > kMaxPartnerNameChars) return false;
        std::wstring wide(static_cast<std::size_t>(needed), L'\0');
        const int written = MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), static_cast<int>(line.size()),
            wide.data(), needed);
        if (written != needed || !is_safe_partner_dll_name(wide)) return false;
        out_name = std::move(wide);
        out_explicit = true;
        return true;
    }
    return true;
}

struct ConfigResult {
    bool ok = false;
    bool explicit_config = false;
    DWORD error = 0;
    std::wstring partner_name;
};

inline ConfigResult resolve_partner_config(const std::wstring& dir) {
    ConfigResult res{};
    res.partner_name = kDefaultPartnerName;
    const std::wstring core = dir + L"\\V3Performance";
    const DWORD dir_attr = GetFileAttributesW(core.c_str());
    if (dir_attr == INVALID_FILE_ATTRIBUTES) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) {
            res.ok = true;
            return res;
        }
        res.error = e;
        return res;
    }
    if ((dir_attr & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (dir_attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        res.error = ERROR_INVALID_DATA;
        return res;
    }

    const std::wstring cfg_path = core + L"\\" + kConfigFileName;
    File file{CreateFileW(cfg_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (file.h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) {
            res.ok = true;
            return res;
        }
        res.error = e;
        return res;
    }

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
        info.nFileSizeHigh != 0 || info.nFileSizeLow > kMaxConfigBytes) {
        res.error = ERROR_INVALID_DATA;
        return res;
    }

    std::string raw;
    if (info.nFileSizeLow > 0) {
        raw.resize(info.nFileSizeLow);
        DWORD got = 0;
        if (!ReadFile(file.h, raw.data(), info.nFileSizeLow, &got, nullptr) ||
            got != info.nFileSizeLow) {
            res.error = GetLastError();
            return res;
        }
    }

    if (!parse_chain_config(raw, res.partner_name, res.explicit_config)) {
        res.error = ERROR_INVALID_DATA;
        return res;
    }
    res.ok = true;
    return res;
}

struct Result {
    const char* reason = nullptr;
    DWORD error = 0;
    std::size_t delegated = 0;
    bool silent = false;
    std::wstring partner_name;
};

inline Result prepare(const std::wstring& dir, HMODULE self) {
    if (!ensure_system_procs()) {
        return {"system_version_failed", ERROR_MOD_NOT_FOUND, 0, false, {}};
    }

    const ConfigResult cfg = resolve_partner_config(dir);
    if (!cfg.ok) {
        return {"chain_config_invalid", cfg.error, 0, false, {}};
    }

    const std::wstring path = dir + L"\\" + cfg.partner_name;
    File file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (file.h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        if (!cfg.explicit_config && (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)) {
            return {nullptr, ERROR_SUCCESS, 0, true, {}};
        }
        return {(e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
                    ? "partner_missing"
                    : "partner_open_failed",
                e, 0, false, cfg.partner_name};
    }

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
        same_file(file.h, self)) {
        return {"partner_unsafe_file", ERROR_INVALID_DATA, 0, false, cfg.partner_name};
    }
    if (GetModuleHandleW(cfg.partner_name.c_str())) {
        return {"partner_already_present", ERROR_ALREADY_EXISTS, 0, false, cfg.partner_name};
    }

    HMODULE mod = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) {
        return {"partner_load_failed", GetLastError(), 0, false, cfg.partner_name};
    }
    if (mod == self || !same_file(file.h, mod) || !pin(mod)) {
        return {"partner_identity_failed", ERROR_INVALID_DATA, 0, false, cfg.partner_name};
    }

    std::size_t delegated = 0;
    for (std::size_t i = 0; i < count; ++i) {
        auto target = GetProcAddress(mod, api_names[i]);
        // Skip absent exports and forwarders looping back to our own wrapper.
        if (!target || target == GetProcAddress(self, api_names[i])) continue;
        routes.partner[i] = target;
        ++delegated;
    }
    if (delegated == 0) {
        return {"chain_loaded_no_overrides", ERROR_SUCCESS, 0, false, cfg.partner_name};
    }
    routes.guard = TlsAlloc();
    if (routes.guard == TLS_OUT_OF_INDEXES) {
        return {"partner_no_tls", ERROR_NO_SYSTEM_RESOURCES, 0, false, cfg.partner_name};
    }
    published.store(&routes, std::memory_order_release);
    return {"chain_ready", ERROR_SUCCESS, delegated, false, cfg.partner_name};
}

// Invoked on a worker thread after DLL initialization. Never wait in DllMain.
// Only gates on the victoria3.exe basename so partner forwarding keeps working
// on game update day (V3TaskQueue.dll still enforces the exact 1.15.3 build hash).
inline bool initialize(HMODULE self) {
    wchar_t exe[32768]{}, module[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe, 32768);
    const DWORD m = GetModuleFileNameW(self, module, 32768);
    if (!n || n >= 32768 || !m || m >= 32768) return false;
    std::wstring dir(exe, n);
    const std::size_t sep = dir.find_last_of(L"\\/");
    if (sep == std::wstring::npos || !play_launch::is_victoria3_basename(exe + sep + 1)) {
        return false;
    }
    dir.resize(sep);
    if (_wcsicmp(module, (dir + L"\\version.dll").c_str()) != 0) return false;

    const Result result = prepare(dir, self);
    if (result.silent || !result.reason) return true;

    std::string details;
    if (!result.partner_name.empty()) {
        details += "partner_name=" + diag::wide_to_utf8(result.partner_name.c_str()) + "\n";
    }
    char counts[128]{};
    std::snprintf(counts, sizeof(counts), "partner_exports=%zu\nsystem_fallbacks=%zu\n",
                  result.delegated, count - result.delegated);
    details += counts;
    diag::append_error_log(dir + L"\\V3Performance", "version_chain",
                           result.reason, result.error, details);
    return true;
}

}  // namespace v3::chain
