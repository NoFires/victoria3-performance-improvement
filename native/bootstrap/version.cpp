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
#include "../scheduling/topology.hpp"
#include "../memory/low_mem_gfx.hpp"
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

#ifndef V3_PLUGIN_ENTRY
HANDLE g_tasks_ready_event = nullptr;

void SignalTasksReady() noexcept {
  if (g_tasks_ready_event) SetEvent(g_tasks_ready_event);
}

void EnsureTasksReadyEventCreated() noexcept {
  if (g_tasks_ready_event) return;
  wchar_t name[64]{};
  if (v3::low_mem_gfx::format_tasks_ready_event_name(GetCurrentProcessId(), name, 64)) {
    g_tasks_ready_event = CreateEventW(nullptr, TRUE, FALSE, name);
  }
}
#endif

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
  if (!n || n >= 1024) {
    if (n >= 1024) {
      long_path_buf.resize(32768);
      n = GetModuleFileNameW(nullptr, long_path_buf.data(), 32768);
      if (!n || n >= 32768) {
#ifndef V3_PLUGIN_ENTRY
        SignalTasksReady();
#endif
        return 0;
      }
      path_ptr = long_path_buf.c_str();
    } else {
#ifndef V3_PLUGIN_ENTRY
      SignalTasksReady();
#endif
      return 0;
    }
  }

  const wchar_t* slash = FindLastSlash(path_ptr, n);
  if (!slash || !v3::play_launch::is_victoria3_basename(slash + 1)) {
#ifndef V3_PLUGIN_ENTRY
    SignalTasksReady();
#endif
    return 0;
  }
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
#ifndef V3_PLUGIN_ENTRY
      SignalTasksReady();
#endif
      return 0;
    }
    SetEnvironmentVariableW(L"V3PERF_ACTIVE", L"1");
    SetEnvironmentVariableW(L"V3PERF_ACTIVATE_VIA", L"token");
    SetEnvIfUnset(L"MIMALLOC_EAGER_COMMIT", L"0");
    SetEnvIfUnset(L"MIMALLOC_ABANDONED_PAGE_DECOMMIT", L"1");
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
                          reinterpret_cast<LPCWSTR>(&StartPerformance), &pinned)) {
#ifndef V3_PLUGIN_ENTRY
    SignalTasksReady();
#endif
    return 0;
  }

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
#ifndef V3_PLUGIN_ENTRY
    SignalTasksReady();
#endif
    return 0;
  }
  using Run = void (WINAPI*)();
  const auto run = reinterpret_cast<Run>(reinterpret_cast<void*>(GetProcAddress(module, "V3Run")));
  if (!run) {
    const DWORD err = GetLastError();
    std::string details = "dll_name=" + v3::diag::module_basename_utf8(dll.c_str()) + "\n";
    v3::diag::append_error_log(perf_dir, kStage, "missing_v3run_export", err, details);
#ifndef V3_PLUGIN_ENTRY
    SignalTasksReady();
#endif
    return 0;
  }
  run();
  return 0;
}

#ifndef V3_PLUGIN_ENTRY
constexpr std::size_t kRvaCmdLineCall = 0x445cab4u;
constexpr std::size_t kRvaIatGetCommandLineW = 0x456f7b8u;
constexpr unsigned char kSigCmdLineCall[24] = {
    0xff, 0x15, 0xfe, 0x2c, 0x11, 0x00, 0x48, 0x8b,
    0xc8, 0x48, 0x8d, 0x54, 0x24, 0x60, 0xff, 0x15,
    0xe0, 0x32, 0x11, 0x00, 0x4c, 0x8b, 0xe0, 0x48,
};

using GetCommandLineWFn = LPWSTR (WINAPI*)();
GetCommandLineWFn g_orig_get_cmdline_w = nullptr;
std::uintptr_t g_cmdline_mode = 0;
INIT_ONCE g_cmdline_once = INIT_ONCE_STATIC_INIT;
LPWSTR g_cmdline_result = nullptr;
wchar_t g_cmdline_buf[32768]{};

