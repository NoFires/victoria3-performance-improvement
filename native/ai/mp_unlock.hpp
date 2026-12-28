#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif

#if defined(_WIN32) && defined(V3_PROFILE)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cwchar>
#include "../scheduling/features.hpp"
#endif

namespace v3::mp_unlock {

inline constexpr std::uint32_t kUnlockDiplomacy = 1u << 0;    // bit 35 diplomacy_fast
inline constexpr std::uint32_t kUnlockAstar = 1u << 1;        // bit 43 astar_fast (per-search only)
inline constexpr std::uint32_t kUnlockSupplyPartA = 1u << 2;  // bit 58 on_cbe060 (per-search only)
inline constexpr std::uint32_t kUnlockSupplyPartB = 1u << 3;  // bit 58 on_cc14c0 + EpochStatePassCache
inline constexpr std::uint32_t kUnlockMarketDelta = 1u << 4;  // bit 55 market_delta_fast
inline constexpr std::uint32_t kUnlockShipQueueBatch = 1u << 5; // bit 61 queue_eval_fast
inline constexpr std::uint32_t kUnlockJoinCombat = 1u << 6; // host rebuild, bits 62 and 63
inline constexpr std::uint32_t kUnlockValidMask =
    kUnlockDiplomacy | kUnlockAstar | kUnlockSupplyPartA |
    kUnlockSupplyPartB | kUnlockMarketDelta | kUnlockShipQueueBatch | kUnlockJoinCombat;

// Exact inversion of UpdateAI EMA update at 0x161a4f1..0x161a536 (int32 [target+0x08]).
// Always evaluated in int64_t to prevent int32 overflow on multi-second spikes.
constexpr std::int64_t invert_updateai_ema_us(std::int32_t before_ema,
                                              std::int32_t after_ema) noexcept {
    return 5LL * static_cast<std::int64_t>(after_ema) -
           4LL * static_cast<std::int64_t>(before_ema);
}

inline bool parse_unlock_env_digits(const wchar_t* s, std::uint64_t& out,
                                    std::size_t max_digits = 18) noexcept {
    out = 0ULL;
    if (!s || !*s) return false;
    std::size_t digits = 0;
    for (const wchar_t* p = s; *p; ++p) {
        if (*p < L'0' || *p > L'9' || digits >= max_digits) return false;
        const auto digit = static_cast<std::uint64_t>(*p - L'0');
        if (out > (UINT64_MAX - digit) / 10ULL) return false;
        out = out * 10ULL + digit;
        ++digits;
    }
    return digits > 0;
}

// Bounded leaf spinlock (never blocks indefinitely if a thread crashes inside VEH).
struct LeafSpinGuard {
    std::atomic_flag* flag = nullptr;
    bool locked = false;

    explicit LeafSpinGuard(std::atomic_flag& f, unsigned max_spins = 2000u) noexcept : flag(&f) {
        for (unsigned i = 0; i < max_spins; ++i) {
            if (!f.test_and_set(std::memory_order_acquire)) {
                locked = true;
                return;
            }
#if defined(_M_X64) || defined(__x86_64__)
            _mm_pause();
#endif
        }
    }

    ~LeafSpinGuard() noexcept {
        if (locked && flag) {
            flag->clear(std::memory_order_release);
        }
    }

    LeafSpinGuard(const LeafSpinGuard&) = delete;
    LeafSpinGuard& operator=(const LeafSpinGuard&) = delete;
};

struct UpdateAiEmaTracker {
    static constexpr std::size_t kActionCap = 64;
    static constexpr std::size_t kTopCap = 8;
    static constexpr std::size_t kWorkerSnapCap = 4096;

    struct TopEntry {
        std::int64_t us = 0;
        std::int32_t action_id = -1;
        std::uint32_t owner_id = 0;
    };

    struct ActionStat {
        std::uint64_t calls = 0;
        std::uint64_t total_us = 0;
        std::int64_t max_us = 0;
    };

