#pragma once

#include "population/api.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <exception>
#include <memory_resource>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <type_traits>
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
    static constexpr size_t patch_limit = 16;

    // Both the offline totals and the diagnostic witness compare complete
    // fixed-width rows. A result above the budget requests a full rebuild.
    template<class T>
    static size_t changed_rows(std::span<const T> old, std::span<const T> input,
                               uint16_t (&edits)[patch_limit]) noexcept {
        static_assert(std::has_unique_object_representations_v<T>);
        if (old.size() != input.size() || input.size() > grain) return patch_limit + 1;
        constexpr size_t chunk = 128;
        size_t n = 0;
        for (size_t i = 0; i < input.size(); i += chunk) {
            const auto end = std::min(i + chunk, input.size());
            if (!std::memcmp(old.data() + i, input.data() + i, (end - i) * sizeof(T))) continue;
            for (size_t j = i; j < end; ++j) {
                if (!std::memcmp(&old[j], &input[j], sizeof(T))) continue;
                if (n == patch_limit) return patch_limit + 1;
                edits[n++] = static_cast<uint16_t>(j);
            }
        }
        return n;
    }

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

        static void add(Totals& s, const Pop& p) {
            s.workforce += p.workforce;
            s.population += uint64_t(p.workforce) + p.dependents;
            s.literate += p.literate;
        }

        // Validate all edits before touching either level of totals. Allow one
        // move if both states remain represented in the same block.
        size_t patch(std::span<const Pop> input, std::vector<Totals>& result) {
            uint16_t edits[patch_limit];
            const auto n = changed_rows<Pop>(snapshot, input, edits);
            if (n > patch_limit) return 0;
            size_t moved = grain;
            uint16_t target = 0;
            for (size_t k = 0; k < n; ++k) {
                const auto j = edits[k];
                if (snapshot[j].state == input[j].state) continue;
                if (moved != grain) return 0;
                const auto it = std::find_if(partial.begin(), partial.end(),
                    [&](const Totals& s) { return s.state == input[j].state; });
                if (it == partial.end() || std::count(slot.begin(), slot.end(), slot[j]) == 1) return 0;
                moved = j;
                target = static_cast<uint16_t>(it - partial.begin());
            }
            for (size_t k = 0; k < n; ++k) {
                const auto i = edits[k];
                const auto& p = input[i];
                auto& old = snapshot[i];
                const auto from = slot[i], to = i == moved ? target : from;
                auto replace = [&](Totals& a, Totals& b) {
                    a.workforce -= old.workforce;
                    a.population -= uint64_t(old.workforce) + old.dependents;
                    a.literate -= old.literate;
                    add(b, p);
                };
                replace(partial[from], partial[to]);
                replace(result[destination[from]], result[destination[to]]);
                slot[i] = to;
                old = p;
            }
            return n;
        }

        void compute(std::span<const Pop> input, std::pmr::memory_resource* pool) {
            // Check membership, reduce and refresh the snapshot in one pass.
            // If a key differs, discard the local prefix and rebuild from input.
            if (snapshot.size() == input.size()) {
                for (auto& s : partial) s = {s.state, 0, 0, 0};
                size_t i = 0;
                for (; i < input.size(); ++i) {
                    const auto& p = input[i];
                    if (snapshot[i].state != p.state) break;
                    add(partial[slot[i]], p);
                    snapshot[i] = p;
                }
                if (i == input.size()) {
                    remapped = false;
                    return;
                }
            }
            remapped = true;
            std::pmr::unordered_map<uint32_t, uint16_t> ids(pool);
            partial.clear();
            slot.clear();
            slot.reserve(input.size());
            for (const auto& p : input) {
                auto [it, added] = ids.try_emplace(p.state, static_cast<uint16_t>(partial.size()));
                if (added) partial.push_back({p.state, 0, 0, 0});
                slot.push_back(it->second);
                add(partial[it->second], p);
            }
            snapshot.assign(input.begin(), input.end());
        }
    };

    struct alignas(64) Scratch {
        std::exception_ptr error;
        // Only the executing worker touches its pool.
        std::pmr::unsynchronized_pool_resource pool;
    };
    std::vector<Block> blocks;
    std::vector<size_t> dirty;
    std::vector<Totals> result;
    std::span<const Pop> source;
    size_t patched = 0;
    alignas(64) std::atomic<size_t> next{};
    std::deque<Scratch> scratch;
    std::mutex mutex;
    std::condition_variable_any ready;
    std::condition_variable done;
    size_t epoch = 0, invited = 0, pending = 0;
    std::vector<std::jthread> workers; // joined before their shared state is destroyed

    std::span<const Pop> slice(size_t i) const {
        return source.subspan(i * grain, std::min(grain, source.size() - i * grain));
    }

    void drain(size_t id) {
        try {
            for (;;) {
                const auto job = next.fetch_add(1, std::memory_order_relaxed);
                if (job >= dirty.size()) break;
                const auto i = dirty[job];
                blocks[i].compute(slice(i), &scratch[id].pool);
            }
        } catch (...) {
            scratch[id].error = std::current_exception();
        }
    }

    void worker(size_t id, std::stop_token stop) {
        std::unique_lock lock(mutex);
        size_t seen = 0;
        while (ready.wait(lock, stop, [&] { return seen != epoch; })) {
            seen = epoch;
            if (!invited) continue;
            --invited;
            ++pending;
            lock.unlock();
            drain(id);
            lock.lock();
            if (--pending == 0) done.notify_one();
        }
    }

    void dispatch() {
        if (!parallel_dispatch()) {
            for (size_t i : dirty) blocks[i].compute(slice(i), &scratch[0].pool);
            return;
        }
        const auto helpers = std::min(workers.size(), dirty.size() / blocks_per_thread - 1);
        next.store(0, std::memory_order_relaxed);
        {
            std::lock_guard lock(mutex);
            invited = helpers;
            ++epoch;
        }
        if (helpers == workers.size()) ready.notify_all();
        else for (size_t i = 0; i < helpers; ++i) ready.notify_one();
        drain(0);
        std::unique_lock lock(mutex);
        // Late workers must not see borrowed rows after the caller finishes.
        invited = 0;
        done.wait(lock, [&] { return pending == 0; });
        for (auto& r : scratch) if (r.error) std::rethrow_exception(r.error);
    }

    void rebuild_index() {
        std::pmr::unordered_map<uint32_t, size_t> ids(&scratch[0].pool);
        result.clear();
        for (const auto& b : blocks)
            for (const auto& s : b.partial)
                if (ids.try_emplace(s.state).second) result.push_back({s.state, 0, 0, 0});
        // Only sorted state IDs define the public order, never the hash table.
        std::sort(result.begin(), result.end(), [](const Totals& a, const Totals& b) { return a.state < b.state; });
        for (size_t i = 0; i < result.size(); ++i) ids.at(result[i].state) = i;
        for (auto& b : blocks) {
            b.destination.clear();
            for (const auto& s : b.partial) b.destination.push_back(ids.at(s.state));
        }
    }

