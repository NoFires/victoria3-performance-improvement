#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "gui_anim_pool.hpp"

namespace v3::gui_anim_pool {
namespace {

using FnPoolInsert = std::int32_t (WINAPI*)(PoolHeader* pool, const void* item);
using FnAnimMgrDtor = void (WINAPI*)(unsigned char* mgr);
using FnMtxOp = int (WINAPI*)(void* mtx);
#ifdef V3_PROFILE
using FnCreateOrGet = std::int32_t (WINAPI*)(void* widget, const void* desc,
                                             const void* a3, const void* a4, const void* a5);
using FnWidgetTeardown = void (WINAPI*)(void* widget);
#endif

// Unique 1.15.3 PE signatures (all verified cnt == 1 in .text).
constexpr char kSigPoolInsert32[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48"
    "\x89\x7c\x24\x20\x41\x55\x41\x56\x41\x57\x48\x81\xec\x40\x03\x00";
constexpr char kSigPoolInsertPat34[] =
    "\x41\x8b\x56\x74\x85\xd2\x7e\x77\x48\x63\xca\x49\x8b\x46\x68\x48"
    "\x63\x6c\x88\xfc\x8d\x42\xff\x41\x89\x46\x74\x48\x69\xdd\x08\x03\x00\x00";
constexpr char kSigAnimMgrDtor24[] =
    "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48"
    "\x8d\xb9\x58\x01\x00\x00\x33\xf6";
constexpr char kSigPoolDtor24[] =
    "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\x51\x68\x33\xff"
    "\x48\x8b\xd9\x48\x85\xd2\x74\x14";
constexpr char kSigMtxLock16[] =
    "\x33\xd2\xe9\x25\x00\x00\x00\xcc\x48\x83\xec\x28\x83\x69\x4c\x01";
constexpr char kSigMtxUnlock16[] =
    "\x48\x83\xec\x28\x83\x69\x4c\x01\x75\x11\xc7\x41\x48\xff\xff\xff";
#ifdef V3_PROFILE
constexpr char kSigCreateOrGet24[] =
    "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x53\x56\x57\x41\x54\x41"
    "\x55\x41\x56\x41\x57\x48\x81\xec";
constexpr char kSigWidgetTeardown24[] =
    "\x48\x89\x5c\x24\x18\x56\x57\x41\x56\x48\x81\xec\xa0\x00\x00\x00"
    "\x4c\x8b\xf1\x48\x8b\x81\xe8\x00";
constexpr char kSigWidgetTeardownClear11[] =
    "\x41\xc7\x86\x68\x03\x00\x00\xff\xff\xff\xff";
#endif
constexpr char kSigTailJmpPoolDtor5[] = "\xe9\xe5\x7b\xff\xff";
constexpr char kSigInsertAlloc24[] =
    "\x49\x8b\x4e\x10\x48\x69\xd6\x08\x03\x00\x00\x48\x8b\x01\x41\xb8"
    "\x08\x00\x00\x00\xff\x50\x08\x48";
constexpr char kSigInsertFree16[] =
    "\x49\x8b\x4e\x10\x48\x8b\x01\x49\x8b\x16\xff\x50\x10\x49\x89\x3e";

unsigned char* g_image = nullptr;
std::size_t g_image_size = 0;
std::atomic<bool> g_installed{false};
std::atomic<bool> g_arena_enabled{false};
FnPoolInsert g_orig_insert = nullptr;
FnAnimMgrDtor g_orig_dtor = nullptr;
FnMtxOp g_mtx_lock = nullptr;
FnMtxOp g_mtx_unlock = nullptr;
#ifdef V3_PROFILE
FnCreateOrGet g_orig_create = nullptr;
FnWidgetTeardown g_orig_teardown = nullptr;
VtableHist g_vtables{};
LARGE_INTEGER g_qpf{};
#endif

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&sig)[N]) noexcept {
    return std::memcmp(base + rva, sig, N - 1) == 0;
}

#ifdef V3_PROFILE
std::uintptr_t widget_vtable_rva(const void* widget) noexcept {
    if (!widget || !g_image || g_image_size == 0) return 0;
    const auto vt = *reinterpret_cast<const std::uintptr_t*>(widget);
    const auto base = reinterpret_cast<std::uintptr_t>(g_image);
    if (vt >= base && vt < base + g_image_size) return vt - base;
    return 0xffffffffu;
}
#endif

struct MtxUnlockGuard {
    FnMtxOp unlock;
    void* mtx;
    ~MtxUnlockGuard() {
        if (unlock && mtx) unlock(mtx);
    }
};

std::int32_t WINAPI on_pool_insert(PoolHeader* pool, const void* item) {
    if (!pool || !item || !g_mtx_lock || !g_mtx_unlock) {
        return g_orig_insert(pool, item);
    }
    const bool arena = g_arena_enabled.load(std::memory_order_relaxed);
    // Lock pool->mtx (verified recursive: AnimMgr::AnimMgr 0x38f8265 writes
    // type 0x102 = _Mtx_try | _Mtx_recursive, and 0x4411830 decrements count)
    // so data/cap/used/free_n stay coherent across attach, commit, and insert.
    if (g_mtx_lock(pool->mtx) != 0) {
        return g_orig_insert(pool, item);
    }
    MtxUnlockGuard guard{g_mtx_unlock, pool->mtx};
    bool saw_native_growth = false;
    g_registry.ensure_capacity(pool, arena, saw_native_growth);
    g_registry.stats.inserts.fetch_add(1, std::memory_order_relaxed);
#ifdef V3_PROFILE
    LARGE_INTEGER t0{}, t1{};
    if (saw_native_growth) QueryPerformanceCounter(&t0);
#endif
    const std::int32_t idx = g_orig_insert(pool, item);
#ifdef V3_PROFILE
    if (saw_native_growth) {
        QueryPerformanceCounter(&t1);
        g_registry.stats.regrows.fetch_add(1, std::memory_order_relaxed);
        if (g_qpf.QuadPart > 0 && t1.QuadPart >= t0.QuadPart) {
            const unsigned long long us = static_cast<unsigned long long>(
                (static_cast<unsigned __int128>(t1.QuadPart - t0.QuadPart) * 1000000ull) /
                static_cast<unsigned long long>(g_qpf.QuadPart));
            atomic_max(g_registry.stats.regrow_max_us, us);
        }
    }
#endif
    g_registry.record_post_insert(pool);
    return idx;
}

void WINAPI on_anim_mgr_dtor(unsigned char* mgr) {
    g_orig_dtor(mgr);
    if (mgr) {
        g_registry.detach_pool(reinterpret_cast<PoolHeader*>(mgr + kMgrPoolOff));
    }
}

#ifdef V3_PROFILE
std::int32_t WINAPI on_create_or_get(void* widget, const void* desc,
                                     const void* a3, const void* a4, const void* a5) {
    std::int32_t before = -1;
    if (widget) {
        before = *reinterpret_cast<const std::int32_t*>(
            static_cast<const unsigned char*>(widget) + kWidgetRecordIdxOff);
    }
    const std::int32_t res = g_orig_create(widget, desc, a3, a4, a5);
    if (widget && before == -1) {
        const std::int32_t after = *reinterpret_cast<const std::int32_t*>(
            static_cast<const unsigned char*>(widget) + kWidgetRecordIdxOff);
        if (after != -1) {
            g_vtables.record(widget_vtable_rva(widget), true);
        }
    }
    return res;
}

void WINAPI on_widget_teardown(void* widget) {
    std::int32_t before = -1;
    if (widget) {
        before = *reinterpret_cast<const std::int32_t*>(
            static_cast<const unsigned char*>(widget) + kWidgetRecordIdxOff);
    }
    g_orig_teardown(widget);
    if (widget && before != -1) {
        const std::int32_t after = *reinterpret_cast<const std::int32_t*>(
            static_cast<const unsigned char*>(widget) + kWidgetRecordIdxOff);
        if (after == -1) {
            g_vtables.record(widget_vtable_rva(widget), false);
        }
    }
}
#endif

} // namespace

