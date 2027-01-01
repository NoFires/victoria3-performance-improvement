#ifdef NDEBUG
#undef NDEBUG
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "invest_stage2_fast.hpp"

namespace {

using namespace v3::invest_stage2_fast;

template <typename T>
void store_pod(void* p, T v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

struct FakeDirtySet {
    std::vector<DirtySlot> slots;
    std::int32_t count = 0;
    std::int32_t mask = 0;
    std::uint8_t max_psl = 0;

    void init(std::int32_t cap_pow2, std::uint8_t psl_lim = 8u) {
        mask = cap_pow2 - 1;
        max_psl = psl_lim;
        count = 0;
        slots.assign(static_cast<std::size_t>(cap_pow2) + static_cast<std::size_t>(psl_lim) + 2u,
                     DirtySlot{});
        slots[static_cast<std::size_t>(mask) + 1u + static_cast<std::size_t>(max_psl)].psl = 0xffu;
    }

    void insert(std::uint64_t key, std::uint8_t forced_psl_offset = 0u) {
        const std::size_t home = static_cast<std::size_t>(fnv1a32_u64(key) & static_cast<std::uint32_t>(mask));
        std::size_t idx = home + forced_psl_offset;
        std::uint8_t cl = static_cast<std::uint8_t>(1u + forced_psl_offset);
        while (slots[idx].psl != 0u) {
            assert(slots[idx].psl != 0xffu);
            ++idx;
            ++cl;
        }
        slots[idx].psl = cl;
        slots[idx].key = key;
        ++count;
    }

    void write_to(unsigned char* pool_mgr) const noexcept {
        unsigned char* const set_ptr = pool_mgr + kDirtySetOff;
        store_pod<const DirtySlot*>(set_ptr + kDirtySetBucketsOff, slots.data());
        store_pod<std::int32_t>(set_ptr + kDirtySetCountOff, count);
        store_pod<std::int32_t>(set_ptr + kDirtySetMaskOff, mask);
        store_pod<std::uint8_t>(set_ptr + kDirtySetMaxPslOff, max_psl);
    }
};

void test_env_and_summary() {
    unsigned char role = 0;
    assert(stage2_allowed(&role));
    for (unsigned char mp : {1u, 2u, 3u, 255u}) {
        role = mp;
        assert(!stage2_allowed(&role));
    }
    role = 0;
    assert(stage2_allowed(&role));
    assert(stage2_chunks(-1) == 0);
    assert(stage2_chunks(0) == 1);
    assert(stage2_chunks(INT32_MAX - 1) == INT32_MAX);
    assert(stage2_chunks(INT32_MAX) == 0);

    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env(""));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));

    assert(parse_inline_max_env(nullptr) == kDefaultInlineMax);
    assert(parse_inline_max_env("") == kDefaultInlineMax);
    assert(parse_inline_max_env("0") == 0);
    assert(parse_inline_max_env("3") == 3);
    assert(parse_inline_max_env("999") == kMaxInlineMax);
    assert(parse_inline_max_env("abc") == kDefaultInlineMax);

    assert(bucket_index(0) == 0u);
    assert(bucket_index(1) == 1u);
    assert(bucket_index(2) == 2u);
    assert(bucket_index(3) == 3u);
    assert(bucket_index(4) == 3u);
    assert(bucket_index(5) == 4u);
    assert(bucket_index(99) == 4u);

    char buf[256]{};
    const std::size_t nc = format_summary_compact(buf, sizeof(buf), 1u, 4, 1u);
    assert(nc > 0);
    assert(std::strcmp(buf, "[diag_invest_stage2] enabled=1 hooked=1 inline_max=4\n") == 0);
    assert(format_summary_compact(buf, 8, 1u, 4, 1u) == 0);
    assert(buf[0] == '\0');

#ifdef V3_PROFILE
    const unsigned long long b[5] = {10, 20, 30, 40, 50};
    const std::size_t np = format_summary(buf, sizeof(buf), 1u, 4, b, 90, 50, 2, 7, 1, 320, 1200);
    assert(np > 0);
    assert(std::strcmp(
        buf,
        "[diag_invest_stage2] enabled=1 inline_max=4 b0=10 b1=20 b2=30 b3_4=40 b5p=50 "
        "inline=90 par=50 fallback=2 other_mode=7 grows=1 matched=320 scanned=1200\n") == 0);
#endif
}

