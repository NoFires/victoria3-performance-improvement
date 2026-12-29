#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace v3mac {

// A period in which the game only reads the state the memoised queries depend on. Every period
// gets a new number; overlapping periods disable the memo until all of them have ended.
class Freeze {
    std::atomic<std::uint64_t> word_{0};  // number << 32 | overlapped << 31 | depth
public:
    void enter() {
        auto w = word_.load(std::memory_order_relaxed);
        std::uint64_t next;
        do next = std::uint32_t(w) & 0x7fffffff ? (w | 0x80000000) + 1 : ((w >> 32) + 1) << 32 | 1;
        while (!word_.compare_exchange_weak(w, next, std::memory_order_acq_rel));
    }
    void leave() { word_.fetch_sub(1, std::memory_order_acq_rel); }
    // 0 when results may not be reused.
    std::uint32_t period() const {
        const auto w = word_.load(std::memory_order_acquire);
        return std::uint32_t(w) == 1 ? static_cast<std::uint32_t>(w >> 32) : 0;
    }
};

// Lock-free table shared by all threads. A slot is claimed at most once per period, so its key
// never changes while someone in that period may read it. Losing a race only costs a native call.
template<unsigned Bits>
class FrozenMemo {
    struct alignas(32) Slot { std::atomic<std::uint64_t> tag{0}, a{0}, b{0}, value{0}; };
    std::unique_ptr<Slot[]> slots_{new Slot[std::size_t{1} << Bits]};

public:
    template<class Compute>
    std::uint64_t get(std::uint32_t period, std::uint64_t a, std::uint64_t b, bool& hit, Compute compute) {
        const std::uint64_t ready = std::uint64_t{period} << 1 | 1, busy = std::uint64_t{period} << 1;
        const auto hash = (a * 0x9e3779b97f4a7c15u ^ b) * 0xd6e8feb86659fd93u;
        hit = false;
        for (std::size_t probe = 0; probe < 4; ++probe) {
            auto& s = slots_[((hash >> (64 - Bits)) + probe) & ((std::size_t{1} << Bits) - 1)];
            auto tag = s.tag.load(std::memory_order_acquire);
            if (tag == ready) {
                const auto x = s.a.load(std::memory_order_relaxed), y = s.b.load(std::memory_order_relaxed);
                const auto value = s.value.load(std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_acquire);
                if (s.tag.load(std::memory_order_relaxed) != ready) break;  // a later period took the slot
                if (x != a || y != b) continue;
                hit = true;
                return value;
            }
            // An even tag is a slot still being written, possibly by a straggler of an earlier period.
            if (tag >= busy || (tag && !(tag & 1)) || !s.tag.compare_exchange_strong(tag, busy, std::memory_order_acquire)) break;
            std::atomic_thread_fence(std::memory_order_release);
            const std::uint64_t value = compute();
            s.a.store(a, std::memory_order_relaxed);
            s.b.store(b, std::memory_order_relaxed);
            s.value.store(value, std::memory_order_relaxed);
            s.tag.store(ready, std::memory_order_release);
            return value;
        }
        return compute();
    }
};

} // namespace v3mac
