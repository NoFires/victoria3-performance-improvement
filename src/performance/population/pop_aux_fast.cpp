#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "pop_aux_fast.hpp"

namespace v3::pop_aux_fast {
namespace {

using Dbd4b0Fn = std::int64_t(__stdcall*)(const unsigned char*, std::int64_t, unsigned char*);
using E8e400Fn = void(__stdcall*)(void*, const unsigned char*, unsigned char*);
using E91370Fn = const unsigned char*(__stdcall*)(const unsigned char*, const unsigned char*);
using Dbcf90Fn = std::int64_t(__stdcall*)(std::int64_t, PdxArray<std::int64_t>*,
                                          const PdxArray<unsigned char*>*);
using Ae84e0Fn = void(__stdcall*)(unsigned char*);
using PopSizeFn = const std::int64_t*(__stdcall*)(const unsigned char*);
using CultureLookupFn = const unsigned char*(__stdcall*)(const std::int32_t*);
using FilterMatchFn = bool(__stdcall*)(void*, unsigned char*);
using ValidObjFn = bool(__stdcall*)(const unsigned char*);

void* __stdcall noop_alloc(void*, std::size_t, std::size_t) {
    return nullptr;
}

void __stdcall noop_free(void*, void*) {}

constexpr PdxAllocatorVtbl kNoopAllocVtbl{nullptr, &noop_alloc, &noop_free};
constexpr PdxAllocator kNoopAlloc{&kNoopAllocVtbl};

// Per-worker FLS scratch (zero thread_local / emutls / atexit).
struct FlsScratch {
    bool in_dbd4b0 = false;
    bool in_e8e400 = false;

    unsigned char** cand_pops = nullptr;
    std::int64_t* weights = nullptr;
    std::int64_t* weights_copy = nullptr;
    std::size_t dbd_cap = 0;

    unsigned char** shadow_pops = nullptr;
    std::int64_t* shadow_weights = nullptr;
    std::size_t shadow_cap = 0;

