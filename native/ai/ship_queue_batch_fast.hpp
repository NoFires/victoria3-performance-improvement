#pragma once

#include <cstddef>
#include <cstdint>

namespace v3::ship_queue_batch_fast {

inline constexpr std::uintptr_t kRetRefresh = 0xd51a4c;
inline constexpr std::uintptr_t kRetCapacity = 0xd4d374;
inline constexpr std::uintptr_t kRetQueue = 0xd4e2ae;

constexpr bool player_role(std::uint8_t role) noexcept {
    return role <= 2; // single player, client or host
}

struct Session {
    std::uint64_t gen;
    std::uint8_t role;
    bool allowed;
    bool operator==(const Session&) const = default;
};

// Within the native world lock a building refresh reads, but never edits, ships
// or their templates. Never retain the scalar across two 0xd51800 invocations.
struct Key {
    const void* ids;
    const void* ships;
    const void* templates;
    std::int32_t count;
    std::int64_t multiplier;
    bool operator==(const Key&) const = default;
};

struct Context {
    enum class Stage { idle, command, refresh, bypass };
    Stage stage = Stage::idle;
    Session session{};
    void* owner = nullptr;
    Key key{};
    std::int64_t value = 0;
    bool valid = false;
    unsigned long long hits = 0;
    unsigned long long misses = 0;
    unsigned long long fallbacks = 0;
};

struct CommandScope {
    Context& ctx;
    Context::Stage previous;

    CommandScope(Context& c, std::uintptr_t ret, Session session)
        : ctx(c), previous(c.stage) {
        ctx.valid = false;
        // Both dispatches are inside the native 0x1097d23..0x1098021 world lock.
        if (previous == Context::Stage::idle && session.allowed &&
            (ret == 0x1097e92 || ret == 0x1097ea3)) {
            ctx.session = session;
            ctx.stage = Context::Stage::command;
        } else {
            ctx.stage = Context::Stage::bypass;
        }
    }
    ~CommandScope() {
        ctx.valid = false;
        ctx.stage = previous;
    }
};

struct RefreshScope {
    Context& ctx;
    Context::Stage previous;
    void* previous_owner;

    RefreshScope(Context& c, void* country, std::uintptr_t ret, Session session)
        : ctx(c), previous(c.stage), previous_owner(c.owner) {
        ctx.valid = false;
        ctx.owner = country;
        ctx.stage = previous == Context::Stage::command && country && ret == kRetRefresh &&
                    session == ctx.session ? Context::Stage::refresh : Context::Stage::bypass;
    }
    ~RefreshScope() {
        ctx.valid = false;
        ctx.owner = previous_owner;
        ctx.stage = previous;
    }
};

template <typename Original, typename GetSession, typename GetKey>
inline std::int64_t* scalar(Context& ctx, std::uintptr_t ret, std::int64_t* out,
                            void* country, void* tooltip, Original orig,
                            GetSession session, GetKey read_key) {
    const bool allowed = ctx.stage == Context::Stage::refresh && country == ctx.owner &&
                         out && !tooltip && (ret == kRetCapacity || ret == kRetQueue) &&
                         session() == ctx.session;
    const Key key = allowed ? read_key(country) : Key{};
    const bool usable = key.ids && key.ships && key.templates && key.count > 0;
    if (usable && ctx.valid && ctx.key == key) {
        ++ctx.hits;
        *out = ctx.value;
        return out;
    }

    ctx.valid = false;
    if (usable) ++ctx.misses;
    else ++ctx.fallbacks;
    auto* result = orig(out, country, tooltip);
    if (usable && result == out && session() == ctx.session && read_key(country) == key) {
        ctx.key = key;
        ctx.value = *out;
        ctx.valid = true;
    }
    return result;
}

bool prepare(unsigned char* base, bool enabled);
void stats(unsigned long long* out) noexcept; // hits, misses, fallbacks
void pass_stats(unsigned long long* out) noexcept; // successful passes, emitted queue entries
#ifdef V3_PROFILE
void timing_stats(unsigned long long* out) noexcept; // inclusive refresh and native scalar us
#endif

} // namespace v3::ship_queue_batch_fast
