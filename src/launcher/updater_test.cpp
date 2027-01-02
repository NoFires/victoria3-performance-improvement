#include "updater.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace up = v3::updater;

namespace {

void write_bytes(const std::filesystem::path& p, const std::vector<unsigned char>& data) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    assert(f.is_open());
    if (!data.empty()) f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    f.close();
}

void write_text(const std::filesystem::path& p, const std::string& s) {
    std::vector<unsigned char> v(s.begin(), s.end());
    write_bytes(p, v);
}

std::string read_text(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    assert(f.is_open());
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::uint32_t test_crc32(const std::vector<unsigned char>& data) {
    std::uint32_t crc = 0xffffffffu;
    for (unsigned char b : data) {
        crc ^= b;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1u));
    }
    return ~crc;
}

struct ZipItem {
    std::string name;
    std::vector<unsigned char> raw;
    std::vector<unsigned char> compressed;
    std::uint16_t method = 0;
    std::uint32_t crc_override = 0;
    bool use_crc_override = false;
};

void push_u16(std::vector<unsigned char>& v, std::uint16_t x) {
    v.push_back(static_cast<unsigned char>(x & 0xffu));
    v.push_back(static_cast<unsigned char>((x >> 8) & 0xffu));
}
void push_u32(std::vector<unsigned char>& v, std::uint32_t x) {
    push_u16(v, static_cast<std::uint16_t>(x & 0xffffu));
    push_u16(v, static_cast<std::uint16_t>(x >> 16));
}

std::vector<unsigned char> build_zip(const std::vector<ZipItem>& items) {
    std::vector<unsigned char> zip;
    std::vector<std::uint32_t> offsets;
    for (const auto& it : items) {
        offsets.push_back(static_cast<std::uint32_t>(zip.size()));
        const auto& comp = it.method == 0 ? it.raw : it.compressed;
        const std::uint32_t crc = it.use_crc_override ? it.crc_override : test_crc32(it.raw);
        push_u32(zip, 0x04034b50u);
        push_u16(zip, 20u);
        push_u16(zip, 0u);
        push_u16(zip, it.method);
        push_u16(zip, 0u);
        push_u16(zip, 0u);
        push_u32(zip, crc);
        push_u32(zip, static_cast<std::uint32_t>(comp.size()));
        push_u32(zip, static_cast<std::uint32_t>(it.raw.size()));
        push_u16(zip, static_cast<std::uint16_t>(it.name.size()));
        push_u16(zip, 0u);
        zip.insert(zip.end(), it.name.begin(), it.name.end());
        zip.insert(zip.end(), comp.begin(), comp.end());
    }
    const auto cd_off = static_cast<std::uint32_t>(zip.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        const auto& comp = it.method == 0 ? it.raw : it.compressed;
        const std::uint32_t crc = it.use_crc_override ? it.crc_override : test_crc32(it.raw);
        push_u32(zip, 0x02014b50u);
        push_u16(zip, 20u);
        push_u16(zip, 20u);
        push_u16(zip, 0u);
        push_u16(zip, it.method);
        push_u16(zip, 0u);
        push_u16(zip, 0u);
        push_u32(zip, crc);
        push_u32(zip, static_cast<std::uint32_t>(comp.size()));
        push_u32(zip, static_cast<std::uint32_t>(it.raw.size()));
        push_u16(zip, static_cast<std::uint16_t>(it.name.size()));
        push_u16(zip, 0u);
        push_u16(zip, 0u);
        push_u16(zip, 0u);
        push_u16(zip, 0u);
        push_u32(zip, 0u);
        push_u32(zip, offsets[i]);
        zip.insert(zip.end(), it.name.begin(), it.name.end());
    }
    const auto cd_sz = static_cast<std::uint32_t>(zip.size() - cd_off);
    push_u32(zip, 0x06054b50u);
    push_u16(zip, 0u);
    push_u16(zip, 0u);
    push_u16(zip, static_cast<std::uint16_t>(items.size()));
    push_u16(zip, static_cast<std::uint16_t>(items.size()));
    push_u32(zip, cd_sz);
    push_u32(zip, cd_off);
    push_u16(zip, 0u);
    return zip;
}

void test_semver_and_config() {
    up::SemVer sv{};
    assert(up::parse_semver("v0.5.3", sv) && sv.major == 0 && sv.minor == 5 && sv.patch == 3);
    assert(up::parse_semver("1.2.10", sv) && sv.major == 1 && sv.minor == 2 && sv.patch == 10);
    assert(!up::parse_semver("v0.5.3-rc1", sv));
    assert(!up::parse_semver("v0.5", sv));
    assert(!up::parse_semver("", sv));
    assert(up::is_newer_version("v0.5.4", "v0.5.3"));
    assert(up::is_newer_version("v0.6.0", "v0.5.99"));
    assert(!up::is_newer_version("v0.5.3", "v0.5.3"));
    assert(!up::is_newer_version("v0.5.2", "v0.5.3"));
    assert(!up::is_newer_version("v0.5.4-beta", "v0.5.3"));

    assert(up::parse_update_config_enabled(""));
    assert(up::parse_update_config_enabled("# auto_update=off\n"));
    assert(!up::parse_update_config_enabled("auto_update = off\r\n"));
    assert(!up::parse_update_config_enabled("\xef\xbb\xbf" "AUTO_UPDATE=0\n"));
    assert(up::parse_update_config_enabled("auto_update=off\nauto_update=on\n"));
    assert(up::env_disables_update(L"1") && up::env_disables_update(L"TRUE"));
    assert(!up::env_disables_update(L"0") && !up::env_disables_update(nullptr));
}

void test_urls_proxies_and_json() {
    assert(up::is_allowed_api_url(up::kLatestReleaseApiUrl));
    assert(!up::is_allowed_api_url("http://api.github.com/repos/NoFires/victoria3-performance-improvement/releases/latest"));
    assert(!up::is_allowed_api_url("https://api.github.com@evil.com/repos/NoFires/victoria3-performance-improvement/releases/latest"));
    assert(!up::is_allowed_api_url("https://api.github.com:8443/repos/NoFires/victoria3-performance-improvement/releases/latest"));
    assert(up::is_allowed_download_url("https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.5.4/a.zip"));
    assert(up::is_allowed_download_url("https://objects.githubusercontent.com/some/path"));
    assert(up::is_allowed_download_url("https://release-assets.githubusercontent.com/some/path"));
    assert(!up::is_allowed_download_url("https://github.com/OtherOwner/other/releases/download/v1.0.0/a.zip"));
    assert(!up::is_allowed_download_url("https://github.com/NoFires/victoria3-performance-improvement/../other/a.zip"));
    assert(!up::is_allowed_download_url("https://evil.example.com/a.zip"));
    assert(!up::is_allowed_download_url("http://github.com/a.zip"));
    assert(!up::is_allowed_download_url("https://github.com@evil.com/a.zip"));

    up::ProxySpec ps{};
    assert(up::parse_proxy_env_value("http://user:secret@127.0.0.1:7890/", ps));
    assert(ps.server == L"127.0.0.1:7890" && ps.safe_label.find("secret") == std::string::npos);
    assert(up::parse_proxy_env_value("127.0.0.1:7897", ps) && ps.server == L"127.0.0.1:7897");
    assert(!up::parse_proxy_env_value("socks5://127.0.0.1:1080", ps));
    assert(!up::parse_proxy_env_value("http=127.0.0.1:7890;https=127.0.0.1:7891", ps));
    assert(!up::parse_proxy_env_value("", ps));

    // --no-update and --steam-wrap parsing.
    {
        const auto w1 = up::parse_wrap_args(
            L"--no-update --steam-wrap -- \"C:\\Program Files\\V3\\dowser.exe\" -debug_mode \"-userdir=D:\\My Games\\V3\"");
        assert(w1.no_update && w1.wrap_valid());
        assert(w1.target_exe == L"C:\\Program Files\\V3\\dowser.exe");
        assert(w1.target_args == L"-debug_mode \"-userdir=D:\\My Games\\V3\"");

        const auto w2 = up::parse_wrap_args(L"--steam-wrap -- D:\\游戏\\victoria3.exe");
        assert(!w2.no_update && w2.wrap_valid());
        assert(w2.target_exe == L"D:\\游戏\\victoria3.exe");
        assert(w2.target_args.empty());

        const auto w3 = up::parse_wrap_args(L"\"--steam-wrap\" \"--no-update\" --direct");
        assert(!w3.has_wrap && !w3.no_update);
        assert(w3.remaining_args == L"\"--steam-wrap\" \"--no-update\" --direct");

        const auto w4 = up::parse_wrap_args(L"--steam-wrap --");
        assert(w4.has_wrap && !w4.wrap_valid());

        const auto w5 = up::parse_wrap_args(L"--steam --no-update -debug_mode");
        assert(!w5.has_wrap && w5.no_update && w5.remaining_args == L"--steam -debug_mode");
    }

    const std::string json = R"({
      "author": {"tag_name": "wrong_nested"},
      "tag_name": "v0.5.4",
      "assets": [
        {"name": "V3Performance-v0.5.4-win64-v3-1.15.2.zip", "browser_download_url": "https:\/\/github.com\/NoFires\/victoria3-performance-improvement\/releases\/download\/v0.5.4\/wrong.zip"},
        {"name": "V3Performance-v0.5.4-win64-v3-1.15.3-runtime.zip", "browser_download_url": "https:\/\/github.com\/NoFires\/victoria3-performance-improvement\/releases\/download\/v0.5.4\/V3Performance-v0.5.4-win64-v3-1.15.3-runtime.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.5.4/SHA256SUMS.txt"}
      ]
    })";
    up::ReleaseMetadata meta{};
    assert(up::parse_release_metadata(json, "1.15.3", meta));
    assert(meta.tag_name == "v0.5.4");
    assert(meta.zip_name == "V3Performance-v0.5.4-win64-v3-1.15.3-runtime.zip");
    assert(meta.install_root == "V3Performance");
    assert(!meta.cross_root_upgrade);

    // Non-runtime package V3Performance-<tag>-win64-v3-1.15.3.zip accepted and preferred over -runtime.
    const std::string non_rt = "V3Performance-v0.5.4-win64-v3-1.15.3.zip";
    std::string non_rt_json = json;
    non_rt_json.replace(non_rt_json.find(meta.zip_name), meta.zip_name.size(), non_rt);
    assert(up::parse_release_metadata(non_rt_json, "1.15.3", meta));
    assert(meta.zip_name == non_rt);

    // Not locked to game_version: remote-only v3-1.16.0.zip matches even when current game is 1.15.3!
    const std::string v16_only = R"({
      "tag_name": "v0.7.0",
      "assets": [
        {"name": "V3Performance-v0.7.0-win64-v3-1.16.0.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/V3Performance-v0.7.0-win64-v3-1.16.0.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/SHA256SUMS.txt"}
      ]
    })";
    assert(up::parse_release_metadata(v16_only, "1.15.3", meta));
    assert(meta.zip_name == "V3Performance-v0.7.0-win64-v3-1.16.0.zip");
    assert(!meta.cross_root_upgrade);

    const std::string v3mf_v16_only = R"({
      "tag_name": "v1.0.0",
      "assets": [
        {"name": "V3ModFramework-v1.0.0-win64-v3-1.16.0.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v1.0.0/V3ModFramework-v1.0.0-win64-v3-1.16.0.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v1.0.0/SHA256SUMS.txt"}
      ]
    })";
    assert(up::parse_release_metadata(v3mf_v16_only, "1.15.3", meta, "V3Performance"));
    assert(meta.zip_name == "V3ModFramework-v1.0.0-win64-v3-1.16.0.zip");
    assert(meta.cross_root_upgrade);

    // Same root containing both 1.15.3 and 1.16.0 prefers matching game_version (1.15.3);
    // when neither matches 1.15.3, picks highest version (1.17.0 > 1.16.0).
    const std::string multi_ver_match = R"({
      "tag_name": "v0.7.0",
      "assets": [
        {"name": "V3Performance-v0.7.0-win64-v3-1.16.0.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/V3Performance-v0.7.0-win64-v3-1.16.0.zip"},
        {"name": "V3Performance-v0.7.0-win64-v3-1.15.3.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/V3Performance-v0.7.0-win64-v3-1.15.3.zip"},
        {"name": "V3Performance-v0.7.0-win64-v3-1.15.3-runtime.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/V3Performance-v0.7.0-win64-v3-1.15.3-runtime.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/SHA256SUMS.txt"}
      ]
    })";
    assert(up::parse_release_metadata(multi_ver_match, "1.15.3", meta));
    assert(meta.zip_name == "V3Performance-v0.7.0-win64-v3-1.15.3.zip");

    const std::string multi_ver_high = R"({
      "tag_name": "v0.7.0",
      "assets": [
        {"name": "V3Performance-v0.7.0-win64-v3-1.16.0.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/V3Performance-v0.7.0-win64-v3-1.16.0.zip"},
        {"name": "V3Performance-v0.7.0-win64-v3-1.17.0.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/V3Performance-v0.7.0-win64-v3-1.17.0.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.0/SHA256SUMS.txt"}
      ]
    })";
    assert(up::parse_release_metadata(multi_ver_high, "1.15.3", meta));
    assert(meta.zip_name == "V3Performance-v0.7.0-win64-v3-1.17.0.zip");

    // Versionless *-win64.zip accepted too.
    const std::string verless = R"({
      "tag_name": "v0.7.1",
      "assets": [
        {"name": "V3Performance-v0.7.1-win64.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.1/V3Performance-v0.7.1-win64.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.7.1/SHA256SUMS.txt"}
      ]
    })";
    assert(up::parse_release_metadata(verless, "1.15.3", meta));
    assert(meta.zip_name == "V3Performance-v0.7.1-win64.zip");

    // Next-phase V3ModFramework package recognized with cross_root_upgrade flag.
    const std::string next_json = R"({
      "tag_name": "v0.6.0",
      "assets": [
        {"name": "V3ModFramework-v0.6.0-win64-v3-1.15.3.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/V3ModFramework-v0.6.0-win64-v3-1.15.3.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/SHA256SUMS.txt"}
      ]
    })";
    up::ReleaseMetadata next_meta{};
    assert(up::parse_release_metadata(next_json, "1.15.3", next_meta, "V3Performance"));
    assert(next_meta.tag_name == "v0.6.0");
    assert(next_meta.zip_name == "V3ModFramework-v0.6.0-win64-v3-1.15.3.zip");
    assert(next_meta.install_root == "V3ModFramework");
    assert(next_meta.cross_root_upgrade);
    assert(up::parse_release_metadata(next_json, "1.15.3", next_meta, "V3ModFramework"));
    assert(!next_meta.cross_root_upgrade);

    // Cross-root coexistence strictly prefers V3ModFramework-* over V3Performance-*.
    const std::string both_json = R"({
      "tag_name": "v0.6.0",
      "assets": [
        {"name": "V3Performance-v0.6.0-win64-v3-1.15.3.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/V3Performance-v0.6.0-win64-v3-1.15.3.zip"},
        {"name": "V3ModFramework-v0.6.0-win64-v3-1.15.3.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/V3ModFramework-v0.6.0-win64-v3-1.15.3.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/SHA256SUMS.txt"}
      ]
    })";
    assert(up::parse_release_metadata(both_json, "1.15.3", next_meta, "V3Performance"));
    assert(next_meta.zip_name == "V3ModFramework-v0.6.0-win64-v3-1.15.3.zip");
    assert(next_meta.install_root == "V3ModFramework");
    assert(next_meta.cross_root_upgrade);

    // Duplicate asset in exact same root/version/tier slot must still be rejected,
    // including normalized numeric equality (1.16 vs 1.16.0).
    const std::string dup_json = R"({
      "tag_name": "v0.6.0",
      "assets": [
        {"name": "V3Performance-v0.6.0-win64-v3-1.15.3.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/a.zip"},
        {"name": "V3Performance-v0.6.0-win64-v3-1.15.3.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/b.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/SHA256SUMS.txt"}
      ]
    })";
    assert(!up::parse_release_metadata(dup_json, "1.15.3", next_meta));

    const std::string dup_norm_json = R"({
      "tag_name": "v0.6.0",
      "assets": [
        {"name": "V3Performance-v0.6.0-win64-v3-1.16.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/a.zip"},
        {"name": "V3Performance-v0.6.0-win64-v3-1.16.0.zip", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/b.zip"},
        {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/NoFires/victoria3-performance-improvement/releases/download/v0.6.0/SHA256SUMS.txt"}
      ]
    })";
    assert(!up::parse_release_metadata(dup_norm_json, "1.15.3", next_meta));
}

