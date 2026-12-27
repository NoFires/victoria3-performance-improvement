#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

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

// One cache per query type and thread. Reading stats must not instantiate
// the large slot arrays on a thread that never executes a trade query.
template <typename Value, std::size_t Slots>
struct ThreadCache {
    using Cache = PairCache<Value, Slots>;
    struct View {
        Cache* cache = nullptr;
        std::uint64_t pending = 0;
    };
    static inline thread_local Cache storage{};
    static inline thread_local View view{};

    template <bool Reuse>
    static Cache& get() noexcept {
        if constexpr (!Reuse) return storage;
        if (!view.cache) view.cache = &storage;
        return *view.cache;
    }

    static void record_hit(std::atomic<unsigned long long>& global) noexcept {
        if ((++view.pending & 63u) == 0) {
            global.fetch_add(64, std::memory_order_relaxed);
            view.pending = 0;
        }
    }
};

struct ScopeState {
    std::atomic<std::uint32_t> active_depth{0};
    std::atomic<std::uint64_t> trade_epoch{1};

    void enter() noexcept {
        trade_epoch.fetch_add(1, std::memory_order_acq_rel);
        active_depth.fetch_add(1, std::memory_order_acq_rel);
    }

    void exit() noexcept {
        active_depth.fetch_sub(1, std::memory_order_acq_rel);
        trade_epoch.fetch_add(1, std::memory_order_acq_rel);
    }

    bool active() const noexcept {
        return active_depth.load(std::memory_order_acquire) != 0;
    }

    std::uint64_t epoch() const noexcept {
        return trade_epoch.load(std::memory_order_acquire);
    }
};

struct ScopeGuard {
    ScopeState& state;

    explicit ScopeGuard(ScopeState& s) noexcept : state(s) {
        state.enter();
    }

    ~ScopeGuard() noexcept {
        state.exit();
    }

    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;
};

inline bool gate_941960(bool active, std::uint8_t mp_flag, std::uintptr_t ret_rva,
                        const void* market, const void* good) noexcept {
    return active && mp_flag == 0 &&
           (ret_rva == kRet941960SiteA || ret_rva == kRet941960SiteB) &&
           market != nullptr && good != nullptr;
}

inline bool gate_dd6260(bool active, std::uint8_t mp_flag, std::uintptr_t ret_rva,
                        const void* state, const void* out, const void* good) noexcept {
    return active && mp_flag == 0 && ret_rva == kRetDd6260Site &&
           state != nullptr && out != nullptr && good != nullptr;
}

bool prepare(unsigned char* base, bool enable_cache, bool reuse_tls);
// out[0] = hits_941960, out[1] = hits_dd6260
void stats(unsigned long long* out);

} // namespace v3::state_trades_fast
