#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <unordered_map>
#include "pop_set_fast.hpp"
#include "../scheduling/session_reset.hpp"
#ifdef V3_PROFILE
#include "../diag/mp_gui_diag.hpp"
#endif

namespace v3::pop_set_fast {
namespace {

using AddPopFn = void (WINAPI*)(unsigned char* obj, const unsigned char* pop);
using RemovePopFn = void (WINAPI*)(unsigned char* obj, const unsigned char* pop);
using GetCountryFn = unsigned char* (WINAPI*)(const std::uint32_t* cid);
using MarkDirtyFn = void (WINAPI*)(void* dirty, std::uint32_t flag);
using IsValidFn = bool (WINAPI*)(const void* obj);

AddPopFn orig_ig_add = nullptr;
RemovePopFn orig_ig_remove = nullptr;
AddPopFn orig_mov_add = nullptr;
RemovePopFn orig_mov_remove = nullptr;

GetCountryFn native_get_country = nullptr;
MarkDirtyFn native_mark_dirty = nullptr;
unsigned char* image = nullptr;

struct ShadowTable {
    SRWLOCK lock = SRWLOCK_INIT;
    std::unordered_map<std::uintptr_t, ShadowIndex> map{};
    std::unordered_map<std::uintptr_t, NarrowIndex> offsets{};
    std::unordered_map<std::uintptr_t, OffsetIndex> wide{};
    std::uint64_t session = 1;
#ifdef V3_PROFILE
    unsigned long long builds{}, edits{}, failures{};
#endif