    struct ActionSample {
        std::int32_t action_id = -1;
        std::uint32_t owner_id = 0;
        std::int64_t raw_us = 0;
    };

    mutable std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> lock_drops_{0};
    std::uint64_t prep_calls_ = 0;
    std::uint64_t prep_us_total_ = 0;
    std::int64_t prep_us_max_ = 0;
    std::uint64_t worker_us_sum_ = 0;
    std::uint64_t action_samples_ = 0;
    std::uint64_t unknown_action_calls_ = 0;
    std::uint64_t overflow_batches_ = 0;
    std::uint64_t invalid_batches_ = 0;
    ActionStat actions_[kActionCap]{};
    TopEntry top_[kTopCap]{};

    void record_action_unlocked(std::int32_t action_id,
                                std::uint32_t owner_id,
                                std::int64_t raw_us) noexcept {
        const std::int64_t us = raw_us > 0 ? raw_us : 0;
        ++action_samples_;
        if (action_id >= 0 && static_cast<std::size_t>(action_id) < kActionCap) {
            ActionStat& st = actions_[action_id];
            ++st.calls;
            st.total_us += static_cast<std::uint64_t>(us);
            if (us > st.max_us) st.max_us = us;
        } else {
            ++unknown_action_calls_;
        }
        // Maintain descending Top-8 slowest single-action observations.
        if (us > top_[kTopCap - 1].us || top_[kTopCap - 1].action_id < 0) {
            std::size_t pos = kTopCap - 1;
            while (pos > 0 && (top_[pos - 1].action_id < 0 || us > top_[pos - 1].us)) {
                top_[pos] = top_[pos - 1];
                --pos;
            }
            top_[pos] = TopEntry{us, action_id, owner_id};
        }
    }

    void reset() noexcept {
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        lock_drops_.store(0, std::memory_order_relaxed);
        prep_calls_ = 0;
        prep_us_total_ = 0;
        prep_us_max_ = 0;
        worker_us_sum_ = 0;
        action_samples_ = 0;
        unknown_action_calls_ = 0;
        overflow_batches_ = 0;
        invalid_batches_ = 0;
        for (auto& a : actions_) a = ActionStat{};
        for (auto& t : top_) t = TopEntry{};
    }

    void record_prep(std::int64_t us) noexcept {
        const std::int64_t clamped = us > 0 ? us : 0;
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ++prep_calls_;
        prep_us_total_ += static_cast<std::uint64_t>(clamped);
        if (clamped > prep_us_max_) prep_us_max_ = clamped;
    }

    void record_worker_us(std::int64_t us) noexcept {
        if (us <= 0) return;
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        worker_us_sum_ += static_cast<std::uint64_t>(us);
    }

    void record_worker_batch(std::int64_t worker_us,
                             const ActionSample* items,
                             std::size_t count) noexcept {
        if (worker_us <= 0 && count == 0) return;
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (worker_us > 0) {
            worker_us_sum_ += static_cast<std::uint64_t>(worker_us);
        }
        if (items) {
            for (std::size_t i = 0; i < count; ++i) {
                record_action_unlocked(items[i].action_id, items[i].owner_id, items[i].raw_us);
            }
        }
    }

    void record_overflow() noexcept {
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ++overflow_batches_;
    }

    void record_invalid() noexcept {
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ++invalid_batches_;
    }

    void record_action(std::int32_t action_id, std::uint32_t owner_id, std::int64_t raw_us) noexcept {
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        record_action_unlocked(action_id, owner_id, raw_us);
    }

    bool has_activity(std::uint32_t unlock_mask) const noexcept {
        if (unlock_mask != 0u || lock_drops_.load(std::memory_order_relaxed) > 0) return true;
        LeafSpinGuard g(lock_);
        if (!g.locked) return false;
        return prep_calls_ > 0 || worker_us_sum_ > 0 || action_samples_ > 0 ||
               overflow_batches_ > 0 || invalid_batches_ > 0;
    }

