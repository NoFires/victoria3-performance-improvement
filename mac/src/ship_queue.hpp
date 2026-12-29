#pragma once
// Linear-time replacement for the ship queue progress prediction, free of game dependencies
// so it can be tested offline. Mirrors NShips::CalcMilitaryConstructionProgress (1.15.3 arm64).
#include "../../native/ai/ship_queue_seen.hpp"
#include "fixed.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

namespace v3mac::ship_queue {

struct Pair {
    std::int64_t used, allocated;
    bool operator==(const Pair&) const = default;
};

template<class T>
T read(const void* base, std::size_t offset) {
    T value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(base) + offset, sizeof(T));
    return value;
}

inline constexpr std::size_t kMaxQueue = 16384;
using Seen = ship_dedup::Seen<kMaxQueue>;

// The native loop scans every earlier id for each entry. Only the first occurrence of an id is
// predicted and paid for; repeats append a zero pair. The loop stops once the budget is spent.
// Returns false, without output, if the queue is larger than the table supports.
template<class Predict>
bool progress(Seen& seen, const void* const* entries, std::int32_t count, std::int64_t budget,
              std::vector<Pair>& out, Predict predict) {
    out.clear();
    if (!seen.reset(count)) return false;
    for (std::int32_t i = 0; i < count && budget > 0; ++i) {
        const void* item = entries[i];
        Pair pair{};
        if (seen.first(read<std::uint32_t>(item, 8))) {
            pair = predict(item, budget);
            budget = static_cast<std::int64_t>(static_cast<std::uint64_t>(budget) - static_cast<std::uint64_t>(pair.used));
        }
        out.push_back(pair);
    }
    return true;
}

// Goods needed by a whole queue. Every building scales each unit amount by its own share with
// truncation, so equal (goods, unit) pairs can be counted but different units cannot be merged.
struct Need {
    const void* goods;
    std::int64_t unit;
    std::int64_t count;
};

class Needs {
    struct Batch { const void* list; std::int64_t ratio, count; };
    std::vector<Batch> batches_;
    std::vector<std::int32_t> slots_;

public:
    std::vector<Need> items;

    void clear() {
        batches_.clear();
        slots_.assign(64, -1);
        items.clear();
    }
    // One queue entry: a goods list and the fraction of its cost being worked on.
    void add(const void* list, std::int64_t ratio) {
        if (!batches_.empty() && batches_.back().list == list && batches_.back().ratio == ratio) {
            ++batches_.back().count;
            return;
        }
        auto& slot = find(list, ratio);
        if (slot >= 0) {
            ++batches_[static_cast<std::size_t>(slot)].count;
            return;
        }
        slot = static_cast<std::int32_t>(batches_.size());
        batches_.push_back({list, ratio, 1});
        if (batches_.size() * 2 > slots_.size()) {
            slots_.assign(slots_.size() * 4, -1);
            for (std::size_t i = 0; i < batches_.size(); ++i)
                find(batches_[i].list, batches_[i].ratio) = static_cast<std::int32_t>(i);
        }
    }
    // expand(list, visit): calls visit(goods, amount) for each good in the list.
    template<class Expand>
    void finish(Expand expand) {
        for (const auto& b : batches_)
            expand(b.list, [&](const void* goods, std::int64_t amount) {
                items.push_back({goods, fixed::mul(b.ratio, amount), b.count});
            });
        std::sort(items.begin(), items.end(), [](const Need& a, const Need& b) {
            return a.goods != b.goods ? std::less<>{}(a.goods, b.goods) : a.unit < b.unit;
        });
        std::size_t n = 0;
        for (const auto& item : items) {
            if (n && items[n - 1].goods == item.goods && items[n - 1].unit == item.unit) items[n - 1].count += item.count;
            else items[n++] = item;
        }
        items.resize(n);
    }
    // visit(goods, smallest unit, total) once per good for a building with this share.
    template<class Visit>
    void scale(std::int64_t share, Visit visit) const {
        for (std::size_t i = 0; i < items.size();) {
            const void* goods = items[i].goods;
            const auto least = items[i].unit;
            std::int64_t total = 0;
            for (; i < items.size() && items[i].goods == goods; ++i)
                total = fixed::wrap_add(total, fixed::wrap_mul(fixed::mul(items[i].unit, share), items[i].count));
            visit(goods, least, total);
        }
    }

private:
    std::int32_t& find(const void* list, std::int64_t ratio) {
        auto h = (reinterpret_cast<std::uintptr_t>(list) ^ static_cast<std::uint64_t>(ratio) * 0x9e3779b97f4a7c15u) * 0xbf58476d1ce4e5b9u;
        for (std::size_t i = h >> 32;; ++i) {
            auto& slot = slots_[i & (slots_.size() - 1)];
            if (slot < 0) return slot;
            const auto& b = batches_[static_cast<std::size_t>(slot)];
            if (b.list == list && b.ratio == ratio) return slot;
        }
    }
};

// Valid only inside one building refresh, on the thread running it.
struct Memo {
    const void* queue = nullptr;
    const void* entries = nullptr;
    std::int32_t count = 0;
    std::int64_t budget = 0;
    std::vector<Pair> pairs;
    Needs needs;
    bool valid = false, needs_valid = false;

    bool matches(const void* q, const void* e, std::int32_t n, std::int64_t b) const {
        return valid && queue == q && entries == e && count == n && budget == b;
    }
};

} // namespace v3mac::ship_queue