    // Only index construction/growth allocates. A failed edit discards this
    // object's cache; native calls and dirty notifications remain outside.
    template<class Edit>
    bool update(std::uint64_t gen, bool local, std::uintptr_t key, std::int32_t len, Edit edit) noexcept {
        AcquireSRWLockExclusive(&lock);
        bool done = false;
        if (session == gen && gen == session_reset::generation()) {
            try {
                if (!local) done = edit(map);
                else if (len > UINT16_MAX || (!wide.empty() && wide.contains(key))) {
                    // Keep the wide table until eviction to avoid rebuilding on every boundary crossing.
                    if (len > UINT16_MAX) offsets.erase(key);
                    done = edit(wide);
                } else done = edit(offsets);
            } catch (...) {
                if (local) {
                    offsets.erase(key);
                    wide.erase(key);
                } else map.erase(key);
#ifdef V3_PROFILE
                ++failures;
#endif
            }
        }
        ReleaseSRWLockExclusive(&lock);
        return done;
    }
};

// Allocated once on prepare() so process exit never triggers static destructor order issues.
ShadowTable* g_ig_table = nullptr;
ShadowTable* g_mov_table = nullptr;

alignas(64) std::atomic<unsigned long long> stat_ig_hits{0};
alignas(64) std::atomic<unsigned long long> stat_ig_fb{0};
alignas(64) std::atomic<unsigned long long> stat_mov_hits{0};
alignas(64) std::atomic<unsigned long long> stat_mov_fb{0};

template<std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline void ig_mark_dirty(const unsigned char* ig) noexcept {
    const std::uint32_t cid = load_u<std::uint32_t>(ig + 0x08);
    unsigned char* country = native_get_country(&cid);
    if (!country) return;
    const auto* vt = load_u<void* const*>(country);
    if (vt && reinterpret_cast<IsValidFn>(vt[1])(country)) {
        native_mark_dirty(country + 0x320, 0u);
    }
}

template<const SetLayout& L>
void handle_add(unsigned char* obj, const unsigned char* pop,
                AddPopFn orig_fn, ShadowTable* table) {
    const auto role = image ? __atomic_load_n(image + rva_mp_flag, __ATOMIC_RELAXED) : 3u;
    if (role > 2u || !obj || !pop || !table) {
        orig_fn(obj, pop);
        return;
    }

    const auto session = session_reset::generation();
    const std::int32_t prev_len = load_u<std::int32_t>(obj + L.arr_len_off);
    // DEADLOCK GUARD: never hold SRWLOCK across orig_fn!
    orig_fn(obj, pop);

    if (session != session_reset::generation()) return;
    const std::int32_t new_len = load_u<std::int32_t>(obj + L.arr_len_off);
    if (new_len == prev_len) return;

    const auto* new_data = load_u<const std::uint32_t*>(obj + L.arr_data_off);
    const std::uint32_t id_lo = load_u<std::uint32_t>(obj + 0x08);
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(obj);

    table->update(session, role == 0, key, new_len, [&](auto& indices) {
        auto it = indices.find(key);
        if (it == indices.end()) return false;
        it->second.on_post_add(id_lo, new_data, prev_len, new_len);
        if (!it->second.valid) indices.erase(it);
#ifdef V3_PROFILE
        else ++table->edits;
#endif
        return true;
    });
}

template<const SetLayout& L, bool IsIg>
void handle_remove(unsigned char* obj, const unsigned char* pop,
                   RemovePopFn orig_fn, ShadowTable* table,
                   std::atomic<unsigned long long>& hits_cnt,
                   std::atomic<unsigned long long>& fb_cnt) {
    const auto role = image ? __atomic_load_n(image + rva_mp_flag, __ATOMIC_RELAXED) : 3u;
    if (role > 2u || !obj || !pop || !table) {
#ifdef V3_PROFILE
        const auto token = mp_gui_diag::week_live.load(std::memory_order_relaxed);
        if (token && token != UINT64_MAX && obj && pop && table && image) {
            static thread_local std::uint32_t rng = (GetCurrentThreadId() * 0x9e3779b9u) | 1u;
            if (mp_gui_diag::sample_remove(rng)) {
                LARGE_INTEGER a{}, b{}, c{};
                QueryPerformanceCounter(&a);
                fb_cnt.fetch_add(1, std::memory_order_relaxed);
                QueryPerformanceCounter(&b);
                orig_fn(obj, pop);
                QueryPerformanceCounter(&c);
                mp_gui_diag::on_remove_sample(token, IsIg, a.QuadPart, b.QuadPart, c.QuadPart);
                return;
            }
        }
#endif
        fb_cnt.fetch_add(1, std::memory_order_relaxed);
        orig_fn(obj, pop);
        return;
    }

    const auto session = session_reset::generation();
    auto* buckets = load_u<Bucket8*>(obj + L.hash_buckets_off);
    const std::int32_t mask = load_u<std::int32_t>(obj + L.hash_mask_off);
    const std::uint8_t max_dist = load_u<std::uint8_t>(obj + L.hash_max_dist_off);
    std::int32_t hash_count = load_u<std::int32_t>(obj + L.hash_count_off);
    auto* arr_data = load_u<std::uint32_t*>(obj + L.arr_data_off);
    std::int32_t arr_len = load_u<std::int32_t>(obj + L.arr_len_off);
    if (!buckets || mask < 0 || arr_len < 0 || hash_count < 0 ||
        (arr_len > 0 && !arr_data)) {
        fb_cnt.fetch_add(1, std::memory_order_relaxed);
        orig_fn(obj, pop);
        return;
    }

    const std::uint32_t pop_id = load_u<std::uint32_t>(pop + 0x08);
    Bucket8* const bucket = find_robin_bucket(buckets, mask, max_dist, pop_id);
    if (!bucket) {
        // Absent from hash set: exact vanilla early return (no scan, no MarkDirty).
        return;
    }

    const std::uintptr_t obj_key = reinterpret_cast<std::uintptr_t>(obj);
    if (arr_len <= kSmallArrayLimit) {
        const std::int32_t new_len =
            (arr_len > 0) ? erase_small_array(arr_data, arr_len, pop_id) : 0;
        if (new_len < arr_len) {
            store_u<std::int32_t>(obj + L.arr_len_off, new_len);
        }
        erase_robin_bucket(bucket, buckets, mask, max_dist, hash_count);
        store_u<std::int32_t>(obj + L.hash_count_off, hash_count);

        table->update(session, role == 0, obj_key, arr_len, [&](auto& indices) {
            return indices.erase(obj_key) != 0;
        });

        if constexpr (IsIg) ig_mark_dirty(obj);
        hits_cnt.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    const std::uint32_t id_lo = load_u<std::uint32_t>(obj + 0x08);
    const bool removed = table->update(session, role == 0, obj_key, arr_len, [&](auto& indices) {
        auto& shadow = indices[obj_key];
#ifdef V3_PROFILE
        const bool build = !shadow.matches_header(id_lo, arr_data, arr_len);
#endif
        if (!shadow.remove_o1(id_lo, arr_data, arr_len, pop_id)) {
            indices.erase(obj_key);
            return false;
        }
        store_u<std::int32_t>(obj + L.arr_len_off, arr_len);
        erase_robin_bucket(bucket, buckets, mask, max_dist, hash_count);
        store_u<std::int32_t>(obj + L.hash_count_off, hash_count);
#ifdef V3_PROFILE
        ++(build ? table->builds : table->edits);
#endif
        if (arr_len <= kSmallArrayLimit || (role == 0 && shadow.pos.oversized()))
            indices.erase(obj_key);
        return true;
    });

    if (!removed) {
        // DEADLOCK GUARD: SRWLOCK already released before orig_fn!
        fb_cnt.fetch_add(1, std::memory_order_relaxed);
        orig_fn(obj, pop);
        return;
    }

    // DEADLOCK GUARD: SRWLOCK already released before GetCountry/vt[1]/MarkDirty!
    if constexpr (IsIg) ig_mark_dirty(obj);
    hits_cnt.fetch_add(1, std::memory_order_relaxed);
}

void WINAPI on_ig_add(unsigned char* obj, const unsigned char* pop) {
    handle_add<kIgLayout>(obj, pop, orig_ig_add, g_ig_table);
}

void WINAPI on_ig_remove(unsigned char* obj, const unsigned char* pop) {
    handle_remove<kIgLayout, true>(obj, pop, orig_ig_remove, g_ig_table, stat_ig_hits, stat_ig_fb);
}

void WINAPI on_mov_add(unsigned char* obj, const unsigned char* pop) {
    handle_add<kMovLayout>(obj, pop, orig_mov_add, g_mov_table);
}

void WINAPI on_mov_remove(unsigned char* obj, const unsigned char* pop) {
    handle_remove<kMovLayout, false>(obj, pop, orig_mov_remove, g_mov_table,
                                     stat_mov_hits, stat_mov_fb);
}

} // namespace

void reset_session() noexcept {
    for (auto* table : {g_ig_table, g_mov_table}) {
        if (!table) continue;
        AcquireSRWLockExclusive(&table->lock);
        table->map.clear();
        table->offsets.clear();
        table->wide.clear();
        table->session = session_reset::generation();
        ReleaseSRWLockExclusive(&table->lock);
    }
}

#ifdef V3_PROFILE
void index_stats(unsigned long long* out) noexcept {
    for (auto* table : {g_ig_table, g_mov_table}) {
        if (!table || !TryAcquireSRWLockShared(&table->lock)) continue;
        auto count = [out](const auto& indices) {
            for (const auto& [_, index] : indices) {
                out[0] += index.len;
                out[1] += index.pos.bytes();
            }
        };
        count(table->offsets);
        count(table->wide);
        out[2] += table->builds;
        out[3] += table->edits;
        out[4] += table->failures;
        ReleaseSRWLockShared(&table->lock);
    }
}
#endif

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;

