#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace v3::mp_gui_diag {

constexpr std::size_t kFirstDaysCap = 14;
constexpr std::size_t kTopSlowDaysCap = 8;
constexpr std::size_t kDayHistBuckets = 7;
constexpr std::size_t kLogRingCap = 64;
constexpr std::size_t kLogMsgMax = 192;
constexpr std::size_t kFreezeRingCap = 32;
constexpr std::size_t kOosMismatchCap = 16;
constexpr std::size_t kDisconnectCap = 8;
constexpr std::size_t kClickDropCap = 16;
constexpr std::size_t kMaxPdxMsgLen = 65536;
constexpr double kFreezeThresholdMs = 250.0;
constexpr double kAlertFreezeMs = 1500.0;
constexpr double kFreezeAlertCooldownMs = 15000.0;

// Hook bitmask bits for diag_hooks_mask (graceful per-hook degrade).
enum DiagHookBit : std::uint32_t {
    kHookPdxLog        = 1u << 0,
    kHookOosDetected   = 1u << 1,
    kHookOosDump       = 1u << 2,
    kHookNakamaFin     = 1u << 3,
    kHookNakamaHandle  = 1u << 4,
    kHookSteamP2PFail  = 1u << 5,
    kHookMpHostGate    = 1u << 6,
    kHookSessCmdExec   = 1u << 7,
    kHookHotjoinSer    = 1u << 8,
    kHookXferStart     = 1u << 9,
    kHookSteamSend     = 1u << 10,
    kHookInvScore167   = 1u << 11,
};

struct PdxStringView {
    const char* ptr = nullptr;
    std::uint32_t len = 0;
    std::uint8_t not_null_term = 0;
};

struct QevDiagInput {
    std::uint64_t on_0918e00_calls = 0;
    std::uint64_t on_0918e00_qpc_total = 0;
    std::uint64_t on_0918e00_qpc_max = 0;
    std::uint64_t mp_bypass_calls = 0;
    std::uint64_t tooltip_bypass_calls = 0;
    std::uint64_t ungated_08c60a0_calls = 0;
    std::uint64_t ungated_09649b0_calls = 0;
    std::uint64_t ungated_0dda1c0_calls = 0;
};

struct DayRecord {
    std::uint32_t day_index = 0;
    std::int32_t tick_hours = 0;
    double dur_ms = 0.0;
    double qev_0918_ms = 0.0;
    double inv_167fca0_ms = 0.0;
    double gfx_ms = 0.0;
    double sess_cmd_ms = 0.0;
    std::int32_t speed = -1;
    std::uint8_t mp_role = 0;
    std::uint32_t armed_frames = 0;
    std::uint32_t input_frames = 0;
    std::uint32_t tooltip_max = 0;
    std::uint32_t pdx_errs_delta = 0;
};

struct LogEntry {
    bool used = false;
    std::uint64_t key = 0;
    std::uint64_t hit_count = 0;
    std::int32_t line = 0;
    std::int32_t cat = 0;
    std::int32_t level = 0;
    std::int32_t first_tick_hours = 0;
    std::int32_t last_tick_hours = 0;
    char file[32]{};
    char msg[kLogMsgMax]{};
};

enum class FreezeKind : std::uint8_t {
    Gfx = 0,
    SessCmd = 1,
    HotjoinSer = 2,
    DayTick = 3,
};

inline const char* freeze_kind_name(FreezeKind k) noexcept {
    switch (k) {
        case FreezeKind::Gfx: return "gfx";
        case FreezeKind::SessCmd: return "sess_cmd";
        case FreezeKind::HotjoinSer: return "hotjoin_ser";
        case FreezeKind::DayTick: return "day_tick";
    }
    return "unknown";
}

struct FreezeEntry {
    double rel_s = 0.0;
    std::int32_t tick_hours = 0;
    FreezeKind kind = FreezeKind::Gfx;
    std::uint8_t mp_role = 0;
    std::uint8_t dirty_150 = 0;
    std::uint8_t recent_input = 0;
    double dur_ms = 0.0;
    std::uint32_t tooltip_cnt = 0;
};

struct OosMismatch {
    std::uint32_t idx = 0;
    std::uint32_t local_val = 0;
    std::uint32_t remote_val = 0;
    char cat[32]{};
};

struct OosReport {
    bool detected = false;
    double first_oos_rel_s = 0.0;
    std::uint32_t dump_count = 0;
    std::uint32_t sync_tick = 0;
    std::int32_t local_cnt = 0;
    std::int32_t remote_cnt = 0;
    std::uint32_t mismatch_count = 0;
    OosMismatch mismatches[kOosMismatchCap]{};
};

enum class DisconKind : std::uint8_t {
    NakamaFin = 0,
    NakamaHandle = 1,
    SteamP2PFail = 2,
};

inline const char* discon_kind_name(DisconKind k) noexcept {
    switch (k) {
        case DisconKind::NakamaFin: return "nakama_fin";
        case DisconKind::NakamaHandle: return "nakama_hdiscon";
        case DisconKind::SteamP2PFail: return "steam_p2p_fail";
    }
    return "unknown";
}

struct DisconnectEntry {
    double rel_s = 0.0;
    std::int32_t tick_hours = 0;
    DisconKind kind = DisconKind::NakamaFin;
    std::int32_t code = 0;
    std::uint32_t peer_hash = 0;
};

struct ClickDropEntry {
    std::uint32_t cmd_id = 0;
    std::uint64_t count = 0;
    std::int32_t last_tick_hours = 0;
};

inline double qpc_to_ms(std::uint64_t ticks, std::uint64_t qpf) noexcept {
    if (qpf == 0) return 0.0;
    return (static_cast<double>(ticks) * 1000.0) / static_cast<double>(qpf);
}

inline std::int32_t floor_div_24(std::int32_t hours) noexcept {
    if (hours >= 0) return hours / 24;
    return -(((-hours) + 23) / 24);
}

inline std::size_t day_hist_bucket(double dur_ms) noexcept {
    if (dur_ms < 250.0) return 0;
    if (dur_ms < 500.0) return 1;
    if (dur_ms < 1000.0) return 2;
    if (dur_ms < 2000.0) return 3;
    if (dur_ms < 5000.0) return 4;
    if (dur_ms < 15000.0) return 5;
    return 6;
}

inline const char* basename_of(const char* path) noexcept {
    if (!path) return "";
    const char* last = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '\\' || *p == '/') last = p + 1;
    }
    return last;
}

inline std::uint32_t fnv1a_32_str(const char* s, std::size_t max_len = 256) noexcept {
    std::uint32_t h = 2166136261u;
    if (!s) return h;
    for (std::size_t i = 0; i < max_len && s[i]; ++i) {
        h ^= static_cast<unsigned char>(s[i]);
        h *= 16777619u;
    }
    return h;
}

inline std::uint32_t fnv1a_32_u64(std::uint64_t v) noexcept {
    std::uint32_t h = 2166136261u;
    for (int i = 0; i < 8; ++i) {
        h ^= static_cast<unsigned char>((v >> (i * 8)) & 0xffu);
        h *= 16777619u;
    }
    return h;
}