    PopSortEntry* sort_items = nullptr;
    PopSortEntry* sort_tmp = nullptr;
    std::size_t sort_cap = 0;
};

void free_fls_block(void* p) noexcept {
    if (p) HeapFree(GetProcessHeap(), 0, p);
}

void WINAPI fls_destroy(void* ptr) {
    auto* s = static_cast<FlsScratch*>(ptr);
    if (!s) return;
    free_fls_block(s->cand_pops);
    free_fls_block(s->weights);
    free_fls_block(s->weights_copy);
    free_fls_block(s->shadow_pops);
    free_fls_block(s->shadow_weights);
    free_fls_block(s->sort_items);
    free_fls_block(s->sort_tmp);
    free_fls_block(s);
}

bool grow_buf(void*& ptr, std::size_t new_count, std::size_t elem_size) noexcept {
    if (elem_size != 0 && new_count > (static_cast<std::size_t>(-1) / elem_size)) return false;
    const std::size_t bytes = new_count * elem_size;
    HANDLE heap = GetProcessHeap();
    void* next = ptr ? HeapReAlloc(heap, 0, ptr, bytes) : HeapAlloc(heap, 0, bytes);
    if (!next) return false;
    ptr = next;
    return true;
}

bool ensure_dbd_cap(FlsScratch& s, std::size_t need) noexcept {
    if (need <= s.dbd_cap) return true;
    std::size_t next = s.dbd_cap ? s.dbd_cap : 64u;
    while (next < need) {
        if (next > (static_cast<std::size_t>(-1) >> 1)) return false;
        next <<= 1;
    }
    void* p0 = s.cand_pops;
    void* p1 = s.weights;
    void* p2 = s.weights_copy;
    const bool ok0 = grow_buf(p0, next, sizeof(unsigned char*));
    s.cand_pops = static_cast<unsigned char**>(p0);
    if (!ok0) return false;
    const bool ok1 = grow_buf(p1, next, sizeof(std::int64_t));
    s.weights = static_cast<std::int64_t*>(p1);
    if (!ok1) return false;
    const bool ok2 = grow_buf(p2, next, sizeof(std::int64_t));
    s.weights_copy = static_cast<std::int64_t*>(p2);
    if (!ok2) return false;
    s.dbd_cap = next;
    return true;
}

bool ensure_shadow_cap(FlsScratch& s, std::size_t need) noexcept {
    if (need <= s.shadow_cap) return true;
    std::size_t next = s.shadow_cap ? s.shadow_cap : 64u;
    while (next < need) {
        if (next > (static_cast<std::size_t>(-1) >> 1)) return false;
        next <<= 1;
    }
    void* p0 = s.shadow_pops;
    void* p1 = s.shadow_weights;
    const bool ok0 = grow_buf(p0, next, sizeof(unsigned char*));
    s.shadow_pops = static_cast<unsigned char**>(p0);
    if (!ok0) return false;
    const bool ok1 = grow_buf(p1, next, sizeof(std::int64_t));
    s.shadow_weights = static_cast<std::int64_t*>(p1);
    if (!ok1) return false;
    s.shadow_cap = next;
    return true;
}

bool ensure_sort_cap(FlsScratch& s, std::size_t need) noexcept {
    if (need <= s.sort_cap) return true;
    std::size_t next = s.sort_cap ? s.sort_cap : 64u;
    while (next < need) {
        if (next > (static_cast<std::size_t>(-1) >> 1)) return false;
        next <<= 1;
    }
    void* p0 = s.sort_items;
    void* p1 = s.sort_tmp;
    const bool ok0 = grow_buf(p0, next, sizeof(PopSortEntry));
    s.sort_items = static_cast<PopSortEntry*>(p0);
    if (!ok0) return false;
    const bool ok1 = grow_buf(p1, next, sizeof(PopSortEntry));
    s.sort_tmp = static_cast<PopSortEntry*>(p1);
    if (!ok1) return false;
    s.sort_cap = next;
    return true;
}

unsigned char* g_image = nullptr;
DWORD g_fls_index = FLS_OUT_OF_INDEXES;
Dbd4b0Fn g_orig_dbd4b0 = nullptr;
E8e400Fn g_orig_e8e400 = nullptr;
E91370Fn g_fn_e91370 = nullptr;
Dbcf90Fn g_fn_dbcf90 = nullptr;
Ae84e0Fn g_fn_ae84e0 = nullptr;
PopSizeFn g_fn_e7a330 = nullptr;
CultureLookupFn g_fn_989840 = nullptr;

PrologueGuard g_guard{};
bool g_shadow = false;
std::atomic<bool> g_installed{false};
std::atomic<bool> g_tripped{false};

std::atomic<std::uint64_t> g_dbd_fast{0};
std::atomic<std::uint64_t> g_dbd_fallback{0};
std::atomic<std::uint64_t> g_dbd_loops{0};
std::atomic<std::uint64_t> g_e8e_fast{0};
std::atomic<std::uint64_t> g_e8e_fallback{0};
std::atomic<std::uint64_t> g_shadow_ok{0};
std::atomic<std::uint64_t> g_shadow_mismatch{0};

FlsScratch* get_scratch() noexcept {
    if (g_fls_index == FLS_OUT_OF_INDEXES) return nullptr;
    auto* s = static_cast<FlsScratch*>(FlsGetValue(g_fls_index));
    if (s) return s;
    s = static_cast<FlsScratch*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(FlsScratch)));
    if (!s) return nullptr;
    if (!FlsSetValue(g_fls_index, s)) {
        free_fls_block(s);
        return nullptr;
    }
    return s;
}

bool env_flag_set(const char* name, bool& is_false, bool& is_true) noexcept {
    char buf[32]{};
    const DWORD n = GetEnvironmentVariableA(name, buf, static_cast<DWORD>(sizeof(buf)));
    if (n == 0 || n >= sizeof(buf)) {
        is_false = false;
        is_true = false;
        return false;
    }
    is_false = is_env_false(buf);
    is_true = is_env_true(buf);
    return true;
}

template<std::size_t N>
bool bytes_match(const unsigned char* base, std::uintptr_t rva,
                 const unsigned char (&sig)[N]) noexcept {
    return std::memcmp(base + rva, sig, N) == 0;
}

bool filter_matches_pop(unsigned char* filter, unsigned char* pop) {
    const std::int32_t cult = load_u<std::int32_t>(filter + 0x00);
    if (cult != -1 && cult != load_u<std::int32_t>(pop + 0x48)) return false;
    const void* rel = load_u<const void*>(filter + 0x08);
    if (rel != nullptr && rel != load_u<const void*>(pop + 0x18)) return false;
    void* pred = load_u<void*>(filter + 0x80);
    if (pred != nullptr) {
        const auto* const* vtbl = load_u<const void* const*>(pred);
        if (!vtbl || !vtbl[2]) return false;
        const auto fn = reinterpret_cast<FilterMatchFn>(const_cast<void*>(vtbl[2]));
        if (!fn(pred, pop)) return false;
    }
    return true;
}

