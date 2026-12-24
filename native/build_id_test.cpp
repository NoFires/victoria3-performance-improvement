#include "build_id_parse.hpp"
#ifdef _WIN32
#include "build_id.hpp"
#include "diag_log.hpp"
#include <filesystem>
#endif

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

int main() {
    using namespace v3::diag;

    // 1. Hex conversion
    {
        const uint8_t sample[4] = {0x00, 0xab, 0x5c, 0xff};
        char hex[9]{};
        bytes_to_hex(sample, sizeof(sample), hex);
        assert(std::strcmp(hex, "00ab5cff") == 0);
    }

    // 2. PE summary parsing (valid PE32+ and malformed inputs)
    {
        assert(!parse_pe_summary(nullptr, 0).valid);
        std::vector<uint8_t> small(32, 0);
        assert(!parse_pe_summary(small.data(), small.size()).valid);

        std::vector<uint8_t> pe(0x200, 0);
        pe[0] = 'M';
        pe[1] = 'Z';
        const uint32_t pe_off = 0x80;
        std::memcpy(pe.data() + 0x3c, &pe_off, sizeof(pe_off));
        pe[pe_off] = 'P';
        pe[pe_off + 1] = 'E';
        const uint16_t machine = 0x8664;
        const uint32_t ts = 0x6789abcd;
        const uint16_t opt_size = 0xf0;
        const uint16_t magic = 0x20b;
        const uint32_t img_size = 0x06500000;
        const uint32_t csum = 0x11223344;
        std::memcpy(pe.data() + pe_off + 4 + 0, &machine, sizeof(machine));
        std::memcpy(pe.data() + pe_off + 4 + 4, &ts, sizeof(ts));
        std::memcpy(pe.data() + pe_off + 4 + 16, &opt_size, sizeof(opt_size));
        std::memcpy(pe.data() + pe_off + 24 + 0, &magic, sizeof(magic));
        std::memcpy(pe.data() + pe_off + 24 + 56, &img_size, sizeof(img_size));
        std::memcpy(pe.data() + pe_off + 24 + 64, &csum, sizeof(csum));

        const PeSummary s = parse_pe_summary(pe.data(), pe.size());
        assert(s.valid);
        assert(s.machine == machine);
        assert(s.timestamp == ts);
        assert(s.image_size == img_size);
        assert(s.checksum == csum);

        // Bad PE offset past EOF must not crash
        const uint32_t bad_off = 0xfffffff0u;
        std::memcpy(pe.data() + 0x3c, &bad_off, sizeof(bad_off));
        assert(!parse_pe_summary(pe.data(), pe.size()).valid);
    }

    // 3. launcher-settings.json field extraction
    {
        const std::string sample =
            "{\n"
            "  \"gameId\": \"victoria3\",\n"
            "  \"version\": \"1.15.3 (a1b2)\",\n"
            "  \"rawVersion\": \"1.15.3\",\n"
            "  \"distPlatform\": \"steam\"\n"
            "}\n";
        assert(extract_json_string(sample, "version") == "1.15.3 (a1b2)");
        assert(extract_json_string(sample, "rawVersion") == "1.15.3");
        assert(extract_json_string(sample, "distPlatform") == "steam");
        assert(extract_json_string(sample, "missing").empty());
    }

#ifdef _WIN32
    // 4. Windows BuildCheck failure diagnostics and error log write
    {
        const BuildCheck missing = check_build(L"Z:\\nonexistent_v3perf_dir\\victoria3.exe");
        assert(!missing.ok);
        assert(std::strcmp(missing.reason, "exe_not_found") == 0);

        wchar_t tmp[MAX_PATH]{};
        const DWORD n = GetTempPathW(MAX_PATH, tmp);
        assert(n > 0 && n < MAX_PATH);
        const auto dir = std::filesystem::path(tmp) / L"v3perf_build_id_test";
        std::filesystem::create_directories(dir);

        const auto empty_exe = dir / L"empty.exe";
        {
            HANDLE f = CreateFileW(empty_exe.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            assert(f != INVALID_HANDLE_VALUE);
            CloseHandle(f);
        }
        const BuildCheck empty_res = check_build(empty_exe.c_str());
        assert(!empty_res.ok && std::strcmp(empty_res.reason, "empty_file") == 0);

        const auto dummy_exe = dir / L"dummy.exe";
        {
            HANDLE f = CreateFileW(dummy_exe.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            assert(f != INVALID_HANDLE_VALUE);
            const char bytes[] = "not-a-real-victoria3-exe";
            DWORD written = 0;
            assert(WriteFile(f, bytes, sizeof(bytes) - 1, &written, nullptr));
            // Verify check_build can inspect while another handle holds write access.
            const BuildCheck locked_res = check_build(dummy_exe.c_str());
            assert(!locked_res.ok);
            assert(std::strcmp(locked_res.reason, "size_mismatch") == 0);
            assert(locked_res.actual_size == sizeof(bytes) - 1);
            assert(locked_res.has_hash);
            assert(std::strlen(locked_res.actual_sha256) == 64);
            CloseHandle(f);
        }

        const std::wstring log_path = append_error_log(dir.wstring(), "unit_test", "size_mismatch",
                                                       0, format_build_check(empty_res));
        assert(!log_path.empty());
        assert(std::filesystem::exists(log_path));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
#endif

    std::puts("PASS build_id diagnostics, PE parser, JSON extractor, and error log");
    return 0;
}