inline std::uint64_t make_log_key(std::uint32_t file_hash, std::int32_t line,
                                  std::int32_t cat, std::int32_t level) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    auto mix = [&](std::uint32_t v) noexcept {
        for (int i = 0; i < 4; ++i) {
            h ^= static_cast<unsigned char>((v >> (i * 8)) & 0xffu);
            h *= 1099511628211ULL;
        }
    };
    mix(file_hash);
    mix(static_cast<std::uint32_t>(line));
    mix(static_cast<std::uint32_t>(cat));
    mix(static_cast<std::uint32_t>(level));
    return h;
}

inline bool ascii_ieq(char a, char b) noexcept {
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
    return a == b;
}

inline bool match_users_prefix(const char* s, std::size_t rem, char& sep_out) noexcept {
    if (rem < 7) return false;
    if (s[0] != '\\' && s[0] != '/') return false;
    if (!ascii_ieq(s[1], 'u') || !ascii_ieq(s[2], 's') ||
        !ascii_ieq(s[3], 'e') || !ascii_ieq(s[4], 'r') ||
        !ascii_ieq(s[5], 's')) {
        return false;
    }
    if (s[6] != '\\' && s[6] != '/') return false;
    sep_out = s[0];
    return true;
}

// Copies up to dst_cap-1 sanitized bytes from src[0..clamped_len), stripping CR/LF/control chars
// and redacting Windows user profile paths (\Users\<name>\ -> \Users\<user>\).
inline std::size_t sanitize_and_redact(char* dst, std::size_t dst_cap,
                                       const char* src, std::size_t src_len) noexcept {
    if (!dst || dst_cap == 0) return 0;
    dst[0] = '\0';
    if (!src || src_len == 0) return 0;
    if (src_len > kMaxPdxMsgLen) src_len = kMaxPdxMsgLen;

    std::size_t out = 0;
    const std::size_t limit = dst_cap - 1;
    std::size_t i = 0;
    while (i < src_len && out < limit) {
        if (src[i] == '\0') break;
        char sep = '\\';
        if (match_users_prefix(src + i, src_len - i, sep)) {
            const char* repl = (sep == '/') ? "/Users/<user>" : "\\Users\\<user>";
            constexpr std::size_t repl_len = 13;
            for (std::size_t k = 0; k < repl_len && out < limit; ++k) {
                dst[out++] = repl[k];
            }
            i += 7; // past "\Users\"
            // Skip username segment up to next separator, whitespace, quote, or end.
            while (i < src_len && src[i] != '\0' &&
                   src[i] != '\\' && src[i] != '/' &&
                   src[i] != ' ' && src[i] != '\t' &&
                   src[i] != '\r' && src[i] != '\n' &&
                   src[i] != '"' && src[i] != '\'' &&
                   src[i] != ')' && src[i] != ']' && src[i] != ',') {
                ++i;
            }
            continue;
        }
        unsigned char ch = static_cast<unsigned char>(src[i++]);
        if (ch == '\r' || ch == '\n' || ch == '\t') {
            if (out > 0 && dst[out - 1] == ' ') continue;
            dst[out++] = ' ';
        } else if (ch >= 0x20u && ch != 0x7fu) {
            dst[out++] = static_cast<char>(ch);
        }
    }
    dst[out] = '\0';
    return out;
}

inline bool contains_oos_invalid_cmd(const char* s) noexcept {
    if (!s) return false;
    return std::strstr(s, "Out of sync! Invalid command") != nullptr;
}

inline void copy_cstr_bounded(char* dst, std::size_t cap, const char* src, std::size_t max_src) noexcept {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    std::size_t n = 0;
    const std::size_t lim = cap - 1;
    while (n < lim && n < max_src && src[n] != '\0') {
        unsigned char c = static_cast<unsigned char>(src[n]);
        dst[n] = (c >= 0x20u && c != 0x7fu) ? static_cast<char>(c) : '?';
        ++n;
    }
    dst[n] = '\0';
}

inline void atomic_max_u64(std::atomic<std::uint64_t>& dst, std::uint64_t val) noexcept {
    std::uint64_t cur = dst.load(std::memory_order_relaxed);
    while (val > cur && !dst.compare_exchange_weak(cur, val, std::memory_order_relaxed)) {}
}

inline void atomic_max_u32(std::atomic<std::uint32_t>& dst, std::uint32_t val) noexcept {
    std::uint32_t cur = dst.load(std::memory_order_relaxed);
    while (val > cur && !dst.compare_exchange_weak(cur, val, std::memory_order_relaxed)) {}
}

inline bool try_lock_bounded(std::atomic_flag& flag, int max_spins = 4000) noexcept {
    for (int i = 0; i < max_spins; ++i) {
        if (!flag.test_and_set(std::memory_order_acquire)) return true;
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
        __builtin_ia32_pause();
#endif
    }
    return false;
}

struct SpinGuard {
    std::atomic_flag& flag;
    bool locked = false;

    explicit SpinGuard(std::atomic_flag& f, int spins = 4000) noexcept
        : flag(f), locked(try_lock_bounded(f, spins)) {}
    ~SpinGuard() noexcept {
        if (locked) flag.clear(std::memory_order_release);
    }
    SpinGuard(const SpinGuard&) = delete;
    SpinGuard& operator=(const SpinGuard&) = delete;
};

struct BufWriter {
    char* buf = nullptr;
    std::size_t cap = 0;
    std::size_t pos = 0;

    BufWriter(char* b, std::size_t c) noexcept : buf(b), cap(c), pos(0) {
        if (buf && cap > 0) buf[0] = '\0';
    }

    template <typename... Args>
    void printf(const char* fmt, Args... args) noexcept {
        if (!buf || cap == 0 || pos + 1 >= cap) return;
        const std::size_t rem = cap - pos;
        const int n = std::snprintf(buf + pos, rem, fmt, args...);
        if (n <= 0) return;
        if (static_cast<std::size_t>(n) >= rem) {
            pos = cap - 1;
            buf[pos] = '\0';
        } else {
            pos += static_cast<std::size_t>(n);
        }
    }
};

struct DiagState {
    std::atomic<std::uint32_t> hooks_mask{0};
    std::atomic<std::uint64_t> active_mode{0};
    std::atomic<std::uint64_t> start_qpc{0};
    std::atomic<std::uint64_t> qpf{0};

    // Latest scalar state (wait-free reads for hooks & formatter)
    std::atomic<std::int32_t> last_tick_hours{0};
    std::atomic<std::uint32_t> last_mp_role{0};
    std::atomic<std::uint32_t> max_mp_role{0};
    std::atomic<std::uint32_t> cur_tooltip_cnt{0};
    std::atomic<std::uint32_t> cur_dirty_150{0};
    std::atomic<std::uint32_t> cur_recent_input{0};

    // Speed / interactive / warmup counters
    std::atomic<std::uint64_t> frames_speed[5]{};
    std::atomic<std::uint64_t> frames_paused{};
    std::atomic<std::uint64_t> frames_menu{};
    std::atomic<std::uint64_t> frames_armed{};
    std::atomic<std::uint64_t> frames_recent_input{};
    std::atomic<std::uint64_t> frames_in_game_running{};
    std::atomic<std::uint64_t> grace_transitions{};
    bool prev_past_grace = false;

    // GUI update counters
    std::atomic<std::uint64_t> gui_skips{};
    std::atomic<std::uint64_t> gui_runs{};
    std::atomic<std::uint32_t> gui_tooltip_max{0};
    std::atomic<std::uint64_t> gui_dirty_150{};
    std::atomic<std::uint64_t> gui_focus_chg{};
    std::atomic<std::uint64_t> gui_recent_input{};
    std::atomic<std::uint32_t> day_tooltip_max{0};

