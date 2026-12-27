#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif

namespace v3::updateai_commit_probe {

// Verified Victoria 3 1.15.3 RVAs (image base 0x140000000, sole caller 0x16e1f78).
inline constexpr std::uintptr_t kRvaFn165c660 = 0x165c660u;
inline constexpr std::uintptr_t kRvaLoop165c6b0 = 0x165c6b0u;
inline constexpr std::uintptr_t kRvaEpilog165c808 = 0x165c808u;
inline constexpr std::uintptr_t kRvaThunk16e1f70 = 0x16e1f70u;
inline constexpr std::uintptr_t kRvaCall165c6f1 = 0x165c6f1u;
inline constexpr std::uintptr_t kRvaCall165c716 = 0x165c716u;
inline constexpr std::uintptr_t kRvaCall165c73c = 0x165c73cu;
inline constexpr std::uintptr_t kRvaCall165c778 = 0x165c778u;

inline constexpr char kSigFn165c660[25] =
    "\x4c\x8b\xdc\x45\x88\x4b\x20\x49\x89\x53\x10\x55\x41\x55\x48\x81"
    "\xec\xd8\x00\x00\x00\x49\x89\x5b";
inline constexpr char kSigLoop165c6b0[25] =
    "\x48\x63\xc3\x48\x8d\x0c\x40\x49\x8b\x45\x40\x4c\x8d\x24\xcd\x00"
    "\x00\x00\x00\x49\x8b\x34\x04\x49";
inline constexpr char kSigEpilog165c808[25] =
    "\x48\x8b\xbc\x24\xc8\x00\x00\x00\x48\x8b\x9c\x24\xf0\x00\x00\x00"
    "\x84\xc0\x74\x08\x41\x89\x6d\x1c";
inline constexpr char kSigThunk16e1f70[14] =
    "\x45\x0f\xb6\x09\x48\x8b\x49\x08\xe9\xe3\xa6\xf7\xff";
inline constexpr char kSigCall165c6f1[25] =
    "\xff\x50\x30\x84\xc0\x0f\x84\x8d\x00\x00\x00\x4c\x8b\x36\x4c\x8d"
    "\x0d\x6a\xb0\xe2\x03\x49\x8b\xce";
inline constexpr char kSigCall165c716[25] =
    "\xe8\xc9\xb2\xdb\x02\x49\x8b\x16\x48\x8b\xe8\x49\x8b\xce\x48\x85"
    "\xc0\x75\x05\xff\x52\x38\xeb\x13";
inline constexpr char kSigCall165c73c[25] =
    "\xe8\x2f\xb5\xa3\xff\x80\x3d\x85\x3c\x5e\x04\x00\x74\x0d\x80\x3d"
    "\x23\xde\xdd\x03\x00\x74\x04\xb2";
inline constexpr char kSigCall165c778[25] =
    "\xe8\xd3\xf3\xe1\xff\x48\x8d\x4c\x24\x40\xe8\x49\xf5\xe1\xff\x33"
    "\xed\x48\x83\xc6\x08\x49\x3b\xf7";

// Verified struct offsets inside 0x165c660.
inline constexpr std::size_t kOffObjTargets = 0x10u;
inline constexpr std::size_t kOffObjTargetCount = 0x1cu;
inline constexpr std::size_t kOffObjAuxCount = 0x34u;
inline constexpr std::size_t kOffObjQueues = 0x40u;
inline constexpr std::size_t kOffObjQueuesCount = 0x4cu;
inline constexpr std::size_t kQueueStride = 0x18u;
inline constexpr std::size_t kOffQueueCmds = 0x00u;
inline constexpr std::size_t kOffQueueCmdCount = 0x0cu;
inline constexpr std::size_t kOffTargetActionId = 0x0cu;
inline constexpr std::size_t kOffTargetOwner = 0x10u;
inline constexpr std::size_t kOffOwnerId = 0x50u;

inline constexpr std::size_t kTopCap = 8;
inline constexpr std::size_t kVtSampleCap = 4;
inline constexpr std::size_t kVtTotalCap = 64;
inline constexpr std::size_t kFlushChunkCap = 512;

template <typename T>
inline T load_u(const void* p) noexcept {
    T value{};
    std::memcpy(&value, p, sizeof(value));
    return value;
}

inline std::uint32_t ptr_to_rva(std::uintptr_t ptr,
                                std::uintptr_t image_base,
                                std::uintptr_t image_size) noexcept {
    if (image_base == 0 || image_size == 0) return 0u;
    if (ptr >= image_base && (ptr - image_base) < image_size) {
        return static_cast<std::uint32_t>(ptr - image_base);
    }
    return 0u;
}

struct CommitTargetSample {
    std::int64_t us = 0;
    std::int32_t action_id = -1;
    std::uint32_t owner_id = 0;
    std::uint32_t cmd_cnt = 0;
    std::uint32_t vt_rva[kVtSampleCap]{};
    std::uint32_t vt_cnt[kVtSampleCap]{};
    std::uint8_t vt_distinct = 0;
    bool vt_overflow = false;
    bool final = false;

