#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace v3::gfx_driver_opt {

// Verified Victoria 3 1.15.3 IAT entry and call sites (base 0x140000000).
inline constexpr std::uintptr_t kRvaIatD3D11CreateDevice = 0x4570388u;
inline constexpr std::uintptr_t kRvaCallSite1 = 0x3c8edf2u;
inline constexpr std::uintptr_t kRvaCallSite2 = 0x3c8f305u;
inline constexpr char kSigCallSite1[] = "\xff\x15\x90\x15\x8e\x00";
inline constexpr char kSigCallSite2[] = "\xff\x15\x7d\x10\x8e\x00";

// Standard <d3d11.h> / <dxgi.h> constants (avoid heavy header coupling in pure logic).
inline constexpr std::uint32_t kFlagPreventInternalThreading = 0x00000008u;
inline constexpr std::uint32_t kDxgiAdapterFlagSoftware = 0x00000002u;
inline constexpr std::uint64_t kIgpuDedicatedMaxBytes = 1024ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kIgpuSharedMinBytes = 512ULL * 1024ULL * 1024ULL;

enum class Mode : std::uint8_t {
    Off = 0,   // Default conservative: leave IAT untouched, zero dGPU risk.
    Force = 1, // V3PERF_DX11_NO_DRIVER_MT=1|on
    Auto = 2,  // V3PERF_DX11_NO_DRIVER_MT=auto (shared-memory iGPU only)
};

struct Stats {
    std::uint64_t calls = 0;
    std::uint64_t applied = 0;
    std::uint64_t retries = 0;
    std::uint64_t skipped = 0;
};

inline bool eq_icase_cstr(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        unsigned char ca = static_cast<unsigned char>(*a++);
        unsigned char cb = static_cast<unsigned char>(*b++);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

// Strict opt-in per Gate-1 (#879): unset or invalid values stay Off.
inline Mode parse_mode(const char* value) noexcept {
    if (!value || value[0] == '\0') return Mode::Off;
    if ((value[0] == '1' && value[1] == '\0') || eq_icase_cstr(value, "on")) {
        return Mode::Force;
    }
    if (eq_icase_cstr(value, "auto")) {
        return Mode::Auto;
    }
    return Mode::Off;
}

inline const char* mode_name(Mode m) noexcept {
    switch (m) {
        case Mode::Force: return "force";
        case Mode::Auto: return "auto";
        default: return "off";
    }
}

// Hardware-agnostic shared-memory iGPU heuristic (zero GPU model hardcoding).
inline bool is_shared_memory_adapter(std::uint64_t dedicated_vram_bytes,
                                     std::uint64_t shared_mem_bytes,
                                     std::uint32_t adapter_flags) noexcept {
    if ((adapter_flags & kDxgiAdapterFlagSoftware) != 0u) return false;
    return dedicated_vram_bytes <= kIgpuDedicatedMaxBytes &&
           shared_mem_bytes >= kIgpuSharedMinBytes &&
           shared_mem_bytes > dedicated_vram_bytes;
}

inline bool should_add_flag(Mode mode, std::uint32_t orig_flags,
                            bool adapter_known, bool is_shared_igpu) noexcept {
    if ((orig_flags & kFlagPreventInternalThreading) != 0u) return false;
    if (mode == Mode::Force) return true;
    if (mode == Mode::Auto) return adapter_known && is_shared_igpu;
    return false;
}

// Calls create_fn with flag added when requested; on failure retries exactly once without flag.
template <typename CreateFn>
long invoke_with_fallback(Mode mode, std::uint32_t orig_flags,
                          bool adapter_known, bool is_shared_igpu,
                          CreateFn&& create_fn, Stats& stats_out) {
    ++stats_out.calls;
    if (!should_add_flag(mode, orig_flags, adapter_known, is_shared_igpu)) {
        ++stats_out.skipped;
        return create_fn(orig_flags);
    }
    const long hr = create_fn(orig_flags | kFlagPreventInternalThreading);
    if (hr >= 0) {
        ++stats_out.applied;
        return hr;
    }
    ++stats_out.retries;
    return create_fn(orig_flags);
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  unsigned hooked, Mode mode,
                                  const Stats& st) noexcept {
    if (!buf || !cap) return 0u;
    const int n = std::snprintf(
        buf, cap,
        "[gfx_driver_opt] hooked=%u mode=%s calls=%llu applied=%llu retries=%llu skipped=%llu\n",
        hooked, mode_name(mode),
        static_cast<unsigned long long>(st.calls),
        static_cast<unsigned long long>(st.applied),
        static_cast<unsigned long long>(st.retries),
        static_cast<unsigned long long>(st.skipped));
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0u;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable);
bool rollback() noexcept;
bool is_hooked() noexcept;
std::size_t summary(char* buf, std::size_t cap);

} // namespace v3::gfx_driver_opt
