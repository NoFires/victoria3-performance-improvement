#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace v3::log_filter {

// Verified Victoria 3 1.15.3 RVA (base 0x140000000): spdlog::logger::sink_it_.
inline constexpr std::uintptr_t kRvaLoggerSinkIt = 0x43fde70u;

// Unique 24-byte prologue signature (cnt=1 in .text of 1.15.3).
inline constexpr char kSigLoggerSinkIt[] =
    "\x48\x89\x5c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x56\x41\x57\x48\x81\xec\x10\x01\x00\x00\x48\x8b";

inline constexpr std::size_t kTableSlots = 2048u; // power of two
inline constexpr std::size_t kTableMask = kTableSlots - 1u;
inline constexpr std::uint32_t kDefaultKeepCount = 5u;
inline constexpr std::uint32_t kMaxKeepCount = 64u;
inline constexpr std::uint32_t kDefaultSummaryInterval = 500u;
inline constexpr std::uint32_t kMaxSummaryInterval = 1000000u;
inline constexpr std::uint64_t kDefaultWindowResetMs = 60000ULL;
inline constexpr std::size_t kMaxPayloadHashBytes = 4096u;
inline constexpr std::size_t kMaxFileHashBytes = 256u;
inline constexpr std::size_t kMaxLoggerHashBytes = 128u;
inline constexpr std::size_t kMaxSummaryPayload = 240u;

// Verified spdlog::details::log_msg layout from 0x43f5440 (1.15.3, sizeof == 0x60).
struct StringView {
    const char* data;
    std::size_t size;
};
static_assert(sizeof(StringView) == 16);

struct SourceLoc {
    const char* filename;
    std::int32_t line;
    std::int32_t pad_;
    const char* funcname;
};
static_assert(sizeof(SourceLoc) == 24);

struct LogMsg {
    StringView logger_name;        // +0x00
    std::int32_t level;            // +0x10 (0=trace..3=warn,4=err,5=critical,6=off)
    std::int32_t pad_14_;          // +0x14
    std::int64_t time;             // +0x18
    std::size_t thread_id;         // +0x20
    std::size_t color_range_start; // +0x28
    std::size_t color_range_end;   // +0x30
    SourceLoc source;              // +0x38
    StringView payload;            // +0x50
};
static_assert(sizeof(LogMsg) == 0x60);
static_assert(offsetof(LogMsg, level) == 0x10);
static_assert(offsetof(LogMsg, source) == 0x38);
static_assert(offsetof(LogMsg, payload) == 0x50);

inline constexpr std::int32_t kLevelCritical = 5;

struct Config {
    bool enabled = true;
    std::uint32_t keep_count = kDefaultKeepCount;
    std::uint32_t summary_interval = kDefaultSummaryInterval;
    std::uint64_t window_reset_ms = kDefaultWindowResetMs;
};

struct DedupKey {
    std::uint64_t payload_hash = 0;
    std::uint64_t file_hash = 0;
    std::uint64_t logger_hash = 0;
    std::uint32_t payload_len = 0;
    std::int32_t line = 0;
    std::int32_t level = 0;
    std::int32_t pad_ = 0;

    bool operator==(const DedupKey& o) const noexcept {
        return payload_hash == o.payload_hash &&
               file_hash == o.file_hash &&
               logger_hash == o.logger_hash &&
               payload_len == o.payload_len &&
               line == o.line &&
               level == o.level;
    }
};

struct Slot {
    DedupKey key{};
    std::uint64_t last_seen_ms = 0;
    std::uint32_t seen_in_window = 0;
    std::uint32_t suppressed_in_window = 0;
    std::uint32_t error_row = 0;
    std::uint8_t occupied = 0;
};

enum class Action : std::uint8_t {
    PassExempt = 0,
    PassKeep = 1,
    Suppress = 2,
    EmitSummary = 3,
};

struct Decision {
    Action action = Action::PassExempt;
    std::uint64_t suppressed_count = 0;
    Slot* slot = nullptr; // valid only under the caller's filter lock
};

struct Stats {
    std::uint64_t seen = 0;
    std::uint64_t kept = 0;
    std::uint64_t suppressed = 0;
    std::uint64_t summaries = 0;
    std::uint64_t exempt = 0;
    std::uint64_t evictions = 0;
};

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline std::uint32_t parse_clamped_u32(const char* value, std::uint32_t fallback,
                                       std::uint32_t min_val, std::uint32_t max_val) noexcept {
    if (!value || value[0] == '\0') return fallback;
    std::uint64_t acc = 0;
    for (const char* p = value; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return fallback;
        acc = acc * 10u + static_cast<unsigned>(*p - '0');
        if (acc > max_val) return max_val;
    }
    if (acc < min_val) return min_val;
    return static_cast<std::uint32_t>(acc);
}

