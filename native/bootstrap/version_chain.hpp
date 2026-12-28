#pragma once
// Opt-in, restricted to the supported Victoria 3 build. No plugin discovery or search paths.
#include "chain_config.h"
#include "../build_id.hpp"
#include <atomic>
#include <string_view>

namespace v3::chain {

struct Api {
    const char* name;
    FARPROC* system;
};
#define V3_API(name) extern "C" FARPROC v3_system_##name;
#include "chain_exports.inc"
#undef V3_API
inline constexpr Api apis[] = {
#define V3_API(name) {#name, &v3_system_##name},
#include "chain_exports.inc"
#undef V3_API
};
constexpr size_t count = sizeof(apis) / sizeof(*apis);
static_assert(count == 17);

struct Routes {
    DWORD guard;
    FARPROC partner[count];
};
inline Routes routes{};
inline constinit std::atomic<const Routes*> published{nullptr};
static_assert(decltype(published)::is_always_lock_free);

// Every call has a system implementation even during startup, including
// calls from a partner's DLL_PROCESS_ATTACH. Publish the override table once.
// A nested call from a partner goes straight to Windows on that thread.
template<class Fn>
class Call {
    Fn fn_ = nullptr;
    DWORD guard_ = TLS_OUT_OF_INDEXES;
public:
    explicit Call(std::string_view name) noexcept {
        for (size_t i = 0; i < count; ++i) {
            if (name != apis[i].name) continue;
            fn_ = reinterpret_cast<Fn>(*apis[i].system);
            const Routes* r = published.load(std::memory_order_acquire);
            if (r && r->partner[i]) {
                const DWORD saved = GetLastError();
                if (!TlsGetValue(r->guard) && TlsSetValue(r->guard, this)) {
                    guard_ = r->guard;
                    fn_ = reinterpret_cast<Fn>(r->partner[i]);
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
    ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

inline bool pin(HMODULE mod) noexcept {
    HMODULE pinned = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                               reinterpret_cast<LPCWSTR>(mod), &pinned) && pinned == mod;
}

inline bool same_file(HANDLE file, HMODULE module) {
    wchar_t path[32768]{};
    const DWORD n = GetModuleFileNameW(module, path, 32768);
    if (!n || n >= 32768) return false;
    File actual{CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION a{}, b{};
    return GetFileInformationByHandle(file, &a) && GetFileInformationByHandle(actual.h, &b)
        && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber
        && a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}

struct Result {
    const char* reason;
    DWORD error;
    size_t delegated = 0;
};

// Read an opt-in created by the installer for this Windows account.
// Never enroll a changed component during startup.
struct Enrollment {
    char partner[65]{};
    char entry[65]{};
};
inline bool read_enrollment(const std::wstring& dir, Enrollment& out) {
    const auto core = dir + L"\\V3Performance";
    const auto attr = GetFileAttributesW(core.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    File record{CreateFileW((core + L"\\.chain-install").c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};
    BYTE bytes[16384]{};
    DWORD n = 0;
    if (record.h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(record.h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks != 1 || info.nFileSizeHigh || !info.nFileSizeLow ||
        info.nFileSizeLow > sizeof(bytes) ||
        !ReadFile(record.h, bytes, info.nFileSizeLow, &n, nullptr) || n != info.nFileSizeLow) return false;
    DATA_BLOB encrypted{n, bytes}, plain{};
    if (!CryptUnprotectData(&encrypted, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &plain)) return false;
    constexpr std::string_view prefix = "V3Performance-Chain-v2 ";
    const std::string_view text(reinterpret_cast<const char*>(plain.pbData), plain.cbData);
    bool ok = text.size() == prefix.size() + 194 && text.starts_with(prefix);
    for (size_t i = 0; ok && i < 3; ++i) {
        const size_t begin = prefix.size() + 65*i;
        if (i && text[begin-1] != ' ') { ok = false; break; }
        for (size_t j = 0; j < 64; ++j) {
            char c = text[begin+j];
            if (c >= 'A' && c <= 'F') c = static_cast<char>(c + ('a' - 'A'));
            else if (c < '0' || c > '9') { ok = false; break; }
            // The first digest identifies the installer for rollback.
            if (i == 1) out.partner[j] = c;
            if (i == 2) out.entry[j] = c;
        }
    }
    LocalFree(plain.pbData);
    return ok;
}

// Only the one pre-approved file next to this verified game may participate.
// Keep it open against writes and replacement until registration completes.
inline Result prepare(const std::wstring& dir, HMODULE self) {
    const std::wstring path = dir + L"\\version_orig.dll";
    File file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (file.h == INVALID_HANDLE_VALUE) {
        const auto e = GetLastError();
        return {e == ERROR_FILE_NOT_FOUND ? "partner_missing" : "partner_open_failed", e};
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks != 1 || same_file(file.h, self))
        return {"partner_unsafe_file", ERROR_INVALID_DATA};
    Enrollment enrollment{};
    if (!read_enrollment(dir, enrollment)) return {"receipt_invalid", ERROR_INVALID_DATA};
    const auto entry = check_build((dir + L"\\version.dll").c_str());
    if (!entry.has_hash || std::string_view(entry.actual_sha256) != enrollment.entry)
        return {"entry_hash_mismatch", ERROR_INVALID_DATA};
    const auto partner = check_build(path.c_str());
    if (!partner.has_hash || std::string_view(partner.actual_sha256) != enrollment.partner)
        return {"partner_hash_mismatch", ERROR_INVALID_DATA};
    if (GetModuleHandleW(L"version_orig.dll"))
        return {"partner_already_present", ERROR_ALREADY_EXISTS};
    HMODULE mod = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) return {"partner_load_failed", GetLastError()};
    if (mod == self || !same_file(file.h, mod) || !pin(mod))
        return {"partner_identity_failed", ERROR_INVALID_DATA};

    size_t delegated = 0;
    for (size_t i = 0; i < count; ++i) {
        auto target = GetProcAddress(mod, apis[i].name);
        // A forwarder back to our own wrapper is not a usable override.
        if (!target || target == GetProcAddress(self, apis[i].name)) continue;
        routes.partner[i] = target;
        ++delegated;
    }
    if (!delegated) return {"partner_no_exports", ERROR_PROC_NOT_FOUND};
    routes.guard = TlsAlloc();
    if (routes.guard == TLS_OUT_OF_INDEXES) return {"partner_no_tls", ERROR_NO_SYSTEM_RESOURCES};
    published.store(&routes, std::memory_order_release);
    return {"chain_ready", ERROR_SUCCESS, delegated};
}

// Invoked on a worker after DLL initialization. Never wait in DllMain.
// The short-lived test host is pinned by hash in the separate offline build.
inline bool initialize(HMODULE self) {
    wchar_t exe[32768]{}, module[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe, 32768);
    const DWORD m = GetModuleFileNameW(self, module, 32768);
    if (!n || n >= 32768 || !m || m >= 32768) return false;
    std::wstring dir(exe,n);
    const auto sep = dir.rfind(L'\\');
    if (sep == std::wstring::npos || _wcsicmp(exe + sep + 1, L"victoria3.exe")) return false;
    dir.resize(sep);
    if (_wcsicmp(module, (dir + L"\\version.dll").c_str())) return false;
    const auto host = check_build(exe);
#ifdef V3_CHAIN_FIXTURE_SHA256
    if (!host.has_hash || std::string_view(host.actual_sha256) != V3_CHAIN_FIXTURE_SHA256) return false;
#else
    if (!host.ok) return false;
#endif
    const auto result = prepare(dir, self);
    char details[128]{};
    std::snprintf(details, sizeof(details), "partner_exports=%zu\nsystem_fallbacks=%zu\n",
                  result.delegated, count - result.delegated);
    diag::append_error_log(dir + L"\\V3Performance", "version_chain", result.reason, result.error, details);
    return true;
}
} // namespace v3::chain