    std::size_t format_summary(char* buf, std::size_t cap, std::uint32_t unlock_mask) const noexcept {
        if (!buf || cap == 0) return 0;
        buf[0] = '\0';

        const std::uint64_t lock_drops = lock_drops_.load(std::memory_order_relaxed);
        std::uint64_t prep_calls = 0;
        std::uint64_t prep_us_total = 0;
        std::int64_t prep_us_max = 0;
        std::uint64_t worker_us_sum = 0;
        std::uint64_t action_samples = 0;
        std::uint64_t unknown_calls = 0;
        std::uint64_t overflow_batches = 0;
        std::uint64_t invalid_batches = 0;
        TopEntry top_copy[kTopCap]{};
        ActionStat actions_copy[kActionCap]{};

        {
            LeafSpinGuard g(lock_);
            if (!g.locked) return 0;
            prep_calls = prep_calls_;
            prep_us_total = prep_us_total_;
            prep_us_max = prep_us_max_;
            worker_us_sum = worker_us_sum_;
            action_samples = action_samples_;
            unknown_calls = unknown_action_calls_;
            overflow_batches = overflow_batches_;
            invalid_batches = invalid_batches_;
            std::memcpy(top_copy, top_, sizeof(top_copy));
            std::memcpy(actions_copy, actions_, sizeof(actions_copy));
        }

        std::size_t pos = 0;
        auto append = [&](const char* fmt, auto... args) noexcept {
            if (pos + 1 >= cap) return;
            const int n = std::snprintf(buf + pos, cap - pos, fmt, args...);
            if (n <= 0) return;
            const std::size_t avail = cap - pos - 1;
            pos += static_cast<std::size_t>(n) > avail ? avail : static_cast<std::size_t>(n);
        };

        append("[updateai_ema_top] mp_unlock_mask=0x%x prep_calls=%llu prep_us_total=%llu "
               "prep_us_max=%lld worker_us_sum=%llu samples=%llu unknown_actions=%llu "
               "overflow_batches=%llu invalid_batches=%llu lock_drops=%llu\n",
               unlock_mask,
               static_cast<unsigned long long>(prep_calls),
               static_cast<unsigned long long>(prep_us_total),
               static_cast<long long>(prep_us_max),
               static_cast<unsigned long long>(worker_us_sum),
               static_cast<unsigned long long>(action_samples),
               static_cast<unsigned long long>(unknown_calls),
               static_cast<unsigned long long>(overflow_batches),
               static_cast<unsigned long long>(invalid_batches),
               static_cast<unsigned long long>(lock_drops));

        bool any_top = false;
        for (std::size_t i = 0; i < kTopCap; ++i) {
            if (top_copy[i].action_id < 0) break;
            if (!any_top) {
                append("top8=");
                any_top = true;
            } else {
                append(" ");
            }
            append("#%zu(a=%d,own=%u,us=%lld)",
                   i + 1, top_copy[i].action_id, top_copy[i].owner_id,
                   static_cast<long long>(top_copy[i].us));
        }
        if (any_top) append("\n");

        // Print up to 8 highest total_us actions.
        std::size_t order[kActionCap]{};
        std::size_t active_cnt = 0;
        for (std::size_t i = 0; i < kActionCap; ++i) {
            if (actions_copy[i].calls > 0) order[active_cnt++] = i;
        }
        const std::size_t show = active_cnt < 8 ? active_cnt : 8;
        for (std::size_t i = 0; i < show; ++i) {
            std::size_t best = i;
            for (std::size_t j = i + 1; j < active_cnt; ++j) {
                if (actions_copy[order[j]].total_us > actions_copy[order[best]].total_us) {
                    best = j;
                }
            }
            if (best != i) {
                const std::size_t tmp = order[i];
                order[i] = order[best];
                order[best] = tmp;
            }
        }
        if (show > 0) {
            append("actions_top=");
            for (std::size_t i = 0; i < show; ++i) {
                const std::size_t id = order[i];
                const ActionStat& a = actions_copy[id];
                if (i > 0) append(" ");
                append("a%zu(c=%llu,tot=%llu,max=%lld)",
                       id,
                       static_cast<unsigned long long>(a.calls),
                       static_cast<unsigned long long>(a.total_us),
                       static_cast<long long>(a.max_us));
            }
            append("\n");
        }
        buf[pos] = '\0';
        return pos;
    }
};

#ifdef V3_PROFILE
inline std::atomic<std::uint32_t> g_mp_unlock_mask{0u};
inline std::atomic<bool> g_ai_probe{false};
inline UpdateAiEmaTracker g_ema_tracker{};

inline std::uint32_t mask() noexcept {
    return g_mp_unlock_mask.load(std::memory_order_acquire);
}

inline bool enabled(std::uint32_t bit) noexcept {
    return bit && (mask() & bit) == bit;
}

inline bool probe_enabled() noexcept {
    return g_ai_probe.load(std::memory_order_acquire);
}

inline UpdateAiEmaTracker& ema_tracker() noexcept {
    return g_ema_tracker;
}

inline bool has_activity() noexcept {
    return probe_enabled() && g_ema_tracker.has_activity(mask());
}

inline std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    return g_ema_tracker.format_summary(buf, cap, mask());
}