inline unsigned char to_lower_ascii(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

inline bool is_alpha_ascii(unsigned char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

inline bool contains_icase(const char* haystack, std::size_t hlen,
                           const char* needle, std::size_t nlen) noexcept {
    if (!haystack || !needle || nlen == 0u || hlen < nlen) return false;
    const std::size_t limit = hlen - nlen;
    for (std::size_t i = 0; i <= limit; ++i) {
        std::size_t j = 0;
        while (j < nlen &&
               to_lower_ascii(static_cast<unsigned char>(haystack[i + j])) ==
                   static_cast<unsigned char>(needle[j])) {
            ++j;
        }
        if (j == nlen) return true;
    }
    return false;
}

// Match ASCII token "oos" only when not bordered by ASCII letters (avoids "choose"/"boost"/"loose").
inline bool contains_oos_token_icase(const char* s, std::size_t len) noexcept {
    if (!s || len < 3u) return false;
    const std::size_t limit = len - 3u;
    for (std::size_t i = 0; i <= limit; ++i) {
        const bool left_ok = (i == 0u) || !is_alpha_ascii(static_cast<unsigned char>(s[i - 1u]));
        if (!left_ok) continue;
        if (to_lower_ascii(static_cast<unsigned char>(s[i])) == 'o' &&
            to_lower_ascii(static_cast<unsigned char>(s[i + 1u])) == 'o' &&
            to_lower_ascii(static_cast<unsigned char>(s[i + 2u])) == 's') {
            const bool right_ok = (i + 3u == len) ||
                                  !is_alpha_ascii(static_cast<unsigned char>(s[i + 3u]));
            if (right_ok) return true;
        }
    }
    return false;
}

inline bool is_exempt(const LogMsg& msg) noexcept {
    // Always preserve critical/off records and invalid level/payload shapes.
    // Non-critical err(4) spam (e.g., mod script/VFS floods into error.log) is deduped unless matched below.
    if (msg.level < 0 || msg.level >= kLevelCritical) return true;
    if (!msg.payload.data || msg.payload.size == 0u) return true;
    // A truncated key can hide distinct messages or a sync/fatal marker in the suffix.
    if (msg.payload.size > kMaxPayloadHashBytes || msg.logger_name.size > kMaxLoggerHashBytes) return true;

    const char* file = msg.source.filename;
    if (file != nullptr) {
        std::size_t n = 0;
        while (n < kMaxFileHashBytes && file[n] != '\0') ++n;
        if (file[n] != '\0' ||
            contains_icase(file, n, "synchronizationmanager.cpp", 26u) ||
            contains_icase(file, n, "jominiapplication.cpp", 21u)) {
            return true;
        }
    }

    if (msg.logger_name.data != nullptr && msg.logger_name.size > 0u) {
        const std::size_t n = msg.logger_name.size;
        if (contains_icase(msg.logger_name.data, n, "sync", 4u) ||
            contains_oos_token_icase(msg.logger_name.data, n)) {
            return true;
        }
    }

    const std::size_t plen = msg.payload.size;
    if (contains_icase(msg.payload.data, plen, "out of sync", 11u) ||
        contains_oos_token_icase(msg.payload.data, plen) ||
        contains_icase(msg.payload.data, plen, "processing tick:", 16u) ||
        contains_icase(msg.payload.data, plen, "critical", 8u) ||
        contains_icase(msg.payload.data, plen, "fatal", 5u)) {
        return true;
    }

    return false;
}

inline std::uint64_t fnv1a_bytes(const char* data, std::size_t len, std::size_t max_len) noexcept {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    if (!data) return h;
    const std::size_t n = len < max_len ? len : max_len;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= static_cast<unsigned char>(data[i]);
        h *= 0x100000001b3ULL;
    }
    return h;
}

inline std::uint64_t fnv1a_cstr(const char* s, std::size_t max_len) noexcept {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    if (!s) return h;
    for (std::size_t i = 0; i < max_len && s[i] != '\0'; ++i) {
        h ^= static_cast<unsigned char>(s[i]);
        h *= 0x100000001b3ULL;
    }
    return h;
}

inline DedupKey make_key(const LogMsg& msg) noexcept {
    DedupKey k{};
    k.payload_hash = fnv1a_bytes(msg.payload.data, msg.payload.size, kMaxPayloadHashBytes);
    k.file_hash = fnv1a_cstr(msg.source.filename, kMaxFileHashBytes);
    k.logger_hash = fnv1a_bytes(msg.logger_name.data, msg.logger_name.size, kMaxLoggerHashBytes);
    k.payload_len = static_cast<std::uint32_t>(
        msg.payload.size > 0xffffffffULL ? 0xffffffffULL : msg.payload.size);
    k.line = msg.source.line;
    k.level = msg.level;
    return k;
}

inline std::size_t slot_index(const DedupKey& k) noexcept {
    std::uint64_t h = k.payload_hash ^
                      (k.file_hash * 0x9e3779b97f4a7c15ULL) ^
                      (k.logger_hash * 0xbf58476d1ce4e5b9ULL) ^
                      (static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.line)) << 32) ^
                      (static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.level)) << 16) ^
                      k.payload_len;
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    return static_cast<std::size_t>(h) & kTableMask;
}