bool prepare(unsigned char* base, std::size_t image_size, bool enable_arena) noexcept {
    g_installed.store(false, std::memory_order_relaxed);
    g_arena_enabled.store(false, std::memory_order_relaxed);
    if (!base) return true;
    g_image = base;
    g_image_size = image_size;

    char env_buf[16]{};
    const DWORD env_len = GetEnvironmentVariableA("V3PERF_GUI_ANIM_ARENA", env_buf, sizeof(env_buf));
    const bool arena_on = enable_arena &&
                          parse_arena_enabled_env((env_len > 0 && env_len < sizeof(env_buf)) ? env_buf : nullptr);

#ifndef V3_PROFILE
    // In Release, skip installing any hooks if arena is explicitly disabled.
    if (!arena_on) return true;
#else
    QueryPerformanceFrequency(&g_qpf);
#endif

    // Verify all 1.15.3 PE signatures fail-closed (stay disabled, return true).
    if (!matches(base, kRvaPoolInsert, kSigPoolInsert32) ||
        !matches(base, kRvaPoolInsert + 0x58u, kSigPoolInsertPat34) ||
        !matches(base, 0x3956a95u, kSigInsertAlloc24) ||
        !matches(base, 0x3956b2bu, kSigInsertFree16) ||
        !matches(base, kRvaAnimMgrDtor, kSigAnimMgrDtor24) ||
        !matches(base, 0x3904fd6u, kSigTailJmpPoolDtor5) ||
        !matches(base, kRvaPoolDtor, kSigPoolDtor24) ||
        !matches(base, kRvaMtxLock, kSigMtxLock16) ||
        !matches(base, kRvaMtxUnlock, kSigMtxUnlock16)) {
        return true;
    }
#ifdef V3_PROFILE
    if (!matches(base, kRvaCreateOrGet, kSigCreateOrGet24) ||
        !matches(base, kRvaWidgetTeardown, kSigWidgetTeardown24) ||
        !matches(base, 0x39411bbu, kSigWidgetTeardownClear11)) {
        return true;
    }
#endif

    g_mtx_lock = reinterpret_cast<FnMtxOp>(base + kRvaMtxLock);
    g_mtx_unlock = reinterpret_cast<FnMtxOp>(base + kRvaMtxUnlock);

    unsigned char* hooked[4]{};
    unsigned count = 0;
    auto add_hook = [&](std::uintptr_t rva, void* detour, void** orig) noexcept {
        if (MH_CreateHook(base + rva, detour, orig) != MH_OK) return false;
        hooked[count++] = base + rva;
        return true;
    };

    bool ok = add_hook(kRvaPoolInsert, reinterpret_cast<void*>(on_pool_insert),
                       reinterpret_cast<void**>(&g_orig_insert)) &&
              add_hook(kRvaAnimMgrDtor, reinterpret_cast<void*>(on_anim_mgr_dtor),
                       reinterpret_cast<void**>(&g_orig_dtor));
#ifdef V3_PROFILE
    if (ok) {
        ok = add_hook(kRvaCreateOrGet, reinterpret_cast<void*>(on_create_or_get),
                      reinterpret_cast<void**>(&g_orig_create)) &&
             add_hook(kRvaWidgetTeardown, reinterpret_cast<void*>(on_widget_teardown),
                      reinterpret_cast<void**>(&g_orig_teardown));
    }
#endif
    if (!ok) {
        while (count > 0) MH_RemoveHook(hooked[--count]);
        g_orig_insert = nullptr;
        g_orig_dtor = nullptr;
#ifdef V3_PROFILE
        g_orig_create = nullptr;
        g_orig_teardown = nullptr;
#endif
        return true;
    }
    g_arena_enabled.store(arena_on, std::memory_order_release);
    g_installed.store(true, std::memory_order_release);
    return true;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!buf || cap == 0) return 0;
    buf[0] = '\0';

    unsigned long long cur_committed = 0;
    long long live_sum = 0;
    long long used_sum = 0;
    long long free_sum = 0;
    long long peak_live_sum = 0;
    unsigned active_arenas = 0;
    bool lock_busy = false;
    // Non-blocking try-lock avoids deadlocking DllMain(DLL_PROCESS_DETACH) if a
    // terminated worker thread was holding g_registry.lock exclusively.
    if (TryAcquireSRWLockShared(&g_registry.lock)) {
        for (std::size_t i = 0; i < kMaxPools; ++i) {
            const ArenaPoolSlot& s = g_registry.slots[i];
            peak_live_sum += s.peak_live;
            if (!s.pool) continue;
            if (s.active) {
                ++active_arenas;
                cur_committed += s.committed_bytes;
            }
            used_sum += s.last_used;
            free_sum += s.last_free_n;
            if (s.last_used >= s.last_free_n) live_sum += (s.last_used - s.last_free_n);
        }
        ReleaseSRWLockShared(&g_registry.lock);
    } else {
        lock_busy = true;
    }

    const unsigned long long peak_mb =
        g_registry.stats.committed_peak_bytes.load(std::memory_order_relaxed) >> 20;
    int n = std::snprintf(
        buf, cap,
        "[gui_anim_pool] installed=%u arena=%u active=%u pools=%llu attached=%llu released=%llu "
        "live=%lld used=%lld free=%lld peak_live=%lld commit_mib=%llu peak_commit_mib=%llu "
        "commits=%llu fb_res=%llu fb_com=%llu fb_cap=%llu inserts=%llu regrows=%llu regrow_max_us=%llu%s",
        g_installed.load(std::memory_order_relaxed) ? 1u : 0u,
        g_arena_enabled.load(std::memory_order_relaxed) ? 1u : 0u,
        active_arenas,
        g_registry.stats.pools_seen.load(std::memory_order_relaxed),
        g_registry.stats.arenas_attached.load(std::memory_order_relaxed),
        g_registry.stats.arenas_released.load(std::memory_order_relaxed),
        live_sum, used_sum, free_sum, peak_live_sum,
        cur_committed >> 20, peak_mb,
        g_registry.stats.commit_calls.load(std::memory_order_relaxed),
        g_registry.stats.fallback_reserve.load(std::memory_order_relaxed),
        g_registry.stats.fallback_commit.load(std::memory_order_relaxed),
        g_registry.stats.fallback_cap.load(std::memory_order_relaxed),
        g_registry.stats.inserts.load(std::memory_order_relaxed),
        g_registry.stats.regrows.load(std::memory_order_relaxed),
        g_registry.stats.regrow_max_us.load(std::memory_order_relaxed),
        lock_busy ? " stats_busy=1" : "");
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    std::size_t off = static_cast<std::size_t>(n);

