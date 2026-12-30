#include "seed_trace.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

#ifndef V3_PROFILE

int main() {
    assert(!v3::seed_trace::is_enabled());
    assert(v3::seed_trace::prepare(nullptr, true));
    char buf[64]{};
    assert(v3::seed_trace::summary(buf, sizeof(buf)) == 0u);
    assert(v3::seed_trace::dump_recent(buf, sizeof(buf), 8, false) == 0u);
    auto g = v3::seed_trace::make_guard(nullptr, nullptr);
    (void)g;
    std::puts("PASS seed_trace Release zero-code stubs");
    return 0;
}

#else

#include <atomic>
#include <stdexcept>
#include <thread>

namespace st = v3::seed_trace;

static unsigned g_creates = 0;
static bool g_fail_hook = false;

static void WINAPI mock_exec(unsigned char*, const unsigned char*) {}

extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID* out) {
    ++g_creates;
    if (g_fail_hook) return MH_ERROR_UNSUPPORTED_FUNCTION;
    if (out) *out = reinterpret_cast<LPVOID>(mock_exec);
    return MH_OK;
}

template <typename T>
static void put(unsigned char* p, std::size_t off, T v) {
    std::memcpy(p + off, &v, sizeof(v));
}

static void test_env_and_window() {
    assert(!st::parse_enabled_env(nullptr));
    assert(!st::parse_enabled_env(""));
    assert(!st::parse_enabled_env("0"));
    assert(!st::parse_enabled_env("2"));
    assert(!st::parse_enabled_env("10"));
    assert(st::parse_enabled_env("1"));

    st::Window w{};
    assert(st::parse_window_env(nullptr, w) && !w.active);
    assert(st::parse_window_env("", w) && !w.active);
    assert(st::in_window(w, 0u) && st::in_window(w, 60277776u));

    assert(st::parse_window_env("60277752,60277796", w));
    assert(w.active && w.start == 60277752u && w.end == 60277796u);
    assert(!st::in_window(w, 60277751u));
    assert(st::in_window(w, 60277752u));
    assert(st::in_window(w, 60277776u));
    assert(st::in_window(w, 60277796u));
    assert(!st::in_window(w, 60277797u));

    assert(st::parse_window_env("42,42", w) && w.start == 42u && w.end == 42u);
    assert(!st::parse_window_env("100,99", w));
    assert(!st::parse_window_env("100", w));
    assert(!st::parse_window_env("100,", w));
    assert(!st::parse_window_env(",100", w));
    assert(!st::parse_window_env("100,200,300", w));
    assert(!st::parse_window_env("abc,200", w));
    assert(!st::parse_window_env("4294967296,4294967297", w));
}

static void test_serial_and_task_rva() {
    unsigned char logic[0x120]{};
    std::uint32_t serial[16]{};
    serial[0] = 77u;

    assert(!st::read_serial(nullptr).ok);
    assert(!st::read_serial(logic).ok);

    put(logic, st::kLogicSerialPtrOff, serial);
    put(logic, st::kLogicSerialCapOff, std::int32_t{16});
    put(logic, st::kLogicSerialSizeOff, std::int32_t{13}); // < 14
    assert(!st::read_serial(logic).ok);

    put(logic, st::kLogicSerialSizeOff, std::int32_t{17}); // > cap
    assert(!st::read_serial(logic).ok);

    put(logic, st::kLogicSerialSizeOff, std::int32_t{14});
    const auto snap = st::read_serial(logic);
    assert(snap.ok && snap.cmd_count == 77u);

    // Unaligned pointer rejected
    put(logic, st::kLogicSerialPtrOff, reinterpret_cast<unsigned char*>(serial) + 1);
    assert(!st::read_serial(logic).ok);

    // Task RVA extraction
    unsigned char task[0x20]{};
    const std::uintptr_t fake_base = 0x140000000ULL;
    put(task, st::kTaskKeyOff, fake_base + 0x5c880c0ULL);
    assert(st::extract_task_rva(task, fake_base) == 0x5c880c0ULL);
    put(task, st::kTaskKeyOff, std::uintptr_t{0x12345u});
    assert(st::extract_task_rva(task, fake_base) == 0x12345ULL);
    assert(st::extract_task_rva(nullptr, fake_base) == 0u);
}

