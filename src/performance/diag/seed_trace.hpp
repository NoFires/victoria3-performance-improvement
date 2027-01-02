#pragma once

#include <cstddef>
#include <cstdint>

#ifndef V3_PROFILE

namespace v3::seed_trace {

struct ExecGuard {
    ExecGuard() noexcept = default;
};

inline bool prepare(unsigned char*, bool = true) noexcept { return true; }
inline bool is_enabled() noexcept { return false; }
inline ExecGuard make_guard(const unsigned char*, const unsigned char*) noexcept { return {}; }
inline std::size_t summary(char*, std::size_t) noexcept { return 0; }
inline std::size_t dump_recent(char*, std::size_t, std::size_t = 32, bool = false) noexcept { return 0; }

} // namespace v3::seed_trace

#else

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <limits>
#include "../scheduling/mp_state.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::seed_trace {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t kRvaExecTask = 0x1480100u;
constexpr std::uintptr_t kRvaCallSite = 0x1486d62u;
constexpr std::uintptr_t kRvaRetSite = 0x1486d6du; // call 0x1480100 at 0x1486d68 (5 bytes)
constexpr std::uintptr_t kRvaSaveSeed = 0x147396du;
constexpr std::uintptr_t kRvaSetSeed = 0x37ad620u; // optional setter origin probe (7 bytes)
constexpr std::uintptr_t kRvaSeedCount = 0x5c70d8cu; // uint32_t RANDOM_COUNT
constexpr std::uintptr_t kRvaMpFlag = v3::mp_state::kRvaMpRole;    // uint8_t role (0=SP,1=Client,2=Host)

constexpr std::size_t kLogicHourOff = 0x08u;
constexpr std::size_t kLogicSerialPtrOff = 0x108u;
constexpr std::size_t kLogicSerialCapOff = 0x110u;
constexpr std::size_t kLogicSerialSizeOff = 0x114u;
constexpr std::size_t kTaskKeyOff = 0x08u;

constexpr std::size_t kRingCap = 16384u;
static_assert((kRingCap & (kRingCap - 1u)) == 0u, "kRingCap must be a power of two");
constexpr std::size_t kOutPathCap = 512u;
constexpr std::size_t kWriteBufCap = 16384u;

constexpr std::uint8_t kFlagSerialBefore = 1u << 0;
constexpr std::uint8_t kFlagSerialAfter = 1u << 1;

using ExecTaskFn = void (WINAPI*)(unsigned char* logic, const unsigned char* task);