public:
    explicit PopBatch(size_t threads) { set_threads(threads); }

    // Between updates no worker holds a borrowed row. Keep the block cache
    // and all surviving workers when the automatic CPU budget changes.
    void set_threads(size_t threads) {
        if (!threads) throw std::invalid_argument("threads must be positive");
        if (threads == scratch.size() && threads == workers.size() + 1) return;
        if (workers.size() >= threads) workers.resize(threads - 1);
        scratch.resize(threads);
        for (size_t i = workers.size() + 1; i < threads; ++i)
            workers.emplace_back([this, i](std::stop_token stop) { worker(i, stop); });
    }

    size_t recomputed_blocks() const { return dirty.size(); }
    size_t patched_rows() const { return patched; }
    bool parallel_dispatch() const {
        return !workers.empty() && dirty.size() / blocks_per_thread >= 2;
    }

    const std::vector<Totals>& update(std::span<const Pop> pops) try {
        source = pops;
        struct Reset { std::span<const Pop>& rows; ~Reset() { rows = {}; } } reset{source};
        const size_t count = (pops.size() + grain - 1) / grain;
        bool reindex = count != blocks.size();
        blocks.resize(count);
        dirty.clear();
        patched = 0;
        for (size_t i = 0; i < count; ++i) {
            auto& b = blocks[i];
            const auto input = slice(i);
            if (b.unchanged(input)) continue;
            if (const auto n = reindex ? 0 : b.patch(input, result)) patched += n;
            else dirty.push_back(i);
        }
        if (!reindex && dirty.empty()) return result;
        if (count == 0) {
            result.clear();
            for (auto& r : scratch) r.pool.release();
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
        dirty.clear();
        patched = 0;
        for (auto& r : scratch) {
            r.error = {};
            r.pool.release();
        }
        throw;
    }
};
} // namespace v3
