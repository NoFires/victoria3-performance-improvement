#include "build_id_parse.hpp"
#ifdef _WIN32
#include "build_id.hpp"
#include "diag_log.hpp"
#include "../performance/diag/runtime_diag.hpp"
#include "../performance/diag/mp_gui_diag.hpp"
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
    for (int i = 0; i < 43; ++i) out[i] = 0;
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
    out[16] = 101; // trade_treaty_hits
    out[17] = 102; // trade_cap_hits
    out[18] = 201; // mc_states
    out[19] = 202; // mc_fallbacks
    out[20] = 203; // mc_moves
    out[21] = 204; // mc_ef070
    out[22] = 301; // gui_upd_skips
    out[23] = 302; // gui_upd_runs
    out[24] = 401; // cnpm_calls
    out[25] = 402; // cnpm_pops
    out[26] = 501; // mkt_10434d0_hits
    out[27] = 502; // mkt_10434d0_fb
    out[28] = 503; // mkt_c89450_hits
    out[29] = 504; // mkt_c89450_fb
    out[30] = 601; // sup_astar_hits
    out[31] = 602; // sup_astar_fb
    out[32] = 603; // sup_sr_hits
    out[33] = 604; // sup_sr_misses
    out[34] = 701; // pop_ig_hits
    out[35] = 702; // pop_ig_fb
    out[36] = 703; // pop_mov_hits
    out[37] = 704; // pop_mov_fb
    out[38] = 801; // qev_o1_hits
    out[39] = 802; // qev_owner_scans
    out[40] = 803; // qev_dda_memo
    out[41] = 804; // qev_1867_hits
    out[42] = 805; // qev_valid_flips
}

unsigned g_mock_diag_calls = 0;
BOOL g_last_diag_reset = FALSE;

