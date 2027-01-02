#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#ifdef V3_PROFILE
#include <optional>
#include "../scheduling/features.hpp"
#endif

namespace v3::mp_gui_diag {

constexpr std::size_t kFirstDaysCap = 14;
constexpr std::size_t kTopSlowDaysCap = 8;
constexpr std::size_t kDayHistBuckets = 7;
constexpr std::size_t kLogRingCap = 64;
constexpr std::size_t kLogMsgMax = 192;
constexpr std::size_t kFreezeRingCap = 32;
#ifdef V3_PROFILE
constexpr std::size_t kOosMismatchCap = 96; // Keep the category list within the 16 KiB shared report.
#else
constexpr std::size_t kOosMismatchCap = 32;
#endif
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
// and redacting user profile names and long decimal identifiers (including SteamID64).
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
            while (i < src_len && (src[i] == '\\' || src[i] == '/')) ++i;
            // Spaces, apostrophes and punctuation can be part of a profile name.
            while (i < src_len && static_cast<unsigned char>(src[i]) >= 0x20u &&
                   src[i] != '\\' && src[i] != '/' && src[i] != '"') {
                ++i;
            }
            continue;
        }
        if (src[i] >= '0' && src[i] <= '9') {
            std::size_t end = i + 1;
            while (end < src_len && src[end] >= '0' && src[end] <= '9') ++end;
            if (end - i >= 17) {
                constexpr char repl[] = "<id>";
                for (std::size_t k = 0; k < sizeof(repl) - 1 && out < limit; ++k) dst[out++] = repl[k];
            } else {
                while (i < end && out < limit) dst[out++] = src[i++];
            }
            i = end;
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

inline bool contains_oos_invalid_cmd(std::string_view s) noexcept {
    return s.find("Out of sync! Invalid command") != std::string_view::npos;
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

    void printf(const char* text) noexcept {
        if (!buf || cap == 0 || pos + 1 >= cap || !text) return;
        const std::size_t rem = cap - pos;
        const int n = std::snprintf(buf + pos, rem, "%s", text);
        if (n <= 0) return;
        if (static_cast<std::size_t>(n) >= rem) {
            pos = cap - 1;
            buf[pos] = '\0';
        } else {
            pos += static_cast<std::size_t>(n);
        }
    }

    template <typename Arg0, typename... Args>
    void printf(const char* fmt, Arg0 arg0, Args... args) noexcept {
        if (!buf || cap == 0 || pos + 1 >= cap) return;
        const std::size_t rem = cap - pos;
        const int n = std::snprintf(buf + pos, rem, fmt, arg0, args...);
        if (n <= 0) return;
        if (static_cast<std::size_t>(n) >= rem) {
            pos = cap - 1;
            buf[pos] = '\0';
        } else {
            pos += static_cast<std::size_t>(n);
        }
    }
};

#ifdef V3_PROFILE
// VC 1878.10.6 00:00 was observed at 60257952h. The command for that
// interval enters at phase 42. Controls one day either side enter at 18/66.
constexpr int kWeekPhase[] = {42, 48, 54, 66, 18};
constexpr int kTaskOnly = 5;
constexpr int week_slot(std::uint64_t mode, unsigned role, unsigned id, int nested, int h,
                        bool all_tasks = false) noexcept {
    if (!(mode & feature::mp_resync_guard) || nested || id != 0x308a || h <= 0)
        return -1;
    if (role != 2 && !(role == 1 && all_tasks)) return -1;
    for (int i = 0; i < 5; ++i) if (h % 168 == kWeekPhase[i]) return i;
    return all_tasks ? kTaskOnly : -1;
}

// Only the command owner writes pending rows. Commit them under week_lock
// after the existing role, generation and clock checks have succeeded.
constexpr bool week_tasks_enabled(std::uint64_t mode) noexcept {
    constexpr auto need = feature::smart_pace | feature::mp_resync_guard;
    return feature::valid(mode) && (mode & need) == need &&
           !(mode & (feature::timing | feature::wall_profile | feature::opt_probe));
}
constexpr int week_task_group(int slot) noexcept {
    if (slot < 0 || slot >= kTaskOnly) return -1;
    const int phase = kWeekPhase[slot];
    return phase == 42 ? 0 : phase == 18 ? 1 : phase == 66 ? 2 : -1;
}
struct TaskTime {
    std::uint32_t key{}, calls{};
    std::uint64_t ticks{};
};
// UpdateStateTrades and UpdateEmployment, measured only on the weekly command.
constexpr std::uint32_t kWeekCpuKeys[] = {0x5c762b0, 0x5c76310};
using CpuReader = bool (*)(std::uint64_t&, std::uint64_t&) noexcept;
struct TaskCpu {
    std::uint64_t calls{}, ticks{}, owner{}, process{}, lost{};
    void add(const TaskCpu& sample) noexcept {
        calls += sample.calls;
        ticks += sample.ticks;
        owner += sample.owner;
        process += sample.process;
        lost += sample.lost;
    }
};
struct WeekTaskWindow {
    std::uint32_t image_size{};
    std::atomic<std::uint32_t> owner{};
    unsigned count{}, lost{};
    TaskTime pending[512]{};
    CpuReader read_cpu{};
    TaskCpu cpu[2]{};
    void begin(int slot, std::uint32_t tid, CpuReader reader = nullptr) noexcept {
        count = lost = 0;
        read_cpu = slot == 0 && image_size ? reader : nullptr;
        if (slot == 0) cpu[0] = cpu[1] = {};
        if (image_size && slot >= 0 && slot <= kTaskOnly) owner.store(tid, std::memory_order_release);
    }
    template<class Run, class Clock>
    void time(std::uint32_t tid, std::uintptr_t key, Run run, Clock now) {
        if (read_cpu && key < image_size) {
            for (unsigned i = 0; i < 2; ++i)
                if (key == kWeekCpuKeys[i]) return time_cpu(tid, key, run, now, cpu[i]);
        }
        time_wall(tid, key, run, now);
    }
private:
    template<class Run, class Clock>
    bool time_wall(std::uint32_t tid, std::uintptr_t key, Run& run, Clock& now) {
        owner.store(0, std::memory_order_release); // Nested tasks belong to the outer span.
        const auto a = now();
        try {
            run();
        } catch (...) {
            ++lost;
            owner.store(tid, std::memory_order_release);
            throw;
        }
        const auto b = now();
        const bool valid = key && key < image_size && a > 1 && b >= a && count < 512;
        if (!valid) ++lost;
        else pending[count++] = {static_cast<std::uint32_t>(key), 1, static_cast<std::uint64_t>(b - a)};
        owner.store(tid, std::memory_order_release);
        return valid;
    }
    template<class Run, class Clock>
    [[gnu::noinline]] void time_cpu(std::uint32_t tid, std::uintptr_t key, Run run, Clock now, TaskCpu& sample) {
        ++sample.lost; // Includes exceptions. Commit only a complete pair of readings.
        std::uint64_t owner_a{}, process_a{}, owner_b{}, process_b{};
        const bool ready = read_cpu(owner_a, process_a);
        if (!time_wall(tid, key, run, now) || !ready || !read_cpu(owner_b, process_b)
            || owner_b < owner_a || process_b < process_a) return;
        --sample.lost;
        sample.add({1, pending[count - 1].ticks, owner_b - owner_a, process_b - process_a});
    }
};
inline WeekTaskWindow week_task{};
struct WeekTaskReport {
    std::uint64_t n{}, lost{}, ticks{};
    TaskTime top[4]{};
};
struct WeekTaskTable {
    TaskTime by_key[512]{};
    std::uint64_t lost{};
    void commit(const WeekTaskWindow& src) noexcept {
        lost += src.lost;
        for (unsigned i = 0; i < src.count; ++i) {
            const auto& in = src.pending[i];
            unsigned pos = (in.key * 2654435761u) >> 23;
            unsigned tries = 0;
            while (tries < 512 && by_key[pos].key && by_key[pos].key != in.key) {
                pos = (pos + 1) & 511;
                ++tries;
            }
            if (tries == 512) { ++lost; continue; }
            auto& r = by_key[pos];
            r.key = in.key;
            ++r.calls;
            r.ticks += in.ticks;
        }
    }
    WeekTaskReport report() const noexcept {
        WeekTaskReport out{};
        out.lost = lost;
        for (auto r : by_key) {
            if (!r.key) continue;
            out.n += r.calls;
            out.ticks += r.ticks;
            for (auto& best : out.top) if (r.ticks > best.ticks) std::swap(r, best);
        }
        return out;
    }
};

struct SlowCommand {
    std::uint64_t seq{}, begin{}, end{};
    int h{};
    WeekTaskReport tasks{};
    unsigned role = 2;
    std::uint64_t owner{}, process{};
};
struct WeekPoint {
    std::uint64_t at{}, owner{}, process{}, qev{}, inv{}, ig{}, mov{};
};
struct RemoveSamples {
    std::uint64_t calls[2]{}, ticks[2]{}, owner_calls{}, owner_ticks{}, counter_ticks{};
};
struct WeekRow {
    WeekPoint total{};
    RemoveSamples samples{};
    std::uint64_t calls{}, peak_begin{}, peak_end{};
    int peak_h{};
};

// A separate stream per calling thread. Do not consume game RNG or use
// periodic sample positions that can alias the IG/movement iteration order.
inline bool sample_remove(std::uint32_t& x) noexcept {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return !(x & 255u);
}
inline std::atomic<std::uint64_t> week_live{};
void on_remove_sample(std::uint64_t token, bool ig, std::uint64_t a,
                      std::uint64_t b, std::uint64_t c) noexcept;
struct WeekScope {
    WeekPoint start{};
    int slot = -1;
    explicit WeekScope(int index) noexcept;
    void finish(int h, bool valid, unsigned role = 2) noexcept;
    ~WeekScope() noexcept { if (slot >= 0) finish(0, false); }
};
#endif

struct DiagState {
    std::atomic<std::uint32_t> hooks_mask{0};
    std::atomic<const char*> auto_resync_state{};
    std::atomic<std::uint64_t> active_mode{0};
    std::atomic<std::uint64_t> start_qpc{0};
    std::atomic<std::uint64_t> qpf{0};

    // Latest scalar state (wait-free reads for hooks & formatter)
    std::atomic<std::int32_t> last_tick_hours{0};
    std::atomic<std::uint64_t> last_session_gen{0};
    std::atomic<std::uint32_t> last_mp_role{0};
    std::atomic<std::uint32_t> max_mp_role{0};
    std::atomic<std::uint32_t> cur_tooltip_cnt{0};
    std::atomic<std::uint32_t> cur_dirty_150{0};
    std::atomic<std::uint32_t> cur_recent_input{0};
    std::atomic<std::uint32_t> last_raw_state{0}; // bits: 0=in_game, 1=raw_running, 2=pause_obj_ok, 3=pause_byte, 4=first_start_pending
    std::atomic<std::uint8_t> has_initial_tick{0};
    std::atomic<std::uint8_t> tick_advanced{0};
    std::atomic<std::int32_t> initial_tick_hours{0};
    std::atomic<std::int32_t> last_seen_tick_hours{0};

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
    std::atomic<std::uint64_t> gui_tip_skips{}, gui_tip_frames{};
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
    FreezeEntry freeze_peak{}; // Lifetime maximum, independent of reset_window.

    // MP OOS / Disconnect / Click-drop state (guarded by mp_lock)
    std::atomic_flag mp_lock = ATOMIC_FLAG_INIT;
    OosReport oos{};
    std::atomic<bool> oos_detail_lost{};
#ifdef V3_PROFILE
    struct SyncChecks {
        std::uint64_t checks{}, equal{};
        std::uint32_t first_tick{}, last_tick{}, first_diff_tick{};
        std::optional<std::int32_t> first_hour, last_hour, first_diff_hour;
        double first_s{}, last_s{}, first_diff_s{};
    } sync_checks{};
    std::atomic<std::uint64_t> sync_skipped{}, sync_lost{};

    bool track_checks() const noexcept {
        return (active_mode.load(std::memory_order_relaxed) & feature::mp_resync_guard) != 0;
    }

    std::atomic_flag week_lock = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> week_lost{}, sample_lost{};
    unsigned week_role{};
    WeekRow week[5]{};
    WeekTaskTable task_tables[3]{};
    TaskCpu task_cpu[2]{};
    std::atomic<std::uint64_t> slow_lost{};
    std::uint64_t slow_count{};
    SlowCommand slow[4]{}; // All-time peak plus the last three individual commands.
    RemoveSamples current{};
    std::uint32_t owner_id{};

    void lose_week(int slot) noexcept {
        (slot == kTaskOnly ? slow_lost : week_lost).fetch_add(1, std::memory_order_relaxed);
    }

    // Keep the scratch hash table off the ordinary command path. The phase table
    // is cumulative, so its top keys cannot be used to reconstruct this command.
    [[gnu::noinline]] void save_slow(int h, const WeekPoint& a, const WeekPoint& b, unsigned role) noexcept {
        WeekTaskTable one{};
        one.commit(week_task);
        auto& row = slow[1 + slow_count % 3];
        row = {++slow_count, a.at, b.at, h, one.report(), role, b.owner - a.owner, b.process - a.process};
        if (b.at - a.at > slow[0].end - slow[0].begin) slow[0] = row;
    }

    void on_week(int slot, int h, const WeekPoint& a, WeekPoint b, unsigned role = 2,
                 CpuReader slow_cpu = nullptr) noexcept {
        const auto freq = qpf.load(std::memory_order_relaxed);
        const bool long_cmd = week_task.image_size && freq && b.at > a.at && (b.at - a.at) / 2 >= freq;
        if (slot == kTaskOnly && a.at && b.at > a.at && !long_cmd) return;
        if (slot == kTaskOnly && long_cmd && slow_cpu && !slow_cpu(b.owner, b.process))
            return lose_week(slot);
        SpinGuard g(week_lock, 1);
        if (!g.locked || slot < 0 || slot > kTaskOnly || !a.at || b.at <= a.at ||
            a.at < start_qpc.load(std::memory_order_relaxed) || b.owner < a.owner ||
            b.process < a.process || b.qev < a.qev || b.inv < a.inv ||
            b.ig < a.ig || b.mov < a.mov) {
            lose_week(slot);
            return;
        }
        // One phase table per process. Never mix host and client totals after a role change.
        if (slot != kTaskOnly && week_role && role != week_role) return lose_week(slot);
        if (long_cmd) save_slow(h, a, b, role);
        if (slot == kTaskOnly) return;
        week_role = role;
        const int group = week_task_group(slot);
        if (week_task.image_size && group >= 0) task_tables[group].commit(week_task);
        if (week_task.image_size && slot == 0)
            for (unsigned i = 0; i < 2; ++i) task_cpu[i].add(week_task.cpu[i]);
        auto& r = week[slot];
        ++r.calls;
        r.total.at += b.at - a.at;
        r.total.owner += b.owner - a.owner;
        r.total.process += b.process - a.process;
        r.total.qev += b.qev - a.qev;
        r.total.inv += b.inv - a.inv;
        r.total.ig += b.ig - a.ig;
        r.total.mov += b.mov - a.mov;
        if (b.at - a.at > r.peak_end - r.peak_begin) {
            r.peak_h = h;
            r.peak_begin = a.at;
            r.peak_end = b.at;
        }
        for (int i = 0; i < 2; ++i) {
            r.samples.calls[i] += current.calls[i];
            r.samples.ticks[i] += current.ticks[i];
        }
        r.samples.owner_calls += current.owner_calls;
        r.samples.owner_ticks += current.owner_ticks;
        r.samples.counter_ticks += current.counter_ticks;
    }

    void write_week(BufWriter& w, std::uint64_t freq) noexcept {
        WeekRow rows[5];
        WeekTaskReport reports[3]{};
        TaskCpu cpu[2]{};
        SlowCommand commands[4]{};
        std::uint64_t count{};
        unsigned role{};
        {
            SpinGuard g(week_lock, 1);
            if (!g.locked || !freq) return w.printf("[diag_week] unavailable=1\n");
            std::memcpy(rows, week, sizeof(rows));
            std::memcpy(cpu, task_cpu, sizeof(cpu));
            role = week_role;
            count = slow_count;
            if (count) std::memcpy(commands, slow, sizeof(commands));
            if (week_task.image_size)
                for (int i = 0; i < 3; ++i) reports[i] = task_tables[i].report();
        }
        w.printf("[diag_week] lost=%llu sample_lost=%llu id=0x308a sample=1/256 role=%u\n",
                 week_lost.load(), sample_lost.load(), role);
        const auto write_tasks = [&](const WeekTaskReport& tasks) {
            w.printf(" n=%llu ms=%.1f lost=%llu top_rva_n_ms=",
                     tasks.n, qpc_to_ms(tasks.ticks, freq), tasks.lost);
            for (const auto& e : tasks.top) if (e.key)
                w.printf("%s%x/%u/%.1f", &e == tasks.top ? "" : ",", e.key, e.calls, qpc_to_ms(e.ticks, freq));
            w.printf("\n");
        };
        for (int i = 0; i < 5; ++i) {
            const auto& r = rows[i];
            if (!r.calls) continue;
            const auto& t = r.total;
            const auto& s = r.samples;
            w.printf("phase=%d n=%llu wall_ms=%.1f owner_ms=%.1f process_ms=%.1f qev_ms=%.1f inv_ms=%.1f "
                     "ig_fb=%llu mov_fb=%llu peak_h=%d peak_ms=%.0f..%.0f "
                     "ig_sample=%llu/%.3fms mov_sample=%llu/%.3fms owner_sample=%llu/%.3fms count_ms=%.3f\n",
                     kWeekPhase[i], r.calls, qpc_to_ms(t.at, freq), t.owner / 10000.0, t.process / 10000.0,
                     qpc_to_ms(t.qev, freq), qpc_to_ms(t.inv, freq), t.ig, t.mov, r.peak_h,
                     rel_seconds(r.peak_begin, freq) * 1000, rel_seconds(r.peak_end, freq) * 1000,
                     s.calls[0], qpc_to_ms(s.ticks[0], freq), s.calls[1], qpc_to_ms(s.ticks[1], freq),
                     s.owner_calls, qpc_to_ms(s.owner_ticks, freq), qpc_to_ms(s.counter_ticks, freq));
            const int group = week_task_group(i);
            if (week_task.image_size && group >= 0) {
                w.printf("tasks_phase=%d", kWeekPhase[i]);
                write_tasks(reports[group]);
                if (i == 0) for (unsigned j = 0; j < 2; ++j) {
                    const auto& c = cpu[j];
                    w.printf("task_cpu=%x phase=42 n=%llu wall_ms=%.1f owner_ms=%.1f process_ms=%.1f lost=%llu\n",
                             kWeekCpuKeys[j], c.calls, qpc_to_ms(c.ticks, freq), c.owner / 10000.0,
                             c.process / 10000.0, c.lost);
                }
            }
        }
        if (count || slow_lost.load()) {
            w.printf("[diag_slow] count=%llu lost=%llu\n", count, slow_lost.load());
            for (const auto& cmd : commands) {
                if (!cmd.seq || (&cmd != commands && cmd.seq == commands[0].seq)) continue;
                w.printf("tasks_slow=%llu role=%u h=%d span_ms=%.0f..%.0f wall_ms=%.1f owner_ms=%.1f process_ms=%.1f",
                         cmd.seq, cmd.role, cmd.h, rel_seconds(cmd.begin, freq) * 1000,
                         rel_seconds(cmd.end, freq) * 1000, qpc_to_ms(cmd.end - cmd.begin, freq),
                         cmd.owner / 10000.0, cmd.process / 10000.0);
                write_tasks(cmd.tasks);
            }
        }
    }

    struct NetCall {
        std::atomic<std::uint64_t> peak{}, zero{};
    } net_ser, net_cmd, net_xfer, net_send;
    std::atomic<std::uint64_t> net_bad_time{};

    void on_net_return(NetCall& call, std::uint64_t begin, std::uint64_t end, bool ok) noexcept {
        if (!track_checks()) return;
        if (!ok) call.zero.fetch_add(1, std::memory_order_relaxed);
        const auto base = start_qpc.load(std::memory_order_relaxed);
        const auto hz = qpf.load(std::memory_order_relaxed);
        if (!base || !hz || begin < base || end < begin) {
            net_bad_time.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        // One coherent peak across callers. High half = rounded duration, low = end + 1.
        const auto elapsed = qpc_to_ms(end - begin, hz) + 0.5;
        const auto stop = qpc_to_ms(end - base, hz) + 0.5;
        if (stop >= UINT32_MAX) {
            net_bad_time.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        atomic_max_u64(call.peak, (static_cast<std::uint64_t>(elapsed) << 32) |
                                  (static_cast<std::uint64_t>(stop) + 1));
    }

    static void write_peak(BufWriter& w, const char* name, const NetCall& call) noexcept {
        const auto peak = call.peak.load(std::memory_order_relaxed);
        if (!peak) return w.printf(" %s_peak_ms=na", name);
        const auto stop = static_cast<std::uint32_t>(peak) - 1u;
        w.printf(" %s_peak_ms=%u..%u", name, stop - static_cast<std::uint32_t>(peak >> 32), stop);
    }

    void on_sync_check(bool valid, bool equal, std::uint32_t tick, std::uint64_t now,
                       std::uint64_t freq, std::optional<std::int32_t> hour = {}) noexcept {
        if (!valid || !freq || !now) {
            sync_skipped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        SpinGuard g(mp_lock, 1);
        if (!g.locked) {
            sync_lost.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        auto& s = sync_checks;
        const auto t = rel_seconds(now, freq);
        if (!equal && s.checks == s.equal) {
            s.first_diff_tick = tick;
            s.first_diff_hour = hour;
            s.first_diff_s = t;
        }
        if (s.checks++ == 0) {
            s.first_tick = tick;
            s.first_hour = hour;
            s.first_s = t;
        }
        s.last_tick = tick;
        s.last_hour = hour;
        s.last_s = t;
        s.equal += equal;
    }
#else
    struct RelSyncChecks {
        std::uint64_t checks{};
        std::uint64_t equal{};
        std::uint32_t first_tick{};
        std::uint32_t last_tick{};
        bool has_diff{};
        bool has_oos_h{};
        std::uint32_t first_diff_tick{};
        std::int32_t first_diff_h{};
        std::uint32_t oos_role{};
        std::uint64_t oos_gen{};
    } rel_sync{};

    void on_rel_sync_check(bool equal, std::uint32_t tick, std::int32_t hour,
                           std::uint32_t role, std::uint64_t gen) noexcept {
        SpinGuard g(mp_lock, equal ? 1 : 4000);
        if (!g.locked) return;
        if (rel_sync.checks++ == 0) rel_sync.first_tick = tick;
        rel_sync.last_tick = tick;
        if (equal) {
            ++rel_sync.equal;
        } else if (!rel_sync.has_diff) {
            rel_sync.has_diff = true;
            rel_sync.has_oos_h = true;
            rel_sync.first_diff_tick = tick;
            rel_sync.first_diff_h = hour;
            rel_sync.oos_role = role;
            rel_sync.oos_gen = gen;
        }
    }

    void record_oos_context(std::int32_t hour, std::uint32_t role, std::uint64_t gen) noexcept {
        SpinGuard g(mp_lock);
        if (!g.locked || rel_sync.oos_role != 0u) return;
        rel_sync.has_oos_h = true;
        rel_sync.first_diff_h = hour;
        rel_sync.oos_role = role;
        rel_sync.oos_gen = gen;
    }
#endif
    std::atomic<std::uint64_t> discon_total{};
    std::uint32_t discon_write_idx = 0;
    std::uint32_t discon_count = 0;
    DisconnectEntry disconnects[kDisconnectCap]{};
    std::atomic<std::uint64_t> click_drop_total{};
    std::atomic<std::uint64_t> system_no_serial{};
    std::atomic<std::uint64_t> astar_mp_bypass{};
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
                if (dur_ms >= kAlertFreezeMs && dur_ms > freeze_peak.dur_ms) freeze_peak = e;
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

    void observe_role(std::uint8_t mp_role) noexcept {
        last_mp_role.store(mp_role, std::memory_order_relaxed);
        atomic_max_u32(max_mp_role, mp_role);
    }

    void record_raw_state(bool in_game, bool raw_running, bool pause_obj_ok,
                          bool pause_byte, bool first_start_pending) noexcept {
        const std::uint32_t bits =
            (in_game ? 1u : 0u) |
            (raw_running ? 2u : 0u) |
            (pause_obj_ok ? 4u : 0u) |
            (pause_byte ? 8u : 0u) |
            (first_start_pending ? 16u : 0u);
        last_raw_state.store(bits, std::memory_order_relaxed);
    }

    bool compute_effective_running(bool in_game, bool raw_running,
                                   bool first_start_pending, std::uint8_t mp_role,
                                   std::int32_t tick_hours) noexcept {
        if (!in_game) {
            has_initial_tick.store(0u, std::memory_order_relaxed);
            tick_advanced.store(0u, std::memory_order_relaxed);
            initial_tick_hours.store(0, std::memory_order_relaxed);
            last_seen_tick_hours.store(0, std::memory_order_relaxed);
            return false;
        }
        bool advanced = tick_advanced.load(std::memory_order_relaxed) != 0;
        if (has_initial_tick.load(std::memory_order_relaxed) == 0) {
            initial_tick_hours.store(tick_hours, std::memory_order_relaxed);
            last_seen_tick_hours.store(tick_hours, std::memory_order_relaxed);
            has_initial_tick.store(1u, std::memory_order_relaxed);
            advanced = false;
        } else {
            const std::int32_t init_h = initial_tick_hours.load(std::memory_order_relaxed);
            const std::int32_t prev_h = last_seen_tick_hours.load(std::memory_order_relaxed);
            if (tick_hours < prev_h) {
                initial_tick_hours.store(tick_hours, std::memory_order_relaxed);
                tick_advanced.store(0u, std::memory_order_relaxed);
                advanced = false;
            } else if (!advanced && tick_hours > init_h) {
                tick_advanced.store(1u, std::memory_order_relaxed);
                advanced = true;
            }
            last_seen_tick_hours.store(tick_hours, std::memory_order_relaxed);
        }
        return raw_running && (!first_start_pending || mp_role != 0u || advanced);
    }

    void on_graphics_sample(std::uint64_t now_qpc, std::uint64_t freq,
                            bool in_game, bool running, std::int32_t speed,
                            std::uint8_t mp_role, std::int32_t tick_hours,
                            bool recent_input, bool pacing_armed,
                            bool past_startup_grace, std::uint64_t gfx_qpc_dur,
                            std::uint64_t qev_qpc_total,
                            bool has_raw_flags = false, bool raw_running = false,
                            bool pause_obj_ok = false, bool pause_byte = false,
                            bool first_start_pending = false) noexcept {
        if (freq == 0) freq = qpf.load(std::memory_order_relaxed);
        last_tick_hours.store(tick_hours, std::memory_order_relaxed);
        observe_role(mp_role);
        cur_recent_input.store(recent_input ? 1u : 0u, std::memory_order_relaxed);
        if (has_raw_flags) {
            record_raw_state(in_game, raw_running, pause_obj_ok, pause_byte, first_start_pending);
            running = compute_effective_running(in_game, raw_running, first_start_pending,
                                                mp_role, tick_hours);
        }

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
                    if (!in_game) day_open = false;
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

    void on_gui_update_sample(std::uint32_t before, std::uint32_t after, bool dirty_150,
                              bool focus_same, bool recent_input, bool skipped) noexcept {
        const auto tooltip_cnt = before > after ? before : after;
        if (before) {
            gui_tip_frames.fetch_add(1, std::memory_order_relaxed);
            if (skipped) gui_tip_skips.fetch_add(1, std::memory_order_relaxed);
        }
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
        if (cmd_id == 0x5b23 || cmd_id == 0x29b8 || cmd_id == 0x308a || cmd_id == 0x5b22) {
            system_no_serial.fetch_add(1, std::memory_order_relaxed);
            return;
        }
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
        bool invalid_cmd_oos = false;
        if (msg && msg->ptr && msg->len > 0) {
            const std::size_t clamped = msg->len <= kMaxPdxMsgLen ? msg->len : kMaxPdxMsgLen;
            const auto n = sanitize_and_redact(clean_msg, sizeof(clean_msg), msg->ptr, clamped);
            invalid_cmd_oos = contains_oos_invalid_cmd({clean_msg, n}) ||
                (clamped >= kLogMsgMax && contains_oos_invalid_cmd({msg->ptr, clamped}));
        }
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
            if (!g.locked) {
                oos_detail_lost.store(true, std::memory_order_relaxed);
            } else if (!oos.detected) {
                oos.detected = true;
                oos.first_oos_rel_s = rel_seconds(now_qpc, freq);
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
            if (!g.locked) {
                oos_detail_lost.store(true, std::memory_order_relaxed);
            } else {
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
                    for (std::int32_t i = 0; i < n; ++i) {
                        if (local_u32[i] != remote_u32[i]) {
                            // Keep mis exact so a clipped category list cannot pass as complete.
                            const auto slot = oos.mismatch_count++;
                            if (slot >= kOosMismatchCap) continue;
                            OosMismatch& m = oos.mismatches[slot];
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

        const std::uint32_t rs = last_raw_state.load(std::memory_order_relaxed);
        w.printf("[diag_runtime] hooks_mask=0x%x active_mode=%llu mp_role=%u max_mp=%u uptime_s=%.1f days=%u raw_state=ig:%u,run:%u,pobj:%u,pb:%u,fsp:%u",
                 hooks_mask.load(std::memory_order_relaxed),
                 static_cast<unsigned long long>(active_mode.load(std::memory_order_relaxed)),
                 last_mp_role.load(std::memory_order_relaxed),
                 max_mp_role.load(std::memory_order_relaxed),
                 rel_seconds(now_qpc, freq),
                 snap_days,
                 (rs & 1u) ? 1u : 0u,
                 (rs & 2u) ? 1u : 0u,
                 (rs & 4u) ? 1u : 0u,
                 (rs & 8u) ? 1u : 0u,
                 (rs & 16u) ? 1u : 0u);
        if (day_ok) {
            w.printf(" day_hist=%llu,%llu,%llu,%llu,%llu,%llu,%llu",
                     static_cast<unsigned long long>(snap_hist[0]),
                     static_cast<unsigned long long>(snap_hist[1]),
                     static_cast<unsigned long long>(snap_hist[2]),
                     static_cast<unsigned long long>(snap_hist[3]),
                     static_cast<unsigned long long>(snap_hist[4]),
                     static_cast<unsigned long long>(snap_hist[5]),
                     static_cast<unsigned long long>(snap_hist[6]));
        } else {
            w.printf(" day_hist=contended");
        }
        w.printf(" last_h=%d gen=%llu\n",
                 last_tick_hours.load(std::memory_order_relaxed),
                 static_cast<unsigned long long>(last_session_gen.load(std::memory_order_relaxed)));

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
        w.printf("[diag_gui_pace] spd1..5=%llu,%llu,%llu,%llu,%llu paused=%llu menu=%llu armed=%llu/%llu inp=%llu/%llu grace_tr=%llu gui_skip=%llu gui_run=%llu tt_max=%u dirty150=%llu focus_chg=%llu tt_skip=%llu/%llu\n",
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
                 static_cast<unsigned long long>(gui_focus_chg.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(gui_tip_skips.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(gui_tip_frames.load(std::memory_order_relaxed)));

        // MP section
        OosReport snap_oos{};
        std::uint32_t snap_dc_n = 0;
        std::uint32_t snap_dc_w = 0;
        DisconnectEntry snap_dc[kDisconnectCap]{};
        std::uint32_t snap_cd_n = 0;
        ClickDropEntry snap_cd[kClickDropCap]{};
        bool mp_ok = false;
#ifdef V3_PROFILE
        SyncChecks checks{};
#else
        RelSyncChecks snap_rs{};
#endif
        {
            SpinGuard g(mp_lock, 2000);
            if (g.locked) {
                mp_ok = true;
                snap_oos = oos;
#ifdef V3_PROFILE
                checks = sync_checks;
#else
                snap_rs = rel_sync;
#endif
                snap_dc_n = discon_count;
                snap_dc_w = discon_write_idx;
                std::memcpy(snap_dc, disconnects, sizeof(snap_dc));
                snap_cd_n = click_drop_count;
                std::memcpy(snap_cd, click_drops, sizeof(snap_cd));
            }
        }
        if (const auto* state = auto_resync_state.load())
            w.printf("[diag_auto_resync] state=%s\n", state);
        const bool lost = oos_detail_lost.load(std::memory_order_relaxed);
        const char* status = snap_oos.detected || lost ? "1" : mp_ok ? "0" : "unknown";
        w.printf("[diag_mp] oos=%s/%.1fs dump=%u sync=%u mis=%u discon=%llu inv_cmd_oos=%llu lag=%llu/blk=%llu/max_stk=%llu/ht=%u/bnd=%d click_drops=%llu system_no_serial=%llu join_ser=%llu/%.1fms xfer=%llu steam=%llu/%lluB/stalls=%llu astar_mp_bypass=%llu snapshot_ok=%u dump_scope=client_diff native_dump=unknown\n",
                 status,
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
                 static_cast<unsigned long long>(system_no_serial.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(host_ser_calls.load(std::memory_order_relaxed)),
                 qpc_to_ms(host_ser_qpc_total.load(std::memory_order_relaxed), freq),
                 static_cast<unsigned long long>(xfer_start_calls.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(steam_send_calls.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(steam_send_bytes.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(steam_send_stalls.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(astar_mp_bypass.load(std::memory_order_relaxed)),
                 mp_ok && !lost ? 1u : 0u);
#ifdef V3_PROFILE
        if (track_checks()) {
            const auto skipped = sync_skipped.load(), dropped = sync_lost.load();
            if (!mp_ok) w.printf("[diag_sync] unavailable=1\n");
            else {
                w.printf("[diag_sync] checks=%llu equal=%llu skipped=%llu lost=%llu first_tick=%u last_tick=%u first_s=%.3f last_s=%.3f",
                         checks.checks, checks.equal, skipped, dropped,
                         checks.first_tick, checks.last_tick, checks.first_s, checks.last_s);
                const auto hour = [&](const char* key, std::optional<std::int32_t> h) {
                    if (h) w.printf(" %s=%d", key, *h);
                    else w.printf(" %s=unknown", key);
                };
                hour("first_hour", checks.first_hour);
                hour("last_hour", checks.last_hour);
                if (checks.checks != checks.equal) {
                    w.printf(" first_diff_tick=%u", checks.first_diff_tick);
                    hour("first_diff_hour", checks.first_diff_hour);
                    w.printf(" first_diff_s=%.3f\n", checks.first_diff_s);
                } else w.printf(" first_diff_tick=unknown first_diff_hour=unknown first_diff_s=unknown\n");
            }
            w.printf("[diag_net] send_total_ms=%.1f bad_time=%llu",
                     qpc_to_ms(steam_send_qpc_total.load(), freq), net_bad_time.load());
            write_peak(w, "ser", net_ser);
            write_peak(w, "sess", net_cmd);
            write_peak(w, "xfer", net_xfer);
            write_peak(w, "send", net_send);
            constexpr auto required = kHookPdxLog | kHookOosDetected | kHookOosDump |
                kHookSessCmdExec | kHookHotjoinSer | kHookXferStart | kHookSteamSend;
            const auto missing = required & ~hooks_mask.load(std::memory_order_relaxed);
            const char* evidence = !mp_ok || skipped || dropped || lost ? "incomplete" :
                !checks.checks && max_mp_role.load() != 1 ? "na" :
                !checks.checks || (missing & kHookOosDump) ? "missing" : "observed";
            w.printf("\n[diag_error] pdx_errors=%llu ser_zero=%llu xfer_null=%llu send_zero=%llu "
                     "missing_hooks=0x%x oos_detail_lost=%u client_checks=%s\n",
                     pdx_error_logs.load(), net_ser.zero.load(), net_xfer.zero.load(),
                     net_send.zero.load(), missing, lost ? 1u : 0u, evidence);
            write_week(w, freq);
        }
#else
        if (mp_ok && (snap_rs.checks > 0 || snap_oos.detected)) {
            w.printf("[diag_sync] checks=%llu equal=%llu first_tick=%u last_tick=%u",
                     static_cast<unsigned long long>(snap_rs.checks),
                     static_cast<unsigned long long>(snap_rs.equal),
                     snap_rs.first_tick, snap_rs.last_tick);
            if (snap_rs.has_diff) {
                w.printf(" first_diff_tick=%u", snap_rs.first_diff_tick);
            } else {
                w.printf(" first_diff_tick=unknown");
            }
            if (snap_rs.has_diff || snap_rs.has_oos_h) {
                w.printf(" first_diff_h=%d", snap_rs.first_diff_h);
            } else {
                w.printf(" first_diff_h=unknown");
            }
            w.printf(" oos_role=%u oos_gen=%llu\n",
                     snap_rs.oos_role,
                     static_cast<unsigned long long>(snap_rs.oos_gen));
        }
#endif
        if (mp_ok) {
#ifdef V3_PROFILE
            const bool names_only = track_checks();
#else
            constexpr bool names_only = false;
#endif
            if (!names_only && snap_oos.detected && snap_oos.local_cnt != snap_oos.remote_cnt) {
                w.printf("oos_diff: cnt_mismatch=%d:%d\n", snap_oos.local_cnt, snap_oos.remote_cnt);
            } else if (snap_oos.mismatch_count > 0 && snap_oos.local_cnt == snap_oos.remote_cnt) {
                w.printf("oos_diff:");
                const auto lim = std::min<std::uint32_t>(snap_oos.mismatch_count, kOosMismatchCap);
                for (std::uint32_t i = 0; i < lim; ++i) {
                    const OosMismatch& m = snap_oos.mismatches[i];
                    if (names_only) {
                        w.printf(" [%u:%s]", m.idx, m.cat);
                        continue;
                    }
                    w.printf(" [%u:%s %08x!=%08x]", m.idx, m.cat, m.local_val, m.remote_val);
                }
                if (!names_only && snap_oos.mismatch_count > lim) {
                    w.printf(" (+%u_more)", snap_oos.mismatch_count - lim);
                }
                w.printf("\n");
            }
            if (snap_dc_n > 0) {
                const std::uint32_t show = std::min(snap_dc_n, static_cast<std::uint32_t>(kDisconnectCap));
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
        FreezeEntry peak{};
        bool fr_ok = false;
        {
            SpinGuard g(freeze_lock, 2000);
            if (g.locked) {
                fr_ok = true;
                snap_fr_n = freeze_count;
                snap_fr_w = freeze_write_idx;
                std::memcpy(snap_fr, freezes, sizeof(snap_fr));
                peak = freeze_peak;
                if (reset_window) {
                    freeze_count = 0;
                    freeze_write_idx = 0;
                }
            }
        }
        const double max_ms = qpc_to_ms(freeze_max_qpc.load(std::memory_order_relaxed), freq);
        w.printf("[diag_freezes] total=%llu max_ms=%.1f\n",
                 static_cast<unsigned long long>(freeze_total.load(std::memory_order_relaxed)), max_ms);
        const auto write_freeze = [&](const FreezeEntry& f) {
            w.printf("t=%.1fs h=%d kind=%s dur=%.1fms mp=%u tt=%u d150=%u inp=%u\n",
                     f.rel_s, f.tick_hours, freeze_kind_name(f.kind), f.dur_ms,
                     static_cast<unsigned>(f.mp_role), f.tooltip_cnt,
                     static_cast<unsigned>(f.dirty_150), static_cast<unsigned>(f.recent_input));
        };
        if (fr_ok && snap_fr_n > 0) {
            const std::uint32_t show = std::min(snap_fr_n, 10u);
            for (std::uint32_t k = 0; k < show; ++k) {
                const std::uint32_t idx =
                    (snap_fr_w + kFreezeRingCap - show + k) % kFreezeRingCap;
                write_freeze(snap_fr[idx]);
            }
        }

        if (max_ms >= kAlertFreezeMs) {
            w.printf("[diag_freeze_peak] ");
            if (fr_ok && peak.dur_ms == max_ms) write_freeze(peak);
            else w.printf("unavailable=1\n");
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
// Before the call, valid marks the verified Save return site. Afterwards it is the native result.
using HotjoinSerObserver = void (*)(void* self, void* out_buf, bool is_post, bool valid) noexcept;
using XferStartObserver = void (*)(void* mgr, const void* info, bool is_post, void* result) noexcept;
struct XferStartScope {
    XferStartObserver obs;
    void* mgr;
    const void* info;
    void* result{};
    XferStartScope(XferStartObserver fn, void* m, const void* i) noexcept : obs(fn), mgr(m), info(i) {
        if (obs) obs(mgr, info, false, nullptr);
    }
    // Balance the observer even if native transfer creation unwinds.
    ~XferStartScope() noexcept { if (obs) obs(mgr, info, true, result); }
};
using SteamSendObserver = void (*)(void* ctx, const void* peer, const void* data,
                                   std::uint32_t size, std::uint8_t reliable,
                                   bool is_post, bool result) noexcept;
using InvScore167OrigFn = std::uintptr_t (*)(void* pool, std::int32_t mode);
// Not noexcept: native 0x167fca0 and its inner calls may unwind via C++/SEH exceptions.
using InvScore167Delegate = std::uintptr_t (*)(void* pool, std::int32_t mode,
                                               InvScore167OrigFn orig);

void set_hotjoin_ser_observer(HotjoinSerObserver cb) noexcept;
void set_xfer_start_observer(XferStartObserver cb) noexcept;
void set_steam_send_observer(SteamSendObserver cb) noexcept;
void set_inv_score_167_delegate(InvScore167Delegate cb) noexcept;

// Runtime module entry points (implemented in mp_gui_diag.cpp).
std::uint32_t prepare(unsigned char* base, std::uint64_t mode, bool player_paths) noexcept;
std::uint32_t prepare(unsigned char* base, std::uint64_t mode) noexcept;
bool is_167fca0_hooked() noexcept;
#ifdef V3_PROFILE
std::uint64_t start_qpc() noexcept;
#endif
std::size_t format_summary(char* buf, std::size_t cap, bool reset_window) noexcept;
bool has_pending_alert() noexcept;

struct GraphicsRawFlags {
    bool raw_running = false;
    bool pause_obj_ok = false;
    bool pause_byte = false;
    bool first_start_pending = false;
};

// Feeders called from pace.cpp and gui_update_fast.cpp.
void on_graphics_sample(std::int64_t now_qpc, std::int64_t qpf,
                        bool in_game, bool running, std::int32_t speed,
                        std::uint8_t mp_role, std::int32_t tick_hours,
                        bool recent_input, bool pacing_armed,
                        bool past_startup_grace, std::int64_t gfx_qpc_dur) noexcept;
void on_graphics_sample(std::int64_t now_qpc, std::int64_t qpf,
                        bool in_game, bool running, std::int32_t speed,
                        std::uint8_t mp_role, std::int32_t tick_hours,
                        bool recent_input, bool pacing_armed,
                        bool past_startup_grace, std::int64_t gfx_qpc_dur,
                        GraphicsRawFlags raw_flags) noexcept;
void on_gui_update_sample(std::uint32_t before, std::uint32_t after, bool dirty_150,
                          bool focus_same, bool recent_input, bool skipped) noexcept;
void on_mp_click_drop(std::uint32_t cmd_id, std::int32_t tick_hours) noexcept;
void on_mp_astar_bypass() noexcept;

} // namespace v3::mp_gui_diag