template <typename T>
inline T load_pod(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template <std::size_t N>
inline bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

struct Window {
    bool active = false;
    std::uint32_t start = 0;
    std::uint32_t end = 0;
};

inline bool parse_enabled_env(const char* value) noexcept {
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

inline bool parse_u32_part(const char*& p, char delim, std::uint32_t& out) noexcept {
    if (p == nullptr || *p < '0' || *p > '9') return false;
    std::uint64_t acc = 0;
    while (*p >= '0' && *p <= '9') {
        acc = acc * 10u + static_cast<std::uint64_t>(*p - '0');
        if (acc > std::numeric_limits<std::uint32_t>::max()) return false;
        ++p;
    }
    if (*p != delim) return false;
    out = static_cast<std::uint32_t>(acc);
    return true;
}

inline bool parse_window_env(const char* value, Window& out) noexcept {
    out = {};
    if (value == nullptr || value[0] == '\0') return true;
    const char* p = value;
    std::uint32_t lo = 0;
    std::uint32_t hi = 0;
    if (!parse_u32_part(p, ',', lo)) return false;
    ++p; // skip ','
    if (!parse_u32_part(p, '\0', hi)) return false;
    if (lo > hi) return false;
    out = {true, lo, hi};
    return true;
}

inline bool is_valid_out_path(const wchar_t* path) noexcept {
    if (!path || path[0] == L'\0') return false;
    std::size_t len = 0u;
    for (; path[len] != L'\0'; ++len) {
        if (len + 1u >= kOutPathCap) return false;
        const wchar_t ch = path[len];
        if (ch < 0x20 || ch == L'<' || ch == L'>' || ch == L'"' ||
            ch == L'|' || ch == L'?' || ch == L'*') {
            return false;
        }
        if (ch == L':' && len != 1u) return false;
    }
    return len > 0u;
}

inline bool in_window(const Window& win, std::uint32_t hour) noexcept {
    return !win.active || (hour >= win.start && hour <= win.end);
}

struct SerialSnap {
    std::uint32_t cmd_count = 0;
    bool ok = false;
};

inline SerialSnap read_serial(const unsigned char* logic) noexcept {
    if (!logic) return {};
    const auto* const serial = load_pod<const std::uint32_t*>(logic + kLogicSerialPtrOff);
    const auto cap = load_pod<std::int32_t>(logic + kLogicSerialCapOff);
    const auto size = load_pod<std::int32_t>(logic + kLogicSerialSizeOff);
    if (!serial || (reinterpret_cast<std::uintptr_t>(serial) % alignof(std::uint32_t)) != 0u ||
        size < 14 || size > cap) {
        return {};
    }
    return {__atomic_load_n(serial + 0, __ATOMIC_RELAXED), true};
}

inline std::uint64_t extract_task_rva(const unsigned char* task, std::uintptr_t image_base) noexcept {
    if (!task) return 0u;
    const auto key_abs = load_pod<std::uintptr_t>(task + kTaskKeyOff);
    return (key_abs >= image_base) ? static_cast<std::uint64_t>(key_abs - image_base)
                                   : static_cast<std::uint64_t>(key_abs);
}

// Fixed POD record: zero strings, zero process addresses, zero object IDs.
struct Entry {
    std::uint64_t gen = 0;
    std::uint32_t logic_hour = 0;
    std::uint32_t seq = 0;
    std::uint64_t task_rva = 0;
    std::uint32_t seed_before = 0;
    std::uint32_t seed_after = 0;
    std::uint32_t delta_seed = 0;
    std::uint32_t cmd_before = 0;
    std::uint32_t cmd_after = 0;
    std::uint8_t role = 0;
    std::uint8_t flags = 0;
    std::uint8_t pad[2]{};
};
static_assert(sizeof(Entry) == 48);

template <std::size_t Cap = kRingCap>
struct Ring {
    static_assert(Cap > 0u && (Cap & (Cap - 1u)) == 0u, "Ring Cap must be a power of two");

    std::atomic<std::uint64_t> write_begin{0};
    std::atomic<std::uint64_t> write_seq{0};
    std::atomic<std::uint64_t> nonzero_deltas{0};
    std::atomic<std::uint64_t> filtered_zero{0};
    std::atomic<std::uint64_t> reentrant_skipped{0};
    Entry slots[Cap]{};

    // Single-writer only (serialized by caller's owner_tid CAS).
    void push_exclusive(Entry e) noexcept {
        const std::uint64_t seq = write_seq.load(std::memory_order_relaxed);
        e.seq = static_cast<std::uint32_t>(seq);
        write_begin.store(seq + 1u, std::memory_order_release);
        std::atomic_thread_fence(std::memory_order_acq_rel);
        slots[seq & (Cap - 1u)] = e;
        if (e.delta_seed != 0u) {
            nonzero_deltas.fetch_add(1u, std::memory_order_relaxed);
        }
        write_seq.store(seq + 1u, std::memory_order_release);
    }

    std::size_t snapshot_recent(Entry* out, std::size_t max_out, bool only_nonzero,
                                std::uint64_t& out_total, std::uint64_t& out_dropped) const noexcept {
        const std::uint64_t total = write_seq.load(std::memory_order_acquire);
        out_total = total;
        out_dropped = (total > Cap) ? (total - Cap) : 0u;
        if (!out || max_out == 0u || total == 0u) return 0u;

        const std::uint64_t avail = (total < Cap) ? total : Cap;
        const std::uint64_t first = total - avail;
        // Always scan newest-to-oldest and discard/stop if writer started wrapping this slot.
        std::size_t n = 0;
        for (std::uint64_t idx = total; idx > first && n < max_out; --idx) {
            const std::uint64_t s = idx - 1u;
            Entry copy{};
            std::memcpy(&copy, &slots[s & (Cap - 1u)], sizeof(copy));
            std::atomic_thread_fence(std::memory_order_acquire);
            const std::uint64_t wb = write_begin.load(std::memory_order_acquire);
            if (wb - s > Cap || copy.seq != static_cast<std::uint32_t>(s)) {
                break;
            }
            if (!only_nonzero || copy.delta_seed != 0u) {
                out[n++] = copy;
            }
        }
        for (std::size_t i = 0; i < n / 2u; ++i) {
            const Entry tmp = out[i];
            out[i] = out[n - 1u - i];
            out[n - 1u - i] = tmp;
        }
        return n;
    }

    void reset() noexcept {
        write_begin.store(0u, std::memory_order_relaxed);
        write_seq.store(0u, std::memory_order_relaxed);
        nonzero_deltas.store(0u, std::memory_order_relaxed);
        filtered_zero.store(0u, std::memory_order_relaxed);
        reentrant_skipped.store(0u, std::memory_order_relaxed);
        for (std::size_t i = 0; i < Cap; ++i) slots[i] = Entry{};
    }
};

inline std::size_t format_entry(char* buf, std::size_t cap, const Entry& e) noexcept {
    if (!buf || !cap) return 0u;
    const int n = std::snprintf(
        buf, cap,
        "[seed_trace] seq=%u gen=%llu h=%u r=%u task=0x%llx dseed=%u sb=%u sa=%u cb=%u ca=%u fl=0x%x\n",
        e.seq,
        static_cast<unsigned long long>(e.gen),
        e.logic_hour,
        static_cast<unsigned>(e.role),
        static_cast<unsigned long long>(e.task_rva),
        e.delta_seed,
        e.seed_before,
        e.seed_after,
        e.cmd_before,
        e.cmd_after,
        static_cast<unsigned>(e.flags));
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0u;
    }
    return static_cast<std::size_t>(n);
}

template <std::size_t Cap>
inline std::size_t format_summary(char* buf, std::size_t cap, const Ring<Cap>& ring,
                                  bool is_on, const Window& win,
                                  bool only_nz = false) noexcept {
    if (!buf || !cap) return 0u;
    const std::uint64_t total = ring.write_seq.load(std::memory_order_acquire);
    const std::uint64_t dropped = (total > Cap) ? (total - Cap) : 0u;
    const int n = std::snprintf(
        buf, cap,
        "[diag_seed_trace] enabled=%u win=%u,%u written=%llu nonzero=%llu reentrant=%llu dropped=%llu only_nz=%u filtered=%llu\n",
        is_on ? 1u : 0u,
        win.active ? win.start : 0u,
        win.active ? win.end : 0u,
        static_cast<unsigned long long>(total),
        static_cast<unsigned long long>(ring.nonzero_deltas.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(ring.reentrant_skipped.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(dropped),
        only_nz ? 1u : 0u,
        static_cast<unsigned long long>(ring.filtered_zero.load(std::memory_order_relaxed)));
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0u;
    }
    return static_cast<std::size_t>(n);
}

inline bool write_all_bytes(HANDLE h, const char* data, std::size_t len) noexcept {
    std::size_t off = 0u;
    while (off < len) {
        const std::size_t rem = len - off;
        const DWORD chunk = rem > 0x40000000u ? 0x40000000u : static_cast<DWORD>(rem);
        DWORD written = 0u;
        if (!WriteFile(h, data + off, chunk, &written, nullptr) || written == 0u) return false;
        off += written;
    }
    return true;
}

template <std::size_t Cap>
inline std::size_t flush_ring_to_file(const wchar_t* path, const Ring<Cap>& ring,
                                      bool is_on, const Window& win,
                                      bool only_nz, std::size_t min_rows = 0u) noexcept {
    if (!is_valid_out_path(path)) return 0u;
    const std::uint64_t avail_seq = ring.write_seq.load(std::memory_order_acquire);
    if (win.active && avail_seq == 0u) return 0u;
    HANDLE heap = GetProcessHeap();
    if (!heap) return 0u;
    const std::size_t rows_bytes = Cap * sizeof(Entry);
    void* mem = HeapAlloc(heap, 0u, rows_bytes + kWriteBufCap);
    if (!mem) return 0u;
    auto* rows = static_cast<Entry*>(mem);
    auto* wbuf = static_cast<char*>(mem) + rows_bytes;

    std::uint64_t total = 0u;
    std::uint64_t dropped = 0u;
    const std::size_t count = ring.snapshot_recent(rows, Cap, only_nz, total, dropped);
    if ((win.active && count == 0u) || (min_rows > 0u && count < min_rows)) {
        HeapFree(heap, 0u, mem);
        return 0u;
    }

    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::size_t written_rows = 0u;
    if (file != INVALID_HANDLE_VALUE) {
        std::size_t pos = format_summary(wbuf, kWriteBufCap, ring, is_on, win, only_nz);
        bool ok = (pos > 0u);
        for (std::size_t i = 0u; ok && i < count; ++i) {
            if (kWriteBufCap - pos < 256u) {
                ok = write_all_bytes(file, wbuf, pos);
                pos = 0u;
                if (!ok) break;
            }
            const std::size_t n = format_entry(wbuf + pos, kWriteBufCap - pos, rows[i]);
            if (n > 0u) {
                pos += n;
                ++written_rows;
            }
        }
        if (ok && pos > 0u) {
            ok = write_all_bytes(file, wbuf, pos);
        }
        if (!ok) written_rows = 0u;
        CloseHandle(file);
    }
    HeapFree(heap, 0u, mem);
    return written_rows;
}

struct ExecGuard {
    bool active = false;
    bool only_nonzero = false;
    std::uint64_t gen = 0;
    std::uint32_t hour = 0;
    std::uint64_t task_rva = 0;
    std::uint32_t seed_before = 0;
    SerialSnap cmd_before{};
    std::uint8_t role = 0;
    const unsigned char* logic = nullptr;
    const unsigned char* image = nullptr;
    Ring<kRingCap>* ring = nullptr;
    std::atomic<DWORD>* owner_tid = nullptr;

    ExecGuard() noexcept = default;

    ExecGuard(bool enabled_flag, const Window& win, const unsigned char* img,
              const unsigned char* logic_ptr, const unsigned char* task_ptr,
              Ring<kRingCap>& r, std::atomic<DWORD>& owner,
              bool filter_only_nonzero = false) noexcept {
        if (!enabled_flag || !img || !logic_ptr || !task_ptr) return;
        const DWORD saved_err = GetLastError();
        const auto cur_hour = load_pod<std::uint32_t>(logic_ptr + kLogicHourOff);
        if (!in_window(win, cur_hour)) {
            SetLastError(saved_err);
            return;
        }
        const DWORD tid = GetCurrentThreadId();
        DWORD expected = 0u;
        if (!owner.compare_exchange_strong(expected, tid, std::memory_order_acquire)) {
            r.reentrant_skipped.fetch_add(1u, std::memory_order_relaxed);
            SetLastError(saved_err);
            return;
        }
        active = true;
        only_nonzero = filter_only_nonzero;
        gen = session_reset::generation();
        hour = cur_hour;
        task_rva = extract_task_rva(task_ptr, reinterpret_cast<std::uintptr_t>(img));
        seed_before = __atomic_load_n(
            reinterpret_cast<const std::uint32_t*>(img + kRvaSeedCount), __ATOMIC_RELAXED);
        cmd_before = read_serial(logic_ptr);
        role = v3::mp_state::role_acquire(img);
        logic = logic_ptr;
        image = img;
        ring = &r;
        owner_tid = &owner;
        SetLastError(saved_err);
    }

    ~ExecGuard() noexcept {
        if (!active) return;
        const DWORD saved_err = GetLastError();
        const std::uint32_t seed_after = __atomic_load_n(
            reinterpret_cast<const std::uint32_t*>(image + kRvaSeedCount), __ATOMIC_RELAXED);
        const std::uint32_t delta = static_cast<std::uint32_t>(seed_after - seed_before); // wrap-safe
        if (only_nonzero && delta == 0u) {
            ring->filtered_zero.fetch_add(1u, std::memory_order_relaxed);
            owner_tid->store(0u, std::memory_order_release);
            SetLastError(saved_err);
            return;
        }
        const SerialSnap cmd_after = read_serial(logic);
        Entry e{};
        e.gen = gen;
        e.logic_hour = hour;
        e.task_rva = task_rva;
        e.seed_before = seed_before;
        e.seed_after = seed_after;
        e.delta_seed = delta;
        e.cmd_before = cmd_before.cmd_count;
        e.cmd_after = cmd_after.cmd_count;
        e.role = role;
        e.flags = static_cast<std::uint8_t>(
            (cmd_before.ok ? kFlagSerialBefore : 0u) | (cmd_after.ok ? kFlagSerialAfter : 0u));
        ring->push_exclusive(e);
        owner_tid->store(0u, std::memory_order_release);
        SetLastError(saved_err);
    }

    ExecGuard(const ExecGuard&) = delete;
    ExecGuard& operator=(const ExecGuard&) = delete;
    ExecGuard(ExecGuard&& o) noexcept
        : active(o.active), only_nonzero(o.only_nonzero), gen(o.gen), hour(o.hour),
          task_rva(o.task_rva), seed_before(o.seed_before), cmd_before(o.cmd_before),
          role(o.role), logic(o.logic), image(o.image), ring(o.ring), owner_tid(o.owner_tid) {
        o.active = false;
    }
    ExecGuard& operator=(ExecGuard&&) = delete;
};

inline const unsigned char* g_image = nullptr;
inline std::atomic<bool> g_enabled{false};
inline std::atomic<DWORD> g_owner_tid{0};
inline std::atomic_flag g_flush_lock = ATOMIC_FLAG_INIT;
inline std::atomic<std::size_t> g_last_flushed_rows{0};
inline Window g_window{};
inline bool g_only_nonzero = false;
inline wchar_t g_out_path[kOutPathCap]{};
inline ExecTaskFn orig_exec_task = nullptr;
inline Ring<kRingCap> g_ring{};

inline bool verify_signatures(const unsigned char* base) noexcept {
    return matches(base, kRvaExecTask,
                   "\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xe8\xfc\xff\xff\x48\x81\xec") &&
           matches(base, kRvaCallSite,
                   "\x49\x8b\xd7\x49\x8b\xcd\xe8\x93\x93\xff\xff\xc5\xfb\x10\x74\x24\x48\x80\x7c\x24\x50\x00\x75\x2a") &&
           matches(base, kRvaSaveSeed,
                   "\x8b\x05\x19\xd4\x7f\x04\x89\x45\x7f\x4c\x8d\x45\x7f\xba\x5b\x32\x00\x00\x48\x8b\xcb\xe8\x49\xae") &&
           matches(base, kRvaSetSeed,
                   "\x89\x15\x66\x37\x4c\x02\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x80\x79\x10\x00\x74\x0b\x48\x8b");
}

inline void WINAPI on_exec_task(unsigned char* logic, const unsigned char* task) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(g_image));
    if (ret_rva == kRvaRetSite && g_enabled.load(std::memory_order_acquire)) {
        ExecGuard guard(true, g_window, g_image, logic, task, g_ring, g_owner_tid, g_only_nonzero);
        orig_exec_task(logic, task);
        return;
    }
    orig_exec_task(logic, task);
}