size_t WINAPI mock_diag_summary(char* buf, size_t cap, BOOL reset_window) {
    ++g_mock_diag_calls;
    g_last_diag_reset = reset_window;
    if (!buf || cap == 0) return 0;
    const int n = std::snprintf(buf, cap,
                                "diag_section=mp_gui_diag\nday0_dur_ms=142\nreset_window=%d\n",
                                reset_window ? 1 : 0);
    if (n <= 0) return 0;
    const size_t used = static_cast<size_t>(n);
    if (used >= cap) return cap - 1;

    // Fill the daily and freeze tables plus all 16 maximum-length PDX rows.
    v3::mp_gui_diag::DiagState st{};
    st.init(1000, 1000, 12345);
    for (int i = 0; i <= 14; ++i)
        st.on_graphics_sample(1000 + i * 10000, 1000, true, true, 2, 2,
                              60257832 + 24 * i, false, false, true, 8000, 0);
    for (int i = 0; i < 16; ++i) {
        auto& row = st.logs[i];
        row.used = true;
        row.level = 3;
        row.line = 1000 + i;
        row.hit_count = 1;
        std::memset(row.file, 'f', sizeof(row.file) - 1);
        std::memset(row.msg, 'm', sizeof(row.msg) - 1);
    }
    return used + st.format_summary(buf + used, cap - used, reset_window, 160000, 1000, {});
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
        assert(is_v3perf_module_name("V3ModFramework.dll"));
        assert(is_v3perf_module_name("v3modframework.DLL", true));
        assert(is_v3perf_module_name("version.dll"));
        assert(!is_v3perf_module_name("version.dll", true));
        assert(is_v3perf_module_name("v3performanceloader.DLL", true));
        assert(is_v3perf_module_name("V3Performance.dll", true));
        for (auto id : {"v3_scheduler.dll", "v3_memory.dll", "v3_simulation.dll",
                        "v3_rendering.dll", "v3_diagnostics.dll"}) assert(is_v3perf_module_name(id));
        assert(!is_v3perf_module_name("v3_third_party.dll"));
        assert(!is_v3perf_module_name("victoria3.exe"));
        assert(!is_v3perf_module_name("d3d11.dll"));
        assert(!is_v3perf_module_name(nullptr));

        assert(std::strcmp(kPatchVersion, "v0.5.7") == 0);

        // Auto -taskthreads command-line helper checks
        {
            wchar_t cmd[128]{};
            assert(format_taskthreads_cmdline(L"\"C:\\Game\\victoria3.exe\" -noaudio", 12u, cmd, 128));
            assert(std::wcscmp(cmd, L"\"C:\\Game\\victoria3.exe\" -noaudio -taskthreads=12") == 0);
            assert(format_taskthreads_cmdline(L"\"C:\\foo-taskthreads\\victoria3.exe\"", 12u, cmd, 128));
            assert(std::wcscmp(cmd, L"\"C:\\foo-taskthreads\\victoria3.exe\" -taskthreads=12") == 0);
            assert(!format_taskthreads_cmdline(L"victoria3.exe -taskthreads=15", 12u, cmd, 128));
            assert(!format_taskthreads_cmdline(L"victoria3.exe -TaskThreads 14", 12u, cmd, 128));
            assert(!format_taskthreads_cmdline(L"victoria3.exe --taskthreads=10", 12u, cmd, 128));
            assert(!format_taskthreads_cmdline(L"victoria3.exe", 3u, cmd, 128));
            assert(!format_taskthreads_cmdline(L"victoria3.exe -noaudio", 12u, cmd, 20));
            assert(!format_taskthreads_cmdline(nullptr, 12u, cmd, 128));
            assert(!format_taskthreads_cmdline(L"victoria3.exe", 12u, nullptr, 128));
        }

        unsigned long long task[19]{};
        unsigned long long extra[43]{};
        task[0] = 1; task[3] = 99; task[4] = 256; task[15] = 7; task[17] = 8; task[18] = 9;
        extra[0] = 100; extra[1] = 25; extra[12] = 44; extra[13] = 2; extra[14] = 333; extra[15] = 555;
        extra[16] = 11; extra[17] = 12; extra[18] = 13; extra[19] = 14; extra[20] = 15; extra[21] = 16;
        extra[22] = 22; extra[23] = 23; extra[24] = 24; extra[25] = 25;
        extra[26] = 26; extra[27] = 27; extra[28] = 28; extra[29] = 29;
        extra[30] = 30; extra[31] = 31; extra[32] = 32; extra[33] = 33;
        extra[34] = 34; extra[35] = 35; extra[36] = 36; extra[37] = 37;
        extra[38] = 38; extra[39] = 39; extra[40] = 40; extra[41] = 41; extra[42] = 42;
        char buf[1024]{};
        const size_t n = format_runtime_counters(buf, sizeof(buf), task, extra);
        assert(n > 0 && n < sizeof(buf));
        assert(std::strstr(buf, "frames_paced=100") != nullptr);
        assert(std::strstr(buf, "astar_hits=44 astar_fallbacks=2") != nullptr);
        assert(std::strstr(buf, "direct_lookups=555") != nullptr);
        assert(std::strstr(buf, "pause_cap=256") != nullptr);
        assert(std::strstr(buf, "trade_treaty_hits=11 trade_cap_hits=12") != nullptr);
        assert(std::strstr(buf, "mc_states=13 mc_fallbacks=14 mc_moves=15 mc_ef070=16") != nullptr);
        assert(std::strstr(buf, "gui_upd_skips=22 gui_upd_runs=23") != nullptr);
        assert(std::strstr(buf, "cnpm_calls=24 cnpm_pops=25") != nullptr);
        assert(std::strstr(buf, "mkt_10434d0_hits=26 mkt_10434d0_fb=27 mkt_c89450_hits=28 mkt_c89450_fb=29") != nullptr);
        assert(std::strstr(buf, "sup_astar_hits=30 sup_astar_fb=31 sup_sr_hits=32 sup_sr_misses=33") != nullptr);
        assert(std::strstr(buf, "pop_ig_hits=34 pop_ig_fb=35 pop_mov_hits=36 pop_mov_fb=37") != nullptr);
        assert(std::strstr(buf, "qev_o1_hits=38 qev_owner_scans=39 qev_dda_memo=40 qev_1867_hits=41 qev_valid_flips=42") != nullptr);
    }

