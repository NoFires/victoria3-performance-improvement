#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "build_id_parse.hpp"

struct BuildCheck {
    bool ok = false;
    const char* reason = "unknown";
    DWORD win32_error = 0;
    uint64_t expected_size = v3::diag::kExpectedExeSize;
    uint64_t actual_size = 0;
    bool has_hash = false;
    char actual_sha256[65]{};
    v3::diag::PeSummary pe{};
};

// The allocator option layout below is specific to this exact executable.
inline BuildCheck check_build(const wchar_t* path) {
    BuildCheck out{};
    const BYTE expected[] = {
        0xe7,0xfe,0x35,0x1a,0x14,0x28,0xa6,0xfc,0x40,0x2c,0x3c,0x33,0x69,0xe6,0x82,0x67,
        0x1a,0x34,0x83,0xc7,0x6c,0xeb,0xc1,0x96,0x9d,0xf5,0x0c,0x84,0xe8,0x05,0x6a,0x25
    };
    if (!path || !*path) {
        out.reason = "empty_exe_path";
        return out;
    }
    HANDLE file = CreateFileW(path, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        out.win32_error = GetLastError();
        out.reason = (out.win32_error == ERROR_FILE_NOT_FOUND ||
                      out.win32_error == ERROR_PATH_NOT_FOUND)
                         ? "exe_not_found"
                         : "open_failed";
        return out;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) {
        out.win32_error = GetLastError();
        out.reason = "size_query_failed";
        CloseHandle(file);
        return out;
    }
    out.actual_size = static_cast<uint64_t>(size.QuadPart);
    if (out.actual_size == 0) {
        out.reason = "empty_file";
        CloseHandle(file);
        return out;
    }
    const bool size_ok = (out.actual_size == v3::diag::kExpectedExeSize);
    constexpr uint64_t kMaxInspectBytes = 512ULL * 1024ULL * 1024ULL;
    if (out.actual_size > kMaxInspectBytes) {
        out.reason = "size_mismatch";
        CloseHandle(file);
        return out;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    const DWORD map_err = mapping ? 0u : GetLastError();
    CloseHandle(file);
    if (!mapping) {
        out.win32_error = map_err;
        out.reason = size_ok ? "file_mapping_failed" : "size_mismatch";
        return out;
    }
    auto data = static_cast<const BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    const DWORD view_err = data ? 0u : GetLastError();
    CloseHandle(mapping);
    if (!data) {
        out.win32_error = view_err;
        out.reason = size_ok ? "map_view_failed" : "size_mismatch";
        return out;
    }
    out.pe = v3::diag::parse_pe_summary(data, static_cast<size_t>(out.actual_size));
    BYTE hash[32]{};
    DWORD length = sizeof(hash);
    const BOOL hashed = CryptHashCertificate2(L"SHA256", 0, nullptr, data, size.LowPart, hash, &length);
    const DWORD hash_err = hashed ? 0u : GetLastError();
    UnmapViewOfFile(data);
    if (!hashed || length != sizeof(expected)) {
        out.win32_error = hash_err;
        out.reason = size_ok ? "hash_failed" : "size_mismatch";
        return out;
    }
    out.has_hash = true;
    v3::diag::bytes_to_hex(hash, sizeof(hash), out.actual_sha256);
    if (!size_ok) {
        out.reason = "size_mismatch";
        return out;
    }
    if (std::memcmp(expected, hash, sizeof(expected)) != 0) {
        out.reason = "sha256_mismatch";
        return out;
    }
    out.ok = true;
    out.reason = "ok";
    return out;
}

inline std::string format_build_check(const BuildCheck& c) {
    char buf[512]{};
    std::snprintf(buf, sizeof(buf),
                  "expected_size=%llu\n"
                  "actual_size=%llu\n"
                  "expected_sha256=%s\n"
                  "actual_sha256=%s\n"
                  "pe_valid=%d\n"
                  "pe_machine=0x%04x\n"
                  "pe_timestamp=0x%08lx\n"
                  "pe_image_size=0x%08lx\n"
                  "pe_checksum=0x%08lx\n",
                  static_cast<unsigned long long>(c.expected_size),
                  static_cast<unsigned long long>(c.actual_size),
                  v3::diag::kExpectedExeSha256,
                  c.has_hash ? c.actual_sha256 : "<unavailable>",
                  c.pe.valid ? 1 : 0,
                  static_cast<unsigned>(c.pe.machine),
                  static_cast<unsigned long>(c.pe.timestamp),
                  static_cast<unsigned long>(c.pe.image_size),
                  static_cast<unsigned long>(c.pe.checksum));
    return std::string(buf);
}

inline bool supported_build(const wchar_t* path) {
    return check_build(path).ok;
}