bool compute_weights_exact(const unsigned char* pop_db, const unsigned char* filter,
                           unsigned char* const* pops, std::size_t count,
                           std::int64_t* out_weights, std::int64_t& out_total_size) noexcept {
    out_total_size = 0;
    if (count == 0) return true;
    if (!pop_db) return false;
    const auto* bits = load_u<const std::uint32_t*>(pop_db + 0x00);
    const std::uint64_t cap = load_u<std::uint64_t>(pop_db + 0x18);
    const auto* const* type_pages = load_u<const unsigned char* const*>(pop_db + 0x38);
    const auto* const* size_pages = load_u<const unsigned char* const*>(pop_db + 0x80);
    const auto* weight_table = load_u<const std::int64_t*>(filter + 0x10);
    if (!bits || !size_pages || !type_pages) return false;

    std::int64_t total_size = 0;
    for (std::size_t i = 0; i < count; ++i) {
        out_weights[i] = 0;
        const unsigned char* pop = pops[i];
        if (!pop) return false;
        const std::uint32_t id = load_u<std::uint32_t>(pop + 0x08) & 0x00ffffffu;
        if (static_cast<std::uint64_t>(id) >= cap) continue;
        if (((bits[id >> 5] >> (id & 31u)) & 1u) == 0u) continue;

        const std::size_t page_idx = id >> 10;
        const std::size_t slot_idx = id & 0x3ffu;
        const unsigned char* size_page = size_pages[page_idx];
        if (!size_page) continue;
        const unsigned char* size_entry = size_page + slot_idx * 16u;
        const std::int64_t workforce = load_u<std::int64_t>(size_entry + 0x00);
        const std::int64_t dependents = load_u<std::int64_t>(size_entry + 0x08);

        const unsigned char* type_page = type_pages[page_idx];
        std::int64_t weight = 0;
        if (!type_page) {
            weight = static_cast<std::int64_t>(
                static_cast<std::uint64_t>(workforce) * static_cast<std::uint64_t>(kFixedScale));
        } else {
            const unsigned char* type_slot = type_page + slot_idx * 8u;
            const unsigned char* type_obj = load_u<const unsigned char*>(type_slot);
            if (!type_obj || !weight_table) return false;
            const std::int32_t idx = load_u<std::int32_t>(type_obj + 0x100);
            const std::int64_t mult = weight_table[idx];
            weight = compute_pop_weight(workforce, mult);
        }
        out_weights[i] = weight;
        total_size = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(total_size) +
            static_cast<std::uint64_t>(workforce) +
            static_cast<std::uint64_t>(dependents));
    }
    out_total_size = total_size;
    return true;
}