void test_fnv_and_dirty_set_probe() {
    // Independent reference FNV-1a-32 over 8 LE bytes.
    const std::uint64_t k1 = 0x000001a2b3c4d5e8ULL;
    std::uint32_t ref = 0x811c9dc5u;
    for (int i = 0; i < 8; ++i) {
        ref ^= static_cast<std::uint32_t>((k1 >> (8 * i)) & 0xffu);
        ref *= 0x01000193u;
    }
    assert(fnv1a32_u64(k1) == ref);

    alignas(16) unsigned char pool[0x300]{};
    FakeDirtySet ds;
    ds.init(16, 4);
    const std::uint64_t k2 = 0x000001a2b3c4f000ULL;
    const std::uint64_t k3 = 0x0000020000001234ULL;
    ds.insert(k1);
    // Construct a valid Robin Hood chain starting at k2's home slot (psl=1, psl=2, k2 at psl=3).
    const std::size_t home2 = static_cast<std::size_t>(fnv1a32_u64(k2) & static_cast<std::uint32_t>(ds.mask));
    ds.slots[home2].psl = 1u;
    ds.slots[home2].key = 0xdeadbeef00000001ULL;
    ds.slots[home2 + 1u].psl = 2u;
    ds.slots[home2 + 1u].key = 0xdeadbeef00000002ULL;
    ds.count += 2;
    ds.insert(k2, 2u);
    ds.write_to(pool);

    const DirtySetView v = read_dirty_set(pool);
    assert(dirty_set_valid(v));
    assert(dirty_set_contains(v, k1));
    assert(dirty_set_contains(v, k2));
    assert(!dirty_set_contains(v, k3));

    // Sentinel key collision guard: even if sentinel key equals query, psl==0xff must return false.
    const std::size_t sent = static_cast<std::size_t>(v.mask) + 1u + static_cast<std::size_t>(v.max_psl);
    ds.slots[sent].key = k3;
    assert(!dirty_set_contains(v, k3));

    // Invalid masks / counts must be rejected cleanly.
    DirtySetView bad = v;
    bad.mask = 10; // not pow2 - 1
    assert(!dirty_set_valid(bad));
    bad = v;
    bad.max_psl = 0xffu;
    assert(!dirty_set_valid(bad));
    bad = v;
    bad.count = -1;
    assert(!dirty_set_valid(bad));
    bad = v;
    bad.count = 0;
    bad.buckets = nullptr;
    assert(dirty_set_valid(bad));
    assert(!dirty_set_contains(bad, k1));
}

