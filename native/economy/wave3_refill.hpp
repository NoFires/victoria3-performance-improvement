#pragma once
#include "invest_priority_fast.hpp"

#if defined(V3_WAVE3_REFILL) && defined(V3_PROFILE)
#error Wave 3 refill requires the shared slots in a non-profile build
#endif

// Opt-in experiment on the existing single-player Wave 3 path.
// The caller owns the plan under g_wave3_busy, including any second dispatch.
namespace v3::refill {
using namespace invest_priority_fast;
using Count = unsigned long long;
using Byte = unsigned char;
#ifdef V3_REFILL_CHECK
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

struct Pattern {
    Key key{};
    std::uint64_t rejected[kMaxStates / 64]{};
    bool used(int i) const noexcept { return (rejected[i >> 6] >> (i & 63)) & 1u; }
    void remember(int i) noexcept { rejected[i >> 6] |= std::uint64_t{1} << (i & 63); }
};

struct alignas(16) Seed {
    Byte initial[0x50];
    bool pending, filled, helper, mismatch;
};

struct Counters {
    Count ready{}, fixed{}, rejected{}, saved{}, late{}, mismatch{}, verified{};
    Count dispatches{}, parallel{}, helpers{}, extra{}, skipped{}, joined{};
};

struct Plan {
    Pattern history[4096]{}, next{};
    const Pattern* prior{};
    Seed seeds[kMaxStates]{};
    int items[kMaxStates]{};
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
        s.pending = s.filled = s.helper = s.mismatch = false;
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
            if (s.pending) {
                if (s.filled) ++batch.extra;
                else ++batch.saved;
            }
            return false;
        }
        if (!s.pending) return false;
        ++batch.late;
        return !s.filled;
    }

    // The first miss observes flag81 == 0. Only a winning mode 2 can set it.
    // Stop before the next possible mode 2, including a two-way draw. A
    // non-ready slot can still contain a seed from another generation.
    int collect(int from, int n, const EvalSlot* slots) noexcept {
        int size = 0;
        for (int i = from; i < n; ++i) {
            const auto& s = slots[i];
            if (!s.ready) continue;
            if (s.eval_mode == 2 ||
                (s.needs_mode_prng && s.mode_branch != unsigned(ModePrngBranch::only_mode1))) break;
            if (seeds[i].pending && !seeds[i].filled) items[size++] = i;
        }
        return size;
    }
    void finish() noexcept { history[next.key.index()] = next; }
};

inline unsigned refill_workers(int count, unsigned budget) noexcept {
    if (count < 6) return 1;
    const unsigned max_workers = (static_cast<unsigned>(count) + 2u) / 3u;
    return max_workers < budget ? max_workers : budget;
}

inline Plan plan{};
inline std::atomic<Count> totals[14]{};
inline void publish() noexcept {
    const auto& b = plan.batch;
    const Count values[] = {1, b.ready, b.fixed, b.rejected, b.saved, b.late, b.mismatch, b.verified,
                            b.dispatches, b.parallel, b.helpers, b.extra, b.skipped, b.joined};
    static_assert(sizeof(values) == 14 * sizeof(Count));
    for (unsigned i = 0; i < 14; ++i)
        if (values[i]) totals[i].fetch_add(values[i], std::memory_order_relaxed);
    plan.finish();
}
inline std::size_t summary(char* buf, std::size_t cap) noexcept {
    const int n = std::snprintf(buf, cap,
        "[delay] check=%u batches=%llu ready=%llu fixed=%llu rejected=%llu saved=%llu late=%llu mismatch=%llu verified=%llu"
        " dispatches=%llu parallel=%llu helpers=%llu extra=%llu skipped=%llu joined=%llu\n",
        unsigned(check), totals[0].load(), totals[1].load(), totals[2].load(), totals[3].load(),
        totals[4].load(), totals[5].load(), totals[6].load(), totals[7].load(), totals[8].load(),
        totals[9].load(), totals[10].load(), totals[11].load(), totals[12].load(), totals[13].load());
    return n > 0 && std::size_t(n) < cap ? std::size_t(n) : 0;
}
} // namespace v3::refill