#ifdef V3_PROFILE
    VtableEntry top[5]{};
    const std::size_t k = g_vtables.top_live(top, 5);
    int m = std::snprintf(
        buf + off, cap - off,
        " w_created=%llu w_torn=%llu vt_ovf=%llu",
        g_vtables.created_total.load(std::memory_order_relaxed),
        g_vtables.torn_down_total.load(std::memory_order_relaxed),
        g_vtables.overflow.load(std::memory_order_relaxed));
    if (m <= 0 || static_cast<std::size_t>(m) >= cap - off) {
        buf[0] = '\0';
        return 0;
    }
    off += static_cast<std::size_t>(m);
    for (std::size_t i = 0; i < k; ++i) {
        m = std::snprintf(
            buf + off, cap - off, " vt%zu=0x%llx:%lld",
            i, static_cast<unsigned long long>(top[i].rva),
            static_cast<long long>(top[i].created - top[i].torn_down));
        if (m <= 0 || static_cast<std::size_t>(m) >= cap - off) {
            buf[0] = '\0';
            return 0;
        }
        off += static_cast<std::size_t>(m);
    }
#endif
    if (off + 1 >= cap) {
        buf[0] = '\0';
        return 0;
    }
    buf[off++] = '\n';
    buf[off] = '\0';
    return off;
}

} // namespace v3::gui_anim_pool
