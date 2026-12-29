#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "migration_commit.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::migration_commit {
namespace {

using MarketWalkFn = int (WINAPI*)(void* country, void** wrap_pp);
using StateCommitFn = void (WINAPI*)(const unsigned char* src_state, unsigned char* ctx,
                                     unsigned char* out_vec);
using CalcSharesFn = void (WINAPI*)(const unsigned char* culture, const unsigned char* src_state,
                                    std::int64_t rem_emig, const unsigned char* dst_vec,
                                    const unsigned char* accept_map, std::int64_t* total_out,
                                    unsigned char* dst_shares);

// 0x15b1700 takes 6 Win64 args: empty_vec is in arg 6 ([rsp+0x28], callee [rbp+0x68]);
// arg 5 ([rsp+0x20], callee [rbp+0x60]) is an unused spill slot.
using InsertB1700Fn = InsertResult* (WINAPI*)(unsigned char* local_map, InsertResult* out,
                                              std::uint32_t hash, const std::uint32_t* key,
                                              void* dummy_tag, const NativeVec* empty_vec);
using DestroyLocalMapFn = void (WINAPI*)(unsigned char* local_map);
using SortOutSmallFn = MigRec32* (WINAPI*)(MigRec32* first, MigRec32* last);
using SortOutLargeFn = void (WINAPI*)(MigRec32* first, MigRec32* last, std::int64_t count,
                                      MigRec32* buf, std::int64_t buf_cap, std::uint8_t pred_byte);
using DstCultureMultFn = std::int64_t* (WINAPI*)(const unsigned char* dst_state, std::int64_t* out,
                                                 std::uint32_t culture_id);
using StatePopGroupsFn = const unsigned char* (WINAPI*)(const unsigned char* market_plus_1580,
                                                        const unsigned char* src_state);
using PopSizePairFn = const std::int64_t* (WINAPI*)(const unsigned char* pop);
using PopCanMigrateFn = std::int32_t (WINAPI*)(const unsigned char* pop);
using PopTypeModKeyFn = std::uint16_t (WINAPI*)(const unsigned char* pop_type, std::int32_t kind);
using StateRegionObjFn = const unsigned char* (WINAPI*)(const unsigned char* state);
using CultureHomelandFn = bool (WINAPI*)(const unsigned char* culture, std::uint64_t state_90_key);
using ReadModFn = std::int64_t* (WINAPI*)(const void* mod_map_plus10, std::int64_t* out,
                                          std::uint16_t key);
using FindSrcCultPopFn = const unsigned char** (WINAPI*)(const unsigned char* map_ptr,
                                                         const unsigned char** out,
                                                         const std::uint32_t* culture_id);

MarketWalkFn orig_market_walk = nullptr;
StateCommitFn orig_state_commit = nullptr;
CalcSharesFn orig_calc_shares = nullptr;

InsertB1700Fn native_insert_b1700 = nullptr;
DestroyLocalMapFn native_destroy_local_map = nullptr;
SortOutSmallFn native_sort_out_small = nullptr;
SortOutLargeFn native_sort_out_large = nullptr;
DstCultureMultFn native_dst_culture_mult = nullptr;
StatePopGroupsFn native_state_pop_groups = nullptr;
PopSizePairFn native_pop_size_pair = nullptr;
PopCanMigrateFn native_pop_can_migrate = nullptr;
PopTypeModKeyFn native_pop_type_mod_key = nullptr;
StateRegionObjFn native_state_region_obj = nullptr;
CultureHomelandFn native_culture_has_homeland = nullptr;
ReadModFn native_read_mod = nullptr;
FindSrcCultPopFn native_find_src_cult_pop = nullptr;

unsigned char* image = nullptr;
std::uintptr_t image_base = 0;

std::atomic<unsigned long long> states_fast{};
std::atomic<unsigned long long> fallbacks{};
std::atomic<unsigned long long> moves_fast{};
std::atomic<unsigned long long> ef070_fast{};

thread_local MarketCache tls_cache{};
thread_local std::uint64_t tls_session = 1;
thread_local bool tls_in_ecae0 = false;
thread_local bool tls_in_ef070 = false;

template<std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

const unsigned char* env_get_pop_groups(const unsigned char* market_plus_1580,
                                        const unsigned char* src_state, void*) {
    return native_state_pop_groups(market_plus_1580, src_state);
}

void env_get_pop_size_pair(const unsigned char* pop, std::int64_t& a, std::int64_t& b, void*) {
    const std::int64_t* ab = native_pop_size_pair(pop);
    a = ab[0];
    b = ab[1];
}

std::uint16_t env_get_pop_type_mod_key(const unsigned char* pop_type, void*) {
    return native_pop_type_mod_key(pop_type, 0x12);
}

std::int64_t env_read_modifier(const void* mod_map_plus10, std::uint16_t key, void*) {
    std::int64_t val = 0;
    native_read_mod(mod_map_plus10, &val, key);
    return val;
}

std::int32_t env_pop_can_migrate(const unsigned char* pop, void*) {
    return native_pop_can_migrate(pop);
}

std::int64_t env_dst_culture_mult(const unsigned char* dst_state, std::uint32_t culture_id, void*) {
    std::int64_t mult = 0;
    native_dst_culture_mult(dst_state, &mult, culture_id);
    return mult;
}

std::uint64_t env_get_state_90_key(const unsigned char* state, void*) {
    const unsigned char* reg = native_state_region_obj(state);
    return load_u<std::uint64_t>(reg + 0x90);
}

bool env_culture_has_homeland(const unsigned char* culture, std::uint64_t state_90_key, void*) {
    return native_culture_has_homeland(culture, state_90_key);
}

std::int64_t env_find_src_cult_pop(const unsigned char* src_state, std::uint32_t culture_id, void*) {
    const unsigned char* map_ptr = src_state + off_state_cult_pop_map;
    const unsigned char* slot = nullptr;
    native_find_src_cult_pop(map_ptr, &slot, &culture_id);
    const auto mask = load_u<std::int32_t>(map_ptr + 0x14);
    const auto probe = load_u<std::uint8_t>(map_ptr + 0x18);
    const auto* base_slots = load_u<const unsigned char*>(map_ptr + 0x08);
    const auto* end_slot = base_slots +
        (static_cast<std::int64_t>(mask) + static_cast<std::int64_t>(probe) + 1) * stride_map18;
    if (!slot || slot == end_slot) return 0;
    return load_u<std::int64_t>(slot + 0x10);
}

void env_insert_b1700(unsigned char* local_map, InsertResult* out, std::uint32_t hash,
                      const std::uint32_t* key, const NativeVec* empty_vec, void*) {
    native_insert_b1700(local_map, out, hash, key, nullptr, empty_vec);
}

void env_destroy_local_map(unsigned char* local_map, void*) {
    native_destroy_local_map(local_map);
}

void env_sort_out_records(MigRec32* first, std::int64_t count, MigRec32* buf,
                          std::int64_t buf_cap, void*) {
    if (count <= 32) {
        native_sort_out_small(first, first + count);
    } else {
        native_sort_out_large(first, first + count, count, buf, buf_cap, 0u);
    }
}

bool build_commit_env(CommitEnv& env) noexcept {
    const void* cultures_tbl = load_u<const void*>(image + rva_cultures_tbl);
    const void* null_culture = load_u<const void*>(image + rva_null_culture);
    const void* countries_tbl = load_u<const void*>(image + rva_countries_tbl);
    const void* null_country = load_u<const void*>(image + rva_null_country);
    const void* states_tbl = load_u<const void*>(image + rva_states_tbl);
    const void* null_state = load_u<const void*>(image + rva_null_state);
    const void* a218c0_tbl = load_u<const void*>(image + rva_a218c0_tbl);
    const void* null_a218c0 = load_u<const void*>(image + rva_null_a218c0);
    if (!cultures_tbl || !null_culture || !countries_tbl || !null_country ||
        !states_tbl || !null_state || !a218c0_tbl || !null_a218c0) {
        return false;
    }

    env.cultures_tbl = cultures_tbl;
    env.null_culture = null_culture;
    env.countries_tbl = countries_tbl;
    env.null_country = null_country;
    env.states_tbl = states_tbl;
    env.null_state = null_state;
    env.a218c0_tbl = a218c0_tbl;
    env.null_a218c0 = null_a218c0;
    env.expected_alloc = image_base + rva_allocator;
    env.local_map_sentinel = image_base + rva_local_map_sentinel;

    env.g.min_state_pop = load_u<std::int64_t>(image + rva_min_state_pop);
    env.g.min_move_frac = load_u<std::int64_t>(image + rva_min_move_frac);
    env.g.discrim_bonus = load_u<std::int64_t>(image + rva_discrim_bonus);
    env.g.homeland_bonus = load_u<std::int64_t>(image + rva_homeland_bonus);
    env.g.min_attr_diff = load_u<std::int64_t>(image + rva_min_attr_diff);
    env.g.base_mig_mul = load_u<std::int64_t>(image + rva_base_mig_mul);
    env.g.pop_mig_div = load_u<std::int64_t>(image + rva_pop_mig_div);
    env.g.min_accept_key = load_u<std::uint16_t>(image + rva_min_accept_key);
    env.g.default_accept = load_u<std::int32_t>(image + rva_default_accept);

    env.get_pop_groups = env_get_pop_groups;
    env.get_pop_size_pair = env_get_pop_size_pair;
    env.get_pop_type_mod_key = env_get_pop_type_mod_key;
    env.read_modifier = env_read_modifier;
    env.pop_can_migrate = env_pop_can_migrate;
    env.dst_culture_mult = env_dst_culture_mult;
    env.get_state_90_key = env_get_state_90_key;
    env.culture_has_homeland = env_culture_has_homeland;
    env.find_src_cult_pop = env_find_src_cult_pop;
    env.insert_b1700 = env_insert_b1700;
    env.destroy_local_map = env_destroy_local_map;
    env.sort_out_records = env_sort_out_records;
    return true;
}

int WINAPI on_market_walk(void* country, void** wrap_pp) {
    if (!image ||
        __atomic_load_n(image + rva_mp_flag, __ATOMIC_ACQUIRE) > 2 ||
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - image_base != rva_market_walk_ret ||
        tls_cache.active) {
        return orig_market_walk(country, wrap_pp);
    }

    if (session_reset::changed(tls_session)) {
        // begin_market invalidates the lookup tables without freeing scratch capacity.
        tls_cache.emig_pops.clear();
        tls_cache.culture_targets.clear();
        tls_cache.sorted_dsts.clear();
        tls_cache.dst_shares_scratch.clear();
        tls_cache.sort_scratch.clear();
    }
    struct MarketScopeGuard {
        MarketCache& mc;
        ~MarketScopeGuard() noexcept { mc.end_market(); }
    } scope{tls_cache};
    try {
        tls_cache.begin_market();
    } catch (const std::bad_alloc&) {
        tls_cache.end_market();
    }

    return orig_market_walk(country, wrap_pp);
}

void WINAPI on_state_commit(const unsigned char* src_state, unsigned char* ctx,
                            unsigned char* out_vec) {
    if (!image || !tls_cache.active || tls_in_ecae0 || tls_session != session_reset::generation() ||
        __atomic_load_n(image + rva_mp_flag, __ATOMIC_ACQUIRE) > 2 ||
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - image_base != rva_state_commit_ret ||
        !src_state || !ctx || !out_vec) {
        fallbacks.fetch_add(1, std::memory_order_relaxed);
        orig_state_commit(src_state, ctx, out_vec);
        return;
    }

    CommitEnv env{};
    if (!build_commit_env(env)) {
        fallbacks.fetch_add(1, std::memory_order_relaxed);
        orig_state_commit(src_state, ctx, out_vec);
        return;
    }

    struct ReentryGuard {
        bool& flag;
        explicit ReentryGuard(bool& f) noexcept : flag(f) { flag = true; }
        ~ReentryGuard() noexcept { flag = false; }
    } guard(tls_in_ecae0);

    std::uint64_t moves_done = 0;
    std::uint64_t ef070_calls = 0;
    if (run_ecae0_fast(env, tls_cache, src_state, ctx, out_vec, moves_done, ef070_calls)) {
        states_fast.fetch_add(1, std::memory_order_relaxed);
        if (moves_done) moves_fast.fetch_add(moves_done, std::memory_order_relaxed);
        if (ef070_calls) ef070_fast.fetch_add(ef070_calls, std::memory_order_relaxed);
        return;
    }

    fallbacks.fetch_add(1, std::memory_order_relaxed);
    orig_state_commit(src_state, ctx, out_vec);
}

void WINAPI on_calc_shares(const unsigned char* culture, const unsigned char* src_state,
                           std::int64_t rem_emig, const unsigned char* dst_vec,
                           const unsigned char* accept_map, std::int64_t* total_out,
                           unsigned char* dst_shares) {
    if (!image || !tls_cache.active || tls_in_ef070 || tls_in_ecae0 || tls_session != session_reset::generation() ||
        __atomic_load_n(image + rva_mp_flag, __ATOMIC_ACQUIRE) > 2 ||
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - image_base != rva_calc_shares_ret) {
        orig_calc_shares(culture, src_state, rem_emig, dst_vec, accept_map, total_out, dst_shares);
        return;
    }

    CommitEnv env{};
    if (!build_commit_env(env)) {
        orig_calc_shares(culture, src_state, rem_emig, dst_vec, accept_map, total_out, dst_shares);
        return;
    }

    struct ReentryGuard {
        bool& flag;
        explicit ReentryGuard(bool& f) noexcept : flag(f) { flag = true; }
        ~ReentryGuard() noexcept { flag = false; }
    } guard(tls_in_ef070);

    if (run_ef070_fast(env, tls_cache, culture, src_state, rem_emig, dst_vec,
                       accept_map, total_out, dst_shares)) {
        ef070_fast.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    orig_calc_shares(culture, src_state, rem_emig, dst_vec, accept_map, total_out, dst_shares);
}

} // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;

