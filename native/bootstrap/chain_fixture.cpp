// Inert partner fixtures for tests/chain.py.
// Build variants:
//   default:               exports 2 of 17 version APIs returning '!'
//   -DV3_PARTNER_ID=2:     exports 2 of 17 version APIs returning '?'
//   -DV3_NO_VERSION_EXPORTS: exports no version APIs (DllMain sets sentinel env var)
#include <windows.h>

#ifdef V3_NO_VERSION_EXPORTS
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    wchar_t reject[2]{};
    if (GetEnvironmentVariableW(L"V3_CHAIN_TEST_REFUSE", reject, 2)) return FALSE;
    SetEnvironmentVariableW(L"V3_CHAIN_NO_EXPORTS_RAN", L"1");
    return TRUE;
}
#else
static decltype(&VerLanguageNameW) entry_query;

extern "C" __declspec(dllexport) DWORD WINAPI VerLanguageNameW(DWORD lang, LPWSTR text, DWORD capacity) {
    if (lang == 0x040c) return entry_query(0x0409, text, capacity);
    if (capacity < 2) return 0;
#if defined(V3_PARTNER_ID) && V3_PARTNER_ID == 2
    text[0] = L'?';
#elif defined(FIXTURE_TWO)
    text[0] = L'?';
#else
    text[0] = L'!';
#endif
    text[1] = 0;
    return 1;
}

extern "C" __declspec(dllexport) DWORD WINAPI GetFileVersionInfoSizeW(LPCWSTR, LPDWORD) {
    SetLastError(ERROR_CANCELLED);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    wchar_t reject[2]{};
    if (GetEnvironmentVariableW(L"V3_CHAIN_TEST_REFUSE", reject, 2)) return FALSE;
    // A query while the partner is initializing must hit pre-resolved System32 APIs.
    wchar_t path[MAX_PATH]{}, text[128]{};
    DWORD n = GetFullPathNameW(L"version.dll", MAX_PATH, path, nullptr);
    HMODULE entry = n && n < MAX_PATH ? GetModuleHandleW(path) : nullptr;
    if (!entry) return FALSE;
    entry_query = reinterpret_cast<decltype(entry_query)>(
        reinterpret_cast<void*>(GetProcAddress(entry, "VerLanguageNameW")));
    return entry_query && entry_query(0x0409, text, 128) > 1;
}
#endif