#if defined(_WIN32)
inline void init(std::uint64_t mode, bool has_trace) noexcept {
    g_ai_probe.store(false, std::memory_order_release);
    g_mp_unlock_mask.store(0u, std::memory_order_release);
    if (!has_trace || !(mode & feature::mp_resync_guard) || !feature::valid(mode)) return;

    // Require the same explicit task selection as the engine, never a fallback mask.
    wchar_t buf[22]{};
    std::uint64_t selected = 0;
    const DWORD n = GetEnvironmentVariableW(L"V3PERF_TASK_TEST", buf, 22);
    if (!n || n >= 22 || !parse_unlock_env_digits(buf, selected, 21) || selected != mode) return;
    std::uint64_t raw = 0;
    const DWORD len = GetEnvironmentVariableW(L"V3PERF_MP_UNLOCK", buf, 22);
    if (len >= 22 || (len && !parse_unlock_env_digits(buf, raw))) return;
    if (!raw) {
        const bool probe = GetEnvironmentVariableW(L"V3PERF_AI_PROBE", buf, 22) == 1 && buf[0] == L'1';
        g_ai_probe.store(probe, std::memory_order_release);
        return;
    }
    std::uint32_t allowed = 0u;
    if (mode & feature::diplomacy_fast) allowed |= kUnlockDiplomacy;
    if (mode & feature::astar_fast) allowed |= kUnlockAstar;
    if (mode & feature::supply_astar_fast) allowed |= kUnlockSupplyPartA | kUnlockSupplyPartB;
    if (mode & feature::market_delta_fast) allowed |= kUnlockMarketDelta;
    if (mode & feature::queue_eval_fast) allowed |= kUnlockShipQueueBatch;
    // The combined experiment is confined to the paired VC or FULL mode. No other mixed join bits.
    constexpr auto paired = feature::smart_pace | feature::queue_eval_fast |
                            feature::mp_resync_guard | feature::mp_join_fast;
    constexpr auto full = feature::player | feature::mp_resync_guard | feature::mp_join_fast;
    if ((raw == kUnlockJoinCombat && (mode & feature::mp_join_fast)) ||
        (raw == (kUnlockJoinCombat | kUnlockShipQueueBatch) && (mode == paired || mode == full)))
        allowed |= kUnlockJoinCombat;
    if ((raw & allowed) != raw) return;
    g_mp_unlock_mask.store(static_cast<std::uint32_t>(raw), std::memory_order_release);
}
#endif
#else
constexpr bool enabled(std::uint32_t) noexcept { return false; }
constexpr bool probe_enabled() noexcept { return false; }
#endif

inline bool enabled_for_role(std::uint32_t bit, std::uint8_t role) noexcept {
    return (role == 1 || role == 2) && enabled(bit);
}

} // namespace v3::mp_unlock
