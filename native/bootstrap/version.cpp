// Standard version.dll (with built-in optional chaining) and plugin adapter entry.
#include <windows.h>
#include <winver.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include "../diag_log.hpp"
#include "../play_launch.hpp"
#ifndef V3_PLUGIN_ENTRY
#include "version_chain.hpp"
#endif

namespace {
enum : std::uintptr_t {
  kActivateByEnv = 1,
  kActivateByToken = 2,
};

#ifdef V3_PLUGIN_ENTRY
constexpr const char* kStage = "plugin_entry";
#else
constexpr const char* kStage = "version_dll";

template <typename T>
v3::chain::Call<T> RealProc(const char* name) noexcept {
  return v3::chain::Call<T>(name);
}
#endif

std::int64_t CurrentUtcSec() noexcept {
  FILETIME ft{};
  GetSystemTimeAsFileTime(&ft);
  ULARGE_INTEGER u{};
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  return v3::play_launch::filetime_to_unix_sec(u.QuadPart);
}

void SetEnvIfUnset(const wchar_t* name, const wchar_t* value) noexcept {
  if (GetEnvironmentVariableW(name, nullptr, 0) == 0 &&
      GetLastError() == ERROR_ENVVAR_NOT_FOUND) {
    SetEnvironmentVariableW(name, value);
  }
}

bool ConsumeValidArmedToken(const wchar_t* token_path,
                            DWORD& out_err,
                            char (&out_details)[256]) noexcept {
  out_err = 0;
  out_details[0] = '\0';
  char buf[256]{};
  DWORD got = 0;
  HANDLE f = CreateFileW(token_path, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) {
    out_err = GetLastError();
    std::snprintf(out_details, sizeof(out_details), "detail=open_failed\n");
    return false;
  }
  const BOOL ok = ReadFile(f, buf, sizeof(buf) - 1, &got, nullptr);
  const DWORD read_err = ok ? 0 : GetLastError();
  CloseHandle(f);
  // One-shot token: always delete immediately so expired/used tokens never re-trigger.
  DeleteFileW(token_path);
  if (!ok || got == 0) {
    out_err = read_err;
    std::snprintf(out_details, sizeof(out_details),
                  "detail=read_failed_or_empty\nbytes_read=%lu\n",
                  static_cast<unsigned long>(got));
    return false;
  }

  std::int64_t token_sec = 0;
  if (!v3::play_launch::parse_armed_token(std::string_view(buf, got), token_sec)) {
    std::snprintf(out_details, sizeof(out_details),
                  "detail=parse_failed\nbytes_read=%lu\n",
                  static_cast<unsigned long>(got));
    return false;
  }
  const std::int64_t now_sec = CurrentUtcSec();
  if (!v3::play_launch::is_armed_token_valid(token_sec, now_sec)) {
    std::snprintf(out_details, sizeof(out_details),
                  "detail=%s\ntoken_utc_sec=%lld\nnow_utc_sec=%lld\nage_sec=%lld\nwindow_sec=%lld\n",
                  now_sec < token_sec ? "future_skew" : "expired",
                  static_cast<long long>(token_sec),
                  static_cast<long long>(now_sec),
                  static_cast<long long>(now_sec - token_sec),
                  static_cast<long long>(v3::play_launch::kArmedWindowSec));
    return false;
  }
  return true;
}

template <std::size_t N>
bool BuildPathStack(const wchar_t* exe_path, std::size_t dir_len,
                    const wchar_t (&suffix)[N],
                    wchar_t (&out_path)[1088]) noexcept {
  constexpr std::size_t kSuffixLen = N - 1;
  if (dir_len + kSuffixLen + 1 > 1088) return false;
  for (std::size_t i = 0; i < dir_len; ++i) out_path[i] = exe_path[i];
  for (std::size_t i = 0; i <= kSuffixLen; ++i) out_path[dir_len + i] = suffix[i];
  return true;
}

const wchar_t* FindLastSlash(const wchar_t* path, DWORD len) noexcept {
  for (DWORD i = len; i > 0; --i) {
    if (path[i - 1] == L'\\' || path[i - 1] == L'/') return path + (i - 1);
  }
  return nullptr;
}

// Loader-lock-safe stack-only existence check for DllMain (no heap, no CRT locks, no file open).
template <std::size_t N>
bool HasEntryStack(const wchar_t* exe_path, std::size_t dir_len,
                   const wchar_t (&suffix)[N], bool reject_dir) noexcept {
  wchar_t candidate[1088]{};
  if (!BuildPathStack(exe_path, dir_len, suffix, candidate)) return false;
  const DWORD attr = GetFileAttributesW(candidate);
  if (attr == INVALID_FILE_ATTRIBUTES) return false;
  return !reject_dir || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::uintptr_t ActivationModeFromEnvOrToken(const wchar_t* exe_path, std::size_t dir_len) noexcept {
  wchar_t active[4]{};
  const DWORD active_len = GetEnvironmentVariableW(L"V3PERF_ACTIVE", active, 4);
  if (active_len == 1 && active[0] == L'0') return 0;
  if (active_len == 1 && active[0] == L'1') return kActivateByEnv;
  if (active_len == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND &&
      HasEntryStack(exe_path, dir_len, L"\\V3Performance\\.launch_armed", true)) {
    return kActivateByToken;
  }
  return 0;
}

DWORD WINAPI StartPerformance(LPVOID param) {
  const auto mode = reinterpret_cast<std::uintptr_t>(param);
  // Zero-allocation fast path for typical Windows paths so MIMALLOC_* env vars are set
  // in microseconds before early victoria3.exe allocations latch stock defaults.
  wchar_t short_path[1024]{};
  DWORD n = GetModuleFileNameW(nullptr, short_path, 1024);
  const wchar_t* path_ptr = short_path;
  std::wstring long_path_buf;
  if (n >= 1024) {
    long_path_buf.resize(32768);
    n = GetModuleFileNameW(nullptr, long_path_buf.data(), 32768);
    if (!n || n >= 32768) return 0;
    path_ptr = long_path_buf.c_str();
  } else if (!n) {
    return 0;
  }

  const wchar_t* slash = FindLastSlash(path_ptr, n);
  if (!slash || !v3::play_launch::is_victoria3_basename(slash + 1)) return 0;
  const std::size_t dir_len = static_cast<std::size_t>(slash - path_ptr);

  wchar_t stack_token_path[1088]{};
  std::wstring heap_token_path;
  const wchar_t* token_path_ptr = nullptr;
  if (BuildPathStack(path_ptr, dir_len, L"\\V3Performance\\.launch_armed", stack_token_path)) {
    token_path_ptr = stack_token_path;
  } else {
    heap_token_path.assign(path_ptr, dir_len);
    heap_token_path += L"\\V3Performance\\";
    heap_token_path += v3::play_launch::kArmedTokenName;
    token_path_ptr = heap_token_path.c_str();
  }

  if (mode == kActivateByToken) {
    DWORD tok_err = 0;
    char tok_details[256]{};
    if (!ConsumeValidArmedToken(token_path_ptr, tok_err, tok_details)) {
      std::wstring perf_dir(path_ptr, dir_len);
      perf_dir += L"\\V3Performance";
      v3::diag::append_error_log(perf_dir, kStage,
                                 "armed_token_invalid_or_expired", tok_err, tok_details);
      return 0;
    }
    SetEnvironmentVariableW(L"V3PERF_ACTIVE", L"1");
    SetEnvironmentVariableW(L"V3PERF_ACTIVATE_VIA", L"token");
    SetEnvIfUnset(L"MIMALLOC_EAGER_COMMIT", L"0");
    SetEnvIfUnset(L"MIMALLOC_DECOMMIT_DELAY", L"10");
    SetEnvIfUnset(L"MIMALLOC_SEGMENT_DECOMMIT_DELAY", L"100");
  } else {
    SetEnvironmentVariableW(L"V3PERF_ACTIVATE_VIA", L"env");
    // Also consume any leftover one-shot token when launched via inherited V3PERF_ACTIVE=1
    // (e.g., Play.exe --launcher -> fresh dowser.exe -> victoria3.exe), so later vanilla runs stay clean.
    DeleteFileW(token_path_ptr);
  }

  HMODULE pinned = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                          reinterpret_cast<LPCWSTR>(&StartPerformance), &pinned)) return 0;

