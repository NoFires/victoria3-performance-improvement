#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "../scheduling/session_reset.hpp"

namespace v3::state_trades_fast {

constexpr std::size_t kBoolCacheSlots = 2048;
constexpr std::size_t kValueCacheSlots = 4096;

constexpr std::uintptr_t kRet941960SiteA = 0xdd6ba3u;
constexpr std::uintptr_t kRet941960SiteB = 0xdd722du;
constexpr std::uintptr_t kRetDd6260Site = 0xda43acu;
constexpr std::uintptr_t kRetDa4650Site = 0xda4627u;

constexpr std::size_t kGoodsMapStride = 0x50u;
constexpr std::size_t kGoodsMapValuesOff = 0x08u;
constexpr std::size_t kGoodsMapCountOff = 0x14u;
constexpr std::size_t kGoodsMapBitsetOff = 0x20u;
constexpr std::size_t kGoodsMapKeepZerosOff = 0x48u;
constexpr std::int32_t kMaxGoodsBitsetBits = 128;

constexpr std::size_t kTradeRecGoodOff = 0x00u;
constexpr std::size_t kTradeRecIsImportOff = 0x08u;
constexpr std::size_t kTradeRecOutScoreOff = 0x10u;
constexpr std::size_t kTradeRecOutVolumeOff = 0x18u;
constexpr std::size_t kTradeRecStateHandleOff = 0x28u;
constexpr std::size_t kTradeRecSimFlagOff = 0x2cu;
constexpr std::size_t kTradeRecDeltaOff = 0x38u;
constexpr std::size_t kGoodIdOff = 0x10u;
constexpr std::size_t kStateP18Off = 0x18u;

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

inline bool p1_enabled_from_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

inline bool gate_da4650(std::uint8_t mp_flag, std::uintptr_t ret_rva,
                        const void* rec, const void* maps) noexcept {
    return mp_flag <= 2 && ret_rva == kRetDa4650Site && rec != nullptr && maps != nullptr;
}

inline bool p1_target_offsets(std::uint8_t is_import, std::size_t& off_a, std::size_t& off_b) noexcept {
    if (is_import == 0) {
        off_a = 0 * kGoodsMapStride;
        off_b = 4 * kGoodsMapStride;
        return true;
    }
    if (is_import == 1) {
        off_a = 1 * kGoodsMapStride;
        off_b = 5 * kGoodsMapStride;
        return true;
    }
    return false;
}

enum class P1Status : std::uint8_t {
    applied = 0,
    noop,
    fb_mode,
    fb_bounds,
    fb_zero_del,
    fb_absent,
};

struct P1SlotSnapshot {
    unsigned char* value_ptr = nullptr;
    unsigned char* bitset_ptr = nullptr;
    std::uint64_t old_value = 0;
    std::uint64_t old_word = 0;
};

struct P1RestoreGuard {
    P1SlotSnapshot entries[2]{};
    std::size_t count = 0;

    P1RestoreGuard() noexcept = default;
    ~P1RestoreGuard() noexcept {
        for (std::size_t i = count; i-- > 0; ) {
            const P1SlotSnapshot& e = entries[i];
            std::memcpy(e.value_ptr, &e.old_value, sizeof(e.old_value));
            std::memcpy(e.bitset_ptr, &e.old_word, sizeof(e.old_word));
        }
    }