    void add_vt(std::uint32_t rva) noexcept {
        for (std::uint8_t i = 0; i < vt_distinct; ++i) {
            if (vt_rva[i] == rva) {
                ++vt_cnt[i];
                return;
            }
        }
        if (vt_distinct < kVtSampleCap) {
            vt_rva[vt_distinct] = rva;
            vt_cnt[vt_distinct] = 1u;
            ++vt_distinct;
        } else {
            vt_overflow = true;
        }
    }
};

struct VtTotal {
    bool used = false;
    std::uint32_t vt_rva = 0;
    std::uint64_t cmd_cnt = 0;
    std::uint64_t mono_targets = 0;
    std::uint64_t mono_us = 0;
    std::int64_t mono_max_us = 0;
};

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

struct CommitProbeTracker {
    mutable std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> lock_drops_{0};
    std::uint64_t calls_ = 0;
    std::uint64_t total_us_ = 0;
    std::int64_t max_us_ = 0;
    std::uint64_t non_empty_targets_ = 0;
    std::uint64_t total_cmds_ = 0;
    std::uint32_t max_cmds_in_target_ = 0;
    std::uint64_t invalid_calls_ = 0;
    std::uint64_t vt_overflow_entries_ = 0;
    CommitTargetSample top_[kTopCap]{};
    VtTotal vt_totals_[kVtTotalCap]{};

    void reset() noexcept {
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        lock_drops_.store(0, std::memory_order_relaxed);
        calls_ = 0;
        total_us_ = 0;
        max_us_ = 0;
        non_empty_targets_ = 0;
        total_cmds_ = 0;
        max_cmds_in_target_ = 0;
        invalid_calls_ = 0;
        vt_overflow_entries_ = 0;
        for (auto& t : top_) t = CommitTargetSample{};
        for (auto& v : vt_totals_) v = VtTotal{};
    }

    void record_invalid() noexcept {
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ++invalid_calls_;
    }

    VtTotal* find_or_add_vt_unlocked(std::uint32_t rva) noexcept {
        for (auto& v : vt_totals_) {
            if (v.used && v.vt_rva == rva) return &v;
        }
        for (auto& v : vt_totals_) {
            if (!v.used) {
                v.used = true;
                v.vt_rva = rva;
                return &v;
            }
        }
        return nullptr;
    }

