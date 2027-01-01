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
#include <new>
#include <type_traits>
#include "invest_stage2_fast.hpp"

namespace v3::invest_stage2_fast {
namespace {

using Stage2Fn = std::uintptr_t (WINAPI*)(void*, std::int32_t);
static_assert(std::is_same_v<Stage2Fn, Stage2OrigFn>);
using Stage2ParFn = void (WINAPI*)(const Stage2Ctx*, const Stage2Payload*,
                                   void*, void*, const Stage2Meta*);
using Stage2ItemFn = void (WINAPI*)(void*, const void*, void*, std::int32_t, std::int32_t);
using Stage2FinishFn = std::uintptr_t (WINAPI*)(void*);

Stage2Fn orig_167fca0 = nullptr;
Stage2ParFn fn_16bc650 = nullptr;
Stage2ItemFn fn_167f6b0 = nullptr;
Stage2FinishFn fn_1681e50 = nullptr;

unsigned char* g_image = nullptr;
bool g_enabled = false;
bool g_hooked = false;
std::int32_t g_inline_max = kDefaultInlineMax;
DWORD g_fls_index = FLS_OUT_OF_INDEXES;

#ifdef V3_PROFILE
std::atomic<unsigned long long> g_buckets[5]{};
std::atomic<unsigned long long> g_inline_calls{0};
std::atomic<unsigned long long> g_par_calls{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_non_mode2{0};
std::atomic<unsigned long long> g_scratch_grows{0};
std::atomic<unsigned long long> g_matched_total{0};
std::atomic<unsigned long long> g_scanned_total{0};
#endif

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

VOID WINAPI fls_scratch_dtor(PVOID ptr) {
    auto* const s = static_cast<ScratchState*>(ptr);
    if (!s) return;
    HANDLE const heap = GetProcessHeap();
    if (s->heap_owned && s->vec.data) {
        HeapFree(heap, 0, s->vec.data);
    }
    delete s;
}

ScratchState* get_scratch() noexcept {
    if (g_fls_index == FLS_OUT_OF_INDEXES) return nullptr;
    auto* s = static_cast<ScratchState*>(FlsGetValue(g_fls_index));
    if (s) return s;
    s = new (std::nothrow) ScratchState{};
    if (!s) return nullptr;
    init_scratch(*s);
    if (!FlsSetValue(g_fls_index, s)) {
        delete s;
        return nullptr;
    }
    return s;
}

bool grow_scratch_heap(ScratchState& s, std::int32_t new_cap) noexcept {
    if (new_cap <= s.vec.cap || new_cap > kMaxScratchCap) return false;
    const std::size_t bytes = static_cast<std::size_t>(new_cap) * sizeof(void*);
    HANDLE const heap = GetProcessHeap();
    if (!s.heap_owned) {
        auto* const buf = static_cast<void**>(HeapAlloc(heap, 0, bytes));
        if (!buf) return false;
        std::memcpy(buf, s.inline_slots, static_cast<std::size_t>(s.vec.cap) * sizeof(void*));
        s.vec.data = buf;
        s.vec.cap = new_cap;
        s.heap_owned = true;
        return true;
    }
    auto* const buf = static_cast<void**>(HeapReAlloc(heap, 0, s.vec.data, bytes));
    if (!buf) return false;
    s.vec.data = buf;
    s.vec.cap = new_cap;
    return true;
}

struct ScratchGuard {
    ScratchState* s = nullptr;
    ~ScratchGuard() noexcept {
        if (s) s->in_use = false;
    }
    void release() noexcept {
        if (s) {
            s->in_use = false;
            s = nullptr;
        }
    }
};

std::uintptr_t call_orig(Stage2OrigFn orig_fn, void* pool_mgr_v, std::int32_t mode) {
    return orig_fn ? orig_fn(pool_mgr_v, mode) : 0u;
}

std::uintptr_t WINAPI hook_167fca0(void* pool_mgr_v, std::int32_t mode) {
    return dispatch(pool_mgr_v, mode, orig_167fca0);
}

} // namespace

std::uintptr_t dispatch(void* pool_mgr_v, std::int32_t mode, Stage2OrigFn orig_fn) {
    if (!g_enabled || !fn_16bc650 || !fn_167f6b0 || !fn_1681e50) {
        return call_orig(orig_fn, pool_mgr_v, mode);
    }
    if (mode != 2) {
#ifdef V3_PROFILE
        g_non_mode2.fetch_add(1u, std::memory_order_relaxed);
#endif
        return call_orig(orig_fn, pool_mgr_v, mode);
    }
    if (!pool_mgr_v || !g_image || !stage2_allowed(g_image + kRvaMpFlag) ||
        load_pod<std::int32_t>(g_image + kRvaAssertReadyFlag) == 0) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return call_orig(orig_fn, pool_mgr_v, mode);
    }

