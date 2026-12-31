#include "updateai_commit_probe.hpp"
#ifdef V3_PROFILE
#include "updateai_phases.hpp"
#include <thread>
namespace phase = v3::updateai_phases;
#endif

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace cp = v3::updateai_commit_probe;

namespace {

struct FakeCmd {
    std::uintptr_t vptr = 0;
};

struct FakeQueue {
    const void* const* cmds = nullptr;
    std::uint32_t pad8 = 0;
    std::int32_t cmd_count = 0;
    std::uint64_t pad10 = 0;
};
static_assert(sizeof(FakeQueue) == cp::kQueueStride);

struct FakeOwner {
    unsigned char raw[0x60]{};
    void set_id(std::uint32_t id) { std::memcpy(raw + cp::kOffOwnerId, &id, sizeof(id)); }
};

struct FakeTarget {
    unsigned char raw[0x20]{};
    void init(std::int32_t action_id, const FakeOwner* owner) {
        std::memcpy(raw + cp::kOffTargetActionId, &action_id, sizeof(action_id));
        const void* p = owner ? owner->raw : nullptr;
        std::memcpy(raw + cp::kOffTargetOwner, &p, sizeof(p));
    }
};

struct FakeObj {
    alignas(16) unsigned char raw[0x60]{};
    void set_targets(const unsigned char* const* ptrs, std::int32_t cnt) {
        std::memcpy(raw + cp::kOffObjTargets, &ptrs, sizeof(ptrs));
        std::memcpy(raw + cp::kOffObjTargetCount, &cnt, sizeof(cnt));
    }
    void set_queues(const FakeQueue* q, std::int32_t cnt) {
        std::memcpy(raw + cp::kOffObjQueues, &q, sizeof(q));
        std::memcpy(raw + cp::kOffObjQueuesCount, &cnt, sizeof(cnt));
    }
};

struct RecordedCall {
    std::int32_t start = 0;
    std::int32_t end = 0;
    std::uint8_t r9b = 0;
};

struct MockEnv {
    std::int64_t clock_us = 0;
    std::uint64_t gen = 1;
    std::vector<RecordedCall> calls{};
    std::vector<std::int64_t> step_us{};
    std::uint64_t bump_gen_at_call = 999999;

