#pragma once
#include <windows.h>
#include <cstring>
#include "../population/migration_commit.hpp"
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::auto_resync {
constexpr session_reset::Signature sites[] = {
    {0x2dbc240, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x68\xa1\x48"},
    {0x239d818, "\x48\x8b\xce\xe8\x20\xea\xa1\x00\x48\x8b\x46\x48\x48\x8b\x48\x18\xc5\xfb\x10\x89\xf8\x04\x00\x00"},
    {0x23dc921, "\xc6\x05\xf1\xb7\x8a\x03\x01\xc6\x44\x24\x39\x01\x48\x8b\x4d\x20\x48\x8b\x01\xff\x50\x10\x90\x88"},
    {0xcbae6e, "\x48\x8b\x05\xfb\x5e\xfb\x04\x48\x8b\xd3\x48\x8b\x88\x08\x06\x00\x00\x48\x8b\x89\x20\x01\x00\x00"},
    {0xde1d70, "\x48\x83\xec\x28\x48\x63\x42\x10\x85\xc0\x78\x1c\x3b\x81\x9c\x00\x00\x00\x7d\x14\x48\x8d\x14\x40"},
    {0x98bc69, "\x8b\xca\x81\xe1\xff\xff\xff\x00\x3b\x48\x2c\x73\x20\x44\x8b\xc1\x49\xc1\xe0\x04\x4c\x03\x40\x20"},
};

inline bool verified(const unsigned char* base) noexcept {
    for (const auto& s : sites)
        if (std::memcmp(base + s.rva, s.bytes, 24)) return false;
    return true;
}

struct Request {
    // Consumed even if a guard fails. A second OOS in this process needs manual review.
    std::atomic<std::uint64_t> pending{};
    void arm(std::uint64_t generation) noexcept {
        std::uint64_t empty = 0;
        pending.compare_exchange_strong(empty, generation);
    }
    std::uint64_t take() noexcept {
        const auto previous = pending.load();
        if (!previous || previous == UINT64_MAX) return 0;
        const auto generation = pending.exchange(UINT64_MAX);
        return generation == UINT64_MAX ? 0 : generation;
    }
};

template<class T> T read(const unsigned char* p, unsigned offset) noexcept {
    T value;
    std::memcpy(&value, p + offset, sizeof(value));
    return value;
}

// Travel network rebuild writes to every resolved state. A stale ID resolves to a read-only sentinel.
inline bool state_links_valid(const unsigned char* base) noexcept {
    using Ptr = const unsigned char*;
    const auto app = read<Ptr>(base,0x5c70d70);
    const auto logic = app ? read<Ptr>(app,0x608) : nullptr;
    const auto root = logic ? read<Ptr>(logic,0x120) : nullptr;
    const auto db = read<Ptr>(base,migration_commit::rva_states_tbl);
    if (!root || !db) return false;
    const auto regions = read<Ptr>(root,0x1c90);
    const int count = read<int>(root,0x1c9c);
    if (!regions || count <= 0 || count > read<int>(root,0x1c98)) return false;
    const auto sentinel = read<Ptr>(base,migration_commit::rva_null_state);
    for (int i=0; i<count; ++i) {
        const auto region = regions + 24ull*i;
        const int size = read<int>(region,12);
        const auto ids = read<const unsigned*>(region,0);
        if (size < 0 || size > read<int>(region,8) || (size && !ids)) return false;
        for (int j=0; j<size; ++j) {
            const auto state = migration_commit::lookup_id_table(db,ids[j],nullptr);
            if (!state || state == sentinel) return false;
        }
    }
    return true;
}

// Only inside the derived in-game interface update, while the native GUI owns access.
inline unsigned char* current_window(const unsigned char* base, const unsigned char* owner) noexcept {
    using Ptr = const unsigned char*;
    if (!owner || read<Ptr>(owner,0) != base+0x4884590 || read<int>(owner,8) != 2 ||
        read<int>(base,0x54658c8) != 1 || base[0x5c408cd] != 1 || base[0x5c88119] != 1 ||
        base[0x5c9d578] != 2 || !read<int>(base,0x5c9d6d0) || read<int>(base,0x5c9d6d4) != 1 ||
        !base[0x5c9d6db] || session_reset::active_hotjoins.load()) return nullptr;
    const auto app = read<Ptr>(base,0x5c70d70);
    if (!app || app != read<Ptr>(owner,0x50) || read<DWORD>(app,0x5d8) != GetCurrentThreadId() ||
        read<int>(app,0x5dc) <= 0 || !pace::settled_game_phase(read<std::uint64_t>(app,0x588))) return nullptr;
    const auto pause = read<Ptr>(base,0x5c70d28);
    const auto mgr = read<Ptr>(base,0x5c45ae8);
    // Start-resync clears +0xd0 (0x2de9c5a). The adjacent byte can already be set on a paused host.
    if (!pause || !pause[0x20] || !mgr || mgr[0xd0] != 1) return nullptr;
    auto* window = read<unsigned char*>(owner,0x38);
    if (!window || read<Ptr>(window,0) != base+0x4a0aba8 || read<Ptr>(window,0x90) != owner ||
        !read<Ptr>(window,0x98) || read<int>(window,0xa4) != 1 || read<int>(window,0xa0) < 1)
        return nullptr;
    return window;
}
} // namespace v3::auto_resync
