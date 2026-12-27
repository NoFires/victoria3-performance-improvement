#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace v3::play_launch {

inline constexpr wchar_t kArmedTokenName[] = L".launch_armed";
inline constexpr wchar_t kSteamRunUri[] = L"steam://rungameid/529340";
inline constexpr wchar_t kSteamAppId[] = L"529340";
inline constexpr std::int64_t kArmedWindowSec = 900;  // 15 minutes

enum class LaunchMode {
    Steam,     // Default (--steam): launch original Steam URI steam://rungameid/529340
    Direct,    // --direct / --quick: launch victoria3.exe directly
    Launcher,  // --launcher / --dowser: launch Victoria 3\launcher\dowser.exe directly
};

enum class PostDowserAction {
    Ok,
    OfferDirectFallback,
};

constexpr PostDowserAction decide_post_dowser_action(
    bool exited, std::uint32_t exit_code, bool launcher_or_game_alive) noexcept {
    if (!exited) return PostDowserAction::Ok;
    if (exit_code != 0u) return PostDowserAction::OfferDirectFallback;
    return launcher_or_game_alive ? PostDowserAction::Ok : PostDowserAction::OfferDirectFallback;
}

// Win32 error codes for Windows 11 Smart App Control / Code Integrity policy blocks:
// 4551 (0x11C7) = ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION (NTSTATUS 0xC0E90002)
// 577  (0x0241) = ERROR_INVALID_IMAGE_HASH
constexpr bool is_smart_app_control_error(std::uint32_t win32_err) noexcept {
    return win32_err == 4551u || win32_err == 577u;
}

struct ParsedArgs {
    LaunchMode mode = LaunchMode::Steam;
    std::wstring passthrough_args;
};

inline bool needs_argument_fallback(const ParsedArgs& args, bool dowser_present) noexcept {
    return !args.passthrough_args.empty() &&
           (args.mode == LaunchMode::Steam || (args.mode == LaunchMode::Launcher && !dowser_present));
}

struct LaunchPaths {
    std::filesystem::path play_exe;
    std::filesystem::path play_dir;
    std::filesystem::path bin_dir;
    std::filesystem::path game_root;
    std::filesystem::path victoria3_exe;
    std::filesystem::path version_dll;
    std::filesystem::path dowser_dir;
    std::filesystem::path dowser_exe;
    std::filesystem::path armed_token;
};

inline bool ascii_iequals(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        wchar_t ca = a[i];
        wchar_t cb = b[i];
        if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca - L'A' + L'a');
        if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb - L'A' + L'a');
        if (ca != cb) return false;
    }
    return true;
}

inline bool is_victoria3_basename(std::wstring_view name) noexcept {
    return ascii_iequals(name, L"victoria3.exe");
}

// Parses Play.exe command-line arguments:
// - No arguments or --steam / -steam selects LaunchMode::Steam.
// - Without a mode flag, forward game arguments through dowser as before.
// - --direct / -direct / --quick / -quick selects LaunchMode::Direct.
// - --launcher / -launcher / --dowser / -dowser selects LaunchMode::Launcher.
// - Strips recognized unquoted mode flags while preserving all remaining arguments verbatim.
inline ParsedArgs parse_launch_args(std::wstring_view raw_args) {
    ParsedArgs out{};
    bool explicit_steam = false;
    const std::size_t len = raw_args.size();
    std::size_t i = 0;
    while (i < len) {
        while (i < len && (raw_args[i] == L' ' || raw_args[i] == L'\t')) ++i;
        if (i >= len) break;

        const std::size_t start = i;
        bool in_quotes = false;
        bool had_quotes = false;
        while (i < len) {
            const wchar_t ch = raw_args[i];
            if (!in_quotes && (ch == L' ' || ch == L'\t')) break;
            if (ch == L'\\') {
                std::size_t bs = 0;
                while (i < len && raw_args[i] == L'\\') {
                    ++bs;
                    ++i;
                }
                if (i < len && raw_args[i] == L'"') {
                    if ((bs & 1u) == 0u) {
                        in_quotes = !in_quotes;
                        had_quotes = true;
                    }
                    ++i;
                }
                continue;
            }
            if (ch == L'"') {
                in_quotes = !in_quotes;
                had_quotes = true;
                ++i;
                continue;
            }
            ++i;
        }

        const std::wstring_view tok = raw_args.substr(start, i - start);
        if (!had_quotes) {
            if (ascii_iequals(tok, L"--direct") || ascii_iequals(tok, L"-direct") ||
                ascii_iequals(tok, L"--quick") || ascii_iequals(tok, L"-quick")) {
                out.mode = LaunchMode::Direct;
                continue;
            }
            if (ascii_iequals(tok, L"--steam") || ascii_iequals(tok, L"-steam")) {
                explicit_steam = true;
                out.mode = LaunchMode::Steam;
                continue;
            }
            if (ascii_iequals(tok, L"--launcher") || ascii_iequals(tok, L"-launcher") ||
                ascii_iequals(tok, L"--dowser") || ascii_iequals(tok, L"-dowser")) {
                out.mode = LaunchMode::Launcher;
                continue;
            }
        }
        if (!out.passthrough_args.empty()) out.passthrough_args.push_back(L' ');
        out.passthrough_args.append(tok);
    }
    if (out.mode == LaunchMode::Steam && !explicit_steam && !out.passthrough_args.empty())
        out.mode = LaunchMode::Launcher;
    return out;
}

