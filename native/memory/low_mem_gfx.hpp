#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::low_mem_gfx {

// 17 GiB catches nominal 16 GB Windows systems (~15.7–16.0 GiB usable)
// while leaving 24 GB / 32 GB+ systems unaffected under V3PERF_LOW_MEM=auto.
inline constexpr std::uint64_t kLowMemThresholdBytes = 17ULL * 1024ULL * 1024ULL * 1024ULL;
inline constexpr unsigned kDefaultTexStreamCacheMb = 2048u;
inline constexpr unsigned kMinTexStreamCacheMb = 128u;
inline constexpr unsigned kMaxTexStreamCacheMb = 4096u;
inline constexpr std::uint64_t kTrimPauseThresholdMs = 30000ULL;

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
inline constexpr std::uintptr_t kRvaCreateRenderBackend = 0x3c5da70u;
inline constexpr std::uintptr_t kCallCreateRenderBackend = 0x37a9d2au;
inline constexpr std::uintptr_t kRetCreateRenderBackend = 0x37a9d33u;
inline constexpr std::uintptr_t kRvaDx11BackendPtr = 0x5c71208u;
inline constexpr std::uintptr_t kRvaDx11Init = 0x3c8e780u;
inline constexpr std::uintptr_t kRvaDx11Shutdown = 0x3c909d0u;
inline constexpr std::uintptr_t kRvaDx11Dtor = 0x3c8e4d0u;

inline constexpr std::size_t kRenderCfgTexStreamOff = 0x14u;
inline constexpr std::size_t kRenderCfgCacheBytesOff = 0x18u;
inline constexpr std::size_t kDx11DeviceOff = 0x2c0u;
inline constexpr std::size_t kDx11DxgiDeviceOff = 0x2d8u;

enum class LowMemMode : std::uint8_t {
    auto_detect = 0,
    force_on = 1,
    force_off = 2,
};

