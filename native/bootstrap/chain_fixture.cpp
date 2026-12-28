// Inert partner for tests/chain.py. Only two of the 17 APIs are present.
#include <windows.h>

static decltype(&VerLanguageNameW) entry_query;

extern "C" __declspec(dllexport) DWORD WINAPI VerLanguageNameW(DWORD lang, LPWSTR text, DWORD capacity) {
    if (lang == 0x040c) return entry_query(0x0409, text, capacity);
    if (capacity < 2) return 0;
#ifdef FIXTURE_TWO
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
    // A query while the partner is initializing must still use the system API.
    wchar_t path[MAX_PATH]{}, text[128]{};
    DWORD n = GetFullPathNameW(L"version.dll", MAX_PATH, path, nullptr);
    HMODULE entry = n && n < MAX_PATH ? GetModuleHandleW(path) : nullptr;
    if (!entry) return FALSE;
    entry_query = reinterpret_cast<decltype(entry_query)>(
        GetProcAddress(entry, "VerLanguageNameW"));
    return entry_query && entry_query(0x0409, text, 128) > 1;
}
