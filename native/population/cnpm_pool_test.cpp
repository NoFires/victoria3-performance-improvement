#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <string>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

static int creations = -1;
static HANDLE gate;
static LPTHREAD_START_ROUTINE delayed;
static DWORD WINAPI start_late(void* arg) {
    assert(WaitForSingleObject(gate, 5000) == WAIT_OBJECT_0);
    return delayed(arg);
}

static HANDLE create_helper(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE entry,
                            LPVOID arg, DWORD flags, LPDWORD tid) {
    if (!creations) return nullptr;
    if (creations > 0) --creations;
    if (gate && !delayed) {
        delayed = entry;
        entry = start_late;
    }
    return CreateThread(sa, stack, entry, arg, flags, tid);
}

static thread_local bool caller;
static bool missing_tls;
static thread_local HANDLE signal_on_wait, signal_on_done;

static BOOL test_sleep(PCONDITION_VARIABLE cv, PSRWLOCK lock, DWORD ms, ULONG flags) {
    if (signal_on_wait) {
        assert(SetEvent(signal_on_wait));
        signal_on_wait = nullptr;
    }
    return SleepConditionVariableSRW(cv, lock, ms, flags);
}

static void test_wake_all(PCONDITION_VARIABLE cv) {
    WakeAllConditionVariable(cv);
    if (signal_on_done) {
        assert(SetEvent(signal_on_done));
        signal_on_done = nullptr;
    }
}

inline unsigned char* test_tls_block() noexcept {
    static thread_local unsigned char tls[0x8700];
    if (!caller && missing_tls) return nullptr;
    tls[0x44] = 1;
    return tls;
}

// Six timestamps per two-participant batch make a one-tick gap exceed 1/8.
static BOOL test_counter(LARGE_INTEGER* out) {
    static std::atomic<long long> ticks{};
    out->QuadPart = ++ticks;
    return TRUE;
}

#undef NOMINMAX
#define V3_CNPM_POOL_TEST
#define CreateThread create_helper
#define QueryPerformanceCounter test_counter
#define SleepConditionVariableSRW test_sleep
#define WakeAllConditionVariable test_wake_all
#include "cnpm_fast.cpp"
#undef WakeAllConditionVariable
#undef SleepConditionVariableSRW
#undef QueryPerformanceCounter
#undef CreateThread

#include <cstdio>

MH_STATUS WINAPI MH_CreateHook(void*, void*, void**) { return MH_ERROR_NOT_INITIALIZED; }

