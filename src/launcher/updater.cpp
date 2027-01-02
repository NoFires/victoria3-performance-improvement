#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "updater.hpp"

#include <bcrypt.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>

namespace v3::updater {
namespace {

constexpr const char* kRootRelativeMembers[] = {
    "Play.exe",
    "V3TaskQueue.dll",
    "V3ModFramework.dll",
    "plugins/v3_scheduler/v3_scheduler.dll",
    "plugins/v3_scheduler/plugin.json",
    "plugins/v3_memory/v3_memory.dll",
    "plugins/v3_memory/plugin.json",
    "plugins/v3_simulation/v3_simulation.dll",
    "plugins/v3_simulation/plugin.json",
    "plugins/v3_rendering/v3_rendering.dll",
    "plugins/v3_rendering/plugin.json",
    "plugins/v3_diagnostics/v3_diagnostics.dll",
    "plugins/v3_diagnostics/plugin.json",
    "content_packs/v3mf.settings/gui/V3MFSettings.gui",
    "content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml",
    "content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml",
    // UTF-8 bytes for "设置Steam一键启动.cmd"
    "\xE8\xAE\xBE\xE7\xBD\xAESteam\xE4\xB8\x80\xE9\x94\xAE\xE5\x90\xAF\xE5\x8A\xA8.cmd",
    "Setup_Steam_Launch.cmd",
    "setup_steam_launch.ps1",
};

constexpr const char* kRetiredV3PerformanceDlls[] = {
    "V3Performance/V3Performance.dll",
    "V3Performance/V3Memory.dll",
    "V3Performance/V3Scheduler.dll",
    "V3Performance/MinHook-LICENSE.txt",
};

constexpr const char* kSettingsPackRelative[] = {
    "content_packs/v3mf.settings/gui/V3MFSettings.gui",
    "content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml",
    "content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml",
};

constexpr const char* kOfficialPluginIds[] = {
    "v3_scheduler",
    "v3_memory",
    "v3_simulation",
    "v3_rendering",
    "v3_diagnostics",
};

// Exact 14 reserved DLL filenames (case-insensitive) synchronized across all components.
constexpr const char* kReservedChainNames[] = {
    "version.dll",
    "V3Performance.dll",
    "V3Scheduler.dll",
    "V3TaskQueue.dll",
    "V3Memory.dll",
    "V3ModFramework.dll",
    "v3mod_framework.dll",
    "V3PerformanceLoader.dll",
    "v3_scheduler.dll",
    "v3_memory.dll",
    "v3_simulation.dll",
    "v3_rendering.dll",
    "v3_diagnostics.dll",
    "steam_api64.dll",
};

std::vector<std::string> build_allowlisted_members(std::string_view root) {
    std::vector<std::string> out;
    if (root != kCurrentInstallRoot && root != kFrameworkInstallRoot) return out;
    out.reserve(1u + std::size(kRootRelativeMembers));
    out.emplace_back("version.dll");
    const std::string prefix = std::string(root) + "/";
    for (const char* rel : kRootRelativeMembers) {
        out.push_back(prefix + rel);
    }
    return out;
}

constexpr std::uint16_t kCommonProxyPorts[] = {7890u, 7897u, 10808u, 10809u};

char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool ascii_ieq(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
    }
    return true;
}

std::string_view trim_ascii(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    const int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                         static_cast<int>(s.size()), nullptr, 0);
    if (need <= 0) return {};
    std::wstring out(static_cast<std::size_t>(need), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                            static_cast<int>(s.size()), out.data(), need) != need) {
        return {};
    }
    return out;
}

std::string wide_to_utf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    const int need = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(static_cast<std::size_t>(need), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                            out.data(), need, nullptr, nullptr) != need) {
        return {};
    }
    return out;
}

void bytes_to_hex_lower(const unsigned char* bytes, std::size_t len, char* out) noexcept {
    static constexpr char kHex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < len; ++i) {
        out[i * 2] = kHex[(bytes[i] >> 4) & 0xfu];
        out[i * 2 + 1] = kHex[bytes[i] & 0xfu];
    }
    out[len * 2] = '\0';
}

bool is_hex_digit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool has_control_or_space(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c <= 0x20u || c == 0x7fu) return true;
    }
    return false;
}

bool parse_url_host(std::string_view url, std::string_view& out_host,
                    std::string_view& out_path) noexcept {
    if (url.size() < 9 || has_control_or_space(url)) return false;
    if (!ascii_ieq(url.substr(0, 8), "https://")) return false;
    std::string_view rest = url.substr(8);
    const std::size_t slash = rest.find_first_of("/?#");
    const std::string_view authority = (slash == std::string_view::npos) ? rest : rest.substr(0, slash);
    out_path = (slash == std::string_view::npos) ? std::string_view("/") : rest.substr(slash);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
    const std::size_t colon = authority.find(':');
    if (colon != std::string_view::npos) {
        const std::string_view port = authority.substr(colon + 1);
        if (port != "443") return false;
        out_host = authority.substr(0, colon);
    } else {
        out_host = authority;
    }
    return !out_host.empty();
}

// ---------------------------------------------------------------------------
// Minimal JSON parser helpers (escape-aware, nesting-safe).
// ---------------------------------------------------------------------------

void skip_ws(std::string_view s, std::size_t& p) noexcept {
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n')) ++p;
}

void append_utf8_codepoint(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7ffu) {
        out.push_back(static_cast<char>(0xc0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
    } else if (cp <= 0xffffu) {
        out.push_back(static_cast<char>(0xe0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
    } else if (cp <= 0x10ffffu) {
        out.push_back(static_cast<char>(0xf0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
    }
}

bool parse_hex4(std::string_view s, std::size_t p, std::uint32_t& out) noexcept {
    if (p + 4 > s.size()) return false;
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const char c = s[p + i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint32_t>(c - 'A' + 10);
        else return false;
    }
    out = v;
    return true;
}

bool parse_json_string(std::string_view s, std::size_t& p, std::string& out) {
    out.clear();
    skip_ws(s, p);
    if (p >= s.size() || s[p] != '"') return false;
    ++p;
    while (p < s.size()) {
        const char c = s[p++];
        if (c == '"') return true;
        if (static_cast<unsigned char>(c) < 0x20u) return false;
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (p >= s.size()) return false;
        const char e = s[p++];
        switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!parse_hex4(s, p, cp)) return false;
                p += 4;
                if (cp >= 0xd800u && cp <= 0xdbffu) {
                    if (p + 6 > s.size() || s[p] != '\\' || s[p + 1] != 'u') return false;
                    std::uint32_t lo = 0;
                    if (!parse_hex4(s, p + 2, lo) || lo < 0xdc00u || lo > 0xdfffu) return false;
                    p += 6;
                    cp = 0x10000u + (((cp - 0xd800u) << 10) | (lo - 0xdc00u));
                }
                append_utf8_codepoint(out, cp);
                break;
            }
            default: return false;
        }
    }
    return false;
}

bool skip_json_value(std::string_view s, std::size_t& p, unsigned depth = 0) {
    if (depth > 32u) return false;
    skip_ws(s, p);
    if (p >= s.size()) return false;
    const char c = s[p];
    if (c == '"') {
        std::string tmp;
        return parse_json_string(s, p, tmp);
    }
    if (c == '{') {
        ++p;
        skip_ws(s, p);
        if (p < s.size() && s[p] == '}') { ++p; return true; }
        for (;;) {
            std::string key;
            if (!parse_json_string(s, p, key)) return false;
            skip_ws(s, p);
            if (p >= s.size() || s[p] != ':') return false;
            ++p;
            if (!skip_json_value(s, p, depth + 1u)) return false;
            skip_ws(s, p);
            if (p >= s.size()) return false;
            if (s[p] == '}') { ++p; return true; }
            if (s[p] != ',') return false;
            ++p;
        }
    }
    if (c == '[') {
        ++p;
        skip_ws(s, p);
        if (p < s.size() && s[p] == ']') { ++p; return true; }
        for (;;) {
            if (!skip_json_value(s, p, depth + 1u)) return false;
            skip_ws(s, p);
            if (p >= s.size()) return false;
            if (s[p] == ']') { ++p; return true; }
            if (s[p] != ',') return false;
            ++p;
        }
    }
    while (p < s.size() && s[p] != ',' && s[p] != '}' && s[p] != ']' &&
           s[p] != ' ' && s[p] != '\t' && s[p] != '\r' && s[p] != '\n') {
        ++p;
    }
    return true;
}

bool parse_asset_object(std::string_view s, std::size_t& p, ReleaseAsset& out) {
    out = {};
    skip_ws(s, p);
    if (p >= s.size() || s[p] != '{') return false;
    ++p;
    skip_ws(s, p);
    if (p < s.size() && s[p] == '}') { ++p; return true; }
    for (;;) {
        std::string key;
        if (!parse_json_string(s, p, key)) return false;
        skip_ws(s, p);
        if (p >= s.size() || s[p] != ':') return false;
        ++p;
        if (key == "name") {
            if (!parse_json_string(s, p, out.name)) return false;
        } else if (key == "browser_download_url") {
            if (!parse_json_string(s, p, out.download_url)) return false;
        } else if (!skip_json_value(s, p, 2u)) {
            return false;
        }
        skip_ws(s, p);
        if (p >= s.size()) return false;
        if (s[p] == '}') { ++p; return true; }
        if (s[p] != ',') return false;
        ++p;
    }
}

// ---------------------------------------------------------------------------
// CRC-32 + Pure scalar RFC 1951 Inflate + ZIP parser (zero external tools).
// ---------------------------------------------------------------------------

std::uint32_t crc32_update(std::uint32_t crc, const unsigned char* data, std::size_t len) noexcept {
    crc = ~crc;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const std::uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

struct BitReader {
    const unsigned char* data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
    std::uint64_t bits = 0;
    unsigned nbits = 0;

    void fill() noexcept {
        while (nbits <= 56u && pos < size) {
            bits |= static_cast<std::uint64_t>(data[pos++]) << nbits;
            nbits += 8u;
        }
    }
    bool read(unsigned count, std::uint32_t& out) noexcept {
        if (count == 0u) { out = 0u; return true; }
        if (nbits < count) fill();
        if (nbits < count) return false;
        out = static_cast<std::uint32_t>(bits & ((1ULL << count) - 1ULL));
        bits >>= count;
        nbits -= count;
        return true;
    }
    void align_byte() noexcept {
        const unsigned drop = nbits & 7u;
        bits >>= drop;
        nbits -= drop;
    }
    bool read_aligned_u16(std::uint16_t& out) noexcept {
        align_byte();
        std::uint32_t v = 0;
        if (!read(16u, v)) return false;
        out = static_cast<std::uint16_t>(v);
        return true;
    }
};

struct HuffTable {
    static constexpr unsigned kMaxBits = 15u;
    std::array<unsigned, kMaxBits + 1u> counts{};
    std::vector<std::uint16_t> symbols;

    bool build(const unsigned char* lens, unsigned count) {
        counts.fill(0u);
        for (unsigned i = 0; i < count; ++i) {
            if (lens[i] > kMaxBits) return false;
            ++counts[lens[i]];
        }
        if (counts[0] == count) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (unsigned len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= static_cast<int>(counts[len]);
            if (left < 0) return false;
        }
        std::array<unsigned, kMaxBits + 1u> offsets{};
        for (unsigned len = 1; len < kMaxBits; ++len) {
            offsets[len + 1] = offsets[len] + counts[len];
        }
        symbols.assign(count, 0u);
        for (unsigned sym = 0; sym < count; ++sym) {
            if (lens[sym] != 0u) {
                symbols[offsets[lens[sym]]++] = static_cast<std::uint16_t>(sym);
            }
        }
        return true;
    }

    bool decode(BitReader& br, unsigned& out_sym) const noexcept {
        unsigned code = 0;
        unsigned first = 0;
        unsigned index = 0;
        for (unsigned len = 1; len <= kMaxBits; ++len) {
            std::uint32_t bit = 0;
            if (!br.read(1u, bit)) return false;
            code |= bit;
            const unsigned c = counts[len];
            if (code < first + c) {
                out_sym = symbols[index + (code - first)];
                return true;
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return false;
    }
};

bool inflate_rfc1951(const unsigned char* src, std::size_t src_len,
                     std::uint32_t expected_size, std::vector<unsigned char>& out) {
    static constexpr std::uint16_t kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
    };
    static constexpr unsigned char kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
    };
    static constexpr std::uint16_t kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
    };
    static constexpr unsigned char kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
    };
    static constexpr unsigned char kClOrder[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
    };

    out.clear();
    out.reserve(std::min<std::size_t>(expected_size, 4u * 1024u * 1024u));
    BitReader br{src, src_len, 0u, 0u, 0u};
    std::uint32_t bfinal = 0;
    do {
        std::uint32_t btype = 0;
        if (!br.read(1u, bfinal) || !br.read(2u, btype)) return false;
        if (btype == 0u) {
            std::uint16_t len = 0, nlen = 0;
            if (!br.read_aligned_u16(len) || !br.read_aligned_u16(nlen)) return false;
            if (static_cast<std::uint16_t>(len ^ nlen) != 0xffffu) return false;
            if (out.size() + len > expected_size || out.size() + len > kMaxEntryBytes) return false;
            for (std::uint16_t i = 0; i < len; ++i) {
                std::uint32_t byte = 0;
                if (!br.read(8u, byte)) return false;
                out.push_back(static_cast<unsigned char>(byte));
            }
            continue;
        }
        if (btype != 1u && btype != 2u) return false;

        HuffTable litlen, dist;
        if (btype == 1u) {
            unsigned char ll[288]{};
            unsigned char dl[32]{};
            for (unsigned i = 0; i <= 143u; ++i) ll[i] = 8u;
            for (unsigned i = 144u; i <= 255u; ++i) ll[i] = 9u;
            for (unsigned i = 256u; i <= 279u; ++i) ll[i] = 7u;
            for (unsigned i = 280u; i <= 287u; ++i) ll[i] = 8u;
            std::memset(dl, 5u, sizeof(dl));
            if (!litlen.build(ll, 288u) || !dist.build(dl, 32u)) return false;
        } else {
            std::uint32_t hlit = 0, hdist = 0, hclen = 0;
            if (!br.read(5u, hlit) || !br.read(5u, hdist) || !br.read(4u, hclen)) return false;
            hlit += 257u;
            hdist += 1u;
            hclen += 4u;
            if (hlit > 286u || hdist > 30u) return false;
            unsigned char cl_lens[19]{};
            for (std::uint32_t i = 0; i < hclen; ++i) {
                std::uint32_t v = 0;
                if (!br.read(3u, v)) return false;
                cl_lens[kClOrder[i]] = static_cast<unsigned char>(v);
            }
            HuffTable cl;
            if (!cl.build(cl_lens, 19u)) return false;
            std::vector<unsigned char> lens(hlit + hdist, 0u);
            std::size_t idx = 0;
            while (idx < lens.size()) {
                unsigned sym = 0;
                if (!cl.decode(br, sym)) return false;
                if (sym < 16u) {
                    lens[idx++] = static_cast<unsigned char>(sym);
                } else if (sym == 16u) {
                    std::uint32_t extra = 0;
                    if (idx == 0 || !br.read(2u, extra)) return false;
                    const unsigned rep = 3u + extra;
                    if (idx + rep > lens.size()) return false;
                    const unsigned char prev = lens[idx - 1u];
                    for (unsigned r = 0; r < rep; ++r) lens[idx++] = prev;
                } else if (sym == 17u) {
                    std::uint32_t extra = 0;
                    if (!br.read(3u, extra)) return false;
                    const unsigned rep = 3u + extra;
                    if (idx + rep > lens.size()) return false;
                    for (unsigned r = 0; r < rep; ++r) lens[idx++] = 0u;
                } else if (sym == 18u) {
                    std::uint32_t extra = 0;
                    if (!br.read(7u, extra)) return false;
                    const unsigned rep = 11u + extra;
                    if (idx + rep > lens.size()) return false;
                    for (unsigned r = 0; r < rep; ++r) lens[idx++] = 0u;
                } else {
                    return false;
                }
            }
            if (!litlen.build(lens.data(), hlit) || !dist.build(lens.data() + hlit, hdist)) {
                return false;
            }
        }

        for (;;) {
            unsigned sym = 0;
            if (!litlen.decode(br, sym)) return false;
            if (sym < 256u) {
                if (out.size() >= expected_size || out.size() >= kMaxEntryBytes) return false;
                out.push_back(static_cast<unsigned char>(sym));
            } else if (sym == 256u) {
                break;
            } else {
                const unsigned li = sym - 257u;
                if (li >= 29u) return false;
                std::uint32_t lextra = 0;
                if (!br.read(kLenExtra[li], lextra)) return false;
                const unsigned copy_len = kLenBase[li] + lextra;
                unsigned dsym = 0;
                if (!dist.decode(br, dsym) || dsym >= 30u) return false;
                std::uint32_t dextra = 0;
                if (!br.read(kDistExtra[dsym], dextra)) return false;
                const unsigned distance = kDistBase[dsym] + dextra;
                if (distance == 0u || distance > out.size()) return false;
                if (out.size() + copy_len > expected_size || out.size() + copy_len > kMaxEntryBytes) {
                    return false;
                }
                for (unsigned c = 0; c < copy_len; ++c) {
                    out.push_back(out[out.size() - distance]);
                }
            }
        }
    } while (!bfinal);
    return out.size() == expected_size;
}

std::uint16_t rd_u16(const unsigned char* p) noexcept {
    std::uint16_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}
std::uint32_t rd_u32(const unsigned char* p) noexcept {
    std::uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

bool read_file_bytes(const std::filesystem::path& path, std::uint32_t max_bytes,
                     std::vector<unsigned char>& out) {
    out.clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 0 ||
        static_cast<std::uint64_t>(sz.QuadPart) > max_bytes) {
        CloseHandle(f);
        return false;
    }
    const auto len = static_cast<std::size_t>(sz.QuadPart);
    out.resize(len);
    std::size_t got_total = 0;
    while (got_total < len) {
        DWORD chunk = 0;
        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(len - got_total, 1u << 20));
        if (!ReadFile(f, out.data() + got_total, want, &chunk, nullptr) || chunk == 0) {
            CloseHandle(f);
            out.clear();
            return false;
        }
        got_total += chunk;
    }
    CloseHandle(f);
    return true;
}

bool write_file_bytes(const std::filesystem::path& path, const unsigned char* data, std::size_t len,
                      DWORD& out_err) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        out_err = GetLastError();
        return false;
    }
    std::size_t done = 0;
    while (done < len) {
        DWORD written = 0;
        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(len - done, 1u << 20));
        if (!WriteFile(f, data + done, want, &written, nullptr) || written == 0) {
            out_err = GetLastError();
            CloseHandle(f);
            DeleteFileW(path.c_str());
            return false;
        }
        done += written;
    }
    CloseHandle(f);
    out_err = 0;
    return true;
}

// ---------------------------------------------------------------------------
// Dynamic BCrypt SHA-256 (zero link-time dep on bcrypt.lib).
// ---------------------------------------------------------------------------

struct BCryptApi {
    HMODULE mod = nullptr;
    decltype(&BCryptOpenAlgorithmProvider) open = nullptr;
    decltype(&BCryptCloseAlgorithmProvider) close = nullptr;
    decltype(&BCryptCreateHash) create = nullptr;
    decltype(&BCryptHashData) hash_data = nullptr;
    decltype(&BCryptFinishHash) finish = nullptr;
    decltype(&BCryptDestroyHash) destroy = nullptr;

    bool load() noexcept {
        mod = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod) return false;
        open = reinterpret_cast<decltype(open)>(reinterpret_cast<void*>(GetProcAddress(mod, "BCryptOpenAlgorithmProvider")));
        close = reinterpret_cast<decltype(close)>(reinterpret_cast<void*>(GetProcAddress(mod, "BCryptCloseAlgorithmProvider")));
        create = reinterpret_cast<decltype(create)>(reinterpret_cast<void*>(GetProcAddress(mod, "BCryptCreateHash")));
        hash_data = reinterpret_cast<decltype(hash_data)>(reinterpret_cast<void*>(GetProcAddress(mod, "BCryptHashData")));
        finish = reinterpret_cast<decltype(finish)>(reinterpret_cast<void*>(GetProcAddress(mod, "BCryptFinishHash")));
        destroy = reinterpret_cast<decltype(destroy)>(reinterpret_cast<void*>(GetProcAddress(mod, "BCryptDestroyHash")));
        return open && close && create && hash_data && finish && destroy;
    }
    ~BCryptApi() noexcept {
        if (mod) FreeLibrary(mod);
    }
};

// ---------------------------------------------------------------------------
// Dynamic WinHTTP + 200 ms local proxy port probe (zero external deps).
// ---------------------------------------------------------------------------

struct WinHttpApi {
    HMODULE mod = nullptr;
    decltype(&WinHttpOpen) open = nullptr;
    decltype(&WinHttpConnect) connect = nullptr;
    decltype(&WinHttpOpenRequest) open_req = nullptr;
    decltype(&WinHttpSendRequest) send_req = nullptr;
    decltype(&WinHttpReceiveResponse) recv_resp = nullptr;
    decltype(&WinHttpQueryHeaders) query_headers = nullptr;
    decltype(&WinHttpQueryDataAvailable) query_avail = nullptr;
    decltype(&WinHttpReadData) read_data = nullptr;
    decltype(&WinHttpCloseHandle) close = nullptr;
    decltype(&WinHttpSetTimeouts) set_timeouts = nullptr;
    decltype(&WinHttpSetOption) set_option = nullptr;
    decltype(&WinHttpGetIEProxyConfigForCurrentUser) get_ie_proxy = nullptr;

    bool load() noexcept {
        mod = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod) return false;
        open = reinterpret_cast<decltype(open)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpOpen")));
        connect = reinterpret_cast<decltype(connect)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpConnect")));
        open_req = reinterpret_cast<decltype(open_req)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpOpenRequest")));
        send_req = reinterpret_cast<decltype(send_req)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpSendRequest")));
        recv_resp = reinterpret_cast<decltype(recv_resp)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpReceiveResponse")));
        query_headers = reinterpret_cast<decltype(query_headers)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpQueryHeaders")));
        query_avail = reinterpret_cast<decltype(query_avail)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpQueryDataAvailable")));
        read_data = reinterpret_cast<decltype(read_data)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpReadData")));
        close = reinterpret_cast<decltype(close)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpCloseHandle")));
        set_timeouts = reinterpret_cast<decltype(set_timeouts)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpSetTimeouts")));
        set_option = reinterpret_cast<decltype(set_option)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpSetOption")));
        get_ie_proxy = reinterpret_cast<decltype(get_ie_proxy)>(reinterpret_cast<void*>(GetProcAddress(mod, "WinHttpGetIEProxyConfigForCurrentUser")));
        return open && connect && open_req && send_req && recv_resp &&
               query_headers && query_avail && read_data && close && set_timeouts && set_option;
    }
    ~WinHttpApi() noexcept {
        if (mod) FreeLibrary(mod);
    }
};