    // 0x167fca0 + 0x3672b50 QPC timers
    std::atomic<std::uint64_t> inv_167_calls{};
    std::atomic<std::uint64_t> inv_167_qpc_total{};
    std::atomic<std::uint64_t> inv_167_qpc_max{};
    std::atomic<std::uint64_t> sess_cmd_calls{};
    std::atomic<std::uint64_t> sess_cmd_qpc_total{};
    std::atomic<std::uint64_t> sess_cmd_qpc_max{};

    // MP lag gate (scalar only, Auditor Fix #2)
    std::atomic<std::uint64_t> lag_calls{};
    std::atomic<std::uint64_t> lag_blocked{};
    std::atomic<std::uint64_t> lag_cur_streak{};
    std::atomic<std::uint64_t> lag_max_streak{};
    std::atomic<std::uint32_t> lag_last_host_tick{0};
    std::atomic<std::int32_t> lag_last_bound{0};

    // Join / transfer stats
    std::atomic<std::uint64_t> host_ser_calls{};
    std::atomic<std::uint64_t> host_ser_qpc_total{};
    std::atomic<std::uint64_t> host_ser_qpc_max{};
    std::atomic<std::uint64_t> xfer_start_calls{};
    std::atomic<std::uint64_t> xfer_last_qpc{0};
    std::atomic<std::uint64_t> steam_send_calls{};
    std::atomic<std::uint64_t> steam_send_bytes{};
    std::atomic<std::uint64_t> steam_send_stalls{};
    std::atomic<std::uint64_t> steam_send_qpc_total{};

    // PDX log totals
    std::atomic<std::uint64_t> pdx_total_logs{};
    std::atomic<std::uint64_t> pdx_error_logs{};
    std::atomic<std::uint64_t> pdx_level_counts[6]{};
    std::atomic<std::uint64_t> invalid_cmd_oos_count{};

    // Alert sequences (critical = immediate, freeze >= 1500ms = 15s cooldown)
    std::atomic<std::uint32_t> critical_alert_seq{0};
    std::atomic<std::uint32_t> flushed_critical_seq{0};
    std::atomic<std::uint32_t> freeze_alert_seq{0};
    std::atomic<std::uint32_t> flushed_freeze_seq{0};
    std::atomic<std::uint64_t> last_freeze_alert_qpc{0};

    // Day tracker (guarded by day_lock)
    std::atomic_flag day_lock = ATOMIC_FLAG_INIT;
    bool has_prev_sample = false;
    bool prev_was_running = false;
    std::uint64_t prev_qpc = 0;
    std::uint64_t prev_qev_qpc = 0;
    std::uint64_t prev_inv_qpc = 0;
    std::uint64_t prev_sess_qpc = 0;
    std::uint64_t prev_pdx_errs = 0;
    bool day_open = false;
    std::int32_t cur_day_id = 0;
    std::uint32_t days_completed = 0;
    std::uint64_t cur_running_qpc = 0;
    std::uint64_t cur_qev_qpc = 0;
    std::uint64_t cur_inv_qpc = 0;
    std::uint64_t cur_sess_qpc = 0;
    std::uint64_t cur_gfx_qpc = 0;
    DayRecord cur_day{};
    std::uint32_t first_14_count = 0;
    DayRecord first_14_days[kFirstDaysCap]{};
    std::uint32_t top_8_count = 0;
    DayRecord top_8_days[kTopSlowDaysCap]{};
    std::uint64_t day_hist[kDayHistBuckets]{};

    // Log dedup ring (guarded by log_lock)
    std::atomic_flag log_lock = ATOMIC_FLAG_INIT;
    std::uint32_t log_next_evict = 0;
    LogEntry logs[kLogRingCap]{};

    // Freeze ring (guarded by freeze_lock)
    std::atomic_flag freeze_lock = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> freeze_total{};
    std::atomic<std::uint64_t> freeze_max_qpc{};
    std::uint32_t freeze_write_idx = 0;
    std::uint32_t freeze_count = 0;
    FreezeEntry freezes[kFreezeRingCap]{};

    // MP OOS / Disconnect / Click-drop state (guarded by mp_lock)
    std::atomic_flag mp_lock = ATOMIC_FLAG_INIT;
    OosReport oos{};
    std::atomic<std::uint64_t> discon_total{};
    std::uint32_t discon_write_idx = 0;
    std::uint32_t discon_count = 0;
    DisconnectEntry disconnects[kDisconnectCap]{};
    std::atomic<std::uint64_t> click_drop_total{};
    std::uint32_t click_drop_count = 0;
    ClickDropEntry click_drops[kClickDropCap]{};

    void init(std::uint64_t now_qpc, std::uint64_t freq, std::uint64_t mode) noexcept {
        start_qpc.store(now_qpc, std::memory_order_relaxed);
        qpf.store(freq, std::memory_order_relaxed);
        active_mode.store(mode, std::memory_order_relaxed);
    }

    double rel_seconds(std::uint64_t now_qpc, std::uint64_t freq) const noexcept {
        const std::uint64_t s = start_qpc.load(std::memory_order_relaxed);
        if (freq == 0 || now_qpc <= s) return 0.0;
        return static_cast<double>(now_qpc - s) / static_cast<double>(freq);
    }

    void record_freeze(FreezeKind kind, std::uint64_t dur_qpc, std::uint64_t now_qpc,
                       std::uint64_t freq, std::int32_t tick_hours, std::uint8_t mp_role) noexcept {
        const double dur_ms = qpc_to_ms(dur_qpc, freq);
        if (dur_ms < kFreezeThresholdMs) return;
        freeze_total.fetch_add(1, std::memory_order_relaxed);
        atomic_max_u64(freeze_max_qpc, dur_qpc);
        {
            SpinGuard g(freeze_lock);
            if (g.locked) {
                FreezeEntry& e = freezes[freeze_write_idx];
                e.rel_s = rel_seconds(now_qpc, freq);
                e.tick_hours = tick_hours;
                e.kind = kind;
                e.mp_role = mp_role;
                e.dirty_150 = static_cast<std::uint8_t>(cur_dirty_150.load(std::memory_order_relaxed));
                e.recent_input = static_cast<std::uint8_t>(cur_recent_input.load(std::memory_order_relaxed));
                e.dur_ms = dur_ms;
                e.tooltip_cnt = cur_tooltip_cnt.load(std::memory_order_relaxed);
                freeze_write_idx = (freeze_write_idx + 1u) % kFreezeRingCap;
                if (freeze_count < kFreezeRingCap) ++freeze_count;
            }
        }
        if (dur_ms >= kAlertFreezeMs) {
            freeze_alert_seq.fetch_add(1, std::memory_order_release);
        }
    }

    void insert_top_8_locked(const DayRecord& rec) noexcept {
        std::uint32_t pos = top_8_count;
        if (top_8_count == kTopSlowDaysCap && rec.dur_ms <= top_8_days[kTopSlowDaysCap - 1].dur_ms) {
            return;
        }
        if (top_8_count < kTopSlowDaysCap) {
            ++top_8_count;
        } else {
            pos = kTopSlowDaysCap - 1;
        }
        while (pos > 0 && rec.dur_ms > top_8_days[pos - 1].dur_ms) {
            top_8_days[pos] = top_8_days[pos - 1];
            --pos;
        }
        top_8_days[pos] = rec;
    }