namespace {
using namespace v3::cnpm_fast;

struct Pop {
    unsigned char data[0x54];
    std::atomic<bool> visited;
    unsigned support_calls;
};

WorkerPool* active_pool;
unsigned char movement_data[2][0x180]{};
HANDLE offloaded, caller_started;
HANDLE stalled, rescued;
bool stall_caller, hold_until_join;
unsigned long long expected_prefix;
unsigned generation;
std::atomic<unsigned> participants;
constexpr std::int64_t wealth[]{120000, 30000};
std::int64_t strength = 70000;

std::uint8_t WINAPI can_pol(void* p) {
    if (!caller) assert(in_eval);
    static thread_local unsigned seen;
    if (seen != generation) {
        seen = generation;
        ++participants;
        assert(!active_pool->try_acquire());
        auto* tls = test_tls_block();
        assert(tls && load_u<std::uint64_t>(tls + tls_off_prev_ctx) == generation);
        if (offloaded) {
            assert(SetEvent(caller ? caller_started : offloaded));
            assert(WaitForSingleObject(caller ? offloaded : caller_started, 5000) == WAIT_OBJECT_0);
        }
        if (stalled) {
            if (caller == stall_caller) {
                assert(SetEvent(stalled));
                assert(WaitForSingleObject(rescued, 5000) == WAIT_OBJECT_0);
                if (hold_until_join && !caller) assert(pool_stats.early_partials == expected_prefix);
            } else assert(WaitForSingleObject(stalled, 5000) == WAIT_OBJECT_0);
        }
    }
    if (stalled && load_u<std::int32_t>(static_cast<Pop*>(p)->data + 0x50) == (stall_caller ? 5 : 69)) {
        assert(caller != stall_caller);
        if (!hold_until_join) assert(SetEvent(rescued));
        else if (caller) signal_on_wait = rescued;
        else signal_on_done = rescued;
    }
    assert(!static_cast<Pop*>(p)->visited.exchange(true));
    return 1;
}

void check(unsigned mode, unsigned n, unsigned expected = 0, bool heavy = false, unsigned hw = 8) {
    static Pop rows[513]{};
    static unsigned char type[0x41]{};
    void* pops[515]{};
    const bool fragmented = heavy || n == 513;
    Accum6 ref{};
    for (unsigned i = 0; i < n; ++i) {
        pops[i + 1 + (fragmented && i >= 5)] = &rows[i];
        rows[i].support_calls = 0;
        store_u<const unsigned char*>(rows[i].data + 0x10, type);
        store_u<std::int32_t>(rows[i].data + 0x50, i + 1);
        accumulate_pop_exact(ref, true, i + 1, (wealth[0] + wealth[1]) * (i + 1),
                             strength, 100000, heavy ? 200000 : 0, 100000);
    }

    HoistedEvalCtx hc{};
    OtherMovSlot movements[2]{};
    movements[0].movement = movement_data[0];
    movements[1].movement = movement_data[1];
    movements[0].id_190 = 1;
    movements[1].id_190 = 2;
    hc.others = movements;
    hc.other_count = heavy ? 2 : 0;
    hc.support_cap_mul = 100000;
    TlsContext snap{};
    snap.prev_ctx = ++generation;
    store_u(test_tls_block() + tls_off_prev_ctx, snap.prev_ctx);
    participants = 0;
    const unsigned requested = batch_workers(n, stalled ? 2 : hw, hc.other_count);
    assert(active_pool->try_acquire());
    assert(active_pool->ensure_started(requested));
    FilterScratch scratch;
    auto selected = filter_pops_by_flag(
        pops, n + 2, true, false, nullptr,
        [](void* p) { return p ? 1 : 0; }, [](int i) { return i == 1; },
        [](void*) { return nullptr; }, scratch, true);
    assert(selected.pops == pops + 1 && selected.count == n && !scratch.copied.capacity());
    if (fragmented) assert(selected.prefix == 5 && scratch.indices.size() == n - 5);
    else assert(!selected.indices && !scratch.indices.capacity());
    const auto got = active_pool->run(selected, hc, snap, requested);
    active_pool->release();

    for (unsigned i = 0; i < n; ++i) {
        assert(rows[i].visited.exchange(false));
        assert(rows[i].support_calls == 1 + hc.other_count);
    }
    assert(got.d_pop == ref.d_pop && got.d_wealth == ref.d_wealth && got.d_pol == ref.d_pol);
    assert(got.n_pop == ref.n_pop && got.n_wealth == ref.n_wealth && got.n_pol == ref.n_pol);
    if (hold_until_join) assert(got.d_pol == INT64_MIN);
    assert(participants > 0 && participants <= requested);
    if (expected) assert(participants == expected);
    else if (missing_tls) assert(participants == 1);
    else if (mode < 2) assert(participants == (mode == 0 ? 2u : requested));
}

void check_assistance(bool hold = false) {
    // Two queues, four blocks each, four slices of four rows per block.
    // On the second pass, delay rescue to the caller's sleep or the helper's final wake.
    hold_until_join = hold;
    if (hold) strength = INT64_C(1) << 56;
    for (bool block_caller : {false, true}) {
        stall_caller = block_caller;
        stalled = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        rescued = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        assert(stalled && rescued);
        const auto before = pool_stats.assisted.load();
        const auto from_caller = pool_stats.caller_assisted.load();
        const auto splits = pool_stats.split.load();
        const auto early = pool_stats.early_batches.load();
        const auto skipped = pool_stats.join_skips.load();
        expected_prefix = pool_stats.early_partials.load() + (block_caller ? 0 : 16);
        check(3, 128, 2, true);
        if (hold) {
            assert(pool_stats.early_batches == early + !block_caller);
            assert(pool_stats.early_partials == expected_prefix);
            assert(pool_stats.join_skips == skipped + block_caller);
        }
        assert(pool_stats.assisted.load() > before && pool_stats.split.load() == splits + 8);
        assert((pool_stats.caller_assisted.load() > from_caller) == !block_caller);
        CloseHandle(stalled);
        CloseHandle(rescued);
        stalled = rescued = nullptr;
    }
    strength = 70000;
    hold_until_join = false;
}

void check_selection() {
    constexpr auto mask = v3::feature::player;
    const auto select = [](const wchar_t* value, bool record, std::uint64_t mask) {
        SetEnvironmentVariableW(L"V3PERF_SCHEDULE", value);
        init_schedule(mask, record);
        assert(!schedule_tracing() && schedule_mode.load() == 0);
    };
    SetEnvironmentVariableW(L"V3PERF_TASK_TEST", L"4");
    select(L"3", true, mask);
    select(L"3", true, v3::feature::wait);
    SetEnvironmentVariableW(L"V3PERF_TASK_TEST", std::to_wstring(mask).c_str());
    select(L"3", false, mask);
    for (const auto* value : {L"", L"03", L"4", L"-1", L"1 "}) select(value, true, mask);
    char buf[8]{};
    assert(pool_summary(buf, sizeof(buf)) == 0);
}
} // namespace