    // Verify Victoria 3 1.15.3 PE signatures for all 3 hooks, call sites, and helpers.
    if (!matches(base, rva_market_walk,
                 "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57"
                 "\x48\x8b\xec\x48\x81\xec\x80\x00\x00\x00\x4c\x8b\xe2\x4c\x8b\xe9") ||
        !matches(base, rva_market_walk_site,
                 "\x48\x8d\x95\x88\x12\x00\x00\x48\x8b\xce\xe8\x48\xce\x0a\x00\xc5") ||
        !matches(base, rva_state_commit,
                 "\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55"
                 "\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x88") ||
        !matches(base, rva_state_commit_site,
                 "\x4c\x8b\x47\x08\x48\x8b\xc8\x48\x8b\x17\xe8\x21\x58\xf4\xff\x48") ||
        !matches(base, rva_calc_shares,
                 "\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55"
                 "\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\xb8\x28\x11\x00\x00") ||
        !matches(base, rva_calc_shares_site,
                 "\x4c\x8b\xcb\x4d\x8b\x45\x08\x49\x8b\xd6\x48\x8b\xce\xe8\xa3\x1b"
                 "\x00\x00\x48\x83") ||
        !matches(base, rva_is_discrim,
                 "\x44\x89\x44\x24\x18\x53\x55\x56\x57\x41\x54\x41\x56\x41\x57\x48"
                 "\x83\xec\x40\x4c\x8b\x09\x4c\x8b\xf1\x44\x8b\x52\x18\x48\x8b\xf2") ||
        !matches(base, rva_calc_pair_share,
                 "\x48\x89\x5c\x24\x18\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41"
                 "\x55\x41\x56\x41\x57\x48\x83\xec\x20\x48\x8b\x9a\x98\x0c\x00\x00") ||
        !matches(base, rva_prng_step,
                 "\x40\x53\x57\x48\x83\xec\x28\x8b\x42\x18\x48\x8b\xf9\x8b\x5a\x14"
                 "\x48\x8d\x4c\x24\x40\x89\x44\x24\x40\xe8\x52\x7a\x24\xff\x4c\x8b") ||
        !matches(base, rva_insert_b1700,
                 "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57"
                 "\x48\x8b\xec\x48\x83\xec\x70\x4d\x8b\xf9\x4d\x63\xe0\x4c\x8b\xf2") ||
        !matches(base, rva_ecae0_insert_arg6, "\x48\x89\x44\x24\x28") ||
        !matches(base, rva_b1700_read_arg6, "\x48\x8b\x55\x68") ||
        !matches(base, rva_destroy_local_map,
                 "\x48\x89\x5c\x24\x18\x56\x48\x83\xec\x20\x48\x8b\x59\x08\x48\x8d"
                 "\x05\xb3\xeb\xed\x03\x48\x8b\xf1\x48\x3b\xd8\x74\x5a\x48\x89\x7c") ||
        !matches(base, rva_sort_out_small,
                 "\x48\x89\x74\x24\x10\x57\x48\x83\xec\x40\x48\x8b\xfa\x48\x8b\xf1"
                 "\x48\x3b\xca\x0f\x84\x9f\x00\x00\x00\x48\x89\x5c\x24\x50\x48\x8d") ||
        !matches(base, rva_sort_out_large,
                 "\x40\x55\x57\x41\x54\x41\x56\x48\x83\xec\x48\x4d\x8b\xe1\x49\x8b"
                 "\xf8\x4c\x8b\xf2\x48\x8b\xe9\x49\x83\xf8\x20\x7f\x0f\x48\x83\xc4") ||
        !matches(base, rva_dst_culture_mult,
                 "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\xd9\x48\xc7\x02"
                 "\xa0\x86\x01\x00\x48\x8b\x99\x70\x13\x00\x00\x4c\x8b\xd2\x48\x63") ||
        !matches(base, rva_state_pop_groups,
                 "\x48\x83\xec\x28\x4c\x8b\xc9\x8b\x42\x08\x8b\xd0\x81\xe2\xff\xff"
                 "\xff\x00\x3b\x91\xb4\x00\x00\x00\x73\x2f\x44\x8b\xc2\x48\x8b\x91") ||
        !matches(base, rva_pop_size_pair,
                 "\x40\x53\x48\x83\xec\x30\x48\x8b\x01\x48\x8b\xd9\xff\x50\x08\x84"
                 "\xc0\x75\x0d\x48\x8d\x05\xe6\x56\x89\x03\x48\x83\xc4\x30\x5b\xc3") ||
        !matches(base, rva_pop_can_migrate,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\xd9\xe8\xae\x7c"
                 "\x00\x00\x48\x8b\xcb\x48\x8b\x50\x08\x8b\x7a\x44\xe8\xdf\x0d\x02") ||
        !matches(base, rva_lookup_state,
                 "\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0"
                 "\x75\x67\x83\xfa\xff\x0f\x84\x8b\x00\x00\x00\x48\x8d\x15\x6e\x74") ||
        !matches(base, rva_pop_type_mod_key,
                 "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x40\x44\x8b\xc2\x8b\xda\x48"
                 "\x8b\xf9\x41\x83\xe8\x09\x0f\x84\xad\x00\x00\x00\x41\x83\xe8\x01") ||
        !matches(base, rva_lookup_a218c0,
                 "\x48\x83\xec\x58\x48\x8b\x05\x35\xb0\x28\x05\x8b\x11\x48\x85\xc0"
                 "\x75\x67\x83\xfa\xff\x0f\x84\x8b\x00\x00\x00\x48\x8d\x15\x0e\xb3") ||
        !matches(base, rva_state_region_obj,
                 "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x83\x3d\xb7\xa9\x68\x04"
                 "\x00\x48\x8b\xf9\x75\x18\x48\x8d\x05\x63\x44\xed\x04\x48\x8d\x0d") ||
        !matches(base, rva_culture_has_homeland,
                 "\x48\x89\x7c\x24\x08\x48\x63\x79\x54\x4c\x8b\xd9\x4c\x8b\xd2\x0f"
                 "\xb6\xc2\x35\xc5\x9d\x1c\x81\x44\x69\xc0\x93\x01\x00\x01\x48\x8b") ||
        !matches(base, rva_read_modifier,
                 "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\x59\x08\x4c\x8b"
                 "\xd1\x48\x63\x59\x14\x48\x8b\xfa\x41\x0f\xb6\xc0\x35\xc5\x9d\x1c") ||
        !matches(base, rva_find_src_cult_pop,
                 "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x48\x8b\x59\x08\x4c\x8b"
                 "\xd9\x48\x63\x79\x14\x4c\x8b\xd2\x41\x0f\xb6\x00\x35\xc5\x9d\x1c")) {
        return false;
    }

