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
#include "pop_rewrite_fast.hpp"

namespace v3::pop_rewrite_fast {
namespace {

struct MergeCtx {
    unsigned char* src;
    unsigned char* dst;
};

struct PopDelta {
    std::int64_t w;
    std::int64_t d;
};

struct WdPair {
    std::int64_t w;
    std::int64_t d;
};

using PopRewriteFn = void (WINAPI*)(unsigned char* src_0xe0, void* unused_rdx,
                                    unsigned char* src_0xc8, void* unused_r9,
                                    const MergeCtx* ctx, const PopDelta* delta);
using BoolVfn = std::uint8_t (WINAPI*)(const void* obj);
using ResolveByHandleFn = unsigned char* (WINAPI*)(const void* handle);
using PopTotalFn = std::int64_t (WINAPI*)(const unsigned char* pop);
using PopWdFn = WdPair* (WINAPI*)(const unsigned char* pop);
using RatioDivFn = std::int64_t* (WINAPI*)(std::int64_t* out, std::int64_t num, std::int64_t den);
using GetIgDbFn = unsigned char** (WINAPI*)();
using PopArrFn = unsigned char* (WINAPI*)(const unsigned char* pop);
using ResolveIgHandleFn = const unsigned char* (WINAPI*)(const unsigned char* ig_mgr,
                                                         const unsigned char* country,
                                                         const unsigned char* ig_def);
using IgMutateFn = void (WINAPI*)(unsigned char* ig_obj, unsigned char* pop);
using MapEraseFn = void (WINAPI*)(unsigned char* map, const std::uint32_t* key);
using MapUpsertFn = void (WINAPI*)(unsigned char* map, void* out_pair, std::uint32_t hash,
                                   const std::uint32_t* key, std::uint64_t unused_arg5,
                                   const std::int64_t* val);
using MovSetFn = void (WINAPI*)(unsigned char* def, unsigned char* pop);

PopRewriteFn orig_e869c0 = nullptr;
ResolveByHandleFn fn_resolve_state = nullptr;
ResolveByHandleFn fn_resolve_country = nullptr;
ResolveByHandleFn fn_resolve_def = nullptr;
ResolveByHandleFn fn_resolve_ig = nullptr;
PopTotalFn fn_e78e00 = nullptr;
PopWdFn fn_e7a330 = nullptr;
RatioDivFn fn_6946a0 = nullptr;
GetIgDbFn fn_get_ig_db = nullptr;
PopArrFn fn_pop_0e0_read = nullptr;
PopArrFn fn_pop_0e0_write = nullptr;
PopArrFn fn_pop_0c8_read = nullptr;
PopArrFn fn_pop_0c8_write = nullptr;
ResolveIgHandleFn fn_resolve_ig_handle = nullptr;
IgMutateFn fn_ig_remove = nullptr;
IgMutateFn fn_ig_add = nullptr;
MapEraseFn fn_map_erase = nullptr;
MapUpsertFn fn_map_upsert = nullptr;
MovSetFn fn_mov_add = nullptr;
MovSetFn fn_mov_remove = nullptr;

unsigned char* g_image = nullptr;
bool g_enabled = false;
bool g_hooked = false;
bool g_shadow = false;
PrologueGuard g_guard{};
DWORD g_fls_index = FLS_OUT_OF_INDEXES;

std::atomic<std::uint8_t> g_ext_hook_detected{0};
std::atomic<std::uint8_t> g_shadow_tripped{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
std::atomic<std::uint32_t> g_first_diff_mask{0};

#ifdef V3_PROFILE
std::atomic<unsigned long long> g_buckets[5]{};
std::atomic<unsigned long long> g_calls{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_early_exits{0};
std::atomic<unsigned long long> g_set_skips{0};
std::atomic<unsigned long long> g_set_calls{0};
std::atomic<unsigned long long> g_grows{0};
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

bool obj_is_valid(const void* obj) {
    if (!obj) return false;
    const auto* const vtbl = load_pod<void* const*>(obj);
    if (!vtbl || !vtbl[1]) return false;
    return reinterpret_cast<BoolVfn>(vtbl[1])(obj) != 0u;
}

VOID WINAPI fls_scratch_dtor(PVOID ptr) {
    auto* const s = static_cast<ScratchBuf*>(ptr);
    if (!s) return;
    HANDLE const heap = GetProcessHeap();
    if (s->heap_owned) {
        if (s->entries) HeapFree(heap, 0, s->entries);
        if (s->merge_tmp) HeapFree(heap, 0, s->merge_tmp);
    }
    HeapFree(heap, 0, s);
}

ScratchBuf* get_scratch() noexcept {
    if (g_fls_index == FLS_OUT_OF_INDEXES) return nullptr;
    auto* s = static_cast<ScratchBuf*>(FlsGetValue(g_fls_index));
    if (s) return s;
    HANDLE const heap = GetProcessHeap();
    s = static_cast<ScratchBuf*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(ScratchBuf)));
    if (!s) return nullptr;
    init_scratch(*s);
    if (!FlsSetValue(g_fls_index, s)) {
        HeapFree(heap, 0, s);
        return nullptr;
    }
    return s;
}

bool ensure_scratch_cap(ScratchBuf& s, std::int32_t needed) noexcept {
    if (needed <= s.cap) return true;
    if (needed > kMaxEntries) return false;
    std::int32_t new_cap = (s.cap > 0) ? s.cap : kInlineScratchCap;
    while (new_cap < needed) {
        new_cap = (new_cap <= kMaxEntries / 2) ? (new_cap * 2) : kMaxEntries;
    }
    const std::size_t bytes = static_cast<std::size_t>(new_cap) * sizeof(KvEntry);
    HANDLE const heap = GetProcessHeap();
    auto* const new_entries = static_cast<KvEntry*>(HeapAlloc(heap, 0, bytes));
    auto* const new_merge = static_cast<KvEntry*>(HeapAlloc(heap, 0, bytes));
    if (!new_entries || !new_merge) {
        if (new_entries) HeapFree(heap, 0, new_entries);
        if (new_merge) HeapFree(heap, 0, new_merge);
        return false;
    }
    if (s.heap_owned) {
        if (s.entries) HeapFree(heap, 0, s.entries);
        if (s.merge_tmp) HeapFree(heap, 0, s.merge_tmp);
    }
    s.entries = new_entries;
    s.merge_tmp = new_merge;
    s.cap = new_cap;
    s.heap_owned = true;
    return true;
}

struct InUseGuard {
    ScratchBuf* s = nullptr;
    explicit InUseGuard(ScratchBuf* buf) noexcept : s(buf) {
        if (s) s->in_use = true;
    }
    ~InUseGuard() noexcept {
        if (s) s->in_use = false;
    }
};

void apply_e78e60(unsigned char* pop,
                  const unsigned char* country,
                  const unsigned char* ig_mgr,
                  const unsigned char* ig_def,
                  std::int32_t ig_idx,
                  std::int64_t new_val,
                  std::int64_t max_val,
                  std::int64_t*& cached_arr_w) {
    const unsigned char* const ig_handle = fn_resolve_ig_handle(ig_mgr, country, ig_def);
    if (!ig_handle) return;
    unsigned char* const ig_obj = fn_resolve_ig(ig_handle + 0x08u);
    if (!obj_is_valid(ig_obj)) return;
    if (!cached_arr_w) {
        unsigned char* const slot = fn_pop_0e0_write(pop);
        cached_arr_w = load_pod<std::int64_t*>(slot);
    }
    std::int64_t stored = 0LL;
    bool should_store = false;
    const IgAction act = eval_ig_transition(
        cached_arr_w[ig_idx], new_val, max_val, stored, should_store);
    if (should_store) {
        cached_arr_w[ig_idx] = stored;
    }
    if (act == IgAction::Remove) {
        fn_ig_remove(ig_obj, pop);
    } else if (act == IgAction::Add) {
        fn_ig_add(ig_obj, pop);
    }
}

void update_one_def(unsigned char* pop,
                    std::uint8_t pop_type_flags,
                    unsigned char* map_0xc8,
                    std::uint32_t key,
                    std::int64_t dv,
                    bool is_add,
                    std::int64_t max_val) {
    const Map24View mv = read_map24(map_0xc8);
    const std::int64_t old_val = map24_lookup_val(mv, key);
    const std::int64_t new_val = is_add ? wrap_add(old_val, dv) : wrap_sub(old_val, dv);

    unsigned char* const def = fn_resolve_def(&key);
    if (!obj_is_valid(def)) {
        fn_map_erase(map_0xc8, &key);
        return;
    }

    bool dead_erase = false;
    if ((pop_type_flags & kPopTypeDeadBit) != 0u) {
        const unsigned char* const def_extra =
            load_pod<const unsigned char*>(def + kDefExtraPtrOff);
        dead_erase =
            (def_extra != nullptr &&
             load_pod<std::uint8_t>(def_extra + kDefExtraFlag918Off) == 0u);
    }
    if (!dead_erase && new_val >= 0LL) {
        const std::int64_t clamped = (new_val <= max_val) ? new_val : max_val;
        if (clamped > 0LL) {
            unsigned char out_pair[0x20]{};
            fn_map_upsert(map_0xc8, out_pair, fnv1a32_u32(key), &key, 0ULL, &clamped);
            const std::uint32_t pop_id = load_pod<std::uint32_t>(pop + kPopIdOff);
            // PopSetFast sync rule (#934): only skip base+0xe65b10 on a read-only hit in def+0xf8.
            if (def_set_contains_readonly(def, pop_id)) {
#ifdef V3_PROFILE
                g_set_skips.fetch_add(1u, std::memory_order_relaxed);
#endif
                return;
            }
#ifdef V3_PROFILE
            g_set_calls.fetch_add(1u, std::memory_order_relaxed);
#endif
            fn_mov_add(def, pop);
            return;
        }
    }

    fn_map_erase(map_0xc8, &key);
    fn_mov_remove(def, pop);
}

void run_shadow_verify(unsigned char* src_0xe0,
                       void* unused_rdx,
                       unsigned char* src_0xc8,
                       void* unused_r9,
                       const MergeCtx* ctx,
                       const PopDelta* delta,
                       ScratchBuf& scratch,
                       std::int32_t map_n,
                       std::int64_t ratio,
                       std::int64_t src_total,
                       std::int64_t dst_total_after,
                       bool src_dead,
                       bool dst_dead,
                       bool same_owner,
                       const unsigned char* world,
                       std::uint32_t src_owner_id,
                       std::uint32_t dst_owner_id,
                       const unsigned char* ig_db,
                       std::int32_t ig_count,
                       std::int64_t const* src_arr_in) {
    unsigned char* const src = ctx->src;
    unsigned char* const dst = ctx->dst;
    const bool dst_valid = obj_is_valid(dst);
    const bool src_valid = obj_is_valid(src);
    const std::int64_t* const dst_arr_r = dst_valid
        ? load_pod<const std::int64_t*>(fn_pop_0e0_read(dst))
        : nullptr;
    const std::int64_t* const src_arr_r = src_valid
        ? load_pod<const std::int64_t*>(fn_pop_0e0_read(src))
        : nullptr;

    const bool check_ig = (ig_count >= 0 && ig_count <= kMaxIgShadowCount);
    const auto* const ig_defs = check_ig
        ? load_pod<const unsigned char* const*>(ig_db + kIgDbArrOff)
        : nullptr;
    if (check_ig && ig_defs && ig_count > 0 && src_arr_in) {
        unsigned char* const dst_country = fn_resolve_country(&dst_owner_id);
        unsigned char* const src_country = fn_resolve_country(&src_owner_id);
        const unsigned char* const ig_mgr = world + kWorldIgMgrOff;
        for (std::int32_t i = 0; i < ig_count; ++i) {
            const unsigned char* const ig_def = ig_defs[i];
            const std::int32_t idx = load_pod<std::int32_t>(ig_def + kIgDefIdxOff);
            const std::int64_t dv = mul_div_round_100k(wrap_mul(src_arr_in[idx], kFixedScale), ratio);
            std::int64_t dst_new = dst_arr_r ? dst_arr_r[idx] : 0LL;
            std::int64_t src_new = src_arr_r ? src_arr_r[idx] : 0LL;
            if (dv > 0LL) {
                if (dst_country) {
                    const unsigned char* const d_h = fn_resolve_ig_handle(ig_mgr, dst_country, ig_def);
                    unsigned char* const d_ig = d_h ? fn_resolve_ig(d_h + 0x08u) : nullptr;
                    if (obj_is_valid(d_ig)) {
                        const std::int64_t d_old = (!dst_valid || !dst_arr_r) ? 0LL
                            : ((dst_dead && dst_arr_r[idx] > 0LL) ? 0LL : dst_arr_r[idx]);
                        std::int64_t d_st = 0LL;
                        bool dummy = false;
                        (void)eval_ig_transition(d_old, wrap_add(d_old, dv), dst_total_after, d_st, dummy);
                        dst_new = d_st;
                    }
                }
                if (src_country) {
                    const unsigned char* const s_h = fn_resolve_ig_handle(ig_mgr, src_country, ig_def);
                    unsigned char* const s_ig = s_h ? fn_resolve_ig(s_h + 0x08u) : nullptr;
                    if (obj_is_valid(s_ig)) {
                        const std::int64_t s_old = (!src_valid || !src_arr_r) ? 0LL
                            : ((src_dead && src_arr_r[idx] > 0LL) ? 0LL : src_arr_r[idx]);
                        std::int64_t s_st = 0LL;
                        bool dummy = false;
                        (void)eval_ig_transition(s_old, wrap_sub(s_old, dv), src_total, s_st, dummy);
                        src_new = s_st;
                    }
                }
            }
            scratch.sh_ig_dst[i] = dst_new;
            scratch.sh_ig_src[i] = src_new;
        }
    }

    const bool check_map = (map_n >= 0 && map_n <= kMaxShadowEntries);
    const unsigned char* const dst_map_pre = (same_owner && check_map) ? fn_pop_0c8_read(dst) : nullptr;
    const unsigned char* const src_map_pre = check_map ? fn_pop_0c8_read(src) : nullptr;
    const Map24View dmv_pre = read_map24(dst_map_pre);
    const Map24View smv_pre = read_map24(src_map_pre);
    const std::uint8_t dst_flags = load_pod<const unsigned char*>(dst + kPopTypePtrOff)[kPopTypeFlagsOff];
    const std::uint8_t src_flags = load_pod<const unsigned char*>(src + kPopTypePtrOff)[kPopTypeFlagsOff];
    if (check_map) {
        for (std::int32_t i = 0; i < map_n; ++i) {
            const KvEntry& e = scratch.entries[i];
            const std::int64_t dv = mul_div_round_100k(wrap_mul(e.val, kFixedScale), ratio);
            const std::int64_t d_old = same_owner ? map24_lookup_val(dmv_pre, e.key) : 0LL;
            const std::int64_t s_old = map24_lookup_val(smv_pre, e.key);
            std::int64_t d_exp = d_old;
            std::int64_t s_exp = s_old;
            if (dv > 0LL) {
                unsigned char* const def = fn_resolve_def(&e.key);
                const bool def_ok = obj_is_valid(def);
                bool flag918_zero = false;
                if (def_ok && ((dst_flags | src_flags) & kPopTypeDeadBit) != 0u) {
                    const unsigned char* const def_extra =
                        load_pod<const unsigned char*>(def + kDefExtraPtrOff);
                    flag918_zero =
                        (def_extra != nullptr &&
                         load_pod<std::uint8_t>(def_extra + kDefExtraFlag918Off) == 0u);
                }
                if (same_owner) {
                    if (!def_ok || ((dst_flags & kPopTypeDeadBit) != 0u && flag918_zero)) {
                        d_exp = 0LL;
                    } else {
                        const std::int64_t nv = wrap_add(d_old, dv);
                        const std::int64_t c = (nv <= dst_total_after) ? nv : dst_total_after;
                        d_exp = (nv >= 0LL && c > 0LL) ? c : 0LL;
                    }
                }
                if (!def_ok || ((src_flags & kPopTypeDeadBit) != 0u && flag918_zero)) {
                    s_exp = 0LL;
                } else {
                    const std::int64_t nv = wrap_sub(s_old, dv);
                    const std::int64_t c = (nv <= src_total) ? nv : src_total;
                    s_exp = (nv >= 0LL && c > 0LL) ? c : 0LL;
                }
            }
            scratch.sh_dst_val[i] = d_exp;
            scratch.sh_src_val[i] = s_exp;
        }
    }

    // Execute authoritative vanilla function; engine owns all live mutations and reallocs.
    orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);