static void test_guard_wrap_and_reentrancy() {
    static unsigned char img[0x5c9d600]{};
    unsigned char logic[0x120]{};
    unsigned char task[0x20]{};
    std::uint32_t serial[16]{};

    put(logic, st::kLogicHourOff, std::uint32_t{60277776u});
    put(logic, st::kLogicSerialPtrOff, serial);
    put(logic, st::kLogicSerialCapOff, std::int32_t{16});
    put(logic, st::kLogicSerialSizeOff, std::int32_t{14});
    put(task, st::kTaskKeyOff, reinterpret_cast<std::uintptr_t>(img) + 0x5c880c0ULL);
    put(img, st::kRvaMpFlag, std::uint8_t{1u});
    put(img, st::kRvaSeedCount, std::uint32_t{UINT32_MAX - 5u});
    serial[0] = 10u;

    st::Window win{true, 60277752u, 60277796u};
    st::Ring<st::kRingCap> ring;
    std::atomic<DWORD> owner{0};

    // Out-of-window hour skipped cleanly and LastError preserved.
    put(logic, st::kLogicHourOff, std::uint32_t{60277750u});
    SetLastError(0x1357u);
    {
        st::ExecGuard g(true, win, img, logic, task, ring, owner);
        assert(!g.active);
    }
    assert(GetLastError() == 0x1357u && ring.write_seq.load() == 0u);

    // In-window wraparound delta (UINT32_MAX - 5 -> 4 => delta = 10) + LastError preservation.
    put(logic, st::kLogicHourOff, std::uint32_t{60277776u});
    SetLastError(0x2468u);
    {
        st::ExecGuard outer(true, win, img, logic, task, ring, owner);
        assert(outer.active);
        // Re-entrant call rejected without blocking or clobbering outer record.
        {
            st::ExecGuard inner(true, win, img, logic, task, ring, owner);
            assert(!inner.active);
        }
        put(img, st::kRvaSeedCount, std::uint32_t{4u});
        serial[0] = 12u;
        SetLastError(0x9999u);
    }
    assert(GetLastError() == 0x9999u);
    assert(owner.load() == 0u);
    assert(ring.write_seq.load() == 1u);
    assert(ring.nonzero_deltas.load() == 1u);
    assert(ring.reentrant_skipped.load() == 1u);

    st::Entry rows[4]{};
    std::uint64_t total = 0, dropped = 0;
    const std::size_t n = ring.snapshot_recent(rows, 4, false, total, dropped);
    assert(n == 1u && total == 1u && dropped == 0u);
    assert(rows[0].logic_hour == 60277776u);
    assert(rows[0].task_rva == 0x5c880c0ULL);
    assert(rows[0].delta_seed == 10u);
    assert(rows[0].cmd_before == 10u && rows[0].cmd_after == 12u);
    assert(rows[0].role == 1u && rows[0].flags == (st::kFlagSerialBefore | st::kFlagSerialAfter));

    // Exception safety: guard commits & clears owner_tid during stack unwind.
    bool caught = false;
    try {
        st::ExecGuard g(true, win, img, logic, task, ring, owner);
        assert(g.active);
        throw std::runtime_error("unwind");
    } catch (const std::runtime_error&) {
        caught = true;
    }
    assert(caught && owner.load() == 0u && ring.write_seq.load() == 2u);
    assert(ring.nonzero_deltas.load() == 1u);

    // Concurrent thread trying while owner held increments reentrant_skipped and never blocks.
    {
        st::ExecGuard hold(true, win, img, logic, task, ring, owner);
        assert(hold.active);
        std::thread other([&]() {
            st::ExecGuard contended(true, win, img, logic, task, ring, owner);
            assert(!contended.active);
        });
        other.join();
    }
    assert(ring.reentrant_skipped.load() == 2u && owner.load() == 0u);
}