    auto* const app = load_pod<const unsigned char*>(g_image + kRvaAppPtr);
    if (!app) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return call_orig(orig_fn, pool_mgr_v, mode);
    }
    auto* const logic = load_pod<const unsigned char*>(app + kAppLogicOff);
    if (!logic) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return call_orig(orig_fn, pool_mgr_v, mode);
    }
    const void* const tick_ptr = logic + kLogicTickOff;

    ScratchState* const scratch = get_scratch();
    if (!scratch || scratch->in_use) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return call_orig(orig_fn, pool_mgr_v, mode);
    }

    const auto* const pool_mgr = static_cast<const unsigned char*>(pool_mgr_v);
    const DirtySetView dirty = read_dirty_set(pool_mgr);
#ifdef V3_PROFILE
    const std::int32_t scanned = load_pod<std::int32_t>(pool_mgr + kCandVecCountOff);
#endif

    scratch->in_use = true;
    ScratchGuard guard{scratch};
    std::int32_t matched = 0;
    bool did_grow = false;
    const bool ok = collect_dirty_candidates(
        pool_mgr, dirty, *scratch, matched,
        [](ScratchState& s, std::int32_t cap) noexcept { return grow_scratch_heap(s, cap); },
        did_grow);
    if (!ok || !stage2_allowed(g_image + kRvaMpFlag)) {
        guard.release();
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return call_orig(orig_fn, pool_mgr_v, mode);
    }

#ifdef V3_PROFILE
    g_buckets[bucket_index(matched)].fetch_add(1u, std::memory_order_relaxed);
    if (did_grow) g_scratch_grows.fetch_add(1u, std::memory_order_relaxed);
    g_matched_total.fetch_add(static_cast<unsigned long long>(matched), std::memory_order_relaxed);
    if (scanned > 0) {
        g_scanned_total.fetch_add(static_cast<unsigned long long>(scanned), std::memory_order_relaxed);
    }
#endif

    if (matched == 0) {
        guard.release();
        return fn_1681e50(pool_mgr_v);
    }

    if (matched <= g_inline_max) {
#ifdef V3_PROFILE
        g_inline_calls.fetch_add(1u, std::memory_order_relaxed);
#endif
        for (std::int32_t i = 0; i < matched; ++i) {
            fn_167f6b0(pool_mgr_v, tick_ptr, scratch->vec.data[i], 1, mode);
        }
        guard.release();
        return fn_1681e50(pool_mgr_v);
    }

    auto* const task_mgr = load_pod<unsigned char*>(g_image + kRvaTaskMgrPtr);
    const std::int32_t max_chunks = task_mgr
        ? stage2_chunks(load_pod<std::int32_t>(task_mgr + kTaskMgrWorkersOff))
        : 0;
    if (max_chunks <= 0) {
        guard.release();
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return call_orig(orig_fn, pool_mgr_v, mode);
    }

#ifdef V3_PROFILE
    g_par_calls.fetch_add(1u, std::memory_order_relaxed);