    void on_graphics_sample(std::uint64_t now_qpc, std::uint64_t freq,
                            bool in_game, bool running, std::int32_t speed,
                            std::uint8_t mp_role, std::int32_t tick_hours,
                            bool recent_input, bool pacing_armed,
                            bool past_startup_grace, std::uint64_t gfx_qpc_dur,
                            std::uint64_t qev_qpc_total) noexcept {
        if (freq == 0) freq = qpf.load(std::memory_order_relaxed);
        last_tick_hours.store(tick_hours, std::memory_order_relaxed);
        last_mp_role.store(mp_role, std::memory_order_relaxed);
        atomic_max_u32(max_mp_role, mp_role);
        cur_recent_input.store(recent_input ? 1u : 0u, std::memory_order_relaxed);

        if (!in_game) {
            frames_menu.fetch_add(1, std::memory_order_relaxed);
        } else if (!running) {
            frames_paused.fetch_add(1, std::memory_order_relaxed);
        } else {
            frames_in_game_running.fetch_add(1, std::memory_order_relaxed);
            if (speed >= 0 && speed < 5) {
                frames_speed[speed].fetch_add(1, std::memory_order_relaxed);
            }
            if (pacing_armed) frames_armed.fetch_add(1, std::memory_order_relaxed);
            if (recent_input) frames_recent_input.fetch_add(1, std::memory_order_relaxed);
        }

        if (gfx_qpc_dur > 0) {
            record_freeze(FreezeKind::Gfx, gfx_qpc_dur, now_qpc, freq, tick_hours, mp_role);
        }

        const std::uint64_t inv_qpc_total = inv_167_qpc_total.load(std::memory_order_relaxed);
        const std::uint64_t sess_qpc_total = sess_cmd_qpc_total.load(std::memory_order_relaxed);
        const std::uint64_t pdx_errs_total = pdx_error_logs.load(std::memory_order_relaxed);

        bool completed_freeze_day = false;
        std::uint64_t completed_day_qpc = 0;
        std::int32_t completed_day_hours = 0;
        std::uint8_t completed_day_mp = 0;

        {
            SpinGuard g(day_lock);
            if (g.locked) {
                if (past_startup_grace && !prev_past_grace) {
                    grace_transitions.fetch_add(1, std::memory_order_relaxed);
                }
                prev_past_grace = past_startup_grace;

                const std::uint64_t dt_qpc =
                    (has_prev_sample && now_qpc > prev_qpc) ? (now_qpc - prev_qpc) : 0ULL;
                const std::uint64_t dqev =
                    (has_prev_sample && qev_qpc_total >= prev_qev_qpc) ? (qev_qpc_total - prev_qev_qpc) : 0ULL;
                const std::uint64_t dinv =
                    (has_prev_sample && inv_qpc_total >= prev_inv_qpc) ? (inv_qpc_total - prev_inv_qpc) : 0ULL;
                const std::uint64_t dsess =
                    (has_prev_sample && sess_qpc_total >= prev_sess_qpc) ? (sess_qpc_total - prev_sess_qpc) : 0ULL;
                const std::uint64_t derr =
                    (has_prev_sample && pdx_errs_total >= prev_pdx_errs) ? (pdx_errs_total - prev_pdx_errs) : 0ULL;

                has_prev_sample = true;
                prev_qpc = now_qpc;
                prev_qev_qpc = qev_qpc_total;
                prev_inv_qpc = inv_qpc_total;
                prev_sess_qpc = sess_qpc_total;
                prev_pdx_errs = pdx_errs_total;

                const bool is_running = in_game && running;
                if (!is_running) {
                    // NEVER accumulate paused or menu time into DayRecord::dur_ms!
                    prev_was_running = false;
                } else {
                    const std::int32_t day_id = floor_div_24(tick_hours);
                    if (!day_open) {
                        day_open = true;
                        cur_day_id = day_id;
                        cur_day = DayRecord{};
                        cur_day.day_index = days_completed + 1u;
                        cur_day.tick_hours = tick_hours;
                        cur_day.speed = speed;
                        cur_day.mp_role = mp_role;
                        cur_running_qpc = 0;
                        cur_qev_qpc = 0;
                        cur_inv_qpc = 0;
                        cur_sess_qpc = 0;
                        cur_gfx_qpc = 0;
                        day_tooltip_max.store(cur_tooltip_cnt.load(std::memory_order_relaxed),
                                              std::memory_order_relaxed);
                    } else {
                        if (prev_was_running) {
                            cur_running_qpc += dt_qpc;
                            cur_qev_qpc += dqev;
                            cur_inv_qpc += dinv;
                            cur_sess_qpc += dsess;
                            cur_gfx_qpc += gfx_qpc_dur;
                            cur_day.pdx_errs_delta += static_cast<std::uint32_t>(derr);
                        }
                        cur_day.speed = speed;
                        cur_day.mp_role = mp_role;
                        if (pacing_armed) ++cur_day.armed_frames;
                        if (recent_input) ++cur_day.input_frames;
                        const std::uint32_t tt = day_tooltip_max.load(std::memory_order_relaxed);
                        if (tt > cur_day.tooltip_max) cur_day.tooltip_max = tt;

                        if (day_id < cur_day_id) {
                            // Save reload or backwards date jump: restart current day cleanly.
                            cur_day_id = day_id;
                            cur_day = DayRecord{};
                            cur_day.day_index = days_completed + 1u;
                            cur_day.tick_hours = tick_hours;
                            cur_day.speed = speed;
                            cur_day.mp_role = mp_role;
                            cur_running_qpc = 0;
                            cur_qev_qpc = 0;
                            cur_inv_qpc = 0;
                            cur_sess_qpc = 0;
                            cur_gfx_qpc = 0;
                            day_tooltip_max.store(0, std::memory_order_relaxed);
                        } else if (day_id > cur_day_id) {
                            cur_day.dur_ms = qpc_to_ms(cur_running_qpc, freq);
                            cur_day.qev_0918_ms = qpc_to_ms(cur_qev_qpc, freq);
                            cur_day.inv_167fca0_ms = qpc_to_ms(cur_inv_qpc, freq);
                            cur_day.gfx_ms = qpc_to_ms(cur_gfx_qpc, freq);
                            cur_day.sess_cmd_ms = qpc_to_ms(cur_sess_qpc, freq);

                            ++days_completed;
                            ++day_hist[day_hist_bucket(cur_day.dur_ms)];
                            if (first_14_count < kFirstDaysCap) {
                                first_14_days[first_14_count++] = cur_day;
                            }
                            insert_top_8_locked(cur_day);

                            if (cur_day.dur_ms >= kFreezeThresholdMs) {
                                completed_freeze_day = true;
                                completed_day_qpc = cur_running_qpc;
                                completed_day_hours = cur_day.tick_hours;
                                completed_day_mp = cur_day.mp_role;
                            }

                            // Open next day.
                            cur_day_id = day_id;
                            cur_day = DayRecord{};
                            cur_day.day_index = days_completed + 1u;
                            cur_day.tick_hours = tick_hours;
                            cur_day.speed = speed;
                            cur_day.mp_role = mp_role;
                            cur_running_qpc = 0;
                            cur_qev_qpc = 0;
                            cur_inv_qpc = 0;
                            cur_sess_qpc = 0;
                            cur_gfx_qpc = 0;
                            day_tooltip_max.store(cur_tooltip_cnt.load(std::memory_order_relaxed),
                                                  std::memory_order_relaxed);
                        }
                    }
                    prev_was_running = true;
                }
            }
        }

        if (completed_freeze_day) {
            record_freeze(FreezeKind::DayTick, completed_day_qpc, now_qpc, freq,
                          completed_day_hours, completed_day_mp);
        }
    }

