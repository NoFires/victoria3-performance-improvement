#pragma once

#include <atomic>
#include <cstdint>
#include <type_traits>
#include "market_rows.hpp"
#include "state_trades_fast.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::state_trades_fast {
namespace {

// Private to the hooks and their standalone test. Never share TLS pointers between threads.
template <typename Value, std::size_t Slots>
struct LocalCache {
    using Base = PairCache<Value, Slots>;
    using Table = std::conditional_t<Slots == kBoolCacheSlots, TradeBatch<Base>, Base>;
    std::uint64_t pending = 0;
    Table* table = nullptr;
    std::uint64_t seen = 1;

    Table& get() noexcept {
        thread_local Table storage{};
        // Cache the MinGW TLS address only on the owning thread. Stats need no table.
        if (!table) table = &storage;
        if (session_reset::changed(seen)) {
            if constexpr (Slots == kBoolCacheSlots) table->invalidate();
            else for (auto& slot : table->slots) slot.epoch = 0;
        }
        return *table;
    }
};

thread_local LocalCache<std::uint8_t, kBoolCacheSlots> tl_cache_941960{};
thread_local LocalCache<std::int64_t, kValueCacheSlots> tl_cache_dd6260{};

constexpr std::uint64_t kHitFlushMask = 63u;

inline void record_hit(std::atomic<unsigned long long>& global, std::uint64_t& pending) noexcept {
    if ((++pending & kHitFlushMask) == 0) {
        global.fetch_add(kHitFlushMask + 1, std::memory_order_relaxed);
        pending = 0;
    }
}

} // namespace
} // namespace v3::state_trades_fast