// Reference read-only double-scan collection matching 0xdbd5e0..0xdbda57 (for SHADOW=1 only).
bool collect_dbd4b0_shadow_ref(const unsigned char* pop_mgr, const unsigned char* state,
                               unsigned char* filter, const unsigned char* pop_db,
                               FlsScratch& s, std::size_t& out_count,
                               std::int64_t& out_total_size) {
    const unsigned char* g0 = g_fn_e91370(pop_mgr, state);
    if (!g0) return false;
    const unsigned char* b0 = load_u<const unsigned char*>(g0 + 0x00);
    const std::int32_t n0 = load_u<std::int32_t>(g0 + 0x0c);
    if (n0 < 0 || (n0 > 0 && !b0)) return false;

    std::size_t reserve = 0;
    for (std::int32_t i = 0; i < n0; ++i) {
        const std::int32_t bc = load_u<std::int32_t>(b0 + static_cast<std::size_t>(i) * 0x18u + 0x0c);
        if (bc < 0) return false;
        reserve += static_cast<std::size_t>(bc);
    }
    if (reserve > 0 && !ensure_shadow_cap(s, reserve)) return false;

    const unsigned char* g1 = g_fn_e91370(pop_mgr, state);
    if (!g1) return false;
    const unsigned char* b1 = load_u<const unsigned char*>(g1 + 0x00);
    const std::int32_t n1 = load_u<std::int32_t>(g1 + 0x0c);
    if (n1 < 0 || (n1 > 0 && !b1)) return false;

    std::size_t cnt = 0;
    for (std::int32_t i = 0; i < n1; ++i) {
        const unsigned char* bucket = b1 + static_cast<std::size_t>(i) * 0x18u;
        auto* const* arr = load_u<unsigned char* const*>(bucket + 0x00);
        const std::int32_t bc = load_u<std::int32_t>(bucket + 0x0c);
        if (bc < 0 || (bc > 0 && !arr)) return false;
        for (std::int32_t j = 0; j < bc; ++j) {
            unsigned char* pop = arr[j];
            if (filter_matches_pop(filter, pop)) {
                if (!ensure_shadow_cap(s, cnt + 1)) return false;
                s.shadow_pops[cnt++] = pop;
            }
        }
    }
    if (cnt == 0 && load_u<std::uint8_t>(filter + 0x88) != 0) {
        const unsigned char* g2 = g_fn_e91370(pop_mgr, state);
        if (!g2) return false;
        const unsigned char* b2 = load_u<const unsigned char*>(g2 + 0x00);
        const std::int32_t n2 = load_u<std::int32_t>(g2 + 0x0c);
        if (n2 < 0 || (n2 > 0 && !b2)) return false;
        for (std::int32_t i = 0; i < n2; ++i) {
            const unsigned char* bucket = b2 + static_cast<std::size_t>(i) * 0x18u;
            auto* const* arr = load_u<unsigned char* const*>(bucket + 0x00);
            const std::int32_t bc = load_u<std::int32_t>(bucket + 0x0c);
            if (bc < 0 || (bc > 0 && !arr)) return false;
            for (std::int32_t j = 0; j < bc; ++j) {
                if (!ensure_shadow_cap(s, cnt + 1)) return false;
                s.shadow_pops[cnt++] = arr[j];
            }
        }
    }
    out_count = cnt;
    return compute_weights_exact(pop_db, filter, s.shadow_pops, cnt, s.shadow_weights,
                                 out_total_size);
}

bool obj_is_valid(const unsigned char* obj) {
    if (!obj) return false;
    const auto* const* vtbl = load_u<const void* const*>(obj);
    if (!vtbl || !vtbl[0]) return false;
    const auto fn = reinterpret_cast<ValidObjFn>(const_cast<void*>(vtbl[0]));
    return fn(obj);
}