    void on_gui_update_sample(std::uint32_t tooltip_cnt, bool dirty_150,
                              bool focus_same, bool recent_input, bool skipped) noexcept {
        cur_tooltip_cnt.store(tooltip_cnt, std::memory_order_relaxed);
        cur_dirty_150.store(dirty_150 ? 1u : 0u, std::memory_order_relaxed);
        atomic_max_u32(gui_tooltip_max, tooltip_cnt);
        atomic_max_u32(day_tooltip_max, tooltip_cnt);
        if (dirty_150) gui_dirty_150.fetch_add(1, std::memory_order_relaxed);
        if (!focus_same) gui_focus_chg.fetch_add(1, std::memory_order_relaxed);
        if (recent_input) gui_recent_input.fetch_add(1, std::memory_order_relaxed);
        if (skipped) gui_skips.fetch_add(1, std::memory_order_relaxed);
        else gui_runs.fetch_add(1, std::memory_order_relaxed);
    }

    void on_mp_click_drop(std::uint32_t cmd_id, std::int32_t tick_hours) noexcept {
        click_drop_total.fetch_add(1, std::memory_order_relaxed);
        SpinGuard g(mp_lock);
        if (!g.locked) return;
        for (std::uint32_t i = 0; i < click_drop_count; ++i) {
            if (click_drops[i].cmd_id == cmd_id) {
                ++click_drops[i].count;
                click_drops[i].last_tick_hours = tick_hours;
                return;
            }
        }
        if (click_drop_count < kClickDropCap) {
            ClickDropEntry& e = click_drops[click_drop_count++];
            e.cmd_id = cmd_id;
            e.count = 1;
            e.last_tick_hours = tick_hours;
        }
    }

    void on_pdx_log(const char* file, std::int32_t line, std::int32_t cat,
                    std::int32_t level, const PdxStringView* msg) noexcept {
        pdx_total_logs.fetch_add(1, std::memory_order_relaxed);
        if (level >= 0 && level < 6) {
            pdx_level_counts[level].fetch_add(1, std::memory_order_relaxed);
        }
        const bool is_err = (level >= 2 || cat == 0x10003);
        if (is_err) {
            pdx_error_logs.fetch_add(1, std::memory_order_relaxed);
        }

        const char* base = basename_of(file);
        const std::uint32_t fhash = fnv1a_32_str(base, 64);
        const std::uint64_t key = make_log_key(fhash, line, cat, level);
        const std::int32_t tick_h = last_tick_hours.load(std::memory_order_relaxed);

        char clean_msg[kLogMsgMax]{};
        if (msg && msg->ptr && msg->len > 0) {
            const std::size_t clamped = msg->len <= kMaxPdxMsgLen ? msg->len : kMaxPdxMsgLen;
            sanitize_and_redact(clean_msg, sizeof(clean_msg), msg->ptr, clamped);
        }
        const bool invalid_cmd_oos = contains_oos_invalid_cmd(clean_msg);
        if (invalid_cmd_oos) {
            const std::uint64_t prev = invalid_cmd_oos_count.fetch_add(1, std::memory_order_relaxed);
            if (prev == 0) {
                critical_alert_seq.fetch_add(1, std::memory_order_release);
            }
        }

        SpinGuard g(log_lock);
        if (!g.locked) return;

        int free_slot = -1;
        int low_sev_slot = -1;
        for (std::size_t i = 0; i < kLogRingCap; ++i) {
            if (logs[i].used && logs[i].key == key) {
                ++logs[i].hit_count;
                logs[i].last_tick_hours = tick_h;
                return;
            }
            if (!logs[i].used && free_slot < 0) {
                free_slot = static_cast<int>(i);
            }
            if (logs[i].used && logs[i].level < 2 && logs[i].cat != 0x10003 && low_sev_slot < 0) {
                low_sev_slot = static_cast<int>(i);
            }
        }

        int slot = free_slot;
        if (slot < 0) {
            if (is_err || invalid_cmd_oos) {
                slot = (low_sev_slot >= 0) ? low_sev_slot : static_cast<int>(log_next_evict);
            } else {
                // Do not evict error slots with low-severity info logs.
                if (low_sev_slot < 0) return;
                slot = low_sev_slot;
            }
            log_next_evict = (static_cast<std::uint32_t>(slot) + 1u) % kLogRingCap;
        }

        LogEntry& dst = logs[slot];
        dst.used = true;
        dst.key = key;
        dst.hit_count = 1;
        dst.line = line;
        dst.cat = cat;
        dst.level = level;
        dst.first_tick_hours = tick_h;
        dst.last_tick_hours = tick_h;
        copy_cstr_bounded(dst.file, sizeof(dst.file), base, 64);
        std::memcpy(dst.msg, clean_msg, sizeof(dst.msg));
    }

    void on_oos_detected(bool already_latched, std::uint64_t now_qpc, std::uint64_t freq) noexcept {
        if (already_latched) return;
        {
            SpinGuard g(mp_lock);
            if (g.locked) {
                if (!oos.detected) {
                    oos.detected = true;
                    oos.first_oos_rel_s = rel_seconds(now_qpc, freq);
                }
            }
        }
        critical_alert_seq.fetch_add(1, std::memory_order_release);
    }

    // Auditor Fix #3: ONLY record & alert when already_dumped == 0 AND
    // (local_cnt != remote_cnt || memcmp(local_u32, remote_u32, local_cnt * 4) != 0).
    bool record_oos_check(std::uint8_t already_dumped, std::uint32_t sync_tick,
                          const std::uint32_t* local_u32, std::int32_t local_cnt,
                          const std::uint32_t* remote_u32, std::int32_t remote_cnt,
                          const char* const* cat_names, std::int32_t cat_cnt,
                          std::uint64_t now_qpc, std::uint64_t freq) noexcept {
        if (already_dumped != 0) return false;
        if (local_cnt < 0 || remote_cnt < 0) return false;
        bool differs = (local_cnt != remote_cnt);
        if (!differs && local_cnt > 0) {
            if (!local_u32 || !remote_u32) return false;
            differs = (std::memcmp(local_u32, remote_u32,
                                   static_cast<std::size_t>(local_cnt) * sizeof(std::uint32_t)) != 0);
        }
        if (!differs) return false;

        {
            SpinGuard g(mp_lock);
            if (g.locked) {
                if (!oos.detected) {
                    oos.detected = true;
                    oos.first_oos_rel_s = rel_seconds(now_qpc, freq);
                }
                ++oos.dump_count;
                oos.sync_tick = sync_tick;
                oos.local_cnt = local_cnt;
                oos.remote_cnt = remote_cnt;
                oos.mismatch_count = 0;
                const std::int32_t n = std::min(local_cnt, remote_cnt);
                if (local_u32 && remote_u32) {
                    for (std::int32_t i = 0; i < n && oos.mismatch_count < kOosMismatchCap; ++i) {
                        if (local_u32[i] != remote_u32[i]) {
                            OosMismatch& m = oos.mismatches[oos.mismatch_count++];
                            m.idx = static_cast<std::uint32_t>(i);
                            m.local_val = local_u32[i];
                            m.remote_val = remote_u32[i];
                            if (cat_names && i < cat_cnt && cat_names[i]) {
                                copy_cstr_bounded(m.cat, sizeof(m.cat), cat_names[i], 64);
                            } else {
                                std::snprintf(m.cat, sizeof(m.cat), "cat_%d", i);
                            }
                        }
                    }
                }
            }
        }
        critical_alert_seq.fetch_add(1, std::memory_order_release);
        return true;
    }

