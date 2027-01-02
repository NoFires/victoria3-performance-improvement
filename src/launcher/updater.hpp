#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace v3::updater {

inline constexpr const char* kLatestReleaseApiUrl =
    "https://api.github.com/repos/NoFires/victoria3-performance-improvement/releases/latest";
inline constexpr const char* kExpectedGameVersion = "1.15.3";
inline constexpr const char* kCurrentInstallRoot = "V3Performance";
inline constexpr const char* kFrameworkInstallRoot = "V3ModFramework";
inline constexpr std::uint32_t kMaxProbeBudgetMs = 4000u;
inline constexpr std::uint32_t kLocalProxyProbeMs = 200u;
inline constexpr std::uint32_t kMaxZipBytes = 64u * 1024u * 1024u;
inline constexpr std::uint32_t kMaxSumsBytes = 256u * 1024u;
inline constexpr std::uint32_t kMaxApiBytes = 1024u * 1024u;
inline constexpr std::uint32_t kMaxEntryBytes = 64u * 1024u * 1024u;
inline constexpr std::uint32_t kMaxTotalExtractBytes = 128u * 1024u * 1024u;
inline constexpr std::uint32_t kDefaultHandleWaitMs = 5000u;

struct SemVer {
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::uint32_t patch = 0;
};

// Strict semver parser: accepts "v1.2.3" / "V1.2.3" / "1.2.3"; rejects prerelease/garbage.
bool parse_semver(std::string_view text, SemVer& out) noexcept;
bool is_newer_version(std::string_view remote_tag, std::string_view current_tag) noexcept;

// Parses <install_root>/update_config.txt content. Default is enabled (true).
bool parse_update_config_enabled(std::string_view text) noexcept;
bool env_disables_update(const wchar_t* value) noexcept;
bool is_auto_update_enabled(const std::filesystem::path& play_dir, bool cli_no_update) noexcept;

// Strict HTTPS allowlists (reject http://, userinfo '@', non-443 ports, control chars).
bool is_allowed_api_url(std::string_view url) noexcept;
bool is_allowed_download_url(std::string_view url) noexcept;

struct ParsedUrl {
    std::wstring host;
    std::wstring path_and_query;
};
bool parse_https_url(std::string_view url, ParsedUrl& out);

struct ProxySpec {
    bool direct = false;
    std::wstring server;      // WinHTTP named proxy (no credentials).
    std::string safe_label;   // Sanitized label safe for updater.log (never credentials).
};
struct WrapArgs {
    bool has_wrap = false;
    bool no_update = false;
    std::wstring target_exe;
    std::wstring target_args;
    std::wstring remaining_args;
    bool wrap_valid() const noexcept { return has_wrap && !target_exe.empty(); }
};
// Parses unquoted --no-update/-no-update and --steam-wrap -- <target> [args...].
// Everything after `--` is preserved verbatim (first token unquoted as target_exe).
WrapArgs parse_wrap_args(std::wstring_view raw_args);

// Parses HTTP/HTTPS/ALL_PROXY env values; rejects socks* schemes and strips user:pass@.
bool parse_proxy_env_value(std::string_view raw, ProxySpec& out);

struct ReleaseAsset {
    std::string name;
    std::string download_url;
};
struct ReleaseMetadata {
    std::string tag_name;
    std::string zip_name;
    std::string zip_url;
    std::string sums_url;
    std::string install_root;        // "V3Performance" or "V3ModFramework"
    bool cross_root_upgrade = false; // true when install_root != current_root
};
// Escape-aware minimal JSON extractor for GitHub /releases/latest response.
// Recognizes both V3Performance-<tag>-win64-v3-<ver>-runtime.zip and
// next-phase V3ModFramework-<tag>-win64-v3-<ver>-runtime.zip packages.
bool parse_release_metadata(std::string_view json,
                            std::string_view game_version,
                            ReleaseMetadata& out,
                            std::string_view current_root = kCurrentInstallRoot);

// Parses SHA256SUMS.txt for exact filename match; rejects conflicts/malformed lines.
bool parse_sha256sums(std::string_view text,
                      std::string_view target_name,
                      std::string& out_hex64);

// Computes SHA-256 of a file using Windows BCrypt (streaming 64 KiB buffer).
bool compute_file_sha256(const std::filesystem::path& path, char out_hex[65]) noexcept;

// Validates install root ("V3Performance" / "V3ModFramework"), normalized forward-slash
// relative path inside ZIP, and the parameterized exact 20-file runtime allowlist.
bool is_valid_install_root(std::string_view root) noexcept;
bool is_safe_zip_entry_path(std::string_view raw_path) noexcept;
bool is_allowlisted_member(std::string_view normalized_path,
                           std::string_view install_root = kCurrentInstallRoot) noexcept;

