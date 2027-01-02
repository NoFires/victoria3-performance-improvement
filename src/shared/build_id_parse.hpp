#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace v3::diag {

constexpr const char* kPatchVersion = "v0.6.0";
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

constexpr bool is_fatal_exception_code(uint32_t code) noexcept {
    switch (code) {
        case 0xC0000005u: // EXCEPTION_ACCESS_VIOLATION
        case 0xC0000006u: // EXCEPTION_IN_PAGE_ERROR
        case 0xC000001Du: // EXCEPTION_ILLEGAL_INSTRUCTION
        case 0xC000008Cu: // EXCEPTION_ARRAY_BOUNDS_EXCEEDED
        case 0xC0000094u: // EXCEPTION_INT_DIVIDE_BY_ZERO
        case 0xC0000096u: // EXCEPTION_PRIV_INSTRUCTION
        case 0xC00000FDu: // EXCEPTION_STACK_OVERFLOW
        case 0xC0000374u: // STATUS_HEAP_CORRUPTION
        case 0xC0000409u: // STATUS_STACK_BUFFER_OVERRUN
            return true;
        default:
            return false;
    }
}

constexpr const char* exception_code_name(uint32_t code) noexcept {
    switch (code) {
        case 0xC0000005u: return "ACCESS_VIOLATION";
        case 0xC0000006u: return "IN_PAGE_ERROR";
        case 0xC000001Du: return "ILLEGAL_INSTRUCTION";
        case 0xC000008Cu: return "ARRAY_BOUNDS_EXCEEDED";
        case 0xC0000094u: return "INT_DIVIDE_BY_ZERO";
        case 0xC0000096u: return "PRIV_INSTRUCTION";
        case 0xC00000FDu: return "STACK_OVERFLOW";
        case 0xC0000374u: return "HEAP_CORRUPTION";
        case 0xC0000409u: return "STACK_BUFFER_OVERRUN";
        default: return "OTHER";
    }
}

