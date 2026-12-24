#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace v3::diag {

constexpr const char* kPatchVersion = "v0.3.1";
constexpr uint64_t kExpectedExeSize = 100431480ULL;
constexpr const char* kExpectedExeSha256 =
    "e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25";

struct PeSummary {
    bool valid = false;
    uint16_t machine = 0;
    uint32_t timestamp = 0;
    uint32_t image_size = 0;
    uint32_t checksum = 0;
};

inline void bytes_to_hex(const uint8_t* bytes, size_t count, char* out) noexcept {
    static constexpr char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < count; ++i) {
        out[i * 2] = kHex[(bytes[i] >> 4) & 0x0fu];
        out[i * 2 + 1] = kHex[bytes[i] & 0x0fu];
    }
    out[count * 2] = '\0';
}

inline PeSummary parse_pe_summary(const uint8_t* data, size_t size) noexcept {
    PeSummary out{};
    if (!data || size < 0x40) return out;
    if (data[0] != 'M' || data[1] != 'Z') return out;
    uint32_t pe_off = 0;
    std::memcpy(&pe_off, data + 0x3c, sizeof(pe_off));
    if (pe_off < 0x40 || static_cast<size_t>(pe_off) + 24 > size) return out;
    if (data[pe_off] != 'P' || data[pe_off + 1] != 'E' ||
        data[pe_off + 2] != 0 || data[pe_off + 3] != 0) {
        return out;
    }
    const size_t coff = static_cast<size_t>(pe_off) + 4;
    uint16_t opt_size = 0;
    std::memcpy(&out.machine, data + coff + 0, sizeof(out.machine));
    std::memcpy(&out.timestamp, data + coff + 4, sizeof(out.timestamp));
    std::memcpy(&opt_size, data + coff + 16, sizeof(opt_size));
    out.valid = true;
    const size_t opt = coff + 20;
    if (opt_size >= 68 && opt + 68 <= size) {
        uint16_t magic = 0;
        std::memcpy(&magic, data + opt, sizeof(magic));
        if (magic == 0x10bu || magic == 0x20bu) {
            std::memcpy(&out.image_size, data + opt + 56, sizeof(out.image_size));
            std::memcpy(&out.checksum, data + opt + 64, sizeof(out.checksum));
        }
    }
    return out;
}

inline std::string extract_json_string(const std::string& json, const char* key) {
    if (!key || !*key) return {};
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string::npos) {
        pos += needle.size();
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' ||
                                     json[pos] == '\r' || json[pos] == '\n')) {
            ++pos;
        }
        if (pos >= json.size() || json[pos] != ':') continue;
        ++pos;
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' ||
                                     json[pos] == '\r' || json[pos] == '\n')) {
            ++pos;
        }
        if (pos >= json.size() || json[pos] != '"') continue;
        ++pos;
        std::string value;
        while (pos < json.size() && json[pos] != '"') {
            if (json[pos] == '\\' && pos + 1 < json.size()) {
                ++pos;
                value.push_back(json[pos]);
            } else if (static_cast<unsigned char>(json[pos]) >= 0x20u) {
                value.push_back(json[pos]);
            }
            ++pos;
            if (value.size() >= 128) break;
        }
        return value;
    }
    return {};
}

} // namespace v3::diag
