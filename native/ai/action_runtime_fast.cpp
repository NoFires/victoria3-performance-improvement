#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include "action_batch.hpp"
#include "action_runtime_fast.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::action_runtime_fast {
namespace {

using action_batch::Byte;
using action_batch::Layout;
using action_batch::Mask;
using action_batch::Slot;
using action_batch::State;
using action_batch::cpu_table;
using action_batch::dispatch;
using action_batch::eligible;
using action_batch::fits;
using action_batch::limit;
using action_batch::phase_of;
using action_batch::select;

using PeriodFn = int (WINAPI*)(const Byte*);
constexpr unsigned kStride = 24u;
constexpr std::size_t kSlotCount = 16u;

CollectFn g_original = nullptr;
PeriodFn g_period = nullptr;
Byte* g_image = nullptr;
std::uintptr_t g_image_base = 0;
DWORD g_tls_active = TLS_OUT_OF_INDEXES;
bool g_enabled = false;
std::atomic<int> g_error{0};
Slot g_slots[kSlotCount]{};

#ifdef V3_PROFILE
using Count = std::atomic<unsigned long long>;
Count g_batches{0};
Count g_actions{0};
Count g_cold{0};
Count g_capacity{0};
Count g_refused{0};
Count g_calls[2]{};
Count g_applied[2]{};
Count g_selected[2]{};
#endif

template <class T>
inline T read_u(const Byte* ptr, unsigned off) noexcept {
    T value{};
    std::memcpy(&value, ptr + off, sizeof(value));
    return value;
}

template <class T>
inline void write_u(Byte* ptr, std::size_t off, T value) noexcept {
    std::memcpy(ptr + off, &value, sizeof(value));
}

inline unsigned role() noexcept {
    return __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_ACQUIRE);
}

inline int access() noexcept {
    return __atomic_load_n(reinterpret_cast<int*>(g_image + kRvaInitAccess), __ATOMIC_ACQUIRE);
}