static void test_ring_wrap_and_formatting() {
    st::Ring<8> small;
    for (unsigned i = 0; i < 12u; ++i) {
        st::Entry e{};
        e.logic_hour = 60277752u + i;
        e.task_rva = 0x5c762b0ULL + i;
        e.delta_seed = (i == 5u || i == 9u || i == 11u) ? (i + 1u) : 0u;
        small.push_exclusive(e);
    }
    st::Entry rows[8]{};
    std::uint64_t total = 0, dropped = 0;
    // All surviving entries: seq 4..11 in chronological order.
    assert(small.snapshot_recent(rows, 8, false, total, dropped) == 8u);
    assert(total == 12u && dropped == 4u);
    assert(rows[0].seq == 4u && rows[7].seq == 11u);

    // Non-zero filter returns chronological surviving non-zero rows (5, 9, 11).
    assert(small.snapshot_recent(rows, 8, true, total, dropped) == 3u);
    assert(rows[0].seq == 5u && rows[1].seq == 9u && rows[2].seq == 11u);
    assert(small.snapshot_recent(rows, 2, true, total, dropped) == 2u);
    assert(rows[0].seq == 9u && rows[1].seq == 11u);

    st::Window w{true, 60277752u, 60277796u};
    char buf[256]{};
    assert(st::format_summary(buf, sizeof(buf), small, true, w) > 0u);
    assert(std::string(buf) ==
           "[diag_seed_trace] enabled=1 win=60277752,60277796 written=12 nonzero=3 reentrant=0 dropped=4 only_nz=0 filtered=0\n");
    assert(st::format_entry(buf, sizeof(buf), rows[1]) > 0u);
    assert(std::string(buf).find("dseed=12") != std::string::npos);

    char tiny[8]{};
    assert(st::format_summary(tiny, sizeof(tiny), small, true, w) == 0u && tiny[0] == '\0');
    assert(st::format_entry(tiny, sizeof(tiny), rows[0]) == 0u && tiny[0] == '\0');
}

static void test_prepare_gates() {
    SetEnvironmentVariableA("V3PERF_SEED_TRACE", nullptr);
    SetEnvironmentVariableA("V3PERF_SEED_TRACE_WIN", nullptr);
    assert(st::prepare(nullptr, true));
    assert(!st::is_enabled() && g_creates == 0u);

    static unsigned char img[0x37ad640]{};
    // Invalid signatures leave disabled without hooking.
    SetEnvironmentVariableA("V3PERF_SEED_TRACE", "1");
    assert(st::prepare(img, true));
    assert(!st::is_enabled() && g_creates == 0u);

    // Fill valid signatures.
    std::memcpy(img + st::kRvaExecTask,
                "\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xe8\xfc\xff\xff\x48\x81\xec", 24);
    std::memcpy(img + st::kRvaCallSite,
                "\x49\x8b\xd7\x49\x8b\xcd\xe8\x93\x93\xff\xff\xc5\xfb\x10\x74\x24\x48\x80\x7c\x24\x50\x00\x75\x2a", 24);
    std::memcpy(img + st::kRvaSaveSeed,
                "\x8b\x05\x19\xd4\x7f\x04\x89\x45\x7f\x4c\x8d\x45\x7f\xba\x5b\x32\x00\x00\x48\x8b\xcb\xe8\x49\xae", 24);
    std::memcpy(img + st::kRvaSetSeed,
                "\x89\x15\x66\x37\x4c\x02\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x80\x79\x10\x00\x74\x0b\x48\x8b", 24);

    // Invalid window string safely skips enabling.
    SetEnvironmentVariableA("V3PERF_SEED_TRACE_WIN", "bad");
    assert(st::prepare(img, true));
    assert(!st::is_enabled() && g_creates == 0u);

    // Hook failure degrades cleanly.
    SetEnvironmentVariableA("V3PERF_SEED_TRACE_WIN", "60277752,60277796");
    g_fail_hook = true;
    assert(st::prepare(img, true));
    assert(!st::is_enabled() && g_creates == 1u);

    // Composable mode (hook_exec_task = false) enables without calling MH_CreateHook.
    g_fail_hook = false;
    assert(st::prepare(img, false));
    assert(st::is_enabled() && g_creates == 1u);

    SetEnvironmentVariableA("V3PERF_SEED_TRACE", nullptr);
    SetEnvironmentVariableA("V3PERF_SEED_TRACE_WIN", nullptr);
}

