#pragma once

#include <atomic>
#include <cstdint>

namespace v3::session_reset {
alignas(64) inline std::atomic<std::uint64_t> g_session_gen{1};

// A hotjoin requires the current generation, its issuing thread and a single active command.
enum class Reset : unsigned char {
    destroyed = 'D', initialized = 'I', resync = 'R', load = 'L', loaded = 'l',
    load_failed = 'F', hotjoin = 'H', joined = 'h', unwind = 'U'
};
inline constexpr unsigned history_size = 8;
inline constexpr std::uint64_t max_recorded_gen = 0xffffff;
inline std::atomic<std::uint64_t> history[history_size]{};
inline std::atomic<unsigned> active_hotjoins{};
inline std::atomic<bool> resync_pending{false};
inline std::atomic<std::uint64_t> mi_worker_resets{};

inline std::uint64_t generation() noexcept {
    return g_session_gen.load(std::memory_order_acquire);
}

inline bool changed(std::uint64_t& seen) noexcept {
    const auto now = generation();
    if (seen == now) return false;
    seen = now;
    return true;
}

struct Signature {
    std::uintptr_t rva;
    const char (&bytes)[25];
};

inline constexpr Signature hooks[] = {
    {0x36af7a0, "\x40\x53\x48\x83\xec\x20\x65\x48\x8b\x04\x25\x58\x00\x00\x00\xbb\x70\x5b\x00\x00\x48\x03\x18\x80"},
    {0x36af6f0, "\x40\x53\x48\x83\xec\x20\x65\x48\x8b\x04\x25\x58\x00\x00\x00\xbb\x70\x5b\x00\x00\x48\x03\x18\x80"},
    {0x3689710, "\x48\x89\x5c\x24\x10\x4c\x89\x44\x24\x18\x56\x57\x41\x54\x41\x56\x41\x57\x48\x81\xec\xf0\x00\x00"},
    {0x2ddf700, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec"},
    {0x2ddd900, "\x4c\x8b\xdc\x49\x89\x5b\x08\x49\x89\x6b\x18\x49\x89\x73\x20\x57\x48\x81\xec\x80\x00\x00\x00\x48"},
};

inline constexpr bool is_session_hook_rva(std::uintptr_t rva) noexcept {
    for (const auto& h : hooks) {
        if (h.rva == rva) return true;
    }
    return false;
}

bool prepare(unsigned char* image, bool enabled);
bool install_standalone(unsigned char* image) noexcept;
bool is_installed() noexcept;
} // namespace v3::session_reset
