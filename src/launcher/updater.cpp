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

constexpr const char* kAllowlistedMembers[] = {
    "version.dll",
    "V3Performance/Play.exe",
    "V3Performance/V3TaskQueue.dll",
    "V3Performance/V3ModFramework.dll",
    "V3Performance/plugins/v3_scheduler/v3_scheduler.dll",
    "V3Performance/plugins/v3_scheduler/plugin.json",
    "V3Performance/plugins/v3_memory/v3_memory.dll",
    "V3Performance/plugins/v3_memory/plugin.json",
    "V3Performance/plugins/v3_simulation/v3_simulation.dll",
    "V3Performance/plugins/v3_simulation/plugin.json",
    "V3Performance/plugins/v3_rendering/v3_rendering.dll",
    "V3Performance/plugins/v3_rendering/plugin.json",
    "V3Performance/plugins/v3_diagnostics/v3_diagnostics.dll",
    "V3Performance/plugins/v3_diagnostics/plugin.json",
    "V3Performance/content_packs/v3mf.settings/gui/V3MFSettings.gui",
    "V3Performance/content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml",
    "V3Performance/content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml",
    // UTF-8 bytes for "V3Performance/设置Steam一键启动.cmd"
    "V3Performance/\xE8\xAE\xBE\xE7\xBD\xAESteam\xE4\xB8\x80\xE9\x94\xAE\xE5\x90\xAF\xE5\x8A\xA8.cmd",
    "V3Performance/Setup_Steam_Launch.cmd",
    "V3Performance/setup_steam_launch.ps1",
};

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
                    std::vector<unsigned char>& out_body) {
    out_body.clear();
    if (is_api ? !is_allowed_api_url(url) : !is_allowed_download_url(url)) return false;

    std::string current_url = url;
    for (int redir = 0; redir < 4; ++redir) {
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
            api.close(req);
            api.close(conn);
            api.close(sess);
            if (!got_loc) return false;
            current_url = wide_to_utf8(loc);
            continue;
        }
        if (!ok || status != 200u) {
            api.close(req);
            api.close(conn);
            api.close(sess);
            return false;
        }
        for (;;) {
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
        api.close(req);
        api.close(conn);
        api.close(sess);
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
                           const std::vector<std::string>& members) noexcept {
    for (const auto& rel : members) {
        if (rel == "V3Performance/Play.exe") continue;  // Running exe renamed via MoveFileExW.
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
                            ReleaseMetadata& out) {
    out = {};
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
    const std::string expected_zip =
        "V3Performance-" + out.tag_name + "-win64-v3-" + std::string(game_version) + "-runtime.zip";
    for (const auto& a : assets) {
        if (a.name == expected_zip) {
            out.zip_name = a.name;
            out.zip_url = a.download_url;
        } else if (a.name == "SHA256SUMS.txt") {
            out.sums_url = a.download_url;
        }
    }
    return !out.zip_url.empty() && !out.sums_url.empty() &&
           is_allowed_download_url(out.zip_url) && is_allowed_download_url(out.sums_url);
}

bool parse_sha256sums(std::string_view text,
                      std::string_view target_name,
                      std::string& out_hex64) {
    return parse_sha256sums_impl(text, target_name, out_hex64) == SumsMatch::Matched;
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

bool is_allowlisted_member(std::string_view normalized_path) noexcept {
    for (const char* allowed : kAllowlistedMembers) {
        if (normalized_path == allowed) return true;
    }
    return false;
}

bool extract_allowlisted_zip(const std::filesystem::path& zip_path,
                             const std::filesystem::path& staging_dir,
                             std::string_view sums_text,
                             std::vector<std::string>& out_members,
                             std::string& out_error) {
    out_members.clear();
    out_error.clear();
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

    std::size_t cur = cd_off;
    const std::size_t cd_end = static_cast<std::size_t>(cd_off) + cd_size;
    std::uint64_t total_out = 0;
    std::map<std::string, bool> seen_names;

    for (std::uint16_t idx = 0; idx < entry_count; ++idx) {
        if (cur + 46u > cd_end || rd_u32(zip.data() + cur) != 0x02014b50u) {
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
            out_error = "zip_truncated_cd_entry";
            return false;
        }
        const std::string_view name(reinterpret_cast<const char*>(zip.data() + cur + 46u), name_len);
        cur += 46u + name_len + extra_len + comment_len;

        if (!name.empty() && name.back() == '/') {
            const std::string_view dir_prefix = name.substr(0, name.size() - 1u);
            if (comp_sz != 0u || uncomp_sz != 0u || !is_safe_zip_entry_path(dir_prefix)) {
                out_error = "zip_unsafe_path";
                return false;
            }
            if (seen_names.count(std::string(name))) {
                out_error = "zip_duplicate_entry";
                return false;
            }
            seen_names[std::string(name)] = true;
            continue;
        }
        if (!is_safe_zip_entry_path(name)) {
            out_error = "zip_unsafe_path";
            return false;
        }
        if (seen_names.count(std::string(name))) {
            out_error = "zip_duplicate_entry";
            return false;
        }
        seen_names[std::string(name)] = true;
        if (!is_allowlisted_member(name)) continue;  // Strictly ignore non-allowlisted files.

        if ((flags & 1u) != 0u) {
            out_error = "zip_encrypted_entry";
            return false;
        }
        if (!uncomp_sz || uncomp_sz > kMaxEntryBytes || total_out + uncomp_sz > kMaxTotalExtractBytes) {
            out_error = "zip_size_limit";
            return false;
        }
        if (static_cast<std::size_t>(local_off) + 30u > zip.size() ||
            rd_u32(zip.data() + local_off) != 0x04034b50u) {
            out_error = "zip_bad_local_header";
            return false;
        }
        const std::uint16_t l_name = rd_u16(zip.data() + local_off + 26);
        const std::uint16_t l_extra = rd_u16(zip.data() + local_off + 28);
        const std::size_t data_off = static_cast<std::size_t>(local_off) + 30u + l_name + l_extra;
        if (data_off > zip.size() || comp_sz > zip.size() - data_off) {
            out_error = "zip_truncated_data";
            return false;
        }

        std::vector<unsigned char> payload;
        if (method == 0u) {
            if (comp_sz != uncomp_sz) {
                out_error = "zip_stored_size_mismatch";
                return false;
            }
            payload.assign(zip.data() + data_off, zip.data() + data_off + comp_sz);
        } else if (method == 8u) {
            if (!inflate_rfc1951(zip.data() + data_off, comp_sz, uncomp_sz, payload)) {
                out_error = "zip_inflate_failed";
                return false;
            }
        } else {
            out_error = "zip_unsupported_method";
            return false;
        }
        if (crc32_update(0u, payload.data(), payload.size()) != crc_exp) {
            out_error = "zip_crc_mismatch";
            return false;
        }

        const std::wstring wrel = utf8_to_wide(name);
        if (wrel.empty()) {
            out_error = "zip_bad_utf8_name";
            return false;
        }
        const std::filesystem::path dst = staging_dir / wrel;
        DWORD werr = 0;
        if (!write_file_bytes(dst, payload.data(), payload.size(), werr)) {
            out_error = "zip_write_failed";
            return false;
        }

        // If SHA256SUMS.txt lists this member individually, enforce exact match (and reject conflicts).
        if (!sums_text.empty()) {
            std::string expected_hex;
            const SumsMatch sm = parse_sha256sums_impl(sums_text, name, expected_hex);
            if (sm == SumsMatch::Conflict) {
                DeleteFileW(dst.c_str());
                out_error = "member_sha256_conflict";
                return false;
            }
            if (sm == SumsMatch::Matched) {
                char actual_hex[65]{};
                if (!compute_file_sha256(dst, actual_hex) || expected_hex != actual_hex) {
                    DeleteFileW(dst.c_str());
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
                         DWORD& out_win32_err) {
    out_error.clear();
    out_win32_err = 0;
    if (members.empty()) {
        out_error = "empty_member_list";
        return false;
    }
    for (const auto& rel : members) {
        if (!is_safe_zip_entry_path(rel) || !is_allowlisted_member(rel)) {
            out_error = "non_allowlisted_member";
            return false;
        }
        if (!std::filesystem::is_regular_file(staging_dir / utf8_to_wide(rel))) {
            out_error = "missing_staged_file";
            return false;
        }
    }

    // Never combine a new host with missing or stale plugin DLL/manifest pairs.
    for (const char* member : kAllowlistedMembers) {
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

    // Phase 1: Backup every existing target file before modifying anything.
    for (const auto& rel : members) {
        const std::wstring wrel = utf8_to_wide(rel);
        const std::filesystem::path staged = staging_dir / wrel;
        const std::filesystem::path target = bin_dir / wrel;
        const std::filesystem::path backup = backup_dir / wrel;
        const bool resource = rel.starts_with("V3Performance/content_packs/");
        if (resource || rel.starts_with("V3Performance/plugins/")) {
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
        AppliedEntry ae{staged, target, backup, {}, false, rel == "V3Performance/Play.exe", false};
        if (std::filesystem::exists(target)) {
            std::filesystem::create_directories(backup.parent_path(), ec);
            if (!CopyFileW(target.c_str(), backup.c_str(), FALSE)) {
                out_win32_err = GetLastError();
                out_error = "backup_copy_failed";
                return false;
            }
            ae.existed = true;
            if (resource && !preserve_resource(backup, staged, bin_dir / L"V3Performance")) {
                out_error = "resource_backup_failed";
                return false;
            }
        }
        backed_up.push_back(std::move(ae));
    }

    // Phase 2: Atomic swap with full rollback on any failure.
    std::size_t applied_count = 0;
    auto rollback = [&]() {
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

    std::filesystem::remove_all(backup_dir, ec);
    std::filesystem::remove_all(staging_dir, ec);
    return true;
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
    std::string current_version;
    std::string expected_game_version;
    HANDLE thread = nullptr;
    HANDLE mutex = nullptr;
    std::atomic<bool> ready{false};
    std::string remote_tag;
    std::string proxy_label;
    std::vector<std::string> members;
};

namespace {

DWORD WINAPI updater_thread_proc(LPVOID param) {
    auto* job = static_cast<UpdateJob*>(param);
    WinHttpApi api{};
    if (!api.load()) return 0;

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
        const std::uint32_t rem = remaining_ms();
        if (rem < 200u) break;
        const std::uint32_t per_try = std::min<std::uint32_t>(rem, 1500u);
        if (http_get_https(api, proxy, kLatestReleaseApiUrl, true, kMaxApiBytes, per_try, api_body)) {
            chosen = proxy;
            got_api = true;
            break;
        }
    }
    if (!got_api) {
        for (std::uint16_t port : kCommonProxyPorts) {
            const std::uint32_t rem = remaining_ms();
            if (rem < kLocalProxyProbeMs) break;
            if (!probe_local_proxy_port(port, kLocalProxyProbeMs)) continue;
            const std::uint32_t rem2 = remaining_ms();
            if (rem2 < 200u) break;
            ProxySpec local{};
            local.direct = false;
            local.server = L"127.0.0.1:" + std::to_wstring(port);
            local.safe_label = "local_port:" + std::to_string(port);
            if (http_get_https(api, local, kLatestReleaseApiUrl, true, kMaxApiBytes,
                               std::min<std::uint32_t>(rem2, 1200u), api_body)) {
                chosen = local;
                got_api = true;
                break;
            }
        }
    }
    if (!got_api) return 0;  // Silent offline exit within <= 4 s budget.

    ReleaseMetadata meta{};
    if (!parse_release_metadata(
            std::string_view(reinterpret_cast<const char*>(api_body.data()), api_body.size()),
            job->expected_game_version, meta)) {
        return 0;
    }
    if (!is_newer_version(meta.tag_name, job->current_version)) return 0;

    // Download SHA256SUMS.txt + ZIP using the working proxy (longer download timeout).
    std::vector<unsigned char> sums_body;
    std::vector<unsigned char> zip_body;
    if (!http_get_https(api, chosen, meta.sums_url, false, kMaxSumsBytes, 15000u, sums_body) ||
        !http_get_https(api, chosen, meta.zip_url, false, kMaxZipBytes, 45000u, zip_body)) {
        append_updater_log(job->play_dir, "download_failed",
                           "tag=" + meta.tag_name + " via=" + chosen.safe_label);
        return 0;
    }
    const std::string_view sums_text(reinterpret_cast<const char*>(sums_body.data()), sums_body.size());
    std::string expected_zip_sha;
    if (!parse_sha256sums(sums_text, meta.zip_name, expected_zip_sha)) {
        append_updater_log(job->play_dir, "sums_missing_zip", "tag=" + meta.tag_name);
        return 0;
    }

    const std::filesystem::path staging = job->play_dir / L".update_staging";
    std::error_code ec;
    std::filesystem::remove_all(staging, ec);
    ec.clear();
    std::filesystem::create_directories(staging, ec);
    const std::filesystem::path zip_path = staging / L"package.zip";
    DWORD werr = 0;
    if (!write_file_bytes(zip_path, zip_body.data(), zip_body.size(), werr)) {
        append_updater_log(job->play_dir, "stage_write_failed", "tag=" + meta.tag_name);
        return 0;
    }
    char actual_zip_sha[65]{};
    if (!compute_file_sha256(zip_path, actual_zip_sha) || expected_zip_sha != actual_zip_sha) {
        std::filesystem::remove_all(staging, ec);
        append_updater_log(job->play_dir, "zip_sha256_mismatch", "tag=" + meta.tag_name);
        return 0;
    }

    std::vector<std::string> members;
    std::string extract_err;
    if (!extract_allowlisted_zip(zip_path, staging, sums_text, members, extract_err)) {
        std::filesystem::remove_all(staging, ec);
        append_updater_log(job->play_dir, "extract_failed",
                           "tag=" + meta.tag_name + " err=" + extract_err);
        return 0;
    }
    DeleteFileW(zip_path.c_str());

    job->remote_tag = meta.tag_name;
    job->proxy_label = chosen.safe_label;
    job->members = std::move(members);
    job->ready.store(true, std::memory_order_release);
    return 0;
}

}  // namespace

UpdateJob* start_background_check(const std::filesystem::path& bin_dir,
                                  const std::filesystem::path& play_dir,
                                  bool cli_no_update,
                                  const char* current_version,
                                  const char* expected_game_version) {
    if (!is_auto_update_enabled(play_dir, cli_no_update)) return nullptr;
    if (!current_version || !expected_game_version) return nullptr;

    const std::wstring mtx_name = updater_mutex_name(bin_dir);
    HANDLE mtx = CreateMutexW(nullptr, FALSE, mtx_name.c_str());
    if (!mtx) return nullptr;
    if (WaitForSingleObject(mtx, 0u) != WAIT_OBJECT_0) {
        CloseHandle(mtx);
        return nullptr;  // Another updater instance is already active for this install.
    }

    auto* job = new (std::nothrow) UpdateJob{};
    if (!job) {
        ReleaseMutex(mtx);
        CloseHandle(mtx);
        return nullptr;
    }
    job->bin_dir = bin_dir;
    job->play_dir = play_dir;
    job->current_version = current_version;
    job->expected_game_version = expected_game_version;
    job->mutex = mtx;
    job->thread = CreateThread(nullptr, 0, &updater_thread_proc, job, 0, nullptr);
    if (!job->thread) {
        ReleaseMutex(mtx);
        CloseHandle(mtx);
        delete job;
        return nullptr;
    }
    return job;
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
        const std::uint64_t wait_deadline = GetTickCount64() + handle_wait_ms;
        while (GetTickCount64() < wait_deadline) {
            if (!is_same_dir_game_running(game_exe) &&
                target_files_unlocked(job->bin_dir, job->members)) {
                break;
            }
            Sleep(100u);
        }
        if (is_same_dir_game_running(game_exe)) {
            append_updater_log(job->play_dir, "deferred_game_running",
                               "from=" + job->current_version + " to=" + job->remote_tag);
            return;
        }
        std::string err;
        DWORD win32_err = 0;
        const std::filesystem::path staging = job->play_dir / L".update_staging";
        const std::filesystem::path backup = job->play_dir / L".update_backup";
        if (apply_staged_update(job->bin_dir, staging, backup, job->members, err, win32_err)) {
            append_updater_log(
                job->play_dir, "updated",
                "from=" + job->current_version + " to=" + job->remote_tag +
                    " files=" + std::to_string(job->members.size()) +
                    " via=" + job->proxy_label +
                    " note=multiplayer_sync_required");
        } else {
            append_updater_log(
                job->play_dir, "rollback_after_error",
                "from=" + job->current_version + " to=" + job->remote_tag +
                    " err=" + err + " win32=" + std::to_string(win32_err));
        }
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
    if (job->mutex) {
        ReleaseMutex(job->mutex);
        CloseHandle(job->mutex);
    }
    delete job;
}

}  // namespace v3::updater