    void on_disconnect(DisconKind kind, std::int32_t code, std::uint64_t peer_id,
                       std::uint64_t now_qpc, std::uint64_t freq) noexcept {
        discon_total.fetch_add(1, std::memory_order_relaxed);
        const std::uint32_t ph = peer_id ? fnv1a_32_u64(peer_id) : 0u;
        {
            SpinGuard g(mp_lock);
            if (g.locked) {
                DisconnectEntry& e = disconnects[discon_write_idx];
                e.rel_s = rel_seconds(now_qpc, freq);
                e.tick_hours = last_tick_hours.load(std::memory_order_relaxed);
                e.kind = kind;
                e.code = code;
                e.peer_hash = ph;
                discon_write_idx = (discon_write_idx + 1u) % kDisconnectCap;
                if (discon_count < kDisconnectCap) ++discon_count;
            }
        }
        critical_alert_seq.fetch_add(1, std::memory_order_release);
    }

    void on_lag_gate(std::uint32_t host_tick, std::int32_t lag_bound, bool blocked) noexcept {
        lag_calls.fetch_add(1, std::memory_order_relaxed);
        lag_last_host_tick.store(host_tick, std::memory_order_relaxed);
        lag_last_bound.store(lag_bound, std::memory_order_relaxed);
        if (blocked) {
            lag_blocked.fetch_add(1, std::memory_order_relaxed);
            const std::uint64_t streak = lag_cur_streak.fetch_add(1, std::memory_order_relaxed) + 1ULL;
            atomic_max_u64(lag_max_streak, streak);
        } else {
            lag_cur_streak.store(0, std::memory_order_relaxed);
        }
    }

    void on_sess_cmd(std::uint64_t dur_qpc, std::uint64_t now_qpc, std::uint64_t freq) noexcept {
        sess_cmd_calls.fetch_add(1, std::memory_order_relaxed);
        sess_cmd_qpc_total.fetch_add(dur_qpc, std::memory_order_relaxed);
        atomic_max_u64(sess_cmd_qpc_max, dur_qpc);
        record_freeze(FreezeKind::SessCmd, dur_qpc, now_qpc, freq,
                      last_tick_hours.load(std::memory_order_relaxed),
                      static_cast<std::uint8_t>(last_mp_role.load(std::memory_order_relaxed)));
    }

    void on_hotjoin_ser(std::uint64_t dur_qpc, std::uint64_t now_qpc, std::uint64_t freq) noexcept {
        host_ser_calls.fetch_add(1, std::memory_order_relaxed);
        host_ser_qpc_total.fetch_add(dur_qpc, std::memory_order_relaxed);
        atomic_max_u64(host_ser_qpc_max, dur_qpc);
        record_freeze(FreezeKind::HotjoinSer, dur_qpc, now_qpc, freq,
                      last_tick_hours.load(std::memory_order_relaxed),
                      static_cast<std::uint8_t>(last_mp_role.load(std::memory_order_relaxed)));
    }

    void on_xfer_start(std::uint64_t now_qpc) noexcept {
        xfer_start_calls.fetch_add(1, std::memory_order_relaxed);
        xfer_last_qpc.store(now_qpc, std::memory_order_relaxed);
    }