#ifdef _WIN32
    // 5. Windows BuildCheck, log rotation, and runtime diagnostics lifecycle
    {
        assert(module_basename_utf8(L"X:\\Users\\Test Alias\\bin\\victoria3.exe") == "victoria3.exe");
        assert(module_basename_utf8(L"//host/share/bin/V3Performance.dll") == "V3Performance.dll");
        assert(module_basename_utf8(L"version.dll") == "version.dll");
        assert(module_basename_utf8(nullptr).empty());

        wchar_t tmp[MAX_PATH]{};
        const DWORD n = GetTempPathW(MAX_PATH, tmp);
        assert(n > 0 && n < MAX_PATH);
        const auto dir = std::filesystem::path(tmp) / L"v3perf_build_id_test";
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);

        // A fixed drive letter can be a network share or an inaccessible volume.
        const BuildCheck missing = check_build((dir / L"victoria3.exe").c_str());
        assert(!missing.ok);
        assert(std::strcmp(missing.reason, "exe_not_found") == 0);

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

        // Verify runtime session + warning + periodic/alert snapshots + exit logging with DiagSummaryFn
        g_mock_diag_calls = 0;
        g_last_diag_reset = FALSE;
        SetEnvironmentVariableW(L"V3PERF_ACTIVATE_VIA", L"token");
        runtime::install(dir.wstring(), 12345ULL, &mock_task_stats, &mock_extra_stats, &mock_diag_summary);
        runtime::mark_tasks_ready();
        const int mem_vals[3] = {0, 10, 100};
        runtime::log_session_active(reinterpret_cast<void*>(0x140000000ULL), 8, true, mem_vals, dir.wstring());
        runtime::log_runtime_warning("astar_fallback_detected", "astar_hits=600\nastar_fallbacks=1\n");
        runtime::log_diag_snapshot("periodic_snapshot", FALSE);
        assert(g_mock_diag_calls == 1 && g_last_diag_reset == FALSE);
        runtime::log_diag_snapshot("diag_alert", TRUE);
        assert(g_mock_diag_calls == 2 && g_last_diag_reset == TRUE);
        runtime::log_session_exit();
        assert(g_mock_diag_calls == 3 && g_last_diag_reset == FALSE);
        runtime::uninstall();
        SetEnvironmentVariableW(L"V3PERF_ACTIVATE_VIA", nullptr);

        for (auto code : {EXCEPTION_STACK_OVERFLOW, EXCEPTION_ACCESS_VIOLATION}) {
            runtime::install(dir.wstring(), 12345ULL, &mock_task_stats, &mock_extra_stats, &mock_diag_summary);
            runtime::mark_tasks_ready();
            EXCEPTION_RECORD rec{};
            rec.ExceptionCode = code;
            EXCEPTION_POINTERS ep{&rec, nullptr};
            const auto calls = g_mock_diag_calls;
            void* frames[16]{};
            runtime::detail::log_crash_report("unit_test", &ep, frames, 16);
            assert(g_mock_diag_calls == calls + (code != EXCEPTION_STACK_OVERFLOW));
            runtime::uninstall();
        }

        std::ifstream ifs(dir / L"v3perf_error.log");
        std::stringstream ss;
        ss << ifs.rdbuf();
        const std::string text = ss.str();
        assert(text.find("(v0.5.7)") != std::string::npos);
        assert(text.find("reason=session_active") != std::string::npos);
        assert(text.find("activate_via=token") != std::string::npos);
        assert(text.find("mimalloc_opts=0,10,100") != std::string::npos);
        assert(text.find("reason=astar_fallback_detected") != std::string::npos);
        assert(text.find("reason=periodic_snapshot") != std::string::npos);
        assert(text.find("reason=diag_alert") != std::string::npos);
        assert(text.find("diag_section=mp_gui_diag") != std::string::npos);
        assert(text.find("reset_window=1") != std::string::npos);
        assert(text.find("reason=session_exit") != std::string::npos);
        const std::string tail = std::string(v3::mp_gui_diag::kLogMsgMax - 1, 'm') + "\n===";
        size_t pos = 0;
        for (int i = 0; i < 4; ++i) { // periodic, alert, exit and non-stack-overflow crash
            pos = text.find(tail, pos);
            assert(pos != std::string::npos);
            pos += tail.size();
        }
        assert(text.find("exception_code=0xc00000fd (STACK_OVERFLOW)") != std::string::npos);
        assert(text.find("direct_lookups=99999") != std::string::npos);
        assert(text.find("gui_upd_skips=301 gui_upd_runs=302") != std::string::npos);
        assert(text.find("qev_o1_hits=801 qev_owner_scans=802 qev_dda_memo=803 qev_1867_hits=804 qev_valid_flips=805") != std::string::npos);

        std::filesystem::remove_all(dir, ec);
    }
#endif

    std::puts("PASS build_id diagnostics, PE parser, exception filter helpers, and runtime log");
    return 0;
}