inline bool is_enabled() noexcept {
    return g_enabled.load(std::memory_order_acquire);
}

// Composable helper for profiling/tasks.cpp or wall_profile.cpp when they already hook 0x1480100.
inline ExecGuard make_guard(const unsigned char* logic, const unsigned char* task) noexcept {
    if (!g_enabled.load(std::memory_order_acquire)) return {};
    return ExecGuard(true, g_window, g_image, logic, task, g_ring, g_owner_tid, g_only_nonzero);
}

// Note: if live runs show task-local delta_seed == 0 because 0x5c70d8c is only updated via
// setter 0x37ad620 (7 B, MinHook-safe), a follow-up hook on kRvaSetSeed can log caller RVAs.
inline bool prepare(unsigned char* base, bool hook_exec_task = true) noexcept {
    if (!base) return true;
    char opt[32]{};
    DWORD n = GetEnvironmentVariableA("V3PERF_SEED_TRACE", opt, sizeof(opt));
    if (n == 0u || n >= sizeof(opt) || !parse_enabled_env(opt)) return true;

    Window win{};
    n = GetEnvironmentVariableA("V3PERF_SEED_TRACE_WIN", opt, sizeof(opt));
    if (n >= sizeof(opt)) return true;
    if (n > 0u && !parse_window_env(opt, win)) return true;

    bool only_nz = false;
    n = GetEnvironmentVariableA("V3PERF_SEED_TRACE_ONLY_NONZERO", opt, sizeof(opt));
    if (n > 0u && n < sizeof(opt)) {
        only_nz = parse_enabled_env(opt);
    }

    wchar_t out_path[kOutPathCap]{};
    const DWORD wn = GetEnvironmentVariableW(L"V3PERF_SEED_TRACE_OUT", out_path,
                                             static_cast<DWORD>(kOutPathCap));
    const bool has_out = (wn > 0u && wn < kOutPathCap && is_valid_out_path(out_path));

    if (!verify_signatures(base)) return true;

    g_image = base;
    g_window = win;
    g_only_nonzero = only_nz;
    g_out_path[0] = L'\0';
    if (has_out) {
        std::memcpy(g_out_path, out_path, (static_cast<std::size_t>(wn) + 1u) * sizeof(wchar_t));
    }
    g_ring.reset();
    g_last_flushed_rows.store(0u, std::memory_order_relaxed);
    g_owner_tid.store(0u, std::memory_order_relaxed);
    if (hook_exec_task) {
        if (MH_CreateHook(base + kRvaExecTask, reinterpret_cast<void*>(on_exec_task),
                          reinterpret_cast<void**>(&orig_exec_task)) != MH_OK) {
            orig_exec_task = nullptr;
            g_image = nullptr;
            g_only_nonzero = false;
            g_out_path[0] = L'\0';
            return true;
        }
    }
    g_enabled.store(true, std::memory_order_release);
    return true;
}