    std::uint32_t diff = 0u;
    if (check_ig && ig_defs && ig_count > 0 && src_arr_in) {
        const std::int64_t* const d_post = (dst_valid && dst_arr_r)
            ? load_pod<const std::int64_t*>(fn_pop_0e0_read(dst))
            : nullptr;
        const std::int64_t* const s_post = (src_valid && src_arr_r)
            ? load_pod<const std::int64_t*>(fn_pop_0e0_read(src))
            : nullptr;
        for (std::int32_t i = 0; i < ig_count; ++i) {
            const std::int32_t idx = load_pod<std::int32_t>(ig_defs[i] + kIgDefIdxOff);
            if ((d_post && d_post[idx] != scratch.sh_ig_dst[i]) ||
                (s_post && s_post[idx] != scratch.sh_ig_src[i])) {
                diff |= kDiffIgVal;
                break;
            }
        }
    }
    if (check_map) {
        const Map24View dmv_post = same_owner ? read_map24(fn_pop_0c8_read(dst)) : Map24View{};
        const Map24View smv_post = read_map24(fn_pop_0c8_read(src));
        for (std::int32_t i = 0; i < map_n; ++i) {
            const std::uint32_t key = scratch.entries[i].key;
            if (same_owner && map24_lookup_val(dmv_post, key) != scratch.sh_dst_val[i]) {
                diff |= kDiffDstMap;
            }
            if (map24_lookup_val(smv_post, key) != scratch.sh_src_val[i]) {
                diff |= kDiffSrcMap;
            }
        }
    }

