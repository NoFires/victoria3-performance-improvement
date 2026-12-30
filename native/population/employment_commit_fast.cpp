#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "employment_commit_fast.hpp"

// Clean-room MinHook implementation for Victoria 3 1.15.3 (role <= 2 active, role > 2 fallback).
// Hooks:
//   0xa39bd0: jobs (#43) — inline pop-size lookup + fused total sum
//   0xe79b80: support    — empty-table fast exit + single-probe Robin Hood lookup
//   0xe709e0: dependents — eliminate *100000 / 100000 round-trip with overflow/sign guards
//   0x95b640: erase_id   — portable SSE2 scan + order-preserving memmove
namespace v3::employment_commit_fast {
namespace {

constexpr std::size_t rva_mp_flag = 0x5c9d578;
constexpr std::size_t rva_pop_db = 0x5cacfa0;
constexpr std::size_t rva_dep_ratio = 0x5c44a90;
constexpr std::size_t rva_dep_divisor = 0x5c45350;

constexpr std::size_t rva_jobs = 0xa39bd0;
constexpr std::size_t rva_support = 0xe79b80;
constexpr std::size_t rva_dependents = 0xe709e0;
constexpr std::size_t rva_erase_id = 0x95b640;

constexpr std::size_t rva_get_db = 0x7dc440;
constexpr std::size_t rva_resize_buckets = 0x98b0f0;
constexpr std::size_t rva_pop_size = 0xe7a330;
constexpr std::size_t rva_support_map = 0xea11a0;

using JobsFn = void(WINAPI*)(unsigned char*, unsigned char*);
using SupportFn = void*(WINAPI*)(unsigned char*, std::uint32_t);
using DependentsFn = std::int64_t*(WINAPI*)(unsigned char*, std::int64_t*);
using EraseIdFn = std::uint8_t(WINAPI*)(unsigned char*, const std::uint32_t*);

using GetDbSlotFn = unsigned char* const*(WINAPI*)();
using ResizeBucketsFn = void(WINAPI*)(unsigned char*, std::int32_t, const std::int64_t*);
using PopSizeFn = const std::int64_t*(WINAPI*)(unsigned char*);
using IsValidFn = bool(WINAPI*)(unsigned char*);

unsigned char* g_image = nullptr;
JobsFn g_orig_jobs = nullptr;
SupportFn g_orig_support = nullptr;
DependentsFn g_orig_dependents = nullptr;
EraseIdFn g_orig_erase_id = nullptr;

GetDbSlotFn g_get_db = nullptr;
ResizeBucketsFn g_resize_buckets = nullptr;
PopSizeFn g_pop_size = nullptr;

template<typename T>
inline T load_u(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template<typename T>
inline void store_u(void* p, T v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

template<std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

inline bool mp_blocked() noexcept {
    return !g_image || __atomic_load_n(g_image + rva_mp_flag, __ATOMIC_ACQUIRE) > 2;
}

inline std::int64_t read_pop_size_inline(unsigned char* pop) noexcept {
    auto* const* vtbl = load_u<void* const*>(pop);
    if (!vtbl || !vtbl[1]) return *g_pop_size(pop);
    if (!reinterpret_cast<IsValidFn>(vtbl[1])(pop)) return 0;
    const auto* pop_db = load_u<const unsigned char*>(g_image + rva_pop_db);
    const std::uint32_t id = load_u<std::uint32_t>(pop + 8) & 0x00ffffffu;
    const auto* entry = pop_db_lookup_paged(pop_db, 0x80, 16u, id);
    if (!entry) return *g_pop_size(pop);
    return load_u<std::int64_t>(entry);
}

void WINAPI on_jobs(unsigned char* out_obj, unsigned char* building) {
    if (mp_blocked() || !out_obj || !building) {
        g_orig_jobs(out_obj, building);
        return;
    }
    auto* const* db_slot = g_get_db();
    const unsigned char* db = db_slot ? *db_slot : nullptr;
    if (!db || load_u<std::int32_t>(db + 0xf08) != 0) {
        g_orig_jobs(out_obj, building);
        return;
    }
    const std::int32_t pops_count = load_u<std::int32_t>(out_obj + 0x24);
    if (pops_count < 0) {
        g_orig_jobs(out_obj, building);
        return;
    }
    void* const* pops = load_u<void* const*>(out_obj + 0x18);
    if (pops_count > 0 && !pops) {
        g_orig_jobs(out_obj, building);
        return;
    }

    store_u<std::int32_t>(out_obj + 0x3c, 0);
    const std::int32_t num_types = load_u<std::int32_t>(db + 0x8c);
    const std::int64_t zero = 0;
    g_resize_buckets(out_obj + 0x30, num_types, &zero);

    auto* buckets = load_u<std::int64_t*>(out_obj + 0x30);
    const std::int32_t buckets_count = load_u<std::int32_t>(out_obj + 0x3c);
    std::int64_t total = 0;
    if (!jobs_accumulate_fused(pops, pops_count, buckets, buckets_count, total,
                               read_pop_size_inline)) {
        g_orig_jobs(out_obj, building);
        return;
    }

    store_u<std::int64_t>(out_obj + 0x00, total);
    store_u<std::int64_t>(out_obj + 0x08, total);

    const auto* rdx = load_u<const unsigned char*>(building + 0xf0);
    const auto* flags_obj = load_u<const unsigned char*>(rdx + 0x168);
    if (((load_u<std::uint32_t>(flags_obj + 0x40) >> 10) & 1u) != 0u) {
        const auto* spec_obj = load_u<const unsigned char*>(rdx + 0x4d8);
        const std::int32_t idx = load_u<std::int32_t>(spec_obj + 0x10);
        if (idx >= 0 && idx < load_u<std::int32_t>(building + 0x8c)) {
            const auto* arr = load_u<const std::int64_t*>(building + 0x80);
            if (arr[idx] > 0) {
                auto* const* db2_slot = g_get_db();
                const unsigned char* db2 = db2_slot ? *db2_slot : nullptr;
                if (!db2) {
                    g_orig_jobs(out_obj, building);
                    return;
                }
                const auto* sub_obj = load_u<const unsigned char*>(db2 + 0xf70);
                const std::int32_t sub_idx = load_u<std::int32_t>(sub_obj + 0x10);
                if (sub_idx < 0 || sub_idx >= buckets_count || !buckets) {
                    g_orig_jobs(out_obj, building);
                    return;
                }
                store_u<std::int64_t>(out_obj + 0x08, total - buckets[sub_idx]);
            }
        }
    }
}

void* WINAPI on_support(unsigned char* pop, std::uint32_t key) {
    if (mp_blocked() || !pop) {
        return g_orig_support(pop, key);
    }
    const auto* pop_db = load_u<const unsigned char*>(g_image + rva_pop_db);
    const std::uint32_t id = load_u<std::uint32_t>(pop + 8) & 0x00ffffffu;
    const auto* table = pop_db_lookup_paged(pop_db, 0xc8, 40u, id);
    if (!table) {
        return g_orig_support(pop, key);
    }
    return support_map_lookup(table, key);
}

std::int64_t* WINAPI on_dependents(unsigned char* pop, std::int64_t* out) {
    if (mp_blocked() || !pop || !out) {
        return g_orig_dependents(pop, out);
    }
    const auto* pop_db = load_u<const unsigned char*>(g_image + rva_pop_db);
    auto* const* vtbl = load_u<void* const*>(pop);
    std::int64_t s0 = 0;
    std::int64_t s1 = 0;
    if (!vtbl || !vtbl[1]) {
        const std::int64_t* pair = g_pop_size(pop);
        s0 = pair[0];
        s1 = pair[1];
    } else if (reinterpret_cast<IsValidFn>(vtbl[1])(pop)) {
        const std::uint32_t id = load_u<std::uint32_t>(pop + 8) & 0x00ffffffu;
        const auto* entry = pop_db_lookup_paged(pop_db, 0x80, 16u, id);
        if (!entry) {
            return g_orig_dependents(pop, out);
        }
        s0 = load_u<std::int64_t>(entry);
        s1 = load_u<std::int64_t>(entry + 8);
    }
    const std::int64_t r9 = load_u<std::int64_t>(g_image + rva_dep_ratio);
    const std::int64_t r11 = load_u<std::int64_t>(g_image + rva_dep_divisor);
    std::int64_t result = 0;
    if (!dependents_fast_calc(s0, s1, r9, r11, result)) {
        return g_orig_dependents(pop, out);
    }
    *out = result;
    return out;
}

std::uint8_t WINAPI on_erase_id(unsigned char* vec, const std::uint32_t* target_ptr) {
    if (mp_blocked() || !vec) {
        return g_orig_erase_id(vec, target_ptr);
    }
    std::int32_t count = load_u<std::int32_t>(vec + 0x0c);
    if (count <= 0) return 0;
    if (!target_ptr) {
        return g_orig_erase_id(vec, target_ptr);
    }
    auto* data = load_u<std::uint32_t*>(vec);
    if (!data) {
        return g_orig_erase_id(vec, target_ptr);
    }
    const std::uint8_t erased = erase_u32_first_sse2(data, count, *target_ptr);
    if (erased) {
        store_u<std::int32_t>(vec + 0x0c, count);
    }
    return erased;
}

}  // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;

    // Verify all 4 target 24-byte signatures plus 4 helper 24-byte signatures (Victoria 3 1.15.3).
    if (!matches(base, rva_jobs,
                 "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57"
                 "\x41\x54\x41\x55\x41\x56\x41\x57") ||
        !matches(base, rva_support,
                 "\x89\x54\x24\x10\x53\x48\x83\xec\x20\x8b\xda\xe8\x10\x76\x02\x00"
                 "\x4c\x8b\xc8\x0f\xb6\xcb\x81\xf1") ||
        !matches(base, rva_dependents,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\xda\xe8\x3e\x99"
                 "\x00\x00\x4c\x8b\x0d\x97\x40\xdd") ||
        !matches(base, rva_erase_id,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x4c\x63\x41\x0c\x33\xdb"
                 "\x48\x8b\xf9\x45\x85\xc0\x7e\x17") ||
        !matches(base, rva_get_db,
                 "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57"
                 "\x41\x54\x41\x55\x41\x56\x41\x57") ||
        !matches(base, rva_resize_buckets,
                 "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x49"
                 "\x8b\xf0\x8b\xfa\x48\x8b\xd9\x3b") ||
        !matches(base, rva_pop_size,
                 "\x40\x53\x48\x83\xec\x30\x48\x8b\x01\x48\x8b\xd9\xff\x50\x08\x84"
                 "\xc0\x75\x0d\x48\x8d\x05\xe6\x56") ||
        !matches(base, rva_support_map,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x8b\x59\x08\x48\x8b\x3d"
                 "\xec\xbd\xe0\x04\x81\xe3\xff\xff")) {
        return false;
    }

    g_image = base;
    g_get_db = reinterpret_cast<GetDbSlotFn>(base + rva_get_db);
    g_resize_buckets = reinterpret_cast<ResizeBucketsFn>(base + rva_resize_buckets);
    g_pop_size = reinterpret_cast<PopSizeFn>(base + rva_pop_size);

    if (MH_CreateHook(base + rva_jobs, reinterpret_cast<void*>(on_jobs),
                      reinterpret_cast<void**>(&g_orig_jobs)) != MH_OK ||
        MH_CreateHook(base + rva_support, reinterpret_cast<void*>(on_support),
                      reinterpret_cast<void**>(&g_orig_support)) != MH_OK ||
        MH_CreateHook(base + rva_dependents, reinterpret_cast<void*>(on_dependents),
                      reinterpret_cast<void**>(&g_orig_dependents)) != MH_OK ||
        MH_CreateHook(base + rva_erase_id, reinterpret_cast<void*>(on_erase_id),
                      reinterpret_cast<void**>(&g_orig_erase_id)) != MH_OK) {
        return false;
    }
    return true;
}

}  // namespace v3::employment_commit_fast