void test_sha256_and_zip_and_rollback() {
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("v3perf_updater_test_" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    const std::filesystem::path bin = root / L"binaries";
    const std::filesystem::path play_dir = bin / L"V3Performance";
    const std::filesystem::path staging = play_dir / L".update_staging";
    const std::filesystem::path backup = play_dir / L".update_backup";
    std::filesystem::create_directories(play_dir);

    // BCrypt SHA-256 against NIST "abc" vector.
    const std::filesystem::path abc = root / L"abc.txt";
    write_text(abc, "abc");
    char hex[65]{};
    assert(up::compute_file_sha256(abc, hex));
    assert(std::strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    // SHA256SUMS parsing & conflict rejection.
    std::string found;
    const std::string sums =
        "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD *version.dll\n";
    assert(up::parse_sha256sums(sums, "version.dll", found) &&
           found == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert(!up::parse_sha256sums(sums + std::string(64, '0') + "  version.dll\n", "version.dll", found));

    // Path safety & allowlist.
    assert(!up::is_safe_zip_entry_path("../evil.dll"));
    assert(!up::is_safe_zip_entry_path("V3Performance/../evil.dll"));
    assert(!up::is_safe_zip_entry_path("C:/evil.dll"));
    assert(!up::is_safe_zip_entry_path("V3Performance\\Play.exe"));
    assert(up::is_allowlisted_member("version.dll"));
    assert(up::is_allowlisted_member("V3Performance/Play.exe"));
    assert(up::is_allowlisted_member("V3Performance/V3ModFramework.dll"));
    assert(up::is_allowlisted_member("V3Performance/content_packs/v3mf.settings/gui/V3MFSettings.gui"));
    assert(up::is_allowlisted_member("V3Performance/content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml"));
    assert(up::is_allowlisted_member("V3Performance/content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml"));
    assert(!up::is_allowlisted_member("V3Performance/content_packs/v3mf.settings/gui/custom.gui"));
    assert(up::is_allowlisted_member("V3Performance/Setup_Steam_Launch.cmd"));
    assert(up::is_allowlisted_member("V3Performance/setup_steam_launch.ps1"));
    assert(!up::is_allowlisted_member("version_orig.dll"));
    assert(!up::is_allowlisted_member("V3Performance/chain_dll.txt"));
    assert(!up::is_allowlisted_member("V3Performance/update_config.txt"));
    assert(!up::is_allowlisted_member("V3Performance/framework.ini"));
    assert(!up::is_allowlisted_member("V3Performance/V3Performance.dll"));
    assert(!up::is_allowlisted_member("V3Performance/V3Memory.dll"));
    assert(!up::is_allowlisted_member("V3Performance/V3Scheduler.dll"));
    assert(!up::is_allowlisted_member("V3Performance/plugins/v3_memory/config.ini"));
    assert(!up::is_allowlisted_member("V3Performance/plugins/thirdparty/plugin.json"));

    // ZIP with allowlisted STORED file + raw RFC 1951 BTYPE=0, BTYPE=1 (fixed Huffman),
    // BTYPE=2 (dynamic Huffman), and non-allowlisted file (must be ignored!).
    const std::vector<unsigned char> new_ver = {'a', 'b', 'c'};
    const std::vector<unsigned char> new_mem = {'H', 'e', 'l', 'l', 'o'};
    // BFINAL=1, BTYPE=00 (0x01), LEN=5, NLEN=~5 (0xfffa), "Hello"
    const std::vector<unsigned char> defl_hello = {0x01, 0x05, 0x00, 0xfa, 0xff, 'H', 'e', 'l', 'l', 'o'};

    const std::string fixed_str = "Hello world! Hello world! Hello V3Performance!";
    const std::vector<unsigned char> fixed_raw(fixed_str.begin(), fixed_str.end());
    const std::vector<unsigned char> fixed_comp = {
        0xf3,0x48,0xcd,0xc9,0xc9,0x57,0x28,0xcf,0x2f,0xca,0x49,0x51,0x54,0xf0,0xc0,0xe4,
        0x84,0x19,0x07,0xa4,0x16,0xa5,0xe5,0x17,0xe5,0x26,0xe6,0x25,0xa7,0x2a,0x02,0x00,
    };

    const std::string dyn_unit =
        "{\"tag_name\":\"v0.5.4\",\"name\":\"Victoria 3 Performance v0.5.4\","
        "\"assets\":[{\"name\":\"V3Performance-v0.5.4-win64-v3-1.15.3.zip\",\"size\":1234567},"
        "{\"name\":\"SHA256SUMS.txt\",\"size\":1024}],"
        "\"notes\":\"aaabbbcccdddeeefffggg0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ\"}\n";
    std::string dyn_str;
    for (int i = 0; i < 30; ++i) dyn_str += dyn_unit;
    const std::vector<unsigned char> dyn_raw(dyn_str.begin(), dyn_str.end());
    const std::vector<unsigned char> dyn_comp = {
        0xed,0xcf,0xcd,0x6e,0x82,0x40,0x14,0x05,0xe0,0xbd,0x4f,0x41,0x66,0x2d,0x13,0x60,
        0x00,0x7f,0x76,0xd6,0xda,0xaa,0xd5,0x6a,0x45,0xad,0xad,0x31,0x66,0x18,0x06,0x32,
        0x0b,0xa1,0x81,0x89,0x35,0x12,0xde,0xbd,0x24,0x35,0xd8,0x47,0xe8,0xe2,0x2c,0x6f,
        0x72,0xce,0xbd,0xf7,0x2b,0x89,0xe6,0xc9,0x31,0xe5,0x27,0x49,0xfa,0xe4,0x6c,0x51,
        0x8f,0xba,0xa4,0x4d,0x6e,0xf3,0x56,0x09,0x9d,0xe5,0x8a,0x1b,0xcc,0x58,0xca,0x3c,
        0xce,0xf2,0x13,0x4f,0x85,0x34,0x9a,0x18,0x2f,0x0a,0xa9,0x0b,0xd2,0xdf,0x97,0x4d,
        0x83,0xfd,0x09,0x9a,0xbf,0x41,0xf3,0x5b,0xa5,0xbe,0x6b,0x9e,0x99,0x69,0x53,0xdb,
        0xa3,0x8c,0x5e,0xd5,0x57,0x5d,0x2e,0xd4,0xb5,0x6e,0xd8,0x0e,0x73,0x3d,0xbf,0x53,
        0xb5,0x9b,0x15,0xc1,0x78,0xe0,0x78,0x7e,0xb0,0x99,0x07,0x54,0x5f,0xf4,0x3d,0x68,
        0x39,0x6e,0x75,0xa8,0x5f,0xcb,0xb4,0xac,0x4f,0x12,0xce,0x79,0x18,0x86,0x42,0x88,
        0x28,0x8a,0xa4,0x94,0x71,0x1c,0x27,0x49,0x62,0xdd,0xd6,0x75,0x7b,0x83,0x87,0xe1,
        0xe3,0xe8,0xe9,0x79,0x3c,0x99,0xbe,0xcc,0xe6,0xaf,0x8b,0xe5,0xdb,0x2a,0x58,0x6f,
        0xb6,0xef,0xbb,0x8f,0x4f,0x52,0xb5,0x4a,0xa0,0x81,0x06,0x1a,0x68,0xa0,0x81,0x06,
        0x1a,0x68,0xa0,0x81,0x06,0x1a,0x68,0xa0,0x81,0x06,0x1a,0x68,0xa0,0x81,0x06,0x1a,
        0x68,0xa0,0x81,0x06,0x1a,0x68,0xa0,0x81,0x06,0xfa,0xff,0xa0,0x7f,0x00,
    };

    const std::string utf8_cmd =
        "V3Performance/\xE8\xAE\xBE\xE7\xBD\xAESteam\xE4\xB8\x80\xE9\x94\xAE\xE5\x90\xAF\xE5\x8A\xA8.cmd";
    assert(up::is_safe_zip_entry_path(utf8_cmd));
    assert(up::is_allowlisted_member(utf8_cmd));

    const std::vector<unsigned char> good_zip = build_zip({
        {"version.dll", new_ver, {}, 0u, 0u, false},
        {"V3Performance/Play.exe", {'P', 'L', 'A', 'Y'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_memory/v3_memory.dll", new_mem, defl_hello, 8u, 0u, false},
        {"V3Performance/plugins/v3_memory/plugin.json", {'M'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_scheduler/v3_scheduler.dll", fixed_raw, fixed_comp, 8u, 0u, false},
        {"V3Performance/plugins/v3_scheduler/plugin.json", {'S'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_simulation/v3_simulation.dll", {'S'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_simulation/plugin.json", {'I'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_rendering/v3_rendering.dll", {'R'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_rendering/plugin.json", {'E'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_diagnostics/v3_diagnostics.dll", {'D'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_diagnostics/plugin.json", {'I'}, {}, 0u, 0u, false},
        {"V3Performance/V3ModFramework.dll", {'V', '3', 'M', 'F'}, {}, 0u, 0u, false},
        {"V3Performance/content_packs/v3mf.settings/gui/V3MFSettings.gui", {'G'}, {}, 0u, 0u, false},
        {"V3Performance/content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml", {'E'}, {}, 0u, 0u, false},
        {"V3Performance/content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml", {'C'}, {}, 0u, 0u, false},
        {"V3Performance/V3TaskQueue.dll", dyn_raw, dyn_comp, 8u, 0u, false},
        {utf8_cmd, {'@', 'e', 'c', 'h', 'o'}, {}, 0u, 0u, false},
        {"V3Performance/Setup_Steam_Launch.cmd", {'@', 'r', 'e', 'm'}, {}, 0u, 0u, false},
        {"V3Performance/setup_steam_launch.ps1", {'#', 'p', 's', '1'}, {}, 0u, 0u, false},
        {"V3Performance/chain_dll.txt", {'X'}, {}, 0u, 0u, false},
        {"version_orig.dll", {'X'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/other.dll", {'X'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/other/plugin.json", {'X'}, {}, 0u, 0u, false},
        {"V3Performance/plugins/v3_memory/config.ini", {'X'}, {}, 0u, 0u, false},
        {"V3Performance/framework.ini", {'X'}, {}, 0u, 0u, false},
    });
    const std::filesystem::path zip_file = root / L"good.zip";
    write_bytes(zip_file, good_zip);
    std::vector<std::string> members;
    std::string err;
    assert(up::extract_allowlisted_zip(zip_file, staging, sums, members, err));
    assert(members.size() == 20u);
    assert(read_text(staging / L"V3Performance" / L"V3ModFramework.dll") == "V3MF");
    assert(read_text(staging / L"V3Performance/plugins/v3_scheduler/v3_scheduler.dll") == fixed_str);
    assert(read_text(staging / L"V3Performance/plugins/v3_memory/v3_memory.dll") == "Hello");
    assert(read_text(staging / L"V3Performance" / L"V3TaskQueue.dll") == dyn_str);
    assert(read_text(staging / L"V3Performance" / L"Setup_Steam_Launch.cmd") == "@rem");
    assert(read_text(staging / L"V3Performance" / L"setup_steam_launch.ps1") == "#ps1");
    assert(!std::filesystem::exists(staging / L"V3Performance" / L"chain_dll.txt"));

    // Conflicting SHA256SUMS entry for an allowlisted member must be rejected.
    const std::string bad_sums = sums + std::string(64, '0') + "  version.dll\n";
    assert(!up::extract_allowlisted_zip(zip_file, staging, bad_sums, members, err) &&
           err == "member_sha256_conflict");

    // Benign directory entry is skipped cleanly; traversal directory entry is rejected.
    write_bytes(zip_file, build_zip({
        {"V3Performance/", {}, {}, 0u, 0u, false},
        {"version.dll", new_ver, {}, 0u, 0u, false},
    }));
    assert(up::extract_allowlisted_zip(zip_file, staging, sums, members, err));
    assert(members.size() == 1u && members[0] == "version.dll");
    write_bytes(zip_file, build_zip({{"../evil/", {}, {}, 0u, 0u, false}}));
    assert(!up::extract_allowlisted_zip(zip_file, staging, "", members, err) && err == "zip_unsafe_path");

    // 32-bit wrap local_off (0xfffffff0) must be rejected without OOB read.
    {
        std::vector<unsigned char> wrapped = build_zip({{"version.dll", new_ver, {}, 0u, 0u, false}});
        const std::uint32_t eocd_pos = static_cast<std::uint32_t>(wrapped.size() - 22u);
        std::uint32_t cd_off = 0;
        std::memcpy(&cd_off, wrapped.data() + eocd_pos + 16u, 4u);
        const std::uint32_t bad_local_off = 0xfffffff0u;
        std::memcpy(wrapped.data() + cd_off + 42u, &bad_local_off, 4u);
        write_bytes(zip_file, wrapped);
        assert(!up::extract_allowlisted_zip(zip_file, staging, "", members, err) &&
               err == "zip_bad_local_header");
    }

    // Spoofed PK\x05\x06 signature inside EOCD comment must not fool EOCD scan.
    {
        std::vector<unsigned char> commented = build_zip({{"version.dll", new_ver, {}, 0u, 0u, false}});
        const std::size_t eocd_pos = commented.size() - 22u;
        std::string fake_comment = "hello";
        fake_comment.push_back('P');
        fake_comment.push_back('K');
        fake_comment.push_back('\x05');
        fake_comment.push_back('\x06');
        fake_comment.append(20u, 'z');  // 29 bytes total, fake EOCD comment_len != remaining tail
        const std::uint16_t clen = static_cast<std::uint16_t>(fake_comment.size());
        std::memcpy(commented.data() + eocd_pos + 20u, &clen, 2u);
        commented.insert(commented.end(), fake_comment.begin(), fake_comment.end());
        write_bytes(zip_file, commented);
        assert(up::extract_allowlisted_zip(zip_file, staging, sums, members, err));
        assert(members.size() == 1u && members[0] == "version.dll");
    }

    // ZIP64 EOCD sentinel rejected cleanly.
    {
        std::vector<unsigned char> z64 = build_zip({{"version.dll", new_ver, {}, 0u, 0u, false}});
        const std::size_t eocd_pos = z64.size() - 22u;
        const std::uint16_t sentinel = 0xffffu;
        std::memcpy(z64.data() + eocd_pos + 8u, &sentinel, 2u);
        std::memcpy(z64.data() + eocd_pos + 10u, &sentinel, 2u);
        write_bytes(zip_file, z64);
        assert(!up::extract_allowlisted_zip(zip_file, staging, "", members, err) &&
               err == "zip_bad_eocd");
    }

    // Zip-slip rejection.
    write_bytes(zip_file, build_zip({{"../escape.dll", {'x'}, {}, 0u, 0u, false}}));
    assert(!up::extract_allowlisted_zip(zip_file, staging, "", members, err) && err == "zip_unsafe_path");

    // CRC mismatch rejection.
    write_bytes(zip_file, build_zip({{"version.dll", new_ver, {}, 0u, 0xdeadbeefu, true}}));
    assert(!up::extract_allowlisted_zip(zip_file, staging, "", members, err) && err == "zip_crc_mismatch");

    // A standard update must install missing plugin pairs and restore an absent host.
    write_bytes(zip_file, good_zip);
    assert(up::extract_allowlisted_zip(zip_file, staging, sums, members, err));
    const auto framework = play_dir / L"V3ModFramework.dll";
    const auto is_new = [&](const std::filesystem::path& path) {
        return path == framework || path.parent_path() == play_dir / L"plugins/v3_diagnostics";
    };
    std::vector<std::pair<std::filesystem::path, std::string>> expected;
    for (const auto& member : members) {
        const std::filesystem::path rel = std::u8string(member.begin(), member.end());
        if (!is_new(bin / rel)) write_text(bin / rel, "OLD_" + member);
        expected.emplace_back(bin / rel, read_text(staging / rel));
    }
    write_text(play_dir / L"chain_dll.txt", "version_orig.dll\n");
    write_text(bin / L"version_orig.dll", "PARTNER");
    write_text(play_dir / L"plugins" / L"other.dll", "PLUGIN");
    write_text(play_dir / L"plugins/other/plugin.json", "THIRD PARTY");
    write_text(play_dir / L"plugins/v3_memory/config.ini", "PREFERENCES");
    write_text(play_dir / L"framework.ini", "[plugins]\ndisabled=v3_rendering\n");
    const auto gui = play_dir / L"content_packs/v3mf.settings/gui/V3MFSettings.gui";
    const auto gui_text = read_text(gui);
    char gui_hash[65]{};
    assert(up::compute_file_sha256(gui, gui_hash));
    const auto preserved = play_dir / (std::string("V3MFSettings.gui.") + gui_hash + ".bak");
    write_text(preserved, "USER");
    DWORD werr = 0;
    auto partial = members;
    partial.erase(partial.begin() + 3); // Missing v3_memory/plugin.json.
    assert(!up::apply_staged_update(bin, staging, backup, partial, err, werr));
    assert(err == "incomplete_standard_package" && !std::filesystem::exists(backup));
    partial.push_back(partial.back());
    assert(!up::apply_staged_update(bin, staging, backup, partial, err, werr));
    assert(err == "incomplete_standard_package" && !std::filesystem::exists(backup));
    assert(!up::apply_staged_update(bin, staging, backup, members, err, werr));
    assert(err == "resource_backup_failed" && read_text(preserved) == "USER");
    assert(read_text(gui) == gui_text && !std::filesystem::exists(framework));
    std::filesystem::remove(preserved);
    const auto check_partner = [&] {
        assert(read_text(play_dir / L"chain_dll.txt") == "version_orig.dll\n");
        assert(read_text(bin / L"version_orig.dll") == "PARTNER");
        assert(read_text(play_dir / L"plugins" / L"other.dll") == "PLUGIN");
        assert(read_text(play_dir / L"plugins/other/plugin.json") == "THIRD PARTY");
        assert(read_text(play_dir / L"plugins/v3_memory/config.ini") == "PREFERENCES");
        assert(read_text(play_dir / L"framework.ini") == "[plugins]\ndisabled=v3_rendering\n");
    };

    // Block the last replacement, after Play.exe was renamed and the framework was added.
    HANDLE lock_h = CreateFileW((play_dir / L"setup_steam_launch.ps1").c_str(), GENERIC_READ,
                                FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(lock_h != INVALID_HANDLE_VALUE);
    assert(!up::apply_staged_update(bin, staging, backup, members, err, werr));
    CloseHandle(lock_h);
    assert(err == "replace_file_failed");
    assert(!std::filesystem::exists(framework));
    assert(!std::filesystem::exists(play_dir / L"Play.exe.old"));
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (is_new(expected[i].first)) assert(!std::filesystem::exists(expected[i].first));
        else assert(read_text(expected[i].first) == "OLD_" + members[i]);
    }
    check_partner();

    // Retry the same staged files without a second download.
    assert(up::apply_staged_update(bin, staging, backup, members, err, werr));
    for (const auto& [path, content] : expected) assert(read_text(path) == content);
    assert(read_text(framework) == "V3MF");
    assert(read_text(gui) == "G" && read_text(preserved) == gui_text);
    assert(read_text(play_dir / L"Play.exe.old") == "OLD_V3Performance/Play.exe");
    check_partner();
    up::cleanup_old_launcher(play_dir / L"Play.exe");
    assert(!std::filesystem::exists(play_dir / L"Play.exe.old"));

    // Opt-out via update_config.txt.
    assert(up::is_auto_update_enabled(play_dir, false));
    assert(!up::is_auto_update_enabled(play_dir, true));
    write_text(play_dir / L"update_config.txt", "auto_update=off\n");
    assert(!up::is_auto_update_enabled(play_dir, false));

    std::filesystem::remove_all(root, ec);
}

std::vector<ZipItem> build_20_member_items(const std::string& root_name, const std::string& tag) {
    auto bytes = [&](const std::string& s) {
        return std::vector<unsigned char>(s.begin(), s.end());
    };
    const std::string p = root_name + "/";
    return {
        {"version.dll", bytes(tag + "_version"), {}, 0u, 0u, false},
        {p + "Play.exe", bytes(tag + "_play"), {}, 0u, 0u, false},
        {p + "V3TaskQueue.dll", bytes(tag + "_tq"), {}, 0u, 0u, false},
        {p + "V3ModFramework.dll", bytes(tag + "_fw"), {}, 0u, 0u, false},
        {p + "plugins/v3_scheduler/v3_scheduler.dll", bytes(tag + "_sch"), {}, 0u, 0u, false},
        {p + "plugins/v3_scheduler/plugin.json", bytes(tag + "_schj"), {}, 0u, 0u, false},
        {p + "plugins/v3_memory/v3_memory.dll", bytes(tag + "_mem"), {}, 0u, 0u, false},
        {p + "plugins/v3_memory/plugin.json", bytes(tag + "_memj"), {}, 0u, 0u, false},
        {p + "plugins/v3_simulation/v3_simulation.dll", bytes(tag + "_sim"), {}, 0u, 0u, false},
        {p + "plugins/v3_simulation/plugin.json", bytes(tag + "_simj"), {}, 0u, 0u, false},
        {p + "plugins/v3_rendering/v3_rendering.dll", bytes(tag + "_ren"), {}, 0u, 0u, false},
        {p + "plugins/v3_rendering/plugin.json", bytes(tag + "_renj"), {}, 0u, 0u, false},
        {p + "plugins/v3_diagnostics/v3_diagnostics.dll", bytes(tag + "_dia"), {}, 0u, 0u, false},
        {p + "plugins/v3_diagnostics/plugin.json", bytes(tag + "_diaj"), {}, 0u, 0u, false},
        {p + "content_packs/v3mf.settings/gui/V3MFSettings.gui", bytes(tag + "_gui"), {}, 0u, 0u, false},
        {p + "content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml", bytes(tag + "_en"), {}, 0u, 0u, false},
        {p + "content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml", bytes(tag + "_zh"), {}, 0u, 0u, false},
        {p + "\xE8\xAE\xBE\xE7\xBD\xAESteam\xE4\xB8\x80\xE9\x94\xAE\xE5\x90\xAF\xE5\x8A\xA8.cmd", bytes(tag + "_cmdzh"), {}, 0u, 0u, false},
        {p + "Setup_Steam_Launch.cmd", bytes(tag + "_cmden"), {}, 0u, 0u, false},
        {p + "setup_steam_launch.ps1", bytes(tag + "_ps1"), {}, 0u, 0u, false},
    };
}

std::string escape_vdf_str(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    return out;
}

void write_mock_steam(const std::filesystem::path& steam_root,
                      const std::string& launch_options) {
    write_text(steam_root / L"config" / L"loginusers.vdf",
               "\"users\"\r\n{\r\n\t\"76561197960266528\"\r\n\t{\r\n"
               "\t\t\"AccountName\"\t\t\"tester\"\r\n"
               "\t\t\"PersonaName\"\t\t\"Tester\"\r\n"
               "\t\t\"MostRecent\"\t\t\"1\"\r\n"
               "\t\t\"Timestamp\"\t\t\"1700000000\"\r\n"
               "\t}\r\n}\r\n");
    write_text(steam_root / L"userdata" / L"800" / L"config" / L"localconfig.vdf",
               "\"UserLocalConfigStore\"\r\n{\r\n\t\"Software\"\r\n\t{\r\n"
               "\t\t\"Valve\"\r\n\t\t{\r\n\t\t\t\"Steam\"\r\n\t\t\t{\r\n"
               "\t\t\t\t\"apps\"\r\n\t\t\t\t{\r\n"
               "\t\t\t\t\t\"281990\"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t\"LaunchOptions\"\t\t\"-other\"\r\n\t\t\t\t\t}\r\n"
               "\t\t\t\t\t\"529340\"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t\"LaunchOptions\"\t\t\"" +
                   escape_vdf_str(launch_options) +
                   "\"\r\n\t\t\t\t\t}\r\n"
               "\t\t\t\t}\r\n\t\t\t}\r\n\t\t}\r\n\t}\r\n}\r\n");
}

void test_parameterized_allowlist_mixed_root_retired_and_guards() {
    assert(up::is_valid_install_root("V3Performance"));
    assert(up::is_valid_install_root("V3ModFramework"));
    assert(!up::is_valid_install_root("OtherRoot"));
    assert(up::is_allowlisted_member("V3ModFramework/Play.exe", "V3ModFramework"));
    assert(up::is_allowlisted_member("V3ModFramework/V3ModFramework.dll", "V3ModFramework"));
    assert(!up::is_allowlisted_member("V3ModFramework/Play.exe", "V3Performance"));
    assert(!up::is_allowlisted_member("V3Performance/Play.exe", "V3ModFramework"));

    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("v3perf_updater_ext_" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    const std::filesystem::path bin = root / L"binaries";
    const std::filesystem::path v3p = bin / L"V3Performance";
    const std::filesystem::path staging = root / L"staging";
    const std::filesystem::path backup = root / L"backup";

    // Mixed-root ZIP MUST be rejected.
    auto mixed_items = build_20_member_items("V3ModFramework", "NEW");
    mixed_items.push_back({"V3Performance/Play.exe", {'X'}, {}, 0u, 0u, false});
    const std::filesystem::path mixed_zip = root / L"mixed.zip";
    write_bytes(mixed_zip, build_zip(mixed_items));
    std::vector<std::string> members;
    std::string err;
    assert(!up::extract_allowlisted_zip(mixed_zip, staging, "", members, err, "V3ModFramework"));
    assert(err == "zip_mixed_install_roots");
    assert(members.empty());

    // Valid V3Performance 20-member ZIP for in-place guards & retired 3 DLL tests.
    const std::filesystem::path v3p_zip = root / L"v3p.zip";
    write_bytes(v3p_zip, build_zip(build_20_member_items("V3Performance", "NEW")));
    assert(up::extract_allowlisted_zip(v3p_zip, staging, "", members, err, "V3Performance"));
    assert(members.size() == 20u);

    // Seed existing install + retired 4 legacy files (incl. MinHook-LICENSE.txt).
    for (const auto& m : members) {
        const std::filesystem::path rel = std::u8string(m.begin(), m.end());
        write_text(bin / rel, "OLD_" + m);
    }
    write_text(v3p / L"V3Performance.dll", "OLD_V3P");
    write_text(v3p / L"V3Memory.dll", "OLD_V3MEM");
    write_text(v3p / L"V3Scheduler.dll", "OLD_V3SCH");
    write_text(v3p / L"MinHook-LICENSE.txt", "OLD_MH_LIC");

    DWORD werr = 0;
    // Guard 1: Corrupt/unverified V3ModFramework/install_receipt.json blocks in-place apply.
    write_text(bin / L"V3ModFramework" / L"install_receipt.json", "{}");
    assert(!up::apply_staged_update(bin, staging, backup, members, err, werr, "V3Performance"));
    assert(err == "legacy_framework_receipt_present");
    std::filesystem::remove_all(bin / L"V3ModFramework", ec);

    // Guard 2: chain_dll.txt pointing to v3mod_framework.dll blocks in-place apply.
    write_text(v3p / L"chain_dll.txt", "v3mod_framework.dll\n");
    assert(!up::apply_staged_update(bin, staging, backup, members, err, werr, "V3Performance"));
    assert(err == "legacy_chain_hijack_detected");
    std::filesystem::remove(v3p / L"chain_dll.txt", ec);

    // Retired legacy file lock failure rolls back BOTH the 20 files AND already-deleted retired files.
    HANDLE lock_ret = CreateFileW((v3p / L"V3Scheduler.dll").c_str(), GENERIC_READ,
                                  FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(lock_ret != INVALID_HANDLE_VALUE);
    assert(!up::apply_staged_update(bin, staging, backup, members, err, werr, "V3Performance"));
    CloseHandle(lock_ret);
    assert(err == "retire_legacy_dll_failed");
    assert(read_text(v3p / L"V3Performance.dll") == "OLD_V3P");
    assert(read_text(v3p / L"V3Memory.dll") == "OLD_V3MEM");
    assert(read_text(v3p / L"V3Scheduler.dll") == "OLD_V3SCH");
    assert(read_text(v3p / L"MinHook-LICENSE.txt") == "OLD_MH_LIC");
    assert(read_text(bin / L"version.dll") == "OLD_version.dll");
    assert(!std::filesystem::exists(v3p / L"Play.exe.old"));

    // Once unlocked, apply succeeds and retires all 4 obsolete files cleanly.
    assert(up::apply_staged_update(bin, staging, backup, members, err, werr, "V3Performance"));
    assert(read_text(bin / L"version.dll") == "NEW_version");
    assert(!std::filesystem::exists(v3p / L"V3Performance.dll"));
    assert(!std::filesystem::exists(v3p / L"V3Memory.dll"));
    assert(!std::filesystem::exists(v3p / L"V3Scheduler.dll"));
    assert(!std::filesystem::exists(v3p / L"MinHook-LICENSE.txt"));

    std::filesystem::remove_all(root, ec);
}

std::filesystem::path long_canonical_temp_dir() {
    std::error_code ec;
    const std::filesystem::path base = std::filesystem::canonical(std::filesystem::temp_directory_path(), ec);
    const std::filesystem::path p = ec ? std::filesystem::temp_directory_path() : base;
    wchar_t buf[32768]{};
    const DWORD n = GetLongPathNameW(p.c_str(), buf, 32768u);
    if (n > 0u && n < 32768u) {
        return std::filesystem::path(buf);
    }
    return p;
}

void test_cross_root_upgrade_conflicts_and_full_vdf_rollback() {
    std::error_code ec;
    const std::filesystem::path root =
        long_canonical_temp_dir() /
        ("v3perf_cross_root_" + std::to_string(GetCurrentProcessId()));
    ec.clear();
    std::filesystem::remove_all(root, ec);

    // Locate real setup_steam_launch.ps1 relative to repository root (when run from repo or via __FILE__).
    const std::filesystem::path this_src = std::filesystem::path(__FILE__).parent_path();
    const std::filesystem::path real_ps1 = std::filesystem::absolute(this_src / L"steam" / L"setup_steam_launch.ps1");
    assert(std::filesystem::is_regular_file(real_ps1));

    const auto stage_v3mf = [&](const std::filesystem::path& zip_path,
                                const std::filesystem::path& staging_dir,
                                std::vector<std::string>& out_members) {
        std::error_code sec;
        std::filesystem::remove_all(staging_dir, sec);
        write_bytes(zip_path, build_zip(build_20_member_items("V3ModFramework", "NEXT")));
        std::string err;
        assert(up::extract_allowlisted_zip(zip_path, staging_dir, "", out_members, err, "V3ModFramework"));
        assert(out_members.size() == 20u);
    };

    // Case 1: Clean V3Performance -> V3ModFramework cross-root upgrade + Steam VDF switch.
    {
        const std::filesystem::path bin = root / L"case1" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"case1" / L"staging";
        const std::filesystem::path backup = root / L"case1" / L"backup";
        const std::filesystem::path steam = root / L"case1" / L"Steam";

        std::vector<std::string> members;
        stage_v3mf(root / L"case1" / L"next.zip", staging, members);
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3p / L"V3TaskQueue.dll", "OLD_TQ");
        write_text(v3p / L"V3Performance.dll", "OLD_RETIRED");
        write_text(v3p / L"framework.ini", "[plugins]\nuser_setting=1\n");
        write_text(v3p / L"plugins" / L"custom_mod" / L"custom_mod.dll", "CUSTOM_DLL");
        write_text(v3p / L"logs" / L"session.log", "SESSION_LOG");
        write_text(bin / L"freight" / L"freight.dll", "PROTECTED_FREIGHT");

        const std::string old_launch =
            "\"" + (v3p / L"Play.exe").string() + "\" --no-update --steam-wrap -- %command% -debug_mode";
        write_mock_steam(steam, old_launch);

        up::CrossRootOptions opts{};
        opts.source_root = "V3Performance";
        opts.target_root = "V3ModFramework";
        opts.steam_root = steam;
        opts.steam_script_override = real_ps1;
        opts.skip_steam_check = true;
        up::CrossRootResult res{};
        std::string err;
        DWORD werr = 0;
        assert(up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(!res.has_unresolved_conflicts);
        assert(res.source_root_removed);
        assert(res.steam_switch_attempted && res.steam_switch_updated);
        assert(!std::filesystem::exists(v3p));
        assert(read_text(bin / L"version.dll") == "NEXT_version");
        assert(read_text(v3mf / L"Play.exe") == "NEXT_play");
        assert(read_text(v3mf / L"framework.ini") == "[plugins]\nuser_setting=1\n");
        assert(read_text(v3mf / L"plugins" / L"custom_mod" / L"custom_mod.dll") == "CUSTOM_DLL");
        assert(read_text(v3mf / L"logs" / L"session.log") == "SESSION_LOG");
        assert(read_text(bin / L"freight" / L"freight.dll") == "PROTECTED_FREIGHT");
        assert(!res.reapproval_required.empty());

        const std::string vdf = read_text(steam / L"userdata" / L"800" / L"config" / L"localconfig.vdf");
        assert(vdf.find(escape_vdf_str((v3mf / L"Play.exe").string())) != std::string::npos);
        assert(vdf.find("--no-update --steam-wrap -- %command% -debug_mode") != std::string::npos);
    }

    // Case 2: Unidentified existing target V3ModFramework/ (missing receipt or containing Play.exe) refused.
    {
        const std::filesystem::path bin = root / L"case2" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"case2" / L"staging";
        const std::filesystem::path backup = root / L"case2" / L"backup";

        std::vector<std::string> members;
        stage_v3mf(root / L"case2" / L"next.zip", staging, members);
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3mf / L"framework.ini", "UNKNOWN_DIR");

        up::CrossRootOptions opts{};
        opts.skip_steam_switch = true;
        up::CrossRootResult res{};
        std::string err;
        DWORD werr = 0;
        assert(!up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(err == "unidentified_target_root");
        assert(read_text(v3mf / L"framework.ini") == "UNKNOWN_DIR");

        // Even with Play.exe present, must be refused as target_root_contains_current_binaries.
        write_text(v3mf / L"Play.exe", "OTHER_PLAY");
        assert(!up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(err == "target_root_contains_current_binaries");
        assert(read_text(v3mf / L"Play.exe") == "OTHER_PLAY");
    }

    // Case 3: Verified legacy standalone/chain V3ModFramework/ with conflicting user file keeps BOTH sides & old root.
    {
        const std::filesystem::path bin = root / L"case3" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"case3" / L"staging";
        const std::filesystem::path backup = root / L"case3" / L"backup";

        std::vector<std::string> members;
        stage_v3mf(root / L"case3" / L"next.zip", staging, members);
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(bin / L"v3mod_framework.dll", "LEGACY_HOST_DLL");
        write_text(bin / L"partner.dll", "PARTNER_DLL");
        char legacy_sha[65]{};
        assert(up::compute_file_sha256(bin / L"v3mod_framework.dll", legacy_sha));
        write_text(v3mf / L"install_receipt.json",
                   std::string("{\"schema_version\":1,\"mode\":\"chain\",\"installed_dll_name\":\"v3mod_framework.dll\",") +
                       "\"installed_dll_sha256\":\"" + legacy_sha + "\",\"chained_next_dll\":\"partner.dll\"}");
        write_text(v3mf / L"framework.ini", "TARGET_V3MF_INI");
        write_text(v3mf / L"trust" / L"old.allow", "LEGACY_GRANT");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3p / L"chain_dll.txt", "v3mod_framework.dll\n");
        write_text(v3p / L"framework.ini", "SOURCE_V3P_INI");
        char src_ini_sha[65]{};
        assert(up::compute_file_sha256(v3p / L"framework.ini", src_ini_sha));

        up::CrossRootOptions opts{};
        opts.skip_steam_switch = true;
        up::CrossRootResult res{};
        std::string err;
        DWORD werr = 0;
        assert(up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(res.has_unresolved_conflicts);
        assert(!res.source_root_removed);
        assert(std::filesystem::exists(v3p));  // Old root preserved due to unresolved conflict!
        assert(read_text(v3mf / L"framework.ini") == "TARGET_V3MF_INI");
        const std::filesystem::path conflict_copy =
            v3mf / (std::string("framework.ini.legacy_v3mf.") + std::string(src_ini_sha, 8u) + ".conflict");
        assert(read_text(conflict_copy) == "SOURCE_V3P_INI");
        assert(read_text(v3mf / L"chain_dll.txt") == "partner.dll\n");
        assert(!std::filesystem::exists(bin / L"v3mod_framework.dll"));
        assert(!std::filesystem::exists(v3mf / L"trust"));
        assert(read_text(v3mf / L"trust.legacy_backup" / L"old.allow") == "LEGACY_GRANT");
    }

    // Case 4: Failure AFTER Steam VDF switch rolls back BOTH files AND Steam localconfig.vdf atomically.
    {
        const std::filesystem::path bin = root / L"case4" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"case4" / L"staging";
        const std::filesystem::path backup = root / L"case4" / L"backup";
        const std::filesystem::path steam = root / L"case4" / L"Steam";

        std::vector<std::string> members;
        stage_v3mf(root / L"case4" / L"next.zip", staging, members);
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3p / L"framework.ini", "USER_INI");
        write_text(v3p / L"locked.bin", "LOCK_ME");

        const std::string old_launch =
            "\"" + (v3p / L"Play.exe").string() + "\" --steam-wrap -- %command% -rollback_test";
        write_mock_steam(steam, old_launch);
        const std::filesystem::path vdf_path = steam / L"userdata" / L"800" / L"config" / L"localconfig.vdf";
        const std::string vdf_before = read_text(vdf_path);

        // Lock a file inside V3Performance so Phase 5 source cleanup fails after Phase 4 VDF switch!
        HANDLE lock_h = CreateFileW((v3p / L"locked.bin").c_str(), GENERIC_READ,
                                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        assert(lock_h != INVALID_HANDLE_VALUE);

        up::CrossRootOptions opts{};
        opts.steam_root = steam;
        opts.steam_script_override = real_ps1;
        opts.skip_steam_check = true;
        up::CrossRootResult res{};
        std::string err;
        DWORD werr = 0;
        assert(!up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        CloseHandle(lock_h);

        assert(err == "cleanup_source_root_failed");
        assert(res.steam_switch_attempted && res.steam_switch_updated && res.steam_rolled_back);
        // Steam VDF must be restored byte-for-byte to pre-switch state!
        assert(read_text(vdf_path) == vdf_before);
        // Files and directories must be rolled back completely!
        assert(!std::filesystem::exists(v3mf));
        assert(read_text(bin / L"version.dll") == "OLD_VER");
        assert(read_text(v3p / L"Play.exe") == "OLD_PLAY");
        assert(read_text(v3p / L"framework.ini") == "USER_INI");
        assert(read_text(v3p / L"locked.bin") == "LOCK_ME");
    }

    // Case 5: Player without Steam wrapper MUST NOT have localconfig.vdf overwritten on cross-root upgrade.
    {
        const std::filesystem::path bin = root / L"case5" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"case5" / L"staging";
        const std::filesystem::path backup = root / L"case5" / L"backup";
        const std::filesystem::path steam = root / L"case5" / L"Steam";

        std::vector<std::string> members;
        stage_v3mf(root / L"case5" / L"next.zip", staging, members);
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_mock_steam(steam, "-debug_mode");
        const std::filesystem::path vdf_path = steam / L"userdata" / L"800" / L"config" / L"localconfig.vdf";
        const std::string vdf_before = read_text(vdf_path);

        up::CrossRootOptions opts{};
        opts.steam_root = steam;
        opts.steam_script_override = real_ps1;
        opts.skip_steam_check = true;
        up::CrossRootResult res{};
        std::string err;
        DWORD werr = 0;
        assert(up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(res.steam_switch_attempted && !res.steam_switch_updated);
        assert(res.source_root_removed && !std::filesystem::exists(v3p));
        assert(read_text(v3mf / L"Play.exe") == "NEXT_play");
        assert(read_text(vdf_path) == vdf_before);
    }

    // Case 6: Cross-root preserves player-edited settings pack assets as .<sha64>.bak,
    // rolls back on .bak conflict, widens 8-hex conflict names on collision, and rejects target dir type conflict.
    {
        const std::filesystem::path bin = root / L"case6" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"case6" / L"staging";
        const std::filesystem::path backup = root / L"case6" / L"backup";

        std::vector<std::string> members;
        stage_v3mf(root / L"case6" / L"next.zip", staging, members);
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        const std::filesystem::path edited_gui =
            v3p / L"content_packs" / L"v3mf.settings" / L"gui" / L"V3MFSettings.gui";
        write_text(edited_gui, "PLAYER_EDITED_CROSS_ROOT_GUI");
        char gui_sha[65]{};
        assert(up::compute_file_sha256(edited_gui, gui_sha));

        up::CrossRootOptions opts{};
        opts.skip_steam_switch = true;
        up::CrossRootResult res{};
        std::string err;
        DWORD werr = 0;
        assert(up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(res.source_root_removed && !std::filesystem::exists(v3p));
        const std::filesystem::path preserved_bak =
            v3mf / (std::string("V3MFSettings.gui.") + gui_sha + ".bak");
        assert(read_text(preserved_bak) == "PLAYER_EDITED_CROSS_ROOT_GUI");
        assert(read_text(v3mf / L"content_packs" / L"v3mf.settings" / L"gui" / L"V3MFSettings.gui") == "NEXT_gui");
    }

    // Case 7: 8-hex conflict filename collision widens to 16-hex without overwriting, and
    // target directory colliding with source regular file aborts with rollback.
    {
        const std::filesystem::path bin = root / L"case7" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"case7" / L"staging";
        const std::filesystem::path backup = root / L"case7" / L"backup";

        std::vector<std::string> members;
        stage_v3mf(root / L"case7" / L"next.zip", staging, members);
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(bin / L"v3mod_framework.dll", "LEGACY_HOST_7");
        char legacy_sha[65]{};
        assert(up::compute_file_sha256(bin / L"v3mod_framework.dll", legacy_sha));
        write_text(v3mf / L"install_receipt.json",
                   std::string("{\"schema_version\":1,\"mode\":\"chain\",\"installed_dll_name\":\"v3mod_framework.dll\",") +
                       "\"installed_dll_sha256\":\"" + legacy_sha + "\"}");
        write_text(v3mf / L"framework.ini", "TARGET_INI_7");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3p / L"chain_dll.txt", "v3mod_framework.dll\n");
        write_text(v3p / L"framework.ini", "SOURCE_INI_7");
        char src_sha[65]{};
        assert(up::compute_file_sha256(v3p / L"framework.ini", src_sha));
        // Pre-occupy the 8-hex conflict slot with distinct content to verify 16-hex widening.
        const std::filesystem::path slot8 =
            v3mf / (std::string("framework.ini.legacy_v3mf.") + std::string(src_sha, 8u) + ".conflict");
        write_text(slot8, "PREEXISTING_OTHER_CONFLICT");

        // Sub-case 7a: Target directory colliding with source file must fail & roll back cleanly.
        write_text(v3p / L"clash.txt", "FILE_IN_SOURCE");
        std::filesystem::create_directories(v3mf / L"clash.txt");
        write_text(v3mf / L"clash.txt" / L"inside.txt", "DIR_IN_TARGET");

        up::CrossRootOptions opts{};
        opts.skip_steam_switch = true;
        up::CrossRootResult res{};
        std::string err;
        DWORD werr = 0;
        assert(!up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(err == "target_path_type_conflict");
        assert(read_text(bin / L"version.dll") == "OLD_VER");
        assert(read_text(v3mf / L"clash.txt" / L"inside.txt") == "DIR_IN_TARGET");
        assert(read_text(slot8) == "PREEXISTING_OTHER_CONFLICT");

        // Sub-case 7b: Remove dir clash -> succeeds with widened 16-hex conflict copy, preserving slot8 untouched.
        std::filesystem::remove_all(v3mf / L"clash.txt", ec);
        assert(up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(res.has_unresolved_conflicts && !res.source_root_removed);
        assert(read_text(slot8) == "PREEXISTING_OTHER_CONFLICT");
        const std::filesystem::path slot16 =
            v3mf / (std::string("framework.ini.legacy_v3mf.") + std::string(src_sha, 16u) + ".conflict");
        assert(read_text(slot16) == "SOURCE_INI_7");
    }

    std::filesystem::remove_all(root, ec);
}

void test_repair_helpers_takeover_pure_data_trust_and_deferred_steam() {
    std::error_code ec;
    const std::filesystem::path root =
        long_canonical_temp_dir() /
        ("v3perf_new_flows_" + std::to_string(GetCurrentProcessId()));
    ec.clear();
    std::filesystem::remove_all(root, ec);

    const std::filesystem::path real_ps1 =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path() / L"steam" / L"setup_steam_launch.ps1");
    assert(std::filesystem::is_regular_file(real_ps1));

    // 1. should_apply_remote_release + cooldown + path_key normalization.
    assert(up::should_apply_remote_release("v0.6.0", "v0.5.7", false, false));
    assert(up::should_apply_remote_release("v0.5.7", "v0.5.7", true, false));
    assert(up::should_apply_remote_release("v0.5.7", "v0.5.7", false, true));
    assert(!up::should_apply_remote_release("v0.5.7", "v0.5.7", false, false));
    assert(!up::should_apply_remote_release("v0.5.6", "v0.5.7", true, true));

    char pk_a[65]{}, pk_b[65]{};
    assert(up::compute_v3mf_path_key(L"C:\\Games/V3\\V3Performance\\Plugins\\MyMod\\my.dll", pk_a));
    assert(up::compute_v3mf_path_key(L"c:\\games\\v3\\v3performance\\plugins\\mymod\\MY.DLL", pk_b));
    assert(std::strcmp(pk_a, pk_b) == 0 && std::strlen(pk_a) == 64u);

    const std::filesystem::path cd_dir = root / L"cd";
    std::filesystem::create_directories(cd_dir);
    assert(!up::is_repair_in_cooldown(cd_dir, "v0.5.7"));
    up::record_repair_failure(cd_dir, "v0.5.7");
    assert(!up::is_repair_in_cooldown(cd_dir, "v0.5.7"));
    up::record_repair_failure(cd_dir, "v0.5.7");
    assert(up::is_repair_in_cooldown(cd_dir, "v0.5.7"));
    assert(!up::is_repair_in_cooldown(cd_dir, "v0.5.8"));
    up::record_repair_failure(cd_dir, "v0.5.8");
    assert(!up::is_repair_in_cooldown(cd_dir, "v0.5.7"));
    up::clear_repair_cooldown(cd_dir);
    assert(!up::is_repair_in_cooldown(cd_dir, "v0.5.8"));

    // 2. has_missing_required_files & safe offline cleanup_retired_legacy_files.
    {
        const std::filesystem::path bin = root / L"layout" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const auto items = build_20_member_items("V3Performance", "CUR");
        for (const auto& it : items) {
            const std::filesystem::path rel = std::u8string(it.name.begin(), it.name.end());
            write_bytes(bin / rel, it.raw);
        }
        write_text(v3p / L"V3Performance.dll", "RET1");
        write_text(v3p / L"V3Memory.dll", "RET2");
        write_text(v3p / L"V3Scheduler.dll", "RET3");
        write_text(v3p / L"MinHook-LICENSE.txt", "RET4");
        write_text(v3p / L"framework.ini", "[plugins]\ndisabled=v3_rendering\n");
        assert(!up::has_missing_required_files(bin, v3p));
        assert(up::has_retired_legacy_files(bin, v3p));

        // Missing plugin DLL keeps retired files untouched (offline trampoline safety!).
        const std::filesystem::path ren_dll = v3p / L"plugins" / L"v3_rendering" / L"v3_rendering.dll";
        const std::string ren_saved = read_text(ren_dll);
        std::filesystem::remove(ren_dll);
        assert(up::has_missing_required_files(bin, v3p));
        assert(!up::cleanup_retired_legacy_files(bin, v3p));
        assert(std::filesystem::exists(v3p / L"V3Performance.dll"));
        assert(std::filesystem::exists(v3p / L"MinHook-LICENSE.txt"));

        // Restore -> cleanup_retired_legacy_files deletes all 4 obsolete files cleanly.
        write_text(ren_dll, ren_saved);
        assert(!up::has_missing_required_files(bin, v3p));
        assert(up::cleanup_retired_legacy_files(bin, v3p));
        assert(!up::has_retired_legacy_files(bin, v3p));
        assert(!std::filesystem::exists(v3p / L"MinHook-LICENSE.txt"));
    }

    auto make_guard_hex = [&](const std::string& key, const std::string& sha) {
        const std::string pair = key + "-" + sha;
        const std::filesystem::path tmpf = root / L"guard_tmp.bin";
        write_text(tmpf, pair);
        char ghex[65]{};
        assert(up::compute_file_sha256(tmpf, ghex));
        std::filesystem::remove(tmpf);
        return std::string(ghex);
    };

    // 3. In-place apply_staged_update auto-takeover of verified legacy mode=="chain" receipt.
    {
        const std::filesystem::path bin = root / L"takeover" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"takeover" / L"staging";
        const std::filesystem::path backup = root / L"takeover" / L"backup";
        const std::filesystem::path zip_p = root / L"takeover" / L"pkg.zip";
        write_bytes(zip_p, build_zip(build_20_member_items("V3Performance", "CUR")));
        std::vector<std::string> members;
        std::string err;
        assert(up::extract_allowlisted_zip(zip_p, staging, "", members, err, "V3Performance"));
        for (const auto& m : members) {
            const std::filesystem::path rel = std::u8string(m.begin(), m.end());
            write_text(bin / rel, "OLD_" + m);
        }
        write_text(bin / L"v3mod_framework.dll", "LEGACY_CHAIN_HOST");
        write_text(bin / L"partner.dll", "PARTNER_OK");
        char host_sha[65]{};
        assert(up::compute_file_sha256(bin / L"v3mod_framework.dll", host_sha));
        write_text(v3mf / L"install_receipt.json",
                   std::string("{\"schema_version\":1,\"mode\":\"chain\",\"installed_dll_name\":\"v3mod_framework.dll\",") +
                       "\"installed_dll_sha256\":\"" + host_sha + "\",\"chained_next_dll\":\"partner.dll\"}");
        write_text(v3p / L"chain_dll.txt", "v3mod_framework.dll\n");
        const std::filesystem::path old_mod = v3mf / L"plugins" / L"good_mod" / L"good_mod.dll";
        write_text(old_mod, "GOOD_MOD_BIN");
        char old_key[65]{}, mod_sha[65]{};
        assert(up::compute_v3mf_path_key(old_mod, old_key));
        assert(up::compute_file_sha256(old_mod, mod_sha));
        write_text(v3mf / L"trust" / (std::string(old_key) + ".allow"),
                   std::string("V3MF1\t") + old_key + "\tprimary\tgood_mod\t" + mod_sha +
                       "\t11223344-55667788\t03\t03\n");

        DWORD werr = 0;
        assert(up::apply_staged_update(bin, staging, backup, members, err, werr, "V3Performance"));
        assert(!std::filesystem::exists(bin / L"v3mod_framework.dll"));
        assert(!std::filesystem::exists(v3mf / L"install_receipt.json"));
        assert(read_text(v3p / L"chain_dll.txt") == "partner.dll\n");
        const std::filesystem::path new_mod = v3p / L"plugins" / L"good_mod" / L"good_mod.dll";
        assert(read_text(new_mod) == "GOOD_MOD_BIN");
        char new_key[65]{};
        assert(up::compute_v3mf_path_key(new_mod, new_key));
        assert(read_text(v3p / L"trust" / (std::string(new_key) + ".allow")) ==
               std::string("V3MF1\t") + new_key + "\tprimary\tgood_mod\t" + mod_sha +
                   "\t11223344-55667788\t03\t03\n");
    }

    // 4. Cross-root pure-data v0.5.5-v0.5.7 V3ModFramework/ dir + SHA-256 trust renewal
    //    (matching ok, mismatched denied, quarantined denied, external "mod" preserved).
    {
        const std::filesystem::path bin = root / L"puredata" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"puredata" / L"staging";
        const std::filesystem::path backup = root / L"puredata" / L"backup";
        const std::filesystem::path zip_p = root / L"puredata" / L"next.zip";
        write_bytes(zip_p, build_zip(build_20_member_items("V3ModFramework", "NEXT")));
        std::vector<std::string> members;
        std::string err;
        assert(up::extract_allowlisted_zip(zip_p, staging, "", members, err, "V3ModFramework"));

        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3mf / L"v3mf.log", "2027-01-01 V3ModFramework 1.0.0 started\n");
        write_text(v3mf / L"plugins.last.tsv", "id\tstate\n");

        const std::filesystem::path m_ok = v3p / L"plugins" / L"ok_mod" / L"ok_mod.dll";
        const std::filesystem::path m_badsha = v3p / L"plugins" / L"badsha_mod" / L"badsha_mod.dll";
        const std::filesystem::path m_fault = v3p / L"plugins" / L"fault_mod" / L"fault_mod.dll";
        write_text(m_ok, "OK_MOD");
        write_text(m_badsha, "BAD_SHA_MOD");
        write_text(m_fault, "FAULT_MOD");

        char k_ok[65]{}, s_ok[65]{}, k_bs[65]{}, k_fl[65]{}, s_fl[65]{};
        assert(up::compute_v3mf_path_key(m_ok, k_ok) && up::compute_file_sha256(m_ok, s_ok));
        assert(up::compute_v3mf_path_key(m_badsha, k_bs));
        assert(up::compute_v3mf_path_key(m_fault, k_fl) && up::compute_file_sha256(m_fault, s_fl));
        const std::string ext_key(64u, 'a');
        const std::string ext_sha(64u, 'b');

        write_text(v3p / L"trust" / (std::string(k_ok) + ".allow"),
                   std::string("V3MF1\t") + k_ok + "\tprimary\tok_mod\t" + s_ok +
                       "\t11223344-55667788\t03\t03\n");
        write_text(v3p / L"trust" / (std::string(k_bs) + ".allow"),
                   std::string("V3MF1\t") + k_bs + "\tprimary\tbadsha_mod\t" +
                       std::string(64u, 'c') + "\t11223344-55667788\t03\t03\n");
        write_text(v3p / L"trust" / (std::string(k_fl) + ".allow"),
                   std::string("V3MF1\t") + k_fl + "\tprimary\tfault_mod\t" + s_fl +
                       "\t11223344-55667788\t03\t03\n");
        write_text(v3p / L"trust" / (make_guard_hex(k_fl, s_fl) + ".fault"), "load\tdeadbeef\n");
        write_text(v3p / L"trust" / (ext_key + ".allow"),
                   "V3MF1\t" + ext_key + "\tmod\text_mod\t" + ext_sha +
                       "\t11223344-55667788\t01\t01\n");

        up::CrossRootOptions opts{};
        opts.skip_steam_switch = true;
        up::CrossRootResult res{};
        DWORD werr = 0;
        assert(up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(res.source_root_removed);
        assert(res.trust_grants_renewed == 2u);  // ok_mod + external mod grant
        assert(std::find(res.reapproval_required.begin(), res.reapproval_required.end(),
                         "plugins/ok_mod/ok_mod.dll") == res.reapproval_required.end());
        assert(std::find(res.reapproval_required.begin(), res.reapproval_required.end(),
                         "plugins/badsha_mod/badsha_mod.dll") != res.reapproval_required.end());
        assert(std::find(res.reapproval_required.begin(), res.reapproval_required.end(),
                         "plugins/fault_mod/fault_mod.dll") != res.reapproval_required.end());
        char nk_ok[65]{};
        assert(up::compute_v3mf_path_key(v3mf / L"plugins" / L"ok_mod" / L"ok_mod.dll", nk_ok));
        assert(std::filesystem::is_regular_file(v3mf / L"trust" / (std::string(nk_ok) + ".allow")));
        assert(std::filesystem::is_regular_file(v3mf / L"trust" / (ext_key + ".allow")));
        assert(std::filesystem::is_directory(v3mf / L"trust.legacy_backup"));
    }

    // 5. Deferred Steam switch when ps_exit == 2 keeps upgrade, writes .pending_steam_switch,
    //    leaves thin forwarder at source_dir/Play.exe, and completes cleanly once Steam exits.
    {
        const std::filesystem::path bin = root / L"deferred" / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = root / L"deferred" / L"staging";
        const std::filesystem::path backup = root / L"deferred" / L"backup";
        const std::filesystem::path steam = root / L"deferred" / L"Steam";
        const std::filesystem::path zip_p = root / L"deferred" / L"next.zip";
        const std::filesystem::path mock_ps1 = root / L"deferred" / L"steam_running_mock.ps1";
        write_bytes(zip_p, build_zip(build_20_member_items("V3ModFramework", "NEXT")));
        std::vector<std::string> members;
        std::string err;
        assert(up::extract_allowlisted_zip(zip_p, staging, "", members, err, "V3ModFramework"));

        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3p / L"V3TaskQueue.dll", "OLD_TQ");
        write_text(mock_ps1, "exit 2\n");
        const std::string old_launch =
            "\"" + (v3p / L"Play.exe").string() + "\" --steam-wrap -- %command% -defer";
        write_mock_steam(steam, old_launch);

        up::CrossRootOptions opts{};
        opts.steam_root = steam;
        opts.steam_script_override = mock_ps1;
        opts.allow_deferred_steam_switch = true;
        opts.suppress_dialog = true;
        up::CrossRootResult res{};
        DWORD werr = 0;
        assert(up::apply_staged_update_cross_root(bin, staging, backup, members, opts, res, err, werr));
        assert(res.steam_switch_deferred);
        assert(std::filesystem::is_regular_file(v3mf / L".pending_steam_switch"));
        assert(read_text(v3mf / L"Play.exe") == "NEXT_play");
        assert(read_text(v3p / L"Play.exe") == "NEXT_play");
        assert(!std::filesystem::exists(v3p / L"V3TaskQueue.dll"));

        // Finish pending switch using real setup_steam_launch.ps1 (simulating Steam closed).
        up::CrossRootOptions finish_opts{};
        finish_opts.steam_root = steam;
        finish_opts.steam_script_override = real_ps1;
        finish_opts.skip_steam_check = true;
        assert(up::try_complete_pending_steam_switch(bin, v3p, v3mf, finish_opts));
        assert(!std::filesystem::exists(v3mf / L".pending_steam_switch"));
        assert(!std::filesystem::exists(v3p));
        const std::string vdf = read_text(steam / L"userdata" / L"800" / L"config" / L"localconfig.vdf");
        assert(vdf.find(escape_vdf_str((v3mf / L"Play.exe").string())) != std::string::npos);
    }

    // 6. Audit regression checks:
    //    (a) pure-data v3mf.prev.log accepted; file-as-dir / dir-as-file / NUL-byte INI rejected.
    //    (b) target_dir/trust .fault blocks renewal from source_dir/trust AND stays live in target_dir/trust;
    //        external "mod" .fault stays live; "override" grant preserved; plugin.json id mismatch blocked;
    //        dual trust dirs both backed up (and existing trust.legacy_backup preserved as .1);
    //        same-SHA dedup plugin still renews its grant.
    {
        auto stage_next = [&](const std::filesystem::path& case_dir,
                              std::vector<std::string>& out_members) {
            const std::filesystem::path zp = case_dir / L"next.zip";
            write_bytes(zp, build_zip(build_20_member_items("V3ModFramework", "NEXT")));
            std::string e;
            assert(up::extract_allowlisted_zip(zp, case_dir / L"staging", "", out_members, e, "V3ModFramework"));
        };

        // Negative pure-data checks: file named "plugins", dir named "v3mf.log", NUL in framework.ini.
        for (int kind = 0; kind < 3; ++kind) {
            const std::filesystem::path cdir = root / (L"pd_neg_" + std::to_wstring(kind));
            const std::filesystem::path bin = cdir / L"binaries";
            const std::filesystem::path v3p = bin / L"V3Performance";
            const std::filesystem::path v3mf = bin / L"V3ModFramework";
            std::vector<std::string> members;
            stage_next(cdir, members);
            write_text(bin / L"version.dll", "OLD_VER");
            write_text(v3p / L"Play.exe", "OLD_PLAY");
            if (kind == 0) {
                write_text(v3mf / L"v3mf.log", "2027-01-01 V3ModFramework 1.0.0 started\n");
                write_text(v3mf / L"plugins", "NOT_A_DIR");
            } else if (kind == 1) {
                std::filesystem::create_directories(v3mf / L"v3mf.log");
                write_text(v3mf / L"plugins.last.tsv", "id\tstate\n");
            } else {
                const std::string nul_ini = std::string("[plugins]\0disabled=x\n", 21u);
                write_text(v3mf / L"framework.ini", nul_ini);
            }
            up::CrossRootOptions opts{};
            opts.skip_steam_switch = true;
            up::CrossRootResult res{};
            std::string e;
            DWORD w = 0;
            assert(!up::apply_staged_update_cross_root(bin, cdir / L"staging", cdir / L"backup",
                                                       members, opts, res, e, w));
            assert(e == "unidentified_target_root");
        }

        // Positive v3mf.prev.log + dual trust + quarantine preservation + same-SHA + override + id mismatch.
        const std::filesystem::path cdir = root / L"pd_quar_dual";
        const std::filesystem::path bin = cdir / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        std::vector<std::string> members;
        stage_next(cdir, members);
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3mf / L"v3mf.prev.log", "2027-01-01 V3ModFramework 1.0.0 rotated\n");

        // Same-SHA plugin already in target_dir AND in source_dir.
        const std::filesystem::path p_same_src = v3p / L"plugins" / L"same_mod" / L"same_mod.dll";
        const std::filesystem::path p_same_dst = v3mf / L"plugins" / L"same_mod" / L"same_mod.dll";
        write_text(p_same_src, "SAME_BIN");
        write_text(p_same_dst, "SAME_BIN");
        char k_same_src[65]{}, k_same_dst[65]{}, s_same[65]{};
        assert(up::compute_v3mf_path_key(p_same_src, k_same_src));
        assert(up::compute_v3mf_path_key(p_same_dst, k_same_dst));
        assert(up::compute_file_sha256(p_same_src, s_same));
        write_text(v3p / L"trust" / (std::string(k_same_src) + ".allow"),
                   std::string("V3MF1\t") + k_same_src + "\tprimary\tsame_mod\t" + s_same +
                       "\t11223344-55667788\t03\t03\n");

        // Plugin granted in source_dir/trust, BUT quarantined in target_dir/trust!
        const std::filesystem::path p_q_src = v3p / L"plugins" / L"qtgt_mod" / L"qtgt_mod.dll";
        const std::filesystem::path p_q_dst = v3mf / L"plugins" / L"qtgt_mod" / L"qtgt_mod.dll";
        write_text(p_q_src, "QTGT_BIN");
        char k_q_src[65]{}, k_q_dst[65]{}, s_q[65]{};
        assert(up::compute_v3mf_path_key(p_q_src, k_q_src));
        assert(up::compute_v3mf_path_key(p_q_dst, k_q_dst));
        assert(up::compute_file_sha256(p_q_src, s_q));
        write_text(v3p / L"trust" / (std::string(k_q_src) + ".allow"),
                   std::string("V3MF1\t") + k_q_src + "\tprimary\tqtgt_mod\t" + s_q +
                       "\t11223344-55667788\t03\t03\n");
        const std::string tgt_fault_name = make_guard_hex(k_q_dst, s_q) + ".fault";
        write_text(v3mf / L"trust" / tgt_fault_name, "load\ttarget_fault\n");

        // External "mod" plugin with .fault marker in source_dir/trust (must stay quarantined live!).
        const std::string ext_q_key(64u, 'd');
        const std::string ext_q_sha(64u, 'e');
        const std::string ext_fault_name = make_guard_hex(ext_q_key, ext_q_sha) + ".fault";
        write_text(v3p / L"trust" / (ext_q_key + ".allow"),
                   "V3MF1\t" + ext_q_key + "\tmod\text_q\t" + ext_q_sha +
                       "\t11223344-55667788\t01\t01\n");
        write_text(v3p / L"trust" / ext_fault_name, "load\tsrc_ext_fault\n");

        // Valid "override" grant preserved verbatim.
        const std::string ovr_key(64u, 'f');
        const std::string ovr_sha(64u, '0');
        write_text(v3p / L"trust" / (ovr_key + ".allow"),
                   "V3MF1\t" + ovr_key + "\toverride\tovr_mod\t" + ovr_sha +
                       "\t11223344-55667788\t01\t01\n");

        // plugin.json ID mismatch must NOT be renewed.
        const std::filesystem::path p_id_src = v3p / L"plugins" / L"idbad_mod" / L"idbad_mod.dll";
        write_text(p_id_src, "IDBAD_BIN");
        write_text(v3p / L"plugins" / L"idbad_mod" / L"plugin.json", "{\"id\":\"other_id\"}");
        char k_id_src[65]{}, s_id[65]{};
        assert(up::compute_v3mf_path_key(p_id_src, k_id_src));
        assert(up::compute_file_sha256(p_id_src, s_id));
        write_text(v3p / L"trust" / (std::string(k_id_src) + ".allow"),
                   std::string("V3MF1\t") + k_id_src + "\tprimary\tidbad_mod\t" + s_id +
                       "\t11223344-55667788\t03\t03\n");

        up::CrossRootOptions opts{};
        opts.skip_steam_switch = true;
        up::CrossRootResult res{};
        std::string e;
        DWORD w = 0;
        assert(up::apply_staged_update_cross_root(bin, cdir / L"staging", cdir / L"backup",
                                                  members, opts, res, e, w));
        // Same-SHA plugin renewed + override preserved (qtgt_mod, ext_q, idbad_mod all blocked!).
        assert(res.trust_grants_renewed == 2u);
        assert(std::filesystem::is_regular_file(v3mf / L"trust" / (std::string(k_same_dst) + ".allow")));
        assert(std::filesystem::is_regular_file(v3mf / L"trust" / (ovr_key + ".allow")));
        assert(!std::filesystem::exists(v3mf / L"trust" / (std::string(k_q_dst) + ".allow")));
        assert(!std::filesystem::exists(v3mf / L"trust" / (ext_q_key + ".allow")));
        char k_id_dst[65]{};
        assert(up::compute_v3mf_path_key(v3mf / L"plugins" / L"idbad_mod" / L"idbad_mod.dll", k_id_dst));
        assert(!std::filesystem::exists(v3mf / L"trust" / (std::string(k_id_dst) + ".allow")));
        // Both quarantine markers MUST remain live in target_dir/trust/.
        assert(std::filesystem::is_regular_file(v3mf / L"trust" / tgt_fault_name));
        assert(std::filesystem::is_regular_file(v3mf / L"trust" / ext_fault_name));
        // Dual trust backups created: target -> trust.legacy_backup, source -> trust.source_backup.
        assert(std::filesystem::is_regular_file(v3mf / L"trust.legacy_backup" / tgt_fault_name));
        assert(std::filesystem::is_regular_file(v3mf / L"trust.source_backup" / ext_fault_name));
    }

    // 6b. Pre-existing trust.legacy_backup on verified legacy receipt target is never clobbered
    //     on either rollback or success (target_dir/trust moves to trust.legacy_backup.1).
    {
        const std::filesystem::path cdir = root / L"bak_preserve";
        const std::filesystem::path bin = cdir / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path zp = cdir / L"next.zip";
        write_bytes(zp, build_zip(build_20_member_items("V3ModFramework", "NEXT")));
        std::vector<std::string> members;
        std::string e;
        assert(up::extract_allowlisted_zip(zp, cdir / L"staging", "", members, e, "V3ModFramework"));
        write_text(bin / L"version.dll", "OLD_VER");
        char ver_sha[65]{};
        assert(up::compute_file_sha256(bin / L"version.dll", ver_sha));
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(v3p / L"locked.bin", "LOCK");
        write_text(v3mf / L"install_receipt.json",
                   std::string("{\"schema_version\":1,\"mode\":\"standalone\",\"installed_dll_name\":\"version.dll\",") +
                       "\"installed_dll_sha256\":\"" + ver_sha + "\"}");
        write_text(v3mf / L"trust.legacy_backup" / L"preexisting.keep", "KEEP_ME");
        write_text(v3mf / L"trust" / L"old.allow", "OLD_ALLOW");

        // Trigger Phase 5 failure via locked file -> rollback must preserve BOTH preexisting.keep AND trust/old.allow.
        HANDLE lock_h = CreateFileW((v3p / L"locked.bin").c_str(), GENERIC_READ,
                                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        assert(lock_h != INVALID_HANDLE_VALUE);
        up::CrossRootOptions opts{};
        opts.skip_steam_switch = true;
        up::CrossRootResult res{};
        DWORD w = 0;
        assert(!up::apply_staged_update_cross_root(bin, cdir / L"staging", cdir / L"backup",
                                                   members, opts, res, e, w));
        CloseHandle(lock_h);
        assert(e == "cleanup_source_root_failed");
        assert(read_text(v3mf / L"trust.legacy_backup" / L"preexisting.keep") == "KEEP_ME");
        assert(read_text(v3mf / L"trust" / L"old.allow") == "OLD_ALLOW");
        assert(!std::filesystem::exists(v3mf / L"trust.legacy_backup.1"));

        // Re-stage & succeed -> preexisting.keep intact and target trust backed up to trust.legacy_backup.1.
        assert(up::extract_allowlisted_zip(zp, cdir / L"staging", "", members, e, "V3ModFramework"));
        assert(up::apply_staged_update_cross_root(bin, cdir / L"staging", cdir / L"backup",
                                                  members, opts, res, e, w));
        assert(read_text(v3mf / L"trust.legacy_backup" / L"preexisting.keep") == "KEEP_ME");
        assert(read_text(v3mf / L"trust.legacy_backup.1" / L"old.allow") == "OLD_ALLOW");
    }

    // 6c. Fresh cross-root upgrade with source trust/ failing in Phase 4 must remove empty
    //     target_dir/trust/ and target_dir/ completely on rollback so retry succeeds.
    {
        const std::filesystem::path cdir = root / L"fresh_trust_rb";
        const std::filesystem::path bin = cdir / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path mock_ps1 = cdir / L"steam_busy.ps1";
        const std::filesystem::path zp = cdir / L"next.zip";
        write_bytes(zp, build_zip(build_20_member_items("V3ModFramework", "NEXT")));
        std::vector<std::string> members;
        std::string e;
        assert(up::extract_allowlisted_zip(zp, cdir / L"staging", "", members, e, "V3ModFramework"));
        write_text(bin / L"version.dll", "OLD_VER");
        write_text(v3p / L"Play.exe", "OLD_PLAY");
        write_text(mock_ps1, "exit 2\n");

        const std::filesystem::path p_ok = v3p / L"plugins" / L"retry_mod" / L"retry_mod.dll";
        write_text(p_ok, "RETRY_MOD");
        char k_ok[65]{}, s_ok[65]{};
        assert(up::compute_v3mf_path_key(p_ok, k_ok) && up::compute_file_sha256(p_ok, s_ok));
        write_text(v3p / L"trust" / (std::string(k_ok) + ".allow"),
                   std::string("V3MF1\t") + k_ok + "\tprimary\tretry_mod\t" + s_ok +
                       "\t11223344-55667788\t03\t03\n");
        const std::string ext_q_key(64u, '9');
        const std::string ext_q_sha(64u, '8');
        const std::string fault_name = make_guard_hex(ext_q_key, ext_q_sha) + ".fault";
        write_text(v3p / L"trust" / fault_name, "load\tfresh_fault\n");

        up::CrossRootOptions fail_opts{};
        fail_opts.steam_script_override = mock_ps1;
        fail_opts.allow_deferred_steam_switch = false;
        fail_opts.suppress_dialog = true;
        up::CrossRootResult res{};
        DWORD w = 0;
        assert(!up::apply_staged_update_cross_root(bin, cdir / L"staging", cdir / L"backup",
                                                   members, fail_opts, res, e, w));
        assert(e == "steam_running_cannot_switch");
        assert(!std::filesystem::exists(v3mf));
        assert(std::filesystem::is_regular_file(v3p / L"trust" / fault_name));
        assert(std::filesystem::is_regular_file(v3p / L"trust" / (std::string(k_ok) + ".allow")));

        // Retry with Steam switch skipped must succeed (not fail with unidentified_target_root).
        assert(up::extract_allowlisted_zip(zp, cdir / L"staging", "", members, e, "V3ModFramework"));
        up::CrossRootOptions ok_opts{};
        ok_opts.skip_steam_switch = true;
        up::CrossRootResult ok_res{};
        assert(up::apply_staged_update_cross_root(bin, cdir / L"staging", cdir / L"backup",
                                                  members, ok_opts, ok_res, e, w));
        assert(ok_res.trust_grants_renewed == 1u);
        assert(std::filesystem::is_regular_file(v3mf / L"trust" / fault_name));
        char nk_ok[65]{};
        assert(up::compute_v3mf_path_key(v3mf / L"plugins" / L"retry_mod" / L"retry_mod.dll", nk_ok));
        assert(std::filesystem::is_regular_file(v3mf / L"trust" / (std::string(nk_ok) + ".allow")));
    }

    // 7. In-place chain_takeover: .conflict plugin DLL gets NO .allow grant, same-SHA plugin DOES,
    //    and locked install_receipt.json delete failure rolls back cleanly.
    {
        const std::filesystem::path cdir = root / L"chain_fixes";
        const std::filesystem::path bin = cdir / L"binaries";
        const std::filesystem::path v3p = bin / L"V3Performance";
        const std::filesystem::path v3mf = bin / L"V3ModFramework";
        const std::filesystem::path staging = cdir / L"staging";
        const std::filesystem::path backup = cdir / L"backup";
        const std::filesystem::path zp = cdir / L"pkg.zip";
        write_bytes(zp, build_zip(build_20_member_items("V3Performance", "CUR")));
        std::vector<std::string> members;
        std::string e;
        assert(up::extract_allowlisted_zip(zp, staging, "", members, e, "V3Performance"));
        for (const auto& m : members) {
            const std::filesystem::path rel = std::u8string(m.begin(), m.end());
            write_text(bin / rel, "OLD_" + m);
        }
        write_text(bin / L"v3mod_framework.dll", "CHAIN_HOST_2");
        char host_sha[65]{};
        assert(up::compute_file_sha256(bin / L"v3mod_framework.dll", host_sha));
        const std::filesystem::path receipt = v3mf / L"install_receipt.json";
        write_text(receipt,
                   std::string("{\"schema_version\":1,\"mode\":\"chain\",\"installed_dll_name\":\"v3mod_framework.dll\",") +
                       "\"installed_dll_sha256\":\"" + host_sha + "\"}");
        write_text(v3p / L"chain_dll.txt", "v3mod_framework.dll\n");

        // Conflicting plugin DLL (different content at destination).
        const std::filesystem::path conf_src = v3mf / L"plugins" / L"conf_mod" / L"conf_mod.dll";
        const std::filesystem::path conf_dst = v3p / L"plugins" / L"conf_mod" / L"conf_mod.dll";
        write_text(conf_src, "SRC_CONF_BIN");
        write_text(conf_dst, "DST_CONF_BIN");
        char k_conf_src[65]{}, s_conf_src[65]{}, k_conf_dst[65]{};
        assert(up::compute_v3mf_path_key(conf_src, k_conf_src));
        assert(up::compute_file_sha256(conf_src, s_conf_src));
        const std::filesystem::path conf_copy =
            v3p / L"plugins" / L"conf_mod" /
            (std::string("conf_mod.dll.legacy_v3mf.") + std::string(s_conf_src, 8u) + ".conflict");
        write_text(v3mf / L"trust" / (std::string(k_conf_src) + ".allow"),
                   std::string("V3MF1\t") + k_conf_src + "\tprimary\tconf_mod\t" + s_conf_src +
                       "\t11223344-55667788\t03\t03\n");

        // Identical-SHA plugin DLL (deduped) still receives renewed grant.
        const std::filesystem::path dedup_src = v3mf / L"plugins" / L"dedup_mod" / L"dedup_mod.dll";
        const std::filesystem::path dedup_dst = v3p / L"plugins" / L"dedup_mod" / L"dedup_mod.dll";
        write_text(dedup_src, "DEDUP_BIN");
        write_text(dedup_dst, "DEDUP_BIN");
        char k_dedup_src[65]{}, k_dedup_dst[65]{}, s_dedup[65]{};
        assert(up::compute_v3mf_path_key(dedup_src, k_dedup_src));
        assert(up::compute_v3mf_path_key(dedup_dst, k_dedup_dst));
        assert(up::compute_file_sha256(dedup_src, s_dedup));
        write_text(v3mf / L"trust" / (std::string(k_dedup_src) + ".allow"),
                   std::string("V3MF1\t") + k_dedup_src + "\tprimary\tdedup_mod\t" + s_dedup +
                       "\t11223344-55667788\t03\t03\n");

        // Lock install_receipt.json without FILE_SHARE_DELETE -> must fail & roll back cleanly!
        HANDLE lock_rec = CreateFileW(receipt.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        assert(lock_rec != INVALID_HANDLE_VALUE);
        DWORD w = 0;
        assert(!up::apply_staged_update(bin, staging, backup, members, e, w, "V3Performance"));
        CloseHandle(lock_rec);
        assert(e == "remove_legacy_receipt_failed");
        assert(std::filesystem::is_regular_file(bin / L"v3mod_framework.dll"));
        assert(std::filesystem::is_regular_file(receipt));
        assert(read_text(v3p / L"chain_dll.txt") == "v3mod_framework.dll\n");
        assert(!std::filesystem::exists(conf_copy));
        assert(!std::filesystem::exists(v3p / L"trust" / (std::string(k_dedup_dst) + ".allow")));

        // Re-stage & succeed once unlocked: dedup_mod renewed, .conflict gets NO grant.
        assert(up::extract_allowlisted_zip(zp, staging, "", members, e, "V3Performance"));
        assert(up::apply_staged_update(bin, staging, backup, members, e, w, "V3Performance"));
        assert(std::filesystem::is_regular_file(conf_copy));
        assert(up::compute_v3mf_path_key(conf_copy, k_conf_dst));
        assert(!std::filesystem::exists(v3p / L"trust" / (std::string(k_conf_dst) + ".allow")));
        assert(std::filesystem::is_regular_file(v3p / L"trust" / (std::string(k_dedup_dst) + ".allow")));
    }

    // 8. cancel_job(nullptr) safety + live cancel_job interrupts blocking loopback proxy quickly.
    {
        up::cancel_job(nullptr);
        HMODULE ws = LoadLibraryExW(L"ws2_32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (ws) {
            struct TestSockAddrIn {
                std::uint16_t sin_family;
                std::uint16_t sin_port;
                std::uint32_t sin_addr;
                char sin_zero[8];
            };
            using sock_t = std::uintptr_t;
            constexpr sock_t kInvSock = ~sock_t{0};
            auto wsa_startup = reinterpret_cast<int (WINAPI*)(std::uint16_t, unsigned char*)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "WSAStartup")));
            auto wsa_cleanup = reinterpret_cast<int (WINAPI*)()>(
                reinterpret_cast<void*>(GetProcAddress(ws, "WSACleanup")));
            auto fn_socket = reinterpret_cast<sock_t (WINAPI*)(int, int, int)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "socket")));
            auto fn_bind = reinterpret_cast<int (WINAPI*)(sock_t, const void*, int)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "bind")));
            auto fn_listen = reinterpret_cast<int (WINAPI*)(sock_t, int)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "listen")));
            auto fn_getsockname = reinterpret_cast<int (WINAPI*)(sock_t, void*, int*)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "getsockname")));
            auto fn_accept = reinterpret_cast<sock_t (WINAPI*)(sock_t, void*, int*)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "accept")));
            auto fn_close = reinterpret_cast<int (WINAPI*)(sock_t)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "closesocket")));
            auto fn_ntohs = reinterpret_cast<std::uint16_t (WINAPI*)(std::uint16_t)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "ntohs")));
            auto fn_htonl = reinterpret_cast<std::uint32_t (WINAPI*)(std::uint32_t)>(
                reinterpret_cast<void*>(GetProcAddress(ws, "htonl")));
            unsigned char wsa_buf[512]{};
            if (wsa_startup && wsa_startup(0x0202u, wsa_buf) == 0) {
                sock_t ls = fn_socket(2 /*AF_INET*/, 1 /*SOCK_STREAM*/, 6 /*IPPROTO_TCP*/);
                if (ls != kInvSock) {
                    TestSockAddrIn addr{};
                    addr.sin_family = 2;
                    addr.sin_addr = fn_htonl(0x7f000001u);
                    if (fn_bind(ls, &addr, sizeof(addr)) == 0 && fn_listen(ls, 2) == 0) {
                        int alen = sizeof(addr);
                        if (fn_getsockname(ls, &addr, &alen) == 0) {
                            const std::uint16_t port = fn_ntohs(addr.sin_port);
                            struct ServerCtx {
                                sock_t ls;
                                decltype(fn_accept) accept_fn;
                                decltype(fn_close) close_fn;
                                std::atomic<bool> stop{false};
                            } sctx{ls, fn_accept, fn_close, false};
                            HANDLE st = CreateThread(
                                nullptr, 0,
                                [](LPVOID p) -> DWORD {
                                    auto* ctx = static_cast<ServerCtx*>(p);
                                    sock_t c = ctx->accept_fn(ctx->ls, nullptr, nullptr);
                                    if (c != kInvSock) {
                                        for (int i = 0; i < 60 && !ctx->stop.load(); ++i) Sleep(50u);
                                        ctx->close_fn(c);
                                    }
                                    return 0;
                                },
                                &sctx, 0, nullptr);
                            const std::wstring proxy_env = L"http://127.0.0.1:" + std::to_wstring(port);
                            SetEnvironmentVariableW(L"HTTPS_PROXY", proxy_env.c_str());
                            const std::filesystem::path cbin = root / L"cancel" / L"binaries";
                            const std::filesystem::path cplay = cbin / L"V3Performance";
                            std::filesystem::create_directories(cplay);
                            up::UpdateJob* job = up::start_background_check(
                                cbin, cplay, false, "v0.5.7", "1.15.3", false, true);
                            assert(job != nullptr);
                            Sleep(100u);
                            const std::uint64_t t0 = GetTickCount64();
                            up::cancel_job(job);
                            up::destroy_job(job);
                            const std::uint64_t elapsed = GetTickCount64() - t0;
                            SetEnvironmentVariableW(L"HTTPS_PROXY", nullptr);
                            sctx.stop.store(true);
                            fn_close(ls);
                            if (st) { WaitForSingleObject(st, 3000u); CloseHandle(st); }
                            assert(elapsed < 1200u);
                        } else {
                            fn_close(ls);
                        }
                    } else {
                        fn_close(ls);
                    }
                }
                wsa_cleanup();
            }
            FreeLibrary(ws);
        }
    }

    std::filesystem::remove_all(root, ec);
}

}  // namespace

int main() {
    test_semver_and_config();
    test_urls_proxies_and_json();
    test_sha256_and_zip_and_rollback();
    test_parameterized_allowlist_mixed_root_retired_and_guards();
    test_cross_root_upgrade_conflicts_and_full_vdf_rollback();
    test_repair_helpers_takeover_pure_data_trust_and_deferred_steam();
    std::puts("PASS updater_test: semver, config, URL/proxy/JSON, BCrypt SHA-256, zip-slip/CRC, atomic rollback, retired 4 files, mixed-root, cross-root, chain takeover, pure-data V3MF, trust renewal, deferred Steam switch & VDF rollback");
    return 0;
}