    // Verify all 6 Victoria 3 1.15.3 24-byte PE signatures before installing hooks.
    if (!matches(base, rva_ig_add_pop,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x40\x83\x3d\x57\x0c\x4b\x04"
                 "\x00\x48\x8b\xda\x48\x8b\xf9\x75") ||
        !matches(base, rva_ig_remove_pop,
                 "\x40\x53\x48\x83\xec\x20\x8b\x42\x08\x4c\x8b\xc9\x48\x63\x59\x44"
                 "\x4c\x8b\x59\x38\x8b\xc8\xc1\xe9") ||
        !matches(base, rva_mov_add_pop,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x57\x48\x83\xec\x40\x83"
                 "\x3d\xa2\xfd\x5f\x04\x00\x48\x8d") ||
        !matches(base, rva_mov_remove_pop,
                 "\x48\x89\x5c\x24\x10\x8b\x42\x08\x4c\x8b\xc9\x48\x63\x99\x0c\x01"
                 "\x00\x00\x4c\x8b\x99\x00\x01\x00") ||
        !matches(base, rva_get_country,
                 "\x48\x83\xec\x58\x48\x8b\x05\x0d\xf4\x31\x05\x8b\x11\x48\x85\xc0"
                 "\x75\x67\x83\xfa\xff\x0f\x84\x8b") ||
        !matches(base, rva_mark_dirty,
                 "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x65\x48\x8b\x04\x25\x58"
                 "\x00\x00\x00\x48\x8b\xf9\xb9\x34")) {
        return false;
    }

    if (!g_ig_table) g_ig_table = new (std::nothrow) ShadowTable();
    if (!g_mov_table) g_mov_table = new (std::nothrow) ShadowTable();
    if (!g_ig_table || !g_mov_table) {
        return false;
    }

    image = base;
    native_get_country = reinterpret_cast<GetCountryFn>(base + rva_get_country);
    native_mark_dirty = reinterpret_cast<MarkDirtyFn>(base + rva_mark_dirty);

    const std::uintptr_t hooks[4] = {
        rva_ig_add_pop, rva_ig_remove_pop, rva_mov_add_pop, rva_mov_remove_pop,
    };
    void* detours[4] = {
        reinterpret_cast<void*>(on_ig_add),
        reinterpret_cast<void*>(on_ig_remove),
        reinterpret_cast<void*>(on_mov_add),
        reinterpret_cast<void*>(on_mov_remove),
    };
    void** origs[4] = {
        reinterpret_cast<void**>(&orig_ig_add),
        reinterpret_cast<void**>(&orig_ig_remove),
        reinterpret_cast<void**>(&orig_mov_add),
        reinterpret_cast<void**>(&orig_mov_remove),
    };

    for (std::size_t i = 0; i < 4; ++i) {
        if (MH_CreateHook(base + hooks[i], detours[i], origs[i]) != MH_OK) {
            for (std::size_t j = 0; j < i; ++j) {
                MH_RemoveHook(base + hooks[j]);
                *origs[j] = nullptr;
            }
            return false;
        }
    }
    return true;
}

void stats(unsigned long long* out) {
    if (!out) return;
    out[0] = stat_ig_hits.load(std::memory_order_relaxed);
    out[1] = stat_ig_fb.load(std::memory_order_relaxed);
    out[2] = stat_mov_hits.load(std::memory_order_relaxed);
    out[3] = stat_mov_fb.load(std::memory_order_relaxed);
}

} // namespace v3::pop_set_fast