    g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
    if (diff != 0u) {
        std::uint32_t expected_zero = 0u;
        g_first_diff_mask.compare_exchange_strong(expected_zero, diff, std::memory_order_acq_rel);
        g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
        g_shadow_tripped.store(1u, std::memory_order_release);
    }
}

// NO noexcept: invokes engine virtuals and callbacks that may throw MSVC exceptions.
void WINAPI hook_e869c0(unsigned char* src_0xe0, void* unused_rdx,
                        unsigned char* src_0xc8, void* unused_r9,
                        const MergeCtx* ctx, const PopDelta* delta) {
    if (!g_enabled || !g_image || !single_player(g_image + kRvaMpFlag) ||
        !ctx || !delta || !src_0xe0 || !src_0xc8 ||
        g_shadow_tripped.load(std::memory_order_relaxed) != 0u) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }

    if (__builtin_expect(!prologue_guard_intact(g_image, g_guard), 0)) {
        g_ext_hook_detected.store(1u, std::memory_order_release);
        g_shadow_tripped.store(1u, std::memory_order_release);
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }

    unsigned char* const src = ctx->src;
    unsigned char* const dst = ctx->dst;
    if (!src || !dst || src == dst ||
        load_pod<std::int32_t>(g_image + kRvaAssertReadyFlag) == 0) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }

    const auto* const app = load_pod<const unsigned char*>(g_image + kRvaAppPtr);
    const auto* const logic = app ? load_pod<const unsigned char*>(app + kAppLogicOff) : nullptr;
    const auto* const world = logic ? load_pod<const unsigned char*>(logic + kLogicWorldOff) : nullptr;
    const auto* const src_type = load_pod<const unsigned char*>(src + kPopTypePtrOff);
    const auto* const dst_type = load_pod<const unsigned char*>(dst + kPopTypePtrOff);
    if (!world || !src_type || !dst_type) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }

    // Early exits strictly before 0xea1d20 (0xe86a15, 0xe86b05, 0xe86b1c).
    const bool dst_dead = (dst_type[kPopTypeFlagsOff] & kPopTypeDeadBit) != 0u;
    if (dst_dead) {
#ifdef V3_PROFILE
        g_early_exits.fetch_add(1u, std::memory_order_relaxed);
#endif
        return;
    }

    const bool src_dead = (src_type[kPopTypeFlagsOff] & kPopTypeDeadBit) != 0u;
    unsigned char* src_state = nullptr;
    std::int64_t src_cd0 = 0LL;
    if (!src_dead) {
        src_state = fn_resolve_state(src + kPopStateHandleOff);
        if (!src_state) {
#ifdef V3_PROFILE
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
            orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
            return;
        }
        src_cd0 = load_pod<std::int64_t>(src_state + kStateCd0Off);
    }

    const std::int64_t t1 = mul_div_trunc_100k(wrap_mul(delta->d, kFixedScale), src_cd0);
    if (wrap_add(wrap_mul(delta->w, kFixedScale), t1) == 0LL) {
#ifdef V3_PROFILE
        g_early_exits.fetch_add(1u, std::memory_order_relaxed);
#endif
        return;
    }

    const std::int64_t src_total = fn_e78e00(src);
    if (src_total <= 0LL) {
#ifdef V3_PROFILE
        g_early_exits.fetch_add(1u, std::memory_order_relaxed);
#endif
        return;
    }

    // Validate all preconditions BEFORE mutating any IG or pop_def state.
    const Map24View map_view = read_map24(src_0xc8);
    if (!map24_valid(map_view)) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }
    unsigned char** const ig_db_slot = fn_get_ig_db();
    const unsigned char* const ig_db = ig_db_slot ? *ig_db_slot : nullptr;
    if (!ig_db) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }
    const std::int32_t ig_count = load_pod<std::int32_t>(ig_db + kIgDbCountOff);
    if (ig_count < 0) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }
    const auto* const ig_defs = (ig_count > 0)
        ? load_pod<const unsigned char* const*>(ig_db + kIgDbArrOff)
        : nullptr;
    if (ig_count > 0 && !ig_defs) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }

    ScratchBuf* const scratch = get_scratch();
    if (!scratch || scratch->in_use) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }
    InUseGuard guard(scratch);

    if (map_view.count > scratch->cap) {
        if (!ensure_scratch_cap(*scratch, map_view.count)) {
#ifdef V3_PROFILE
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
            orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
            return;
        }
#ifdef V3_PROFILE
        g_grows.fetch_add(1u, std::memory_order_relaxed);
#endif
    }

    const std::int64_t* const src_arr_in = load_pod<const std::int64_t*>(src_0xe0);
    if (ig_count > 0 && !src_arr_in) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }

    const WdPair* const wd = fn_e7a330(src);
    if (!wd) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }
    std::int64_t ratio = 0LL;
    (void)fn_6946a0(&ratio, wrap_add(delta->w, delta->d), wrap_add(wd->w, wd->d));
    const std::int64_t moved = mul_div_round_100k(wrap_mul(src_total, kFixedScale), ratio);
    const std::int64_t dst_total_after = wrap_add(fn_e78e00(dst), moved);

    if (!src_state) {
        src_state = fn_resolve_state(src + kPopStateHandleOff);
    }
    unsigned char* const dst_state = fn_resolve_state(dst + kPopStateHandleOff);
    if (!src_state || !dst_state) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
        return;
    }
    const std::uint32_t src_owner_id = load_pod<std::uint32_t>(src_state + kStateOwnerIdOff);
    const std::uint32_t dst_owner_id = load_pod<std::uint32_t>(dst_state + kStateOwnerIdOff);
    const bool same_owner = (src_owner_id == dst_owner_id);

    unsigned char* dst_country = nullptr;
    unsigned char* src_country = nullptr;
    if (ig_count > 0 && !g_shadow) {
        dst_country = fn_resolve_country(&dst_owner_id);
        src_country = fn_resolve_country(&src_owner_id);
        if (!dst_country || !src_country) {
#ifdef V3_PROFILE
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
            orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
            return;
        }
    }

    const std::int32_t map_n = static_cast<std::int32_t>(
        extract_map24_entries(map_view, scratch->entries, scratch->cap));
    sort_kv_entries(scratch->entries, scratch->merge_tmp, map_n);

    // Validate live src/dst 0xc8 maps strictly before mutating any IG state.
    if (map_n > 0) {
        const Map24View src_live_mv = read_map24(fn_pop_0c8_read(src));
        const Map24View dst_live_mv = same_owner ? read_map24(fn_pop_0c8_read(dst)) : Map24View{};
        if (!map24_valid(src_live_mv) || (same_owner && !map24_valid(dst_live_mv))) {
#ifdef V3_PROFILE
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
            orig_e869c0(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta);
            return;
        }
    }