int main() {
    using namespace v3::cnpm_fast;
    ThreadScratch scratch;
    try {
        EvalGuard guard{&scratch};
        assert(in_eval);
        scratch.filtered_pops.copied.push_back(&scratch);
        scratch.filtered_pops.indices.push_back(1);
        scratch.other_slots.push_back({});
        throw std::bad_alloc{};
    } catch (const std::bad_alloc&) {}
    assert(!in_eval && scratch.filtered_pops.copied.empty() &&
           scratch.filtered_pops.indices.empty() && scratch.other_slots.empty());
    for (unsigned i = 1; i <= 16; ++i) {
        scratch.reserve_movements(i, true);
        assert(scratch.other_slots.capacity() >= i && scratch.other_slots.capacity() * sizeof(OtherMovSlot) <= i * 40);
    }
    auto& indices = scratch.filtered_pops.indices;
    indices.resize(65536);
    auto* large = indices.data();
    scratch.finish();
    indices.resize(65536);
    assert(indices.data() == large);
    scratch.finish();
    indices.push_back(1);
    scratch.finish();
    assert(!indices.capacity());
    check_selection();
    caller = true;
    native_pop_can_pol = can_pol;
    native_pop_size = [](void* p) -> std::int64_t {
        return load_u<std::int32_t>(static_cast<Pop*>(p)->data + 0x50);
    };
    native_pop_wealth = [](void*) { return wealth; };
    native_pop_pol_str = [](void*) -> const std::int64_t* { return &strength; };
    native_calc_support = [](void*, std::int64_t* out, void* p, void* type, std::int32_t id,
                             void**, void* chars, void*) {
        assert(static_cast<Pop*>(p)->support_calls++ == static_cast<unsigned>(id));
        if (id) {
            assert(type == movement_data[id - 1] + 0x178);
            assert(chars == movement_data[id - 1] + 0x148);
        }
        *out = 100000;
        return out;
    };
    for (unsigned mode = 0; mode <= 3; ++mode) {
        SetEnvironmentVariableW(L"V3PERF_SCHEDULE", std::to_wstring(mode).c_str());
        init_schedule(v3::feature::player, true);
        assert(schedule_tracing() && schedule_mode.load() == mode);
        assert(batch_workers(31, 8, 9) == 1 && batch_workers(63, 1, 9) == 1);
        assert(batch_workers(32, 8, 0) == (mode == 3 ? 2u : 1u));
        assert(batch_workers(63, 8, 0) == (mode == 3 ? 2u : 1u));
        assert(batch_workers(96, 8, 0) == 3);
        assert(batch_workers(96, 8, 1) == (mode == 3 ? 6u : 3u));
        assert(batch_workers(513, 16, 20) == (mode == 3 ? 16u : 8u));
        if (mode == 3) {
            assert(batch_workers(4096, 0, 1) == 1);
            for (unsigned budget : {1u, 2u, 3u, 6u, 12u, 24u, 48u, 64u, 96u}) {
                assert(batch_workers(4096, budget, 1) == std::min(budget, pool_capacity));
                assert(batch_workers(96, budget, 0) == std::min(budget, 3u));
            }
            assert(hw_thread_count(1) == 1);
            const unsigned budget = hw_thread_count(512);
            assert(budget >= 1 && budget <= pool_capacity && budget == pool_stats.last_budget.load());
        }
        active_pool = new WorkerPool(); // Helpers live until process exit.
        if (mode == 1) {
            creations = 0;
            assert(active_pool->try_acquire());
            assert(!active_pool->ensure_started(8));
            active_pool->release();
            creations = 1;
            check(mode, 256, 2);
            creations = -1;
        }
        if (mode == 3) {
            gate = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            assert(gate);
            const auto skipped = pool_stats.skipped.load();
            check(mode, 64, 1);
            assert(pool_stats.skipped.load() == skipped + 1);
            assert(!pool_stats.join_skips && !pool_stats.early_batches);
            assert(SetEvent(gate));
        } else check(mode, 64);
        check(mode, 256);
        check(mode, 64);
        if (mode == 3) {
            offloaded = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            caller_started = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            assert(offloaded && caller_started);
            const auto probes = pool_stats.feedback_splits.load();
            const auto split = pool_stats.split.load();
            for (unsigned i = 0; i < 4; ++i) {
                check(mode, 32, 2);
                assert(pool_stats.feedback_splits == probes + (i == 3));
            }
            assert(pool_stats.split == split + 8);
            assert(pool_stats.small_helper_blocks.load() > 0);
            CloseHandle(offloaded);
            CloseHandle(caller_started);
            offloaded = caller_started = nullptr;
            check_assistance();
            const auto assigned = pool_stats.assigned.load();
            check(mode, 513, 0, false, 12);
            check(mode, 513, 0, false, 3);
            check(mode, 513, 0, false, 12);
            assert(pool_stats.assigned.load() == assigned + 12 + 3 + 12);
            check_assistance(true);
        }
        for (unsigned i = 0; i < 64; ++i) {
            missing_tls = mode && i % 4 == 2;
            const auto early = pool_stats.early_batches.load();
            check(mode, i % 2 ? 97u : 513u, 0, (i & 4) != 0);
            if (missing_tls) assert(pool_stats.early_batches == early);
        }
        assert((pool_stats.stolen.load() > 0) == (mode == 3));
        if (mode != 3) assert(!pool_stats.feedback_samples && !pool_stats.feedback_rejected);
    }
    assert(pool_stats.feedback_samples > 0 && pool_stats.feedback_rejected > 0);
    assert(pool_stats.batch_ticks >= pool_stats.tail_ticks);
    char buf[512]{};
    const auto written = pool_summary(buf, sizeof(buf));
    assert(written && written == std::strlen(buf));
    assert(std::strstr(buf, "[diag_cnpm_pool] mode=3 batches=280 "));
    assert(std::strstr(buf, "weighted=36 ") && std::strstr(buf, "caller_assisted="));
    assert(std::strstr(buf, "last_budget=") && !std::strstr(buf, "last_budget=0"));
    assert(std::strstr(buf, "feedback_samples=") && std::strstr(buf, "feedback_splits="));
    assert(std::strstr(buf, "early_partials=") && std::strstr(buf, "join_skips="));
    assert(pool_summary(buf, 4) == 0 && !buf[0]);
    std::puts("PASS CNPM worker growth, weighted nested ranges, two-way assistance, TLS and exact reduction");
}