    void reset() {
        clock_us = 0;
        gen = 1;
        calls.clear();
        step_us.clear();
        bump_gen_at_call = 999999;
    }
};

MockEnv g_env{};

std::int64_t mock_now() noexcept { return g_env.clock_us; }
std::uint64_t mock_gen() noexcept { return g_env.gen; }

void mock_orig(void*, void*, const std::int32_t* r8, std::uint8_t r9b) noexcept {
    const std::size_t idx = g_env.calls.size();
    g_env.calls.push_back(RecordedCall{r8 ? r8[0] : -1, r8 ? r8[1] : -1, r9b});
    if (idx < g_env.step_us.size()) g_env.clock_us += g_env.step_us[idx];
    if (idx == g_env.bump_gen_at_call) ++g_env.gen;
}

#ifdef V3_PROFILE
void test_original_phases() {
    constexpr auto mode = 16140901068790824960ULL;
    constexpr auto full = v3::feature::player | v3::feature::mp_resync_guard | v3::feature::mp_join_fast;
    static_assert(phase::selected(mode, 32, false));
    static_assert(phase::selected(mode, 96, false));
    static_assert(!phase::selected(mode | 4, 32, false));
    static_assert(!phase::selected(mode | v3::feature::supply_astar_fast, 96, false));
    static_assert(!phase::selected(full, 96, false));
    static_assert(!phase::selected(mode, 32, true));
    static_assert(!phase::selected(mode, 0, false) && !phase::selected(mode, 64, false));
    static_assert(!phase::selected(mode ^ (1ULL << 62), 32, false));

    g_env.reset();
    g_env.clock_us = 100;
    g_env.step_us = {4};
    phase::Tracker tr{};
    const std::int32_t range[]{3, 7};
    const auto worker = [&] {
        tr.time(phase::worker, [] {
            assert(phase::local.actions);
            phase::local.actions->add(39, mock_now(), mock_now() + 3);
            g_env.clock_us += 3;
        }, mock_now);
        tr.time(phase::join, [] { ++g_env.clock_us; }, mock_now);
        tr.time(phase::wait, [] { ++g_env.clock_us; }, mock_now);
    };
    tr.task([&] {
        tr.time(phase::prep, [] { g_env.clock_us += 2; }, mock_now);
        tr.time(phase::join, [&] {
            std::thread(worker).join();
            tr.time(phase::wait, [] { g_env.clock_us += 2; }, mock_now);
        }, mock_now);
        tr.time(phase::commit, [&] {
            tr.time(phase::commit, [&] { mock_orig(nullptr, nullptr, range, 0xa5); }, mock_now);
        }, mock_now);
    }, mock_now, [] { return phase::Stamp{60258012, 1, 1}; });
    assert(g_env.calls.size() == 1 && g_env.calls[0].start == 3 && g_env.calls[0].end == 7 &&
           g_env.calls[0].r9b == 0xa5);
    const auto& row = tr.done.slow[0];
    assert(tr.done.samples == 1 && !tr.lost && row.wall == 13 && row.stamp.hour == 60258012);
    for (const auto& s : row.stages) assert(s.calls == 1);
    assert(row.stages[phase::prep].sum == 2 && row.stages[phase::worker].sum == 3);
    assert(row.stages[phase::join].sum == 7 && row.stages[phase::wait].sum == 2);
    assert(row.stages[phase::commit].sum == 4 && row.actions.calls == 1 &&
           row.actions.peak == 3 && row.actions.kind == 39);
    char buf[768]{};
    assert(tr.format(buf, sizeof(buf), 1000) > 0);
    assert(std::strstr(buf, "[updateai_phases] ready=1 n=1 lost=0\nai_peak=1 h=60258006 role=1 gen=1 wall_ms=13.000"));
    assert(std::strstr(buf, "action_id=39 commit_n=1 commit_ms=4.000 join_n=1 join_ms=7.000 wait_n=1 wait_ms=2.000"));
    assert(tr.format(buf, 48, 1000) == std::strlen("[updateai_phases] ready=1 n=1 lost=0\n"));
    assert(!std::strstr(buf, "ai_peak"));
    assert(!tr.format(buf, 1, 1000) && !buf[0]);
    assert(!tr.format(nullptr, sizeof(buf), 1000) && !tr.format(buf, sizeof(buf), 0));
}

void test_invalid_phases_and_top_four() {
    phase::Tracker tr{};
    phase::Stamp stamp{60258012, 0, 1};
    const auto read = [&] { return stamp; };
    g_env.clock_us = 100;
    tr.task([] { ++g_env.clock_us; }, mock_now, read);
    assert(mock_now() == 101 && !tr.done.samples && !tr.lost);
    stamp.role = 1;
    tr.task([&] { stamp.role = 2; }, mock_now, read);
    tr.task([&] { ++stamp.generation; }, mock_now, read);
    tr.task([&] {
        tr.time(phase::prep, [] { --g_env.clock_us; }, mock_now);
        ++g_env.clock_us;
    }, mock_now, read);
    try {
        tr.task([&] { tr.time(phase::worker, [] { throw 17; }, mock_now); }, mock_now, read);
        assert(false);
    } catch (int code) { assert(code == 17); }
    assert(!tr.active && !phase::local.owner && !phase::local.busy && !phase::local.actions);
    assert(tr.lost == 4 && !tr.done.samples);
    for (int duration : {2, 5, 1, 3, 4}) {
        tr.task([&] { g_env.clock_us += duration; }, mock_now, read);
        stamp.hour += 6;
    }
    assert(tr.done.samples == 5 && tr.lost == 4);
    for (int i = 0; i < 4; ++i) assert(tr.done.slow[i].wall == 5 - i);
    assert(tr.done.slow[0].stamp.hour == 60258018 && tr.done.slow[3].stamp.hour == 60258012);
}

void test_late_worker_is_not_added_to_next_task() {
    phase::Tracker tr{};
    const auto stamp = [] { return phase::Stamp{60258012, 2, 1}; };
    const auto clock = [] { return 100LL; };
    std::atomic<bool> started{}, finish{};
    std::thread worker;
    tr.task([&] {
        worker = std::thread([&] {
            tr.time(phase::worker, [&] {
                phase::local.actions->add(9, 100, 100);
                assert(phase::local.actions->kind == 9);
                started.store(true);
                while (!finish.load()) std::this_thread::yield();
            }, clock);
        });
        while (!started.load()) std::this_thread::yield();
    }, clock, stamp);
    tr.task([&] { finish.store(true); worker.join(); }, clock, stamp);
    assert(tr.lost == 1 && tr.done.samples == 2);
    for (const auto& row : tr.done.slow) assert(!row.actions.calls && !row.stages[phase::worker].calls);
}
#endif

void test_ascending_split_and_last_flag() {
    g_env.reset();
    constexpr std::uintptr_t kBase = 0x140000000ULL;
    constexpr std::uintptr_t kSize = 0x06000000ULL;

    FakeOwner own1, own2;
    own1.set_id(10);
    own2.set_id(20);
    FakeTarget t0, t1, t2;
    t0.init(39, &own1);
    t1.init(19, &own2);
    t2.init(20, &own1);
    const unsigned char* target_ptrs[3] = {t0.raw, t1.raw, t2.raw};

    FakeCmd c_a{kBase + 0x111100ULL};
    FakeCmd c_b{kBase + 0x222200ULL};
    FakeCmd c_ext{0x7ff900000000ULL}; // outside image -> rva 0
    const void* q0_cmds[1] = {&c_a};                     // homogeneous 1 cmd (0x111100)
    const void* q1_cmds[5] = {&c_a, &c_a, &c_a, &c_a, &c_a}; // homogeneous 5 cmds (0x111100)
    const void* q2_cmds[2] = {&c_b, &c_ext};             // mixed -> must NOT add mono_us!
    FakeQueue queues[3] = {
        {q0_cmds, 0, 1, 0},
        {q1_cmds, 0, 5, 0},
        {q2_cmds, 0, 2, 0},
    };

    FakeObj obj;
    obj.set_targets(target_ptrs, 3);
    obj.set_queues(queues, 3);

    g_env.step_us = {500, 12000, 3000};
    static cp::CommitProbeTracker tr{};
    static cp::CommitTargetSample buf[cp::kFlushChunkCap]{};
    tr.reset();

    const std::int32_t range[2] = {0, 3};
    cp::dispatch_commit_range(obj.raw, nullptr, range, 1u, kBase, kSize,
                              tr, buf, cp::kFlushChunkCap, &mock_orig, &mock_now, &mock_gen);

    // Exact ascending order and r9b==1 ONLY on final element!
    assert(g_env.calls.size() == 3u);
    assert(g_env.calls[0].start == 0 && g_env.calls[0].end == 1 && g_env.calls[0].r9b == 0u);
    assert(g_env.calls[1].start == 1 && g_env.calls[1].end == 2 && g_env.calls[1].r9b == 0u);
    assert(g_env.calls[2].start == 2 && g_env.calls[2].end == 3 && g_env.calls[2].r9b == 1u);

    assert(tr.calls_ == 1u && tr.total_us_ == 15500u && tr.max_us_ == 15500);
    assert(tr.non_empty_targets_ == 3u && tr.total_cmds_ == 8u && tr.max_cmds_in_target_ == 5u);
    assert(tr.invalid_calls_ == 0u);
    // Top-8 sorted descending: 12000 (a=19), 3000 (a=20), 500 (a=39)
    assert(tr.top_[0].action_id == 19 && tr.top_[0].us == 12000 && tr.top_[0].cmd_cnt == 5u);
    assert(tr.top_[1].action_id == 20 && tr.top_[1].us == 3000 && tr.top_[1].cmd_cnt == 2u);
    assert(tr.top_[2].action_id == 39 && tr.top_[2].us == 500 && tr.top_[2].cmd_cnt == 1u);

    // Verify homogeneous mono_us for 0x111100 (500 + 12000 = 12500, mono_t=2, cmds=6)
    // and mixed target 2 did NOT add mono_us to 0x222200 or 0x0.
    bool saw_a = false, saw_b = false, saw_ext = false;
    for (const auto& v : tr.vt_totals_) {
        if (!v.used) continue;
        if (v.vt_rva == 0x111100u) {
            saw_a = true;
            assert(v.cmd_cnt == 6u && v.mono_targets == 2u && v.mono_us == 12500u && v.mono_max_us == 12000);
        } else if (v.vt_rva == 0x222200u) {
            saw_b = true;
            assert(v.cmd_cnt == 1u && v.mono_targets == 0u && v.mono_us == 0u);
        } else if (v.vt_rva == 0u) {
            saw_ext = true;
            assert(v.cmd_cnt == 1u && v.mono_targets == 0u && v.mono_us == 0u);
        }
    }
    assert(saw_a && saw_b && saw_ext);

    char out[2048]{};
    const std::size_t n = tr.format_summary(out, sizeof(out));
    assert(n > 0 && n < sizeof(out) && out[n] == '\0');
    assert(std::strstr(out, "[updateai_commit_top]") != nullptr);
    assert(std::strstr(out, "0x111100(cmds=6,mono_t=2,mono_us=12500,mono_max=12000)") != nullptr);
    assert(std::strstr(out, "#1(a=19,own=20,cmds=5,us=12000,vt=0x111100:5)") != nullptr);
    assert(std::strstr(out, "0x222200:1|0x0:1") != nullptr);
}

void test_empty_passthrough_and_generation_change() {
    // 1. start == end preserves r9b verbatim in one passthrough call.
    g_env.reset();
    static cp::CommitProbeTracker tr{};
    static cp::CommitTargetSample buf[cp::kFlushChunkCap]{};
    tr.reset();

    FakeObj empty_obj;
    empty_obj.set_targets(nullptr, 0);
    empty_obj.set_queues(nullptr, 0);
    const std::int32_t empty_r[2] = {0, 0};
    cp::dispatch_commit_range(empty_obj.raw, nullptr, empty_r, 1u, 0x140000000ULL, 0x6000000ULL,
                              tr, buf, cp::kFlushChunkCap, &mock_orig, &mock_now, &mock_gen);
    assert(g_env.calls.size() == 1u);
    assert(g_env.calls[0].start == 0 && g_env.calls[0].end == 0 && g_env.calls[0].r9b == 1u);
    assert(tr.invalid_calls_ == 0u && tr.calls_ == 1u);

    // 2. A generation change invalidates the old object, even on the last element.
    g_env.reset();
    g_env.bump_gen_at_call = 0; // bump inside orig({0,1}, 0)
    FakeQueue qs[4]{};
    FakeObj obj;
    obj.set_targets(nullptr, 0);
    obj.set_queues(qs, 4);
    const std::int32_t r4[2] = {0, 4};
    cp::dispatch_commit_range(obj.raw, nullptr, r4, 1u, 0x140000000ULL, 0x6000000ULL,
                              tr, buf, cp::kFlushChunkCap, &mock_orig, &mock_now, &mock_gen);
    assert(g_env.calls.size() == 1u);
    assert(g_env.calls[0].start == 0 && g_env.calls[0].end == 1 && g_env.calls[0].r9b == 0u);
    assert(tr.invalid_calls_ == 1u && tr.calls_ == 1u);

    g_env.reset();
    g_env.bump_gen_at_call = 3;
    FakeCmd cmd{0x140010000ULL};
    const void* one[] = {&cmd};
    qs[0] = {one, 0, 1, 0};
    cp::dispatch_commit_range(obj.raw, nullptr, r4, 1u, 0x140000000ULL, 0x6000000ULL,
                              tr, buf, 1, &mock_orig, &mock_now, &mock_gen);
    assert(g_env.calls.size() == 4u);
    assert(tr.invalid_calls_ == 2u && tr.calls_ == 1u && tr.total_cmds_ == 0u);
}

void test_queue_shrink_and_exception() {
    g_env.reset();
    FakeQueue qs[4]{};
    FakeObj obj;
    obj.set_queues(qs, 4);
    cp::CommitProbeTracker tr{};
    cp::CommitTargetSample buf[4]{};
    const std::int32_t range[] = {0, 4};
    auto shrink = [&](void* c, void* d, const std::int32_t* r, std::uint8_t flag) {
        mock_orig(c, d, r, flag);
        obj.set_queues(qs, 2);
    };
    cp::dispatch_commit_range(obj.raw, nullptr, range, 1u, 0, 0, tr, buf, 4,
                              shrink, &mock_now, &mock_gen);
    assert(g_env.calls.size() == 2 && g_env.calls[1].start == 1 && g_env.calls[1].end == 2);
    assert(g_env.calls[1].r9b == 1 && tr.invalid_calls_ == 1 && tr.calls_ == 0);

    auto fail = [](void*, void*, const std::int32_t*, std::uint8_t) { throw 17; };
    for (int count : {4, 2}) {
        obj.set_queues(qs, count);
        try {
            cp::dispatch_commit_range(obj.raw, nullptr, range, 1u, 0, 0, tr, buf, 4,
                                      fail, &mock_now, &mock_gen);
            assert(false);
        } catch (int code) {
            assert(code == 17);
        }
    }
}

void test_clock_and_staging_bounds() {
    g_env.reset();
    FakeCmd cmd{0x140010000ULL};
    const void* one[] = {&cmd};
    FakeQueue qs[3] = {{one, 0, 1, 0}, {}, {one, 0, 1, 0}};
    FakeObj obj;
    obj.set_queues(qs, 3);
    cp::CommitProbeTracker tr{};
    cp::CommitTargetSample buf[2]{};
    const std::int32_t range[] = {0, 3};
    const auto probe = [&](std::size_t cap) {
        cp::dispatch_commit_range(obj.raw, nullptr, range, 1u, 0x140000000ULL, 0x6000000ULL,
                                  tr, buf, cap, &mock_orig, &mock_now,
                                  [] { g_env.clock_us += 100; return mock_gen(); });
    };
    g_env.step_us = {2, 3, 5};
    probe(2);
    assert(tr.total_us_ == 10 && tr.calls_ == 1 && tr.total_cmds_ == 2);
    assert(tr.vt_totals_[0].mono_us == 2 && tr.top_[0].final);
    g_env.reset();
    g_env.step_us = {2, -1, 5};
    probe(2);
    assert(g_env.calls.size() == 3 && tr.invalid_calls_ == 1 && tr.calls_ == 1);
    g_env.reset();
    probe(1);
    assert(g_env.calls.size() == 3 && g_env.calls.back().r9b == 1);
    assert(tr.invalid_calls_ == 2 && tr.total_us_ == 10 && tr.total_cmds_ == 2);
}

void test_invalid_fallback_lock_drops_and_bounds() {
    g_env.reset();
    static cp::CommitProbeTracker tr{};
    static cp::CommitTargetSample buf[cp::kFlushChunkCap]{};
    tr.reset();

    // Null rcx -> direct fallback + invalid_calls++
    const std::int32_t r[2] = {0, 2};
    cp::dispatch_commit_range(nullptr, nullptr, r, 1u, 0x140000000ULL, 0x6000000ULL,
                              tr, buf, cp::kFlushChunkCap, &mock_orig, &mock_now, &mock_gen);
    assert(g_env.calls.size() == 1u && g_env.calls[0].r9b == 1u && tr.invalid_calls_ == 1u);

    // Inverted range end < start -> direct fallback + invalid_calls++
    g_env.calls.clear();
    const std::int32_t bad_r[2] = {3, 1};
    FakeObj obj;
    cp::dispatch_commit_range(obj.raw, nullptr, bad_r, 1u, 0x140000000ULL, 0x6000000ULL,
                              tr, buf, cp::kFlushChunkCap, &mock_orig, &mock_now, &mock_gen);
    assert(g_env.calls.size() == 1u && tr.invalid_calls_ == 2u);

    // Contended leaf spinlock -> lock_drops increments instead of silent loss.
    assert(!tr.lock_.test_and_set(std::memory_order_acquire));
    tr.record_invalid();
    char status[64]{};
    assert(tr.format_summary(status, sizeof(status)) > 0);
    assert(std::strcmp(status, "[updateai_commit_top] unavailable=1\n") == 0);
    tr.lock_.clear(std::memory_order_release);
    assert(tr.lock_drops_.load(std::memory_order_relaxed) == 1u);

    // Formatting bounds: nullptr, cap=0, cap=1, cap=32, full.
    char tiny[32]{};
    assert(tr.format_summary(nullptr, 32) == 0u);
    assert(tr.format_summary(tiny, 0) == 0u);
    assert(tr.format_summary(tiny, 1) == 0u && tiny[0] == '\0');
    const std::size_t n32 = tr.format_summary(tiny, sizeof(tiny));
    assert(n32 == 0 && tiny[0] == '\0');
    assert(tr.format_summary(status, sizeof(status)) > 0);
    assert(std::strcmp(status, "[updateai_commit_top] truncated=1\n") == 0);
    char full[1024]{};
    const std::size_t nf = tr.format_summary(full, sizeof(full));
    assert(nf > 0 && nf < sizeof(full) && full[nf] == '\0');
    assert(std::strstr(full, "invalid_calls=2") != nullptr);
    assert(std::strstr(full, "lock_drops=1") != nullptr);
}

void test_top8_and_vt_overflow() {
    static cp::CommitProbeTracker tr{};
    tr.reset();
    cp::CommitTargetSample items[12]{};
    for (int i = 0; i < 12; ++i) {
        items[i].action_id = i;
        items[i].owner_id = static_cast<std::uint32_t>(i + 1);
        items[i].cmd_cnt = 1u;
        items[i].us = static_cast<std::int64_t>(i + 1) * 100;
        items[i].add_vt(static_cast<std::uint32_t>(0x10000u + i * 0x10u));
    }
    tr.record_call_batch(5000, items, 12);
    assert(tr.top_[0].action_id == 11 && tr.top_[0].us == 1200);
    assert(tr.top_[7].action_id == 4 && tr.top_[7].us == 500);

    // Distinct vt_rva overflow inside a single target sets vt_overflow=true (not homogeneous!).
    cp::CommitTargetSample mixed{};
    mixed.action_id = 39;
    mixed.cmd_cnt = 6u;
    mixed.us = 9999;
    for (std::uint32_t k = 0; k < 6u; ++k) mixed.add_vt(0x200000u + k * 8u);
    assert(mixed.vt_distinct == cp::kVtSampleCap && mixed.vt_overflow);
    tr.record_call_batch(mixed.us, &mixed, 1);
    assert(tr.calls_ == 2u);
    assert(tr.vt_overflow_entries_ == 2);

    cp::CommitTargetSample unknown{};
    unknown.cmd_cnt = 2;
    unknown.add_vt(0);
    unknown.add_vt(0);
    tr.record_call_batch(10, &unknown, 1);
    assert(tr.vt_totals_[16].used && tr.vt_totals_[16].vt_rva == 0);
    assert(tr.vt_totals_[16].cmd_cnt == 2 && tr.vt_totals_[16].mono_targets == 0);

    tr.reset();
    for (std::size_t i = 0; i <= cp::kVtTotalCap; ++i) {
        cp::CommitTargetSample pair{};
        pair.cmd_cnt = 2;
        pair.add_vt(i + 1);
        pair.add_vt(i + 1);
        tr.record_call_batch(1, &pair, 1);
    }
    assert(tr.vt_overflow_entries_ == 2);
}

} // namespace

int main() {
#ifdef V3_PROFILE
    test_original_phases();
    test_invalid_phases_and_top_four();
    test_late_worker_is_not_added_to_next_task();
#endif
    test_ascending_split_and_last_flag();
    test_empty_passthrough_and_generation_change();
    test_queue_shrink_and_exception();
    test_clock_and_staging_bounds();
    test_invalid_fallback_lock_drops_and_bounds();
    test_top8_and_vt_overflow();
    std::printf("updateai_commit_probe_test: ok\n");
    return 0;
}