inline bool iequals_ascii(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

inline bool is_v3perf_module_name(const char* basename, bool external_loader = false) noexcept {
    return iequals_ascii(basename, "V3TaskQueue.dll") ||
           iequals_ascii(basename, "V3Performance.dll") ||
           iequals_ascii(basename, "V3Scheduler.dll") ||
           iequals_ascii(basename, "V3Memory.dll") ||
           iequals_ascii(basename, "V3ModFramework.dll") ||
           iequals_ascii(basename, "v3_scheduler.dll") ||
           iequals_ascii(basename, "v3_memory.dll") ||
           iequals_ascii(basename, "v3_simulation.dll") ||
           iequals_ascii(basename, "v3_rendering.dll") ||
           iequals_ascii(basename, "v3_diagnostics.dll") ||
           iequals_ascii(basename, external_loader ? "V3PerformanceLoader.dll" : "version.dll");
}

inline size_t format_runtime_counters(char* out, size_t cap,
                                      const unsigned long long task[19],
                                      const unsigned long long extra[43]) noexcept {
    if (!out || cap == 0 || !task || !extra) return 0;
    const int n = std::snprintf(
        out, cap,
        "frames_paced=%llu frames_rendered=%llu wake_hits=%llu labels_avoided=%llu yield_skips=%llu\n"
        "astar_hits=%llu astar_fallbacks=%llu qual_hits=%llu diplo_hits=%llu direct_lookups=%llu\n"
        "naval_skips=%llu map430_skips=%llu marker_hits=%llu gui_hits=%llu gui_misses=%llu\n"
        "waits=%llu pause_cap=%llu mod_changes=%llu price_changes=%llu market_changes=%llu constr_changes=%llu save_compacts=%llu\n"
        "trade_treaty_hits=%llu trade_cap_hits=%llu mc_states=%llu mc_fallbacks=%llu mc_moves=%llu mc_ef070=%llu\n"
        "gui_upd_skips=%llu gui_upd_runs=%llu cnpm_calls=%llu cnpm_pops=%llu\n"
        "mkt_10434d0_hits=%llu mkt_10434d0_fb=%llu mkt_c89450_hits=%llu mkt_c89450_fb=%llu "
        "sup_astar_hits=%llu sup_astar_fb=%llu sup_sr_hits=%llu sup_sr_misses=%llu\n"
        "pop_ig_hits=%llu pop_ig_fb=%llu pop_mov_hits=%llu pop_mov_fb=%llu "
        "qev_o1_hits=%llu qev_owner_scans=%llu qev_dda_memo=%llu qev_1867_hits=%llu qev_valid_flips=%llu\n",
        extra[0], extra[1], extra[2], extra[3], extra[6],
        extra[12], extra[13], extra[14], extra[5], extra[15],
        extra[7], extra[8], extra[9], extra[10], extra[11],
        task[3], task[4], task[15], task[17], task[18], extra[4], task[0],
        extra[16], extra[17], extra[18], extra[19], extra[20], extra[21],
        extra[22], extra[23], extra[24], extra[25],
        extra[26], extra[27], extra[28], extra[29],
        extra[30], extra[31], extra[32], extra[33],
        extra[34], extra[35], extra[36], extra[37],
        extra[38], extra[39], extra[40], extra[41], extra[42]);
    if (n <= 0) return 0;
    return static_cast<size_t>(n) >= cap ? (cap - 1) : static_cast<size_t>(n);
}

inline bool has_taskthreads_arg(const wchar_t* cmdline) noexcept {
    if (!cmdline) return false;
    constexpr const char kKey[] = "taskthreads";
    constexpr size_t kKeyLen = sizeof(kKey) - 1;
    bool in_quotes = false;
    bool at_token = true;
    for (size_t i = 0; cmdline[i] != L'\0'; ++i) {
        const wchar_t c = cmdline[i];
        if (c == L'"') {
            in_quotes = !in_quotes;
            at_token = false;
            continue;
        }
        if (!in_quotes && (c == L' ' || c == L'\t')) {
            at_token = true;
            continue;
        }
        if (!in_quotes && at_token && c == L'-') {
            size_t p = i + 1;
            if (cmdline[p] == L'-') ++p;
            bool match = true;
            for (size_t j = 0; j < kKeyLen; ++j) {
                wchar_t wc = cmdline[p + j];
                if (wc >= L'A' && wc <= L'Z') wc = static_cast<wchar_t>(wc - L'A' + L'a');
                if (wc != static_cast<wchar_t>(kKey[j])) {
                    match = false;
                    break;
                }
            }
            if (match) {
                const wchar_t next = cmdline[p + kKeyLen];
                if (next == L'\0' || next == L' ' || next == L'\t' || next == L'=') {
                    return true;
                }
            }
        }
        at_token = false;
    }
    return false;
}

inline bool format_taskthreads_cmdline(const wchar_t* orig, unsigned rec,
                                       wchar_t* out, size_t cap) noexcept {
    if (!orig || !out || cap == 0 || rec < 4u || has_taskthreads_arg(orig)) return false;
    size_t len = 0;
    while (orig[len] != L'\0') {
        if (len + 1 >= cap) return false;
        ++len;
    }
    wchar_t digits[16]{};
    size_t d = 0;
    unsigned v = rec;
    do {
        digits[d++] = static_cast<wchar_t>(L'0' + (v % 10u));
        v /= 10u;
    } while (v != 0u && d < 16);
    constexpr const wchar_t kPrefix[] = L" -taskthreads=";
    constexpr size_t kPrefixLen = (sizeof(kPrefix) / sizeof(wchar_t)) - 1;
    if (len + kPrefixLen + d + 1 > cap) return false;
    for (size_t i = 0; i < len; ++i) out[i] = orig[i];
    for (size_t i = 0; i < kPrefixLen; ++i) out[len + i] = kPrefix[i];
    for (size_t i = 0; i < d; ++i) out[len + kPrefixLen + i] = digits[d - 1 - i];
    out[len + kPrefixLen + d] = L'\0';
    return true;
}

} // namespace v3::diag