    auto* methods = *reinterpret_cast<void***>(base + rva_allocator);
    if (methods != reinterpret_cast<void**>(base + rva_alloc_vtable) ||
        methods[1] != base + rva_alloc_fn ||
        methods[2] != base + rva_free_fn) {
        return false;
    }

    image = base;
    image_base = reinterpret_cast<std::uintptr_t>(base);

    native_insert_b1700 = reinterpret_cast<InsertB1700Fn>(base + rva_insert_b1700);
    native_destroy_local_map = reinterpret_cast<DestroyLocalMapFn>(base + rva_destroy_local_map);
    native_sort_out_small = reinterpret_cast<SortOutSmallFn>(base + rva_sort_out_small);
    native_sort_out_large = reinterpret_cast<SortOutLargeFn>(base + rva_sort_out_large);
    native_dst_culture_mult = reinterpret_cast<DstCultureMultFn>(base + rva_dst_culture_mult);
    native_state_pop_groups = reinterpret_cast<StatePopGroupsFn>(base + rva_state_pop_groups);
    native_pop_size_pair = reinterpret_cast<PopSizePairFn>(base + rva_pop_size_pair);
    native_pop_can_migrate = reinterpret_cast<PopCanMigrateFn>(base + rva_pop_can_migrate);
    native_pop_type_mod_key = reinterpret_cast<PopTypeModKeyFn>(base + rva_pop_type_mod_key);
    native_state_region_obj = reinterpret_cast<StateRegionObjFn>(base + rva_state_region_obj);
    native_culture_has_homeland = reinterpret_cast<CultureHomelandFn>(base + rva_culture_has_homeland);
    native_read_mod = reinterpret_cast<ReadModFn>(base + rva_read_modifier);
    native_find_src_cult_pop = reinterpret_cast<FindSrcCultPopFn>(base + rva_find_src_cult_pop);