inline LaunchPaths resolve_launch_paths(const std::filesystem::path& play_exe_path) {
    LaunchPaths p{};
    p.play_exe = play_exe_path;
    p.play_dir = p.play_exe.parent_path();
    p.bin_dir = p.play_dir.parent_path();
    p.game_root = p.bin_dir.parent_path();
    p.victoria3_exe = p.bin_dir / L"victoria3.exe";
    p.version_dll = p.bin_dir / L"version.dll";
    p.dowser_dir = p.game_root / L"launcher";
    p.dowser_exe = p.dowser_dir / L"dowser.exe";
    p.armed_token = p.play_dir / kArmedTokenName;
    return p;
}

inline std::wstring build_process_cmdline(const std::filesystem::path& exe_path,
                                          std::wstring_view passthrough_args) {
    std::wstring cmd = L"\"" + exe_path.wstring() + L"\"";
    if (!passthrough_args.empty()) {
        cmd.push_back(L' ');
        cmd.append(passthrough_args);
    }
    return cmd;
}

// Converts a Windows FILETIME (100ns ticks since 1601-01-01 UTC) to Unix UTC seconds.
inline std::int64_t filetime_to_unix_sec(std::uint64_t ft_100ns) noexcept {
    constexpr std::uint64_t kEpochDiff100ns = 116444736000000000ULL;
    if (ft_100ns < kEpochDiff100ns) return 0;
    return static_cast<std::int64_t>((ft_100ns - kEpochDiff100ns) / 10000000ULL);
}

inline std::string serialize_armed_token(std::int64_t utc_sec) {
    if (utc_sec <= 0) return {};
    return "v3perf_armed=1\nutc_sec=" + std::to_string(utc_sec) + "\n";
}

inline bool parse_armed_token(std::string_view text, std::int64_t& out_utc_sec) noexcept {
    out_utc_sec = 0;
    constexpr std::string_view kHeader = "v3perf_armed=1";
    constexpr std::string_view kKey = "utc_sec=";
    if (text.size() <= kHeader.size() + kKey.size()) return false;
    if (text.substr(0, kHeader.size()) != kHeader) return false;
    std::size_t pos = kHeader.size();
    if (pos < text.size() && text[pos] == '\r') ++pos;
    if (pos >= text.size() || text[pos] != '\n') return false;
    ++pos;
    if (text.size() - pos <= kKey.size()) return false;
    if (text.substr(pos, kKey.size()) != kKey) return false;
    pos += kKey.size();

    if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return false;
    std::uint64_t val = 0;
    std::size_t digits = 0;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
        if (digits >= 18) return false;  // Prevent signed 64-bit overflow
        val = val * 10u + static_cast<std::uint64_t>(text[pos] - '0');
        ++digits;
        ++pos;
    }
    while (pos < text.size()) {
        const char ch = text[pos];
        if (ch != '\r' && ch != '\n' && ch != ' ' && ch != '\t') return false;
        ++pos;
    }
    if (val == 0) return false;
    out_utc_sec = static_cast<std::int64_t>(val);
    return true;
}

inline bool is_armed_token_valid(std::int64_t token_sec, std::int64_t now_sec,
                                 std::int64_t window_sec = kArmedWindowSec) noexcept {
    if (token_sec <= 0 || now_sec <= 0 || window_sec < 0) return false;
    if (now_sec < token_sec) return false;  // Reject future-skewed timestamps
    return (now_sec - token_sec) <= window_sec;
}

}  // namespace v3::play_launch