bool read_env(const char* name, char* out, DWORD cap) noexcept {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const DWORD n = GetEnvironmentVariableA(name, out, cap);
    if (n == 0u || n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

// Match the complete sequence of IDs and owner links on every call. Published
// tables contain no game addresses or dynamic periods.
const Slot* find_slot(const Byte* data, unsigned count, const Byte* owner) noexcept {
    for (Slot& s : g_slots) {
        const auto state = s.state.load(std::memory_order_acquire);
        if (state == State::empty) {
            Layout key{};
            for (unsigned i = 0; i < count; ++i) {
                if (!key.append(read_u<unsigned>(data + i * kStride, 12u)) ||
                    read_u<const Byte*>(data + i * kStride, 16u) != owner) {
#ifdef V3_PROFILE
                    g_refused.fetch_add(1u, std::memory_order_relaxed);
#endif
                    return nullptr;
                }
            }
            if (s.claim()) {
                s.submit(key);
                cpu_table(key.input, s.table);
                if (!s.finish(true)) {
                    g_error.store(-3, std::memory_order_release);
                    return nullptr;
                }
#ifdef V3_PROFILE
                g_batches.fetch_add(1u, std::memory_order_relaxed);
                g_actions.fetch_add(key.count, std::memory_order_relaxed);
#endif
                return &s;
            }
#ifdef V3_PROFILE
            g_cold.fetch_add(1u, std::memory_order_relaxed);
#endif
            return nullptr;
        }
        if (state == State::filling) {
#ifdef V3_PROFILE
            g_cold.fetch_add(1u, std::memory_order_relaxed);
#endif
            return nullptr;
        }
        if (state == State::failed || s.layout.count != count) continue;
        unsigned i = 0;
        while (i < count &&
               read_u<unsigned>(data + i * kStride, 12u) == s.layout.ids[i] &&
               read_u<const Byte*>(data + i * kStride, 16u) == owner) {
            ++i;
        }
        if (i != count) continue;
        if (state == State::ready) return &s;
#ifdef V3_PROFILE
        g_cold.fetch_add(1u, std::memory_order_relaxed);
#endif
        return nullptr;
    }
#ifdef V3_PROFILE
    g_refused.fetch_add(1u, std::memory_order_relaxed);
#endif
    return nullptr;
}

struct TlsActiveGuard {
    DWORD slot;
    explicit TlsActiveGuard(DWORD s) noexcept : slot(s) {
        TlsSetValue(slot, reinterpret_cast<void*>(std::uintptr_t{1}));
    }
    ~TlsActiveGuard() noexcept {
        TlsSetValue(slot, nullptr);
    }
    TlsActiveGuard(const TlsActiveGuard&) = delete;
    TlsActiveGuard& operator=(const TlsActiveGuard&) = delete;
};

void WINAPI on_167e0f0(const Byte* ai, Byte* ptrs, Byte* ids, int tick) {
    const std::uintptr_t caller_rva =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - g_image_base;
    collect_or_orig(ai, ptrs, ids, tick, caller_rva, g_original);
}

bool verify_signatures(const Byte* base) noexcept {
    return std::memcmp(
               base + kRvaCollect,
               "\x44\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x53\x55\x56\x57\x41\x54\x41\x55\x48\x83\xec\x38\x48\x8b",
               24) == 0 &&
           std::memcmp(
               base + kRvaNavySite,
               "\x48\x8d\x54\x24\x50\xe8\x9b\x22\x02\x00\x48\x8b\x4c\x24\x50\x48\x63\x44\x24\x5c\x4c\x8d\x04\xc1",
               24) == 0 &&
           std::memcmp(
               base + kRvaNavyFilter,
               "\x48\x8b\x01\x8b\x50\x0c\x83\xfa\x16\x75\x06\x41\x0f\xb6\xf7\xeb\x0b\x40\x0f\xb6\xff\x83\xfa\x26",
               24) == 0 &&
           std::memcmp(
               base + kRvaGeneralSite,
               "\x4c\x8d\x46\x28\x45\x8b\xcf\x48\x8d\x56\x10\xe8\x8b\x1b\x02\x00\x48\x83\xc3\x08\x48\x3b\xdf\x75",
               24) == 0 &&
           std::memcmp(
               base + kRvaCollectLoop,
               "\x48\x8b\xce\xe8\x20\xc5\xf9\xff\x44\x8b\xc0\x41\x8b\x45\x50\x03\xc5\xff\xc5\x03\xc3\x99\x41\xf7",
               24) == 0 &&
           std::memcmp(
               base + kRvaCollectIdPush,
               "\x8b\x46\x08\x48\x8d\x54\x24\x70\x48\x8b\x8c\x24\x80\x00\x00\x00\x89\x44\x24\x70\xe8\x4d\x80\x0b",
               24) == 0 &&
           std::memcmp(
               base + kRvaPeriod,
               "\x48\x89\x5c\x24\x18\x48\x89\x6c\x24\x20\x56\x57\x41\x56\x48\x81\xec\xb0\x00\x00\x00\x48\x8b\xd9",
               24) == 0 &&
           std::memcmp(
               base + kRvaPeriodSwitch,
               "\x48\x63\x4b\x0c\x83\xf9\x3a\x0f\x87\xb1\x02\x00\x00\x48\x8d\x05\x11\x59\x9e\xfe\x0f\xb6\x8c\x08",
               24) == 0 &&
           std::memcmp(
               base + kRvaPeriodDynA,
               "\x48\x8b\x43\x10\x8b\x48\x48\x89\x8c\x24\xd0\x00\x00\x00\x48\x8d\x8c\x24\xd0\x00\x00\x00\xe8\xfc",
               24) == 0 &&
           std::memcmp(
               base + kRvaPeriodDynB,
               "\x48\x8b\x43\x10\x8b\x48\x48\x89\x8c\x24\xd0\x00\x00\x00\x48\x8d\x8c\x24\xd0\x00\x00\x00\xe8\xb0",
               24) == 0 &&
           std::memcmp(
               base + kRvaPeriodJumpTable,
               "\x99\xa9\x61\x01\x4f\xa7\x61\x01\x9b\xa7\x61\x01\x03\xa7\x61\x01\xbd\xa8\x61\x01\x65\xa7\x61\x01\xb1\xa7\x61\x01\xf4\xa8\x61\x01\xa6\xa7\x61\x01\x5a\xa7\x61\x01\x19\xa7\x61\x01\x0e\xa7\x61\x01",
               48) == 0 &&
           std::memcmp(base + kRvaPeriodDispatch, dispatch, sizeof(dispatch)) == 0;
}

} // namespace

bool try_collect(const Byte* ai, Byte* ptrs, Byte* ids, int tick,
                 std::uintptr_t caller_rva) noexcept {
    if (!g_enabled || !g_image || !ai || !ptrs || !ids ||
        g_tls_active == TLS_OUT_OF_INDEXES || g_error.load(std::memory_order_relaxed) != 0) {
        return false;
    }
    if (!eligible(role(), caller_rva, false, access())) return false;
    if (TlsGetValue(g_tls_active) != nullptr) return false;
    TlsActiveGuard active_guard(g_tls_active);

    const auto generation = session_reset::generation();
    const bool navy = caller_rva == kRvaNavyRet;
#ifdef V3_PROFILE
    g_calls[navy].fetch_add(1u, std::memory_order_relaxed);
#endif
    const auto* const data = read_u<const Byte*>(ai, 0xf0u);
    const int n = read_u<int>(ai, 0xfcu);
    if (!data || n <= 0 || static_cast<unsigned>(n) > limit) {
#ifdef V3_PROFILE
        g_refused.fetch_add(1u, std::memory_order_relaxed);
#endif
        return false;
    }
    const auto count_u = static_cast<unsigned>(n);
    const int phase = phase_of(read_u<std::uint32_t>(ai, 0x50u), static_cast<std::uint32_t>(tick), count_u);
    const int first = read_u<int>(ptrs, 12u);
    const int second = read_u<int>(ids, 12u);
    if (phase < 0 || !fits(n, read_u<int>(ai, 0xf8u), 0u) ||
        !fits(first, read_u<int>(ptrs, 8u), 0u) ||
        !fits(second, read_u<int>(ids, 8u), 0u) ||
        (navy && (first != 0 || second != 0)) ||
        !read_u<const Byte*>(g_image, kRvaPoolA) ||
        !read_u<const Byte*>(g_image, kRvaPoolB)) {
#ifdef V3_PROFILE
        g_refused.fetch_add(1u, std::memory_order_relaxed);
#endif
        return false;
    }

    const Slot* const s = find_slot(data, count_u, ai);
    if (!s) return false;

    Mask due{};
    if (!select(s->layout, s->table.rows[phase], navy,
                [&](unsigned i) noexcept { return g_period(data + i * kStride); }, due) ||
        role() > 2u || !access() || generation != session_reset::generation()) {
#ifdef V3_PROFILE
        g_refused.fetch_add(1u, std::memory_order_relaxed);
#endif
        return false;
    }

    const unsigned count = static_cast<unsigned>(std::popcount(due));
    Byte* const p = read_u<Byte*>(ptrs, 0u);
    Byte* const v = read_u<Byte*>(ids, 0u);
    if (!fits(first, read_u<int>(ptrs, 8u), count) ||
        (!navy && !fits(second, read_u<int>(ids, 8u), count)) ||
        (count != 0u && (!p || (!navy && !v)))) {
#ifdef V3_PROFILE
        g_capacity.fetch_add(1u, std::memory_order_relaxed);
#endif
        return false;
    }

    // No failure path after the first write. The navy caller resets and discards
    // its temporary second vector without consuming its contents.
    for (unsigned j = 0; due; ++j, due &= due - 1u) {
        const auto* const a = data + static_cast<unsigned>(std::countr_zero(due)) * kStride;
        write_u(p, (static_cast<std::size_t>(first) + j) * 8u, a);
        if (!navy) {
            write_u(v, (static_cast<std::size_t>(second) + j) * 4u, read_u<unsigned>(a, 8u));
        }
    }
    write_u(ptrs, 12u, first + static_cast<int>(count));
    if (!navy) {
        write_u(ids, 12u, second + static_cast<int>(count));
    }
#ifdef V3_PROFILE
    g_applied[navy].fetch_add(1u, std::memory_order_relaxed);
    g_selected[navy].fetch_add(count, std::memory_order_relaxed);
#endif
    return true;
}

void collect_or_orig(const Byte* ai, Byte* ptrs, Byte* ids, int tick,
                     std::uintptr_t caller_rva, CollectFn orig) noexcept {
    if (!try_collect(ai, ptrs, ids, tick, caller_rva) && orig) {
        orig(ai, ptrs, ids, tick);
    }
}

bool prepare(Byte* base, bool enable, bool install_hook) noexcept {
    g_image = base;
    g_image_base = reinterpret_cast<std::uintptr_t>(base);
    g_enabled = false;
    g_original = nullptr;
    g_period = nullptr;
    g_error.store(0, std::memory_order_relaxed);
    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_AI_ACTION_BATCH", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }

    if (!verify_signatures(base)) return true;

    if (g_tls_active == TLS_OUT_OF_INDEXES) {
        g_tls_active = TlsAlloc();
        if (g_tls_active == TLS_OUT_OF_INDEXES) return true;
    }

    g_period = reinterpret_cast<PeriodFn>(base + kRvaPeriod);
    if (install_hook) {
        if (MH_CreateHook(base + kRvaCollect,
                          reinterpret_cast<void*>(&on_167e0f0),
                          reinterpret_cast<void**>(&g_original)) != MH_OK) {
            g_original = nullptr;
            g_period = nullptr;
            return true;
        }
    }
    g_enabled = true;
    return true;
}

#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_batches.load(std::memory_order_relaxed),
        g_actions.load(std::memory_order_relaxed),
        g_cold.load(std::memory_order_relaxed),
        g_capacity.load(std::memory_order_relaxed),
        g_refused.load(std::memory_order_relaxed),
        g_calls[0].load(std::memory_order_relaxed),
        g_calls[1].load(std::memory_order_relaxed),
        g_applied[0].load(std::memory_order_relaxed),
        g_applied[1].load(std::memory_order_relaxed),
        g_selected[0].load(std::memory_order_relaxed),
        g_selected[1].load(std::memory_order_relaxed),
        g_error.load(std::memory_order_relaxed));
}
#endif

} // namespace v3::action_runtime_fast