#ifdef V3_PROFILE
    g_calls.fetch_add(1u, std::memory_order_relaxed);
    g_buckets[count_bucket(map_n)].fetch_add(1u, std::memory_order_relaxed);
#endif

    if (__builtin_expect(g_shadow, 0)) {
        run_shadow_verify(src_0xe0, unused_rdx, src_0xc8, unused_r9, ctx, delta,
                          *scratch, map_n, ratio, src_total, dst_total_after,
                          src_dead, dst_dead, same_owner, world,
                          src_owner_id, dst_owner_id, ig_db, ig_count, src_arr_in);
        return;
    }

    // Hoisted 0xea1d20 (strictly before 0xc8 main loop).
    if (ig_count > 0) {
        const bool dst_valid = obj_is_valid(dst);
        const bool src_valid = obj_is_valid(src);
        const unsigned char* const ig_mgr = world + kWorldIgMgrOff;
        const std::int64_t* const dst_arr_r = dst_valid
            ? load_pod<const std::int64_t*>(fn_pop_0e0_read(dst))
            : nullptr;
        const std::int64_t* const src_arr_r = src_valid
            ? load_pod<const std::int64_t*>(fn_pop_0e0_read(src))
            : nullptr;
        std::int64_t* dst_arr_w = nullptr;
        std::int64_t* src_arr_w = nullptr;

        for (std::int32_t i = 0; i < ig_count; ++i) {
            const unsigned char* const ig_def = ig_defs[i];
            const std::int32_t ig_idx = load_pod<std::int32_t>(ig_def + kIgDefIdxOff);
            const std::int64_t src_val = src_arr_in[ig_idx];
            const std::int64_t dv = mul_div_round_100k(wrap_mul(src_val, kFixedScale), ratio);
            if (dv <= 0LL) continue;

            const std::int64_t d_old = (!dst_valid || !dst_arr_r) ? 0LL
                : ((dst_dead && dst_arr_r[ig_idx] > 0LL) ? 0LL : dst_arr_r[ig_idx]);
            apply_e78e60(dst, dst_country, ig_mgr, ig_def, ig_idx,
                         wrap_add(d_old, dv), dst_total_after, dst_arr_w);

            const std::int64_t s_old = (!src_valid || !src_arr_r) ? 0LL
                : ((src_dead && src_arr_r[ig_idx] > 0LL) ? 0LL : src_arr_r[ig_idx]);
            apply_e78e60(src, src_country, ig_mgr, ig_def, ig_idx,
                         wrap_sub(s_old, dv), src_total, src_arr_w);
        }
    }

    if (map_n == 0) return;

    const std::uint8_t dst_flags = dst_type[kPopTypeFlagsOff];
    const std::uint8_t src_flags = src_type[kPopTypeFlagsOff];
    unsigned char* dst_map_w = nullptr;
    unsigned char* src_map_w = nullptr;

    for (std::int32_t i = 0; i < map_n; ++i) {
        const KvEntry& e = scratch->entries[i];
        const std::int64_t dv = mul_div_round_100k(wrap_mul(e.val, kFixedScale), ratio);
        if (dv <= 0LL) continue;
        if (same_owner) {
            if (!dst_map_w) dst_map_w = fn_pop_0c8_write(dst);
            update_one_def(dst, dst_flags, dst_map_w, e.key, dv, true, dst_total_after);
        }
        if (!src_map_w) src_map_w = fn_pop_0c8_write(src);
        update_one_def(src, src_flags, src_map_w, e.key, dv, false, src_total);
    }
}

} // namespace