std::int64_t __stdcall hook_dbd4b0(const unsigned char* state, std::int64_t amount,
                                   unsigned char* filter) {
    if (!g_image || !single_player(g_image + rva_mp_flag) || !state || !filter) {
        g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
        return g_orig_dbd4b0(state, amount, filter);
    }
    if (g_tripped.load(std::memory_order_acquire) || !g_guard.intact()) {
        if (!g_tripped.load(std::memory_order_relaxed)) {
            g_tripped.store(true, std::memory_order_release);
        }
        g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
        return g_orig_dbd4b0(state, amount, filter);
    }
    FlsScratch* s = get_scratch();
    if (!s || s->in_dbd4b0) {
        g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
        return g_orig_dbd4b0(state, amount, filter);
    }
    const unsigned char* app = load_u<const unsigned char*>(g_image + rva_app_ptr);
    const unsigned char* ctx = app ? load_u<const unsigned char*>(app + 0x608) : nullptr;
    const unsigned char* logic = ctx ? load_u<const unsigned char*>(ctx + 0x120) : nullptr;
    const unsigned char* pop_db = load_u<const unsigned char*>(g_image + rva_pop_db);
    if (!logic || !pop_db) {
        g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
        return g_orig_dbd4b0(state, amount, filter);
    }
    const unsigned char* pop_mgr = logic + 0x1580;

    s->in_dbd4b0 = true;
    struct Guard {
        bool& flag;
        ~Guard() noexcept { flag = false; }
    } guard{s->in_dbd4b0};

    // Single call to pure/idempotent 0xe91370 (vanilla called it 3x).
    const unsigned char* groups = g_fn_e91370(pop_mgr, state);
    if (!groups) {
        g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
        return g_orig_dbd4b0(state, amount, filter);
    }
    const unsigned char* buckets = load_u<const unsigned char*>(groups + 0x00);
    const std::int32_t bucket_count = load_u<std::int32_t>(groups + 0x0c);
    if (bucket_count < 0 || (bucket_count > 0 && !buckets)) {
        g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
        return g_orig_dbd4b0(state, amount, filter);
    }

    // Single-pass filter collection into FLS scratch (preserving exact bucket + slot order).
    std::size_t cand_count = 0;
    for (std::int32_t i = 0; i < bucket_count; ++i) {
        const unsigned char* bucket = buckets + static_cast<std::size_t>(i) * 0x18u;
        auto* const* arr = load_u<unsigned char* const*>(bucket + 0x00);
        const std::int32_t bc = load_u<std::int32_t>(bucket + 0x0c);
        if (bc < 0 || (bc > 0 && !arr)) {
            g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
            return g_orig_dbd4b0(state, amount, filter);
        }
        if (bc == 0) continue;
        if (!ensure_dbd_cap(*s, cand_count + static_cast<std::size_t>(bc))) {
            g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
            return g_orig_dbd4b0(state, amount, filter);
        }
        for (std::int32_t j = 0; j < bc; ++j) {
            unsigned char* pop = arr[j];
            if (filter_matches_pop(filter, pop)) {
                s->cand_pops[cand_count++] = pop;
            }
        }
    }

    // Fallback: if 0 matched and filter+0x88 != 0, collect all pops reusing the same `groups`.
    if (cand_count == 0 && load_u<std::uint8_t>(filter + 0x88) != 0) {
        for (std::int32_t i = 0; i < bucket_count; ++i) {
            const unsigned char* bucket = buckets + static_cast<std::size_t>(i) * 0x18u;
            auto* const* arr = load_u<unsigned char* const*>(bucket + 0x00);
            const std::int32_t bc = load_u<std::int32_t>(bucket + 0x0c);
            if (bc == 0) continue;
            if (!ensure_dbd_cap(*s, cand_count + static_cast<std::size_t>(bc))) {
                g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
                return g_orig_dbd4b0(state, amount, filter);
            }
            std::memcpy(s->cand_pops + cand_count, arr,
                        static_cast<std::size_t>(bc) * sizeof(unsigned char*));
            cand_count += static_cast<std::size_t>(bc);
        }
    }

    if (cand_count > static_cast<std::size_t>(0x7fffffff)) {
        g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
        return g_orig_dbd4b0(state, amount, filter);
    }

    std::int64_t total_size = 0;
    if (!compute_weights_exact(pop_db, filter, s->cand_pops, cand_count, s->weights, total_size)) {
        g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
        return g_orig_dbd4b0(state, amount, filter);
    }

    unsigned char* const* use_pops = s->cand_pops;
    const std::int64_t* use_weights = s->weights;
    std::size_t use_count = cand_count;
    std::int64_t use_total = total_size;

    // Optional SHADOW=1 verification strictly BEFORE RNG-consuming 0xdbcf90 (never double-call RNG!).
    if (g_shadow) {
        std::size_t ref_count = 0;
        std::int64_t ref_total = 0;
        if (!collect_dbd4b0_shadow_ref(pop_mgr, state, filter, pop_db, *s, ref_count, ref_total)) {
            g_tripped.store(true, std::memory_order_release);
            g_shadow_mismatch.fetch_add(1, std::memory_order_relaxed);
            g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
            return g_orig_dbd4b0(state, amount, filter);
        }
        const bool same =
            (ref_count == cand_count) && (ref_total == total_size) &&
            (cand_count == 0 ||
             (std::memcmp(s->shadow_pops, s->cand_pops, cand_count * sizeof(unsigned char*)) == 0 &&
              std::memcmp(s->shadow_weights, s->weights, cand_count * sizeof(std::int64_t)) == 0));
        if (same) {
            g_shadow_ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            g_shadow_mismatch.fetch_add(1, std::memory_order_relaxed);
            g_tripped.store(true, std::memory_order_release);
            if (!ensure_dbd_cap(*s, ref_count)) {
                g_dbd_fallback.fetch_add(1, std::memory_order_relaxed);
                return g_orig_dbd4b0(state, amount, filter);
            }
            use_pops = s->shadow_pops;
            use_weights = s->shadow_weights;
            use_count = ref_count;
            use_total = ref_total;
        }
    }

    std::int64_t rem = amount;
    if (use_count > 0 && use_total > 0) {
        const std::uint8_t repeat = load_u<std::uint8_t>(filter + 0x89);
        const std::int32_t cnt32 = static_cast<std::int32_t>(use_count);
        PdxArray<unsigned char*> cand_hdr{
            const_cast<unsigned char**>(use_pops), cnt32, cnt32, &kNoopAlloc};
        do {
            // 0xdbcf90 frees weights_copy.data via alloc->vtbl[+0x10] before returning.
            // kNoopAlloc prevents freeing FLS memory; re-copy weights on every repeat iteration.
            std::memcpy(s->weights_copy, use_weights, use_count * sizeof(std::int64_t));
            PdxArray<std::int64_t> w_hdr{s->weights_copy, cnt32, cnt32, &kNoopAlloc};
            g_dbd_loops.fetch_add(1, std::memory_order_relaxed);
            rem = g_fn_dbcf90(rem, &w_hdr, &cand_hdr);
        } while (rem > 0 && repeat != 0);
    }

    // Always clean filter scratch before returning (matching 0xdbdb11..0xdbdb19).
    g_fn_ae84e0(filter);
    g_dbd_fast.fetch_add(1, std::memory_order_relaxed);
    return rem;
}

