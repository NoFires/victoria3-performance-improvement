#include "low_mem_gfx.hpp"
#include "modifier_pool.hpp"
#include "segment_reuse.hpp"
#include "mesh_share.hpp"
#include <array>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>

namespace lm = v3::low_mem_gfx;

namespace {
using namespace v3::mesh_share;

struct FakeBuffer final : IUnknown {
    ULONG refs = 0;
    ULONG WINAPI AddRef() override { return ++refs; }
    ULONG WINAPI Release() override { assert(refs); return --refs; }
    HRESULT WINAPI QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
};
std::array<FakeBuffer, 16> objects;
unsigned created;
bool fail_create;

Byte WINAPI create_buffer(IUnknown** p, const Desc*, unsigned, const Byte*, unsigned) {
    if (fail_create) return 0;
    assert(created < objects.size());
    *p = &objects[created++];
    (*p)->AddRef();
    return 1;
}

void test_mesh_share() {
    MEMORYSTATUSEX mem{};
    assert(!budget(mem));
    mem.ullAvailPhys = 4ULL << 30;
    mem.ullAvailPageFile = 1ULL << 30;
    assert(!budget(mem));
    mem.ullAvailPageFile = 4ULL << 30;
    assert(budget(mem) == 24u << 20);
    mem.ullAvailPhys = 2ULL << 30;
    assert(budget(mem) == 16u << 20);

    constexpr unsigned n = 70000;
    Desc d{n, 0, {}, 4, 0, 0};
    std::array<Byte, n> a{}, b{};
    b[11] = 1;
    assert(fingerprint(a.data(), n, 1) == fingerprint(b.data(), n, 1));
    assert(eligible(d, 1, a.data(), n));
    assert(!eligible(d, 2, a.data(), n));
    assert(!eligible(d, 1, nullptr, n));
    assert(!eligible(d, 1, a.data(), n - 1));
    d.usage = 1;
    assert(!eligible(d, 1, a.data(), n));
    d.usage = 0;
    d.stride = 4;
    assert(!eligible(d, 1, a.data(), n));
    d.stride = 0;
    d.dynamic = 1;
    assert(!eligible(d, 1, a.data(), n));
    d.dynamic = 0;

    int device = 0, other = 0;
    assert(!start(&device, 0));
    state = start(&device, n);
    assert(state);
    done = false;
    original = create_buffer;
    auto request = [&](void* dev, const Byte* data) {
        IUnknown* p = nullptr;
        assert(bool(try_share(dev, &p, &d, 1, data, n)) != fail_create);
        if (p) p->Release();
        return p;
    };
    assert(request(&device, a.data()) == &objects[0] && !state->used);
    fail_create = true;
    assert(!request(&device, a.data()) && !state->used);
    fail_create = false;
    assert(request(&device, a.data()) == &objects[1] && state->used == n);
    assert(request(&device, a.data()) == &objects[1] && objects[1].refs == 1);
    assert(request(&device, b.data()) == &objects[2]);
    assert(request(&other, a.data()) == &objects[3]);
    AcquireSRWLockExclusive(&lock);
    assert(request(&device, a.data()) == &objects[4]);
    ReleaseSRWLockExclusive(&lock);
    a[0] = 3;
    assert(request(&device, a.data()) == &objects[5]);
    assert(request(&device, a.data()) == &objects[6]);
    assert(request(&device, a.data()) == &objects[7] && state->used == n);
    idle(last.load() + 1499);
    assert(state);
    idle(last.load() + 1500);
    assert(!state && done);
    v3::mesh_share::close();
    for (auto& o : objects) assert(!o.refs);
    assert(request(&device, a.data()) == &objects[8] && !state);
}

struct BlockingBuffer final : IUnknown {
    HANDLE entered = nullptr;
    HANDLE proceed = nullptr;
    std::atomic<ULONG> refs{1};
    std::atomic<unsigned> release_calls{0};
    std::atomic<unsigned> release_finished{0};
    ULONG WINAPI AddRef() override { return refs.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG WINAPI Release() override {
        release_calls.fetch_add(1, std::memory_order_relaxed);
        if (entered) SetEvent(entered);
        if (proceed) WaitForSingleObject(proceed, 5000);
        release_finished.fetch_add(1, std::memory_order_release);
        return refs.fetch_sub(1, std::memory_order_acq_rel) - 1;
    }
    HRESULT WINAPI QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
};

DWORD WINAPI close_thread_proc(LPVOID) {
    v3::mesh_share::close();
    return 0;
}

void test_mesh_share_close_waits() {
    BlockingBuffer buf;
    buf.entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    buf.proceed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    assert(buf.entered && buf.proceed);

    int device = 0;
    state = start(&device, 65536);
    assert(state);
    state->slots[0] = {1, 4096, 1, nullptr, &buf};
    done.store(false, std::memory_order_release);

    HANDLE t1 = CreateThread(nullptr, 0, close_thread_proc, nullptr, 0, nullptr);
    assert(t1);
    assert(WaitForSingleObject(buf.entered, 5000) == WAIT_OBJECT_0);

    HANDLE t2 = CreateThread(nullptr, 0, close_thread_proc, nullptr, 0, nullptr);
    assert(t2);
    // Second caller must wait until the first caller finishes Release().
    assert(WaitForSingleObject(t2, 50) == WAIT_TIMEOUT);
    assert(buf.release_finished.load(std::memory_order_acquire) == 0);

    assert(SetEvent(buf.proceed));
    assert(WaitForSingleObject(t1, 5000) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(t2, 5000) == WAIT_OBJECT_0);
    CloseHandle(t1);
    CloseHandle(t2);
    CloseHandle(buf.entered);
    CloseHandle(buf.proceed);

    assert(buf.release_calls.load(std::memory_order_acquire) == 1);
    assert(buf.release_finished.load(std::memory_order_acquire) == 1);
    assert(buf.refs.load(std::memory_order_acquire) == 0);
    assert(!state && done.load(std::memory_order_acquire));
}
} // namespace

static void test_modifier_pool() {
    alignas(std::uintptr_t) unsigned char pool[0x68]{};
    unsigned char role = 0;
    const auto put = [&](int off, unsigned value) { std::memcpy(pool + off, &value, sizeof(value)); };
    const auto expand = [&] { return v3::modifier_pool::expand_if_empty(pool, 123, &role); };
    put(8, 4096);
    assert(!expand());  // Wrong vtable.
    put(0, 123);
    assert(!expand());  // TLS thresholds not initialized.
    put(0x58, 2048);
    put(0x5c, 1024);
    for (role = 1; role <= 2; ++role) assert(!expand());
    role = 0;
    for (int off : {0x18, 0x20, 0x24, 0x30, 0x38}) {
        put(off, 1);
        assert(!expand() && pool[off] == 1);
        put(off, 0);
    }
    put(8, 4095);
    assert(!expand() && pool[0x38] == 0);
    put(8, 4096);
    assert(expand() && !expand());
    unsigned count = 0;
    std::memcpy(&count, pool + 8, sizeof(count));
    assert(count == 4587 && pool[0x38] == 0);
}

static void test_mode_and_threshold() {
    assert(lm::parse_low_mem_mode(nullptr) == lm::LowMemMode::auto_detect);
    assert(lm::parse_low_mem_mode("") == lm::LowMemMode::auto_detect);
    assert(lm::parse_low_mem_mode("auto") == lm::LowMemMode::auto_detect);
    assert(lm::parse_low_mem_mode("AUTO") == lm::LowMemMode::auto_detect);
    assert(lm::parse_low_mem_mode("1") == lm::LowMemMode::force_on);
    assert(lm::parse_low_mem_mode("on") == lm::LowMemMode::force_on);
    assert(lm::parse_low_mem_mode("TRUE") == lm::LowMemMode::force_on);
    assert(lm::parse_low_mem_mode("0") == lm::LowMemMode::force_off);
    assert(lm::parse_low_mem_mode("off") == lm::LowMemMode::force_off);
    assert(lm::parse_low_mem_mode("False") == lm::LowMemMode::force_off);
    assert(lm::parse_low_mem_mode("weird") == lm::LowMemMode::auto_detect);

    constexpr std::uint64_t GiB = 1024ULL * 1024ULL * 1024ULL;
    assert(!lm::is_low_mem_active(lm::LowMemMode::auto_detect, 0));
    assert(lm::is_low_mem_active(lm::LowMemMode::auto_detect, 16ULL * GiB));
    assert(lm::is_low_mem_active(lm::LowMemMode::auto_detect, 17ULL * GiB));
    assert(!lm::is_low_mem_active(lm::LowMemMode::auto_detect, 17ULL * GiB + 1ULL));
    assert(!lm::is_low_mem_active(lm::LowMemMode::auto_detect, 32ULL * GiB));
    assert(lm::is_low_mem_active(lm::LowMemMode::force_on, 64ULL * GiB));
    assert(!lm::is_low_mem_active(lm::LowMemMode::force_off, 8ULL * GiB));

    assert(lm::resolve_tex_stream_enabled(true, nullptr));
    assert(!lm::resolve_tex_stream_enabled(false, nullptr));
    assert(lm::resolve_tex_stream_enabled(false, "1"));
    assert(!lm::resolve_tex_stream_enabled(true, "0"));
    assert(lm::resolve_tex_stream_enabled(true, "invalid"));

    assert(lm::parse_tex_stream_mb(nullptr) == 2048u);
    assert(lm::parse_tex_stream_mb("") == 2048u);
    assert(lm::parse_tex_stream_mb("128") == 128u);
    assert(lm::parse_tex_stream_mb("1024") == 1024u);
    assert(lm::parse_tex_stream_mb("4096") == 4096u);
    assert(lm::parse_tex_stream_mb("127") == 2048u);
    assert(lm::parse_tex_stream_mb("4097") == 2048u);
    assert(lm::parse_tex_stream_mb("abc") == 2048u);
    assert(lm::parse_tex_stream_mb("-5") == 2048u);

    assert(lm::env_is_one("1") && !lm::env_is_one("01") && !lm::env_is_one(nullptr));
    assert(lm::env_is_zero("0") && !lm::env_is_zero("00") && !lm::env_is_zero(nullptr));
}

static void test_tex_stream_override_guard() {
    alignas(8) unsigned char cfg[0x30]{};
    const std::uint64_t orig_cap = 512ULL << 20;
    std::memcpy(cfg + lm::kRenderCfgCacheBytesOff, &orig_cap, sizeof(orig_cap));
    {
        lm::TexStreamOverrideGuard guard(cfg, /*want_enable=*/true, 2048u);
        assert(guard.applied);
        assert(cfg[lm::kRenderCfgTexStreamOff] == 1u);
        std::uint64_t live_cap = 0;
        std::memcpy(&live_cap, cfg + lm::kRenderCfgCacheBytesOff, sizeof(live_cap));
        assert(live_cap == (2048ULL << 20));
    }
    // Restored verbatim after orig_3c5da70 returns (zero pdx_settings.json pollution).
    std::uint64_t after_cap = 0;
    std::memcpy(&after_cap, cfg + lm::kRenderCfgCacheBytesOff, sizeof(after_cap));
    assert(cfg[lm::kRenderCfgTexStreamOff] == 0u && after_cap == orig_cap);

    // Already enabled by user -> untouched.
    cfg[lm::kRenderCfgTexStreamOff] = 1u;
    const std::uint64_t user_cap = 1024ULL << 20;
    std::memcpy(cfg + lm::kRenderCfgCacheBytesOff, &user_cap, sizeof(user_cap));
    {
        lm::TexStreamOverrideGuard guard(cfg, true, 2048u);
        assert(!guard.applied);
        std::uint64_t live_cap = 0;
        std::memcpy(&live_cap, cfg + lm::kRenderCfgCacheBytesOff, sizeof(live_cap));
        assert(cfg[lm::kRenderCfgTexStreamOff] == 1u && live_cap == user_cap);
    }

    // Null or disabled -> safe no-op.
    {
        lm::TexStreamOverrideGuard g1(nullptr, true, 2048u);
        lm::TexStreamOverrideGuard g2(cfg, false, 2048u);
        assert(!g1.applied && !g2.applied);
    }
}

static void test_trim_edge_tracker() {
    lm::TrimEdgeTracker tr;
    constexpr auto mib = 1ULL << 20;
    assert(!tr.commit_pressure(2049 * mib));
    assert(tr.commit_pressure(2048 * mib));
    assert(!tr.commit_pressure(0));
    assert(!tr.commit_pressure(3071 * mib));
    assert(!tr.commit_pressure(2047 * mib));
    assert(!tr.commit_pressure(3072 * mib));
    assert(tr.commit_pressure(0));

    // A page file can leave plenty of commit space with almost no physical RAM.
    assert(!tr.commit_pressure(4096 * mib));
    assert(tr.physical_pressure(true));
    for (int i = 0; i < 3600; ++i) assert(!tr.physical_pressure(true));
    for (int i = 0; i < 29; ++i) assert(!tr.physical_pressure(false));
    assert(!tr.physical_pressure(true));  // Brief recovery did not re-arm.
    for (int i = 0; i < 30; ++i) assert(!tr.physical_pressure(false));
    assert(tr.physical_pressure(true));
    assert(tr.commit_pressure(0));        // Physical pressure cannot mask commit exhaustion.
    assert(!tr.physical_pressure(true));
    for (int i = 0; i < 30; ++i) assert(!tr.physical_pressure(false));
    assert(!tr.physical_pressure(true));  // The ongoing commit episode already requested a trim.
    assert(!tr.commit_pressure(4096 * mib));
    assert(!tr.physical_pressure(true));
    // First observation only baselines state (never trims during startup frame).
    assert(!tr.update(/*iconic=*/false, /*paused=*/false, 1000, 1));
    assert(!tr.update(false, false, 2000, 1));

    // Minimize edge triggers once, stays silent while minimized, re-arms on restore.
    assert(tr.update(true, false, 3000, 1));
    assert(!tr.update(true, false, 4000, 1));
    assert(!tr.update(false, false, 5000, 1));
    assert(tr.update(true, false, 6000, 1));
    assert(!tr.update(false, false, 7000, 1));

    // Long pause triggers once at >= 30 s, re-arms after unpause.
    assert(!tr.update(false, true, 10000, 1));
    assert(!tr.update(false, true, 39999, 1));
    assert(tr.update(false, true, 40000, 1));
    assert(!tr.update(false, true, 90000, 1));
    assert(!tr.update(false, false, 91000, 1));
    assert(!tr.update(false, true, 92000, 1));
    assert(tr.update(false, true, 122000, 1));

    // Session reset / load transition triggers once.
    assert(tr.update(false, false, 123000, 2));
    assert(!tr.update(false, false, 124000, 2));

    // Event name formatting (zero heap).
    wchar_t name[64]{};
    assert(lm::format_tasks_ready_event_name(12345ul, name, 64));
    assert(std::wcscmp(name, L"Local\\V3PerfTasksReady_12345") == 0);
    assert(!lm::format_tasks_ready_event_name(12345ul, name, 10));
}

static void test_city_reuse() {
    using namespace v3::segment_reuse;
    constexpr U gib = 1ull << 30;
    constexpr U a = 32ull << 20, b = a * 2;
    U words[8]{~U(0), 0x1ffffffffull};
    auto mask = reinterpret_cast<const unsigned char*>(words);
    assert(small_prefix(mask));
    words[1] = 0xffffffffffffull;
    assert(small_prefix(mask));
    words[1] += 1;
    assert(!small_prefix(mask));
    words[1] = 5;
    assert(!small_prefix(mask));
    words[1] = 0;
    words[7] = 1;
    assert(!small_prefix(mask));
    Admission gate;
    assert(!gate.repeat(0, a, 1));
    assert(!gate.repeat(0, b, 12));
    assert(!gate.repeat(0, b, 263));
    assert(!gate.repeat(1024, b, 264));
    assert(!gate.repeat(1, b + 1, 264));
    assert(gate.repeat(3, b, 320));
    assert(!gate.repeat(0, b, 379));
    assert(gate.repeat(3, b, 436));
    assert(!gate.repeat(3, a, 440));
    assert(gate.repeat(3, a, 690));
    sample(200, 2*gib, 3*gib, true);
    assert(room_until == 1700);
    sample(300, gib, 3*gib, true);
    assert(!room_until);
    sample(400, 2*gib, 3*gib - 1, true);
    assert(!room_until);
    sample(500, 2*gib, 3*gib, false);
    assert(!room_until);
}

int main() {
    test_city_reuse();
    test_mesh_share();
    test_mesh_share_close_waits();
    test_modifier_pool();
    test_mode_and_threshold();
    test_tex_stream_override_guard();
    test_trim_edge_tracker();
    std::puts("PASS low_mem_gfx_test: policy, 17 GiB threshold, tex override guard, Trim edges, event name");
    return 0;
}
