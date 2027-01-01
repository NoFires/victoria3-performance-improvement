// Offline unit tests for Play.exe CLI parsing, path resolution, and .launch_armed token logic.
#include "play_env.hpp"
#include "../shared/plugin_switch.hpp"
#include "../performance/memory/options.hpp"
#include "updater.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace v3::play_launch;

int main() {
    // 1. CLI parsing: default (Steam), --steam/-steam, --direct/--quick, --launcher/--dowser.
    {
        const auto p0 = parse_launch_args(L"");
        assert(p0.mode == LaunchMode::Steam && p0.passthrough_args.empty());
        assert(!needs_argument_fallback(p0, false));

        const auto p1 = parse_launch_args(L"   \t  ");
        assert(p1.mode == LaunchMode::Steam && p1.passthrough_args.empty());

        const auto p2 = parse_launch_args(L"-debug_mode -continuelastsave");
        assert(p2.mode == LaunchMode::Launcher);
        assert(p2.passthrough_args == L"-debug_mode -continuelastsave");
        assert(!needs_argument_fallback(p2, true) && needs_argument_fallback(p2, false));

        const auto p3 = parse_launch_args(L"--direct -continuelastsave -debug_mode");
        assert(p3.mode == LaunchMode::Direct);
        assert(p3.passthrough_args == L"-continuelastsave -debug_mode");
        assert(!needs_argument_fallback(p3, false));

        const auto p4 = parse_launch_args(L"-debug_mode --QUICK \"-userdir=D:\\My Games\\V3\"");
        assert(p4.mode == LaunchMode::Direct);
        assert(p4.passthrough_args == L"-debug_mode \"-userdir=D:\\My Games\\V3\"");

        const auto p5 = parse_launch_args(L"-direct");
        assert(p5.mode == LaunchMode::Direct && p5.passthrough_args.empty());

        const auto p6 = parse_launch_args(L"-quick -log");
        assert(p6.mode == LaunchMode::Direct && p6.passthrough_args == L"-log");

        const auto p7 = parse_launch_args(L"--steam");
        assert(p7.mode == LaunchMode::Steam && p7.passthrough_args.empty());

        const auto p8 = parse_launch_args(L"-STEAM -extra");
        assert(p8.mode == LaunchMode::Steam && p8.passthrough_args == L"-extra");
        assert(needs_argument_fallback(p8, true) && needs_argument_fallback(p8, false));
        const auto steam_last = parse_launch_args(L"-extra --launcher --steam");
        assert(steam_last.mode == LaunchMode::Steam && steam_last.passthrough_args == L"-extra");
        const auto launcher_last = parse_launch_args(L"--steam -extra --launcher");
        assert(launcher_last.mode == LaunchMode::Launcher && launcher_last.passthrough_args == L"-extra");

        const auto p8b = parse_launch_args(L"--launcher -debug_mode");
        assert(p8b.mode == LaunchMode::Launcher && p8b.passthrough_args == L"-debug_mode");

        const auto p8c = parse_launch_args(L"-LAUNCHER");
        assert(p8c.mode == LaunchMode::Launcher && p8c.passthrough_args.empty());
        assert(!needs_argument_fallback(p8c, false));

        const auto p8d = parse_launch_args(L"--dowser -extra");
        assert(p8d.mode == LaunchMode::Launcher && p8d.passthrough_args == L"-extra");

        const auto p8e = parse_launch_args(L"-DOWSER");
        assert(p8e.mode == LaunchMode::Launcher && p8e.passthrough_args.empty());

        // Quoted flag tokens MUST NOT be consumed as Play.exe flags.
        const auto p9 = parse_launch_args(L"\"--direct\" \"-mod=foo --launcher bar\"");
        assert(p9.mode == LaunchMode::Launcher);
        assert(p9.passthrough_args == L"\"--direct\" \"-mod=foo --launcher bar\"");

        // Trailing escaped backslash before closing quote preserves quote boundary.
        const auto p10 = parse_launch_args(L"\"C:\\Games\\V3\\\\\" --direct -nolauncher");
        assert(p10.mode == LaunchMode::Direct);
        assert(p10.passthrough_args == L"\"C:\\Games\\V3\\\\\" -nolauncher");
    }

    // 2. Path resolution and command-line building.
    {
        const auto paths = resolve_launch_paths(
            std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries\\V3Performance\\Play.exe"));
        assert(paths.play_dir == std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries\\V3Performance"));
        assert(paths.bin_dir == std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries"));
        assert(paths.game_root == std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3"));
        assert(paths.victoria3_exe == std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries\\victoria3.exe"));
        assert(paths.version_dll == std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries\\version.dll"));
        assert(paths.dowser_dir == std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\launcher"));
        assert(paths.dowser_exe == std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\launcher\\dowser.exe"));
        assert(paths.armed_token == std::filesystem::path(L"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries\\V3Performance\\.launch_armed"));

        assert(build_process_cmdline(paths.victoria3_exe, L"") ==
               L"\"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\binaries\\victoria3.exe\"");
        assert(build_process_cmdline(paths.dowser_exe, L"-debug_mode") ==
               L"\"D:\\SteamLibrary\\steamapps\\common\\Victoria 3\\launcher\\dowser.exe\" -debug_mode");

        assert(is_victoria3_basename(L"victoria3.exe"));
        assert(is_victoria3_basename(L"VICTORIA3.EXE"));
        assert(!is_victoria3_basename(L"dowser.exe"));
        assert(!is_victoria3_basename(L"crashreporter.exe"));
    }

    // 3. FILETIME -> Unix seconds conversion & .launch_armed serialize/parse/expiry/future-skew.
    {
        assert(filetime_to_unix_sec(0ULL) == 0);
        assert(filetime_to_unix_sec(116444736000000000ULL) == 0);
        assert(filetime_to_unix_sec(116444736000000000ULL + 1700000000ULL * 10000000ULL) == 1700000000LL);

        assert(serialize_armed_token(0).empty());
        assert(serialize_armed_token(-10).empty());

        const std::int64_t t0 = 1766700000LL;
        const std::string tok = serialize_armed_token(t0);
        assert(tok == "v3perf_armed=1\nutc_sec=1766700000\n");

        std::int64_t parsed_sec = 0;
        assert(parse_armed_token(tok, parsed_sec) && parsed_sec == t0);
        assert(parse_armed_token("v3perf_armed=1\r\nutc_sec=1766700000\r\n", parsed_sec) &&
               parsed_sec == t0);

        // Corrupt / malformed token rejection.
        assert(!parse_armed_token("", parsed_sec));
        assert(!parse_armed_token("v3perf_armed=0\nutc_sec=1766700000\n", parsed_sec));
        assert(!parse_armed_token("v3perf_armed=1\nutc_sec=0\n", parsed_sec));
        assert(!parse_armed_token("v3perf_armed=1\nutc_sec=-5\n", parsed_sec));
        assert(!parse_armed_token("v3perf_armed=1\nutc_sec=1766700000abc\n", parsed_sec));
        assert(!parse_armed_token("v3perf_armed=1\nutc_sec=99999999999999999999\n", parsed_sec));
        assert(!parse_armed_token("garbage", parsed_sec));

        // Expiry & future-skew boundaries (0 <= now - token <= 900).
        assert(is_armed_token_valid(t0, t0));
        assert(is_armed_token_valid(t0, t0 + 1));
        assert(is_armed_token_valid(t0, t0 + kArmedWindowSec));
        assert(!is_armed_token_valid(t0, t0 + kArmedWindowSec + 1));  // Expired
        assert(!is_armed_token_valid(t0, t0 - 1));                    // Future skew rejected
        assert(!is_armed_token_valid(0, t0));
        assert(!is_armed_token_valid(t0, 0));
    }

    // 4. Post-dowser launch decision table (all 4 behavioral branches).
    {
        // Case A: dowser still running after wait timeout -> Ok regardless of other args.
        assert(decide_post_dowser_action(false, 0u, false) == PostDowserAction::Ok);
        assert(decide_post_dowser_action(false, 0u, true) == PostDowserAction::Ok);
        assert(decide_post_dowser_action(false, 1603u, false) == PostDowserAction::Ok);
        assert(decide_post_dowser_action(false, 1u, true) == PostDowserAction::Ok);

        // Case B: dowser exited with non-zero code -> OfferDirectFallback even if another process exists.
        assert(decide_post_dowser_action(true, 1u, false) == PostDowserAction::OfferDirectFallback);
        assert(decide_post_dowser_action(true, 1603u, false) == PostDowserAction::OfferDirectFallback);
        assert(decide_post_dowser_action(true, 0xC0000135u, true) == PostDowserAction::OfferDirectFallback);

        // Case C: dowser exited 0 AND launcher/game is alive -> Ok.
        assert(decide_post_dowser_action(true, 0u, true) == PostDowserAction::Ok);

        // Case D: dowser exited 0 AND no launcher/game alive -> OfferDirectFallback.
        assert(decide_post_dowser_action(true, 0u, false) == PostDowserAction::OfferDirectFallback);
    }

    // 5. Smart App Control / Code Integrity Win32 error detection (4551 / 577).
    {
        assert(is_smart_app_control_error(4551u));
        assert(is_smart_app_control_error(577u));
        assert(!is_smart_app_control_error(0u));
        assert(!is_smart_app_control_error(5u));
        assert(!is_smart_app_control_error(193u));
        assert(!is_smart_app_control_error(225u));
    }

    // 6. A player launch keeps UI and thread preferences, never simulation overrides.
    {
        const wchar_t* removed[] = {L"V3PERF_TEST_TRACE", L"V3PERF_TASK_TEST", L"v3perf_infra_serial",
                                    L"V3PERF_WAVE3", L"V3PERF_OOS_CHECKSUM_FAST", L"V3PERF_ACTIVE",
                                    L"V3PERF_PACE_MS_EXTRA"};
        const wchar_t* kept[] = {L"v3perf_pace_ms", L"V3PERF_PACE_MAX_MS", L"V3PERF_MP_PACE_MS",
                                 L"V3PERF_GUI_TICKS", L"V3PERF_AUTO_TASKTHREADS", L"V3PERF_LOW_MEM",
                                 L"V3PERF_MOD_FRAMEWORK", L"SteamAppId"};
        for (auto name : removed) assert(SetEnvironmentVariableW(name, L"0"));
        for (auto name : kept) assert(SetEnvironmentVariableW(name, L"0"));
        assert(clear_experiment_env() == ERROR_SUCCESS);
        for (auto name : removed) {
            assert(!GetEnvironmentVariableW(name, nullptr, 0) && GetLastError() == ERROR_ENVVAR_NOT_FOUND);
        }
        for (auto name : kept) {
            wchar_t value[2]{};
            assert(GetEnvironmentVariableW(name, value, 2) == 1 && value[0] == L'0');
        }
        assert(framework_disabled());
        assert(SetEnvironmentVariableW(L"V3PERF_MOD_FRAMEWORK", L"1") && !framework_disabled());
        assert(SetEnvironmentVariableW(L"V3PERF_MOD_FRAMEWORK", nullptr) && !framework_disabled());
    }

    {
        wchar_t loader[MAX_PATH]{};
        assert(GetTempFileNameW(std::filesystem::temp_directory_path().c_str(), L"v3p", 0, loader));
        assert(!can_apply_standard_update(loader));
        assert(DeleteFileW(loader));
        assert(can_apply_standard_update(loader));
    }

    // Bundled switches use host directory precedence and exact, case-insensitive IDs.
    {
        const auto root = std::filesystem::temp_directory_path() /
                          ("v3_switch_test_" + std::to_string(GetCurrentProcessId()));
        const auto perf = root / L"V3Performance";
        const auto legacy = root / L"V3ModFramework";
        assert(std::filesystem::create_directories(perf));
        assert(SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", nullptr));
        assert(v3::plugin_enabled(perf.wstring(), "v3_memory"));
        assert(!v3::plugin_enabled(perf.wstring(), "v3_diagnostics"));
        assert(v3::plugin_enabled_in_ini("[plugins]\nv3_diagnostics=1", "v3_diagnostics"));
        assert(SetEnvironmentVariableW(L"V3PERF_TEST_TRACE", L"1"));
        assert(v3::plugin_enabled(perf.wstring(), "v3_diagnostics"));
        assert(SetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr));
        std::ofstream(perf / L"framework.ini") << "\xEF\xBB\xBF[plugins]\nV3_Memory = OFF\n"
            "disabled = v3_scheduler_extra;other\tv3_memory_ext, \n";
        assert(!v3::plugin_enabled(perf.wstring(), "v3_memory"));
        assert(v3::plugin_enabled(perf.wstring(), "v3_scheduler"));
        assert(std::filesystem::create_directory(legacy));
        std::ofstream(legacy / L"framework.ini") << "[general]\nenabled=0\n[plugins]\n"
            "disabled=other;V3_SCHEDULER, third\nv3_scheduler=1\nv3_memory=0\nv3_memory=yes\n";
        assert(SetEnvironmentVariableW(L"V3PERF_MOD_FRAMEWORK", L"0"));
        assert(v3::plugin_enabled(perf.wstring(), "v3_memory"));
        assert(!v3::plugin_enabled(perf.wstring() + L"\\", "v3_scheduler"));
        assert(SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", perf.c_str()));
        assert(!v3::plugin_enabled(perf.wstring(), "v3_memory"));
        assert(v3::plugin_enabled(perf.wstring(), "v3_scheduler"));
        assert(SetEnvironmentVariableW(L"V3MF_FRAMEWORK_DIR", nullptr));
        assert(SetEnvironmentVariableW(L"V3PERF_MOD_FRAMEWORK", nullptr));
        std::filesystem::remove_all(root);
    }

    // Unified (10, 100) mimalloc delay policy across standard and low-memory modes,
    // while preserving explicit environment overrides and integer parsing.
    {
        using namespace v3::memory;
        const auto check = [](const wchar_t* name, const wchar_t* expected) {
            wchar_t value[16]{};
            assert(GetEnvironmentVariableW(name, value, 16) == std::wcslen(expected));
            assert(std::wcscmp(value, expected) == 0);
        };
        SetEnvironmentVariableW(L"MIMALLOC_DECOMMIT_DELAY", nullptr);
        SetEnvironmentVariableW(kSegmentDelay, nullptr);
        assert(SetEnvironmentVariableW(L"V3PERF_LOW_MEM", L"1"));
        assert(prepare_environment());
        check(L"MIMALLOC_DECOMMIT_DELAY", L"10");
        check(kSegmentDelay, L"100");
        assert(expected_segment_delay() == 100);
        assert(SetEnvironmentVariableW(kSegmentDelay, L"0"));
        assert(prepare_environment());
        check(kSegmentDelay, L"0");
        assert(expected_segment_delay() == 0);
        assert(SetEnvironmentVariableW(kSegmentDelay, L"25"));
        assert(prepare_environment());
        check(kSegmentDelay, L"25");
        assert(expected_segment_delay() == 25);
        assert(SetEnvironmentVariableW(kSegmentDelay, nullptr));
        assert(SetEnvironmentVariableW(L"V3PERF_LOW_MEM", L"0"));
        assert(prepare_environment());
        check(kSegmentDelay, L"100");
        assert(expected_segment_delay() == 100);
        assert(SetEnvironmentVariableW(kSegmentDelay, L"37"));
        assert(prepare_environment());
        check(kSegmentDelay, L"37");
        assert(expected_segment_delay() == 37);
        assert(SetEnvironmentVariableW(kSegmentDelay, L"-1"));
        assert(expected_segment_delay() == -1);
        assert(SetEnvironmentVariableW(kSegmentDelay, L"2147483647"));
        assert(expected_segment_delay() == INT_MAX);
        assert(SetEnvironmentVariableW(kSegmentDelay, L"-2147483648"));
        assert(expected_segment_delay() == INT_MIN);
        assert(SetEnvironmentVariableW(kSegmentDelay, L"2147483648"));
        assert(expected_segment_delay() == 100);
        assert(SetEnvironmentVariableW(kSegmentDelay, L"abc"));
        assert(expected_segment_delay() == 100);
        assert(SetEnvironmentVariableW(kSegmentDelay, L""));
        assert(expected_segment_delay() == 100);
        assert(SetEnvironmentVariableW(L"V3PERF_LOW_MEM", L"1"));
        assert(SetEnvironmentVariableW(L"MIMALLOC_DECOMMIT_DELAY", L"0"));
        assert(SetEnvironmentVariableW(kSegmentDelay, nullptr));
        assert(prepare_environment());
        check(L"MIMALLOC_DECOMMIT_DELAY", L"0");
        check(kSegmentDelay, L"100");
        assert(expected_segment_delay() == 100);

        // Layer-2 table patch: respects custom user overrides while fixing stale
        // stock defaults when env vars are unset or match our default text.
        unsigned char table[24 * 32]{};
        constexpr std::uintptr_t kBase = 0x140000000ULL;
        auto init_entry = [&](int idx, std::uintptr_t name_rva, int val, int init) {
            unsigned char* e = table + static_cast<std::size_t>(idx) * 32u;
            const std::uintptr_t ptr = kBase + name_rva;
            std::memcpy(e + 0, &val, sizeof(val));
            std::memcpy(e + 4, &init, sizeof(init));
            std::memcpy(e + 8, &idx, sizeof(idx));
            std::memcpy(e + 16, &ptr, sizeof(ptr));
        };
        auto read_i32 = [&](int idx, int off) {
            int out = 0;
            std::memcpy(&out, table + static_cast<std::size_t>(idx) * 32u + off, sizeof(out));
            return out;
        };
        init_entry(3, 0x4666800u, 1, 0);
        init_entry(12, 0x46668e0u, 0, 0);
        init_entry(15, 0x4666948u, 25, 0);
        init_entry(23, 0x46669d8u, 500, 0);

        // Wrong index / name aborts cleanly before writing any slot.
        init_entry(23, 0x46669d9u, 500, 0);
        assert(!apply_memory_defaults_to_table(table, kBase));
        assert(read_i32(3, 0) == 1 && read_i32(3, 4) == 0);
        init_entry(23, 0x46669d8u, 500, 0);

        // Unset env + custom override ("25" on seg delay, "1" on eager commit).
        SetEnvironmentVariableW(L"MIMALLOC_EAGER_COMMIT", L"1");
        SetEnvironmentVariableW(L"MIMALLOC_ABANDONED_PAGE_DECOMMIT", nullptr);
        SetEnvironmentVariableW(kPageDelay, L"10");   // matches default -> fixes late-init (25 -> 10)
        SetEnvironmentVariableW(kSegmentDelay, L"25"); // custom override -> preserved (500 untouched)
        assert(apply_memory_defaults_to_table(table, kBase));
        assert(read_i32(3, 0) == 1 && read_i32(3, 4) == 0);
        assert(read_i32(12, 0) == 1 && read_i32(12, 4) == 2);
        assert(read_i32(15, 0) == 10 && read_i32(15, 4) == 2);
        assert(read_i32(23, 0) == 500 && read_i32(23, 4) == 0);

        // Matching default text overwrites stale latched stock defaults (Steam/token race).
        init_entry(3, 0x4666800u, 1, 2);
        init_entry(23, 0x46669d8u, 500, 2);
        SetEnvironmentVariableW(L"MIMALLOC_EAGER_COMMIT", L"0");
        SetEnvironmentVariableW(kSegmentDelay, L"100");
        assert(apply_memory_defaults_to_table(table, kBase));
        assert(read_i32(3, 0) == 0 && read_i32(3, 4) == 2);
        assert(read_i32(23, 0) == 100 && read_i32(23, 4) == 2);
    }

    // 7. --steam-wrap and --no-update integration with parse_launch_args.
    {
        using v3::updater::parse_wrap_args;
        const auto w0 = parse_wrap_args(
            L"--steam-wrap -- \"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Victoria 3\\launcher\\dowser.exe\" -debug_mode \"-userdir=D:\\My Games\\V3\"");
        assert(w0.wrap_valid() && !w0.no_update);
        assert(w0.target_exe == L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Victoria 3\\launcher\\dowser.exe");
        assert(w0.target_args == L"-debug_mode \"-userdir=D:\\My Games\\V3\"");
        assert(build_process_cmdline(w0.target_exe, w0.target_args) ==
               L"\"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Victoria 3\\launcher\\dowser.exe\" -debug_mode \"-userdir=D:\\My Games\\V3\"");

        // --no-update accepted both before --steam-wrap and between --steam-wrap and --.
        const auto w1 = parse_wrap_args(L"--steam-wrap --no-update -- \"D:\\游戏\\victoria3.exe\" -log");
        assert(w1.wrap_valid() && w1.no_update);
        assert(w1.target_exe == L"D:\\游戏\\victoria3.exe");
        assert(w1.target_args == L"-log");

        const auto w2 = parse_wrap_args(L"--no-update --direct -debug_mode");
        assert(!w2.has_wrap && w2.no_update);
        const auto p2 = parse_launch_args(w2.remaining_args);
        assert(p2.mode == LaunchMode::Direct && p2.passthrough_args == L"-debug_mode");

        // Quoted --steam-wrap / --no-update pass through untouched.
        const auto w3 = parse_wrap_args(L"\"--steam-wrap\" \"--no-update\" --launcher");
        assert(!w3.has_wrap && !w3.no_update);
        const auto p3 = parse_launch_args(w3.remaining_args);
        assert(p3.mode == LaunchMode::Launcher && p3.passthrough_args == L"\"--steam-wrap\" \"--no-update\"");

        // Missing target after `--` is rejected cleanly.
        const auto w4 = parse_wrap_args(L"--steam-wrap --   ");
        assert(w4.has_wrap && !w4.wrap_valid());
    }

    std::puts("play_test: CLI parsing, paths, FILETIME, .launch_armed token/expiry/skew, post-dowser, SAC, env, wrap OK");
    return 0;
}
