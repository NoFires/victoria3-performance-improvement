#pragma once

#include "population/api.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <exception>
#include <map>
#include <memory_resource>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <vector>

namespace v3 {
using Pop = V3Pop;
using Totals = V3Totals;
static_assert(sizeof(Pop) == 16);

// One caller owns the batch. The previous result stays valid until the next update.
class PopBatch {
public:
    static constexpr size_t grain = 4096;
    // Budget at least two blocks per participant to amortize dispatch.
    static constexpr size_t blocks_per_thread = 2;

private:
    struct alignas(64) Block {
        std::vector<Pop> snapshot;
        std::vector<uint16_t> slot; // dense index within one 4096-row block
        std::vector<size_t> destination;
        std::vector<Totals> partial;
        bool remapped = false;

        bool unchanged(std::span<const Pop> input) const {
            return snapshot.size() == input.size() &&
                std::memcmp(snapshot.data(), input.data(), input.size_bytes()) == 0;
        }

        void compute(std::span<const Pop> input, std::pmr::memory_resource* pool) {
            // Dense slots depend only on membership, never on the maximum state ID.
            remapped = snapshot.size() != input.size() ||
                !std::equal(input.begin(), input.end(), snapshot.begin(),
                    [](Pop a, Pop b) { return a.state == b.state; });
            if (remapped) {
                std::pmr::unordered_map<uint32_t, uint16_t> ids(pool);
                partial.clear();
                slot.clear();
                slot.reserve(input.size());
                for (const auto& p : input) {
                    auto [it, added] = ids.try_emplace(p.state, static_cast<uint16_t>(partial.size()));
                    if (added) partial.push_back({p.state, 0, 0, 0});
                    slot.push_back(it->second);
                }
            } else {
                for (auto& s : partial) s = {s.state, 0, 0, 0};
            }
            for (size_t i = 0; i < input.size(); ++i) {
                auto& s = partial[slot[i]];
                const auto& p = input[i];
                s.workforce += p.workforce;
                s.population += uint64_t(p.workforce) + p.dependents;
                s.literate += p.literate;
            }
            snapshot.assign(input.begin(), input.end());
        }
    };

    struct alignas(64) Range {
        std::atomic<size_t> next;
        size_t end;
        std::exception_ptr error;
        // Only the executing worker touches its pool, including on stolen jobs.
        std::pmr::unsynchronized_pool_resource pool;
    };
    std::vector<Block> blocks;
    std::vector<size_t> dirty;
    std::vector<Totals> result;
    std::span<const Pop> source;
    std::vector<Range> ranges;
    std::mutex mutex;
    std::condition_variable_any ready;
    std::condition_variable done;
    size_t epoch = 0, pending = 0;
    std::vector<std::jthread> workers; // joined before their shared state is destroyed

    std::span<const Pop> slice(size_t i) const {
        return source.subspan(i * grain, std::min(grain, source.size() - i * grain));
    }

    void drain(size_t id) {
        try {
            // Start with a contiguous local range, then steal unclaimed blocks.
            for (size_t n = 0; n < ranges.size(); ++n) {
                auto& r = ranges[(id + n) % ranges.size()];
                for (;;) {
                    const auto job = r.next.fetch_add(1, std::memory_order_relaxed);
                    if (job >= r.end) break;
                    const auto i = dirty[job];
                    blocks[i].compute(slice(i), &ranges[id].pool);
                }
            }
        } catch (...) {
            ranges[id].error = std::current_exception();
        }
    }

    void worker(size_t id, std::stop_token stop) {
        std::unique_lock lock(mutex);
        size_t seen = 0;
        while (ready.wait(lock, stop, [&] { return seen != epoch; })) {
            seen = epoch;
            lock.unlock();
            drain(id);
            lock.lock();
            if (--pending == 0) done.notify_one();
        }
    }

    void dispatch() {
        if (!parallel_dispatch()) {
            for (size_t i : dirty) blocks[i].compute(slice(i), &ranges[0].pool);
            return;
        }
        for (size_t i = 0; i < ranges.size(); ++i) {
            ranges[i].next = i * dirty.size() / ranges.size();
            ranges[i].end = (i + 1) * dirty.size() / ranges.size();
        }
        {
            std::lock_guard lock(mutex);
            pending = workers.size();
            ++epoch;
        }
        ready.notify_all();
        drain(0);
        std::unique_lock lock(mutex);
        done.wait(lock, [&] { return pending == 0; });
        for (auto& r : ranges) if (r.error) std::rethrow_exception(r.error);
    }

    void rebuild_index() {
        std::pmr::map<uint32_t, size_t> ids(&ranges[0].pool);
        for (const auto& b : blocks)
            for (const auto& s : b.partial) ids.try_emplace(s.state);
        result.clear();
        for (auto& [state, index] : ids) {
            index = result.size();
            result.push_back({state, 0, 0, 0});
        }
        for (auto& b : blocks) {
            b.destination.clear();
            for (const auto& s : b.partial) b.destination.push_back(ids.at(s.state));
        }
    }

public:
    explicit PopBatch(size_t threads) : ranges(threads) {
        if (!threads) throw std::invalid_argument("threads must be positive");
        for (size_t i = 1; i < threads; ++i)
            workers.emplace_back([this, i](std::stop_token stop) { worker(i, stop); });
    }

    size_t recomputed_blocks() const { return dirty.size(); }
    bool parallel_dispatch() const {
        return !workers.empty() && dirty.size() / blocks_per_thread >= ranges.size();
    }

    const std::vector<Totals>& update(std::span<const Pop> pops) try {
        source = pops;
        const size_t count = (pops.size() + grain - 1) / grain;
        bool reindex = count != blocks.size();
        blocks.resize(count);
        dirty.clear();
        for (size_t i = 0; i < count; ++i)
            if (!blocks[i].unchanged(slice(i))) dirty.push_back(i);
        if (!reindex && dirty.empty()) return result;
        if (count == 0) {
            result.clear();
            for (auto& r : ranges) r.pool.release();
            return result;
        }
        const bool incremental = !reindex && dirty.size() * 2 < count;
        if (incremental) {
            for (size_t index : dirty) {
                const auto& b = blocks[index];
                for (size_t i = 0; i < b.partial.size(); ++i) {
                    auto& s = result[b.destination[i]];
                    s.workforce -= b.partial[i].workforce;
                    s.population -= b.partial[i].population;
                    s.literate -= b.partial[i].literate;
                }
            }
        }
        dispatch();
        for (size_t i : dirty) reindex |= blocks[i].remapped;
        if (reindex) rebuild_index();
        else if (!incremental) for (auto& s : result) s = {s.state, 0, 0, 0};
        // Commit in block order, independent of the order in which workers finish.
        const bool merge_all = reindex || !incremental;
        for (size_t j = 0; j < (merge_all ? count : dirty.size()); ++j) {
            const auto& b = blocks[merge_all ? j : dirty[j]];
            for (size_t i = 0; i < b.partial.size(); ++i) {
                auto& s = result[b.destination[i]];
                s.workforce += b.partial[i].workforce;
                s.population += b.partial[i].population;
                s.literate += b.partial[i].literate;
            }
        }
        return result;
    } catch (...) {
        blocks.clear();
        result.clear();
        for (auto& r : ranges) r.error = {};
        throw;
    }
};
} // namespace v3