    if (MH_CreateHook(base + rva_market_walk, reinterpret_cast<void*>(on_market_walk),
                      reinterpret_cast<void**>(&orig_market_walk)) != MH_OK) {
        return false;
    }
    if (MH_CreateHook(base + rva_state_commit, reinterpret_cast<void*>(on_state_commit),
                      reinterpret_cast<void**>(&orig_state_commit)) != MH_OK) {
        MH_RemoveHook(base + rva_market_walk);
        orig_market_walk = nullptr;
        return false;
    }
    if (MH_CreateHook(base + rva_calc_shares, reinterpret_cast<void*>(on_calc_shares),
                      reinterpret_cast<void**>(&orig_calc_shares)) != MH_OK) {
        MH_RemoveHook(base + rva_state_commit);
        MH_RemoveHook(base + rva_market_walk);
        orig_state_commit = nullptr;
        orig_market_walk = nullptr;
        return false;
    }
    return true;
}

#ifdef V3_PROFILE
unsigned long long schedule_skips() noexcept {
    return sorted_skips.load(std::memory_order_relaxed);
}
unsigned long long schedule_reuses() noexcept {
    return order_reuses.load(std::memory_order_relaxed);
}
#endif

void stats(unsigned long long* out) {
    if (!out) return;
    out[0] = states_fast.load(std::memory_order_relaxed);
    out[1] = fallbacks.load(std::memory_order_relaxed);
    out[2] = moves_fast.load(std::memory_order_relaxed);
    out[3] = ef070_fast.load(std::memory_order_relaxed);
}

} // namespace v3::migration_commit