// Extracts only allowlisted members for expected_root from a ZIP archive (STORED or DEFLATE)
// into staging_dir, rejecting mixed-root archives, zip-slip, CRC-32 mismatches,
// per-entry/total caps, and per-file SHA-256 mismatches/conflicts.
bool extract_allowlisted_zip(const std::filesystem::path& zip_path,
                             const std::filesystem::path& staging_dir,
                             std::string_view sums_text,
                             std::vector<std::string>& out_members,
                             std::string& out_error,
                             std::string_view expected_root = kCurrentInstallRoot);

// Applies staged allowlisted members in-place atomically with backup & full rollback on any error.
// Rejects legacy V3ModFramework/install_receipt.json or chain_dll.txt pointing to v3mod_framework.dll,
// backs up and retires legacy V3Performance/{V3Performance,V3Memory,V3Scheduler}.dll,
// and handles running Play.exe via MoveFileExW(Play.exe -> Play.exe.old).
bool apply_staged_update(const std::filesystem::path& bin_dir,
                         const std::filesystem::path& staging_dir,
                         const std::filesystem::path& backup_dir,
                         const std::vector<std::string>& members,
                         std::string& out_error,
                         DWORD& out_win32_err,
                         std::string_view install_root = kCurrentInstallRoot);

struct CrossRootOptions {
    std::string source_root = kCurrentInstallRoot;
    std::string target_root = kFrameworkInstallRoot;
    std::filesystem::path steam_root;            // Optional explicit Steam root for isolated testing.
    std::filesystem::path steam_script_override; // Optional setup_steam_launch.ps1 override path.
    std::wstring steam_id3;                      // Optional digits-only SteamID3.
    bool skip_steam_switch = false;              // Skip Steam LaunchOptions update when true.
    bool skip_steam_check = false;               // Pass -SkipSteamCheck in isolated tests.
};

struct CrossRootResult {
    bool has_unresolved_conflicts = false;
    bool source_root_removed = false;
    bool steam_switch_attempted = false;
    bool steam_switch_updated = false;
    bool steam_rolled_back = false;
    std::vector<std::string> conflicts;           // Relative paths with conflict copies preserved.
    std::vector<std::string> reapproval_required; // Migrated 3rd-party plugins requiring trust reapproval.
};

// Performs an isolated, transactional cross-root upgrade (e.g. V3Performance -> V3ModFramework):
// verifies any existing target V3ModFramework/ (only verified legacy standalone/chain installs allowed),
// losslessly migrates user files (preserving both sides on conflict and keeping old root),
// safely invokes setup_steam_launch.ps1 -Action install -OnlyIfCurrentMatches <oldPlay> -PlayExe <newPlay>,
// and atomically rolls back both files and Steam VDF on any error.
bool apply_staged_update_cross_root(const std::filesystem::path& bin_dir,
                                    const std::filesystem::path& staging_dir,
                                    const std::filesystem::path& backup_dir,
                                    const std::vector<std::string>& members,
                                    const CrossRootOptions& options,
                                    CrossRootResult& out_result,
                                    std::string& out_error,
                                    DWORD& out_win32_err);

// Best-effort removal of stale <install_root>/Play.exe.old on launcher startup.
void cleanup_old_launcher(const std::filesystem::path& play_exe) noexcept;

// Appends sanitized UTF-8 diagnostic entry to <install_root>/updater.log.
void append_updater_log(const std::filesystem::path& play_dir,
                        std::string_view status,
                        std::string_view detail) noexcept;

struct UpdateJob;

// Starts non-blocking background update check/download if enabled and no other updater
// instance owns the directory mutex. Returns nullptr if disabled/skipped.
UpdateJob* start_background_check(const std::filesystem::path& bin_dir,
                                  const std::filesystem::path& play_dir,
                                  bool cli_no_update,
                                  const char* current_version,
                                  const char* expected_game_version = kExpectedGameVersion);

// Waits for the check/download thread; if a verified update is staged, waits for
// game_process (if non-null) and same-directory victoria3.exe to exit + release handles
// (up to handle_wait_ms), then applies atomically with full rollback on failure.
// When wait_for_indirect_game is true (steam:// or dowser handoff), waits briefly for
// victoria3.exe to appear only if an update is already staged.
void finish_and_apply(UpdateJob* job,
                      HANDLE game_process,
                      bool wait_for_indirect_game,
                      DWORD handle_wait_ms = kDefaultHandleWaitMs) noexcept;

void destroy_job(UpdateJob* job) noexcept;

}  // namespace v3::updater
