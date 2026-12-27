#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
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

inline unsigned char* test_tls_block() noexcept {
    static thread_local unsigned char tls[0x8700];
    if (!caller && missing_tls) return nullptr;
    tls[0x44] = 1;
    return tls;
}

#undef NOMINMAX
#define V3_CNPM_POOL_TEST
#define CreateThread create_helper
#include "cnpm_fast.cpp"
#undef CreateThread

#include <cstdio>

MH_STATUS WINAPI MH_CreateHook(void*, void*, void**) { return MH_ERROR_NOT_INITIALIZED; }

namespace {
using namespace v3::cnpm_fast;

struct Pop {
    unsigned char data[0x54];
    std::atomic<bool> visited;
};

WorkerPool* active_pool;
HANDLE offloaded;
unsigned generation;
std::atomic<unsigned> participants;
constexpr std::int64_t wealth[]{120000, 30000}, strength = 70000;

std::uint8_t WINAPI can_pol(void* p) {
    static thread_local unsigned seen;
    if (seen != generation) {
        seen = generation;
        ++participants;
        assert(!active_pool->try_acquire());
        auto* tls = test_tls_block();
        assert(tls && load_u<std::uint64_t>(tls + tls_off_prev_ctx) == generation);
        if (offloaded) {
            if (caller) assert(WaitForSingleObject(offloaded, 5000) == WAIT_OBJECT_0);
            else assert(SetEvent(offloaded));
        }
    }
    assert(!static_cast<Pop*>(p)->visited.exchange(true));
    return 1;
}

void check(unsigned mode, unsigned n, unsigned expected = 0) {
    static Pop rows[513]{};
    static unsigned char type[0x41]{};
    void* pops[513];
    Accum6 ref{};
    for (unsigned i = 0; i < n; ++i) {
        pops[i] = &rows[i];
        store_u<const unsigned char*>(rows[i].data + 0x10, type);
        store_u<std::int32_t>(rows[i].data + 0x50, i + 1);
        accumulate_pop_exact(ref, true, i + 1, (wealth[0] + wealth[1]) * (i + 1),
                             strength, 100000, 0, 100000);
    }

    HoistedEvalCtx hc{};
    hc.support_cap_mul = 100000;
    TlsContext snap{};
    snap.prev_ctx = ++generation;
    store_u(test_tls_block() + tls_off_prev_ctx, snap.prev_ctx);
    participants = 0;
    const unsigned requested = batch_workers(n, 8);
    assert(active_pool->try_acquire());
    assert(active_pool->ensure_started(requested));
    const auto got = active_pool->run(pops, n, hc, snap, requested);
    active_pool->release();

    for (unsigned i = 0; i < n; ++i) assert(rows[i].visited.exchange(false));
    assert(got.d_pop == ref.d_pop && got.d_wealth == ref.d_wealth && got.d_pol == ref.d_pol);
    assert(got.n_pop == ref.n_pop && got.n_wealth == ref.n_wealth && got.n_pol == ref.n_pol);
    assert(participants > 0 && participants <= requested);
    if (expected) assert(participants == expected);
    else if (missing_tls) assert(participants == 1);
    else if (mode < 2) assert(participants == (mode == 0 ? 2u : requested));
}

void check_selection() {
    constexpr auto mask = v3::feature::player;
    const auto select = [](const wchar_t* value, bool record, std::uint64_t mask) {
        SetEnvironmentVariableW(L"V3PERF_SCHEDULE", value);
        init_schedule(mask, record);
        assert(!trace_pool.load() && schedule_mode.load() == 0);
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
    check_selection();
    caller = true;
    native_pop_can_pol = can_pol;
    native_pop_size = [](void* p) -> std::int64_t {
        return load_u<std::int32_t>(static_cast<Pop*>(p)->data + 0x50);
    };
    native_pop_wealth = [](void*) { return wealth; };
    native_pop_pol_str = [](void*) { return &strength; };
    native_calc_support = [](void*, std::int64_t* out, void*, void*, std::int32_t, void**, void*, void*) {
        *out = 100000;
        return out;
    };
    for (unsigned mode = 0; mode <= 3; ++mode) {
        SetEnvironmentVariableW(L"V3PERF_SCHEDULE", std::to_wstring(mode).c_str());
        init_schedule(v3::feature::player, true);
        assert(trace_pool.load() && schedule_mode.load() == mode);
        assert(batch_workers(31, 8) == 1 && batch_workers(63, 1) == 1);
        assert(batch_workers(32, 8) == (mode == 3 ? 2u : 1u));
        assert(batch_workers(63, 8) == (mode == 3 ? 2u : 1u));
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
            assert(SetEvent(gate));
        } else check(mode, 64);
        check(mode, 256);
        check(mode, 64);
        if (mode == 3) {
            offloaded = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            assert(offloaded);
            check(mode, 32);
            assert(pool_stats.small_helper_blocks.load() > 0);
            CloseHandle(offloaded);
            offloaded = nullptr;
        }
        for (unsigned i = 0; i < 64; ++i) {
            missing_tls = mode && i % 4 == 2;
            check(mode, i % 2 ? 97u : 513u);
        }
        assert((pool_stats.stolen.load() > 0) == (mode == 3));
    }
    char buf[512]{};
    const auto written = pool_summary(buf, sizeof(buf));
    assert(written && written == std::strlen(buf));
    assert(std::strstr(buf, "[diag_cnpm_pool] mode=3 batches=270 "));
    assert(pool_summary(buf, 4) == 0 && !buf[0]);
    std::puts("PASS CNPM worker growth, generation changes, TLS fallback and exact reduction");
}
