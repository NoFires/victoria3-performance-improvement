#include "updater.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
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
    // Old Play.exe selects only the exact legacy name and cannot install SDK packages.
    const std::string legacy = "V3Performance-" + meta.tag_name + "-win64-v3-1.15.3.zip";
    assert(json.find(legacy) == std::string::npos);
    std::string old_json = json;
    old_json.replace(old_json.find(meta.zip_name), meta.zip_name.size(), legacy);
    assert(!up::parse_release_metadata(old_json, "1.15.3", meta));
    assert(!up::parse_release_metadata(json, "1.16.0", meta));  // Wrong game version rejected.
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

}  // namespace

int main() {
    test_semver_and_config();
    test_urls_proxies_and_json();
    test_sha256_and_zip_and_rollback();
    std::puts("PASS updater_test: semver, config, URL/proxy/JSON, BCrypt SHA-256, zip-slip/CRC, atomic rollback");
    return 0;
}