    P1RestoreGuard(const P1RestoreGuard&) = delete;
    P1RestoreGuard& operator=(const P1RestoreGuard&) = delete;
};

// Mirrors 0xda4650's two 0x148acc0 updates on {maps[0], maps[4]} (is_import == 0)
// or {maps[1], maps[5]} (is_import == 1). Validates both maps before writing either.
// 0x148acc0 only mutates sparse_list (+0x30/+0x3c) when deleting an existing entry
// (was_present && keep_zeros == 0 && new_val == 0), which falls back via fb_zero_del.
// On insert (!was_present), 0x148acc0 only writes values[g] and sets bitset[g>>6]
// (assuming values != nullptr && count > g), leaving sparse_list identical to vanilla.
inline P1Status p1_try_apply(unsigned char* maps, std::int32_t good_id,
                             std::uint8_t is_import, std::int64_t delta,
                             P1RestoreGuard& guard) noexcept {
    if (maps == nullptr) return P1Status::fb_mode;
    std::size_t offs[2]{};
    if (delta == 0 || !p1_target_offsets(is_import, offs[0], offs[1])) {
        return P1Status::noop;
    }
    if (good_id < 0 || good_id >= kMaxGoodsBitsetBits) {
        return P1Status::fb_bounds;
    }

    struct Pending {
        unsigned char* value_ptr = nullptr;
        unsigned char* bitset_ptr = nullptr;
        std::uint64_t old_value = 0;
        std::uint64_t old_word = 0;
        std::uint64_t new_value = 0;
        std::uint64_t mask = 0;
        bool write = false;
    } pending[2]{};

    const auto word_off = kGoodsMapBitsetOff + static_cast<std::size_t>(good_id >> 6) * 8u;
    const auto mask = std::uint64_t{1} << (good_id & 63);
    const auto val_off = static_cast<std::size_t>(good_id) * 8u;

    for (std::size_t i = 0; i < 2; ++i) {
        unsigned char* map = maps + offs[i];
        unsigned char* values = nullptr;
        std::int32_t count = 0;
        std::int32_t keep_zeros = 0;
        std::memcpy(&values, map + kGoodsMapValuesOff, sizeof(values));
        std::memcpy(&count, map + kGoodsMapCountOff, sizeof(count));
        if (values == nullptr || good_id >= count) {
            return P1Status::fb_bounds;
        }
        std::memcpy(&keep_zeros, map + kGoodsMapKeepZerosOff, sizeof(keep_zeros));

        unsigned char* value_ptr = values + val_off;
        unsigned char* bitset_ptr = map + word_off;
        std::uint64_t old_word = 0;
        std::uint64_t raw_value = 0;
        std::memcpy(&old_word, bitset_ptr, sizeof(old_word));
        std::memcpy(&raw_value, value_ptr, sizeof(raw_value));

        const bool was_present = (old_word & mask) != 0;
        const std::uint64_t old_effective = was_present ? raw_value : 0ULL;
        const std::uint64_t new_value = old_effective + static_cast<std::uint64_t>(delta);

        if (keep_zeros == 0 && new_value == 0) {
            if (was_present) return P1Status::fb_zero_del;
            pending[i].write = false;
            continue;
        }

        pending[i] = {value_ptr, bitset_ptr, raw_value, old_word, new_value, mask, true};
    }

    if (pending[0].write && pending[1].write &&
        (pending[0].value_ptr == pending[1].value_ptr ||
         pending[0].bitset_ptr == pending[1].bitset_ptr)) {
        return P1Status::fb_bounds;
    }

    for (std::size_t i = 0; i < 2; ++i) {
        if (!pending[i].write) continue;
        const Pending& p = pending[i];
        guard.entries[guard.count++] = {p.value_ptr, p.bitset_ptr, p.old_value, p.old_word};
        std::memcpy(p.value_ptr, &p.new_value, sizeof(p.new_value));
        const std::uint64_t new_word = p.old_word | p.mask;
        std::memcpy(p.bitset_ptr, &new_word, sizeof(new_word));
    }
    return guard.count != 0 ? P1Status::applied : P1Status::noop;
}

bool prepare(unsigned char* base, bool enable_cache);
#ifdef V3_PROFILE
struct P1Stats {
    unsigned long long hit = 0;
    unsigned long long noop = 0;
    unsigned long long fb_absent = 0;
    unsigned long long fb_zero_del = 0;
    unsigned long long fb_bounds = 0;
    unsigned long long fb_mode = 0;
};
void p1_stats(P1Stats* out);
std::size_t p1_summary(char* buf, std::size_t cap);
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
