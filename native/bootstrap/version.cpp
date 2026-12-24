// Preserve the local Ironroad bootstrap's Windows version API forwarding.
#include <windows.h>
#include <winver.h>
#include <string>
#include "../diag_log.hpp"

namespace {
HMODULE RealVersion() {
  static HMODULE mod = []() -> HMODULE {
    wchar_t sys[MAX_PATH]{};
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (!n || n + 16 >= MAX_PATH) return nullptr;
    std::wstring path(sys, n);
    path += L"\\version.dll";
    return LoadLibraryW(path.c_str());
  }();
  return mod;
}

template <typename T>
T RealProc(const char* name) {
  HMODULE m = RealVersion();
  return m ? (T)GetProcAddress(m, name) : nullptr;
}


DWORD WINAPI StartPerformance(LPVOID) {
  wchar_t path[32768]{};
  const auto n = GetModuleFileNameW(nullptr, path, 32768);
  if (!n || n >= 32768) return 0;
  const auto slash = wcsrchr(path, L'\\');
  if (!slash || _wcsicmp(slash + 1, L"victoria3.exe")) return 0;
  HMODULE pinned = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                          reinterpret_cast<LPCWSTR>(&StartPerformance), &pinned)) return 0;
  std::wstring directory(path, slash - path);
  const std::wstring perf_dir = directory + L"\\V3Performance";
  const auto dll = perf_dir + L"\\V3Performance.dll";
  const auto module = LoadLibraryExW(dll.c_str(), nullptr,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!module) {
    const DWORD err = GetLastError();
    std::string details = "exe_path=" + v3::diag::wide_to_utf8(path) + "\n";
    details += "dll_path=" + v3::diag::wide_to_utf8(dll.c_str()) + "\n";
    v3::diag::append_error_log(perf_dir, "version_dll", "load_v3performance_failed", err, details);
    return 0;
  }
  using Run = void (WINAPI*)();
  const auto run = reinterpret_cast<Run>(GetProcAddress(module, "V3Run"));
  if (!run) {
    const DWORD err = GetLastError();
    std::string details = "dll_path=" + v3::diag::wide_to_utf8(dll.c_str()) + "\n";
    v3::diag::append_error_log(perf_dir, "version_dll", "missing_v3run_export", err, details);
    return 0;
  }
  run();
  return 0;
}
}  // namespace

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
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(self);
    wchar_t active[2]{};
    if (GetEnvironmentVariableW(L"V3PERF_ACTIVE", active, 2) != 1 || active[0] != L'1')
      return TRUE;
    HANDLE thread = CreateThread(nullptr, 0, &StartPerformance, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
  }
  return TRUE;
}
