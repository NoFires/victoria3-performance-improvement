#pragma once

#include <cstdint>
#include <cstring>
#include <type_traits>
#include <variant>

namespace v3::state_trades_fast {

// TLS. Goods get stable columns for one scope. Only touched rows need their bitmap cleared.
struct MarketRows {
    static constexpr unsigned columns = 256, rows = 128;
    struct Row {
        std::uint64_t valid[columns / 64];
        std::uint8_t value[columns];
    };
    std::uint64_t active{};
    const void* markets[rows]{};
    const void* goods[columns]{};
    Row data[rows]{};
    unsigned last{};

    void invalidate() noexcept { active = 0; }

    template<unsigned N>
    static unsigned find(const void* const (&keys)[N], const void* key) noexcept {
        constexpr unsigned shift = N == columns ? 56 : 57;
        const auto hash = reinterpret_cast<std::uintptr_t>(key) * 0x9e3779b97f4a7c15ULL;
        const auto home = static_cast<unsigned>(hash >> shift);
        for (unsigned step = 0; step < 12; ++step) {
            const auto k = (home + step) & (N - 1);
            if (!keys[k] || keys[k] == key) return k;
        }
        return home;
    }

    bool lookup(std::uint64_t epoch, const void* a, const void* b, std::uint8_t& out) noexcept {
        if (!epoch || active != epoch || !a || !b) return false;
        if (markets[last] != a) {
            last = find(markets, a);
            if (markets[last] != a) return false;
        }
        const auto col = find(goods, b);
        if (goods[col] != b) return false;
        const auto& row = data[last];
        if (!(row.valid[col / 64] & (1ULL << (col & 63)))) return false;
        out = row.value[col];
        return true;
    }

    bool store(std::uint64_t epoch, const void* a, const void* b, std::uint8_t value) noexcept {
        if (!epoch || !a || !b) return true;
        if (epoch != active) {
            std::memset(markets, 0, sizeof(markets));
            std::memset(goods, 0, sizeof(goods));
            active = epoch;
        }
        // An occupied column must not be reused until invalidation of the whole dictionary.
        const auto col = find(goods, b);
        if (goods[col] && goods[col] != b) return false;
        goods[col] = b;
        if (markets[last] != a) last = find(markets, a);
        auto& row = data[last];
        if (markets[last] != a) {
            if (markets[last]) return false;
            markets[last] = a;
            std::memset(row.valid, 0, sizeof(row.valid));
        }
        row.value[col] = value;
        row.valid[col / 64] |= 1ULL << (col & 63);
        return true;
    }
};
static_assert(sizeof(MarketRows) < 65536);
static_assert(std::is_trivially_destructible_v<MarketRows>);
static_assert(std::is_nothrow_default_constructible_v<MarketRows>);

// High-cardinality mods and unlucky goods hashes use the previous direct map for this scope.
// The two alternatives share their storage. A fallback never copies results between caches.
template<class Legacy>
struct TradeBatch {
    std::variant<MarketRows, Legacy> table;
    std::uint64_t legacy_epoch{};

    void invalidate() noexcept {
        if (auto* p = std::get_if<0>(&table)) p->invalidate();
        legacy_epoch = 0;
    }

    bool lookup(std::uint64_t epoch, const void* a, const void* b, std::uint8_t& value) noexcept {
        if (auto* p = std::get_if<0>(&table)) return p->lookup(epoch, a, b, value);
        return epoch && epoch == legacy_epoch && std::get<1>(table).lookup(epoch, a, b, value);
    }

    void store(std::uint64_t epoch, const void* a, const void* b, std::uint8_t value) noexcept {
        if (!epoch || !a || !b) return;
        if (!std::holds_alternative<MarketRows>(table) && legacy_epoch != epoch)
            table.template emplace<0>();
        if (auto* p = std::get_if<0>(&table)) {
            if (p->store(epoch, a, b, value)) return;
            table.template emplace<1>();
            legacy_epoch = epoch;
        }
        std::get<1>(table).store(epoch, a, b, value);
    }
};

} // namespace v3::state_trades_fast
