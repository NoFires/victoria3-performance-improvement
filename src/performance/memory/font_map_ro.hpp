#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::font_map_ro {

inline constexpr std::size_t kMaxMappedFonts = 256u;
inline constexpr std::size_t kMaxPathUtf8 = 4096u;
inline constexpr std::size_t kMaxPathWide = 1024u;

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
inline constexpr std::uintptr_t kRvaFontLoad = 0x3ab0880u;
inline constexpr std::uintptr_t kRvaFontAllocHook = 0x3ab0cd8u;
inline constexpr std::uintptr_t kRvaFontAllocDone = 0x3ab0d02u;
inline constexpr std::uintptr_t kRvaFontDtor = 0x6b77b0u;
inline constexpr std::uintptr_t kRvaDefaultAlloc = 0x5439dc0u;

struct PodArrayU8 {
    void* data;
    std::int32_t capacity;
    std::int32_t size;
    void* allocator;
};
static_assert(sizeof(PodArrayU8) == 24);

struct MsvcString {
    union {
        char inline_buf[16];
        const char* heap_ptr;
    } storage;
    std::size_t len;
    std::size_t cap;
};
static_assert(sizeof(MsvcString) == 32);

struct Counters {
    std::uint64_t mapped = 0;
    std::uint64_t unmapped = 0;
    std::uint64_t fallbacks = 0;
    std::uint64_t sharing_denied = 0;
    std::uint64_t mapped_bytes = 0;
    std::uint64_t delegate_frees = 0;
};

// Pure command-line check: true iff standalone `-debug_mode` (or `-debug_mode=...`) appears.
inline bool has_debug_mode_flag(const wchar_t* cmdline) noexcept {
    if (!cmdline) return false;
    const wchar_t* p = cmdline;
    bool in_quotes = false;
    while (*p != L'\0') {
        while (*p == L' ' || *p == L'\t') ++p;
        if (*p == L'\0') break;
        const wchar_t* start = p;
        bool starts_quoted = (*p == L'"');
        while (*p != L'\0' && (in_quotes || (*p != L' ' && *p != L'\t'))) {
            if (*p == L'"') in_quotes = !in_quotes;
            ++p;
        }
        const std::size_t n = static_cast<std::size_t>(p - start);
        if (!starts_quoted) {
            constexpr wchar_t kFlag[] = L"-debug_mode";
            constexpr std::size_t kFlagLen = (sizeof(kFlag) / sizeof(wchar_t)) - 1u;
            if (n >= kFlagLen) {
                bool eq = true;
                for (std::size_t i = 0; i < kFlagLen; ++i) {
                    wchar_t c = start[i];
                    if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
                    if (c != kFlag[i]) {
                        eq = false;
                        break;
                    }
                }
                if (eq && (n == kFlagLen || start[kFlagLen] == L'=')) return true;
            }
        }
    }
    return false;
}

// Leaf-locked fixed-size table tracking live read-only mapped font views and their write-deny handles.
struct FontMapTable {
    struct Entry {
        void* view = nullptr;
        HANDLE file = INVALID_HANDLE_VALUE;
        std::uint64_t bytes = 0;
    };

    SRWLOCK lock = SRWLOCK_INIT;
    std::array<Entry, kMaxMappedFonts> entries{};

    bool insert(void* view, HANDLE file, std::uint64_t bytes) noexcept {
        if (!view || file == INVALID_HANDLE_VALUE) return false;
        AcquireSRWLockExclusive(&lock);
        bool stored = false;
        for (Entry& e : entries) {
            if (!e.view) {
                e.view = view;
                e.file = file;
                e.bytes = bytes;
                stored = true;
                break;
            }
        }
        ReleaseSRWLockExclusive(&lock);
        return stored;
    }

    // Removes entry under leaf lock; unmaps view and closes file handle strictly outside lock.
    bool unmap(void* ptr) noexcept {
        if (!ptr) return false;
        HANDLE file = INVALID_HANDLE_VALUE;
        AcquireSRWLockExclusive(&lock);
        for (Entry& e : entries) {
            if (e.view == ptr) {
                file = e.file;
                e.view = nullptr;
                e.file = INVALID_HANDLE_VALUE;
                e.bytes = 0;
                break;
            }
        }
        ReleaseSRWLockExclusive(&lock);
        if (file == INVALID_HANDLE_VALUE) return false;
        UnmapViewOfFile(ptr);
        CloseHandle(file);
        return true;
    }

    std::size_t live_count() noexcept {
        std::size_t n = 0;
        AcquireSRWLockShared(&lock);
        for (const Entry& e : entries) {
            if (e.view) ++n;
        }
        ReleaseSRWLockShared(&lock);
        return n;
    }
};

// Pure helper shared by font_map_ro.cpp and font_map_ro_test.cpp.
// Opens `wpath` with FILE_SHARE_READ (denying concurrent writes), checks exact size,
// maps PAGE_READONLY / FILE_MAP_READ, and records the handle in `table`.
inline void* map_file_ro_into_table(const wchar_t* wpath,
                                    std::int64_t expected_size,
                                    FontMapTable& table,
                                    DWORD* out_err = nullptr) noexcept {
    if (out_err) *out_err = 0;
    if (!wpath || wpath[0] == L'\0' || expected_size <= 0 || expected_size > INT32_MAX) {
        return nullptr;
    }
    HANDLE hFile = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (out_err) *out_err = GetLastError();
        return nullptr;
    }
    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(hFile, &fsz) || fsz.QuadPart != expected_size) {
        if (out_err) *out_err = GetLastError();
        CloseHandle(hFile);
        return nullptr;
    }
    HANDLE hMap = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0u, 0u, nullptr);
    if (!hMap) {
        if (out_err) *out_err = GetLastError();
        CloseHandle(hFile);
        return nullptr;
    }
    void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0u, 0u, 0u);
    const DWORD map_err = view ? 0u : GetLastError();
    CloseHandle(hMap);
    if (!view) {
        if (out_err) *out_err = map_err;
        CloseHandle(hFile);
        return nullptr;
    }
    if (!table.insert(view, hFile, static_cast<std::uint64_t>(expected_size))) {
        UnmapViewOfFile(view);
        CloseHandle(hFile);
        return nullptr;
    }
    return view;
}

inline bool decode_msvc_utf8_path(const MsvcString& s, wchar_t* out, std::size_t out_cap) noexcept {
    if (!out || out_cap < 2u || s.len == 0u || s.len >= kMaxPathUtf8 || s.cap < s.len) {
        return false;
    }
    const char* src = (s.cap > 15u) ? s.storage.heap_ptr : s.storage.inline_buf;
    if (!src || std::memchr(src, '\0', s.len) != nullptr) return false;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                      src, static_cast<int>(s.len),
                                      out, static_cast<int>(out_cap - 1u));
    if (n <= 0 || static_cast<std::size_t>(n) >= out_cap) return false;
    out[n] = L'\0';
    return true;
}

// Runtime hook lifecycle (implemented in font_map_ro.cpp).
bool prepare(unsigned char* base, bool enabled) noexcept;
Counters stats() noexcept;
std::size_t format_summary(char* buf, std::size_t cap) noexcept;

}  // namespace v3::font_map_ro