bool prepare(unsigned char* base, bool enable, bool allow_e869c0_hook) {
    g_image = base;
    g_enabled = false;
    g_hooked = false;
    g_shadow = false;
    g_guard = {};
    g_ext_hook_detected.store(0u, std::memory_order_relaxed);
    g_shadow_tripped.store(0u, std::memory_order_relaxed);
    g_shadow_checked.store(0u, std::memory_order_relaxed);
    g_shadow_mismatches.store(0u, std::memory_order_relaxed);
    g_first_diff_mask.store(0u, std::memory_order_relaxed);
#ifdef V3_PROFILE
    for (std::size_t i = 0; i < 5u; ++i) {
        g_buckets[i].store(0u, std::memory_order_relaxed);
    }
    g_calls.store(0u, std::memory_order_relaxed);
    g_fallbacks.store(0u, std::memory_order_relaxed);
    g_early_exits.store(0u, std::memory_order_relaxed);
    g_set_skips.store(0u, std::memory_order_relaxed);
    g_set_calls.store(0u, std::memory_order_relaxed);
    g_grows.store(0u, std::memory_order_relaxed);
#endif
    if (!enable || !base || !allow_e869c0_hook) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_POP_REWRITE_FAST", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    if (read_env("V3PERF_POP_REWRITE_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }

    if (!matches(base, kRvaPopRewrite, kSigPopRewrite) ||
        !matches(base, kRvaPopRewriteBody, kSigPopRewriteBody) ||
        !matches(base, kRvaEa1d20, kSigEa1d20) ||
        !matches(base, kRvaE78e00, kSigE78e00) ||
        !matches(base, kRvaE78e60, kSigE78e60) ||
        !matches(base, kRvaE78f90, kSigE78f90) ||
        !matches(base, kRvaE7a330, kSigE7a330) ||
        !matches(base, kRvaE79a60, kSigE79a60) ||
        !matches(base, kRvaMapErase, kSigMapErase) ||
        !matches(base, kRvaResolveDef, kSigResolveDef) ||
        !matches(base, kRvaResolveState, kSigResolveState) ||
        !matches(base, kRvaResolveCountry, kSigResolveCountry) ||
        !matches(base, kRvaResolveIgHandle, kSigResolveIgHandle) ||
        !matches(base, kRvaResolveIg, kSigResolveIg) ||
        !matches(base, kRvaIgRemove, kSigIgRemove) ||
        !matches(base, kRvaIgAdd, kSigIgAdd) ||
        !matches(base, kRvaRatioDiv, kSigRatioDiv) ||
        !matches(base, kRvaPop0e0Read, kSigPop0e0Read) ||
        !matches(base, kRvaPop0e0Write, kSigPop0e0Write) ||
        !matches(base, kRvaPop0c8Read, kSigPop0c8Read) ||
        !matches(base, kRvaPop0c8Write, kSigPop0c8Write) ||
        !call_rel32_matches(base, kSiteCallState0, kRvaResolveState) ||
        !call_rel32_matches(base, kSiteCallTotal0, kRvaE78e00) ||
        !call_rel32_matches(base, kSiteCallWd, kRvaE7a330) ||
        !call_rel32_matches(base, kSiteCallRatio, kRvaRatioDiv) ||
        !call_rel32_matches(base, kSiteCallTotal1, kRvaE78e00) ||
        !call_rel32_matches(base, kSiteCallEa1d20, kRvaEa1d20) ||
        !call_rel32_matches(base, kSiteCallStateSrc, kRvaResolveState) ||
        !call_rel32_matches(base, kSiteCallStateDst, kRvaResolveState) ||
        !call_rel32_matches(base, kSiteCallE79b80Dst, kRvaE79b80) ||
        !call_rel32_matches(base, kSiteCallE79a60Dst, kRvaE79a60) ||
        !call_rel32_matches(base, kSiteCallE79b80Src, kRvaE79b80) ||
        !call_rel32_matches(base, kSiteCallE79a60Src, kRvaE79a60) ||
        !call_rel32_matches(base, kSiteCallGetIgDb, kRvaGetIgDb) ||
        !call_rel32_matches(base, kSiteCallMapUpsert, kRvaMapUpsert) ||
        !call_rel32_matches(base, kSiteCallMapErase0, kRvaMapErase) ||
        !call_rel32_matches(base, kSiteCallMapErase1, kRvaMapErase) ||
        !call_rel32_matches(base, kSiteCallMovAdd, kRvaMovAdd) ||
        !call_rel32_matches(base, kSiteCallMovRemove, kRvaMovRemove) ||
        !call_rel32_matches(base, kSiteCallPop0c8Read, kRvaPop0c8Read) ||
        !call_rel32_matches(base, kSiteCallPop0c8Write, kRvaPop0c8Write) ||
        !call_rel32_matches(base, kSiteCallResolveDef, kRvaResolveDef) ||
        !call_rel32_matches(base, kSiteCallPop0e0Write, kRvaPop0e0Write) ||
        !call_rel32_matches(base, kSiteCallPop0e0Read, kRvaPop0e0Read) ||
        !call_rel32_matches(base, kSiteCallIgHandle, kRvaResolveIgHandle) ||
        !call_rel32_matches(base, kSiteCallIgObj, kRvaResolveIg) ||
        !call_rel32_matches(base, kSiteCallIgRemove, kRvaIgRemove) ||
        !call_rel32_matches(base, kSiteCallIgAdd, kRvaIgAdd) ||
        !call_rel32_matches(base, kSiteCallVecPushU32, kRvaVecPushU32) ||
        !call_rel32_matches(base, kSiteCallSetInsertU32, kRvaSetInsertU32)) {
        return true;
    }

    if (g_fls_index == FLS_OUT_OF_INDEXES) {
        g_fls_index = FlsAlloc(&fls_scratch_dtor);
        if (g_fls_index == FLS_OUT_OF_INDEXES) return true;
    }

    fn_resolve_state = reinterpret_cast<ResolveByHandleFn>(base + kRvaResolveState);
    fn_resolve_country = reinterpret_cast<ResolveByHandleFn>(base + kRvaResolveCountry);
    fn_resolve_def = reinterpret_cast<ResolveByHandleFn>(base + kRvaResolveDef);
    fn_resolve_ig = reinterpret_cast<ResolveByHandleFn>(base + kRvaResolveIg);
    fn_e78e00 = reinterpret_cast<PopTotalFn>(base + kRvaE78e00);
    fn_e7a330 = reinterpret_cast<PopWdFn>(base + kRvaE7a330);
    fn_6946a0 = reinterpret_cast<RatioDivFn>(base + kRvaRatioDiv);
    fn_get_ig_db = reinterpret_cast<GetIgDbFn>(base + kRvaGetIgDb);
    fn_pop_0e0_read = reinterpret_cast<PopArrFn>(base + kRvaPop0e0Read);
    fn_pop_0e0_write = reinterpret_cast<PopArrFn>(base + kRvaPop0e0Write);
    fn_pop_0c8_read = reinterpret_cast<PopArrFn>(base + kRvaPop0c8Read);
    fn_pop_0c8_write = reinterpret_cast<PopArrFn>(base + kRvaPop0c8Write);
    fn_resolve_ig_handle = reinterpret_cast<ResolveIgHandleFn>(base + kRvaResolveIgHandle);
    fn_ig_remove = reinterpret_cast<IgMutateFn>(base + kRvaIgRemove);
    fn_ig_add = reinterpret_cast<IgMutateFn>(base + kRvaIgAdd);
    fn_map_erase = reinterpret_cast<MapEraseFn>(base + kRvaMapErase);
    fn_map_upsert = reinterpret_cast<MapUpsertFn>(base + kRvaMapUpsert);
    fn_mov_add = reinterpret_cast<MovSetFn>(base + kRvaMovAdd);
    fn_mov_remove = reinterpret_cast<MovSetFn>(base + kRvaMovRemove);
    g_guard = capture_prologue_guard(base);

    void* orig = nullptr;
    if (MH_CreateHook(base + kRvaPopRewrite, reinterpret_cast<void*>(&hook_e869c0), &orig) != MH_OK) {
        g_guard = {};
        return true;
    }
    orig_e869c0 = reinterpret_cast<PopRewriteFn>(orig);
    g_enabled = true;
    g_hooked = true;
    return true;
}

bool is_hooked() noexcept {
    return g_hooked;
}

std::size_t summary_compact(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary_compact(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_hooked ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_ext_hook_detected.load(std::memory_order_relaxed),
        g_shadow_tripped.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed),
        g_first_diff_mask.load(std::memory_order_relaxed));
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
        g_hooked ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_ext_hook_detected.load(std::memory_order_relaxed),
        g_shadow_tripped.load(std::memory_order_relaxed),
        b,
        g_calls.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_early_exits.load(std::memory_order_relaxed),
        g_set_skips.load(std::memory_order_relaxed),
        g_set_calls.load(std::memory_order_relaxed),
        g_grows.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed),
        g_first_diff_mask.load(std::memory_order_relaxed));
}
#endif

} // namespace v3::pop_rewrite_fast
