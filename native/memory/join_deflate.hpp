#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "../scheduling/session_reset.hpp"

namespace v3::join_deflate {
inline constexpr session_reset::Signature rebuild_hook{0x1479af0, "\x48\x89\x5c\x24\x20\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c"};
inline constexpr session_reset::Signature rebuild_site{0xf9cd16, "\x48\x8d\x4d\xe0\xe8\x21\x2b\x71\x02\x90\xe8\xab\xcb\x4d\x00\x48\x8b\xc8\xe8\xc3\xcd\x4d\x00\x90"};

inline constexpr session_reset::Signature states_hook{0xde1d70, "\x48\x83\xec\x28\x48\x63\x42\x10\x85\xc0\x78\x1c\x3b\x81\x9c\x00\x00\x00\x7d\x14\x48\x8d\x14\x40"};
inline constexpr session_reset::Signature travel_sites[] = {
    {0xcbae86, "\x48\x81\xc1\x00\x1c\x00\x00\xe8\xde\x6e\x12\x00\x48\x8b\x38\x48\x63\x40\x0c\x48\x89\x7d\x38\x48"},
    {0xcbaed2, "\x8b\x07\x48\x8d\x4d\x20\x89\x45\x20\xe8\x10\x0d\xcd\xff\x48\x8b\x5e\x30\x48\x8b\xd0\x48\x63\x4e"},
    {0x98bc69, "\x8b\xca\x81\xe1\xff\xff\xff\x00\x3b\x48\x2c\x73\x20\x44\x8b\xc1\x49\xc1\xe0\x04\x4c\x03\x40\x20"},
    {0xcbb07f, "\xc5\xf8\x11\x82\x80\x0e\x00\x00\xc5\xfb\x11\x8a\x90\x0e\x00\x00\x4d\x85\xe4\x74\x29\x41\x0f\xb7"},
};

#ifdef V3_PROFILE
inline constexpr session_reset::Signature hooks[] = {
    {0x2de35e0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x55\x57\x41\x56\x48\x8d\x6c\x24\xb9\x48\x81\xec\x00\x01"},
    {0x2de3870, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57"},
    {0x3ba8dd0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55\x41\x54\x41\x55\x41\x56\x41\x57"},
    rebuild_hook,
    {0x2de9cb0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\x6c\x24"},
    states_hook,
};

inline constexpr uintptr_t zip_call = 0x2de3ada;
inline constexpr session_reset::Signature fresh_sites[] = {
    {0x2de36ca, "\x90\x48\x8b\x05\x56\xd6\xe8\x02\x48\x8b\x48\x08\x48\x8b\x01\x48\x8d\x55\xf7\xff\x50\x08\x84\xc0"},
    {0x2de373c, "\x48\x8d\x3d\x85\xe4\xd4\x01\x48\x89\x7d\x87\x48\x8d\x45\xf7\x48\x89\x45\xbf\x48\x89\x75\xc7\x48"},
    {0x2de3757, "\xc7\x45\xd7\xff\xff\xff\xff\x66\xc7\x45\xdb\x00\x00\x48\x8d\x55\x87\x48\x8b\xcb\xe8\x00\x01\x00"},
    {0x369511c, "\x48\x8d\x35\xa5\xca\x49\x01\x48\x89\x75\x97\x48\x89\x5d\xcf\x4c\x89\x75\xd7\x4c\x89\x75\xdf\xc7"},
    {0x2de3897, "\x4c\x8b\xfa\x4c\x8b\xe9\x33\xdb\x44\x8b\x81\x80\x00\x00\x00\x41\x8d\x40\x01\x89\x81\x80\x00\x00"},
};
constexpr bool zip_site(uintptr_t ret) noexcept { return ret == zip_call + 5; }

inline constexpr session_reset::Signature h_sites[] = {
    rebuild_site,
    {0x2ddda8a, "\x48\x83\xc0\x04\x48\x3b\xca\x7c\xed\xeb\x0d\x83\xfb\xff\x74\x08\x48\x8b\xcf\xe8\x0e\xc2\x00\x00"},
};
#endif

inline bool on_command_thread(uint64_t gen, uint32_t tid) noexcept {
    using namespace session_reset;
    if (!tid || !gen || gen > max_recorded_gen ||
        active_hotjoins.load(std::memory_order_acquire) != 1) return false;
    const auto event = history[gen % history_size].load(std::memory_order_acquire);
    return (event >> 40) == gen && static_cast<uint32_t>(event >> 8) == tid &&
           (event & 255u) == static_cast<unsigned char>(Reset::hotjoin);
}

#ifdef V3_PROFILE
enum class Gate { role, scope, generation, args, accept };
enum class Serial : uint8_t { empty, pending, complete, outside, spent };

struct Scope {
    void* owner{};
    void* input{};
    uint64_t session{};
    uint64_t pack_gen{};
    uint8_t save_role{}, pack_role{};
    bool suspended{};
    Serial serial{};
    uintptr_t out_id{};

    bool pack(void* self, void* stream, uintptr_t ret) noexcept {
        if (!owner || owner != self || input || !stream || ret != 0x2de3770) return false;
        input = stream;
        return true;
    }
    Gate check(void* stream, uint8_t role, uint64_t now, int method, int level,
               bool valid_args) const noexcept {
        if (role != 2) return Gate::role;
        if (!owner || !input || input != stream) return Gate::scope;
        if (session != now) return Gate::generation;
        if (!valid_args || method != 8 || level != 9) return Gate::args;
        return Gate::accept;
    }
};

struct Restore {
    Scope& slot;
    const Scope saved;
    explicit Restore(Scope& s) noexcept : slot(s), saved(s) {
        slot = {};
        slot.suspended = true; // An empty nested scope is not a new top-level Save.
    }
    ~Restore() noexcept { slot = saved; }
    bool can_save(void* self, uint8_t role) const noexcept {
        return role == 2 && self && !saved.owner && !saved.suspended;
    }
};

struct GenerationTrace {
    uint64_t save{}, pack{}, zip{};
    uint8_t save_role{}, pack_role{}, zip_role{};
    int method{}, level{};
    bool valid_args{};
    const char* fresh_reason{};
    char resets[session_reset::history_size + 1]{}, same_thread[session_reset::history_size + 1]{};
};
const GenerationTrace* first_bad_gen() noexcept;

struct Key {
    uint64_t session;
    int32_t date;
    uint32_t checksum, length;
    std::array<unsigned char, 32> sha256;
    bool operator==(const Key&) const = default;
};

struct Sample {
    uint64_t calls, failed, lost, begin, end;
};

// Never wait in a hook or a crash summary. Only the paired QPC stamps need exclusion.
struct Stage {
    std::atomic<uint64_t> calls{}, failed{}, lost{};
    std::atomic_flag busy{};
    uint64_t begin{}, end{};

    void record(uint64_t from, uint64_t to, bool ok = true) noexcept {
        calls.fetch_add(1, std::memory_order_relaxed);
        if (!ok) failed.fetch_add(1, std::memory_order_relaxed);
        if (!from || to < from || busy.test_and_set(std::memory_order_acquire)) {
            lost.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (!begin || to - from > end - begin) {
            begin = from;
            end = to;
        }
        busy.clear(std::memory_order_release);
    }

    Sample snapshot() noexcept {
        const bool acquired = !busy.test_and_set(std::memory_order_acquire);
        Sample s{calls.load(), failed.load(), lost.load(), 0, 0};
        if (acquired) {
            s.begin = begin;
            s.end = end;
            busy.clear(std::memory_order_release);
        }
        return s;
    }
};

// Installed once by M3A before enabling hooks. M2 alone does not read the clock.
inline uint64_t (*hotjoin_clock)() noexcept{};
inline Stage h_in, h_cmd, h_out, h_rebuild, h_local;

// hits counts identical keys only. The native ZIP writer always creates a fresh entry.
struct Stats {
    uint64_t fast, misses, hits, bypass, bad_role, bad_scope, bad_gen, bad_args;
    uint64_t fast_qpc, fallback_qpc, zip_valid, raw_bytes, deflate_bytes;
    uint64_t bad_gen_args, fresh;
    Sample save, pack, zip, sha;
};
uint32_t deflate_size(const unsigned char* header, int32_t size, int32_t raw) noexcept;
Stats stats() noexcept;
void on_serial(void* out, bool post, bool valid) noexcept;
bool prepare(unsigned char* image);
#else
bool prepare_rebuild(unsigned char* image);
#endif
bool combat_scope() noexcept;
void combat_stats(unsigned long long* out) noexcept;
} // namespace v3::join_deflate