static void test_ring_concurrent_wrap() {
    static st::Ring<64> ring;
    ring.reset();
    std::atomic<bool> done{false};
    std::atomic<unsigned long long> snapshots{0};
    std::atomic<unsigned long long> rows_checked{0};
    constexpr std::uint32_t kTotalWrites = 200000u;

    std::thread reader([&]() {
        st::Entry rows[64]{};
        unsigned iter = 0;
        while (!done.load(std::memory_order_acquire)) {
            const bool only_nz = (iter++ & 1u) != 0u;
            std::uint64_t total = 0, dropped = 0;
            const std::size_t n = ring.snapshot_recent(rows, 64, only_nz, total, dropped);
            for (std::size_t i = 0; i < n; ++i) {
                const auto& e = rows[i];
                const std::uint32_t s = e.seq;
                assert(e.gen == static_cast<std::uint64_t>(s) + 1ULL);
                assert(e.logic_hour == 100000u + s);
                assert(e.task_rva == 0x5000000ULL + static_cast<std::uint64_t>(s) * 16ULL);
                assert(e.seed_before == s * 3u);
                assert(e.delta_seed == (s % 7u));
                assert(e.seed_after == e.seed_before + e.delta_seed);
                assert(e.cmd_before == s && e.cmd_after == s + 1u);
                assert(e.role == static_cast<std::uint8_t>(s & 3u));
                assert(e.flags == static_cast<std::uint8_t>((s & 1u) ? 3u : 1u));
                if (only_nz) assert(e.delta_seed != 0u);
                if (i > 0u) {
                    assert(e.seq > rows[i - 1u].seq);
                    if (!only_nz) assert(e.seq == rows[i - 1u].seq + 1u);
                }
            }
            snapshots.fetch_add(1u, std::memory_order_relaxed);
            rows_checked.fetch_add(n, std::memory_order_relaxed);
        }
    });

    for (std::uint32_t i = 0; i < kTotalWrites; ++i) {
        st::Entry e{};
        e.gen = static_cast<std::uint64_t>(i) + 1ULL;
        e.logic_hour = 100000u + i;
        e.task_rva = 0x5000000ULL + static_cast<std::uint64_t>(i) * 16ULL;
        e.seed_before = i * 3u;
        e.delta_seed = i % 7u;
        e.seed_after = e.seed_before + e.delta_seed;
        e.cmd_before = i;
        e.cmd_after = i + 1u;
        e.role = static_cast<std::uint8_t>(i & 3u);
        e.flags = static_cast<std::uint8_t>((i & 1u) ? 3u : 1u);
        ring.push_exclusive(e);
    }
    done.store(true, std::memory_order_release);
    reader.join();
    assert(ring.write_seq.load() == kTotalWrites && snapshots.load() > 0u && rows_checked.load() > 0u);
}

