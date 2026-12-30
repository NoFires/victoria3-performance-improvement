#include "font_map_ro.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace v3::font_map_ro;

namespace {

std::wstring make_temp_file_path(const wchar_t* tag) {
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetTempPathW(MAX_PATH, dir);
    assert(n > 0 && n < MAX_PATH);
    wchar_t name[MAX_PATH]{};
    std::swprintf(name, MAX_PATH, L"%sv3_font_map_test_%lu_%ls.bin",
                  dir, static_cast<unsigned long>(GetCurrentProcessId()), tag);
    return name;
}

void write_bytes(const std::wstring& path, const std::vector<std::uint8_t>& data) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(f != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    assert(WriteFile(f, data.data(), static_cast<DWORD>(data.size()), &written, nullptr));
    assert(written == static_cast<DWORD>(data.size()));
    CloseHandle(f);
}

void test_map_write_deny_and_unmap() {
    const std::wstring path = make_temp_file_path(L"main");
    std::vector<std::uint8_t> payload(65536);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::uint8_t>((i * 131u + 17u) & 0xffu);
    }
    write_bytes(path, payload);

    FontMapTable table{};
    DWORD err = 0;

    // Size mismatch / invalid sizes must fail cleanly without leaking handle/mapping.
    assert(map_file_ro_into_table(path.c_str(), 0, table, &err) == nullptr);
    assert(map_file_ro_into_table(path.c_str(), -5, table, &err) == nullptr);
    assert(map_file_ro_into_table(path.c_str(), static_cast<std::int64_t>(INT32_MAX) + 1, table, &err) == nullptr);
    assert(map_file_ro_into_table(path.c_str(), static_cast<std::int64_t>(payload.size()) + 1, table, &err) == nullptr);
    assert(table.live_count() == 0u);

    // Valid read-only mapping.
    void* view = map_file_ro_into_table(path.c_str(), static_cast<std::int64_t>(payload.size()), table, &err);
    assert(view != nullptr && table.live_count() == 1u);
    assert(std::memcmp(view, payload.data(), payload.size()) == 0);

    // Concurrent reader is allowed, concurrent writer MUST be rejected by NT kernel.
    HANDLE reader = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(reader != INVALID_HANDLE_VALUE);
    CloseHandle(reader);

    HANDLE writer = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(writer == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION);

    // Unknown pointer must return false so allocator delegates to native free.
    int dummy = 0;
    assert(!table.unmap(&dummy));
    assert(!table.unmap(nullptr));
    assert(table.live_count() == 1u);

    // Unmapping releases both view and write-deny handle.
    assert(table.unmap(view));
    assert(!table.unmap(view));
    assert(table.live_count() == 0u);

    // File must be writable and deletable immediately after unmap.
    assert(DeleteFileW(path.c_str()));
}

void test_sharing_violation_fallback() {
    const std::wstring path = make_temp_file_path(L"busy");
    std::vector<std::uint8_t> payload(4096, 0x5au);
    write_bytes(path, payload);

    HANDLE writer = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(writer != INVALID_HANDLE_VALUE);

    FontMapTable table{};
    DWORD err = 0;
    assert(map_file_ro_into_table(path.c_str(), static_cast<std::int64_t>(payload.size()), table, &err) == nullptr);
    assert(err == ERROR_SHARING_VIOLATION);
    assert(table.live_count() == 0u);

    CloseHandle(writer);
    assert(DeleteFileW(path.c_str()));
}

void test_table_full_fallback() {
    const std::wstring path = make_temp_file_path(L"full");
    std::vector<std::uint8_t> payload(4096, 0x33u);
    write_bytes(path, payload);

    FontMapTable table{};
    std::vector<void*> views;
    views.reserve(kMaxMappedFonts);
    for (std::size_t i = 0; i < kMaxMappedFonts; ++i) {
        void* v = map_file_ro_into_table(path.c_str(), static_cast<std::int64_t>(payload.size()), table);
        assert(v != nullptr);
        views.push_back(v);
    }
    assert(table.live_count() == kMaxMappedFonts);
    assert(map_file_ro_into_table(path.c_str(), static_cast<std::int64_t>(payload.size()), table) == nullptr);
    for (void* v : views) assert(table.unmap(v));
    assert(table.live_count() == 0u);
    assert(DeleteFileW(path.c_str()));
}

void test_flags_and_string_decode() {
    assert(has_debug_mode_flag(L"\"C:\\Some Dir\\victoria3.exe\" -debug_mode"));
    assert(has_debug_mode_flag(L"victoria3.exe -DEBUG_MODE=1 -handsoff"));
    assert(!has_debug_mode_flag(L"\"C:\\-debug_mode\\victoria3.exe\" -handsoff"));
    assert(!has_debug_mode_flag(L"victoria3.exe -debug_mode_extra"));
    assert(!has_debug_mode_flag(nullptr));

    wchar_t wbuf[128]{};
    MsvcString sso{};
    const char* short_path = "font.ttf";
    std::memcpy(sso.storage.inline_buf, short_path, 8);
    sso.len = 8;
    sso.cap = 15;
    assert(decode_msvc_utf8_path(sso, wbuf, 128) && std::wcscmp(wbuf, L"font.ttf") == 0);

    const char* long_path = "fonts/NotoSansCJK-Regular.otf";
    MsvcString heap{};
    heap.storage.heap_ptr = long_path;
    heap.len = std::strlen(long_path);
    heap.cap = 63;
    assert(decode_msvc_utf8_path(heap, wbuf, 128));
    assert(std::wcscmp(wbuf, L"fonts/NotoSansCJK-Regular.otf") == 0);

    // Embedded NUL & invalid UTF-8 rejected.
    sso.storage.inline_buf[3] = '\0';
    assert(!decode_msvc_utf8_path(sso, wbuf, 128));
    const char bad_utf8[] = {'a', static_cast<char>(0xff), 'b'};
    MsvcString bad{};
    std::memcpy(bad.storage.inline_buf, bad_utf8, sizeof(bad_utf8));
    bad.len = sizeof(bad_utf8);
    bad.cap = 15;
    assert(!decode_msvc_utf8_path(bad, wbuf, 128));

    assert(prepare(nullptr, true));
    char summary[256]{};
    assert(format_summary(summary, sizeof(summary)) > 0u);
}

}  // namespace

int main() {
    test_map_write_deny_and_unmap();
    test_sharing_violation_fallback();
    test_table_full_fallback();
    test_flags_and_string_decode();
    std::puts("font_map_ro_test: map/write-deny/unmap, sharing fallback, table cap, flags, utf8 OK");
    return 0;
}
