#pragma once
#include "invest_priority_fast.hpp"

#if defined(V3_WAVE3_DELAY) && defined(V3_PROFILE)
#error Wave 3 delay requires the shared slots in a non-profile build
#endif
#if defined(V3_WAVE3_DELAY) && defined(V3_WAVE3_REFILL)
#error Use only one Wave 3 delay implementation
#endif

// Opt-in experiment on the existing single-player Wave 3 path.
// The caller owns the plan under g_wave3_busy through the end of ordered commit.
namespace v3::delay {
using namespace invest_priority_fast;
using Count = unsigned long long;
using Byte = unsigned char;
#ifdef V3_DELAY_CHECK
inline constexpr bool check = true;
#else
inline constexpr bool check = false;
#endif

struct Key {
    std::uint32_t owner{}, target{};
    std::uintptr_t type{};
    bool operator==(const Key&) const = default;
    unsigned index() const noexcept {
        auto h = owner * 0x9e3779b1ULL ^ target * 0x85ebca6bULL ^ (type >> 4);
        return static_cast<unsigned>((h ^ (h >> 12) ^ (h >> 24)) & 4095);
    }
};

static_assert(kMaxStates % 64 == 0);
struct Pattern {
    Key key{};
    std::uint64_t rejected[kMaxStates / 64]{};
    bool used(int i) const noexcept { return (rejected[i >> 6] >> (i & 63)) & 1u; }
    void remember(int i) noexcept { rejected[i >> 6] |= std::uint64_t{1} << (i & 63); }
};

struct alignas(16) Seed {
    Byte initial[0x50];
    bool pending;
};

struct Counters {
    Count ready{}, fixed{}, rejected{}, saved{}, late{}, mismatch{}, verified{};
};

struct Plan {
    Pattern history[4096]{}, next{};
    const Pattern* prior{};
    Seed seeds[kMaxStates]{};
    std::atomic<int> first{kMaxStates};
    Counters batch{};

    void begin(Key key) noexcept {
        next = {};
        next.key = key;
        const auto& old = history[key.index()];
        prior = old.key == key ? &old : nullptr;
        first.store(kMaxStates, std::memory_order_relaxed);
        batch = {};
    }

    // Each ticket has one writer. The relaxed minimum is a hint only. Neither
    // the history nor the order in which helpers run can authorize a rejection.
    bool choose(int i, bool pass, bool draw, int kind, ModePrngBranch branch, const Byte* er) noexcept {
        auto& s = seeds[i];
        s.pending = false;
        if (!prior) return false;
        if (kind == 2 || (draw && branch == ModePrngBranch::both)) {
            int seen = first.load(std::memory_order_relaxed);
            while (seen > i && !first.compare_exchange_weak(seen, i, std::memory_order_relaxed)) {}
            return false;
        }
        if (pass || draw || kind != 1 || !prior->used(i) || first.load(std::memory_order_relaxed) >= i)
            return false;
        std::memcpy(s.initial, er, sizeof(s.initial));
        s.pending = true;
        return true;
    }

    // Re-read the live flag at the point where the unmodified commit will test it.
    bool needs_eval(int i, const EvalSlot& slot, Byte flag) noexcept {
        ++batch.ready;
        if (slot.pass_if_b81 || slot.needs_mode_prng || slot.eval_mode != 1) return false;
        ++batch.fixed;
        const auto& s = seeds[i];
        if (!slot_passes_flag81(flag, slot.pass_if_b81)) {
            next.remember(i);
            ++batch.rejected;
            if (s.pending) ++batch.saved;
            return false;
        }
        if (!s.pending) return false;
        ++batch.late;
        return true;
    }

    void finish() noexcept { history[next.key.index()] = next; }
};

inline Plan plan{};
inline std::atomic<Count> totals[8]{};
inline void publish() noexcept {
    const auto& b = plan.batch;
    const Count values[] = {1, b.ready, b.fixed, b.rejected, b.saved, b.late, b.mismatch, b.verified};
    static_assert(sizeof(values) == 8 * sizeof(Count));
    for (unsigned i = 0; i < 8; ++i)
        if (values[i]) totals[i].fetch_add(values[i], std::memory_order_relaxed);
    plan.finish();
}
inline std::size_t summary(char* buf, std::size_t cap) noexcept {
    const int n = std::snprintf(buf, cap,
        "[delay] check=%u batches=%llu ready=%llu fixed=%llu rejected=%llu saved=%llu late=%llu mismatch=%llu verified=%llu\n",
        unsigned(check), totals[0].load(), totals[1].load(), totals[2].load(), totals[3].load(),
        totals[4].load(), totals[5].load(), totals[6].load(), totals[7].load());
    return n > 0 && std::size_t(n) < cap ? std::size_t(n) : 0;
}
} // namespace v3::delay
