#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "state_trades_soa.hpp"

namespace v3::state_trades_soa {
namespace {

using UpdateCapUsedFn = void (WINAPI*)(unsigned char*);

UpdateCapUsedFn orig_dd7670 = nullptr;
unsigned char* g_image = nullptr;
bool g_enabled = false;
bool g_shadow = false;
std::atomic<std::uint8_t> g_tripped{0};
std::atomic<unsigned long long> g_calls{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
std::atomic<std::uint32_t> g_first_diff_mask{0};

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

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline std::uint8_t role() noexcept {
    return __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_ACQUIRE);
}

void WINAPI on_dd7670(unsigned char* state) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(g_image));
    const bool tripped = g_tripped.load(std::memory_order_relaxed) != 0u;
    if (!gate_dd7670(g_enabled, tripped, role(), ret_rva, state)) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        orig_dd7670(state);
        return;
    }

    std::int32_t fast_used = 0;
    if (!compute_dd5b80_zero_rdx(state, fast_used)) {
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        orig_dd7670(state);
        return;
    }

    if (__builtin_expect(g_shadow, 0)) {
        std::int32_t fast_cap = 0;
        std::memcpy(&fast_cap, state + kStateTradeCapOff, sizeof(fast_cap));
        orig_dd7670(state);
        std::int32_t ref_cap = 0;
        std::int32_t ref_used = 0;
        std::memcpy(&ref_cap, state + kStateTradeCapOff, sizeof(ref_cap));
        std::memcpy(&ref_used, state + kStateTradeUsedOff, sizeof(ref_used));

        const std::uint32_t diff = compare_cap_used(fast_cap, fast_used, ref_cap, ref_used);
        g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
        if (diff != 0u) {
            std::uint32_t expected_zero = 0u;
            g_first_diff_mask.compare_exchange_strong(expected_zero, diff,
                                                      std::memory_order_acq_rel);
            g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
            g_tripped.store(1u, std::memory_order_release);
        }
        g_calls.fetch_add(1u, std::memory_order_relaxed);
        return;
    }

    // batch1 (0xdd70b0) already computed [state+0x1dd0], and 0xdd5320 reads zero trade fields.
    std::memcpy(state + kStateTradeUsedOff, &fast_used, sizeof(fast_used));
    g_calls.fetch_add(1u, std::memory_order_relaxed);
}

} // namespace

bool prepare(unsigned char* base, bool enable) {
    g_image = base;
    g_enabled = false;
    g_shadow = false;
    g_tripped.store(0u, std::memory_order_relaxed);
    g_calls.store(0ULL, std::memory_order_relaxed);
    g_fallbacks.store(0ULL, std::memory_order_relaxed);
    g_shadow_checked.store(0ULL, std::memory_order_relaxed);
    g_shadow_mismatches.store(0ULL, std::memory_order_relaxed);
    g_first_diff_mask.store(0u, std::memory_order_relaxed);
    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_STATE_TRADES_SOA", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    if (read_env("V3PERF_STATE_TRADES_SOA_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }

    // Graceful degradation: any signature or hook mismatch keeps native 0xdd7670 intact.
    if (!matches(base, kRvaUpdateCapAndUsed, kSigDd7670) ||
        !matches(base, kRvaCalcTradeUsed, kSigDd5b80) ||
        !matches(base, kRvaBatch1CapCall, kSigBatch1CapCall) ||
        !matches(base, kRvaSerialCapCall, kSigSerialCapCall)) {
        return true;
    }

    void* orig = nullptr;
    if (MH_CreateHook(base + kRvaUpdateCapAndUsed, reinterpret_cast<void*>(&on_dd7670), &orig) != MH_OK) {
        return true;
    }
    orig_dd7670 = reinterpret_cast<UpdateCapUsedFn>(orig);
    g_enabled = true;
    return true;
}

std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_tripped.load(std::memory_order_relaxed),
        g_calls.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed),
        g_first_diff_mask.load(std::memory_order_relaxed));
}

} // namespace v3::state_trades_soa