  std::wstring perf_dir(path_ptr, dir_len);
  perf_dir += L"\\V3Performance";
  const auto dll = perf_dir + L"\\V3Performance.dll";
  const auto module = LoadLibraryExW(dll.c_str(), nullptr,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!module) {
    const DWORD err = GetLastError();
    std::string details = "exe_name=" + v3::diag::module_basename_utf8(path_ptr) + "\n";
    details += "dll_name=" + v3::diag::module_basename_utf8(dll.c_str()) + "\n";
    v3::diag::append_error_log(perf_dir, kStage, "load_v3performance_failed", err, details);
    return 0;
  }
  using Run = void (WINAPI*)();
  const auto run = reinterpret_cast<Run>(reinterpret_cast<void*>(GetProcAddress(module, "V3Run")));
  if (!run) {
    const DWORD err = GetLastError();
    std::string details = "dll_name=" + v3::diag::module_basename_utf8(dll.c_str()) + "\n";
    v3::diag::append_error_log(perf_dir, kStage, "missing_v3run_export", err, details);
    return 0;
  }
  run();
  return 0;
}

#ifndef V3_PLUGIN_ENTRY
DWORD WINAPI StartChain(LPVOID param) {
  const auto mode = reinterpret_cast<std::uintptr_t>(param);
  HMODULE self = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&StartChain), &self) ||
      !self) {
    return 0;
  }
  if (!v3::chain::initialize(self)) return 0;
  if (mode != 0) return StartPerformance(param);
  return 0;
}
#endif
}  // namespace