#endif
    Stage2State state{pool_mgr_v, tick_ptr, &mode};
    Stage2Payload payload{&scratch->vec, &state};
    Stage2Ctx ctx{};
    ctx.task_mgr = task_mgr;
    ctx.one = 1;
    ctx.begin = 0;
    ctx.end = matched;
    ctx.max_chunks = max_chunks;
    ctx.grain = 1;
    ctx.mode = 2;
    Stage2Meta meta{};
    meta.line = 0x6d8;
    meta.level = 3;
    meta.file = reinterpret_cast<const char*>(g_image + kRvaMetaFile);
    meta.func = reinterpret_cast<const char*>(g_image + kRvaMetaFunc);
    fn_16bc650(&ctx, &payload, nullptr, nullptr, &meta);
    guard.release();
    return fn_1681e50(pool_mgr_v);
}

bool prepare(unsigned char* base, bool enable,
             bool allow_167fca0_hook,
             bool use_external_delegate) {
    g_image = base;
    g_enabled = false;
    g_hooked = false;
    orig_167fca0 = nullptr;
    fn_16bc650 = nullptr;
    fn_167f6b0 = nullptr;
    fn_1681e50 = nullptr;
    g_inline_max = kDefaultInlineMax;
    if (!enable || !base || (!allow_167fca0_hook && !use_external_delegate)) return true;

    char env_buf[32]{};
    if (read_env("V3PERF_INVEST_STAGE2_FAST", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    if (read_env("V3PERF_INVEST_STAGE2_INLINE_MAX", env_buf, sizeof(env_buf))) {
        g_inline_max = parse_inline_max_env(env_buf);
    }

    if (!matches(base, kRvaStage2, kSigStage2) ||
        !matches(base, kRvaStage2Body, kSigStage2Body) ||
        !matches(base, kRvaStage2Item, kSigStage2Item) ||
        !matches(base, kRvaStage2Finish, kSigStage2Finish) ||
        !matches(base, kRvaHashLookup, kSigHashLookup) ||
        !call_rel32_matches(base, kSiteCallHashLookup, kRvaHashLookup) ||
        !call_rel32_matches(base, kSiteCallStage2Par, kRvaStage2Par) ||
        !call_rel32_matches(base, kSiteCallStage2Item, kRvaStage2Item) ||
        !call_rel32_matches(base, kSiteCallStage2Finish, kRvaStage2Finish)) {
        return true;
    }

    const bool allocate_fls = g_fls_index == FLS_OUT_OF_INDEXES;
    if (allocate_fls) {
        g_fls_index = FlsAlloc(&fls_scratch_dtor);
        if (g_fls_index == FLS_OUT_OF_INDEXES) return true;
    }

    fn_16bc650 = reinterpret_cast<Stage2ParFn>(base + kRvaStage2Par);
    fn_167f6b0 = reinterpret_cast<Stage2ItemFn>(base + kRvaStage2Item);
    fn_1681e50 = reinterpret_cast<Stage2FinishFn>(base + kRvaStage2Finish);

    if (allow_167fca0_hook) {
        void* orig = nullptr;
        if (MH_CreateHook(base + kRvaStage2, reinterpret_cast<void*>(&hook_167fca0), &orig) != MH_OK) {
            if (allocate_fls) {
                FlsFree(g_fls_index);
                g_fls_index = FLS_OUT_OF_INDEXES;
            }
            fn_16bc650 = nullptr;
            fn_167f6b0 = nullptr;
            fn_1681e50 = nullptr;
            return true;
        }
        orig_167fca0 = reinterpret_cast<Stage2Fn>(orig);
    }
    g_enabled = true;
    g_hooked = true;
    return true;
}

bool is_hooked() noexcept {
    return g_hooked;
}

std::size_t summary_compact(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary_compact(buf, cap, g_enabled ? 1u : 0u, g_inline_max, g_hooked ? 1u : 0u);
}

#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    unsigned long long b[5]{};
    for (std::size_t i = 0; i < 5u; ++i) {
        b[i] = g_buckets[i].load(std::memory_order_relaxed);
    }
    return format_summary(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_inline_max,
        b,
        g_inline_calls.load(std::memory_order_relaxed),
        g_par_calls.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_non_mode2.load(std::memory_order_relaxed),
        g_scratch_grows.load(std::memory_order_relaxed),
        g_matched_total.load(std::memory_order_relaxed),
        g_scanned_total.load(std::memory_order_relaxed));
}
#endif

} // namespace v3::invest_stage2_fast