void __stdcall hook_e8e400(void* rcx_unused, const unsigned char* pop_list, unsigned char* out) {
    if (!g_image || !single_player(g_image + rva_mp_flag) || !pop_list || !out) {
        g_e8e_fallback.fetch_add(1, std::memory_order_relaxed);
        g_orig_e8e400(rcx_unused, pop_list, out);
        return;
    }
    if (g_tripped.load(std::memory_order_acquire) || !g_guard.intact()) {
        if (!g_tripped.load(std::memory_order_relaxed)) {
            g_tripped.store(true, std::memory_order_release);
        }
        g_e8e_fallback.fetch_add(1, std::memory_order_relaxed);
        g_orig_e8e400(rcx_unused, pop_list, out);
        return;
    }
    FlsScratch* s = get_scratch();
    if (!s || s->in_e8e400) {
        g_e8e_fallback.fetch_add(1, std::memory_order_relaxed);
        g_orig_e8e400(rcx_unused, pop_list, out);
        return;
    }
    auto* const* src_pops = load_u<unsigned char* const*>(pop_list + 0x50);
    const std::int32_t src_count = load_u<std::int32_t>(pop_list + 0x5c);
    if (src_count < 0 || (src_count > 0 && !src_pops)) {
        g_e8e_fallback.fetch_add(1, std::memory_order_relaxed);
        g_orig_e8e400(rcx_unused, pop_list, out);
        return;
    }
    if (src_count > 0 && !ensure_sort_cap(*s, static_cast<std::size_t>(src_count))) {
        g_e8e_fallback.fetch_add(1, std::memory_order_relaxed);
        g_orig_e8e400(rcx_unused, pop_list, out);
        return;
    }

    s->in_e8e400 = true;
    struct Guard {
        bool& flag;
        ~Guard() noexcept { flag = false; }
    } guard{s->in_e8e400};

    const unsigned char* target_pop = load_u<const unsigned char*>(out + 0x00);
    const void* target_type = load_u<const void*>(out + 0x08);
    if (!target_pop) {
        g_e8e_fallback.fetch_add(1, std::memory_order_relaxed);
        g_orig_e8e400(rcx_unused, pop_list, out);
        return;
    }

    const std::int32_t saved_cult = load_u<std::int32_t>(out + 0x48);
    const unsigned char* saved_rel = load_u<const unsigned char*>(out + 0x50);

    // Single pass: filter out all `*out` (target_pop) and call 0xe7a330 ONCE per element.
    std::size_t n = 0;
    for (std::int32_t i = 0; i < src_count; ++i) {
        unsigned char* p = src_pops[i];
        if (p == target_pop) continue;
        const std::int64_t* pair = g_fn_e7a330(p);
        if (!pair) {
            g_e8e_fallback.fetch_add(1, std::memory_order_relaxed);
            g_orig_e8e400(rcx_unused, pop_list, out);
            return;
        }
        const std::int64_t total = static_cast<std::int64_t>(
            static_cast<std::uint64_t>(pair[0]) + static_cast<std::uint64_t>(pair[1]));
        s->sort_items[n++] = PopSortEntry{p, total};
    }

    // Strict STABLE DESCENDING sort (largest pop first, ties preserve original relative order).
    stable_sort_desc(s->sort_items, n, s->sort_tmp);

    // Exact 3-step fallback state machine matching 0xe8e68f..0xe8e795.
    const std::int32_t target_cult_id = load_u<std::int32_t>(target_pop + 0x48);
    const unsigned char* target_cult = g_fn_989840(&target_cult_id);
    if (!target_cult) {
        g_e8e_fallback.fetch_add(1, std::memory_order_relaxed);
        g_orig_e8e400(rcx_unused, pop_list, out);
        return;
    }
    const std::uint64_t target_heritage = load_u<std::uint64_t>(target_cult + 0x38);

    // Step 1: first matching type + culture heritage -> overwrite out+0x50 (religion).
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char* p = s->sort_items[i].pop;
        if (load_u<const void*>(p + 0x10) != target_type) continue;
        const std::int32_t pc_id = load_u<std::int32_t>(p + 0x48);
        const unsigned char* pc = g_fn_989840(&pc_id);
        if (pc && load_u<std::uint64_t>(pc + 0x38) == target_heritage) {
            store_u<const unsigned char*>(out + 0x50, load_u<const unsigned char*>(p + 0x18));
            break;
        }
    }

    // Step 2: if out+0x50 is still invalid, first matching type + religion -> overwrite out+0x48 (culture).
    const unsigned char* cur_rel = load_u<const unsigned char*>(out + 0x50);
    if (!obj_is_valid(cur_rel)) {
        const void* target_rel = load_u<const void*>(target_pop + 0x18);
        for (std::size_t i = 0; i < n; ++i) {
            const unsigned char* p = s->sort_items[i].pop;
            if (load_u<const void*>(p + 0x10) == target_type &&
                load_u<const void*>(p + 0x18) == target_rel) {
                store_u<std::int32_t>(out + 0x48, load_u<std::int32_t>(p + 0x48));
                break;
            }
        }
    }

    // Step 3: if out+0x50 invalid OR out+0x48 == -1, first matching type -> overwrite BOTH.
    // Note: intentionally runs even when Step 1 set a valid out+0x50 if out+0x48 == -1.
    cur_rel = load_u<const unsigned char*>(out + 0x50);
    const std::int32_t cur_cult = load_u<std::int32_t>(out + 0x48);
    if (!obj_is_valid(cur_rel) || cur_cult == -1) {
        for (std::size_t i = 0; i < n; ++i) {
            const unsigned char* p = s->sort_items[i].pop;
            if (load_u<const void*>(p + 0x10) == target_type) {
                store_u<const unsigned char*>(out + 0x50, load_u<const unsigned char*>(p + 0x18));
                store_u<std::int32_t>(out + 0x48, load_u<std::int32_t>(p + 0x48));
                break;
            }
        }
    }

    if (g_shadow) {
        const std::int32_t fast_cult = load_u<std::int32_t>(out + 0x48);
        const unsigned char* fast_rel = load_u<const unsigned char*>(out + 0x50);
        store_u<std::int32_t>(out + 0x48, saved_cult);
        store_u<const unsigned char*>(out + 0x50, saved_rel);
        g_orig_e8e400(rcx_unused, pop_list, out);
        const std::int32_t ref_cult = load_u<std::int32_t>(out + 0x48);
        const unsigned char* ref_rel = load_u<const unsigned char*>(out + 0x50);
        if (fast_cult == ref_cult && fast_rel == ref_rel) {
            g_shadow_ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            g_shadow_mismatch.fetch_add(1, std::memory_order_relaxed);
            g_tripped.store(true, std::memory_order_release);
            // Keep vanilla's output in `out`.
        }
    }

    g_e8e_fast.fetch_add(1, std::memory_order_relaxed);
}