    void on_steam_send(std::uint32_t size, std::uint64_t dur_qpc, std::uint64_t freq) noexcept {
        steam_send_calls.fetch_add(1, std::memory_order_relaxed);
        steam_send_bytes.fetch_add(size, std::memory_order_relaxed);
        steam_send_qpc_total.fetch_add(dur_qpc, std::memory_order_relaxed);
        if (qpc_to_ms(dur_qpc, freq) > 1.5) {
            steam_send_stalls.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void on_inv_score_167(std::uint64_t dur_qpc) noexcept {
        inv_167_calls.fetch_add(1, std::memory_order_relaxed);
        inv_167_qpc_total.fetch_add(dur_qpc, std::memory_order_relaxed);
        atomic_max_u64(inv_167_qpc_max, dur_qpc);
    }

    bool has_pending_alert(std::uint64_t now_qpc, std::uint64_t freq) const noexcept {
        const std::uint32_t c_seq = critical_alert_seq.load(std::memory_order_acquire);
        const std::uint32_t c_flushed = flushed_critical_seq.load(std::memory_order_acquire);
        if (c_seq != c_flushed) return true;

        const std::uint32_t f_seq = freeze_alert_seq.load(std::memory_order_acquire);
        const std::uint32_t f_flushed = flushed_freeze_seq.load(std::memory_order_acquire);
        if (f_seq != f_flushed) {
            const std::uint64_t last_q = last_freeze_alert_qpc.load(std::memory_order_relaxed);
            if (last_q == 0) return true;
            if (now_qpc > last_q && qpc_to_ms(now_qpc - last_q, freq) >= kFreezeAlertCooldownMs) {
                return true;
            }
        }
        return false;
    }

    std::size_t format_summary(char* buf, std::size_t cap, bool reset_window,
                               std::uint64_t now_qpc, std::uint64_t freq,
                               const QevDiagInput& qev) noexcept {
        if (!buf || cap == 0) return 0;
        if (freq == 0) freq = qpf.load(std::memory_order_relaxed);

        // Acknowledge pending alerts so 1s polling does not loop endlessly.
        flushed_critical_seq.store(critical_alert_seq.load(std::memory_order_acquire),
                                   std::memory_order_release);
        const std::uint32_t f_seq = freeze_alert_seq.load(std::memory_order_acquire);
        if (f_seq != flushed_freeze_seq.load(std::memory_order_acquire)) {
            const std::uint64_t last_q = last_freeze_alert_qpc.load(std::memory_order_relaxed);
            if (reset_window || last_q == 0 ||
                (now_qpc > last_q && qpc_to_ms(now_qpc - last_q, freq) >= kFreezeAlertCooldownMs)) {
                flushed_freeze_seq.store(f_seq, std::memory_order_release);
                last_freeze_alert_qpc.store(now_qpc, std::memory_order_relaxed);
            }
        }

        BufWriter w(buf, cap);

        // Snapshot day tracker cleanly under bounded try-lock (never deadlocks VEH).
        std::uint32_t snap_days = 0;
        std::uint32_t snap_f14_n = 0;
        DayRecord snap_f14[kFirstDaysCap]{};
        std::uint32_t snap_top8_n = 0;
        DayRecord snap_top8[kTopSlowDaysCap]{};
        std::uint64_t snap_hist[kDayHistBuckets]{};
        bool day_ok = false;
        {
            SpinGuard g(day_lock, 2000);
            if (g.locked) {
                day_ok = true;
                snap_days = days_completed;
                snap_f14_n = first_14_count;
                std::memcpy(snap_f14, first_14_days, sizeof(snap_f14));
                snap_top8_n = top_8_count;
                std::memcpy(snap_top8, top_8_days, sizeof(snap_top8));
                std::memcpy(snap_hist, day_hist, sizeof(snap_hist));
                if (reset_window) {
                    top_8_count = 0;
                    std::memset(day_hist, 0, sizeof(day_hist));
                }
            }
        }

        w.printf("[diag_runtime] hooks_mask=0x%x active_mode=%llu mp_role=%u max_mp=%u uptime_s=%.1f days=%u",
                 hooks_mask.load(std::memory_order_relaxed),
                 static_cast<unsigned long long>(active_mode.load(std::memory_order_relaxed)),
                 last_mp_role.load(std::memory_order_relaxed),
                 max_mp_role.load(std::memory_order_relaxed),
                 rel_seconds(now_qpc, freq),
                 snap_days);
        if (day_ok) {
            w.printf(" day_hist=%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                     static_cast<unsigned long long>(snap_hist[0]),
                     static_cast<unsigned long long>(snap_hist[1]),
                     static_cast<unsigned long long>(snap_hist[2]),
                     static_cast<unsigned long long>(snap_hist[3]),
                     static_cast<unsigned long long>(snap_hist[4]),
                     static_cast<unsigned long long>(snap_hist[5]),
                     static_cast<unsigned long long>(snap_hist[6]));
        } else {
            w.printf(" day_hist=contended\n");
        }

        if (day_ok && snap_f14_n > 0) {
            w.printf("[diag_days_first14] count=%u\n", snap_f14_n);
            for (std::uint32_t i = 0; i < snap_f14_n; ++i) {
                const DayRecord& d = snap_f14[i];
                w.printf("d%u h=%d dur=%.1f qev=%.1f inv=%.1f gfx=%.1f sess=%.1f spd=%d mp=%u arm=%u inp=%u tt=%u err=%u\n",
                         d.day_index, d.tick_hours, d.dur_ms, d.qev_0918_ms, d.inv_167fca0_ms,
                         d.gfx_ms, d.sess_cmd_ms, d.speed, static_cast<unsigned>(d.mp_role),
                         d.armed_frames, d.input_frames, d.tooltip_max, d.pdx_errs_delta);
            }
        }

        if (day_ok && snap_top8_n > 0) {
            w.printf("[diag_days_top8] count=%u\n", snap_top8_n);
            for (std::uint32_t i = 0; i < snap_top8_n; ++i) {
                const DayRecord& d = snap_top8[i];
                w.printf("d%u h=%d dur=%.1f qev=%.1f inv=%.1f gfx=%.1f sess=%.1f spd=%d mp=%u arm=%u inp=%u tt=%u err=%u\n",
                         d.day_index, d.tick_hours, d.dur_ms, d.qev_0918_ms, d.inv_167fca0_ms,
                         d.gfx_ms, d.sess_cmd_ms, d.speed, static_cast<unsigned>(d.mp_role),
                         d.armed_frames, d.input_frames, d.tooltip_max, d.pdx_errs_delta);
            }
        }

        w.printf("[diag_qev_inv] qev_0918=%llu/%.1fms/max=%.2f mp_byp=%llu tt_byp=%llu ung_8c6=%llu ung_964=%llu ung_dda=%llu inv_167=%llu/%.1fms/max=%.2f sess=%llu/%.1fms/max=%.2f\n",
                 static_cast<unsigned long long>(qev.on_0918e00_calls),
                 qpc_to_ms(qev.on_0918e00_qpc_total, freq),
                 qpc_to_ms(qev.on_0918e00_qpc_max, freq),
                 static_cast<unsigned long long>(qev.mp_bypass_calls),
                 static_cast<unsigned long long>(qev.tooltip_bypass_calls),
                 static_cast<unsigned long long>(qev.ungated_08c60a0_calls),
                 static_cast<unsigned long long>(qev.ungated_09649b0_calls),
                 static_cast<unsigned long long>(qev.ungated_0dda1c0_calls),
                 static_cast<unsigned long long>(inv_167_calls.load(std::memory_order_relaxed)),
                 qpc_to_ms(inv_167_qpc_total.load(std::memory_order_relaxed), freq),
                 qpc_to_ms(inv_167_qpc_max.load(std::memory_order_relaxed), freq),
                 static_cast<unsigned long long>(sess_cmd_calls.load(std::memory_order_relaxed)),
                 qpc_to_ms(sess_cmd_qpc_total.load(std::memory_order_relaxed), freq),
                 qpc_to_ms(sess_cmd_qpc_max.load(std::memory_order_relaxed), freq));

        const std::uint64_t f_run = frames_in_game_running.load(std::memory_order_relaxed);
        w.printf("[diag_gui_pace] spd1..5=%llu,%llu,%llu,%llu,%llu paused=%llu menu=%llu armed=%llu/%llu inp=%llu/%llu grace_tr=%llu gui_skip=%llu gui_run=%llu tt_max=%u dirty150=%llu focus_chg=%llu\n",
                 static_cast<unsigned long long>(frames_speed[0].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(frames_speed[1].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(frames_speed[2].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(frames_speed[3].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(frames_speed[4].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(frames_paused.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(frames_menu.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(frames_armed.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(f_run),
                 static_cast<unsigned long long>(frames_recent_input.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(f_run),
                 static_cast<unsigned long long>(grace_transitions.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(gui_skips.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(gui_runs.load(std::memory_order_relaxed)),
                 gui_tooltip_max.load(std::memory_order_relaxed),
                 static_cast<unsigned long long>(gui_dirty_150.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(gui_focus_chg.load(std::memory_order_relaxed)));

        // MP section
        OosReport snap_oos{};
        std::uint32_t snap_dc_n = 0;
        std::uint32_t snap_dc_w = 0;
        DisconnectEntry snap_dc[kDisconnectCap]{};
        std::uint32_t snap_cd_n = 0;
        ClickDropEntry snap_cd[kClickDropCap]{};
        bool mp_ok = false;
        {
            SpinGuard g(mp_lock, 2000);
            if (g.locked) {
                mp_ok = true;
                snap_oos = oos;
                snap_dc_n = discon_count;
                snap_dc_w = discon_write_idx;
                std::memcpy(snap_dc, disconnects, sizeof(snap_dc));
                snap_cd_n = click_drop_count;
                std::memcpy(snap_cd, click_drops, sizeof(snap_cd));
            }
        }
        w.printf("[diag_mp] oos=%u/%.1fs dump=%u sync=%u mis=%u discon=%llu inv_cmd_oos=%llu lag=%llu/blk=%llu/max_stk=%llu/ht=%u/bnd=%d click_drops=%llu join_ser=%llu/%.1fms xfer=%llu steam=%llu/%lluB/stalls=%llu\n",
                 snap_oos.detected ? 1u : 0u,
                 snap_oos.first_oos_rel_s,
                 snap_oos.dump_count,
                 snap_oos.sync_tick,
                 snap_oos.mismatch_count,
                 static_cast<unsigned long long>(discon_total.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(invalid_cmd_oos_count.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(lag_calls.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(lag_blocked.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(lag_max_streak.load(std::memory_order_relaxed)),
                 lag_last_host_tick.load(std::memory_order_relaxed),
                 lag_last_bound.load(std::memory_order_relaxed),
                 static_cast<unsigned long long>(click_drop_total.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(host_ser_calls.load(std::memory_order_relaxed)),
                 qpc_to_ms(host_ser_qpc_total.load(std::memory_order_relaxed), freq),
                 static_cast<unsigned long long>(xfer_start_calls.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(steam_send_calls.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(steam_send_bytes.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(steam_send_stalls.load(std::memory_order_relaxed)));
        if (mp_ok) {
            if (snap_oos.mismatch_count > 0) {
                w.printf("oos_diff:");
                const std::uint32_t lim = std::min(snap_oos.mismatch_count, 8u);
                for (std::uint32_t i = 0; i < lim; ++i) {
                    const OosMismatch& m = snap_oos.mismatches[i];
                    w.printf(" [%u:%s %08x!=%08x]", m.idx, m.cat, m.local_val, m.remote_val);
                }
                w.printf("\n");
            }
            if (snap_dc_n > 0) {
                const std::uint32_t show = std::min(snap_dc_n, 4u);
                for (std::uint32_t k = 0; k < show; ++k) {
                    const std::uint32_t idx =
                        (snap_dc_w + kDisconnectCap - show + k) % kDisconnectCap;
                    const DisconnectEntry& d = snap_dc[idx];
                    w.printf("discon t=%.1fs h=%d kind=%s code=%d peer=%08x\n",
                             d.rel_s, d.tick_hours, discon_kind_name(d.kind), d.code, d.peer_hash);
                }
            }
            if (snap_cd_n > 0) {
                w.printf("click_drops:");
                const std::uint32_t show = std::min(snap_cd_n, 8u);
                for (std::uint32_t i = 0; i < show; ++i) {
                    w.printf(" 0x%x=%llu", snap_cd[i].cmd_id,
                             static_cast<unsigned long long>(snap_cd[i].count));
                }
                w.printf("\n");
            }
        }

        // Freezes section
        std::uint32_t snap_fr_n = 0;
        std::uint32_t snap_fr_w = 0;
        FreezeEntry snap_fr[kFreezeRingCap]{};
        bool fr_ok = false;
        {
            SpinGuard g(freeze_lock, 2000);
            if (g.locked) {
                fr_ok = true;
                snap_fr_n = freeze_count;
                snap_fr_w = freeze_write_idx;
                std::memcpy(snap_fr, freezes, sizeof(snap_fr));
                if (reset_window) {
                    freeze_count = 0;
                    freeze_write_idx = 0;
                }
            }
        }
        w.printf("[diag_freezes] total=%llu max_ms=%.1f\n",
                 static_cast<unsigned long long>(freeze_total.load(std::memory_order_relaxed)),
                 qpc_to_ms(freeze_max_qpc.load(std::memory_order_relaxed), freq));
        if (fr_ok && snap_fr_n > 0) {
            const std::uint32_t show = std::min(snap_fr_n, 10u);
            for (std::uint32_t k = 0; k < show; ++k) {
                const std::uint32_t idx =
                    (snap_fr_w + kFreezeRingCap - show + k) % kFreezeRingCap;
                const FreezeEntry& f = snap_fr[idx];
                w.printf("t=%.1fs h=%d kind=%s dur=%.1fms mp=%u tt=%u d150=%u inp=%u\n",
                         f.rel_s, f.tick_hours, freeze_kind_name(f.kind), f.dur_ms,
                         static_cast<unsigned>(f.mp_role), f.tooltip_cnt,
                         static_cast<unsigned>(f.dirty_150), static_cast<unsigned>(f.recent_input));
            }
        }

        // PDX logs section
        w.printf("[diag_pdx_logs] total=%llu lvls=%llu,%llu,%llu,%llu,%llu,%llu\n",
                 static_cast<unsigned long long>(pdx_total_logs.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(pdx_level_counts[0].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(pdx_level_counts[1].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(pdx_level_counts[2].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(pdx_level_counts[3].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(pdx_level_counts[4].load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(pdx_level_counts[5].load(std::memory_order_relaxed)));
        {
            LogEntry snap_logs[kLogRingCap]{};
            bool log_ok = false;
            {
                SpinGuard g(log_lock, 2000);
                if (g.locked) {
                    log_ok = true;
                    std::memcpy(snap_logs, logs, sizeof(snap_logs));
                }
            }
            if (log_ok) {
                std::size_t order[kLogRingCap]{};
                std::size_t used_n = 0;
                for (std::size_t i = 0; i < kLogRingCap; ++i) {
                    if (snap_logs[i].used) order[used_n++] = i;
                }
                std::sort(order, order + used_n, [&](std::size_t a, std::size_t b) {
                    const bool ae = (snap_logs[a].level >= 2 || snap_logs[a].cat == 0x10003);
                    const bool be = (snap_logs[b].level >= 2 || snap_logs[b].cat == 0x10003);
                    if (ae != be) return ae > be;
                    if (snap_logs[a].hit_count != snap_logs[b].hit_count) {
                        return snap_logs[a].hit_count > snap_logs[b].hit_count;
                    }
                    return snap_logs[a].last_tick_hours > snap_logs[b].last_tick_hours;
                });
                const std::size_t show = std::min<std::size_t>(used_n, 16u);
                for (std::size_t k = 0; k < show; ++k) {
                    const LogEntry& l = snap_logs[order[k]];
                    w.printf("lvl=%d cat=0x%x x%llu %s:%d %s\n",
                             l.level, l.cat, static_cast<unsigned long long>(l.hit_count),
                             l.file, l.line, l.msg);
                }
            }
        }

        return w.pos;
    }
};

// Shared hook observer slots (Auditor Fix #4: single shared hook for M1 + future M3-Join).
using HotjoinSerObserver = void (*)(void* self, void* out_buf, bool is_post, bool result) noexcept;
using XferStartObserver = void (*)(void* mgr, const void* info, bool is_post, void* result) noexcept;
using SteamSendObserver = void (*)(void* ctx, const void* peer, const void* data,
                                   std::uint32_t size, std::uint8_t reliable,
                                   bool is_post, bool result) noexcept;

void set_hotjoin_ser_observer(HotjoinSerObserver cb) noexcept;
void set_xfer_start_observer(XferStartObserver cb) noexcept;
void set_steam_send_observer(SteamSendObserver cb) noexcept;

// Runtime module entry points (implemented in mp_gui_diag.cpp).
void prepare(unsigned char* base, std::uint64_t mode) noexcept;
bool is_167fca0_hooked() noexcept;
std::size_t format_summary(char* buf, std::size_t cap, bool reset_window) noexcept;
bool has_pending_alert() noexcept;

// Feeders called from pace.cpp and gui_update_fast.cpp.
void on_graphics_sample(std::int64_t now_qpc, std::int64_t qpf,
                        bool in_game, bool running, std::int32_t speed,
                        std::uint8_t mp_role, std::int32_t tick_hours,
                        bool recent_input, bool pacing_armed,
                        bool past_startup_grace, std::int64_t gfx_qpc_dur) noexcept;
void on_gui_update_sample(std::uint32_t tooltip_cnt, bool dirty_150,
                          bool focus_same, bool recent_input, bool skipped) noexcept;
void on_mp_click_drop(std::uint32_t cmd_id, std::int32_t tick_hours) noexcept;

} // namespace v3::mp_gui_diag