void test_collect_order_reuse_grow_and_fallback() {
    alignas(16) unsigned char pool[0x300]{};
    std::vector<unsigned char> cands(120u * kCandStride, 0u);
    store_pod<const unsigned char*>(pool + kCandVecDataOff, cands.data());
    store_pod<std::int32_t>(pool + kCandVecCountOff, 120);

    FakeDirtySet ds;
    ds.init(256, 8);
    // Put building type keys = 0x10000 + i; mark even indices >= 2 dirty (59 items) + index 1.
    for (int i = 0; i < 120; ++i) {
        store_pod<std::uint64_t>(cands.data() + static_cast<std::size_t>(i) * kCandStride + kCandBuildingTypeOff,
                                 0x10000ULL + static_cast<std::uint64_t>(i));
    }
    ds.insert(0x10001ULL);
    for (int i = 2; i < 120; i += 2) {
        ds.insert(0x10000ULL + static_cast<std::uint64_t>(i));
    }
    ds.write_to(pool);

    ScratchState s{};
    init_scratch(s);
    std::vector<void*> heap_buf;
    int grow_calls = 0;
    auto grow = [&](ScratchState& st, std::int32_t new_cap) noexcept -> bool {
        ++grow_calls;
        heap_buf.resize(static_cast<std::size_t>(new_cap));
        std::memcpy(heap_buf.data(), st.vec.data, static_cast<std::size_t>(st.vec.cap) * sizeof(void*));
        st.vec.data = heap_buf.data();
        st.vec.cap = new_cap;
        st.heap_owned = true;
        return true;
    };

    // Case 1: 60 dirty items fit in inline_slots[64] with 0 grows.
    std::int32_t matched = 0;
    bool did_grow = false;
    assert(collect_dirty_candidates(pool, read_dirty_set(pool), s, matched, grow, did_grow));
    assert(matched == 60 && !did_grow && grow_calls == 0);
    assert(s.vec.data[0] == cands.data() + 1u * kCandStride);
    assert(s.vec.data[1] == cands.data() + 2u * kCandStride);
    assert(s.vec.data[59] == cands.data() + 118u * kCandStride);

    // Case 2: add 10 more dirty items -> crosses 64 -> grows once to 128, exact ascending order preserved.
    for (int i = 3; i <= 21; i += 2) {
        ds.insert(0x10000ULL + static_cast<std::uint64_t>(i));
    }
    ds.write_to(pool);
    assert(collect_dirty_candidates(pool, read_dirty_set(pool), s, matched, grow, did_grow));
    assert(matched == 70 && did_grow && grow_calls == 1 && s.vec.cap == 128);
    assert(s.vec.data[0] == cands.data() + 1u * kCandStride);
    assert(s.vec.data[1] == cands.data() + 2u * kCandStride);
    assert(s.vec.data[2] == cands.data() + 3u * kCandStride);

    // Case 3: reuse warm buffer on second scan -> 0 extra grows!
    assert(collect_dirty_candidates(pool, read_dirty_set(pool), s, matched, grow, did_grow));
    assert(matched == 70 && !did_grow && grow_calls == 1);

    // Case 4: OOM during grow returns false cleanly (caller falls back to native).
    ScratchState s_oom{};
    init_scratch(s_oom);
    auto fail_grow = [](ScratchState&, std::int32_t) noexcept -> bool { return false; };
    assert(!collect_dirty_candidates(pool, read_dirty_set(pool), s_oom, matched, fail_grow, did_grow));

    // Case 5: empty dirty set returns matched=0 and does not touch pool_mgr+0x1b0.
    FakeDirtySet empty_ds;
    empty_ds.init(8, 2);
    empty_ds.write_to(pool);
    assert(collect_dirty_candidates(pool, read_dirty_set(pool), s, matched, grow, did_grow));
    assert(matched == 0 && s.vec.count == 0);
    // Original dirty map still intact (never cleared).
    store_pod<std::int32_t>(pool + kDirtySetOff + kDirtySetCountOff, ds.count);
    store_pod<const DirtySlot*>(pool + kDirtySetOff + kDirtySetBucketsOff, ds.slots.data());
    store_pod<std::int32_t>(pool + kDirtySetOff + kDirtySetMaskOff, ds.mask);
    store_pod<std::uint8_t>(pool + kDirtySetOff + kDirtySetMaxPslOff, ds.max_psl);
    assert(read_dirty_set(pool).count == 70);

    // Case 6: allow_167fca0_hook=false skips cleanly and returns true without hooking.
    assert(prepare(pool, true, false));
    assert(!is_hooked());
}

void test_call_rel32_helper() {
    std::vector<unsigned char> img(0x2000u, 0x90u);
    img[0x100u] = 0xe8u;
    const std::int32_t rel = 0x500 - 0x105;
    store_pod<std::int32_t>(img.data() + 0x101u, rel);
    assert(call_rel32_matches(img.data(), 0x100u, 0x500u));
    assert(!call_rel32_matches(img.data(), 0x100u, 0x504u));
}

int g_mock_orig_calls = 0;
void* g_mock_orig_pool = nullptr;
std::int32_t g_mock_orig_mode = -1;

std::uintptr_t mock_stage2_orig(void* pool, std::int32_t mode) {
    ++g_mock_orig_calls;
    g_mock_orig_pool = pool;
    g_mock_orig_mode = mode;
    return 0x5a5a0000u + static_cast<std::uintptr_t>(mode);
}

void write_call_rel32(unsigned char* base, std::uintptr_t site_rva, std::uintptr_t target_rva) {
    base[site_rva] = 0xe8u;
    const auto rel = static_cast<std::int32_t>(
        static_cast<std::intptr_t>(target_rva) - static_cast<std::intptr_t>(site_rva + 5u));
    store_pod<std::int32_t>(base + site_rva + 1u, rel);
}

void commit_range(unsigned char* base, std::uintptr_t rva, std::size_t len) {
    void* const p = VirtualAlloc(base + rva, len, MEM_COMMIT, PAGE_READWRITE);
    assert(p != nullptr);
}