// Pure fixed-memory table (zero constructors, zero heap allocations, safe as static BSS).
struct FilterState {
    Slot slots[kTableSlots];
    Stats stats;

    void reset() noexcept {
        for (auto& s : slots) {
            s.key = DedupKey{};
            s.last_seen_ms = 0u;
            s.seen_in_window = 0u;
            s.suppressed_in_window = 0u;
            s.error_row = 0u;
            s.occupied = 0u;
        }
        stats = Stats{};
    }

    Decision record(const LogMsg& msg, std::uint64_t now_ms, const Config& cfg) noexcept {
        ++stats.seen;
        if (!cfg.enabled || is_exempt(msg)) {
            ++stats.exempt;
            return {Action::PassExempt, 0u};
        }

        const DedupKey key = make_key(msg);
        Slot& slot = slots[slot_index(key)];
        const bool same_key = (slot.occupied != 0u) && (slot.key == key);
        const bool expired = same_key && cfg.window_reset_ms > 0u &&
                             now_ms >= slot.last_seen_ms &&
                             (now_ms - slot.last_seen_ms) >= cfg.window_reset_ms;

        if (!same_key || expired) {
            if (slot.occupied != 0u && !same_key) ++stats.evictions;
            slot.key = key;
            slot.last_seen_ms = now_ms;
            slot.seen_in_window = 1u;
            slot.suppressed_in_window = 0u;
            slot.error_row = 0u;
            slot.occupied = 1u;
            ++stats.kept;
            return {Action::PassKeep, 0u, &slot};
        }

        slot.last_seen_ms = now_ms;
        if (slot.seen_in_window < cfg.keep_count) {
            ++slot.seen_in_window;
            ++stats.kept;
            return {Action::PassKeep, 0u, &slot};
        }

        ++slot.suppressed_in_window;
        ++stats.suppressed;
        if (cfg.summary_interval > 0u &&
            (slot.suppressed_in_window % cfg.summary_interval) == 0u) {
            ++stats.summaries;
            return {Action::EmitSummary, slot.suppressed_in_window, &slot};
        }
        return {Action::Suppress, slot.suppressed_in_window, &slot};
    }
};

inline std::size_t format_summary_payload(char* out, std::size_t cap,
                                          std::uint64_t suppressed_count,
                                          const StringView& orig_payload) noexcept {
    if (!out || cap == 0u) return 0u;
    std::size_t snippet_len = 0u;
    char snippet[128]{};
    if (orig_payload.data && orig_payload.size > 0u) {
        const std::size_t lim = orig_payload.size < (sizeof(snippet) - 1u)
                                    ? orig_payload.size
                                    : (sizeof(snippet) - 1u);
        for (std::size_t i = 0; i < lim; ++i) {
            const unsigned char ch = static_cast<unsigned char>(orig_payload.data[i]);
            snippet[i] = (ch == '\r' || ch == '\n' || ch == '\t') ? ' ' : static_cast<char>(ch);
        }
        snippet_len = lim;
    }
    const int n = std::snprintf(
        out, cap,
        "[v3perf log_filter] suppressed=%llu dup(s) (%.*s)",
        static_cast<unsigned long long>(suppressed_count),
        static_cast<int>(snippet_len), snippet);
    if (n <= 0) {
        out[0] = '\0';
        return 0u;
    }
    const std::size_t len = static_cast<std::size_t>(n);
    return len >= cap ? (cap - 1u) : len;
}

inline std::size_t format_diag(char* buf, std::size_t cap,
                               unsigned enabled, const Config& cfg,
                               const Stats& st) noexcept {
    if (!buf || !cap) return 0u;
    const int n = std::snprintf(
        buf, cap,
        "[log_filter] enabled=%u keep=%u summary=%u seen=%llu kept=%llu "
        "suppressed=%llu summaries=%llu exempt=%llu evictions=%llu\n",
        enabled, cfg.keep_count, cfg.summary_interval,
        static_cast<unsigned long long>(st.seen),
        static_cast<unsigned long long>(st.kept),
        static_cast<unsigned long long>(st.suppressed),
        static_cast<unsigned long long>(st.summaries),
        static_cast<unsigned long long>(st.exempt),
        static_cast<unsigned long long>(st.evictions));
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0u;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable);
std::size_t summary(char* buf, std::size_t cap);

} // namespace v3::log_filter