#ifndef V3_PLUGIN_ENTRY
extern "C" {

__declspec(dllexport) BOOL APIENTRY GetFileVersionInfoA(LPCSTR file, DWORD handle, DWORD len,
                                                         LPVOID data) {
  auto fn = RealProc<decltype(&GetFileVersionInfoA)>("GetFileVersionInfoA");
  return fn ? fn(file, handle, len, data) : FALSE;
}
__declspec(dllexport) BOOL APIENTRY GetFileVersionInfoW(LPCWSTR file, DWORD handle, DWORD len,
                                                         LPVOID data) {
  auto fn = RealProc<decltype(&GetFileVersionInfoW)>("GetFileVersionInfoW");
  return fn ? fn(file, handle, len, data) : FALSE;
}
__declspec(dllexport) DWORD APIENTRY GetFileVersionInfoSizeA(LPCSTR file, LPDWORD handle) {
  auto fn = RealProc<decltype(&GetFileVersionInfoSizeA)>("GetFileVersionInfoSizeA");
  return fn ? fn(file, handle) : 0;
}
__declspec(dllexport) DWORD APIENTRY GetFileVersionInfoSizeW(LPCWSTR file, LPDWORD handle) {
  auto fn = RealProc<decltype(&GetFileVersionInfoSizeW)>("GetFileVersionInfoSizeW");
  return fn ? fn(file, handle) : 0;
}
__declspec(dllexport) BOOL APIENTRY VerQueryValueA(LPCVOID block, LPCSTR sub, LPVOID* buf,
                                                   PUINT len) {
  auto fn = RealProc<decltype(&VerQueryValueA)>("VerQueryValueA");
  return fn ? fn(block, sub, buf, len) : FALSE;
}
__declspec(dllexport) BOOL APIENTRY VerQueryValueW(LPCVOID block, LPCWSTR sub, LPVOID* buf,
                                                   PUINT len) {
  auto fn = RealProc<decltype(&VerQueryValueW)>("VerQueryValueW");
  return fn ? fn(block, sub, buf, len) : FALSE;
}
__declspec(dllexport) DWORD APIENTRY VerFindFileA(DWORD flags, LPSTR file, LPSTR winDir,
                                                  LPSTR appDir, LPSTR curDir, PUINT curLen,
                                                  LPSTR destDir, PUINT destLen) {
  auto fn = RealProc<decltype(&VerFindFileA)>("VerFindFileA");
  return fn ? fn(flags, file, winDir, appDir, curDir, curLen, destDir, destLen) : 0;
}
__declspec(dllexport) DWORD APIENTRY VerFindFileW(DWORD flags, LPWSTR file, LPWSTR winDir,
                                                  LPWSTR appDir, LPWSTR curDir, PUINT curLen,
                                                  LPWSTR destDir, PUINT destLen) {
  auto fn = RealProc<decltype(&VerFindFileW)>("VerFindFileW");
  return fn ? fn(flags, file, winDir, appDir, curDir, curLen, destDir, destLen) : 0;
}
__declspec(dllexport) DWORD APIENTRY VerInstallFileA(DWORD flags, LPSTR src, LPSTR dest,
                                                     LPSTR srcDir, LPSTR destDir, LPSTR curDir,
                                                     LPSTR tmp, PUINT tmpLen) {
  auto fn = RealProc<decltype(&VerInstallFileA)>("VerInstallFileA");
  return fn ? fn(flags, src, dest, srcDir, destDir, curDir, tmp, tmpLen) : 0;
}
__declspec(dllexport) DWORD APIENTRY VerInstallFileW(DWORD flags, LPWSTR src, LPWSTR dest,
                                                     LPWSTR srcDir, LPWSTR destDir, LPWSTR curDir,
                                                     LPWSTR tmp, PUINT tmpLen) {
  auto fn = RealProc<decltype(&VerInstallFileW)>("VerInstallFileW");
  return fn ? fn(flags, src, dest, srcDir, destDir, curDir, tmp, tmpLen) : 0;
}
__declspec(dllexport) DWORD APIENTRY VerLanguageNameA(DWORD lang, LPSTR buf, DWORD len) {
  auto fn = RealProc<decltype(&VerLanguageNameA)>("VerLanguageNameA");
  return fn ? fn(lang, buf, len) : 0;
}
__declspec(dllexport) DWORD APIENTRY VerLanguageNameW(DWORD lang, LPWSTR buf, DWORD len) {
  auto fn = RealProc<decltype(&VerLanguageNameW)>("VerLanguageNameW");
  return fn ? fn(lang, buf, len) : 0;
}
__declspec(dllexport) BOOL APIENTRY GetFileVersionInfoExA(DWORD flags, LPCSTR file, DWORD handle,
                                                          DWORD len, LPVOID data) {
  auto fn = RealProc<decltype(&GetFileVersionInfoExA)>("GetFileVersionInfoExA");
  return fn ? fn(flags, file, handle, len, data) : FALSE;
}
__declspec(dllexport) BOOL APIENTRY GetFileVersionInfoExW(DWORD flags, LPCWSTR file, DWORD handle,
                                                          DWORD len, LPVOID data) {
  auto fn = RealProc<decltype(&GetFileVersionInfoExW)>("GetFileVersionInfoExW");
  return fn ? fn(flags, file, handle, len, data) : FALSE;
}
__declspec(dllexport) DWORD APIENTRY GetFileVersionInfoSizeExA(DWORD flags, LPCSTR file,
                                                               LPDWORD handle) {
  auto fn = RealProc<decltype(&GetFileVersionInfoSizeExA)>("GetFileVersionInfoSizeExA");
  return fn ? fn(flags, file, handle) : 0;
}
__declspec(dllexport) DWORD APIENTRY GetFileVersionInfoSizeExW(DWORD flags, LPCWSTR file,
                                                               LPDWORD handle) {
  auto fn = RealProc<decltype(&GetFileVersionInfoSizeExW)>("GetFileVersionInfoSizeExW");
  return fn ? fn(flags, file, handle) : 0;
}
__declspec(dllexport) BOOL APIENTRY GetFileVersionInfoByHandle(DWORD flags, HANDLE file,
                                                               LPVOID* data, PDWORD len) {
  auto fn = RealProc<BOOL(APIENTRY*)(DWORD, HANDLE, LPVOID*, PDWORD)>("GetFileVersionInfoByHandle");
  return fn ? fn(flags, file, data, len) : FALSE;
}

}  // extern "C"

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
  if (reason != DLL_PROCESS_ATTACH) return TRUE;
  DisableThreadLibraryCalls(self);
  wchar_t exe_path[1024]{};
  const DWORD n = GetModuleFileNameW(nullptr, exe_path, 1024);
  if (!n || n >= 1024) return TRUE;
  const wchar_t* slash = FindLastSlash(exe_path, n);
  if (!slash || !v3::play_launch::is_victoria3_basename(slash + 1)) return TRUE;
  const std::size_t dir_len = static_cast<std::size_t>(slash - exe_path);

  const std::uintptr_t mode = ActivationModeFromEnvOrToken(exe_path, dir_len);
  const bool has_chain_candidate =
      HasEntryStack(exe_path, dir_len, L"\\version_orig.dll", false) ||
      HasEntryStack(exe_path, dir_len, L"\\V3Performance\\chain_dll.txt", false);
  if (mode == 0 && !has_chain_candidate) return TRUE;
  if (has_chain_candidate && !v3::chain::pin(self)) return TRUE;

  const auto entry = has_chain_candidate ? &StartChain : &StartPerformance;
  HANDLE thread = CreateThread(nullptr, 0, entry,
                               reinterpret_cast<LPVOID>(mode), 0, nullptr);
  if (thread) CloseHandle(thread);
  return TRUE;
}
#else
BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(self);
    wchar_t exe_path[1024]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe_path, 1024);
    if (!n || n >= 1024) return TRUE;
    const wchar_t* slash = FindLastSlash(exe_path, n);
    if (!slash || !v3::play_launch::is_victoria3_basename(slash + 1)) return TRUE;
    const std::size_t dir_len = static_cast<std::size_t>(slash - exe_path);

    const std::uintptr_t mode = ActivationModeFromEnvOrToken(exe_path, dir_len);
    if (mode == 0) return TRUE;

    HANDLE thread = CreateThread(nullptr, 0, &StartPerformance,
                                 reinterpret_cast<LPVOID>(mode), 0, nullptr);
    if (thread) CloseHandle(thread);
  }
  return TRUE;
}
#endif