bool IsValidArmedTokenReadOnly(const wchar_t* token_path) noexcept {
  char buf[256]{};
  DWORD got = 0;
  HANDLE f = CreateFileW(token_path, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  const BOOL ok = ReadFile(f, buf, sizeof(buf) - 1, &got, nullptr);
  CloseHandle(f);
  if (!ok || got == 0) return false;
  std::int64_t token_sec = 0;
  if (!v3::play_launch::parse_armed_token(std::string_view(buf, got), token_sec)) return false;
  return v3::play_launch::is_armed_token_valid(token_sec, CurrentUtcSec());
}

unsigned DetectHybridTaskThreads() noexcept {
  using CpuSetFn = BOOL (WINAPI*)(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
  using ProcDefaultSetsFn = BOOL (WINAPI*)(HANDLE, PULONG, ULONG, PULONG);
  HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
  if (!k32) return 0u;
  const auto fn = reinterpret_cast<CpuSetFn>(
      reinterpret_cast<void*>(GetProcAddress(k32, "GetSystemCpuSetInformation")));
  if (!fn) return 0u;

  const HANDLE process = GetCurrentProcess();
  ULONG default_ids[256]{};
  ULONG default_count = 0;
  const auto proc_sets_fn = reinterpret_cast<ProcDefaultSetsFn>(
      reinterpret_cast<void*>(GetProcAddress(k32, "GetProcessDefaultCpuSets")));
  if (proc_sets_fn) {
    ULONG needed_ids = 0;
    if (!proc_sets_fn(process, nullptr, 0, &needed_ids) && !needed_ids) {
      return 0u;
    }
    if (needed_ids > 0) {
      if (needed_ids > 256) return 0u;
      if (!proc_sets_fn(process, default_ids, needed_ids, &default_count)) {
        return 0u;
      }
    }
  }

  GROUP_AFFINITY proc_affinity{};
  const bool has_proc_affinity =
      v3::query_single_group_process_affinity(process, proc_affinity);

  alignas(8) unsigned char buf[16384]{};
  ULONG needed = 0;
  if (!fn(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf), sizeof(buf),
          &needed, process, 0) ||
      needed == 0 || needed > sizeof(buf)) {
    return 0u;
  }

  struct CoreKey {
    WORD group;
    BYTE index;
    BYTE eff;
  };
  CoreKey cores[256]{};
  std::size_t n_cores = 0;
  BYTE min_eff = 255;
  BYTE max_eff = 0;

  for (ULONG off = 0; off < needed;) {
    if (needed - off < 8) return 0u;
    const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buf + off);
    if (info->Size < 8 || info->Size > needed - off) return 0u;
    off += info->Size;
    if (info->Type != CpuSetInformation) continue;
    if (info->Size < sizeof(*info)) return 0u;
    const auto& c = info->CpuSet;
    // Keep Parked cores: Windows 11 dynamically parks idle laptop cores and wakes them under load.
    if ((c.Allocated && !c.AllocatedToTargetProcess) ||
        c.LogicalProcessorIndex >= sizeof(KAFFINITY) * 8) {
      continue;
    }
    if (default_count > 0) {
      bool allowed_id = false;
      for (ULONG i = 0; i < default_count; ++i) {
        if (default_ids[i] == c.Id) {
          allowed_id = true;
          break;
        }
      }
      if (!allowed_id) continue;
    }
    if (has_proc_affinity) {
      const KAFFINITY bit = KAFFINITY{1} << c.LogicalProcessorIndex;
      if (c.Group != proc_affinity.Group || (proc_affinity.Mask & bit) == 0) {
        continue;
      }
    }
    bool seen = false;
    for (std::size_t i = 0; i < n_cores; ++i) {
      if (cores[i].group == c.Group && cores[i].index == c.CoreIndex) {
        seen = true;
        break;
      }
    }
    if (seen) continue;
    if (n_cores >= 256) return 0u;
    cores[n_cores++] = CoreKey{c.Group, c.CoreIndex, c.EfficiencyClass};
    if (c.EfficiencyClass < min_eff) min_eff = c.EfficiencyClass;
    if (c.EfficiencyClass > max_eff) max_eff = c.EfficiencyClass;
  }
  if (n_cores == 0 || min_eff == max_eff) return 0u;
  unsigned phys_p = 0;
  unsigned phys_e = 0;
  for (std::size_t i = 0; i < n_cores; ++i) {
    if (cores[i].eff == max_eff) ++phys_p;
    else ++phys_e;
  }
  return v3::recommended_hybrid_taskthreads(phys_p, phys_e);
}

BOOL CALLBACK InitAutoTaskThreadsCmdLine(PINIT_ONCE, PVOID, PVOID*) noexcept {
  g_cmdline_result = g_orig_get_cmdline_w ? g_orig_get_cmdline_w() : nullptr;
  if (!g_cmdline_result) return TRUE;

  wchar_t env[16]{};
  if (GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", env, 16) != 0 ||
      GetLastError() != ERROR_ENVVAR_NOT_FOUND) {
    return TRUE;
  }
  const DWORD auto_len = GetEnvironmentVariableW(L"V3PERF_AUTO_TASKTHREADS", env, 16);
  if (auto_len == 1 && env[0] == L'0') return TRUE;

  if (g_cmdline_mode == kActivateByToken) {
    const DWORD act_len = GetEnvironmentVariableW(L"V3PERF_ACTIVE", env, 16);
    if (act_len == 1 && env[0] == L'0') return TRUE;
    if (!(act_len == 1 && env[0] == L'1')) {
      wchar_t exe[1024]{};
      const DWORD n = GetModuleFileNameW(nullptr, exe, 1024);
      if (!n || n >= 1024) return TRUE;
      const wchar_t* slash = FindLastSlash(exe, n);
      wchar_t token_path[1088]{};
      if (!slash || !BuildPathStack(exe, static_cast<std::size_t>(slash - exe),
                                    L"\\V3Performance\\.launch_armed", token_path) ||
          !IsValidArmedTokenReadOnly(token_path)) {
        return TRUE;
      }
    }
  }

  const unsigned rec = DetectHybridTaskThreads();
  if (rec >= 4u &&
      v3::diag::format_taskthreads_cmdline(g_cmdline_result, rec, g_cmdline_buf, 32768)) {
    g_cmdline_result = g_cmdline_buf;
  }
  return TRUE;
}