inline bool ascii_eq_ci(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

inline LowMemMode parse_low_mem_mode(const char* value) noexcept {
    if (!value || value[0] == '\0' || ascii_eq_ci(value, "auto"))
        return LowMemMode::auto_detect;
    if (ascii_eq_ci(value, "1") || ascii_eq_ci(value, "on") || ascii_eq_ci(value, "true"))
        return LowMemMode::force_on;
    if (ascii_eq_ci(value, "0") || ascii_eq_ci(value, "off") || ascii_eq_ci(value, "false"))
        return LowMemMode::force_off;
    return LowMemMode::auto_detect;
}

inline bool is_low_mem_active(LowMemMode mode, std::uint64_t total_phys_bytes) noexcept {
    if (mode == LowMemMode::force_on) return true;
    if (mode == LowMemMode::force_off) return false;
    return total_phys_bytes > 0 && total_phys_bytes <= kLowMemThresholdBytes;
}

inline unsigned parse_tex_stream_mb(const char* value) noexcept {
    if (!value || value[0] == '\0') return kDefaultTexStreamCacheMb;
    std::uint64_t acc = 0;
    for (std::size_t i = 0; value[i] != '\0'; ++i) {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        if (ch < '0' || ch > '9') return kDefaultTexStreamCacheMb;
        acc = acc * 10u + static_cast<std::uint64_t>(ch - '0');
        if (acc > kMaxTexStreamCacheMb) return kDefaultTexStreamCacheMb;
    }
    if (acc < kMinTexStreamCacheMb) return kDefaultTexStreamCacheMb;
    return static_cast<unsigned>(acc);
}

inline bool env_is_zero(const char* value) noexcept {
    return value != nullptr && value[0] == '0' && value[1] == '\0';
}

inline bool env_is_one(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

// Resolves V3PERF_FORCE_TEX_STREAM (0 forces off, 1 forces on, unset follows low_mem).
inline bool resolve_tex_stream_enabled(bool low_mem_on, const char* force_env) noexcept {
    if (env_is_zero(force_env)) return false;
    if (env_is_one(force_env)) return true;
    return low_mem_on;
}

// Saves/restores cfg[0x14] (bool) and cfg[0x18] (uint64_t) around 0x3c5da70 so
// global settings (0x5c957b8 / 0x5c93ac8) and disk pdx_settings.json stay untouched.
struct TexStreamOverrideGuard {
    unsigned char* cfg = nullptr;
    std::uint8_t old_enabled = 0;
    std::uint64_t old_cache_bytes = 0;
    bool applied = false;

    TexStreamOverrideGuard(unsigned char* render_cfg, bool want_enable,
                           unsigned cache_mb) noexcept {
        if (!render_cfg || !want_enable) return;
        const std::uint8_t cur_enabled = render_cfg[kRenderCfgTexStreamOff];
        if (cur_enabled != 0) return;
        cfg = render_cfg;
        old_enabled = cur_enabled;
        std::memcpy(&old_cache_bytes, render_cfg + kRenderCfgCacheBytesOff,
                    sizeof(old_cache_bytes));
        const std::uint8_t on = 1u;
        const std::uint64_t bytes = static_cast<std::uint64_t>(cache_mb) << 20;
        render_cfg[kRenderCfgTexStreamOff] = on;
        std::memcpy(render_cfg + kRenderCfgCacheBytesOff, &bytes, sizeof(bytes));
        applied = true;
    }

    ~TexStreamOverrideGuard() noexcept {
        if (!applied || !cfg) return;
        cfg[kRenderCfgTexStreamOff] = old_enabled;
        std::memcpy(cfg + kRenderCfgCacheBytesOff, &old_cache_bytes,
                    sizeof(old_cache_bytes));
    }

    TexStreamOverrideGuard(const TexStreamOverrideGuard&) = delete;
    TexStreamOverrideGuard& operator=(const TexStreamOverrideGuard&) = delete;
};

// Render-thread edge detector for IDXGIDevice3::Trim():
// Coalesce minimize, long pause, post-load and memory pressure events.
struct TrimEdgeTracker {
    bool initialized = false;
    bool was_iconic = false;
    bool pause_trimmed = false;
    std::uint64_t pause_start_ms = 0;
    std::uint64_t last_gen = 0;
    bool under_pressure = false;
    static constexpr unsigned rearm_samples = 30;
    unsigned normal_samples = rearm_samples;

    // Allow for a ~1.5 GiB autosave spike. Re-arm only after another GiB is available.
    bool commit_pressure(std::uint64_t available) noexcept {
        if (available >= (3ULL << 30)) under_pressure = false;
        if (under_pressure || available > (2ULL << 30)) return false;
        under_pressure = true;
        return true;
    }

    // A successful OS sample at most once per second. Avoid repeated trims
    // when available physical memory fluctuates around the Windows threshold.
    bool physical_pressure(bool low) noexcept {
        if (!low) {
            if (normal_samples < rearm_samples) ++normal_samples;
            return false;
        }
        const bool trigger = normal_samples == rearm_samples && !under_pressure;
        normal_samples = 0;
        return trigger;
    }

    bool update(bool iconic, bool paused, std::uint64_t now_ms,
                std::uint64_t session_gen) noexcept {
        if (!initialized) {
            initialized = true;
            was_iconic = iconic;
            last_gen = session_gen;
            if (paused) pause_start_ms = now_ms;
            return false;
        }
        bool should_trim = false;
        if (iconic && !was_iconic) {
            should_trim = true;
        }
        was_iconic = iconic;

        if (session_gen != last_gen) {
            last_gen = session_gen;
            should_trim = true;
        }

        if (paused) {
            if (pause_start_ms == 0) {
                pause_start_ms = now_ms;
                pause_trimmed = false;
            } else if (!pause_trimmed && now_ms >= pause_start_ms &&
                       (now_ms - pause_start_ms) >= kTrimPauseThresholdMs) {
                pause_trimmed = true;
                should_trim = true;
            }
        } else {
            pause_start_ms = 0;
            pause_trimmed = false;
        }
        return should_trim;
    }
};

// Format process-unique event name "Local\V3PerfTasksReady_<pid>" (zero heap).
inline bool format_tasks_ready_event_name(unsigned long pid, wchar_t* out,
                                          std::size_t cap) noexcept {
    if (!out || cap < 36) return false;
    static constexpr wchar_t kPrefix[] = L"Local\\V3PerfTasksReady_";
    constexpr std::size_t kPrefixLen = (sizeof(kPrefix) / sizeof(wchar_t)) - 1u;
    std::size_t pos = 0;
    for (; pos < kPrefixLen; ++pos) out[pos] = kPrefix[pos];
    wchar_t digits[16]{};
    std::size_t dlen = 0;
    unsigned long v = pid;
    do {
        digits[dlen++] = static_cast<wchar_t>(L'0' + (v % 10ul));
        v /= 10ul;
    } while (v != 0ul && dlen < 16);
    if (pos + dlen + 1 > cap) return false;
    while (dlen > 0) out[pos++] = digits[--dlen];
    out[pos] = L'\0';
    return true;
}

bool prepare(unsigned char* base, bool enabled, bool graphics_tick) noexcept;
bool active() noexcept;
void maybe_trim_on_render_thread(bool paused, std::uint64_t now_ms,
                                 std::uint64_t session_gen) noexcept;
std::size_t format_summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::low_mem_gfx