bool probe_local_proxy_port(std::uint16_t port, std::uint32_t timeout_ms) noexcept {
    HMODULE ws = LoadLibraryExW(L"ws2_32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ws) return false;
    auto wsa_startup = reinterpret_cast<int (WSAAPI*)(WORD, LPWSADATA)>(reinterpret_cast<void*>(GetProcAddress(ws, "WSAStartup")));
    auto wsa_cleanup = reinterpret_cast<int (WSAAPI*)()>(reinterpret_cast<void*>(GetProcAddress(ws, "WSACleanup")));
    auto fn_socket = reinterpret_cast<SOCKET (WSAAPI*)(int, int, int)>(reinterpret_cast<void*>(GetProcAddress(ws, "socket")));
    auto fn_ioctlsocket = reinterpret_cast<int (WSAAPI*)(SOCKET, long, u_long*)>(reinterpret_cast<void*>(GetProcAddress(ws, "ioctlsocket")));
    auto fn_connect = reinterpret_cast<int (WSAAPI*)(SOCKET, const sockaddr*, int)>(reinterpret_cast<void*>(GetProcAddress(ws, "connect")));
    auto fn_select = reinterpret_cast<int (WSAAPI*)(int, fd_set*, fd_set*, fd_set*, const timeval*)>(reinterpret_cast<void*>(GetProcAddress(ws, "select")));
    auto fn_getsockopt = reinterpret_cast<int (WSAAPI*)(SOCKET, int, int, char*, int*)>(reinterpret_cast<void*>(GetProcAddress(ws, "getsockopt")));
    auto fn_closesocket = reinterpret_cast<int (WSAAPI*)(SOCKET)>(reinterpret_cast<void*>(GetProcAddress(ws, "closesocket")));
    auto fn_htons = reinterpret_cast<u_short (WSAAPI*)(u_short)>(reinterpret_cast<void*>(GetProcAddress(ws, "htons")));
    auto fn_htonl = reinterpret_cast<u_long (WSAAPI*)(u_long)>(reinterpret_cast<void*>(GetProcAddress(ws, "htonl")));
    bool open_ok = false;
    if (wsa_startup && wsa_cleanup && fn_socket && fn_ioctlsocket && fn_connect &&
        fn_select && fn_getsockopt && fn_closesocket && fn_htons && fn_htonl) {
        WSADATA wd{};
        if (wsa_startup(MAKEWORD(2, 2), &wd) == 0) {
            SOCKET s = fn_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s != INVALID_SOCKET) {
                u_long nonblock = 1;
                fn_ioctlsocket(s, FIONBIO, &nonblock);
                sockaddr_in addr{};
                addr.sin_family = AF_INET;
                addr.sin_port = fn_htons(port);
                addr.sin_addr.s_addr = fn_htonl(INADDR_LOOPBACK);
                const int rc = fn_connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
                if (rc == 0) {
                    open_ok = true;
                } else {
                    fd_set wfds{}, efds{};
                    wfds.fd_count = 1;
                    wfds.fd_array[0] = s;
                    efds.fd_count = 1;
                    efds.fd_array[0] = s;
                    timeval tv{};
                    tv.tv_sec = static_cast<long>(timeout_ms / 1000u);
                    tv.tv_usec = static_cast<long>((timeout_ms % 1000u) * 1000u);
                    if (fn_select(0, nullptr, &wfds, &efds, &tv) > 0 && wfds.fd_count > 0) {
                        int so_err = -1;
                        int opt_len = sizeof(so_err);
                        if (fn_getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &opt_len) == 0 &&
                            so_err == 0) {
                            open_ok = true;
                        }
                    }
                }
                fn_closesocket(s);
            }
            wsa_cleanup();
        }
    }
    FreeLibrary(ws);
    return open_ok;
}

bool http_get_https(WinHttpApi& api, const ProxySpec& proxy, const std::string& url,
                    bool is_api, std::uint32_t max_bytes, std::uint32_t timeout_ms,
                    std::vector<unsigned char>& out_body,
                    std::atomic<bool>* cancelled = nullptr,
                    CRITICAL_SECTION* http_cs = nullptr,
                    HINTERNET* active_sess = nullptr,
                    HINTERNET* active_conn = nullptr,
                    HINTERNET* active_req = nullptr) {
    out_body.clear();
    if (cancelled && cancelled->load(std::memory_order_acquire)) return false;
    if (is_api ? !is_allowed_api_url(url) : !is_allowed_download_url(url)) return false;

    std::string current_url = url;
    for (int redir = 0; redir < 4; ++redir) {
        if (cancelled && cancelled->load(std::memory_order_acquire)) return false;
        if (redir > 0) {
            if (is_api ? !is_allowed_api_url(current_url) : !is_allowed_download_url(current_url)) {
                return false;
            }
        }
        ParsedUrl pu{};
        if (!parse_https_url(current_url, pu)) return false;

        const DWORD access_type = proxy.direct ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        LPCWSTR proxy_name = proxy.direct ? WINHTTP_NO_PROXY_NAME : proxy.server.c_str();
        HINTERNET sess = api.open(L"V3PerformanceUpdater/1.0", access_type, proxy_name,
                                  WINHTTP_NO_PROXY_BYPASS, 0);
        if (!sess) return false;
        const int t = static_cast<int>(std::max<std::uint32_t>(timeout_ms, 200u));
        api.set_timeouts(sess, t, t, t, t);

        HINTERNET conn = api.connect(sess, pu.host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!conn) {
            api.close(sess);
            return false;
        }
        HINTERNET req = api.open_req(conn, L"GET", pu.path_and_query.c_str(), nullptr,
                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     WINHTTP_FLAG_SECURE);
        if (!req) {
            api.close(conn);
            api.close(sess);
            return false;
        }
        DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!api.set_option(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy,
                            sizeof(redirect_policy))) {
            api.close(req);
            api.close(conn);
            api.close(sess);
            return false;
        }

        const bool tracked = (http_cs && active_sess && active_conn && active_req);
        if (tracked) {
            EnterCriticalSection(http_cs);
            const bool abort_now = (cancelled && cancelled->load(std::memory_order_acquire));
            if (!abort_now) {
                *active_sess = sess;
                *active_conn = conn;
                *active_req = req;
            }
            LeaveCriticalSection(http_cs);
            if (abort_now) {
                api.close(req);
                api.close(conn);
                api.close(sess);
                return false;
            }
        } else if (cancelled && cancelled->load(std::memory_order_acquire)) {
            api.close(req);
            api.close(conn);
            api.close(sess);
            return false;
        }

        auto release_handles = [&]() {
            HINTERNET r = req, c = conn, s = sess;
            if (tracked) {
                EnterCriticalSection(http_cs);
                r = *active_req;
                c = *active_conn;
                s = *active_sess;
                *active_req = nullptr;
                *active_conn = nullptr;
                *active_sess = nullptr;
                LeaveCriticalSection(http_cs);
            }
            if (r) api.close(r);
            if (c) api.close(c);
            if (s) api.close(s);
        };

        const wchar_t* hdrs = is_api
            ? L"Accept: application/vnd.github+json\r\n"
            : L"Accept: application/octet-stream\r\n";
        BOOL ok = api.send_req(req, hdrs, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                  api.recv_resp(req, nullptr);
        DWORD status = 0;
        DWORD status_sz = sizeof(status);
        if (ok) {
            ok = api.query_headers(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                   WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz,
                                   WINHTTP_NO_HEADER_INDEX);
        }
        if (ok && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)) {
            wchar_t loc[4096]{};
            DWORD loc_sz = sizeof(loc);
            const BOOL got_loc = api.query_headers(req, WINHTTP_QUERY_LOCATION,
                                                   WINHTTP_HEADER_NAME_BY_INDEX, loc, &loc_sz,
                                                   WINHTTP_NO_HEADER_INDEX);
            release_handles();
            if (!got_loc) return false;
            current_url = wide_to_utf8(loc);
            continue;
        }
        if (!ok || status != 200u) {
            release_handles();
            return false;
        }
        for (;;) {
            if (cancelled && cancelled->load(std::memory_order_acquire)) { ok = FALSE; break; }
            DWORD avail = 0;
            if (!api.query_avail(req, &avail)) { ok = FALSE; break; }
            if (avail == 0) break;
            if (out_body.size() + avail > max_bytes) { ok = FALSE; break; }
            const std::size_t old_sz = out_body.size();
            out_body.resize(old_sz + avail);
            DWORD read_now = 0;
            if (!api.read_data(req, out_body.data() + old_sz, avail, &read_now)) { ok = FALSE; break; }
            out_body.resize(old_sz + read_now);
        }
        release_handles();
        return ok != FALSE;
    }
    return false;
}

bool parse_ie_proxy_value(std::string_view raw, ProxySpec& out) {
    // Handle both "host:port" and IE multi-protocol "http=h:p;https=h:p".
    std::string_view https_val, http_val, bare_val;
    std::size_t pos = 0;
    while (pos < raw.size()) {
        const std::size_t semi = raw.find(';', pos);
        std::string_view part = trim_ascii(semi == std::string_view::npos
                                               ? raw.substr(pos)
                                               : raw.substr(pos, semi - pos));
        pos = (semi == std::string_view::npos) ? raw.size() : semi + 1;
        if (part.empty()) continue;
        const std::size_t eq = part.find('=');
        if (eq == std::string_view::npos) {
            if (bare_val.empty()) bare_val = part;
        } else {
            const std::string_view proto = trim_ascii(part.substr(0, eq));
            const std::string_view val = trim_ascii(part.substr(eq + 1));
            if (ascii_ieq(proto, "https")) https_val = val;
            else if (ascii_ieq(proto, "http")) http_val = val;
        }
    }
    const std::string_view pick = !https_val.empty() ? https_val : (!http_val.empty() ? http_val : bare_val);
    return !pick.empty() && parse_proxy_env_value(pick, out);
}

std::vector<ProxySpec> build_initial_proxies(WinHttpApi& api) {
    std::vector<ProxySpec> list;
    // 1. Environment proxies.
    const char* env_names[] = {
        "HTTPS_PROXY", "https_proxy", "HTTP_PROXY", "http_proxy", "ALL_PROXY", "all_proxy",
    };
    for (const char* name : env_names) {
        char buf[512]{};
        const DWORD n = GetEnvironmentVariableA(name, buf, sizeof(buf));
        if (n > 0 && n < sizeof(buf)) {
            ProxySpec spec{};
            if (parse_proxy_env_value(std::string_view(buf, n), spec)) {
                spec.safe_label = std::string("env:") + name;
                list.push_back(std::move(spec));
                break;
            }
        }
    }
    // 2. Windows system/IE proxy.
    if (api.get_ie_proxy) {
        WINHTTP_CURRENT_USER_IE_PROXY_CONFIG cfg{};
        if (api.get_ie_proxy(&cfg)) {
            if (cfg.lpszProxy && cfg.lpszProxy[0]) {
                ProxySpec spec{};
                if (parse_ie_proxy_value(wide_to_utf8(cfg.lpszProxy), spec)) {
                    const bool dup = !list.empty() && !list.front().direct &&
                                     list.front().server == spec.server;
                    if (!dup) {
                        spec.safe_label = "system_proxy";
                        list.push_back(std::move(spec));
                    }
                }
            }
            if (cfg.lpszAutoConfigUrl) GlobalFree(cfg.lpszAutoConfigUrl);
            if (cfg.lpszProxy) GlobalFree(cfg.lpszProxy);
            if (cfg.lpszProxyBypass) GlobalFree(cfg.lpszProxyBypass);
        }
    }
    // 3. Direct connection.
    ProxySpec direct{};
    direct.direct = true;
    direct.safe_label = "direct";
    list.push_back(std::move(direct));
    return list;
}

enum class SumsMatch { Missing, Matched, Conflict };

SumsMatch parse_sha256sums_impl(std::string_view text,
                                std::string_view target_name,
                                std::string& out_hex64) {
    out_hex64.clear();
    bool found = false;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? text.substr(pos)
                                    : text.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;
        line = trim_ascii(line);
        if (line.size() < 66) continue;
        std::string_view hex = line.substr(0, 64);
        bool hex_ok = true;
        for (char c : hex) {
            if (!is_hex_digit(c)) { hex_ok = false; break; }
        }
        if (!hex_ok) continue;
        if (line[64] != ' ' && line[64] != '\t') continue;
        std::string_view fname = trim_ascii(line.substr(65));
        if (!fname.empty() && fname.front() == '*') fname.remove_prefix(1);
        if (fname != target_name) continue;
        std::string norm;
        norm.reserve(64);
        for (char c : hex) norm.push_back(ascii_lower(c));
        if (found && out_hex64 != norm) {
            out_hex64.clear();
            return SumsMatch::Conflict;
        }
        out_hex64 = std::move(norm);
        found = true;
    }
    return found ? SumsMatch::Matched : SumsMatch::Missing;
}

bool wieq(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        wchar_t ca = a[i], cb = b[i];
        if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca - L'A' + L'a');
        if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb - L'A' + L'a');
        if (ca != cb) return false;
    }
    return true;
}

std::wstring unquote_cmdline_token(std::wstring_view tok) {
    std::wstring out;
    out.reserve(tok.size());
    bool in_quotes = false;
    std::size_t i = 0;
    while (i < tok.size()) {
        if (tok[i] == L'\\') {
            std::size_t bs = 0;
            while (i < tok.size() && tok[i] == L'\\') { ++bs; ++i; }
            if (i < tok.size() && tok[i] == L'"') {
                out.append(bs / 2u, L'\\');
                if ((bs & 1u) != 0u) {
                    out.push_back(L'"');
                } else {
                    in_quotes = !in_quotes;
                }
                ++i;
            } else {
                out.append(bs, L'\\');
            }
            continue;
        }
        if (tok[i] == L'"') {
            in_quotes = !in_quotes;
            ++i;
            continue;
        }
        out.push_back(tok[i++]);
    }
    return out;
}

std::size_t scan_cmdline_token(std::wstring_view s, std::size_t pos, bool& out_had_quotes) noexcept {
    bool in_quotes = false;
    out_had_quotes = false;
    std::size_t i = pos;
    while (i < s.size()) {
        const wchar_t ch = s[i];
        if (!in_quotes && (ch == L' ' || ch == L'\t')) break;
        if (ch == L'\\') {
            std::size_t bs = 0;
            while (i < s.size() && s[i] == L'\\') { ++bs; ++i; }
            if (i < s.size() && s[i] == L'"') {
                if ((bs & 1u) == 0u) {
                    in_quotes = !in_quotes;
                    out_had_quotes = true;
                }
                ++i;
            }
            continue;
        }
        if (ch == L'"') {
            in_quotes = !in_quotes;
            out_had_quotes = true;
            ++i;
            continue;
        }
        ++i;
    }
    return i;
}

void query_game_and_launcher_state(const std::filesystem::path& target_exe,
                                   bool& out_game_running,
                                   bool& out_launcher_running) noexcept {
    out_game_running = false;
    out_launcher_running = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    const std::wstring target = target_exe.wstring();
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"dowser.exe") == 0 ||
                _wcsicmp(entry.szExeFile, L"bootstrapper-v2.exe") == 0 ||
                _wcsicmp(entry.szExeFile, L"Paradox Launcher.exe") == 0) {
                out_launcher_running = true;
                continue;
            }
            if (!out_game_running && _wcsicmp(entry.szExeFile, L"victoria3.exe") == 0) {
                HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
                if (!proc) continue;
                wchar_t path[1024]{};
                DWORD len = 1024;
                const BOOL ok = QueryFullProcessImageNameW(proc, 0, path, &len);
                CloseHandle(proc);
                if (ok && _wcsicmp(path, target.c_str()) == 0) {
                    out_game_running = true;
                }
            }
        } while (Process32NextW(snap, &entry) && !(out_game_running && out_launcher_running));
    }
    CloseHandle(snap);
}

bool is_same_dir_game_running(const std::filesystem::path& target_exe) noexcept {
    bool game = false;
    bool launcher = false;
    query_game_and_launcher_state(target_exe, game, launcher);
    return game;
}