bool verify_signatures(const unsigned char* base) noexcept {
    if (!base) return false;
    return bytes_match(base, rva_dbd4b0, kSigDbd4b0) &&
           bytes_match(base, rva_e8e400, kSigE8e400) &&
           bytes_match(base, rva_dbcf90, kSigDbcf90) &&
           bytes_match(base, rva_ae84e0, kSigAe84e0) &&
           bytes_match(base, rva_e7a330, kSigE7a330) &&
           bytes_match(base, rva_989840, kSig989840) &&
           bytes_match(base, rva_e91370, kSigE91370) &&
           bytes_match(base, rva_anchor_dbd5e0, kSigAnchorDbd5e0) &&
           bytes_match(base, rva_anchor_dbd8f0, kSigAnchorDbd8f0) &&
           bytes_match(base, rva_anchor_dbdaa1, kSigAnchorDbdaa1) &&
           bytes_match(base, rva_anchor_e8e560, kSigAnchorE8e560) &&
           bytes_match(base, rva_anchor_e8e68f, kSigAnchorE8e68f) &&
           call_rel32_matches(base, rva_call_dbd5e6, rva_e91370) &&
           call_rel32_matches(base, rva_call_dbd674, rva_e91370) &&
           call_rel32_matches(base, rva_call_dbd733, rva_e91370) &&
           call_rel32_matches(base, rva_call_dbdaae, rva_dbcf90) &&
           call_rel32_matches(base, rva_call_dbdb14, rva_ae84e0) &&
           call_rel32_matches(base, rva_call_e8e56c, rva_e7a330) &&
           call_rel32_matches(base, rva_call_e8e697, rva_989840) &&
           call_rel32_matches(base, rva_call_e8e6d2, rva_989840);
}

}  // namespace