void WaitForTasksReadyIfActive() noexcept {
  if (!g_tasks_ready_event) return;
  wchar_t active_check[16]{};
  const DWORD act_len = GetEnvironmentVariableW(L"V3PERF_ACTIVE", active_check, 16);
  if (act_len == 1 && active_check[0] == L'0') return;
  if (g_cmdline_mode == kActivateByToken && !(act_len == 1 && active_check[0] == L'1')) {
    wchar_t exe[1024]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe, 1024);
    const wchar_t* slash = (n && n < 1024) ? FindLastSlash(exe, n) : nullptr;
    wchar_t token_path[1088]{};
    if (!slash || !BuildPathStack(exe, static_cast<std::size_t>(slash - exe),
                                  L"\\V3Performance\\.launch_armed", token_path) ||
        !IsValidArmedTokenReadOnly(token_path)) {
      return;
    }
  }
  // Bounded wait ensures V3StartTasks has installed 0x3c5da70 (texture_streaming)
  // and 0x3e1f7d0 (N/BN pool rebalance) before 0x67d0d0 / 0x37a9bf0 execute.
  WaitForSingleObject(g_tasks_ready_event, 5000u);
}

BOOL CALLBACK InitCmdLineAndSync(PINIT_ONCE once, PVOID param, PVOID* ctx) noexcept {
  InitAutoTaskThreadsCmdLine(once, param, ctx);
  WaitForTasksReadyIfActive();
  return TRUE;
}

LPWSTR WINAPI v3_GetCommandLineW() noexcept {
  const DWORD saved = GetLastError();
  InitOnceExecuteOnce(&g_cmdline_once, &InitCmdLineAndSync, nullptr, nullptr);
  SetLastError(saved);
  return g_cmdline_result;
}

// Loader-lock-safe IAT hook for Victoria 3 1.15.3 GetCommandLineW (no heap, no file I/O).
void InstallCmdLineIatHook(HINSTANCE self, std::uintptr_t mode) noexcept {
  HMODULE exe_mod = GetModuleHandleW(nullptr);
  if (!exe_mod) return;
  auto* const base = reinterpret_cast<unsigned char*>(exe_mod);
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 || dos->e_lfanew >= 0x1000) {
    return;
  }
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
      nt->OptionalHeader.SizeOfImage <= kRvaIatGetCommandLineW + sizeof(void*)) {
    return;
  }
  if (std::memcmp(base + kRvaCmdLineCall, kSigCmdLineCall, sizeof(kSigCmdLineCall)) != 0) {
    return;
  }
  HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
  if (!k32) return;
  void* const real_fn = reinterpret_cast<void*>(GetProcAddress(k32, "GetCommandLineW"));
  if (!real_fn) return;
  auto** const slot = reinterpret_cast<void**>(base + kRvaIatGetCommandLineW);
  if (*slot != real_fn || !v3::chain::pin(self)) return;

  DWORD old_prot = 0;
  if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) return;
  if (*slot == real_fn) {
    g_orig_get_cmdline_w = reinterpret_cast<GetCommandLineWFn>(real_fn);
    g_cmdline_mode = mode;
    InterlockedExchangePointer(slot, reinterpret_cast<void*>(&v3_GetCommandLineW));
  }
  DWORD dummy = 0;
  VirtualProtect(slot, sizeof(void*), old_prot, &dummy);
}

DWORD WINAPI StartChain(LPVOID param) {
  const auto mode = reinterpret_cast<std::uintptr_t>(param);
  HMODULE self = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&StartChain), &self) ||
      !self) {
    return 0;
  }
  if (!v3::chain::initialize(self)) {
    SignalTasksReady();
    return 0;
  }
  if (mode != 0) return StartPerformance(param);
  SignalTasksReady();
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
  if (mode != 0) {
    EnsureTasksReadyEventCreated();
    InstallCmdLineIatHook(self, mode);
  }

  const auto entry = has_chain_candidate ? &StartChain : &StartPerformance;
  HANDLE thread = CreateThread(nullptr, 0, entry,
                               reinterpret_cast<LPVOID>(mode), 0, nullptr);
  if (thread) CloseHandle(thread);
  else SignalTasksReady();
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