bool target_files_unlocked(const std::filesystem::path& bin_dir,
                           const std::vector<std::string>& members,
                           std::string_view install_root) noexcept {
    const std::string play_rel = std::string(install_root) + "/Play.exe";
    for (const auto& rel : members) {
        if (rel == play_rel || rel == "V3Performance/Play.exe" || rel == "V3ModFramework/Play.exe") {
            continue;  // Running exe renamed via MoveFileExW.
        }
        const std::filesystem::path target = bin_dir / utf8_to_wide(rel);
        const DWORD attr = GetFileAttributesW(target.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) continue;
        HANDLE h = CreateFileW(target.c_str(), GENERIC_WRITE | DELETE, 0, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        CloseHandle(h);
    }
    return true;
}

bool is_reparse_point_path(const std::filesystem::path& path) noexcept {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u;
}

bool is_regular_file_no_reparse(const std::filesystem::path& path) noexcept {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES &&
           (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0u;
}

bool is_regular_dir_no_reparse(const std::filesystem::path& path) noexcept {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES &&
           (attr & FILE_ATTRIBUTE_DIRECTORY) != 0u &&
           (attr & FILE_ATTRIBUTE_REPARSE_POINT) == 0u;
}

bool is_safe_chain_partner_name(std::string_view name) noexcept {
    if (name.size() <= 4u || name.size() > 128u) return false;
    if (name.find("..") != std::string_view::npos) return false;
    for (unsigned char c : name) {
        if (c < 0x20u || c == '\\' || c == '/' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }
    if (!ascii_ieq(name.substr(name.size() - 4u), ".dll")) return false;
    for (const char* reserved : kReservedChainNames) {
        if (ascii_ieq(name, reserved)) return false;
    }
    return true;
}

enum class ChainConfigStatus { Missing, Empty, Valid, Invalid };

ChainConfigStatus read_chain_dll_target(const std::filesystem::path& path,
                                        std::string& out_target) {
    out_target.clear();
    const DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return ChainConfigStatus::Missing;
    if ((attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        return ChainConfigStatus::Invalid;
    }
    std::vector<unsigned char> raw;
    if (!read_file_bytes(path, 4096u, raw)) return ChainConfigStatus::Invalid;
    for (unsigned char c : raw) {
        if (c == 0u) return ChainConfigStatus::Invalid;
    }
    std::string_view text(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (text.size() >= 3u &&
        static_cast<unsigned char>(text[0]) == 0xefu &&
        static_cast<unsigned char>(text[1]) == 0xbbu &&
        static_cast<unsigned char>(text[2]) == 0xbfu) {
        text.remove_prefix(3u);
    }
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? text.substr(pos)
                                    : text.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1u;
        line = trim_ascii(line);
        if (line.empty() || line.front() == '#') continue;
        out_target.assign(line);
        return ChainConfigStatus::Valid;
    }
    return ChainConfigStatus::Empty;
}

bool parse_json_int(std::string_view s, std::size_t& p, std::int64_t& out) noexcept {
    skip_ws(s, p);
    if (p >= s.size()) return false;
    bool neg = false;
    if (s[p] == '-') {
        neg = true;
        ++p;
    }
    if (p >= s.size() || s[p] < '0' || s[p] > '9') return false;
    std::int64_t val = 0;
    while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
        const int digit = s[p++] - '0';
        if (val > (INT64_MAX - digit) / 10) return false;
        val = val * 10 + digit;
    }
    out = neg ? -val : val;
    return true;
}

bool parse_json_bool(std::string_view s, std::size_t& p, bool& out) noexcept {
    skip_ws(s, p);
    if (p + 4u <= s.size() && s.substr(p, 4u) == "true") {
        p += 4u;
        out = true;
        return true;
    }
    if (p + 5u <= s.size() && s.substr(p, 5u) == "false") {
        p += 5u;
        out = false;
        return true;
    }
    return false;
}

struct LegacyReceipt {
    std::int64_t schema_version = 0;
    std::string mode;
    std::string installed_dll_name;
    std::string installed_dll_sha256;
    std::string chained_next_dll;
    std::string previous_chain_dll_txt;
    bool backed_up_version_orig = false;
    std::string backup_version_orig_name;
};

bool parse_legacy_receipt_json(std::string_view text, LegacyReceipt& out) {
    out = {};
    if (text.size() >= 3u &&
        static_cast<unsigned char>(text[0]) == 0xefu &&
        static_cast<unsigned char>(text[1]) == 0xbbu &&
        static_cast<unsigned char>(text[2]) == 0xbfu) {
        text.remove_prefix(3u);
    }
    std::size_t p = 0;
    skip_ws(text, p);
    if (p >= text.size() || text[p] != '{') return false;
    ++p;
    skip_ws(text, p);
    if (p < text.size() && text[p] == '}') { ++p; return true; }
    for (;;) {
        std::string key;
        if (!parse_json_string(text, p, key)) return false;
        skip_ws(text, p);
        if (p >= text.size() || text[p] != ':') return false;
        ++p;
        skip_ws(text, p);
        if (p + 4u <= text.size() && text.substr(p, 4u) == "null") {
            p += 4u;
        } else if (key == "schema_version") {
            if (!parse_json_int(text, p, out.schema_version)) return false;
        } else if (key == "mode") {
            if (!parse_json_string(text, p, out.mode)) return false;
        } else if (key == "installed_dll_name") {
            if (!parse_json_string(text, p, out.installed_dll_name)) return false;
        } else if (key == "installed_dll_sha256") {
            if (!parse_json_string(text, p, out.installed_dll_sha256)) return false;
        } else if (key == "chained_next_dll") {
            if (!parse_json_string(text, p, out.chained_next_dll)) return false;
        } else if (key == "previous_chain_dll_txt") {
            if (!parse_json_string(text, p, out.previous_chain_dll_txt)) return false;
        } else if (key == "backed_up_version_orig") {
            if (!parse_json_bool(text, p, out.backed_up_version_orig)) return false;
        } else if (key == "backup_version_orig_name") {
            if (!parse_json_string(text, p, out.backup_version_orig_name)) return false;
        } else if (!skip_json_value(text, p, 1u)) {
            return false;
        }
        skip_ws(text, p);
        if (p >= text.size()) return false;
        if (text[p] == '}') { ++p; break; }
        if (text[p] != ',') return false;
        ++p;
    }
    return true;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = ascii_lower(c);
    return out;
}

bool is_hex64(std::string_view s) noexcept {
    if (s.size() != 64u) return false;
    for (char c : s) {
        if (!is_hex_digit(c)) return false;
    }
    return true;
}

bool scan_regular_tree_files(const std::filesystem::path& base,
                             const std::filesystem::path& rel_prefix,
                             const std::filesystem::path& skip_abs_a,
                             const std::filesystem::path& skip_abs_b,
                             std::vector<std::filesystem::path>& out_rel_files) {
    const std::filesystem::path current = rel_prefix.empty() ? base : (base / rel_prefix);
    if (!is_regular_dir_no_reparse(current)) return false;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((current / L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    bool ok = true;
    do {
        if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        const std::filesystem::path child_rel = rel_prefix.empty()
                                                    ? std::filesystem::path(fd.cFileName)
                                                    : (rel_prefix / fd.cFileName);
        const std::filesystem::path child_abs = base / child_rel;
        if ((!skip_abs_a.empty() && _wcsicmp(child_abs.c_str(), skip_abs_a.c_str()) == 0) ||
            (!skip_abs_b.empty() && _wcsicmp(child_abs.c_str(), skip_abs_b.c_str()) == 0)) {
            continue;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
            ok = false;
            break;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            if (!scan_regular_tree_files(base, child_rel, skip_abs_a, skip_abs_b, out_rel_files)) {
                ok = false;
                break;
            }
        } else {
            out_rel_files.push_back(child_rel);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

std::size_t normalize_win_path_buf(wchar_t* s) noexcept {
    for (wchar_t* p = s; *p; ++p) {
        if (*p == L'/') *p = L'\\';
    }
    std::size_t len = std::wcslen(s);
    while (len > 3u && s[len - 1u] == L'\\') {
        s[--len] = L'\0';
    }
    return len;
}

bool same_canonical_path_ci(const std::filesystem::path& a,
                            const std::filesystem::path& b) noexcept {
    if (a.empty() || b.empty()) return false;
    wchar_t a_buf[32768]{};
    wchar_t b_buf[32768]{};
    const DWORD an = GetFullPathNameW(a.c_str(), 32768u, a_buf, nullptr);
    const DWORD bn = GetFullPathNameW(b.c_str(), 32768u, b_buf, nullptr);
    if (an == 0u || an >= 32768u || bn == 0u || bn >= 32768u) return false;
    const std::size_t al = normalize_win_path_buf(a_buf);
    const std::size_t bl = normalize_win_path_buf(b_buf);
    return al == bl && _wcsicmp(a_buf, b_buf) == 0;
}

void leave_dir_if_inside(const std::filesystem::path& dir,
                         const std::filesystem::path& fallback_dir) noexcept {
    wchar_t cwd_buf[32768]{};
    const DWORD cwd_n = GetCurrentDirectoryW(32768u, cwd_buf);
    if (cwd_n == 0u || cwd_n >= 32768u) return;
    wchar_t dir_buf[32768]{};
    const DWORD dir_n = GetFullPathNameW(dir.c_str(), 32768u, dir_buf, nullptr);
    if (dir_n == 0u || dir_n >= 32768u) return;
    const std::size_t cwd_len = normalize_win_path_buf(cwd_buf);
    const std::size_t dir_len = normalize_win_path_buf(dir_buf);
    if (dir_len == 0u || cwd_len < dir_len) return;
    if (_wcsnicmp(cwd_buf, dir_buf, dir_len) == 0 &&
        (cwd_len == dir_len || cwd_buf[dir_len] == L'\\')) {
        SetCurrentDirectoryW(fallback_dir.c_str());
    }
}

bool remove_tree_strict_no_reparse(const std::filesystem::path& dir,
                                   const std::filesystem::path& self_exe_path,
                                   const std::filesystem::path& self_exe_move_dst,
                                   bool& out_self_moved,
                                   DWORD& out_win32_err) {
    if (!is_regular_dir_no_reparse(dir)) {
        out_win32_err = ERROR_ACCESS_DENIED;
        return false;
    }
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir / L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        bool ok = true;
        do {
            if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) {
                continue;
            }
            const std::filesystem::path child = dir / fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
                out_win32_err = ERROR_ACCESS_DENIED;
                ok = false;
                break;
            }
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
                if (!remove_tree_strict_no_reparse(child, self_exe_path, self_exe_move_dst,
                                                   out_self_moved, out_win32_err)) {
                    ok = false;
                    break;
                }
            } else {
                if (!self_exe_path.empty() && same_canonical_path_ci(child, self_exe_path)) {
                    DeleteFileW(self_exe_move_dst.c_str());
                    if (!MoveFileExW(child.c_str(), self_exe_move_dst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                        out_win32_err = GetLastError();
                        ok = false;
                        break;
                    }
                    out_self_moved = true;
                } else if (!DeleteFileW(child.c_str())) {
                    out_win32_err = GetLastError();
                    ok = false;
                    break;
                }
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        if (!ok) return false;
    }
    if (!RemoveDirectoryW(dir.c_str())) {
        out_win32_err = GetLastError();
        return false;
    }
    return true;
}

bool is_safe_cli_arg(std::wstring_view s) noexcept {
    for (wchar_t ch : s) {
        if (ch == L'\0' || ch == L'\r' || ch == L'\n') return false;
    }
    return true;
}

bool is_digits_only(std::wstring_view s) noexcept {
    if (s.empty()) return false;
    for (wchar_t ch : s) {
        if (ch < L'0' || ch > L'9') return false;
    }
    return true;
}

std::wstring quote_win32_arg(std::wstring_view arg) {
    bool needs_quotes = arg.empty();
    for (wchar_t c : arg) {
        if (c == L' ' || c == L'\t' || c == L'"') {
            needs_quotes = true;
            break;
        }
    }
    if (!needs_quotes) return std::wstring(arg);
    std::wstring out;
    out.push_back(L'"');
    std::size_t bs = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++bs;
        } else if (c == L'"') {
            out.append(bs * 2u + 1u, L'\\');
            out.push_back(L'"');
            bs = 0;
        } else {
            if (bs > 0u) {
                out.append(bs, L'\\');
                bs = 0;
            }
            out.push_back(c);
        }
    }
    if (bs > 0u) out.append(bs * 2u, L'\\');
    out.push_back(L'"');
    return out;
}

std::filesystem::path find_system_powershell() {
    wchar_t sysdir[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(sysdir, MAX_PATH);
    if (n == 0u || n >= MAX_PATH) return {};
    return std::filesystem::path(sysdir) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
}

bool run_steam_launch_script(const std::filesystem::path& script_path,
                             const std::vector<std::wstring>& script_args,
                             DWORD& out_exit_code,
                             std::string& out_stdout,
                             DWORD& out_win32_err) {
    out_exit_code = 1u;
    out_stdout.clear();
    out_win32_err = 0u;

    const std::filesystem::path ps_exe = find_system_powershell();
    if (ps_exe.empty() || !is_regular_file_no_reparse(ps_exe)) {
        out_win32_err = ERROR_FILE_NOT_FOUND;
        return false;
    }
    if (!is_regular_file_no_reparse(script_path) || !is_safe_cli_arg(script_path.wstring())) {
        out_win32_err = ERROR_INVALID_NAME;
        return false;
    }

    std::wstring cmd = quote_win32_arg(ps_exe.wstring()) +
                       L" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File " +
                       quote_win32_arg(script_path.wstring());
    for (const auto& arg : script_args) {
        if (!is_safe_cli_arg(arg)) {
            out_win32_err = ERROR_INVALID_PARAMETER;
            return false;
        }
        cmd.push_back(L' ');
        cmd.append(quote_win32_arg(arg));
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE pipe_r = nullptr;
    HANDLE pipe_w = nullptr;
    if (!CreatePipe(&pipe_r, &pipe_w, &sa, 0)) {
        out_win32_err = GetLastError();
        return false;
    }
    SetHandleInformation(pipe_r, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = pipe_w;
    si.hStdError = pipe_w;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(
        ps_exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
        nullptr, nullptr, &si, &pi);
    const DWORD create_err = created ? 0u : GetLastError();
    CloseHandle(pipe_w);
    if (!created) {
        CloseHandle(pipe_r);
        out_win32_err = create_err;
        return false;
    }

    const std::uint64_t deadline = GetTickCount64() + 30000ULL;
    bool timed_out = false;
    char buf[4096]{};
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(pipe_r, nullptr, 0, nullptr, &avail, nullptr) && avail > 0u) {
            DWORD got = 0;
            if (ReadFile(pipe_r, buf, sizeof(buf), &got, nullptr) && got > 0u) {
                if (out_stdout.size() < 65536u) {
                    out_stdout.append(buf, got);
                }
            }
            continue;
        }
        const DWORD wait = WaitForSingleObject(pi.hProcess, 50u);
        if (wait == WAIT_OBJECT_0) {
            // Drain any remaining bytes written before exit.
            for (;;) {
                DWORD rem = 0;
                if (!PeekNamedPipe(pipe_r, nullptr, 0, nullptr, &rem, nullptr) || rem == 0u) break;
                DWORD got = 0;
                if (!ReadFile(pipe_r, buf, sizeof(buf), &got, nullptr) || got == 0u) break;
                if (out_stdout.size() < 65536u) out_stdout.append(buf, got);
            }
            break;
        }
        if (GetTickCount64() >= deadline) {
            timed_out = true;
            TerminateProcess(pi.hProcess, 1u);
            WaitForSingleObject(pi.hProcess, 2000u);
            break;
        }
    }
    CloseHandle(pipe_r);
    if (!timed_out) {
        GetExitCodeProcess(pi.hProcess, &out_exit_code);
    } else {
        out_win32_err = WAIT_TIMEOUT;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return !timed_out;
}

std::wstring updater_mutex_name(const std::filesystem::path& bin_dir) {
    const std::wstring s = bin_dir.wstring();
    std::uint64_t h = 14695981039346656037ULL;
    for (wchar_t ch : s) {
        wchar_t lo = (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
        h ^= static_cast<std::uint64_t>(lo);
        h *= 1099511628211ULL;
    }
    wchar_t buf[64]{};
    std::swprintf(buf, 64, L"Local\\V3PerfUpdater_%016llx", static_cast<unsigned long long>(h));
    return buf;
}

constexpr std::uint32_t kV3mfCapValid = 0x1ffu;  // 0xffu | V3MF_CAP_GFX (1u << 8)
constexpr int kRepairCooldownThreshold = 2;

bool compute_bytes_sha256_impl(const void* data, std::size_t len, char out_hex[65]) noexcept;

bool has_env_var_set(const wchar_t* name) noexcept {
    return GetEnvironmentVariableW(name, nullptr, 0) > 0u;
}

bool is_file_nonzero_no_reparse(const std::filesystem::path& path) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return false;
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        return false;
    }
    ULARGE_INTEGER sz{};
    sz.LowPart = info.nFileSizeLow;
    sz.HighPart = info.nFileSizeHigh;
    return sz.QuadPart > 0u;
}

bool path_exists_or_inaccessible(const std::filesystem::path& path) noexcept {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    const DWORD err = GetLastError();
    return err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND;
}

bool is_valid_game_version_str(std::string_view ver, std::vector<std::uint32_t>& out_parts) {
    out_parts.clear();
    if (ver.empty() || ver.size() > 32u) return false;
    std::size_t pos = 0;
    while (pos < ver.size()) {
        if (out_parts.size() >= 4u) return false;
        if (ver[pos] < '0' || ver[pos] > '9') return false;
        std::uint64_t val = 0;
        while (pos < ver.size() && ver[pos] >= '0' && ver[pos] <= '9') {
            val = val * 10u + static_cast<std::uint64_t>(ver[pos++] - '0');
            if (val > UINT32_MAX) return false;
        }
        out_parts.push_back(static_cast<std::uint32_t>(val));
        if (pos < ver.size()) {
            if (ver[pos] != '.' || pos + 1u >= ver.size()) return false;
            ++pos;
        }
    }
    return !out_parts.empty();
}

int compare_ver_parts(const std::vector<std::uint32_t>& a,
                      const std::vector<std::uint32_t>& b) noexcept {
    const std::size_t n = std::max(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t va = (i < a.size()) ? a[i] : 0u;
        const std::uint32_t vb = (i < b.size()) ? b[i] : 0u;
        if (va != vb) return (va > vb) ? 1 : -1;
    }
    return 0;
}

struct ParsedAssetCandidate {
    std::string root;
    std::string name;
    std::string url;
    std::string game_ver_str;
    std::vector<std::uint32_t> game_ver_parts;
    bool has_game_ver = false;
    bool is_runtime = false;
};

bool try_parse_release_asset_name(std::string_view asset_name,
                                  std::string_view tag_name,
                                  ParsedAssetCandidate& out) {
    out = {};
    if (tag_name.empty()) return false;
    if (!asset_name.ends_with(".zip")) return false;
    std::string_view stem = asset_name.substr(0, asset_name.size() - 4u);
    if (stem.ends_with("-runtime")) {
        out.is_runtime = true;
        stem.remove_suffix(8u);
    }
    const std::string p_v3mf = "V3ModFramework-" + std::string(tag_name) + "-win64";
    const std::string p_v3p = "V3Performance-" + std::string(tag_name) + "-win64";
    std::string_view tail;
    if (stem.starts_with(p_v3mf)) {
        out.root = kFrameworkInstallRoot;
        tail = stem.substr(p_v3mf.size());
    } else if (stem.starts_with(p_v3p)) {
        out.root = kCurrentInstallRoot;
        tail = stem.substr(p_v3p.size());
    } else {
        return false;
    }
    if (tail.empty()) {
        out.has_game_ver = false;
        out.name = std::string(asset_name);
        return true;
    }
    if (!tail.starts_with("-v3-")) return false;
    const std::string_view gv = tail.substr(4u);
    if (!is_valid_game_version_str(gv, out.game_ver_parts)) return false;
    out.has_game_ver = true;
    out.game_ver_str = std::string(gv);
    out.name = std::string(asset_name);
    return true;
}

bool remove_tree_keeping_files(const std::filesystem::path& dir,
                               const std::filesystem::path& keep_a,
                               const std::filesystem::path& keep_b,
                               DWORD& out_win32_err) {
    if (!is_regular_dir_no_reparse(dir)) {
        out_win32_err = ERROR_ACCESS_DENIED;
        return false;
    }
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir / L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        bool ok = true;
        do {
            if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) {
                continue;
            }
            const std::filesystem::path child = dir / fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
                out_win32_err = ERROR_ACCESS_DENIED;
                ok = false;
                break;
            }
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
                if (!remove_tree_keeping_files(child, keep_a, keep_b, out_win32_err)) {
                    ok = false;
                    break;
                }
                RemoveDirectoryW(child.c_str());
            } else {
                if ((!keep_a.empty() && _wcsicmp(child.c_str(), keep_a.c_str()) == 0) ||
                    (!keep_b.empty() && _wcsicmp(child.c_str(), keep_b.c_str()) == 0)) {
                    continue;
                }
                if (!DeleteFileW(child.c_str())) {
                    out_win32_err = GetLastError();
                    ok = false;
                    break;
                }
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        if (!ok) return false;
    }
    return true;
}

bool is_known_bundled_v3mf_top_file(std::string_view name_lower) noexcept {
    static constexpr const char* kExactFiles[] = {
        "v3mf.log", "v3mf.prev.log", "framework.ini", "plugins.last.tsv",
        ".crash_guard", "updater.log",
    };
    for (const char* k : kExactFiles) {
        if (name_lower == k) return true;
    }
    return name_lower.ends_with(".bak") || name_lower.ends_with(".conflict");
}

bool is_known_bundled_v3mf_top_dir(std::string_view name_lower) noexcept {
    static constexpr const char* kExactDirs[] = {
        "trust", "plugins", "logs", "generated",
    };
    for (const char* k : kExactDirs) {
        if (name_lower == k) return true;
    }
    return false;
}

bool ini_has_valid_section_header(std::string_view text) noexcept {
    if (text.find('\0') != std::string_view::npos) return false;
    if (text.size() >= 3u &&
        static_cast<unsigned char>(text[0]) == 0xefu &&
        static_cast<unsigned char>(text[1]) == 0xbbu &&
        static_cast<unsigned char>(text[2]) == 0xbfu) {
        text.remove_prefix(3u);
    }
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? text.substr(pos)
                                    : text.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1u;
        line = trim_ascii(line);
        if (line.size() >= 3u && line.front() == '[' && line.back() == ']') {
            const std::string_view sec = trim_ascii(line.substr(1u, line.size() - 2u));
            if (sec.empty()) continue;
            bool ok = true;
            for (unsigned char c : sec) {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) {
                    ok = false;
                    break;
                }
            }
            if (ok) return true;
        }
    }
    return false;
}

bool trust_dir_has_v3mf1_grant(const std::filesystem::path& trust_dir) {
    if (!is_regular_dir_no_reparse(trust_dir)) return false;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((trust_dir / L"*.allow").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
            continue;
        }
        std::vector<unsigned char> data;
        if (read_file_bytes(trust_dir / fd.cFileName, 512u, data) && data.size() >= 6u &&
            std::memcmp(data.data(), "V3MF1\t", 6u) == 0) {
            found = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

bool is_pure_data_bundled_v3mf_dir(const std::filesystem::path& bin_dir,
                                   const std::filesystem::path& target_dir,
                                   const std::filesystem::path& staging_dir,
                                   const std::filesystem::path& backup_dir) {
    if (!is_regular_dir_no_reparse(target_dir)) return false;
    if (path_exists_or_inaccessible(target_dir / L"install_receipt.json")) return false;
    if (path_exists_or_inaccessible(bin_dir / L"v3mod_framework.dll")) return false;

    std::size_t top_count = 0;
    bool has_positive_marker = false;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((target_dir / L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        bool ok = true;
        do {
            if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) {
                continue;
            }
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
                ok = false;
                break;
            }
            ++top_count;
            const std::string low = to_lower_ascii(wide_to_utf8(fd.cFileName));
            if (low == "play.exe" || low == "v3taskqueue.dll" || low == "v3modframework.dll") {
                ok = false;
                break;
            }
            const bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
            if (is_dir ? !is_known_bundled_v3mf_top_dir(low)
                       : !is_known_bundled_v3mf_top_file(low)) {
                ok = false;
                break;
            }
            const std::filesystem::path child = target_dir / fd.cFileName;
            if (!is_dir) {
                if (low == "plugins.last.tsv" || low == ".crash_guard") {
                    has_positive_marker = true;
                } else if (low == "v3mf.log" || low == "v3mf.prev.log") {
                    HANDLE lf = CreateFileW(child.c_str(), GENERIC_READ,
                                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (lf != INVALID_HANDLE_VALUE) {
                        char head[512]{};
                        DWORD got = 0;
                        if (ReadFile(lf, head, sizeof(head), &got, nullptr) && got > 0u) {
                            if (std::string_view(head, got).find("V3ModFramework ") != std::string_view::npos) {
                                has_positive_marker = true;
                            }
                        }
                        CloseHandle(lf);
                    }
                } else if (low == "framework.ini") {
                    std::vector<unsigned char> ini_raw;
                    if (read_file_bytes(child, 65536u, ini_raw) &&
                        ini_has_valid_section_header(
                            std::string_view(reinterpret_cast<const char*>(ini_raw.data()), ini_raw.size()))) {
                        has_positive_marker = true;
                    }
                }
            } else if (low == "trust") {
                if (trust_dir_has_v3mf1_grant(child)) {
                    has_positive_marker = true;
                }
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        if (!ok) return false;
    }

    std::vector<std::filesystem::path> all_files;
    if (!scan_regular_tree_files(target_dir, {}, staging_dir, backup_dir, all_files)) {
        return false;
    }
    return top_count == 0u || has_positive_marker;
}

bool verify_legacy_receipt_at(const std::filesystem::path& bin_dir,
                              const std::filesystem::path& target_dir,
                              ChainConfigStatus src_chain_st,
                              std::string_view source_chain_target,
                              LegacyReceipt& out_receipt,
                              std::string& out_partner,
                              std::string& out_error,
                              bool allow_modified_source_chain = false) {
    out_receipt = {};
    out_partner.clear();
    const std::filesystem::path receipt_path = target_dir / L"install_receipt.json";
    if (!is_regular_file_no_reparse(receipt_path)) {
        out_error = "unidentified_target_root";
        return false;
    }
    std::vector<unsigned char> receipt_bytes;
    if (!read_file_bytes(receipt_path, 65536u, receipt_bytes) ||
        !parse_legacy_receipt_json(
            std::string_view(reinterpret_cast<const char*>(receipt_bytes.data()), receipt_bytes.size()),
            out_receipt)) {
        out_error = "unidentified_target_root";
        return false;
    }
    if (out_receipt.schema_version != 1 ||
        (out_receipt.mode != "chain" && out_receipt.mode != "standalone") ||
        !is_hex64(out_receipt.installed_dll_sha256)) {
        out_error = "unidentified_target_root";
        return false;
    }
    const std::string expected_entry =
        (out_receipt.mode == "chain") ? "v3mod_framework.dll" : "version.dll";
    if (out_receipt.installed_dll_name != expected_entry) {
        out_error = "unidentified_target_root";
        return false;
    }
    const std::filesystem::path entry_path = bin_dir / utf8_to_wide(expected_entry);
    char actual_entry_sha[65]{};
    if (!is_regular_file_no_reparse(entry_path) ||
        !compute_file_sha256(entry_path, actual_entry_sha) ||
        to_lower_ascii(out_receipt.installed_dll_sha256) != actual_entry_sha) {
        out_error = "legacy_entry_sha256_mismatch";
        return false;
    }
    if (!allow_modified_source_chain && out_receipt.mode == "chain" &&
        src_chain_st == ChainConfigStatus::Valid &&
        !ascii_ieq(source_chain_target, "v3mod_framework.dll")) {
        out_error = "legacy_chain_modified";
        return false;
    }
    out_partner = !out_receipt.chained_next_dll.empty()
                      ? out_receipt.chained_next_dll
                      : out_receipt.previous_chain_dll_txt;
    if (out_receipt.backed_up_version_orig &&
        (out_partner.empty() || out_partner != out_receipt.backup_version_orig_name)) {
        out_error = "unverified_legacy_backup";
        return false;
    }
    if (!out_partner.empty()) {
        if (!is_safe_chain_partner_name(out_partner) ||
            !is_regular_file_no_reparse(bin_dir / utf8_to_wide(out_partner))) {
            out_error = "invalid_legacy_partner";
            return false;
        }
    }
    return true;
}

bool is_official_plugin_rel_lower(const std::string& rel_lower) noexcept {
    if (!rel_lower.starts_with("plugins/")) return false;
    const std::size_t slash = rel_lower.find('/', 8u);
    const std::string_view pid =
        (slash == std::string_view::npos) ? std::string_view(rel_lower).substr(8u)
                                          : std::string_view(rel_lower).substr(8u, slash - 8u);
    for (const char* id : kOfficialPluginIds) {
        if (pid == id) return true;
    }
    return false;
}

bool choose_conflict_copy_path_impl(const std::filesystem::path& target_file,
                                    const char src_sha[65],
                                    std::filesystem::path& out_path) {
    const std::string base_name = wide_to_utf8(target_file.filename().wstring());
    const std::filesystem::path parent = target_file.parent_path();
    const std::size_t lengths[] = {8u, 16u, 32u, 64u};
    for (std::size_t len : lengths) {
        const std::filesystem::path cand =
            parent / utf8_to_wide(base_name + ".legacy_v3mf." + std::string(src_sha, len) + ".conflict");
        const DWORD attr = GetFileAttributesW(cand.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            out_path = cand;
            return true;
        }
        if ((attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0u) {
            char existing_sha[65]{};
            if (compute_file_sha256(cand, existing_sha) && std::strcmp(existing_sha, src_sha) == 0) {
                out_path = cand;
                return true;
            }
        }
    }
    for (unsigned idx = 1u; idx <= 1000u; ++idx) {
        const std::filesystem::path cand =
            parent / utf8_to_wide(base_name + ".legacy_v3mf." + std::string(src_sha, 8u) +
                                  "." + std::to_string(idx) + ".conflict");
        if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) {
            out_path = cand;
            return true;
        }
    }
    return false;
}

struct ParsedTrustGrant {
    std::string path_key;
    std::string source;
    std::string id;
    std::string sha;
    std::string build;
    std::uint32_t requested = 0;
    std::uint32_t granted = 0;
};

bool parse_hex_caps(std::string_view s, std::uint32_t& out) noexcept {
    if (s.size() < 2u || s.size() > 3u) return false;
    if (s.size() == 3u && s[0] != '1') return false;
    std::uint32_t v = 0;
    for (char c : s) {
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(c - 'a' + 10);
        else return false;
    }
    out = v;
    return true;
}

bool parse_canonical_trust_grant(std::string_view text, ParsedTrustGrant& out) {
    out = {};
    if (text.size() < 16u || text.size() >= 512u) return false;
    if (text.find('\0') != std::string_view::npos || text.back() != '\n') return false;
    const std::string_view body = text.substr(0, text.size() - 1u);
    std::vector<std::string_view> fields;
    std::size_t pos = 0;
    for (;;) {
        const std::size_t tab = body.find('\t', pos);
        if (tab == std::string_view::npos) {
            fields.push_back(body.substr(pos));
            break;
        }
        fields.push_back(body.substr(pos, tab - pos));
        pos = tab + 1u;
    }
    if (fields.size() != 8u || fields[0] != "V3MF1") return false;
    if (!is_hex64(fields[1]) || to_lower_ascii(fields[1]) != fields[1]) return false;
    if (fields[2] != "primary" && fields[2] != "legacy" &&
        fields[2] != "mod" && fields[2] != "override") return false;
    if (fields[3].empty() || fields[3].find('\r') != std::string_view::npos) return false;
    if (!is_hex64(fields[4]) || to_lower_ascii(fields[4]) != fields[4]) return false;
    if (fields[5].empty() || fields[5] == "00000000-00000000" || fields[5] == "00000000-0") {
        return false;
    }
    std::uint32_t req = 0, granted = 0;
    if (!parse_hex_caps(fields[6], req) || !parse_hex_caps(fields[7], granted)) return false;
    if ((req & ~kV3mfCapValid) != 0u || (granted & ~req) != 0u) return false;

    char canonical[512]{};
    const int n = std::snprintf(
        canonical, sizeof(canonical), "V3MF1\t%.*s\t%.*s\t%.*s\t%.*s\t%.*s\t%02x\t%02x\n",
        static_cast<int>(fields[1].size()), fields[1].data(),
        static_cast<int>(fields[2].size()), fields[2].data(),
        static_cast<int>(fields[3].size()), fields[3].data(),
        static_cast<int>(fields[4].size()), fields[4].data(),
        static_cast<int>(fields[5].size()), fields[5].data(),
        static_cast<unsigned>(req), static_cast<unsigned>(granted));
    if (n <= 0 || static_cast<std::size_t>(n) != text.size() ||
        std::memcmp(canonical, text.data(), text.size()) != 0) {
        return false;
    }
    out.path_key = std::string(fields[1]);
    out.source = std::string(fields[2]);
    out.id = std::string(fields[3]);
    out.sha = std::string(fields[4]);
    out.build = std::string(fields[5]);
    out.requested = req;
    out.granted = granted;
    return true;
}

bool compute_trust_guard_hash(std::string_view path_key, std::string_view sha, char out_hex[65]) noexcept {
    if (path_key.size() != 64u || sha.size() != 64u) return false;
    char pair[130]{};
    std::memcpy(pair, path_key.data(), 64u);
    pair[64] = '-';
    std::memcpy(pair + 65u, sha.data(), 64u);
    return compute_bytes_sha256_impl(pair, 129u, out_hex);
}

bool is_guard_quarantined(const std::filesystem::path& trust_dir,
                          std::string_view path_key,
                          std::string_view sha) noexcept {
    char guard_hex[65]{};
    if (!compute_trust_guard_hash(path_key, sha, guard_hex)) return true;
    const std::wstring wguard = utf8_to_wide(guard_hex);
    return path_exists_or_inaccessible(trust_dir / (wguard + L".fault")) ||
           path_exists_or_inaccessible(trust_dir / (wguard + L".pending"));
}

bool is_quarantine_marker_name(std::string_view name_lower) noexcept {
    if (name_lower.ends_with(".fault") && name_lower.size() == 70u) {
        return is_hex64(name_lower.substr(0u, 64u));
    }
    if (name_lower.ends_with(".pending") && name_lower.size() == 72u) {
        return is_hex64(name_lower.substr(0u, 64u));
    }
    return false;
}

std::filesystem::path choose_unique_backup_dir(const std::filesystem::path& parent,
                                               const wchar_t* base_name) {
    const std::filesystem::path exact = parent / base_name;
    if (!path_exists_or_inaccessible(exact)) return exact;
    for (unsigned idx = 1u; idx <= 1000u; ++idx) {
        const std::filesystem::path cand =
            parent / (std::wstring(base_name) + L"." + std::to_wstring(idx));
        if (!path_exists_or_inaccessible(cand)) return cand;
    }
    return {};
}

bool copy_quarantine_markers(const std::filesystem::path& src_trust,
                             const std::filesystem::path& dst_trust,
                             std::vector<std::filesystem::path>& created_files,
                             DWORD& out_win32_err) {
    if (!is_regular_dir_no_reparse(src_trust)) return true;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((src_trust / L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    bool ok = true;
    do {
        if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
            continue;
        }
        const std::string low = to_lower_ascii(wide_to_utf8(fd.cFileName));
        if (!is_quarantine_marker_name(low)) continue;
        const std::filesystem::path src = src_trust / fd.cFileName;
        const std::filesystem::path dst = dst_trust / fd.cFileName;
        if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        std::error_code ec;
        std::filesystem::create_directories(dst_trust, ec);
        if (!CopyFileW(src.c_str(), dst.c_str(), TRUE)) {
            const DWORD err = GetLastError();
            if (err != ERROR_FILE_EXISTS) {
                out_win32_err = err;
                ok = false;
                break;
            }
        } else {
            created_files.push_back(dst);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

bool plugin_id_matches_migrated_dll(const std::filesystem::path& dll_path,
                                    const std::string& grant_id) {
    const std::filesystem::path manifest = dll_path.parent_path() / L"plugin.json";
    if (is_regular_file_no_reparse(manifest)) {
        std::vector<unsigned char> raw;
        if (read_file_bytes(manifest, 65536u, raw)) {
            const std::string_view json(reinterpret_cast<const char*>(raw.data()), raw.size());
            std::size_t p = 0;
            skip_ws(json, p);
            if (p < json.size() && json[p] == '{') {
                ++p;
                skip_ws(json, p);
                while (p < json.size() && json[p] != '}') {
                    std::string key;
                    if (!parse_json_string(json, p, key)) break;
                    skip_ws(json, p);
                    if (p >= json.size() || json[p] != ':') break;
                    ++p;
                    if (key == "id") {
                        std::string manifest_id;
                        if (parse_json_string(json, p, manifest_id)) {
                            return manifest_id == grant_id;
                        }
                        return false;
                    }
                    if (!skip_json_value(json, p, 1u)) break;
                    skip_ws(json, p);
                    if (p < json.size() && json[p] == ',') { ++p; continue; }
                    break;
                }
            }
        }
        return false;
    }
    return wide_to_utf8(dll_path.stem().wstring()) == grant_id;
}

struct MigratedPluginInfo {
    std::filesystem::path new_dll_path;
    std::string new_rel_utf8;
    std::string actual_sha256;
};

void renew_trust_grants_for_migrated_plugins(
    const std::filesystem::path& old_trust_dir,
    const std::filesystem::path& new_trust_dir,
    const std::vector<std::filesystem::path>& quarantine_dirs,
    const std::filesystem::path& grant_backup_dir,
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>>& backed_up_grants,
    const std::map<std::string, MigratedPluginInfo>& migrated_by_old_key,
    std::vector<std::filesystem::path>& created_files,
    std::vector<std::string>& reapproval_required,
    std::size_t& out_renewed) {
    if (!is_regular_dir_no_reparse(old_trust_dir)) return;
    auto is_quarantined_anywhere = [&](std::string_view key, std::string_view sha) -> bool {
        if (is_guard_quarantined(old_trust_dir, key, sha) ||
            is_guard_quarantined(new_trust_dir, key, sha)) {
            return true;
        }
        for (const auto& qdir : quarantine_dirs) {
            if (is_guard_quarantined(qdir, key, sha)) return true;
        }
        return false;
    };
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((old_trust_dir / L"*.allow").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
            continue;
        }
        const std::filesystem::path grant_path = old_trust_dir / fd.cFileName;
        std::vector<unsigned char> raw;
        if (!read_file_bytes(grant_path, 511u, raw)) continue;
        const std::string_view text(reinterpret_cast<const char*>(raw.data()), raw.size());
        ParsedTrustGrant g{};
        if (!parse_canonical_trust_grant(text, g)) continue;
        const std::string expected_fname = g.path_key + ".allow";
        if (!ascii_ieq(wide_to_utf8(fd.cFileName), expected_fname)) continue;
        if (is_quarantined_anywhere(g.path_key, g.sha)) continue;

        if (g.source == "mod" || g.source == "override") {
            const std::filesystem::path dst = new_trust_dir / utf8_to_wide(expected_fname);
            const bool existed = (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES);
            if (!existed) {
                DWORD werr = 0;
                if (write_file_bytes(dst, raw.data(), raw.size(), werr)) {
                    created_files.push_back(dst);
                    ++out_renewed;
                }
            }
            continue;
        }

        auto it = migrated_by_old_key.find(g.path_key);
        if (it == migrated_by_old_key.end()) continue;
        const MigratedPluginInfo& mp = it->second;
        if (mp.actual_sha256 != g.sha) continue;
        if (!plugin_id_matches_migrated_dll(mp.new_dll_path, g.id)) continue;

        char new_key[65]{};
        if (!compute_v3mf_path_key(mp.new_dll_path, new_key)) continue;
        if (is_quarantined_anywhere(new_key, g.sha)) continue;

        char renewed_buf[512]{};
        const int n = std::snprintf(
            renewed_buf, sizeof(renewed_buf),
            "V3MF1\t%s\tprimary\t%s\t%s\t%s\t%02x\t%02x\n",
            new_key, g.id.c_str(), g.sha.c_str(), g.build.c_str(),
            static_cast<unsigned>(g.requested), static_cast<unsigned>(g.granted));
        if (n <= 0 || static_cast<std::size_t>(n) >= sizeof(renewed_buf)) continue;

        const std::string dst_name = std::string(new_key) + ".allow";
        const std::filesystem::path dst = new_trust_dir / utf8_to_wide(dst_name);
        const bool existed = (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES);
        const bool created_this_run =
            std::find(created_files.begin(), created_files.end(), dst) != created_files.end();
        if (existed && !created_this_run && !grant_backup_dir.empty()) {
            const std::filesystem::path b = grant_backup_dir / utf8_to_wide(dst_name);
            std::error_code bec;
            std::filesystem::create_directories(grant_backup_dir, bec);
            if (!CopyFileW(dst.c_str(), b.c_str(), FALSE)) continue;
            backed_up_grants.emplace_back(b, dst);
        }
        DWORD werr = 0;
        if (write_file_bytes(dst, reinterpret_cast<const unsigned char*>(renewed_buf),
                             static_cast<std::size_t>(n), werr)) {
            if (!existed) created_files.push_back(dst);
            reapproval_required.erase(
                std::remove(reapproval_required.begin(), reapproval_required.end(), mp.new_rel_utf8),
                reapproval_required.end());
            ++out_renewed;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void show_deferred_steam_switch_dialog() noexcept {
    if (has_env_var_set(L"V3PERF_NO_DIALOG") || has_env_var_set(L"V3PERF_TEST_TRACE")) return;
    const bool is_zh = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE);
    const wchar_t* msg = is_zh
        ? L"升级已完成！\n\n由于 Steam 正在运行，暂时保留了旧目录 V3Performance\\Play.exe 作为启动转发入口。\n"
          L"游戏可正常启动；下次完全退出 Steam 后再运行 Play.exe，将自动完成 Steam 启动项切换并清理旧入口。"
        : L"Update completed!\n\nBecause Steam is currently running, a thin forwarder was kept at "
          L"V3Performance\\Play.exe.\nYou can continue playing normally; on your next launch after "
          L"exiting Steam completely, Steam launch options will finish switching automatically.";
    MessageBoxW(nullptr, msg, L"V3 Performance", MB_OK | MB_ICONINFORMATION);
}

bool read_repair_cooldown(const std::filesystem::path& play_dir,
                          std::string& out_tag,
                          int& out_fails) noexcept {
    out_tag.clear();
    out_fails = 0;
    std::vector<unsigned char> raw;
    if (!read_file_bytes(play_dir / L".repair_cooldown.txt", 256u, raw)) return false;
    const std::string_view text(reinterpret_cast<const char*>(raw.data()), raw.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view line = trim_ascii(
            (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos));
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1u;
        if (line.starts_with("tag=")) {
            out_tag.assign(line.substr(4u));
        } else if (line.starts_with("fails=")) {
            std::int64_t f = 0;
            std::size_t p = 6u;
            if (parse_json_int(line, p, f) && f > 0 && f < 1000) out_fails = static_cast<int>(f);
        }
    }
    return !out_tag.empty();
}

void write_repair_cooldown(const std::filesystem::path& play_dir,
                           std::string_view tag,
                           int fails) noexcept {
    try {
        const std::string body = "tag=" + std::string(tag) + "\nfails=" + std::to_string(fails) + "\n";
        DWORD werr = 0;
        write_file_bytes(play_dir / L".repair_cooldown.txt",
                         reinterpret_cast<const unsigned char*>(body.data()), body.size(), werr);
    } catch (...) {}
}

}  // namespace

// ---------------------------------------------------------------------------
// Public pure helpers.
// ---------------------------------------------------------------------------

bool parse_semver(std::string_view text, SemVer& out) noexcept {
    out = {};
    text = trim_ascii(text);
    if (text.empty()) return false;
    if (text.front() == 'v' || text.front() == 'V') text.remove_prefix(1);
    std::uint32_t parts[3]{};
    std::size_t pos = 0;
    for (int i = 0; i < 3; ++i) {
        if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return false;
        std::uint64_t v = 0;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
            v = v * 10u + static_cast<std::uint64_t>(text[pos++] - '0');
            if (v > UINT32_MAX) return false;
        }
        parts[i] = static_cast<std::uint32_t>(v);
        if (i < 2) {
            if (pos >= text.size() || text[pos] != '.') return false;
            ++pos;
        }
    }
    if (pos != text.size()) return false;
    out = SemVer{parts[0], parts[1], parts[2]};
    return true;
}

bool is_newer_version(std::string_view remote_tag, std::string_view current_tag) noexcept {
    SemVer r{}, c{};
    if (!parse_semver(remote_tag, r) || !parse_semver(current_tag, c)) return false;
    if (r.major != c.major) return r.major > c.major;
    if (r.minor != c.minor) return r.minor > c.minor;
    return r.patch > c.patch;
}

bool parse_update_config_enabled(std::string_view text) noexcept {
    bool enabled = true;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? text.substr(pos)
                                    : text.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xefu &&
            static_cast<unsigned char>(line[1]) == 0xbbu &&
            static_cast<unsigned char>(line[2]) == 0xbfu) {
            line.remove_prefix(3);
        }
        const std::size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);
        line = trim_ascii(line);
        if (line.empty()) continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = trim_ascii(line.substr(0, eq));
        const std::string_view val = trim_ascii(line.substr(eq + 1));
        if (!ascii_ieq(key, "auto_update")) continue;
        if (ascii_ieq(val, "off") || val == "0" || ascii_ieq(val, "false") || ascii_ieq(val, "no")) {
            enabled = false;
        } else if (ascii_ieq(val, "on") || val == "1" || ascii_ieq(val, "true") || ascii_ieq(val, "yes")) {
            enabled = true;
        }
    }
    return enabled;
}

bool env_disables_update(const wchar_t* value) noexcept {
    if (!value || !*value) return false;
    return _wcsicmp(value, L"1") == 0 || _wcsicmp(value, L"true") == 0 ||
           _wcsicmp(value, L"on") == 0 || _wcsicmp(value, L"yes") == 0;
}

bool is_auto_update_enabled(const std::filesystem::path& play_dir, bool cli_no_update) noexcept {
    if (cli_no_update) return false;
    wchar_t env[16]{};
    const DWORD n = GetEnvironmentVariableW(L"V3PERF_NO_UPDATE", env, 16);
    if (n > 0 && n < 16 && env_disables_update(env)) return false;
    std::vector<unsigned char> cfg;
    if (read_file_bytes(play_dir / L"update_config.txt", 16384u, cfg)) {
        return parse_update_config_enabled(
            std::string_view(reinterpret_cast<const char*>(cfg.data()), cfg.size()));
    }
    return true;
}

bool is_allowed_api_url(std::string_view url) noexcept {
    std::string_view host, path;
    if (!parse_url_host(url, host, path)) return false;
    return ascii_ieq(host, "api.github.com") &&
           path.starts_with("/repos/NoFires/victoria3-performance-improvement/releases/") &&
           path.find("/../") == std::string_view::npos && !path.ends_with("/..");
}

bool is_allowed_download_url(std::string_view url) noexcept {
    std::string_view host, path;
    if (!parse_url_host(url, host, path)) return false;
    if (ascii_ieq(host, "github.com")) {
        return path.starts_with("/NoFires/victoria3-performance-improvement/") &&
               path.find("/../") == std::string_view::npos && !path.ends_with("/..");
    }
    return ascii_ieq(host, "objects.githubusercontent.com") ||
           ascii_ieq(host, "release-assets.githubusercontent.com");
}

bool parse_https_url(std::string_view url, ParsedUrl& out) {
    std::string_view host, path;
    if (!parse_url_host(url, host, path)) return false;
    out.host = utf8_to_wide(host);
    out.path_and_query = utf8_to_wide(path);
    return !out.host.empty() && !out.path_and_query.empty();
}

WrapArgs parse_wrap_args(std::wstring_view raw_args) {
    WrapArgs out{};
    const std::size_t len = raw_args.size();
    std::size_t i = 0;
    while (i < len) {
        while (i < len && (raw_args[i] == L' ' || raw_args[i] == L'\t')) ++i;
        if (i >= len) break;
        bool had_quotes = false;
        const std::size_t end = scan_cmdline_token(raw_args, i, had_quotes);
        const std::wstring_view tok = raw_args.substr(i, end - i);
        i = end;

        if (!had_quotes) {
            if (wieq(tok, L"--no-update") || wieq(tok, L"-no-update")) {
                out.no_update = true;
                continue;
            }
            if (wieq(tok, L"--steam-wrap") || wieq(tok, L"-steam-wrap")) {
                out.has_wrap = true;
                continue;
            }
            if (out.has_wrap && tok == L"--") {
                while (i < len && (raw_args[i] == L' ' || raw_args[i] == L'\t')) ++i;
                if (i >= len) break;
                bool target_quotes = false;
                const std::size_t t_end = scan_cmdline_token(raw_args, i, target_quotes);
                out.target_exe = unquote_cmdline_token(raw_args.substr(i, t_end - i));
                i = t_end;
                while (i < len && (raw_args[i] == L' ' || raw_args[i] == L'\t')) ++i;
                if (i < len) out.target_args.assign(raw_args.substr(i));
                return out;
            }
        }
        if (!out.remaining_args.empty()) out.remaining_args.push_back(L' ');
        out.remaining_args.append(tok);
    }
    return out;
}

bool parse_proxy_env_value(std::string_view raw, ProxySpec& out) {
    out = {};
    std::string_view s = trim_ascii(raw);
    if (s.empty() || has_control_or_space(s) || s.find(';') != std::string_view::npos) return false;
    const std::size_t scheme = s.find("://");
    if (scheme != std::string_view::npos) {
        const std::string_view sc = s.substr(0, scheme);
        if (!ascii_ieq(sc, "http") && !ascii_ieq(sc, "https")) return false;
        s.remove_prefix(scheme + 3);
    }
    // Strip trailing path if present.
    const std::size_t slash = s.find('/');
    if (slash != std::string_view::npos) s = s.substr(0, slash);
    // Strip user:pass@ credentials before storing/logging.
    const std::size_t at = s.rfind('@');
    if (at != std::string_view::npos) s.remove_prefix(at + 1);
    if (s.empty()) return false;
    out.direct = false;
    out.server = utf8_to_wide(s);
    out.safe_label = "named_proxy";
    return !out.server.empty();
}

bool parse_release_metadata(std::string_view json,
                            std::string_view game_version,
                            ReleaseMetadata& out,
                            std::string_view current_root) {
    out = {};
    if (!is_valid_install_root(current_root)) return false;
    std::size_t p = 0;
    skip_ws(json, p);
    if (p >= json.size() || json[p] != '{') return false;
    ++p;
    skip_ws(json, p);
    std::vector<ReleaseAsset> assets;
    if (p < json.size() && json[p] == '}') { ++p; return false; }
    for (;;) {
        std::string key;
        if (!parse_json_string(json, p, key)) return false;
        skip_ws(json, p);
        if (p >= json.size() || json[p] != ':') return false;
        ++p;
        if (key == "tag_name") {
            if (!parse_json_string(json, p, out.tag_name)) return false;
        } else if (key == "assets") {
            skip_ws(json, p);
            if (p >= json.size() || json[p] != '[') return false;
            ++p;
            skip_ws(json, p);
            if (p < json.size() && json[p] == ']') {
                ++p;
            } else {
                for (;;) {
                    ReleaseAsset a{};
                    if (!parse_asset_object(json, p, a)) return false;
                    assets.push_back(std::move(a));
                    skip_ws(json, p);
                    if (p >= json.size()) return false;
                    if (json[p] == ']') { ++p; break; }
                    if (json[p] != ',') return false;
                    ++p;
                }
            }
        } else if (!skip_json_value(json, p, 1u)) {
            return false;
        }
        skip_ws(json, p);
        if (p >= json.size()) return false;
        if (json[p] == '}') { ++p; break; }
        if (json[p] != ',') return false;
        ++p;
    }
    if (out.tag_name.empty()) return false;

    std::vector<ParsedAssetCandidate> v3p_cands;
    std::vector<ParsedAssetCandidate> v3mf_cands;
    for (const auto& a : assets) {
        if (a.name == "SHA256SUMS.txt") {
            out.sums_url = a.download_url;
            continue;
        }
        ParsedAssetCandidate cand{};
        if (!try_parse_release_asset_name(a.name, out.tag_name, cand)) continue;
        cand.url = a.download_url;
        auto& list = (cand.root == kFrameworkInstallRoot) ? v3mf_cands : v3p_cands;
        for (const auto& prev : list) {
            const bool same_ver =
                (prev.has_game_ver == cand.has_game_ver) &&
                (!cand.has_game_ver || compare_ver_parts(prev.game_ver_parts, cand.game_ver_parts) == 0);
            if (prev.is_runtime == cand.is_runtime && same_ver) {
                return false;
            }
        }
        list.push_back(std::move(cand));
    }

    // Cross-root coexistence strictly prefers V3ModFramework-*.
    const auto& chosen_list = !v3mf_cands.empty() ? v3mf_cands : v3p_cands;
    if (chosen_list.empty()) return false;

    auto rank_candidate = [&](const ParsedAssetCandidate& c) -> int {
        if (c.has_game_ver && c.game_ver_str == game_version) return 0;
        if (!c.has_game_ver) return 1;
        return 2;
    };
    const ParsedAssetCandidate* best = &chosen_list[0];
    for (std::size_t i = 1; i < chosen_list.size(); ++i) {
        const ParsedAssetCandidate& cur = chosen_list[i];
        const int rc = rank_candidate(cur);
        const int rb = rank_candidate(*best);
        if (rc != rb) {
            if (rc < rb) best = &cur;
            continue;
        }
        if (rc == 2) {
            const int vc = compare_ver_parts(cur.game_ver_parts, best->game_ver_parts);
            if (vc != 0) {
                if (vc > 0) best = &cur;
                continue;
            }
        }
        if (cur.is_runtime != best->is_runtime && !cur.is_runtime) {
            best = &cur;
        }
    }

    out.zip_name = best->name;
    out.zip_url = best->url;
    out.install_root = best->root;
    out.cross_root_upgrade = (!out.install_root.empty() && out.install_root != current_root);
    return !out.zip_url.empty() && !out.sums_url.empty() && !out.install_root.empty() &&
           is_allowed_download_url(out.zip_url) && is_allowed_download_url(out.sums_url);
}

bool parse_sha256sums(std::string_view text,
                      std::string_view target_name,
                      std::string& out_hex64) {
    return parse_sha256sums_impl(text, target_name, out_hex64) == SumsMatch::Matched;
}

namespace {

bool compute_bytes_sha256_impl(const void* data, std::size_t len, char out_hex[65]) noexcept {
    out_hex[0] = '\0';
    BCryptApi bc{};
    if (!bc.load()) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    if (bc.open(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        bc.create(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        unsigned char digest[32]{};
        if (bc.hash_data(hash, static_cast<PUCHAR>(const_cast<void*>(data)),
                         static_cast<ULONG>(len), 0) == 0 &&
            bc.finish(hash, digest, sizeof(digest), 0) == 0) {
            bytes_to_hex_lower(digest, sizeof(digest), out_hex);
            ok = true;
        }
    }
    if (hash) bc.destroy(hash);
    if (alg) bc.close(alg, 0);
    return ok;
}

}  // namespace

bool compute_v3mf_path_key(const std::filesystem::path& dll_path, char out_hex[65]) noexcept {
    out_hex[0] = '\0';
    wchar_t full[1024]{};
    const DWORD n = GetFullPathNameW(dll_path.c_str(), 1024u, full, nullptr);
    if (!n || n >= 1024u) return false;
    for (DWORD i = 0; i < n; ++i) {
        if (full[i] == L'/') full[i] = L'\\';
        if (full[i] >= L'A' && full[i] <= L'Z') full[i] = static_cast<wchar_t>(full[i] + (L'a' - L'A'));
    }
    return compute_bytes_sha256_impl(full, static_cast<std::size_t>(n) * sizeof(wchar_t), out_hex);
}

bool has_missing_required_files(const std::filesystem::path& bin_dir,
                                const std::filesystem::path& play_dir) noexcept {
    try {
        if (!is_file_nonzero_no_reparse(bin_dir / L"version.dll")) return true;
        if (!is_file_nonzero_no_reparse(play_dir / L"V3TaskQueue.dll")) return true;
        if (!is_file_nonzero_no_reparse(play_dir / L"V3ModFramework.dll")) return true;
        for (const char* id : kOfficialPluginIds) {
            const std::wstring wid = utf8_to_wide(id);
            const std::filesystem::path pdir = play_dir / L"plugins" / wid;
            if (!is_file_nonzero_no_reparse(pdir / (wid + L".dll"))) return true;
            if (!is_file_nonzero_no_reparse(pdir / L"plugin.json")) return true;
        }
        for (const char* rel : kSettingsPackRelative) {
            if (!is_file_nonzero_no_reparse(play_dir / utf8_to_wide(rel))) return true;
        }
        return false;
    } catch (...) {
        return true;
    }
}

bool has_retired_legacy_files(const std::filesystem::path& bin_dir,
                              const std::filesystem::path& play_dir) noexcept {
    try {
        const std::wstring leaf = play_dir.filename().wstring();
        if (_wcsicmp(leaf.c_str(), L"V3Performance") != 0) return false;
        (void)bin_dir;
        for (const char* rrel : kRetiredV3PerformanceDlls) {
            const std::string_view sv(rrel);
            const std::size_t slash = sv.find('/');
            const std::string_view base = (slash == std::string_view::npos) ? sv : sv.substr(slash + 1u);
            if (is_regular_file_no_reparse(play_dir / utf8_to_wide(base))) return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}

bool cleanup_retired_legacy_files(const std::filesystem::path& bin_dir,
                                  const std::filesystem::path& play_dir) noexcept {
    try {
        if (has_missing_required_files(bin_dir, play_dir)) return false;
        const std::wstring leaf = play_dir.filename().wstring();
        if (_wcsicmp(leaf.c_str(), L"V3Performance") != 0) return true;
        std::size_t removed = 0;
        bool ok = true;
        for (const char* rrel : kRetiredV3PerformanceDlls) {
            const std::string_view sv(rrel);
            const std::size_t slash = sv.find('/');
            const std::string_view base = (slash == std::string_view::npos) ? sv : sv.substr(slash + 1u);
            const std::filesystem::path target = play_dir / utf8_to_wide(base);
            const DWORD attr = GetFileAttributesW(target.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES) continue;
            if ((attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
                ok = false;
                continue;
            }
            if (DeleteFileW(target.c_str())) {
                ++removed;
            } else {
                ok = false;
            }
        }
        if (removed > 0u) {
            append_updater_log(play_dir, "retired_cleanup",
                               "removed=" + std::to_string(removed));
        }
        return ok;
    } catch (...) {
        return false;
    }
}

bool should_apply_remote_release(std::string_view remote_tag,
                                 std::string_view current_version,
                                 bool incomplete_layout,
                                 bool cross_root_upgrade) noexcept {
    SemVer r{}, c{};
    if (!parse_semver(remote_tag, r) || !parse_semver(current_version, c)) return false;
    if (r.major != c.major) return r.major > c.major;
    if (r.minor != c.minor) return r.minor > c.minor;
    if (r.patch != c.patch) return r.patch > c.patch;
    return incomplete_layout || cross_root_upgrade;
}

bool is_repair_in_cooldown(const std::filesystem::path& play_dir,
                           std::string_view tag) noexcept {
    try {
        std::string rec_tag;
        int fails = 0;
        if (!read_repair_cooldown(play_dir, rec_tag, fails)) return false;
        return rec_tag == tag && fails >= kRepairCooldownThreshold;
    } catch (...) {
        return false;
    }
}

void record_repair_failure(const std::filesystem::path& play_dir,
                           std::string_view tag) noexcept {
    try {
        std::string rec_tag;
        int fails = 0;
        if (read_repair_cooldown(play_dir, rec_tag, fails) && rec_tag == tag) {
            ++fails;
        } else {
            fails = 1;
        }
        write_repair_cooldown(play_dir, tag, fails);
    } catch (...) {}
}

void clear_repair_cooldown(const std::filesystem::path& play_dir) noexcept {
    try {
        DeleteFileW((play_dir / L".repair_cooldown.txt").c_str());
    } catch (...) {}
}

bool compute_file_sha256(const std::filesystem::path& path, char out_hex[65]) noexcept {
    out_hex[0] = '\0';
    BCryptApi bc{};
    if (!bc.load()) return false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    if (bc.open(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        bc.create(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        unsigned char buf[65536];
        bool io_ok = true;
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(f, buf, sizeof(buf), &got, nullptr)) { io_ok = false; break; }
            if (got == 0) break;
            if (bc.hash_data(hash, buf, got, 0) != 0) { io_ok = false; break; }
        }
        unsigned char digest[32]{};
        if (io_ok && bc.finish(hash, digest, sizeof(digest), 0) == 0) {
            bytes_to_hex_lower(digest, sizeof(digest), out_hex);
            ok = true;
        }
    }
    if (hash) bc.destroy(hash);
    if (alg) bc.close(alg, 0);
    CloseHandle(f);
    return ok;
}

bool is_valid_install_root(std::string_view root) noexcept {
    return root == kCurrentInstallRoot || root == kFrameworkInstallRoot;
}

bool is_safe_zip_entry_path(std::string_view raw_path) noexcept {
    if (raw_path.empty() || raw_path.front() == '/' || raw_path.back() == '/') return false;
    for (unsigned char c : raw_path) {
        if (c == 0u || c == '\\' || c == ':' || c < 0x20u) return false;
    }
    std::size_t pos = 0;
    while (pos < raw_path.size()) {
        const std::size_t slash = raw_path.find('/', pos);
        const std::string_view seg = (slash == std::string_view::npos)
                                         ? raw_path.substr(pos)
                                         : raw_path.substr(pos, slash - pos);
        if (seg.empty() || seg == "." || seg == ".." || seg.back() == ' ' || seg.back() == '.') {
            return false;
        }
        if (slash == std::string_view::npos) break;
        pos = slash + 1;
    }
    return true;
}

bool is_allowlisted_member(std::string_view normalized_path,
                           std::string_view install_root) noexcept {
    if (!is_valid_install_root(install_root)) return false;
    if (normalized_path == "version.dll") return true;
    if (normalized_path.size() <= install_root.size() + 1u) return false;
    if (!normalized_path.starts_with(install_root) || normalized_path[install_root.size()] != '/') {
        return false;
    }
    const std::string_view rel = normalized_path.substr(install_root.size() + 1u);
    for (const char* allowed : kRootRelativeMembers) {
        if (rel == allowed) return true;
    }
    return false;
}

bool extract_allowlisted_zip(const std::filesystem::path& zip_path,
                             const std::filesystem::path& staging_dir,
                             std::string_view sums_text,
                             std::vector<std::string>& out_members,
                             std::string& out_error,
                             std::string_view expected_root) {
    out_members.clear();
    out_error.clear();
    if (!is_valid_install_root(expected_root)) {
        out_error = "invalid_install_root";
        return false;
    }
    const std::string_view other_root =
        (expected_root == kCurrentInstallRoot) ? kFrameworkInstallRoot : kCurrentInstallRoot;

    std::vector<unsigned char> zip;
    if (!read_file_bytes(zip_path, kMaxZipBytes, zip) || zip.size() < 22u) {
        out_error = "zip_read_failed";
        return false;
    }

    // Locate End of Central Directory (EOCD), validating trailing comment length.
    const std::size_t min_off = zip.size() > 65557u ? (zip.size() - 65557u) : 0u;
    std::size_t eocd = std::string::npos;
    for (std::size_t i = zip.size() - 22u;; --i) {
        if (rd_u32(zip.data() + i) == 0x06054b50u) {
            const std::uint16_t eocd_comment_len = rd_u16(zip.data() + i + 20u);
            if (i + 22u + eocd_comment_len == zip.size()) {
                eocd = i;
                break;
            }
        }
        if (i == min_off) break;
    }
    if (eocd == std::string::npos) {
        out_error = "zip_missing_eocd";
        return false;
    }
    const std::uint16_t disk_no = rd_u16(zip.data() + eocd + 4);
    const std::uint16_t cd_disk = rd_u16(zip.data() + eocd + 6);
    const std::uint16_t disk_entries = rd_u16(zip.data() + eocd + 8);
    const std::uint16_t entry_count = rd_u16(zip.data() + eocd + 10);
    const std::uint32_t cd_size = rd_u32(zip.data() + eocd + 12);
    const std::uint32_t cd_off = rd_u32(zip.data() + eocd + 16);
    if (disk_no != 0u || cd_disk != 0u || disk_entries != entry_count ||
        entry_count == 0xffffu || cd_size == 0xffffffffu || cd_off == 0xffffffffu ||
        cd_off > zip.size() || cd_size > zip.size() - cd_off) {
        out_error = "zip_bad_eocd";
        return false;
    }

    auto cleanup_extracted = [&]() {
        for (const auto& m : out_members) {
            DeleteFileW((staging_dir / utf8_to_wide(m)).c_str());
        }
        out_members.clear();
    };

    std::size_t cur = cd_off;
    const std::size_t cd_end = static_cast<std::size_t>(cd_off) + cd_size;
    std::uint64_t total_out = 0;
    std::map<std::string, bool> seen_names;

    for (std::uint16_t idx = 0; idx < entry_count; ++idx) {
        if (cur + 46u > cd_end || rd_u32(zip.data() + cur) != 0x02014b50u) {
            cleanup_extracted();
            out_error = "zip_bad_cd_header";
            return false;
        }
        const std::uint16_t flags = rd_u16(zip.data() + cur + 8);
        const std::uint16_t method = rd_u16(zip.data() + cur + 10);
        const std::uint32_t crc_exp = rd_u32(zip.data() + cur + 16);
        const std::uint32_t comp_sz = rd_u32(zip.data() + cur + 20);
        const std::uint32_t uncomp_sz = rd_u32(zip.data() + cur + 24);
        const std::uint16_t name_len = rd_u16(zip.data() + cur + 28);
        const std::uint16_t extra_len = rd_u16(zip.data() + cur + 30);
        const std::uint16_t comment_len = rd_u16(zip.data() + cur + 32);
        const std::uint32_t local_off = rd_u32(zip.data() + cur + 42);
        if (cur + 46u + name_len + extra_len + comment_len > cd_end) {
            cleanup_extracted();
            out_error = "zip_truncated_cd_entry";
            return false;
        }
        const std::string_view name(reinterpret_cast<const char*>(zip.data() + cur + 46u), name_len);
        cur += 46u + name_len + extra_len + comment_len;

        if (!name.empty() && name.back() == '/') {
            const std::string_view dir_prefix = name.substr(0, name.size() - 1u);
            if (comp_sz != 0u || uncomp_sz != 0u || !is_safe_zip_entry_path(dir_prefix)) {
                cleanup_extracted();
                out_error = "zip_unsafe_path";
                return false;
            }
            const std::size_t slash = dir_prefix.find('/');
            const std::string_view top = (slash == std::string_view::npos) ? dir_prefix : dir_prefix.substr(0, slash);
            if (ascii_ieq(top, other_root)) {
                cleanup_extracted();
                out_error = "zip_mixed_install_roots";
                return false;
            }
            if (seen_names.count(std::string(name))) {
                cleanup_extracted();
                out_error = "zip_duplicate_entry";
                return false;
            }
            seen_names[std::string(name)] = true;
            continue;
        }
        if (!is_safe_zip_entry_path(name)) {
            cleanup_extracted();
            out_error = "zip_unsafe_path";
            return false;
        }
        const std::size_t top_slash = name.find('/');
        if (top_slash != std::string_view::npos && ascii_ieq(name.substr(0, top_slash), other_root)) {
            cleanup_extracted();
            out_error = "zip_mixed_install_roots";
            return false;
        }
        if (seen_names.count(std::string(name))) {
            cleanup_extracted();
            out_error = "zip_duplicate_entry";
            return false;
        }
        seen_names[std::string(name)] = true;
        if (!is_allowlisted_member(name, expected_root)) continue;  // Strictly ignore non-allowlisted files.

        if ((flags & 1u) != 0u) {
            cleanup_extracted();
            out_error = "zip_encrypted_entry";
            return false;
        }
        if (!uncomp_sz || uncomp_sz > kMaxEntryBytes || total_out + uncomp_sz > kMaxTotalExtractBytes) {
            cleanup_extracted();
            out_error = "zip_size_limit";
            return false;
        }
        if (static_cast<std::size_t>(local_off) + 30u > zip.size() ||
            rd_u32(zip.data() + local_off) != 0x04034b50u) {
            cleanup_extracted();
            out_error = "zip_bad_local_header";
            return false;
        }
        const std::uint16_t l_name = rd_u16(zip.data() + local_off + 26);
        const std::uint16_t l_extra = rd_u16(zip.data() + local_off + 28);
        const std::size_t data_off = static_cast<std::size_t>(local_off) + 30u + l_name + l_extra;
        if (data_off > zip.size() || comp_sz > zip.size() - data_off) {
            cleanup_extracted();
            out_error = "zip_truncated_data";
            return false;
        }

        std::vector<unsigned char> payload;
        if (method == 0u) {
            if (comp_sz != uncomp_sz) {
                cleanup_extracted();
                out_error = "zip_stored_size_mismatch";
                return false;
            }
            payload.assign(zip.data() + data_off, zip.data() + data_off + comp_sz);
        } else if (method == 8u) {
            if (!inflate_rfc1951(zip.data() + data_off, comp_sz, uncomp_sz, payload)) {
                cleanup_extracted();
                out_error = "zip_inflate_failed";
                return false;
            }
        } else {
            cleanup_extracted();
            out_error = "zip_unsupported_method";
            return false;
        }
        if (crc32_update(0u, payload.data(), payload.size()) != crc_exp) {
            cleanup_extracted();
            out_error = "zip_crc_mismatch";
            return false;
        }

        const std::wstring wrel = utf8_to_wide(name);
        if (wrel.empty()) {
            cleanup_extracted();
            out_error = "zip_bad_utf8_name";
            return false;
        }
        const std::filesystem::path dst = staging_dir / wrel;
        DWORD werr = 0;
        if (!write_file_bytes(dst, payload.data(), payload.size(), werr)) {
            cleanup_extracted();
            out_error = "zip_write_failed";
            return false;
        }

        // If SHA256SUMS.txt lists this member individually, enforce exact match (and reject conflicts).
        if (!sums_text.empty()) {
            std::string expected_hex;
            const SumsMatch sm = parse_sha256sums_impl(sums_text, name, expected_hex);
            if (sm == SumsMatch::Conflict) {
                DeleteFileW(dst.c_str());
                cleanup_extracted();
                out_error = "member_sha256_conflict";
                return false;
            }
            if (sm == SumsMatch::Matched) {
                char actual_hex[65]{};
                if (!compute_file_sha256(dst, actual_hex) || expected_hex != actual_hex) {
                    DeleteFileW(dst.c_str());
                    cleanup_extracted();
                    out_error = "member_sha256_mismatch";
                    return false;
                }
            }
        }
        total_out += payload.size();
        out_members.emplace_back(name);
    }

    if (out_members.empty()) {
        out_error = "zip_no_allowlisted_members";
        return false;
    }
    return true;
}

// A successful update discards the rollback directory. Keep distinct editable
// resources outside the mounted pack, including changes from older releases.
static bool preserve_resource(const std::filesystem::path& old_file,
                              const std::filesystem::path& staged,
                              const std::filesystem::path& play_dir) {
    char before[65]{}, after[65]{};
    if (!compute_file_sha256(old_file, before) || !compute_file_sha256(staged, after)) return false;
    if (std::strcmp(before, after) == 0) return true;
    const auto saved = play_dir / (old_file.filename().string() + "." + before + ".bak");
    if (!CopyFileW(old_file.c_str(), saved.c_str(), TRUE) && GetLastError() != ERROR_FILE_EXISTS) return false;
    const auto attrs = GetFileAttributesW(saved.c_str());
    return !(attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
           compute_file_sha256(saved, after) && std::strcmp(before, after) == 0;
}

bool apply_staged_update(const std::filesystem::path& bin_dir,
                         const std::filesystem::path& staging_dir,
                         const std::filesystem::path& backup_dir,
                         const std::vector<std::string>& members,
                         std::string& out_error,
                         DWORD& out_win32_err,
                         std::string_view install_root) {
    out_error.clear();
    out_win32_err = 0;
    if (!is_valid_install_root(install_root)) {
        out_error = "invalid_install_root";
        return false;
    }
    if (members.empty()) {
        out_error = "empty_member_list";
        return false;
    }

    // Preflight guard 1: auto-takeover verified legacy V3ModFramework chain receipt,
    // otherwise keep rejecting corrupt/unverified/standalone receipts.
    const std::filesystem::path root_dir = bin_dir / utf8_to_wide(install_root);
    const std::filesystem::path legacy_v3mf_dir = bin_dir / L"V3ModFramework";
    const std::filesystem::path legacy_receipt_path = legacy_v3mf_dir / L"install_receipt.json";
    std::string source_chain_target;
    const ChainConfigStatus src_chain_st =
        read_chain_dll_target(root_dir / L"chain_dll.txt", source_chain_target);
    bool chain_takeover = false;
    LegacyReceipt takeover_receipt{};
    std::string takeover_partner;
    if (GetFileAttributesW(legacy_receipt_path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (install_root != kCurrentInstallRoot) {
            out_error = "legacy_framework_receipt_present";
            return false;
        }
        std::string verify_err;
        if (!verify_legacy_receipt_at(bin_dir, legacy_v3mf_dir, src_chain_st, source_chain_target,
                                      takeover_receipt, takeover_partner, verify_err)) {
            out_error = (verify_err == "legacy_entry_sha256_mismatch")
                            ? verify_err
                            : "legacy_framework_receipt_present";
            return false;
        }
        if (takeover_receipt.mode != "chain") {
            out_error = "legacy_framework_receipt_present";
            return false;
        }
        chain_takeover = true;
    }

    // Preflight guard 2: block in-place updates if chain_dll.txt hijacks to legacy v3mod_framework.dll
    // without a verified chain takeover receipt.
    if (src_chain_st == ChainConfigStatus::Invalid ||
        (src_chain_st == ChainConfigStatus::Valid &&
         ascii_ieq(source_chain_target, "v3mod_framework.dll") && !chain_takeover)) {
        out_error = "legacy_chain_hijack_detected";
        return false;
    }

    for (const auto& rel : members) {
        if (!is_safe_zip_entry_path(rel) || !is_allowlisted_member(rel, install_root)) {
            out_error = "non_allowlisted_member";
            return false;
        }
        const std::filesystem::path staged = staging_dir / utf8_to_wide(rel);
        if (!is_regular_file_no_reparse(staged)) {
            out_error = "missing_staged_file";
            return false;
        }
    }

    // Never combine a new host with missing or stale plugin DLL/manifest pairs.
    const std::vector<std::string> expected_members = build_allowlisted_members(install_root);
    if (members.size() != expected_members.size()) {
        out_error = "incomplete_standard_package";
        return false;
    }
    for (const auto& member : expected_members) {
        if (std::count(members.begin(), members.end(), member) != 1) {
            out_error = "incomplete_standard_package";
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::remove_all(backup_dir, ec);
    ec.clear();
    std::filesystem::create_directories(backup_dir, ec);
    if (ec) {
        out_error = "backup_dir_create_failed";
        out_win32_err = static_cast<DWORD>(ec.value());
        return false;
    }

    struct AppliedEntry {
        std::filesystem::path staged;
        std::filesystem::path target;
        std::filesystem::path backup;
        std::filesystem::path old_exe;
        bool existed = false;
        bool is_play_exe = false;
        bool staged_moved = false;
    };
    std::vector<AppliedEntry> backed_up;
    backed_up.reserve(members.size());

    const std::string content_prefix = std::string(install_root) + "/content_packs/";
    const std::string plugins_prefix = std::string(install_root) + "/plugins/";
    const std::string play_rel = std::string(install_root) + "/Play.exe";

    // Phase 1: Backup every existing target file before modifying anything.
    for (const auto& rel : members) {
        const std::wstring wrel = utf8_to_wide(rel);
        const std::filesystem::path staged = staging_dir / wrel;
        const std::filesystem::path target = bin_dir / wrel;
        const std::filesystem::path backup = backup_dir / wrel;
        const bool resource = rel.starts_with(content_prefix);
        if (resource || rel.starts_with(plugins_prefix)) {
            auto path = bin_dir;
            for (const auto& part : std::filesystem::path(wrel)) {
                path /= part;
                const auto attr = GetFileAttributesW(path.c_str());
                if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    out_error = resource ? "resource_path_redirected" : "plugin_path_redirected";
                    return false;
                }
            }
        }
        AppliedEntry ae{staged, target, backup, {}, false, rel == play_rel, false};
        if (std::filesystem::exists(target)) {
            if (is_reparse_point_path(target)) {
                out_error = "target_path_redirected";
                return false;
            }
            std::filesystem::create_directories(backup.parent_path(), ec);
            if (!CopyFileW(target.c_str(), backup.c_str(), FALSE)) {
                out_win32_err = GetLastError();
                out_error = "backup_copy_failed";
                return false;
            }
            ae.existed = true;
            if (resource && !preserve_resource(backup, staged, root_dir)) {
                out_error = "resource_backup_failed";
                return false;
            }
        }
        backed_up.push_back(std::move(ae));
    }

    // Also back up any retired legacy DLLs under V3Performance/ before removing them.
    struct RetiredEntry {
        std::filesystem::path target;
        std::filesystem::path backup;
    };
    std::vector<RetiredEntry> retired_entries;
    if (install_root == kCurrentInstallRoot) {
        for (const char* rrel : kRetiredV3PerformanceDlls) {
            const std::wstring wr = utf8_to_wide(rrel);
            const std::filesystem::path target = bin_dir / wr;
            const DWORD attr = GetFileAttributesW(target.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES) continue;
            if ((attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
                out_error = "retired_path_redirected";
                return false;
            }
            const std::filesystem::path backup = backup_dir / wr;
            std::filesystem::create_directories(backup.parent_path(), ec);
            if (!CopyFileW(target.c_str(), backup.c_str(), FALSE)) {
                out_win32_err = GetLastError();
                out_error = "retired_backup_failed";
                return false;
            }
            retired_entries.push_back(RetiredEntry{target, backup});
        }
    }

    // Phase 2: Atomic swap + retired DLL cleanup with full rollback on any failure.
    std::size_t applied_count = 0;
    std::size_t retired_removed = 0;
    auto rollback = [&]() {
        for (std::size_t i = retired_removed; i > 0; --i) {
            const auto& re = retired_entries[i - 1u];
            MoveFileExW(re.backup.c_str(), re.target.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }
        for (std::size_t i = applied_count; i > 0; --i) {
            const auto& ae = backed_up[i - 1u];
            if (ae.staged_moved) {
                std::error_code rec;
                std::filesystem::create_directories(ae.staged.parent_path(), rec);
                MoveFileExW(ae.target.c_str(), ae.staged.c_str(), MOVEFILE_REPLACE_EXISTING);
            }
            if (ae.is_play_exe && !ae.old_exe.empty()) {
                DeleteFileW(ae.target.c_str());
                MoveFileExW(ae.old_exe.c_str(), ae.target.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            } else if (ae.existed) {
                MoveFileExW(ae.backup.c_str(), ae.target.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            } else {
                DeleteFileW(ae.target.c_str());
            }
        }
    };

    for (std::size_t i = 0; i < members.size(); ++i) {
        auto& ae = backed_up[i];
        std::filesystem::create_directories(ae.target.parent_path(), ec);
        if (ae.is_play_exe && ae.existed) {
            const std::filesystem::path old_exe = ae.target.wstring() + L".old";
            DeleteFileW(old_exe.c_str());
            if (!MoveFileExW(ae.target.c_str(), old_exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                out_win32_err = GetLastError();
                out_error = "rename_running_exe_failed";
                rollback();
                return false;
            }
            ae.old_exe = old_exe;
            ++applied_count;
            if (!MoveFileExW(ae.staged.c_str(), ae.target.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                out_win32_err = GetLastError();
                out_error = "replace_play_exe_failed";
                rollback();
                return false;
            }
            ae.staged_moved = true;
        } else {
            if (!MoveFileExW(ae.staged.c_str(), ae.target.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                out_win32_err = GetLastError();
                out_error = "replace_file_failed";
                rollback();
                return false;
            }
            ae.staged_moved = true;
            ++applied_count;
        }
    }

    // Remove retired V3Performance/{V3Performance,V3Memory,V3Scheduler}.dll and MinHook-LICENSE.txt; rollback all on failure.
    for (const auto& re : retired_entries) {
        if (!DeleteFileW(re.target.c_str())) {
            out_win32_err = GetLastError();
            out_error = "retire_legacy_dll_failed";
            rollback();
            return false;
        }
        ++retired_removed;
    }

    // Verified legacy chain takeover: migrate user data, renew SHA-256 trust grants,
    // restore/clean chain_dll.txt, and remove v3mod_framework.dll + install_receipt.json.
    if (chain_takeover) {
        std::vector<std::filesystem::path> leg_files;
        if (!scan_regular_tree_files(legacy_v3mf_dir, {}, staging_dir, backup_dir, leg_files)) {
            out_error = "legacy_tree_reparse_or_read_failed";
            rollback();
            return false;
        }
        const std::filesystem::path chain_bak_root = backup_dir / L"chain_takeover";
        std::filesystem::create_directories(chain_bak_root, ec);
        std::vector<std::pair<std::filesystem::path, std::filesystem::path>> chain_backed_up;
        std::vector<std::filesystem::path> chain_created;
        auto backup_chain_file = [&](const std::filesystem::path& abs,
                                     const std::filesystem::path& rel_tag) -> bool {
            if (!is_regular_file_no_reparse(abs)) return true;
            const std::filesystem::path b = chain_bak_root / rel_tag;
            std::error_code bec;
            std::filesystem::create_directories(b.parent_path(), bec);
            if (!CopyFileW(abs.c_str(), b.c_str(), FALSE)) {
                out_win32_err = GetLastError();
                return false;
            }
            chain_backed_up.emplace_back(b, abs);
            return true;
        };
        auto rollback_chain = [&]() {
            for (auto it = chain_created.rbegin(); it != chain_created.rend(); ++it) {
                DeleteFileW(it->c_str());
            }
            for (const auto& [b, dst] : chain_backed_up) {
                std::error_code rec;
                std::filesystem::create_directories(dst.parent_path(), rec);
                CopyFileW(b.c_str(), dst.c_str(), FALSE);
            }
            rollback();
        };

        if (!backup_chain_file(bin_dir / L"v3mod_framework.dll", L"v3mod_framework.dll") ||
            !backup_chain_file(legacy_receipt_path, L"install_receipt.json") ||
            !backup_chain_file(root_dir / L"chain_dll.txt", L"chain_dll.txt")) {
            out_error = "backup_copy_failed";
            rollback_chain();
            return false;
        }

        std::map<std::string, bool> pkg_rel_lower;
        const std::string rp = std::string(install_root) + "/";
        for (const auto& m : members) {
            if (m.starts_with(rp)) pkg_rel_lower[to_lower_ascii(m.substr(rp.size()))] = true;
        }
        std::map<std::string, MigratedPluginInfo> migrated_by_old_key;
        for (const auto& rel : leg_files) {
            const std::string rel_utf8 = wide_to_utf8(rel.generic_wstring());
            const std::string rlow = to_lower_ascii(rel_utf8);
            if (rlow == "install_receipt.json" || rlow == "trust" || rlow.starts_with("trust/") ||
                rlow.starts_with(".update_staging/") || rlow.starts_with(".update_backup/")) {
                continue;
            }
            const std::filesystem::path src = legacy_v3mf_dir / rel;
            const std::filesystem::path dst = root_dir / rel;
            char src_sha[65]{};
            if (!compute_file_sha256(src, src_sha)) {
                out_error = "hash_user_file_failed";
                rollback_chain();
                return false;
            }
            std::filesystem::path final_dst = dst;
            const DWORD dst_attr = GetFileAttributesW(dst.c_str());
            if (pkg_rel_lower.count(rlow) || dst_attr != INVALID_FILE_ATTRIBUTES) {
                if (dst_attr != INVALID_FILE_ATTRIBUTES &&
                    (dst_attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
                    out_error = "target_path_type_conflict";
                    rollback_chain();
                    return false;
                }
                if (dst_attr != INVALID_FILE_ATTRIBUTES) {
                    char dst_sha[65]{};
                    if (compute_file_sha256(dst, dst_sha) && std::strcmp(src_sha, dst_sha) == 0) {
                        if (rlow.starts_with("plugins/") && rlow.ends_with(".dll") &&
                            !is_official_plugin_rel_lower(rlow)) {
                            char old_key[65]{};
                            if (compute_v3mf_path_key(src, old_key)) {
                                migrated_by_old_key[old_key] = MigratedPluginInfo{dst, rel_utf8, src_sha};
                            }
                        }
                        continue;
                    }
                }
                if (!choose_conflict_copy_path_impl(dst, src_sha, final_dst)) {
                    out_error = "conflict_path_unavailable";
                    rollback_chain();
                    return false;
                }
            }
            const bool is_conflict = (final_dst != dst);
            std::error_code cec;
            std::filesystem::create_directories(final_dst.parent_path(), cec);
            const bool existed = (GetFileAttributesW(final_dst.c_str()) != INVALID_FILE_ATTRIBUTES);
            if (!CopyFileW(src.c_str(), final_dst.c_str(), FALSE)) {
                out_win32_err = GetLastError();
                out_error = "copy_staged_failed";
                rollback_chain();
                return false;
            }
            if (!existed) chain_created.push_back(final_dst);
            if (!is_conflict && rlow.starts_with("plugins/") && rlow.ends_with(".dll") &&
                !is_official_plugin_rel_lower(rlow)) {
                char old_key[65]{};
                if (compute_v3mf_path_key(src, old_key)) {
                    migrated_by_old_key[old_key] = MigratedPluginInfo{final_dst, rel_utf8, src_sha};
                }
            }
        }

        const std::filesystem::path old_trust = legacy_v3mf_dir / L"trust";
        const std::filesystem::path dst_trust = root_dir / L"trust";
        if (is_regular_dir_no_reparse(old_trust)) {
            DWORD qerr = 0u;
            if (!copy_quarantine_markers(old_trust, dst_trust, chain_created, qerr)) {
                out_win32_err = qerr;
                out_error = "copy_quarantine_marker_failed";
                rollback_chain();
                return false;
            }
            std::vector<std::string> dummy_reapproval;
            std::size_t dummy_renewed = 0;
            const std::vector<std::filesystem::path> qdirs = {old_trust, dst_trust};
            renew_trust_grants_for_migrated_plugins(
                old_trust, dst_trust, qdirs, chain_bak_root / L"trust_overwritten",
                chain_backed_up, migrated_by_old_key, chain_created,
                dummy_reapproval, dummy_renewed);
        }

        const std::filesystem::path chain_cfg = root_dir / L"chain_dll.txt";
        if (!takeover_partner.empty()) {
            const std::string desired = takeover_partner + "\n";
            const bool existed = (GetFileAttributesW(chain_cfg.c_str()) != INVALID_FILE_ATTRIBUTES);
            DWORD werr = 0;
            if (!write_file_bytes(chain_cfg,
                                  reinterpret_cast<const unsigned char*>(desired.data()),
                                  desired.size(), werr)) {
                out_win32_err = werr;
                out_error = "write_restored_chain_failed";
                rollback_chain();
                return false;
            }
            if (!existed) chain_created.push_back(chain_cfg);
        } else if (src_chain_st == ChainConfigStatus::Valid &&
                   ascii_ieq(source_chain_target, "v3mod_framework.dll")) {
            if (!DeleteFileW(chain_cfg.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
                out_win32_err = GetLastError();
                out_error = "remove_legacy_chain_cfg_failed";
                rollback_chain();
                return false;
            }
        }

        if (!DeleteFileW(legacy_receipt_path.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
            out_win32_err = GetLastError();
            out_error = "remove_legacy_receipt_failed";
            rollback_chain();
            return false;
        }
        if (!DeleteFileW((bin_dir / L"v3mod_framework.dll").c_str()) &&
            GetLastError() != ERROR_FILE_NOT_FOUND) {
            out_win32_err = GetLastError();
            out_error = "remove_legacy_host_dll_failed";
            rollback_chain();
            return false;
        }
    }

    std::filesystem::remove_all(backup_dir, ec);
    std::filesystem::remove_all(staging_dir, ec);
    return true;
}

bool apply_staged_update_cross_root(const std::filesystem::path& bin_dir,
                                    const std::filesystem::path& staging_dir,
                                    const std::filesystem::path& backup_dir,
                                    const std::vector<std::string>& members,
                                    const CrossRootOptions& options,
                                    CrossRootResult& out_result,
                                    std::string& out_error,
                                    DWORD& out_win32_err) {
    out_result = {};
    out_error.clear();
    out_win32_err = 0u;

    if (!is_valid_install_root(options.source_root) ||
        !is_valid_install_root(options.target_root) ||
        options.source_root == options.target_root) {
        out_error = "invalid_cross_root_options";
        return false;
    }
    if (!options.steam_id3.empty() && !is_digits_only(options.steam_id3)) {
        out_error = "invalid_steam_id3";
        return false;
    }

    const std::vector<std::string> expected_members = build_allowlisted_members(options.target_root);
    if (members.size() != expected_members.size()) {
        out_error = "incomplete_standard_package";
        return false;
    }
    for (const auto& rel : members) {
        if (!is_safe_zip_entry_path(rel) || !is_allowlisted_member(rel, options.target_root)) {
            out_error = "non_allowlisted_member";
            return false;
        }
        if (!is_regular_file_no_reparse(staging_dir / utf8_to_wide(rel))) {
            out_error = "missing_staged_file";
            return false;
        }
    }
    for (const auto& m : expected_members) {
        if (std::count(members.begin(), members.end(), m) != 1) {
            out_error = "incomplete_standard_package";
            return false;
        }
    }

    const std::filesystem::path source_dir = bin_dir / utf8_to_wide(options.source_root);
    const std::filesystem::path target_dir = bin_dir / utf8_to_wide(options.target_root);
    if (!is_regular_dir_no_reparse(bin_dir) || !is_regular_dir_no_reparse(source_dir)) {
        out_error = "missing_or_unsafe_source_root";
        return false;
    }
    if (is_reparse_point_path(bin_dir / L"version.dll")) {
        out_error = "entry_path_redirected";
        return false;
    }

    // Inspect source chain_dll.txt before touching anything.
    std::string source_chain_target;
    const ChainConfigStatus src_chain_st =
        read_chain_dll_target(source_dir / L"chain_dll.txt", source_chain_target);
    if (src_chain_st == ChainConfigStatus::Invalid) {
        out_error = "invalid_source_chain_config";
        return false;
    }

    // Classify any pre-existing target directory (NEVER overwrite/delete by directory name alone!).
    bool target_existed = false;
    bool target_is_verified_legacy_v3mf = false;
    bool target_is_pure_data_v3mf = false;
    LegacyReceipt legacy_receipt{};
    std::string legacy_partner;

    const DWORD target_attr = GetFileAttributesW(target_dir.c_str());
    if (target_attr != INVALID_FILE_ATTRIBUTES) {
        target_existed = true;
        if ((target_attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u ||
            (target_attr & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
            out_error = "target_root_redirected";
            return false;
        }
        if (options.target_root != kFrameworkInstallRoot) {
            out_error = "unidentified_target_root";
            return false;
        }
        WIN32_FIND_DATAW tfd{};
        HANDLE th = FindFirstFileW((target_dir / L"*").c_str(), &tfd);
        if (th != INVALID_HANDLE_VALUE) {
            bool has_current_markers = false;
            do {
                if (_wcsicmp(tfd.cFileName, L"Play.exe") == 0 ||
                    _wcsicmp(tfd.cFileName, L"V3TaskQueue.dll") == 0) {
                    has_current_markers = true;
                    break;
                }
            } while (FindNextFileW(th, &tfd));
            FindClose(th);
            if (has_current_markers) {
                out_error = "target_root_contains_current_binaries";
                return false;
            }
        }
        if (is_regular_file_no_reparse(target_dir / L"install_receipt.json")) {
            if (!verify_legacy_receipt_at(bin_dir, target_dir, src_chain_st, source_chain_target,
                                          legacy_receipt, legacy_partner, out_error)) {
                return false;
            }
            target_is_verified_legacy_v3mf = true;
        } else if (is_pure_data_bundled_v3mf_dir(bin_dir, target_dir, staging_dir, backup_dir)) {
            target_is_pure_data_v3mf = true;
        } else {
            out_error = "unidentified_target_root";
            return false;
        }
    }

    // Reject hijacked source chain_dll.txt pointing to v3mod_framework.dll without verified legacy receipt.
    if (src_chain_st == ChainConfigStatus::Valid &&
        ascii_ieq(source_chain_target, "v3mod_framework.dll") &&
        !(target_is_verified_legacy_v3mf && legacy_receipt.mode == "chain")) {
        out_error = "legacy_chain_hijack_detected";
        return false;
    }

    // Scan source and (if present) existing target trees while rejecting any reparse points.
    std::vector<std::filesystem::path> source_files;
    if (!scan_regular_tree_files(source_dir, {}, staging_dir, backup_dir, source_files)) {
        out_error = "source_tree_reparse_or_read_failed";
        return false;
    }
    std::vector<std::filesystem::path> target_existing_files;
    if (target_existed) {
        if (!scan_regular_tree_files(target_dir, {}, staging_dir, backup_dir, target_existing_files)) {
            out_error = "target_tree_reparse_or_read_failed";
            return false;
        }
    }

    // Phase 1: Full backup snapshot before modifying anything in bin_dir.
    std::error_code ec;
    std::filesystem::remove_all(backup_dir, ec);
    ec.clear();
    const std::filesystem::path snap_root = backup_dir / L"snapshot";
    std::filesystem::create_directories(snap_root, ec);
    if (ec) {
        out_error = "backup_dir_create_failed";
        out_win32_err = static_cast<DWORD>(ec.value());
        return false;
    }

    struct BackupItem {
        std::filesystem::path rel_under_bin;
        std::filesystem::path backup_path;
        bool is_entry = false;
    };
    std::vector<BackupItem> backup_items;
    auto backup_one = [&](const std::filesystem::path& rel_under_bin, bool is_entry) -> bool {
        const std::filesystem::path src = bin_dir / rel_under_bin;
        if (!is_regular_file_no_reparse(src)) return true;
        const std::filesystem::path dst = snap_root / rel_under_bin;
        std::error_code bec;
        std::filesystem::create_directories(dst.parent_path(), bec);
        if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
            out_win32_err = GetLastError();
            out_error = "backup_copy_failed";
            return false;
        }
        backup_items.push_back(BackupItem{rel_under_bin, dst, is_entry});
        return true;
    };

    if (!backup_one(L"version.dll", true)) return false;
    if (target_is_verified_legacy_v3mf && legacy_receipt.mode == "chain") {
        if (!backup_one(L"v3mod_framework.dll", true)) return false;
    }
    const std::wstring wsrc_root = utf8_to_wide(options.source_root);
    const std::wstring wtgt_root = utf8_to_wide(options.target_root);
    for (const auto& rel : source_files) {
        if (!backup_one(std::filesystem::path(wsrc_root) / rel, false)) return false;
    }
    for (const auto& rel : target_existing_files) {
        if (!backup_one(std::filesystem::path(wtgt_root) / rel, false)) return false;
    }

    // Track mutations for atomic full rollback (both files and Steam VDF).
    std::vector<std::filesystem::path> created_files;
    std::vector<std::filesystem::path> created_dirs;
    const std::filesystem::path vdf_snapshot_path = backup_dir / L"steam_vdf_snapshot.vdf";
    bool steam_snapshot_written = false;
    std::filesystem::path used_steam_script;
    bool self_moved_play = false;
    const std::filesystem::path self_move_dst = target_dir / L"Play.exe.old";

    wchar_t self_exe_buf[32768]{};
    const DWORD self_exe_n = GetModuleFileNameW(nullptr, self_exe_buf, 32768);
    const std::filesystem::path self_exe_path =
        (self_exe_n > 0u && self_exe_n < 32768u) ? std::filesystem::path(self_exe_buf) : std::filesystem::path{};

    auto ensure_dir_tracked = [&](const std::filesystem::path& dir) -> bool {
        std::vector<std::filesystem::path> missing;
        std::filesystem::path cur = dir;
        while (!cur.empty() && _wcsicmp(cur.c_str(), bin_dir.c_str()) != 0) {
            const DWORD attr = GetFileAttributesW(cur.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES) {
                if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
                    return false;
                }
                break;
            }
            missing.push_back(cur);
            if (cur == cur.parent_path()) break;
            cur = cur.parent_path();
        }
        for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
            if (!CreateDirectoryW(it->c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
                out_win32_err = GetLastError();
                return false;
            }
            created_dirs.push_back(*it);
        }
        return true;
    };

    std::filesystem::path moved_trust_bak_dst;
    bool remove_empty_target_trust_on_rollback = false;
    std::vector<std::filesystem::path> created_trust_backup_dirs;
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> trust_overwritten_backups;

    auto rollback_all = [&]() {
        // 1. Roll back Steam localconfig.vdf atomically if it was switched.
        if (steam_snapshot_written && !used_steam_script.empty() &&
            is_regular_file_no_reparse(vdf_snapshot_path)) {
            std::vector<std::wstring> rb_args = {
                L"-Action", L"rollback",
                L"-SnapshotPath", vdf_snapshot_path.wstring(),
            };
            if (!options.steam_root.empty()) {
                rb_args.push_back(L"-SteamRoot");
                rb_args.push_back(options.steam_root.wstring());
            }
            if (!options.steam_id3.empty()) {
                rb_args.push_back(L"-SteamId3");
                rb_args.push_back(options.steam_id3);
            }
            if (options.skip_steam_check) {
                rb_args.push_back(L"-SkipSteamCheck");
            }
            DWORD rb_exit = 1u;
            DWORD rb_werr = 0u;
            std::string rb_out;
            if (run_steam_launch_script(used_steam_script, rb_args, rb_exit, rb_out, rb_werr) &&
                rb_exit == 0u) {
                out_result.steam_rolled_back = true;
            }
        }

        // 2. Restore self-moved running Play.exe if moved.
        if (self_moved_play) {
            std::error_code sec;
            std::filesystem::create_directories(source_dir, sec);
            MoveFileExW(self_move_dst.c_str(), (source_dir / L"Play.exe").c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }

        // 3. Remove newly created files in reverse order & restore overwritten trust grants/dir.
        for (auto it = created_files.rbegin(); it != created_files.rend(); ++it) {
            DeleteFileW(it->c_str());
        }
        for (const auto& [b, dst] : trust_overwritten_backups) {
            std::error_code rec;
            std::filesystem::create_directories(dst.parent_path(), rec);
            CopyFileW(b.c_str(), dst.c_str(), FALSE);
        }
        for (auto it = created_trust_backup_dirs.rbegin(); it != created_trust_backup_dirs.rend(); ++it) {
            std::error_code tec;
            std::filesystem::remove_all(*it, tec);
        }
        if (remove_empty_target_trust_on_rollback) {
            RemoveDirectoryW((target_dir / L"trust").c_str());
        }
        if (!moved_trust_bak_dst.empty() && is_regular_dir_no_reparse(moved_trust_bak_dst)) {
            RemoveDirectoryW((target_dir / L"trust").c_str());
            MoveFileExW(moved_trust_bak_dst.c_str(), (target_dir / L"trust").c_str(), 0);
        }

        // 4. Restore all backed-up files (non-entries first, entry DLLs last).
        for (int pass = 0; pass < 2; ++pass) {
            const bool want_entry = (pass == 1);
            for (const auto& bi : backup_items) {
                if (bi.is_entry != want_entry) continue;
                const std::filesystem::path dst = bin_dir / bi.rel_under_bin;
                std::error_code rec;
                std::filesystem::create_directories(dst.parent_path(), rec);
                CopyFileW(bi.backup_path.c_str(), dst.c_str(), FALSE);
            }
        }

        // 5. Remove newly created empty directories in reverse order.
        for (auto it = created_dirs.rbegin(); it != created_dirs.rend(); ++it) {
            RemoveDirectoryW(it->c_str());
        }
        std::error_code bec;
        std::filesystem::remove_all(backup_dir, bec);
    };

    auto copy_verified = [&](const std::filesystem::path& src,
                             const std::filesystem::path& dst,
                             bool track_if_new) -> bool {
        char src_sha[65]{};
        if (!compute_file_sha256(src, src_sha)) {
            out_error = "hash_source_failed";
            return false;
        }
        const bool existed_before = (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES);
        if (!ensure_dir_tracked(dst.parent_path())) {
            out_error = "create_target_dir_failed";
            return false;
        }
        const std::filesystem::path tmp = dst.wstring() + L".v3upd.tmp";
        DeleteFileW(tmp.c_str());
        if (!CopyFileW(src.c_str(), tmp.c_str(), FALSE)) {
            out_win32_err = GetLastError();
            out_error = "copy_staged_failed";
            return false;
        }
        char tmp_sha[65]{};
        if (!compute_file_sha256(tmp, tmp_sha) || std::strcmp(src_sha, tmp_sha) != 0) {
            DeleteFileW(tmp.c_str());
            out_error = "copy_sha256_mismatch";
            return false;
        }
        if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            out_win32_err = GetLastError();
            DeleteFileW(tmp.c_str());
            out_error = "atomic_replace_failed";
            return false;
        }
        if (track_if_new && !existed_before) {
            created_files.push_back(dst);
        }
        return true;
    };

    // Build lowercase lookup of managed source files to skip when copying user data.
    std::map<std::string, bool> source_managed;
    for (const char* rel : kRootRelativeMembers) {
        source_managed[to_lower_ascii(rel)] = true;
    }
    if (options.source_root == kCurrentInstallRoot) {
        source_managed["v3performance.dll"] = true;
        source_managed["v3memory.dll"] = true;
        source_managed["v3scheduler.dll"] = true;
        source_managed["minhook-license.txt"] = true;
    }
    source_managed[".launch_armed"] = true;
    source_managed[".migration_state.json"] = true;
    source_managed["play.exe.old"] = true;

    std::map<std::string, std::filesystem::path> target_staged_rel;
    const std::string target_prefix = options.target_root + "/";
    for (const auto& m : members) {
        if (m.starts_with(target_prefix)) {
            const std::string rel = m.substr(target_prefix.size());
            target_staged_rel[to_lower_ascii(rel)] = staging_dir / utf8_to_wide(m);
        }
    }

    auto is_settings_pack_path = [](const std::string& rel_lower) -> bool {
        for (const char* sp : kSettingsPackRelative) {
            if (ascii_ieq(rel_lower, sp)) return true;
        }
        return false;
    };

    auto choose_conflict_copy_path = [](const std::filesystem::path& target_file,
                                        const char src_sha[65],
                                        std::filesystem::path& out_path) -> bool {
        const std::string base_name = wide_to_utf8(target_file.filename().wstring());
        const std::filesystem::path parent = target_file.parent_path();
        const std::size_t lengths[] = {8u, 16u, 32u, 64u};
        for (std::size_t len : lengths) {
            const std::filesystem::path cand =
                parent / utf8_to_wide(base_name + ".legacy_v3mf." + std::string(src_sha, len) + ".conflict");
            const DWORD attr = GetFileAttributesW(cand.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES) {
                out_path = cand;
                return true;
            }
            if ((attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0u) {
                char existing_sha[65]{};
                if (compute_file_sha256(cand, existing_sha) && std::strcmp(existing_sha, src_sha) == 0) {
                    out_path = cand;
                    return true;
                }
            }
        }
        for (unsigned idx = 1u; idx <= 1000u; ++idx) {
            const std::filesystem::path cand =
                parent / utf8_to_wide(base_name + ".legacy_v3mf." + std::string(src_sha, 8u) +
                                      "." + std::to_string(idx) + ".conflict");
            if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) {
                out_path = cand;
                return true;
            }
        }
        return false;
    };

    auto is_official_plugin_path = [](const std::string& rel_lower) -> bool {
        if (!rel_lower.starts_with("plugins/")) return false;
        const std::size_t slash = rel_lower.find('/', 8u);
        const std::string_view pid =
            (slash == std::string::npos) ? std::string_view(rel_lower).substr(8u)
                                         : std::string_view(rel_lower).substr(8u, slash - 8u);
        for (const char* id : kOfficialPluginIds) {
            if (pid == id) return true;
        }
        return false;
    };

    // Phase 2: Prepare target_dir, handle existing legacy trust/, and migrate user files losslessly.
    if (!ensure_dir_tracked(target_dir)) {
        out_error = "create_target_root_failed";
        rollback_all();
        return false;
    }

    std::map<std::string, MigratedPluginInfo> migrated_by_old_key;
    std::filesystem::path trust_bak;
    bool moved_target_trust = false;
    if (target_is_verified_legacy_v3mf || target_is_pure_data_v3mf) {
        const std::filesystem::path old_trust = target_dir / L"trust";
        if (is_regular_dir_no_reparse(old_trust)) {
            trust_bak = choose_unique_backup_dir(target_dir, L"trust.legacy_backup");
            if (trust_bak.empty() || !MoveFileExW(old_trust.c_str(), trust_bak.c_str(), 0)) {
                out_win32_err = GetLastError();
                out_error = "move_legacy_trust_failed";
                rollback_all();
                return false;
            }
            moved_target_trust = true;
            moved_trust_bak_dst = trust_bak;
        }
        for (const auto& rel : target_existing_files) {
            const std::string rel_utf8 = wide_to_utf8(rel.generic_wstring());
            const std::string rlow = to_lower_ascii(rel_utf8);
            if (rlow.starts_with("plugins/") && rlow.ends_with(".dll") && !is_official_plugin_path(rlow)) {
                out_result.reapproval_required.push_back(rel_utf8);
                const std::filesystem::path live_dll = target_dir / rel;
                char old_key[65]{}, live_sha[65]{};
                if (compute_v3mf_path_key(live_dll, old_key) && compute_file_sha256(live_dll, live_sha)) {
                    migrated_by_old_key[old_key] = MigratedPluginInfo{live_dll, rel_utf8, live_sha};
                }
            }
        }
        for (const auto& rel : target_existing_files) {
            const std::string rel_utf8 = wide_to_utf8(rel.generic_wstring());
            const std::string rlow = to_lower_ascii(rel_utf8);
            auto it = target_staged_rel.find(rlow);
            if (it == target_staged_rel.end()) continue;
            const std::filesystem::path live = target_dir / rel;
            char live_sha[65]{}, staged_sha[65]{};
            if (!compute_file_sha256(live, live_sha) || !compute_file_sha256(it->second, staged_sha)) {
                out_error = "hash_target_collision_failed";
                rollback_all();
                return false;
            }
            if (std::strcmp(live_sha, staged_sha) != 0) {
                std::filesystem::path cdst;
                if (!choose_conflict_copy_path(live, live_sha, cdst)) {
                    out_error = "conflict_path_unavailable";
                    rollback_all();
                    return false;
                }
                if (!copy_verified(live, cdst, true)) {
                    rollback_all();
                    return false;
                }
                out_result.has_unresolved_conflicts = true;
                out_result.conflicts.push_back(rel_utf8);
            }
        }
    }

    // Migrate all non-managed user files from source_dir into target_dir.
    for (const auto& rel : source_files) {
        const std::string rel_utf8 = wide_to_utf8(rel.generic_wstring());
        const std::string rlow = to_lower_ascii(rel_utf8);

        // Preserve player-edited settings pack assets (<target_dir>/<name>.<sha256>.bak)
        // before Phase 5 deletes source_dir, matching in-place apply_staged_update().
        if (is_settings_pack_path(rlow)) {
            auto staged_it = target_staged_rel.find(rlow);
            if (staged_it != target_staged_rel.end()) {
                const std::filesystem::path src = source_dir / rel;
                char before_sha[65]{}, after_sha[65]{};
                if (!compute_file_sha256(src, before_sha) || !compute_file_sha256(staged_it->second, after_sha)) {
                    out_error = "resource_backup_failed";
                    rollback_all();
                    return false;
                }
                if (std::strcmp(before_sha, after_sha) != 0) {
                    const std::filesystem::path saved =
                        target_dir / utf8_to_wide(wide_to_utf8(src.filename().wstring()) + "." +
                                                  std::string(before_sha) + ".bak");
                    const bool bak_existed = (GetFileAttributesW(saved.c_str()) != INVALID_FILE_ATTRIBUTES);
                    if (!preserve_resource(src, staged_it->second, target_dir)) {
                        out_error = "resource_backup_failed";
                        rollback_all();
                        return false;
                    }
                    if (!bak_existed) {
                        created_files.push_back(saved);
                    }
                }
            }
            continue;
        }

        if (source_managed.count(rlow)) continue;
        if (rlow.starts_with(".update_staging/") || rlow.starts_with(".update_backup/")) continue;
        if (rlow == "trust" || rlow.starts_with("trust/")) {
            // Do not port or forge trust grants across root change; keep safely in backup.
            continue;
        }
        if (rlow == "chain_dll.txt" && target_is_verified_legacy_v3mf && legacy_receipt.mode == "chain" &&
            src_chain_st == ChainConfigStatus::Valid && ascii_ieq(source_chain_target, "v3mod_framework.dll")) {
            // Chain hijack will be cleaned/restored from legacy_partner below.
            continue;
        }

        const std::filesystem::path src = source_dir / rel;
        const std::filesystem::path dst = target_dir / rel;

        if (rlow.starts_with("plugins/") && rlow.ends_with(".dll") && !is_official_plugin_path(rlow)) {
            if (std::find(out_result.reapproval_required.begin(),
                          out_result.reapproval_required.end(), rel_utf8) == out_result.reapproval_required.end()) {
                out_result.reapproval_required.push_back(rel_utf8);
            }
        }

        char src_sha[65]{};
        if (!compute_file_sha256(src, src_sha)) {
            out_error = "hash_user_file_failed";
            rollback_all();
            return false;
        }

        // Check collision with existing target file OR incoming release member.
        auto staged_it = target_staged_rel.find(rlow);
        if (staged_it != target_staged_rel.end()) {
            char pkg_sha[65]{};
            if (!compute_file_sha256(staged_it->second, pkg_sha)) {
                out_error = "hash_staged_file_failed";
                rollback_all();
                return false;
            }
            if (std::strcmp(src_sha, pkg_sha) == 0) continue;
            std::filesystem::path cdst;
            if (!choose_conflict_copy_path(dst, src_sha, cdst)) {
                out_error = "conflict_path_unavailable";
                rollback_all();
                return false;
            }
            if (!copy_verified(src, cdst, true)) {
                rollback_all();
                return false;
            }
            out_result.has_unresolved_conflicts = true;
            out_result.conflicts.push_back(rel_utf8);
            continue;
        }

        const DWORD dst_attr = GetFileAttributesW(dst.c_str());
        if (dst_attr != INVALID_FILE_ATTRIBUTES) {
            if ((dst_attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
                out_error = "target_path_type_conflict";
                rollback_all();
                return false;
            }
            char dst_sha[65]{};
            if (!compute_file_sha256(dst, dst_sha)) {
                out_error = "hash_existing_target_failed";
                rollback_all();
                return false;
            }
            if (std::strcmp(src_sha, dst_sha) == 0) {
                if (rlow.starts_with("plugins/") && rlow.ends_with(".dll") &&
                    !is_official_plugin_path(rlow)) {
                    char old_key[65]{};
                    if (compute_v3mf_path_key(src, old_key)) {
                        migrated_by_old_key[old_key] = MigratedPluginInfo{dst, rel_utf8, src_sha};
                    }
                }
                continue;  // Identical content: deduplicate cleanly.
            }
            // Different content: keep target untouched and preserve source copy as .conflict.
            std::filesystem::path cdst;
            if (!choose_conflict_copy_path(dst, src_sha, cdst)) {
                out_error = "conflict_path_unavailable";
                rollback_all();
                return false;
            }
            if (!copy_verified(src, cdst, true)) {
                rollback_all();
                return false;
            }
            out_result.has_unresolved_conflicts = true;
            out_result.conflicts.push_back(rel_utf8);
            continue;
        }

        if (!copy_verified(src, dst, true)) {
            rollback_all();
            return false;
        }
        if (rlow.starts_with("plugins/") && rlow.ends_with(".dll") && !is_official_plugin_path(rlow)) {
            char old_key[65]{};
            if (compute_v3mf_path_key(src, old_key)) {
                migrated_by_old_key[old_key] = MigratedPluginInfo{dst, rel_utf8, src_sha};
            }
        }
    }

    const std::filesystem::path new_trust_dir = target_dir / L"trust";
    remove_empty_target_trust_on_rollback =
        (GetFileAttributesW(new_trust_dir.c_str()) == INVALID_FILE_ATTRIBUTES);
    const std::filesystem::path src_trust_dir = source_dir / L"trust";
    const bool has_src_trust = is_regular_dir_no_reparse(src_trust_dir);
    std::vector<std::filesystem::path> quarantine_dirs = {new_trust_dir};
    if (moved_target_trust) quarantine_dirs.push_back(trust_bak);
    if (has_src_trust) quarantine_dirs.push_back(src_trust_dir);

    // Preserve .fault/.pending quarantine markers from ALL source/legacy trust dirs
    // into live target_dir/trust/ BEFORE renewing any grants (prevents silent un-quarantine).
    if (moved_target_trust) {
        DWORD qerr = 0u;
        if (!copy_quarantine_markers(trust_bak, new_trust_dir, created_files, qerr)) {
            out_win32_err = qerr;
            out_error = "copy_quarantine_marker_failed";
            rollback_all();
            return false;
        }
    }
    if (has_src_trust) {
        DWORD qerr = 0u;
        if (!copy_quarantine_markers(src_trust_dir, new_trust_dir, created_files, qerr)) {
            out_win32_err = qerr;
            out_error = "copy_quarantine_marker_failed";
            rollback_all();
            return false;
        }
    }

    const std::filesystem::path grant_bak_dir = backup_dir / L"trust_overwritten";
    if (moved_target_trust) {
        renew_trust_grants_for_migrated_plugins(
            trust_bak, new_trust_dir, quarantine_dirs, grant_bak_dir,
            trust_overwritten_backups, migrated_by_old_key,
            created_files, out_result.reapproval_required,
            out_result.trust_grants_renewed);
    }
    if (has_src_trust) {
        renew_trust_grants_for_migrated_plugins(
            src_trust_dir, new_trust_dir, quarantine_dirs, grant_bak_dir,
            trust_overwritten_backups, migrated_by_old_key,
            created_files, out_result.reapproval_required,
            out_result.trust_grants_renewed);
        const std::filesystem::path src_trust_bak = choose_unique_backup_dir(
            target_dir, moved_target_trust ? L"trust.source_backup" : L"trust.legacy_backup");
        if (src_trust_bak.empty()) {
            out_error = "backup_source_trust_failed";
            rollback_all();
            return false;
        }
        std::vector<std::filesystem::path> src_trust_files;
        if (!scan_regular_tree_files(src_trust_dir, {}, staging_dir, backup_dir, src_trust_files)) {
            out_error = "backup_source_trust_failed";
            rollback_all();
            return false;
        }
        if (!src_trust_files.empty()) {
            created_trust_backup_dirs.push_back(src_trust_bak);
            for (const auto& trel : src_trust_files) {
                if (!copy_verified(src_trust_dir / trel, src_trust_bak / trel, true)) {
                    rollback_all();
                    return false;
                }
            }
        }
    }

    // Restore upstream chain partner from verified legacy receipt if applicable.
    if (target_is_verified_legacy_v3mf && !legacy_partner.empty()) {
        const std::filesystem::path tgt_chain = target_dir / L"chain_dll.txt";
        const std::string desired = legacy_partner + "\n";
        if (!is_regular_file_no_reparse(tgt_chain)) {
            DWORD werr = 0;
            if (!write_file_bytes(tgt_chain,
                                  reinterpret_cast<const unsigned char*>(desired.data()),
                                  desired.size(), werr)) {
                out_win32_err = werr;
                out_error = "write_restored_chain_failed";
                rollback_all();
                return false;
            }
            created_files.push_back(tgt_chain);
        }
    }

    // Phase 3: Atomically install the 19 target_root release files, then swap version.dll.
    for (const auto& rel : members) {
        if (rel == "version.dll") continue;
        const std::wstring wrel = utf8_to_wide(rel);
        if (!copy_verified(staging_dir / wrel, bin_dir / wrel, true)) {
            rollback_all();
            return false;
        }
    }
    if (!copy_verified(staging_dir / L"version.dll", bin_dir / L"version.dll", true)) {
        rollback_all();
        return false;
    }

    // Remove verified legacy receipt and v3mod_framework.dll (backed up in Phase 1).
    if (target_is_verified_legacy_v3mf) {
        DeleteFileW((target_dir / L"install_receipt.json").c_str());
        if (legacy_receipt.mode == "chain") {
            if (!DeleteFileW((bin_dir / L"v3mod_framework.dll").c_str()) &&
                GetLastError() != ERROR_FILE_NOT_FOUND) {
                out_win32_err = GetLastError();
                out_error = "remove_legacy_host_dll_failed";
                rollback_all();
                return false;
            }
        }
    }

    // Phase 4: Safely switch Steam LaunchOptions via setup_steam_launch.ps1 -OnlyIfCurrentMatches.
    if (!options.skip_steam_switch) {
        used_steam_script = !options.steam_script_override.empty()
                                ? options.steam_script_override
                                : (target_dir / L"setup_steam_launch.ps1");
        const std::filesystem::path old_play = source_dir / L"Play.exe";
        const std::filesystem::path new_play = target_dir / L"Play.exe";
        std::vector<std::wstring> ps_args = {
            L"-Action", L"install",
            L"-OnlyIfCurrentMatches", old_play.wstring(),
            L"-PlayExe", new_play.wstring(),
            L"-SnapshotPath", vdf_snapshot_path.wstring(),
        };
        if (!options.steam_root.empty()) {
            ps_args.push_back(L"-SteamRoot");
            ps_args.push_back(options.steam_root.wstring());
        }
        if (!options.steam_id3.empty()) {
            ps_args.push_back(L"-SteamId3");
            ps_args.push_back(options.steam_id3);
        }
        if (options.skip_steam_check) {
            ps_args.push_back(L"-SkipSteamCheck");
        }

        out_result.steam_switch_attempted = true;
        DWORD ps_exit = 1u;
        std::string ps_out;
        const bool ran = run_steam_launch_script(used_steam_script, ps_args, ps_exit, ps_out, out_win32_err);
        if (is_regular_file_no_reparse(vdf_snapshot_path)) {
            steam_snapshot_written = true;
        }
        if (!ran || ps_exit != 0u) {
            if (ran && ps_exit == 2u && options.allow_deferred_steam_switch) {
                out_result.steam_switch_deferred = true;
                const std::filesystem::path pending_marker = target_dir / L".pending_steam_switch";
                const std::string marker_body = "from=" + options.source_root + "\nto=" + options.target_root + "\n";
                DWORD mwerr = 0;
                if (!write_file_bytes(pending_marker,
                                      reinterpret_cast<const unsigned char*>(marker_body.data()),
                                      marker_body.size(), mwerr)) {
                    out_win32_err = mwerr;
                    out_error = "write_pending_steam_switch_failed";
                    rollback_all();
                    return false;
                }
                created_files.push_back(pending_marker);

                const std::filesystem::path src_play = source_dir / L"Play.exe";
                const std::filesystem::path new_play_staged = staging_dir / wtgt_root / L"Play.exe";
                if (!self_exe_path.empty() && same_canonical_path_ci(src_play, self_exe_path)) {
                    DeleteFileW(self_move_dst.c_str());
                    if (!MoveFileExW(src_play.c_str(), self_move_dst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                        out_win32_err = GetLastError();
                        out_error = "rename_running_exe_failed";
                        rollback_all();
                        return false;
                    }
                    self_moved_play = true;
                }
                if (!copy_verified(new_play_staged, src_play, false)) {
                    rollback_all();
                    return false;
                }
                if (!out_result.has_unresolved_conflicts) {
                    leave_dir_if_inside(source_dir, bin_dir);
                    DWORD clean_err = 0u;
                    remove_tree_keeping_files(source_dir, src_play, src_play.wstring() + L".old", clean_err);
                }
                append_updater_log(target_dir, "updated_cross_root_steam_deferred",
                                   "source=" + options.source_root + " target=" + options.target_root);
                if (!options.suppress_dialog) {
                    show_deferred_steam_switch_dialog();
                }
                std::filesystem::remove_all(backup_dir, ec);
                std::filesystem::remove_all(staging_dir, ec);
                return true;
            }
            out_error = (ps_exit == 2u) ? "steam_running_cannot_switch" : "steam_launch_switch_failed";
            rollback_all();
            return false;
        }
        out_result.steam_switch_updated =
            steam_snapshot_written && ps_out.find("SKIPPED=") == std::string::npos;
    }

    // Phase 5: Conditionally clean up old source_root ONLY when zero unresolved conflicts.
    if (!out_result.has_unresolved_conflicts) {
        leave_dir_if_inside(source_dir, bin_dir);
        DWORD clean_err = 0u;
        if (!remove_tree_strict_no_reparse(source_dir, self_exe_path, self_move_dst,
                                           self_moved_play, clean_err)) {
            out_win32_err = clean_err;
            out_error = "cleanup_source_root_failed";
            rollback_all();
            return false;
        }
        out_result.source_root_removed = true;
    }

    std::filesystem::remove_all(backup_dir, ec);
    std::filesystem::remove_all(staging_dir, ec);
    return true;
}

bool try_complete_pending_steam_switch(const std::filesystem::path& bin_dir,
                                       const std::filesystem::path& source_dir,
                                       const std::filesystem::path& target_dir,
                                       const CrossRootOptions& options) noexcept {
    try {
        const std::filesystem::path marker = target_dir / L".pending_steam_switch";
        if (!is_regular_file_no_reparse(marker)) return false;
        const std::filesystem::path script = !options.steam_script_override.empty()
                                                 ? options.steam_script_override
                                                 : (target_dir / L"setup_steam_launch.ps1");
        const std::filesystem::path old_play = source_dir / L"Play.exe";
        const std::filesystem::path new_play = target_dir / L"Play.exe";
        const std::filesystem::path vdf_snap = target_dir / L".steam_vdf_pending.bak";
        std::vector<std::wstring> ps_args = {
            L"-Action", L"install",
            L"-OnlyIfCurrentMatches", old_play.wstring(),
            L"-PlayExe", new_play.wstring(),
            L"-SnapshotPath", vdf_snap.wstring(),
        };
        if (!options.steam_root.empty()) {
            ps_args.push_back(L"-SteamRoot");
            ps_args.push_back(options.steam_root.wstring());
        }
        if (!options.steam_id3.empty()) {
            ps_args.push_back(L"-SteamId3");
            ps_args.push_back(options.steam_id3);
        }
        if (options.skip_steam_check) {
            ps_args.push_back(L"-SkipSteamCheck");
        }
        DWORD ps_exit = 1u;
        DWORD werr = 0u;
        std::string ps_out;
        if (!run_steam_launch_script(script, ps_args, ps_exit, ps_out, werr) || ps_exit != 0u) {
            DeleteFileW(vdf_snap.c_str());
            return false;
        }
        DeleteFileW(vdf_snap.c_str());
        DeleteFileW(marker.c_str());
        append_updater_log(target_dir, "pending_steam_switch_completed", "ok=1");

        leave_dir_if_inside(source_dir, bin_dir);
        wchar_t self_buf[32768]{};
        const DWORD self_n = GetModuleFileNameW(nullptr, self_buf, 32768);
        const std::filesystem::path self_exe =
            (self_n > 0u && self_n < 32768u) ? std::filesystem::path(self_buf) : std::filesystem::path{};
        bool only_shell = true;
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((source_dir / L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) {
                    continue;
                }
                if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
                    only_shell = false;
                    break;
                }
                if (_wcsicmp(fd.cFileName, L"Play.exe") != 0 &&
                    _wcsicmp(fd.cFileName, L"Play.exe.old") != 0) {
                    only_shell = false;
                    break;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        if (only_shell) {
            bool moved = false;
            DWORD cerr = 0u;
            remove_tree_strict_no_reparse(source_dir, self_exe, target_dir / L"Play.exe.old", moved, cerr);
        }
        return true;
    } catch (...) {
        return false;
    }
}

void cleanup_old_launcher(const std::filesystem::path& play_exe) noexcept {
    try {
        const std::wstring old_path = play_exe.wstring() + L".old";
        DeleteFileW(old_path.c_str());
    } catch (...) {}
}

void append_updater_log(const std::filesystem::path& play_dir,
                        std::string_view status,
                        std::string_view detail) noexcept {
    try {
        SYSTEMTIME st{};
        GetSystemTime(&st);
        char line[512]{};
        const int n = std::snprintf(
            line, sizeof(line),
            "%04u-%02u-%02uT%02u:%02u:%02uZ status=%.*s %.*s\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            static_cast<int>(std::min<std::size_t>(status.size(), 64u)), status.data(),
            static_cast<int>(std::min<std::size_t>(detail.size(), 360u)), detail.data());
        if (n <= 0) return;
        const std::filesystem::path log_path = play_dir / L"updater.log";
        HANDLE f = CreateFileW(log_path.c_str(), FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        WriteFile(f, line, static_cast<DWORD>(n), &written, nullptr);
        CloseHandle(f);
    } catch (...) {}
}

struct UpdateJob {
    std::filesystem::path bin_dir;
    std::filesystem::path play_dir;
    std::string current_root;
    std::string current_version;
    std::string expected_game_version;
    bool allow_same_version_repair = false;
    bool suppress_dialog = false;
    HANDLE thread = nullptr;
    HANDLE mutex = nullptr;
    std::atomic<bool> ready{false};
    std::atomic<bool> cancelled{false};
    CRITICAL_SECTION http_cs{};
    bool http_cs_init = false;
    HMODULE winhttp_mod = nullptr;
    BOOL (WINAPI* winhttp_close)(HINTERNET) = nullptr;
    HINTERNET active_sess = nullptr;
    HINTERNET active_conn = nullptr;
    HINTERNET active_req = nullptr;
    std::string remote_tag;
    std::string proxy_label;
    std::string install_root;
    bool cross_root_upgrade = false;
    bool is_same_version_repair = false;
    std::filesystem::path staging_dir;
    std::vector<std::string> members;
};

namespace {

DWORD WINAPI updater_thread_proc(LPVOID param) {
    auto* job = static_cast<UpdateJob*>(param);
    if (job->cancelled.load(std::memory_order_acquire)) return 0;
    WinHttpApi api{};
    if (!api.load()) return 0;
    if (job->http_cs_init) {
        HMODULE pinned = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (pinned) {
            EnterCriticalSection(&job->http_cs);
            job->winhttp_mod = pinned;
            job->winhttp_close = reinterpret_cast<decltype(job->winhttp_close)>(
                reinterpret_cast<void*>(GetProcAddress(pinned, "WinHttpCloseHandle")));
            LeaveCriticalSection(&job->http_cs);
        }
    }

    const std::uint64_t deadline = GetTickCount64() + kMaxProbeBudgetMs;
    auto remaining_ms = [&]() -> std::uint32_t {
        const std::uint64_t now = GetTickCount64();
        return now >= deadline ? 0u : static_cast<std::uint32_t>(deadline - now);
    };

    std::vector<ProxySpec> candidates = build_initial_proxies(api);
    std::vector<unsigned char> api_body;
    ProxySpec chosen{};
    bool got_api = false;

    for (const auto& proxy : candidates) {
        if (job->cancelled.load(std::memory_order_acquire)) return 0;
        const std::uint32_t rem = remaining_ms();
        if (rem < 200u) break;
        const std::uint32_t per_try = std::min<std::uint32_t>(rem, 1500u);
        if (http_get_https(api, proxy, kLatestReleaseApiUrl, true, kMaxApiBytes, per_try, api_body,
                           &job->cancelled, job->http_cs_init ? &job->http_cs : nullptr,
                           &job->active_sess, &job->active_conn, &job->active_req)) {
            chosen = proxy;
            got_api = true;
            break;
        }
    }
    if (!got_api) {
        for (std::uint16_t port : kCommonProxyPorts) {
            if (job->cancelled.load(std::memory_order_acquire)) return 0;
            const std::uint32_t rem = remaining_ms();
            if (rem < kLocalProxyProbeMs) break;
            if (!probe_local_proxy_port(port, kLocalProxyProbeMs)) continue;
            if (job->cancelled.load(std::memory_order_acquire)) return 0;
            const std::uint32_t rem2 = remaining_ms();
            if (rem2 < 200u) break;
            ProxySpec local{};
            local.direct = false;
            local.server = L"127.0.0.1:" + std::to_wstring(port);
            local.safe_label = "local_port:" + std::to_string(port);
            if (http_get_https(api, local, kLatestReleaseApiUrl, true, kMaxApiBytes,
                               std::min<std::uint32_t>(rem2, 1200u), api_body,
                               &job->cancelled, job->http_cs_init ? &job->http_cs : nullptr,
                               &job->active_sess, &job->active_conn, &job->active_req)) {
                chosen = local;
                got_api = true;
                break;
            }
        }
    }
    if (!got_api || job->cancelled.load(std::memory_order_acquire)) return 0;

    ReleaseMetadata meta{};
    if (!parse_release_metadata(
            std::string_view(reinterpret_cast<const char*>(api_body.data()), api_body.size()),
            job->expected_game_version, meta, job->current_root)) {
        return 0;
    }
    const bool incomplete = job->allow_same_version_repair &&
                            has_missing_required_files(job->bin_dir, job->play_dir);
    if (!should_apply_remote_release(meta.tag_name, job->current_version,
                                     incomplete, meta.cross_root_upgrade)) {
        return 0;
    }
    const bool same_ver = !is_newer_version(meta.tag_name, job->current_version);
    if (same_ver && is_repair_in_cooldown(job->play_dir, meta.tag_name)) {
        append_updater_log(job->play_dir, "repair_cooldown_active", "tag=" + meta.tag_name);
        return 0;
    }
    if (job->cancelled.load(std::memory_order_acquire)) return 0;

    // Download SHA256SUMS.txt + ZIP using the working proxy (longer download timeout).
    std::vector<unsigned char> sums_body;
    std::vector<unsigned char> zip_body;
    if (!http_get_https(api, chosen, meta.sums_url, false, kMaxSumsBytes, 15000u, sums_body,
                        &job->cancelled, job->http_cs_init ? &job->http_cs : nullptr,
                        &job->active_sess, &job->active_conn, &job->active_req) ||
        job->cancelled.load(std::memory_order_acquire) ||
        !http_get_https(api, chosen, meta.zip_url, false, kMaxZipBytes, 45000u, zip_body,
                        &job->cancelled, job->http_cs_init ? &job->http_cs : nullptr,
                        &job->active_sess, &job->active_conn, &job->active_req)) {
        if (job->cancelled.load(std::memory_order_acquire)) return 0;
        if (same_ver) record_repair_failure(job->play_dir, meta.tag_name);
        append_updater_log(job->play_dir, "download_failed",
                           "tag=" + meta.tag_name + " via=" + chosen.safe_label);
        return 0;
    }
    if (job->cancelled.load(std::memory_order_acquire)) return 0;
    const std::string_view sums_text(reinterpret_cast<const char*>(sums_body.data()), sums_body.size());
    std::string expected_zip_sha;
    if (!parse_sha256sums(sums_text, meta.zip_name, expected_zip_sha)) {
        if (same_ver) record_repair_failure(job->play_dir, meta.tag_name);
        append_updater_log(job->play_dir, "sums_missing_zip", "tag=" + meta.tag_name);
        return 0;
    }

    const std::filesystem::path staging = meta.cross_root_upgrade
                                              ? (job->bin_dir / L".v3_update_staging")
                                              : (job->play_dir / L".update_staging");
    std::error_code ec;
    std::filesystem::remove_all(staging, ec);
    ec.clear();
    std::filesystem::create_directories(staging, ec);
    const std::filesystem::path zip_path = staging / L"package.zip";
    DWORD werr = 0;
    if (!write_file_bytes(zip_path, zip_body.data(), zip_body.size(), werr)) {
        if (same_ver) record_repair_failure(job->play_dir, meta.tag_name);
        append_updater_log(job->play_dir, "stage_write_failed", "tag=" + meta.tag_name);
        return 0;
    }
    char actual_zip_sha[65]{};
    if (!compute_file_sha256(zip_path, actual_zip_sha) || expected_zip_sha != actual_zip_sha) {
        std::filesystem::remove_all(staging, ec);
        if (same_ver) record_repair_failure(job->play_dir, meta.tag_name);
        append_updater_log(job->play_dir, "zip_sha256_mismatch", "tag=" + meta.tag_name);
        return 0;
    }
    if (job->cancelled.load(std::memory_order_acquire)) {
        std::filesystem::remove_all(staging, ec);
        return 0;
    }

    std::vector<std::string> members;
    std::string extract_err;
    if (!extract_allowlisted_zip(zip_path, staging, sums_text, members, extract_err, meta.install_root)) {
        std::filesystem::remove_all(staging, ec);
        if (same_ver) record_repair_failure(job->play_dir, meta.tag_name);
        append_updater_log(job->play_dir, "extract_failed",
                           "tag=" + meta.tag_name + " err=" + extract_err);
        return 0;
    }
    DeleteFileW(zip_path.c_str());
    if (job->cancelled.load(std::memory_order_acquire)) {
        std::filesystem::remove_all(staging, ec);
        return 0;
    }

    job->remote_tag = meta.tag_name;
    job->proxy_label = chosen.safe_label;
    job->install_root = meta.install_root;
    job->cross_root_upgrade = meta.cross_root_upgrade;
    job->is_same_version_repair = same_ver;
    job->staging_dir = staging;
    job->members = std::move(members);
    job->ready.store(true, std::memory_order_release);
    return 0;
}

bool apply_staged_job_now(UpdateJob* job, bool& out_cross_root) noexcept {
    out_cross_root = job->cross_root_upgrade;
    std::string err;
    DWORD win32_err = 0;
    const std::filesystem::path staging =
        job->staging_dir.empty() ? (job->play_dir / L".update_staging") : job->staging_dir;
    if (job->cross_root_upgrade) {
        const std::filesystem::path backup = job->bin_dir / L".v3_update_backup";
        CrossRootOptions opts{};
        opts.source_root = job->current_root;
        opts.target_root = job->install_root;
        opts.suppress_dialog = job->suppress_dialog;
        CrossRootResult cr{};
        if (apply_staged_update_cross_root(job->bin_dir, staging, backup, job->members,
                                           opts, cr, err, win32_err)) {
            const std::filesystem::path log_dir = job->bin_dir / utf8_to_wide(job->install_root);
            clear_repair_cooldown(job->play_dir);
            clear_repair_cooldown(log_dir);
            if (!cr.steam_switch_deferred) {
                append_updater_log(
                    log_dir,
                    cr.has_unresolved_conflicts ? "updated_cross_root_with_conflicts" : "updated_cross_root",
                    "from=" + job->current_version + " to=" + job->remote_tag +
                        " root=" + job->install_root +
                        " conflicts=" + std::to_string(cr.conflicts.size()) +
                        " renewed=" + std::to_string(cr.trust_grants_renewed) +
                        " reapproval=" + std::to_string(cr.reapproval_required.size()) +
                        " via=" + job->proxy_label);
            }
            return true;
        }
        if (job->is_same_version_repair) record_repair_failure(job->play_dir, job->remote_tag);
        append_updater_log(
            job->play_dir, "cross_root_rollback_after_error",
            "from=" + job->current_version + " to=" + job->remote_tag +
                " err=" + err + " win32=" + std::to_string(win32_err) +
                " steam_rb=" + std::string(cr.steam_rolled_back ? "1" : "0"));
        return false;
    }
    const std::filesystem::path backup = job->play_dir / L".update_backup";
    if (apply_staged_update(job->bin_dir, staging, backup, job->members, err, win32_err,
                            job->install_root)) {
        clear_repair_cooldown(job->play_dir);
        append_updater_log(
            job->play_dir, "updated",
            "from=" + job->current_version + " to=" + job->remote_tag +
                " files=" + std::to_string(job->members.size()) +
                " via=" + job->proxy_label +
                " note=multiplayer_sync_required");
        return true;
    }
    if (job->is_same_version_repair) record_repair_failure(job->play_dir, job->remote_tag);
    append_updater_log(
        job->play_dir, "rollback_after_error",
        "from=" + job->current_version + " to=" + job->remote_tag +
            " err=" + err + " win32=" + std::to_string(win32_err));
    return false;
}

}  // namespace

UpdateJob* start_background_check(const std::filesystem::path& bin_dir,
                                  const std::filesystem::path& play_dir,
                                  bool cli_no_update,
                                  const char* current_version,
                                  const char* expected_game_version,
                                  bool allow_same_version_repair,
                                  bool suppress_dialog) {
    if (!is_auto_update_enabled(play_dir, cli_no_update)) return nullptr;
    if (!current_version || !expected_game_version) return nullptr;

    const std::wstring mtx_name = updater_mutex_name(bin_dir);
    HANDLE mtx = CreateMutexW(nullptr, FALSE, mtx_name.c_str());
    if (!mtx) return nullptr;
    if (WaitForSingleObject(mtx, 0u) != WAIT_OBJECT_0) {
        CloseHandle(mtx);
        return nullptr;
    }

    auto* job = new (std::nothrow) UpdateJob{};
    if (!job) {
        ReleaseMutex(mtx);
        CloseHandle(mtx);
        return nullptr;
    }
    InitializeCriticalSection(&job->http_cs);
    job->http_cs_init = true;
    job->bin_dir = bin_dir;
    job->play_dir = play_dir;
    const std::wstring dir_leaf = play_dir.filename().wstring();
    job->current_root = (_wcsicmp(dir_leaf.c_str(), L"V3ModFramework") == 0)
                            ? kFrameworkInstallRoot
                            : kCurrentInstallRoot;
    job->current_version = current_version;
    job->expected_game_version = expected_game_version;
    job->allow_same_version_repair = allow_same_version_repair;
    job->suppress_dialog = suppress_dialog;
    job->mutex = mtx;
    job->thread = CreateThread(nullptr, 0, &updater_thread_proc, job, 0, nullptr);
    if (!job->thread) {
        DeleteCriticalSection(&job->http_cs);
        ReleaseMutex(mtx);
        CloseHandle(mtx);
        delete job;
        return nullptr;
    }
    return job;
}

void cancel_job(UpdateJob* job) noexcept {
    if (!job) return;
    job->cancelled.store(true, std::memory_order_release);
    if (!job->http_cs_init) return;
    HINTERNET r = nullptr, c = nullptr, s = nullptr;
    BOOL (WINAPI* close_fn)(HINTERNET) = nullptr;
    EnterCriticalSection(&job->http_cs);
    r = job->active_req;
    c = job->active_conn;
    s = job->active_sess;
    job->active_req = nullptr;
    job->active_conn = nullptr;
    job->active_sess = nullptr;
    close_fn = job->winhttp_close;
    LeaveCriticalSection(&job->http_cs);
    if (close_fn) {
        if (r) close_fn(r);
        if (c) close_fn(c);
        if (s) close_fn(s);
    }
}

PrelaunchApplyResult wait_and_try_apply_prelaunch(UpdateJob*& job,
                                                  DWORD budget_ms) noexcept {
    if (!job) return PrelaunchApplyResult::NoJob;
    if (job->thread) {
        const DWORD w = WaitForSingleObject(job->thread, budget_ms);
        if (w == WAIT_TIMEOUT) {
            return PrelaunchApplyResult::NotReady;
        }
        CloseHandle(job->thread);
        job->thread = nullptr;
    }
    if (!job->ready.load(std::memory_order_acquire)) {
        destroy_job(job);
        job = nullptr;
        return PrelaunchApplyResult::NoUpdate;
    }
    const std::filesystem::path game_exe = job->bin_dir / L"victoria3.exe";
    if (is_same_dir_game_running(game_exe)) {
        return PrelaunchApplyResult::NotReady;
    }
    bool cross_root = false;
    bool ok = false;
    try {
        ok = apply_staged_job_now(job, cross_root);
    } catch (...) {
        ok = false;
    }
    destroy_job(job);
    job = nullptr;
    if (!ok) return PrelaunchApplyResult::Failed;
    return cross_root ? PrelaunchApplyResult::RepairedCrossRoot
                      : PrelaunchApplyResult::RepairedInPlace;
}

void finish_and_apply(UpdateJob* job,
                      HANDLE game_process,
                      bool wait_for_indirect_game,
                      DWORD handle_wait_ms) noexcept {
    if (!job) return;
    if (job->thread) {
        WaitForSingleObject(job->thread, INFINITE);
        CloseHandle(job->thread);
        job->thread = nullptr;
    }
    if (!job->ready.load(std::memory_order_acquire)) return;

    try {
        const std::filesystem::path game_exe = job->bin_dir / L"victoria3.exe";
        if (game_process) {
            WaitForSingleObject(game_process, INFINITE);
        } else if (wait_for_indirect_game) {
            // Give Steam/Paradox launcher up to 120 s to spawn victoria3.exe; if the user
            // closes the launcher without starting the game, exit after a ~10 s grace window.
            bool game_seen = false;
            bool launcher_seen = false;
            int idle_ticks = 0;
            for (int i = 0; i < 240; ++i) {
                bool game_now = false;
                bool launcher_now = false;
                query_game_and_launcher_state(game_exe, game_now, launcher_now);
                if (game_now) {
                    game_seen = true;
                    break;
                }
                if (launcher_now) {
                    launcher_seen = true;
                    idle_ticks = 0;
                } else if (launcher_seen && ++idle_ticks >= 20) {
                    break;
                }
                Sleep(500u);
            }
            while (game_seen && is_same_dir_game_running(game_exe)) {
                Sleep(500u);
            }
        }
        // Wait for same-directory victoria3.exe exit and DLL handle release (<= 5 s).
        // For cross-root upgrades, also wait for managed DLLs under the old source root
        // (and legacy v3mod_framework.dll / retired DLLs) before Phase 5 removes source_root.
        std::vector<std::string> unlock_targets = job->members;
        if (job->cross_root_upgrade) {
            auto append_unique = [&](const std::string& rel) {
                if (std::find(unlock_targets.begin(), unlock_targets.end(), rel) == unlock_targets.end()) {
                    unlock_targets.push_back(rel);
                }
            };
            for (const auto& old_rel : build_allowlisted_members(job->current_root)) {
                append_unique(old_rel);
            }
            if (job->current_root == kCurrentInstallRoot) {
                for (const char* retired : kRetiredV3PerformanceDlls) {
                    append_unique(retired);
                }
            }
            append_unique("v3mod_framework.dll");
        }
        const std::uint64_t wait_deadline = GetTickCount64() + handle_wait_ms;
        while (GetTickCount64() < wait_deadline) {
            if (!is_same_dir_game_running(game_exe) &&
                target_files_unlocked(job->bin_dir, unlock_targets, job->install_root)) {
                break;
            }
            Sleep(100u);
        }
        if (is_same_dir_game_running(game_exe)) {
            append_updater_log(job->play_dir, "deferred_game_running",
                               "from=" + job->current_version + " to=" + job->remote_tag);
            return;
        }
        bool cross_root = false;
        apply_staged_job_now(job, cross_root);
    } catch (...) {
        append_updater_log(job->play_dir, "apply_exception", "to=" + job->remote_tag);
    }
}

void destroy_job(UpdateJob* job) noexcept {
    if (!job) return;
    if (job->thread) {
        WaitForSingleObject(job->thread, INFINITE);
        CloseHandle(job->thread);
    }
    if (job->winhttp_mod) {
        FreeLibrary(job->winhttp_mod);
        job->winhttp_mod = nullptr;
    }
    if (job->http_cs_init) {
        DeleteCriticalSection(&job->http_cs);
        job->http_cs_init = false;
    }
    if (job->mutex) {
        ReleaseMutex(job->mutex);
        CloseHandle(job->mutex);
    }
    delete job;
}

}  // namespace v3::updater
