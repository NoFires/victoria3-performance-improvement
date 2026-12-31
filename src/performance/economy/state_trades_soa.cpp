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
using PackMapsFn = void* (WINAPI*)(unsigned char*, unsigned char*,
                                   const void*, const void*,
                                   const void*, const void*,
                                   const void*, const void*);
using Init8MapsFn = void* (WINAPI*)(unsigned char*);
using Destroy8MapsFn = void (WINAPI*)(unsigned char*);
using CopyMapFn = void (WINAPI*)(unsigned char*, const void*);
using SubAssignMapFn = unsigned char* (WINAPI*)(unsigned char*, const unsigned char*);
using RtlDllShutdownFn = BOOLEAN (NTAPI*)();

UpdateCapUsedFn orig_dd7670 = nullptr;
PackMapsFn orig_da5940 = nullptr;
Init8MapsFn orig_8a2b40 = nullptr;
Destroy8MapsFn orig_8a2ce0 = nullptr;
CopyMapFn fn_91b6e0 = nullptr;

unsigned char* g_image = nullptr;
bool g_enabled = false;
bool g_pack_enabled = false;
bool g_shadow = false;
std::atomic<DWORD> g_fls_slot{FLS_OUT_OF_INDEXES};
std::atomic<std::uint8_t> g_tripped{0};
std::atomic<unsigned long long> g_calls{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
std::atomic<std::uint32_t> g_first_diff_mask{0};
std::atomic<unsigned long long> g_pack_hits{0};
std::atomic<unsigned long long> g_pack_fallbacks{0};

bool is_process_terminating() noexcept {
    static RtlDllShutdownFn fn = []() noexcept -> RtlDllShutdownFn {
        const FARPROC proc =
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress");
        RtlDllShutdownFn out = nullptr;
        static_assert(sizeof(out) == sizeof(proc));
        std::memcpy(&out, &proc, sizeof(out));
        return out;
    }();
    return fn != nullptr && fn() != 0;
}

VOID WINAPI worker_dtor(PVOID ptr) {
    auto* pool = static_cast<PackFramePool*>(ptr);
    if (!pool) return;
    if (is_process_terminating()) return;
    if (orig_8a2ce0 != nullptr) {
        for (auto& f : pool->frames) {
            if (f.inited && f.active_out == nullptr) {
                orig_8a2ce0(f.buf);
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, pool);
}

PackFramePool* peek_worker() noexcept {
    const DWORD slot = g_fls_slot.load(std::memory_order_acquire);
    if (slot == FLS_OUT_OF_INDEXES) return nullptr;
    return static_cast<PackFramePool*>(FlsGetValue(slot));
}

PackFramePool* get_or_create_worker() noexcept {
    const DWORD slot = g_fls_slot.load(std::memory_order_acquire);
    if (slot == FLS_OUT_OF_INDEXES) return nullptr;
    auto* pool = static_cast<PackFramePool*>(FlsGetValue(slot));
    if (pool) return pool;
    pool = static_cast<PackFramePool*>(
        HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(PackFramePool)));
    if (!pool) return nullptr;
    if (!FlsSetValue(slot, pool)) {
        HeapFree(GetProcessHeap(), 0, pool);
        return nullptr;
    }
    return pool;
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

void* WINAPI on_da5940(unsigned char* self,
                       unsigned char* out,
                       const void* arg3_r8,
                       const void* arg4_r9,
                       const void* arg5,
                       const void* arg6,
                       const void* arg7,
                       const void* arg8) {
    const auto ret_rva = static_cast<std::uintptr_t>(
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) -
        reinterpret_cast<std::uintptr_t>(g_image));
    const bool tripped = g_tripped.load(std::memory_order_relaxed) != 0u;
    volatile std::uintptr_t sp_anchor = 0u;
    const std::uintptr_t cur_sp = reinterpret_cast<std::uintptr_t>(&sp_anchor);
    if (!gate_da5940(g_pack_enabled, tripped, role(), ret_rva,
                     self, out, arg3_r8, arg4_r9, arg5, arg6, arg7, arg8)) {
        if (auto* pool = peek_worker()) pool->reap_stale(cur_sp, out);
        g_pack_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_da5940(self, out, arg3_r8, arg4_r9, arg5, arg6, arg7, arg8);
    }

    PackFramePool* pool = get_or_create_worker();
    if (!pool) {
        g_pack_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_da5940(self, out, arg3_r8, arg4_r9, arg5, arg6, arg7, arg8);
    }

    PackFrame* frame = pool->acquire_free(cur_sp, out);
    if (!frame) {
        g_pack_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        return orig_da5940(self, out, arg3_r8, arg4_r9, arg5, arg6, arg7, arg8);
    }

    // Call through g_image + kRvaSubAssignMap so goods_price_fast AVX2/SSE2 hook chains automatically.
    auto fn_sub_assign = reinterpret_cast<SubAssignMapFn>(g_image + kRvaSubAssignMap);
    pool->fill_frame(*frame, self, arg3_r8, arg4_r9, arg5, arg6, arg7, arg8,
                     orig_8a2b40, fn_91b6e0, fn_sub_assign);

    if (__builtin_expect(g_shadow, 0)) {
        alignas(16) unsigned char ref_buf[kPackedMapsSize]{};
        orig_da5940(self, ref_buf, arg3_r8, arg4_r9, arg5, arg6, arg7, arg8);
        const bool ok = compare_packed_8maps(frame->buf, ref_buf);
        g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
        if (!ok) {
            std::uint32_t expected_zero = 0u;
            g_first_diff_mask.compare_exchange_strong(expected_zero, kDiffPackMaps,
                                                      std::memory_order_acq_rel);
            g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
            g_tripped.store(1u, std::memory_order_release);
            // Hand ref_buf directly to caller so 0xda6033 releases it naturally.
            frame->active_out = nullptr;
            std::memcpy(out, ref_buf, kPackedMapsSize);
            g_pack_fallbacks.fetch_add(1u, std::memory_order_relaxed);
            return out;
        }
        orig_8a2ce0(ref_buf);
    }

    frame->publish();
    g_pack_hits.fetch_add(1u, std::memory_order_relaxed);
    return out;
}

void WINAPI on_8a2ce0(unsigned char* maps) {
    // Do not filter ret_rva so serial 0xda6038, parallel 0xde1b8f, and MSVC EH unwind funclets recycle active frames.
    if (maps) {
        PackFramePool* pool = peek_worker();
        if (pool && pool->try_release(maps)) {
            return;
        }
    }
    orig_8a2ce0(maps);
}

} // namespace

bool prepare(unsigned char* base, bool enable) {
    g_image = base;
    g_enabled = false;
    g_pack_enabled = false;
    g_shadow = false;
    g_tripped.store(0u, std::memory_order_relaxed);
    g_calls.store(0ULL, std::memory_order_relaxed);
    g_fallbacks.store(0ULL, std::memory_order_relaxed);
    g_shadow_checked.store(0ULL, std::memory_order_relaxed);
    g_shadow_mismatches.store(0ULL, std::memory_order_relaxed);
    g_first_diff_mask.store(0u, std::memory_order_relaxed);
    g_pack_hits.store(0ULL, std::memory_order_relaxed);
    g_pack_fallbacks.store(0ULL, std::memory_order_relaxed);
    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_STATE_TRADES_SOA", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    if (read_env("V3PERF_STATE_TRADES_SOA_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }

    // Phase 1: graceful degradation keeps native 0xdd7670 intact on mismatch.
    if (matches(base, kRvaUpdateCapAndUsed, kSigDd7670) &&
        matches(base, kRvaCalcTradeUsed, kSigDd5b80) &&
        matches(base, kRvaBatch1CapCall, kSigBatch1CapCall) &&
        matches(base, kRvaSerialCapCall, kSigSerialCapCall)) {
        void* orig = nullptr;
        if (MH_CreateHook(base + kRvaUpdateCapAndUsed, reinterpret_cast<void*>(&on_dd7670), &orig) == MH_OK) {
            orig_dd7670 = reinterpret_cast<UpdateCapUsedFn>(orig);
            g_enabled = true;
        }
    }

    // Phase 2: optional sub-switch V3PERF_STATE_TRADES_PACK=0 disables only pack pool.
    if (read_env("V3PERF_STATE_TRADES_PACK", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }

    // Check before hooks are enabled, including builds without goods_price_fast.
    if (!matches(base, kRvaPackMaps, kSigDa5940) ||
        !matches(base, kRvaPackCallSite, kSigPackCallSite) ||
        !matches(base, kRvaParallelPackCallSite, kSigParallelPackCallSite) ||
        !matches(base, kRvaInit8Maps, kSig8a2b40) ||
        !matches(base, kRvaDestroy8Maps, kSig8a2ce0) ||
        !matches(base, kRvaDestroyCallSite, kSigDestroyCallSite) ||
        !matches(base, kRvaParallelDestroyCallSite, kSigParallelDestroyCallSite) ||
        !matches(base, kRvaCopyMap, kSig91b6e0) ||
        !matches(base, kRvaSubAssignMap, kSig148b170)) {
        return true;
    }

    DWORD fls = g_fls_slot.load(std::memory_order_relaxed);
    if (fls == FLS_OUT_OF_INDEXES) {
        fls = FlsAlloc(worker_dtor);
        if (fls == FLS_OUT_OF_INDEXES) return true;
        g_fls_slot.store(fls, std::memory_order_release);
    }

    orig_8a2b40 = reinterpret_cast<Init8MapsFn>(base + kRvaInit8Maps);
    fn_91b6e0 = reinterpret_cast<CopyMapFn>(base + kRvaCopyMap);

    void* orig_pack = nullptr;
    if (MH_CreateHook(base + kRvaPackMaps, reinterpret_cast<void*>(&on_da5940), &orig_pack) != MH_OK) {
        return true;
    }
    void* orig_destroy = nullptr;
    if (MH_CreateHook(base + kRvaDestroy8Maps, reinterpret_cast<void*>(&on_8a2ce0), &orig_destroy) != MH_OK) {
        MH_RemoveHook(base + kRvaPackMaps);
        return true;
    }
    orig_da5940 = reinterpret_cast<PackMapsFn>(orig_pack);
    orig_8a2ce0 = reinterpret_cast<Destroy8MapsFn>(orig_destroy);
    g_pack_enabled = true;
    return true;
}

std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        (g_enabled || g_pack_enabled) ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_tripped.load(std::memory_order_relaxed),
        g_calls.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed),
        g_first_diff_mask.load(std::memory_order_relaxed),
        g_pack_hits.load(std::memory_order_relaxed),
        g_pack_fallbacks.load(std::memory_order_relaxed));
}

} // namespace v3::state_trades_soa