inline void maybe_flush_out() noexcept {
    if (g_out_path[0] == L'\0') return;
    if (g_flush_lock.test_and_set(std::memory_order_acquire)) return;
    const std::uint64_t written = g_ring.write_seq.load(std::memory_order_acquire);
    const std::size_t prev = g_last_flushed_rows.load(std::memory_order_relaxed);
    if (!((g_window.active || prev > 0u) && written == 0u)) {
        const std::size_t flushed = flush_ring_to_file(
            g_out_path, g_ring, g_enabled.load(std::memory_order_acquire),
            g_window, g_only_nonzero, prev);
        if (flushed > prev) g_last_flushed_rows.store(flushed, std::memory_order_relaxed);
    }
    g_flush_lock.clear(std::memory_order_release);
}

inline std::size_t summary_no_flush(char* buf, std::size_t cap) noexcept {
    if (!g_image && !g_enabled.load(std::memory_order_acquire)) return 0u;
    return format_summary(buf, cap, g_ring, g_enabled.load(std::memory_order_acquire),
                          g_window, g_only_nonzero);
}

inline std::size_t summary(char* buf, std::size_t cap) noexcept {
    const std::size_t pos = summary_no_flush(buf, cap);
    if (pos > 0u) maybe_flush_out();
    return pos;
}

inline std::size_t dump_recent(char* buf, std::size_t cap, std::size_t max_rows = 32,
                               bool only_nonzero = false) noexcept {
    if (!buf || !cap || (!g_image && !g_enabled.load(std::memory_order_acquire))) return 0u;
    maybe_flush_out();
    std::size_t pos = summary_no_flush(buf, cap);
    if (pos == 0u || max_rows == 0u) return pos;
    if (max_rows > 64u) max_rows = 64u;

    Entry rows[64]{};
    std::uint64_t total = 0;
    std::uint64_t dropped = 0;
    const std::size_t count = g_ring.snapshot_recent(rows, max_rows, only_nonzero, total, dropped);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t n = format_entry(buf + pos, cap - pos, rows[i]);
        if (n == 0u) break;
        pos += n;
    }
    return pos;
}

} // namespace v3::seed_trace

#endif // V3_PROFILE