    void record_call_batch(std::int64_t call_us,
                           const CommitTargetSample* items,
                           std::size_t count) noexcept {
        LeafSpinGuard g(lock_);
        if (!g.locked) {
            lock_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ++calls_;
        total_us_ += static_cast<std::uint64_t>(call_us);
        if (call_us > max_us_) max_us_ = call_us;
        if (!items) return;
        for (std::size_t i = 0; i < count; ++i) {
            const CommitTargetSample& s = items[i];
            if (s.cmd_cnt == 0) continue;
            const std::int64_t us = s.us > 0 ? s.us : 0;
            ++non_empty_targets_;
            total_cmds_ += s.cmd_cnt;
            if (s.cmd_cnt > max_cmds_in_target_) max_cmds_in_target_ = s.cmd_cnt;

            if (us > top_[kTopCap - 1].us || top_[kTopCap - 1].cmd_cnt == 0) {
                std::size_t pos = kTopCap - 1;
                while (pos > 0 && (top_[pos - 1].cmd_cnt == 0 || us > top_[pos - 1].us)) {
                    top_[pos] = top_[pos - 1];
                    --pos;
                }
                top_[pos] = s;
                top_[pos].us = us;
            }

            // RVA 0 can represent unrelated external classes. The final call also does cleanup.
            const bool homogeneous = !s.final && s.vt_distinct == 1 && s.vt_rva[0] &&
                                     s.vt_cnt[0] == s.cmd_cnt;
            std::uint32_t accounted = 0;
            for (std::uint8_t k = 0; k < s.vt_distinct; ++k) {
                VtTotal* vt = find_or_add_vt_unlocked(s.vt_rva[k]);
                if (!vt) continue;
                vt->cmd_cnt += s.vt_cnt[k];
                accounted += s.vt_cnt[k];
                if (homogeneous) {
                    ++vt->mono_targets;
                    vt->mono_us += static_cast<std::uint64_t>(us);
                    if (us > vt->mono_max_us) vt->mono_max_us = us;
                }
            }
            vt_overflow_entries_ += s.cmd_cnt - accounted;
        }
    }

    bool has_activity() const noexcept {
        if (lock_drops_.load(std::memory_order_relaxed) > 0) return true;
        LeafSpinGuard g(lock_);
        if (!g.locked) return true;
        return calls_ > 0 || non_empty_targets_ > 0 || invalid_calls_ > 0;
    }

    std::size_t format_summary(char* buf, std::size_t cap) const noexcept {
        if (!buf || cap == 0) return 0;
        buf[0] = '\0';

        const std::uint64_t lock_drops = lock_drops_.load(std::memory_order_relaxed);
        std::uint64_t calls = 0;
        std::uint64_t total_us = 0;
        std::int64_t max_us = 0;
        std::uint64_t non_empty = 0;
        std::uint64_t total_cmds = 0;
        std::uint32_t max_cmds = 0;
        std::uint64_t invalid_calls = 0;
        std::uint64_t vt_ovf = 0;
        CommitTargetSample top_copy[kTopCap]{};
        VtTotal vt_copy[kVtTotalCap]{};

        {
            LeafSpinGuard g(lock_);
            if (!g.locked) {
                constexpr char missing[] = "[updateai_commit_top] unavailable=1\n";
                if (cap < sizeof(missing)) return 0;
                std::memcpy(buf, missing, sizeof(missing));
                return sizeof(missing) - 1;
            }
            calls = calls_;
            total_us = total_us_;
            max_us = max_us_;
            non_empty = non_empty_targets_;
            total_cmds = total_cmds_;
            max_cmds = max_cmds_in_target_;
            invalid_calls = invalid_calls_;
            vt_ovf = vt_overflow_entries_;
            std::memcpy(top_copy, top_, sizeof(top_copy));
            std::memcpy(vt_copy, vt_totals_, sizeof(vt_copy));
        }

        std::size_t pos = 0;
        bool truncated = false;
        auto append = [&](const char* fmt, auto... args) noexcept {
            if (truncated) return;
            const int n = std::snprintf(buf + pos, cap - pos, fmt, args...);
            if (n < 0 || static_cast<std::size_t>(n) >= cap - pos) truncated = true;
            else pos += static_cast<std::size_t>(n);
        };

        append("[updateai_commit_top] calls=%llu total_us=%llu max_us=%lld "
               "non_empty_targets=%llu total_cmds=%llu max_cmds=%u "
               "invalid_calls=%llu vt_overflow_entries=%llu lock_drops=%llu\n",
               static_cast<unsigned long long>(calls),
               static_cast<unsigned long long>(total_us),
               static_cast<long long>(max_us),
               static_cast<unsigned long long>(non_empty),
               static_cast<unsigned long long>(total_cmds),
               max_cmds,
               static_cast<unsigned long long>(invalid_calls),
               static_cast<unsigned long long>(vt_ovf),
               static_cast<unsigned long long>(lock_drops));

        bool any_top = false;
        for (std::size_t i = 0; i < kTopCap; ++i) {
            const CommitTargetSample& s = top_copy[i];
            if (s.cmd_cnt == 0) break;
            if (!any_top) {
                append("top8=");
                any_top = true;
            } else {
                append(" ");
            }
            append("#%zu(a=%d,own=%u,cmds=%u,us=%lld,vt=",
                   i + 1, s.action_id, s.owner_id, s.cmd_cnt, static_cast<long long>(s.us));
            for (std::uint8_t k = 0; k < s.vt_distinct; ++k) {
                if (k > 0) append("|");
                append("0x%x:%u", s.vt_rva[k], s.vt_cnt[k]);
            }
            if (s.vt_overflow) append("|+");
            if (s.final) append(",final=1");
            append(")");
        }
        if (any_top) append("\n");

        std::size_t order[kVtTotalCap]{};
        std::size_t used_n = 0;
        for (std::size_t i = 0; i < kVtTotalCap; ++i) {
            if (vt_copy[i].used) order[used_n++] = i;
        }
        const std::size_t show = used_n < 12 ? used_n : 12;
        for (std::size_t i = 0; i < show; ++i) {
            std::size_t best = i;
            for (std::size_t j = i + 1; j < used_n; ++j) {
                const VtTotal& a = vt_copy[order[j]];
                const VtTotal& b = vt_copy[order[best]];
                if (a.mono_us > b.mono_us || (a.mono_us == b.mono_us && a.cmd_cnt > b.cmd_cnt)) {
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
            append("vt_top=");
            for (std::size_t i = 0; i < show; ++i) {
                const VtTotal& v = vt_copy[order[i]];
                if (i > 0) append(" ");
                append("0x%x(cmds=%llu,mono_t=%llu,mono_us=%llu,mono_max=%lld)",
                       v.vt_rva,
                       static_cast<unsigned long long>(v.cmd_cnt),
                       static_cast<unsigned long long>(v.mono_targets),
                       static_cast<unsigned long long>(v.mono_us),
                       static_cast<long long>(v.mono_max_us));
            }
            append("\n");
        }
        if (truncated) {
            constexpr char missing[] = "[updateai_commit_top] truncated=1\n";
            buf[0] = '\0';
            if (cap < sizeof(missing)) return 0;
            std::memcpy(buf, missing, sizeof(missing));
            return sizeof(missing) - 1;
        }
        return pos;
    }
};

// Explicit profiling only. Publish one complete range or discard the whole sample.
template <typename OrigFn, typename NowUsFn, typename GenFn>
inline void dispatch_commit_range(void* rcx,
                                  void* rdx,
                                  const std::int32_t* r8,
                                  std::uint8_t r9b,
                                  std::uintptr_t image_base,
                                  std::uintptr_t image_size,
                                  CommitProbeTracker& tracker,
                                  CommitTargetSample* flush_buf,
                                  std::size_t flush_cap,
                                  OrigFn orig,
                                  NowUsFn now_us,
                                  GenFn get_gen) {
    if (!rcx || !r8) {
        tracker.record_invalid();
        orig(rcx, rdx, r8, r9b);
        return;
    }
    const std::int32_t start = r8[0];
    const std::int32_t end = r8[1];
    if (start < 0 || end < start) {
        tracker.record_invalid();
        orig(rcx, rdx, r8, r9b);
        return;
    }

    const auto gen_start = get_gen();
    const auto* obj = static_cast<const unsigned char*>(rcx);
    const auto* targets = load_u<const unsigned char* const*>(obj + kOffObjTargets);
    const std::int32_t target_count = load_u<std::int32_t>(obj + kOffObjTargetCount);
    const auto* queues = load_u<const unsigned char*>(obj + kOffObjQueues);
    const std::int32_t queues_count = load_u<std::int32_t>(obj + kOffObjQueuesCount);

    if ((!queues && start != end) || queues_count < end || (targets && target_count < end)) {
        tracker.record_invalid();
        orig(rcx, rdx, r8, r9b);
        return;
    }

    // Exclude probe-side scans, aggregation and lock contention from the measured intervals.
    std::int64_t total_us = 0;
    bool clock_ok = true;
    auto timed = [&](const std::int32_t* range, std::uint8_t flag) {
        const auto t0 = now_us();
        orig(rcx, rdx, range, flag);
        const auto t1 = now_us();
        if (t0 < 0 || t1 < t0) {
            clock_ok = false;
            return std::int64_t{0};
        }
        total_us += t1 - t0;
        return t1 - t0;
    };
    if (start == end) timed(r8, r9b);
    std::size_t buf_n = 0;

    for (std::int32_t i = start; i < end; ++i) {
        if (get_gen() != gen_start) return tracker.record_invalid();
        const auto* cur_queues = load_u<const unsigned char*>(obj + kOffObjQueues);
        const std::int32_t cur_queues_count = load_u<std::int32_t>(obj + kOffObjQueuesCount);
        const auto* cur_targets = load_u<const unsigned char* const*>(obj + kOffObjTargets);
        const auto cur_target_count = load_u<std::int32_t>(obj + kOffObjTargetCount);
        const auto fallback = [&](std::int32_t limit) {
            tracker.record_invalid();
            if (cur_queues && limit >= i) {
                const std::int32_t tail[2] = {i, limit};
                orig(rcx, rdx, tail, r9b);
            }
        };
        if (cur_queues != queues || cur_queues_count < end ||
            cur_targets != targets || (cur_targets && cur_target_count < end)) {
            return fallback(cur_queues_count < end ? cur_queues_count : end);
        }

        CommitTargetSample sample{};
        const auto* q = cur_queues + static_cast<std::size_t>(i) * kQueueStride;
        const auto* cmds = load_u<const void* const*>(q + kOffQueueCmds);
        const std::int32_t cmd_count = load_u<std::int32_t>(q + kOffQueueCmdCount);
        if (cmd_count < 0 || (cmd_count > 0 && (!cmds || !flush_buf || buf_n >= flush_cap)))
            return fallback(end);
        if (cmd_count > 0) {
            sample.cmd_cnt = static_cast<std::uint32_t>(cmd_count);
            for (std::int32_t k = 0; k < cmd_count; ++k) {
                const void* cmd = cmds[k];
                const auto vt = cmd ? load_u<std::uintptr_t>(cmd) : 0;
                sample.add_vt(ptr_to_rva(vt, image_base, image_size));
            }
            if (cur_targets) {
                const unsigned char* target = cur_targets[i];
                if (target) {
                    sample.action_id = load_u<std::int32_t>(target + kOffTargetActionId);
                    const auto* owner = load_u<const unsigned char*>(target + kOffTargetOwner);
                    sample.owner_id = owner ? load_u<std::uint32_t>(owner + kOffOwnerId) : 0u;
                }
            }
        }

        const std::int32_t single[2] = {i, i + 1};
        const std::uint8_t last_flag = (i == end - 1) ? r9b : 0u;
        sample.final = last_flag != 0;
        sample.us = timed(single, last_flag);
        if (sample.cmd_cnt) flush_buf[buf_n++] = sample;
    }

    if (get_gen() != gen_start || !clock_ok) return tracker.record_invalid();
    tracker.record_call_batch(total_us, flush_buf, buf_n);
}

#ifdef V3_PROFILE
bool prepare(unsigned char* base, bool enabled);
bool prepare_phases(unsigned char* base, std::size_t size, std::uint64_t mode);
void time_ai_task(void* logic, const unsigned char* task, void (*orig)(void*, const unsigned char*));
bool has_activity() noexcept;
std::size_t format_summary(char* buf, std::size_t cap) noexcept;
#endif

} // namespace v3::updateai_commit_probe