static void test_only_nonzero_and_file_dump() {
    static_assert(st::kRingCap == 16384u);
    assert(!st::is_valid_out_path(nullptr));
    assert(!st::is_valid_out_path(L""));
    assert(!st::is_valid_out_path(L"bad|name.log"));
    assert(!st::is_valid_out_path(L"C:\\bad:colon.log"));
    assert(!st::is_valid_out_path(L"bad\nname.log"));
    assert(st::is_valid_out_path(L"C:\\safe\\seed_trace_out.log"));

    static unsigned char img[0x5c9d600]{};
    unsigned char logic[0x120]{};
    unsigned char task[0x20]{};
    std::uint32_t serial[16]{};
    put(logic, st::kLogicHourOff, std::uint32_t{60277780u});
    put(logic, st::kLogicSerialPtrOff, serial);
    put(logic, st::kLogicSerialCapOff, std::int32_t{16});
    put(logic, st::kLogicSerialSizeOff, std::int32_t{14});
    put(task, st::kTaskKeyOff, reinterpret_cast<std::uintptr_t>(img) + 0x5c880c0ULL);
    put(img, st::kRvaMpFlag, std::uint8_t{2u});

    st::Window win{};
    st::Ring<st::kRingCap> ring;
    std::atomic<DWORD> owner{0};
    // Emit 20,000 zero-delta tasks and 300 non-zero tasks with only_nonzero=true -> dropped==0!
    std::uint32_t seed = 1u;
    for (unsigned i = 0; i < 20000u; ++i) {
        put(img, st::kRvaSeedCount, seed);
        st::ExecGuard g(true, win, img, logic, task, ring, owner, true);
        assert(g.active);
    }
    for (unsigned i = 0; i < 300u; ++i) {
        put(img, st::kRvaSeedCount, seed);
        st::ExecGuard g(true, win, img, logic, task, ring, owner, true);
        assert(g.active);
        seed += (i % 5u) + 1u;
        put(img, st::kRvaSeedCount, seed);
    }
    assert(ring.write_seq.load() == 300u);
    assert(ring.nonzero_deltas.load() == 300u);
    assert(ring.filtered_zero.load() == 20000u);

    wchar_t tmp_dir[MAX_PATH]{};
    const DWORD dn = GetTempPathW(MAX_PATH, tmp_dir);
    assert(dn > 0u && dn < MAX_PATH - 48u);
    std::wstring path = std::wstring(tmp_dir) + L"v3_seed_trace_test_" +
                        std::to_wstring(GetCurrentProcessId()) + L".log";
    const std::size_t flushed = st::flush_ring_to_file(path.c_str(), ring, true, win, true);
    assert(flushed == 300u);

    // Active window guard: empty ring or fewer rows must never overwrite an existing file.
    st::Window active_win{true, 60277536u, 60277620u};
    st::Ring<st::kRingCap> empty_ring;
    assert(st::flush_ring_to_file(path.c_str(), empty_ring, true, active_win, true, 0u) == 0u);
    assert(st::flush_ring_to_file(path.c_str(), empty_ring, true, active_win, true, 300u) == 0u);
    assert(st::flush_ring_to_file(path.c_str(), ring, true, active_win, true, 301u) == 0u);
    std::wstring empty_path = std::wstring(tmp_dir) + L"v3_seed_trace_empty_" +
                              std::to_wstring(GetCurrentProcessId()) + L".log";
    DeleteFileW(empty_path.c_str());
    assert(st::flush_ring_to_file(empty_path.c_str(), empty_ring, true, active_win, true, 0u) == 0u);
    assert(GetFileAttributesW(empty_path.c_str()) == INVALID_FILE_ATTRIBUTES);

    FILE* fp = _wfopen(path.c_str(), L"rb");
    assert(fp != nullptr);
    char line[512]{};
    std::size_t header_cnt = 0u, row_cnt = 0u;
    while (std::fgets(line, sizeof(line), fp)) {
        if (std::strncmp(line, "[diag_seed_trace] ", 18) == 0) {
            ++header_cnt;
            assert(std::strstr(line, "written=300") != nullptr);
            assert(std::strstr(line, "dropped=0") != nullptr);
            assert(std::strstr(line, "only_nz=1") != nullptr);
            assert(std::strstr(line, "filtered=20000") != nullptr);
        } else if (std::strncmp(line, "[seed_trace] ", 13) == 0) {
            if (row_cnt == 0u) assert(std::strstr(line, "seq=0 ") != nullptr);
            if (row_cnt == 299u) assert(std::strstr(line, "seq=299 ") != nullptr);
            ++row_cnt;
        }
    }
    std::fclose(fp);
    DeleteFileW(path.c_str());
    assert(header_cnt == 1u && row_cnt == 300u);
}

int main() {
    test_env_and_window();
    test_serial_and_task_rva();
    test_guard_wrap_and_reentrancy();
    test_ring_wrap_and_formatting();
    test_ring_concurrent_wrap();
    test_only_nonzero_and_file_dump();
    test_prepare_gates();
    std::puts("PASS seed_trace env, window, serial, wraparound delta, reentrancy, ring wrap, concurrent wrap, only_nonzero/file dump, format, prepare");
    return 0;
}

#endif // V3_PROFILE
