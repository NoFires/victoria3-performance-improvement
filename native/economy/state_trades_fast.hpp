#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include "../scheduling/session_reset.hpp"

namespace v3::state_trades_fast {

constexpr std::size_t kBoolCacheSlots = 2048;
constexpr std::size_t kValueCacheSlots = 4096;

constexpr std::uintptr_t kRet941960SiteA = 0xdd6ba3u;
constexpr std::uintptr_t kRet941960SiteB = 0xdd722du;
constexpr std::uintptr_t kRetDd6260Site = 0xda43acu;

inline std::size_t mix_pair(const void* a, const void* b) noexcept {
    std::uint64_t h = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(a));
    const std::uint64_t k = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(b));
    h ^= k + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31;
    return static_cast<std::size_t>(h);
}

template <typename Value, std::size_t Slots>
struct PairCache {
    static_assert(Slots > 0 && (Slots & (Slots - 1)) == 0, "Slots must be a power of two");

    struct Slot {
        const void* a = nullptr;
        const void* b = nullptr;
        std::uint64_t epoch = 0;
        Value value{};
    };

    Slot slots[Slots]{};
#ifdef V3_PROFILE
    Slot& probe(const void* a, const void* b) noexcept {
        // Only the cost lookup instantiates this hint. Keep TradeBatch within its TLS budget.
        static thread_local std::size_t last{};
        if (slots[last].a != a || slots[last].b != b)
            last = mix_pair(a, b) & (Slots - 1);
        return slots[last];
    }

    static void refresh(Slot& slot, std::uint64_t epoch, const void* a, const void* b, Value value) noexcept {
        // A new epoch always requires a native result, including after pointer reuse.
        if (slot.a == a && slot.b == b && slot.value == value) slot.epoch = epoch;
        else slot = {a, b, epoch, value};
    }
#endif

    bool lookup(std::uint64_t epoch, const void* a, const void* b, Value& out) const noexcept {
        if (epoch == 0) return false;
        const Slot& slot = slots[mix_pair(a, b) & (Slots - 1)];
        if (slot.epoch == epoch && slot.a == a && slot.b == b) {
            out = slot.value;
            return true;
        }
        return false;
    }

    void store(std::uint64_t epoch, const void* a, const void* b, Value value) noexcept {
        if (epoch == 0) return;
        Slot& slot = slots[mix_pair(a, b) & (Slots - 1)];
        slot.a = a;
        slot.b = b;
        slot.epoch = epoch;
        slot.value = value;
    }
};

struct ScopeState {
    std::atomic<std::uint32_t> active_depth{0};
    std::atomic<std::uint64_t> trade_epoch{1};
    std::atomic<std::uint64_t> session{1};
    std::atomic<std::uint8_t> bound_role{0};

    void enter(std::uint8_t role = 0) noexcept {
        const auto entering_session = session_reset::generation();
        trade_epoch.fetch_add(1, std::memory_order_acq_rel);
        // A reset invalidates the whole batch until the last old guard exits.
        if (active_depth.fetch_add(1, std::memory_order_acq_rel) == 0) {
            bound_role.store(role, std::memory_order_relaxed);
            session.store(role <= 2 ? entering_session : 0, std::memory_order_release);
        } else if (role > 2 || bound_role.load(std::memory_order_acquire) != role) {
            session.store(0, std::memory_order_release);
        }
    }

    void exit() noexcept {
        active_depth.fetch_sub(1, std::memory_order_acq_rel);
        trade_epoch.fetch_add(1, std::memory_order_acq_rel);
    }

    bool active() const noexcept {
        return active_depth.load(std::memory_order_acquire) != 0 &&
               session.load(std::memory_order_acquire) == session_reset::generation();
    }

    // A role change need not advance the session. Poison both caches for all
    // workers until the next outer trade, even if the role returns to bound_role.
    bool usable(std::uint8_t role) noexcept {
        if (role <= 2 && active() && bound_role.load(std::memory_order_acquire) == role)
            return true;
        if (role > 2 || (active_depth.load(std::memory_order_acquire) != 0 &&
                         bound_role.load(std::memory_order_acquire) != role)) {
            if (session.load(std::memory_order_relaxed))
                session.store(0, std::memory_order_release);
        }
        return false;
    }

    std::uint64_t epoch() const noexcept {
        return trade_epoch.load(std::memory_order_acquire);
    }
};

struct ScopeGuard {
    ScopeState& state;

    explicit ScopeGuard(ScopeState& s, std::uint8_t role = 0) noexcept : state(s) {
        state.enter(role);
    }

    ~ScopeGuard() noexcept {
        state.exit();
    }

    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;
};

inline bool gate_941960(bool active, std::uint8_t mp_flag, std::uintptr_t ret_rva,
                        const void* market, const void* good) noexcept {
    return active && mp_flag <= 2 &&
           (ret_rva == kRet941960SiteA || ret_rva == kRet941960SiteB) &&
           market != nullptr && good != nullptr;
}

inline bool gate_dd6260(bool active, std::uint8_t mp_flag, std::uintptr_t ret_rva,
                        const void* state, const void* out, const void* good) noexcept {
    return active && mp_flag <= 2 && ret_rva == kRetDd6260Site &&
           state != nullptr && out != nullptr && good != nullptr;
}

bool prepare(unsigned char* base, bool enable_cache);
#ifdef V3_PROFILE
// The task timer clears its owner during the actual callback. Bind to the
// command clock and the native trade scope instead, including worker calls.
struct ReviewRound {
    std::atomic<std::uint64_t> epoch{}, command{};
    std::atomic<unsigned> role{};

    void begin(const ScopeState& scope, unsigned who, std::uint64_t token) noexcept {
        command.store(token, std::memory_order_relaxed);
        role.store(who, std::memory_order_relaxed);
        const bool ready = (who == 1 || who == 2) && token && token != UINT64_MAX &&
                           scope.active_depth.load() == 1 && scope.active();
        epoch.store(ready ? scope.epoch() : 0, std::memory_order_release);
    }

    std::uint64_t ticket(const ScopeState& scope, unsigned who, std::uint64_t token) noexcept {
        auto id = epoch.load(std::memory_order_acquire);
        if (!id) return 0;
        if (role.load(std::memory_order_relaxed) == who &&
            command.load(std::memory_order_relaxed) == token &&
            scope.epoch() == id && scope.active()) return id;
        epoch.compare_exchange_strong(id, 0);
        return 0;
    }
};

enum class Match { cold, equal, different };
template<class Table, class Value>
Match compare(Table& table, std::uint64_t epoch, const void* a, const void* b, Value native) {
    Value old{};
    const bool hit = table.lookup(epoch, a, b, old);
    if (hit && old == native) return Match::equal;
    table.store(epoch, a, b, native);
    return hit ? Match::different : Match::cold;
}

bool prepare_review(unsigned char* base, std::uint64_t mode, bool record);
std::size_t review_summary(char* buf, std::size_t cap);
#endif
// out[0] = hits_941960, out[1] = hits_dd6260
void stats(unsigned long long* out);

} // namespace v3::state_trades_fast
