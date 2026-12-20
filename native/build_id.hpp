#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <cstring>

// The allocator option layout below is specific to this exact executable.
inline bool supported_build(const wchar_t* path) {
    const BYTE expected[] = {
        0xe7,0xfe,0x35,0x1a,0x14,0x28,0xa6,0xfc,0x40,0x2c,0x3c,0x33,0x69,0xe6,0x82,0x67,
        0x1a,0x34,0x83,0xc7,0x6c,0xeb,0xc1,0x96,0x9d,0xf5,0x0c,0x84,0xe8,0x05,0x6a,0x25
    };
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    HANDLE mapping = GetFileSizeEx(file, &size) && size.QuadPart == 100431480
        ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
    CloseHandle(file);
    if (!mapping) return false;
    auto data = static_cast<const BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    CloseHandle(mapping);
    if (!data) return false;
    BYTE hash[32];
    DWORD length = sizeof(hash);
    bool valid = CryptHashCertificate2(L"SHA256", 0, nullptr, data, size.LowPart, hash, &length)
                 && length == sizeof(expected) && !std::memcmp(expected, hash, length);
    UnmapViewOfFile(data);
    return valid;
}