void test_external_delegate_mode() {
    // 1. Disabled dispatch always forwards directly to orig_fn.
    alignas(16) unsigned char dummy_pool[0x300]{};
    g_mock_orig_calls = 0;
    assert(prepare(dummy_pool, true, false, false));
    assert(!is_hooked());
    assert(dispatch(dummy_pool, 2, &mock_stage2_orig) == 0x5a5a0002u);
    assert(g_mock_orig_calls == 1 && g_mock_orig_pool == dummy_pool && g_mock_orig_mode == 2);

    // 2. Reserve a sparse virtual image covering all verified 1.15.3 RVAs without huge RAM use.
    constexpr std::size_t kReserveSize = 0x5cb0000u;
    auto* const img = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, kReserveSize, MEM_RESERVE, PAGE_NOACCESS));
    assert(img != nullptr);

    commit_range(img, kRvaHashLookup, sizeof(kSigHashLookup));
    commit_range(img, kRvaStage2Item, 0x3000u); // covers 0x167f6b0..0x1682000 (Stage2, Body, Finish, calls)
    commit_range(img, kRvaStage2Par, 0x1000u);  // covers 0x16bc650..0x16bc7d0
    commit_range(img, kRvaAssertReadyFlag, 0x1000u);
    commit_range(img, kRvaAppPtr, 0x1000u);
    commit_range(img, kRvaMpFlag, 0x1000u);
    commit_range(img, kRvaTaskMgrPtr, 0x1000u);

    std::memcpy(img + kRvaStage2, kSigStage2, sizeof(kSigStage2) - 1u);
    std::memcpy(img + kRvaStage2Body, kSigStage2Body, sizeof(kSigStage2Body) - 1u);
    std::memcpy(img + kRvaStage2Item, kSigStage2Item, sizeof(kSigStage2Item) - 1u);
    std::memcpy(img + kRvaStage2Finish, kSigStage2Finish, sizeof(kSigStage2Finish) - 1u);
    std::memcpy(img + kRvaHashLookup, kSigHashLookup, sizeof(kSigHashLookup) - 1u);
    write_call_rel32(img, kSiteCallHashLookup, kRvaHashLookup);
    write_call_rel32(img, kSiteCallStage2Par, kRvaStage2Par);
    write_call_rel32(img, kSiteCallStage2Item, kRvaStage2Item);
    write_call_rel32(img, kSiteCallStage2Finish, kRvaStage2Finish);

    // Delegate prepare succeeds WITHOUT calling MH_CreateHook (pages are PAGE_READWRITE, not executable).
    assert(prepare(img, true, /*allow_167fca0_hook=*/false, /*use_external_delegate=*/true));
    assert(is_hooked());
    char buf[128]{};
    assert(summary_compact(buf, sizeof(buf)) > 0);
    assert(std::strcmp(buf, "[diag_invest_stage2] enabled=1 hooked=1 inline_max=4\n") == 0);

    // mode != 2 forwards to orig_fn (never dereferences null orig_167fca0).
    g_mock_orig_calls = 0;
    assert(dispatch(dummy_pool, 1, &mock_stage2_orig) == 0x5a5a0001u);
    assert(g_mock_orig_calls == 1 && g_mock_orig_mode == 1);

    // assert_ready == 0 falls back cleanly to orig_fn.
    store_pod<std::int32_t>(img + kRvaAssertReadyFlag, 0);
    img[kRvaMpFlag] = 0u;
    assert(dispatch(dummy_pool, 2, &mock_stage2_orig) == 0x5a5a0002u);
    assert(g_mock_orig_calls == 2 && g_mock_orig_mode == 2);

    // MP role != 0 falls back cleanly to orig_fn even when assert_ready == 1.
    store_pod<std::int32_t>(img + kRvaAssertReadyFlag, 1);
    img[kRvaMpFlag] = 2u;
    assert(dispatch(dummy_pool, 2, &mock_stage2_orig) == 0x5a5a0002u);
    assert(g_mock_orig_calls == 3 && g_mock_orig_mode == 2);

    // Single-player with null app pointer falls back cleanly to orig_fn.
    img[kRvaMpFlag] = 0u;
    store_pod<const unsigned char*>(img + kRvaAppPtr, nullptr);
    assert(dispatch(dummy_pool, 2, &mock_stage2_orig) == 0x5a5a0002u);
    assert(g_mock_orig_calls == 4 && g_mock_orig_mode == 2);

    // Corrupted signature disables delegation cleanly without failing prepare().
    img[kRvaStage2Finish] ^= 0xffu;
    assert(prepare(img, true, /*allow_167fca0_hook=*/false, /*use_external_delegate=*/true));
    assert(!is_hooked());
    assert(dispatch(dummy_pool, 2, &mock_stage2_orig) == 0x5a5a0002u);
    assert(g_mock_orig_calls == 5);

    VirtualFree(img, 0, MEM_RELEASE);
}

} // namespace

int main() {
    test_env_and_summary();
    test_fnv_and_dirty_set_probe();
    test_collect_order_reuse_grow_and_fallback();
    test_call_rel32_helper();
    test_external_delegate_mode();
    std::printf("invest_stage2_fast_test PASS\n");
    return 0;
}