bool prepare(unsigned char* base, bool enable, bool allow_wall_hooks) {
    if (!enable || !allow_wall_hooks || !base) return true;
    bool env_off = false;
    bool env_on = false;
    if (env_flag_set("V3PERF_POP_AUX_FAST", env_off, env_on) && env_off) return true;
    if (g_installed.load(std::memory_order_acquire)) return true;

    if (!verify_signatures(base)) return true;

    // Exclude 0xe91370 from PrologueGuard: profiling/calls.cpp hooks it in Profile builds.
    g_guard.reset();
    if (!g_guard.record(base, rva_dbcf90) ||
        !g_guard.record(base, rva_ae84e0) ||
        !g_guard.record(base, rva_e7a330) ||
        !g_guard.record(base, rva_989840)) {
        g_guard.reset();
        return true;
    }

    if (g_fls_index == FLS_OUT_OF_INDEXES) {
        const DWORD idx = FlsAlloc(&fls_destroy);
        if (idx == FLS_OUT_OF_INDEXES) {
            g_guard.reset();
            return true;
        }
        g_fls_index = idx;
    }

    bool sh_off = false;
    bool sh_on = false;
    env_flag_set("V3PERF_POP_AUX_SHADOW", sh_off, sh_on);
    g_shadow = sh_on && !sh_off;

    g_image = base;
    g_fn_e91370 = reinterpret_cast<E91370Fn>(base + rva_e91370);
    g_fn_dbcf90 = reinterpret_cast<Dbcf90Fn>(base + rva_dbcf90);
    g_fn_ae84e0 = reinterpret_cast<Ae84e0Fn>(base + rva_ae84e0);
    g_fn_e7a330 = reinterpret_cast<PopSizeFn>(base + rva_e7a330);
    g_fn_989840 = reinterpret_cast<CultureLookupFn>(base + rva_989840);

    if (MH_CreateHook(base + rva_dbd4b0, reinterpret_cast<void*>(&hook_dbd4b0),
                      reinterpret_cast<void**>(&g_orig_dbd4b0)) != MH_OK) {
        g_guard.reset();
        return true;
    }
    if (MH_CreateHook(base + rva_e8e400, reinterpret_cast<void*>(&hook_e8e400),
                      reinterpret_cast<void**>(&g_orig_e8e400)) != MH_OK) {
        MH_RemoveHook(base + rva_dbd4b0);
        g_orig_dbd4b0 = nullptr;
        g_guard.reset();
        return true;
    }

    g_installed.store(true, std::memory_order_release);
    return true;
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (!buf || cap == 0) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[pop_aux_fast] installed=%u tripped=%u shadow=%u "
        "dbd_fast=%llu dbd_fb=%llu dbd_loops=%llu "
        "e8e_fast=%llu e8e_fb=%llu shadow_ok=%llu shadow_bad=%llu\n",
        g_installed.load(std::memory_order_relaxed) ? 1u : 0u,
        g_tripped.load(std::memory_order_relaxed) ? 1u : 0u,
        g_shadow ? 1u : 0u,
        static_cast<unsigned long long>(g_dbd_fast.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_dbd_fallback.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_dbd_loops.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_e8e_fast.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_e8e_fallback.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_shadow_ok.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_shadow_mismatch.load(std::memory_order_relaxed)));
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

}  // namespace v3::pop_aux_fast
