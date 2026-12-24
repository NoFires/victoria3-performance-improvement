#include "build_id_parse.hpp"
#ifdef _WIN32
#include "build_id.hpp"
#include "diag_log.hpp"
#include "runtime_diag.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>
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

#ifdef _WIN32
namespace {
void WINAPI mock_task_stats(unsigned long long* out) {
    for (int i = 0; i < 19; ++i) out[i] = 0;
    out[0] = 2;
    out[3] = 500;
    out[4] = 128;
    out[15] = 42;
    out[17] = 18;
    out[18] = 9;
}

void WINAPI mock_extra_stats(unsigned long long* out) {
    for (int i = 0; i < 16; ++i) out[i] = 0;
    out[0] = 1200;
    out[1] = 300;
    out[2] = 250;
    out[3] = 40000;
    out[4] = 7;
    out[5] = 9000;
    out[6] = 41000;
    out[7] = 55;
    out[8] = 12;
    out[9] = 3;
    out[10] = 15;
    out[11] = 4;
    out[12] = 600;
    out[13] = 1;
    out[14] = 12345;
    out[15] = 99999;
}
} // namespace
#endif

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

    // 4. Fatal exception classification, module ownership, and counter summary formatting
    {
        assert(is_fatal_exception_code(0xC0000005u));
        assert(is_fatal_exception_code(0xC000001Du));
        assert(is_fatal_exception_code(0xC00000FDu));
        assert(is_fatal_exception_code(0xC0000409u));
        // Must ignore non-fatal C++ / debug exceptions
        assert(!is_fatal_exception_code(0xE06D7363u));
        assert(!is_fatal_exception_code(0x40010006u));
        assert(!is_fatal_exception_code(0x406D1388u));
        assert(std::strcmp(exception_code_name(0xC0000005u), "ACCESS_VIOLATION") == 0);
        assert(std::strcmp(exception_code_name(0x12345678u), "OTHER") == 0);

        assert(is_v3perf_module_name("V3TaskQueue.dll"));
        assert(is_v3perf_module_name("v3performance.DLL"));
        assert(is_v3perf_module_name("version.dll"));
        assert(!is_v3perf_module_name("victoria3.exe"));
        assert(!is_v3perf_module_name("d3d11.dll"));
        assert(!is_v3perf_module_name(nullptr));

        unsigned long long task[19]{};
        unsigned long long extra[16]{};
        task[0] = 1; task[3] = 99; task[4] = 256; task[15] = 7; task[17] = 8; task[18] = 9;
        extra[0] = 100; extra[1] = 25; extra[12] = 44; extra[13] = 2; extra[14] = 333; extra[15] = 555;
        char buf[512]{};
        const size_t n = format_runtime_counters(buf, sizeof(buf), task, extra);
        assert(n > 0 && n < sizeof(buf));
        assert(std::strstr(buf, "frames_paced=100") != nullptr);
        assert(std::strstr(buf, "astar_hits=44 astar_fallbacks=2") != nullptr);
        assert(std::strstr(buf, "direct_lookups=555") != nullptr);
        assert(std::strstr(buf, "pause_cap=256") != nullptr);
    }

#ifdef _WIN32
    // 5. Windows BuildCheck, log rotation, and runtime diagnostics lifecycle
    {
        const BuildCheck missing = check_build(L"Z:\\nonexistent_v3perf_dir\\victoria3.exe");
        assert(!missing.ok);
        assert(std::strcmp(missing.reason, "exe_not_found") == 0);

        wchar_t tmp[MAX_PATH]{};
        const DWORD n = GetTempPathW(MAX_PATH, tmp);
        assert(n > 0 && n < MAX_PATH);
        const auto dir = std::filesystem::path(tmp) / L"v3perf_build_id_test";
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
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

        // Verify log rotation when file exceeds threshold
        rotate_log_if_large(log_path, 16);
        assert(!std::filesystem::exists(log_path));
        assert(std::filesystem::exists(dir / L"v3perf_error.prev.log"));

        // Verify runtime session + warning + exit logging
        runtime::install(dir.wstring(), 12345ULL, &mock_task_stats, &mock_extra_stats);
        runtime::mark_tasks_ready();
        const int mem_vals[3] = {0, 10, 100};
        runtime::log_session_active(reinterpret_cast<void*>(0x140000000ULL), 8, true, mem_vals, dir.wstring());
        runtime::log_runtime_warning("astar_fallback_detected", "astar_hits=600\nastar_fallbacks=1\n");
        runtime::log_session_exit();
        runtime::uninstall();

        std::ifstream ifs(dir / L"v3perf_error.log");
        std::stringstream ss;
        ss << ifs.rdbuf();
        const std::string text = ss.str();
        assert(text.find("reason=session_active") != std::string::npos);
        assert(text.find("mimalloc_opts=0,10,100") != std::string::npos);
        assert(text.find("reason=astar_fallback_detected") != std::string::npos);
        assert(text.find("reason=session_exit") != std::string::npos);
        assert(text.find("direct_lookups=99999") != std::string::npos);

        std::filesystem::remove_all(dir, ec);
    }
#endif

    std::puts("PASS build_id diagnostics, PE parser, exception filter helpers, and runtime log");
    return 0;
}
