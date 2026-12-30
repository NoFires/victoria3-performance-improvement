#include "queue_eval_fast.hpp"
#ifdef V3_PROFILE
#include "../profiling/wall_profile.hpp"
#endif

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <type_traits>
#include <vector>

namespace qe = v3::queue_eval_fast;

static bool refuse_arrays = false;
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept {
    if (refuse_arrays) return nullptr;
    try { return ::operator new[](bytes); }
    catch (const std::bad_alloc&) { return nullptr; }
}

namespace {

struct FakeQueueItem {
    alignas(8) unsigned char raw[qe::kQueueEntryStride]{};

    void init(std::uint32_t state_id, const void* btype, std::uint8_t valid) {
        std::memset(raw, 0, sizeof(raw));
        qe::store_pod<std::uint32_t>(raw + 0x00u, state_id);
        qe::store_pod<const void*>(raw + 0x08u, btype);
        qe::store_pod<std::uint8_t>(raw + 0x40u, valid);
    }
};

struct FakeCountry {
    alignas(16) unsigned char raw[0xd00]{};
    std::vector<FakeQueueItem> govt;
    std::vector<FakeQueueItem> priv;
    std::vector<std::uint32_t> foreign_ids;

    void finalize() {
        std::memset(raw, 0, sizeof(raw));
        qe::store_pod<const unsigned char*>(
            raw + 0xb88u, govt.empty() ? nullptr : govt[0].raw);
        qe::store_pod<std::int32_t>(raw + 0xb94u, static_cast<std::int32_t>(govt.size()));
        qe::store_pod<const unsigned char*>(
            raw + 0xc00u, priv.empty() ? nullptr : priv[0].raw);
        qe::store_pod<std::int32_t>(raw + 0xc0cu, static_cast<std::int32_t>(priv.size()));
        qe::store_pod<const std::uint32_t*>(
            raw + 0x300u, foreign_ids.empty() ? nullptr : foreign_ids.data());
        qe::store_pod<std::int32_t>(raw + 0x30cu, static_cast<std::int32_t>(foreign_ids.size()));
    }
};

struct FakeState {
    alignas(16) unsigned char raw[0xf00]{};

    void init(std::uint32_t state_id, std::uint32_t owner_cid) {
        std::memset(raw, 0, sizeof(raw));
        qe::store_pod<std::uint32_t>(raw + 0x08u, state_id);
        qe::store_pod<std::uint32_t>(raw + 0xeb0u, owner_cid);
    }
};

struct FakeGroup {
    alignas(8) unsigned char raw[0x50]{};
    void init(std::uint8_t flags40) {
        std::memset(raw, 0, sizeof(raw));
        qe::store_pod<std::uint8_t>(raw + 0x40u, flags40);
    }
};

struct FakeBType {
    alignas(8) unsigned char raw[0x180]{};
    void init(std::uint8_t flags40, const unsigned char* group_ptr) {
        std::memset(raw, 0, sizeof(raw));
        qe::store_pod<std::uint8_t>(raw + 0x40u, flags40);
        qe::store_pod<const unsigned char*>(raw + 0x168u, group_ptr);
    }
};

struct FakeBuilding {
    alignas(8) unsigned char raw[0x100]{};
    const void* vtbl[2]{};

    static std::uint8_t valid_true(void*) { return 1u; }
    static std::uint8_t valid_false(void*) { return 0u; }

    void init(bool is_valid, std::int32_t existing_levels) {
        std::memset(raw, 0, sizeof(raw));
        vtbl[0] = nullptr;
        vtbl[1] = reinterpret_cast<const void*>(is_valid ? &valid_true : &valid_false);
        qe::store_pod<const void* const*>(raw + 0x08u, vtbl);
        qe::store_pod<std::int32_t>(raw + 0xe8u, existing_levels);
    }
};

namespace fake_env {
std::vector<const unsigned char*> g_countries;
unsigned char* g_bldg_ret = nullptr;
std::uint8_t g_can_expand = 1;
std::uint8_t g_special_a = 0;
std::uint8_t g_special_b = 0;
std::uint8_t g_group_ok = 1;

std::uint8_t can_expand(const unsigned char*, const unsigned char*) { return g_can_expand; }
std::uint8_t is_special_a(const unsigned char*) { return g_special_a; }
std::uint8_t is_special_b(const unsigned char*) { return g_special_b; }
std::uint8_t group_ok(const unsigned char*) { return g_group_ok; }
const unsigned char* get_country(const std::uint32_t* cid) {
    if (!cid || *cid >= g_countries.size()) return nullptr;
    return g_countries[*cid];
}
unsigned char* get_building(const unsigned char*, const unsigned char*) { return g_bldg_ret; }

void reset() {
    g_countries.clear();
    g_bldg_ret = nullptr;
    g_can_expand = 1;
    g_special_a = 0;
    g_special_b = 0;
    g_group_ok = 1;
}
} // namespace fake_env

// (a) Exact 0xdda64a..0xdda7de math: ebx_init != 0 + existing + active_queued_count -> f00/f04/f08
void test_a_dda628_exact_math() {
    // Direct unit check with positive, negative, and upper-garbage bits in flags_r9
    const std::uint64_t f_pos = 0xDEADBE0100000007ULL; // init_ebx = 7, byte4 = 1, garbage = 0xDEADBE
    const qe::DdaOut16 o1 = qe::compute_dda628_out(f_pos, 5u, 12);
    assert(o1.f00 == 12 + 7 + 5);
    assert(o1.f04 == 0);
    assert(o1.f08 == static_cast<std::int64_t>(7 + 5) * 100000LL);

    // Negative signed 32-bit ebx_init (-3) + active_queued (1) = -2 -> f08 = -200000
    const std::uint64_t f_neg = (1ULL << 32u) | static_cast<std::uint32_t>(-3);
    const qe::DdaOut16 o2 = qe::compute_dda628_out(f_neg, 1u, 10);
    assert(o2.f00 == 8);
    assert(o2.f04 == 0);
    assert(o2.f08 == -200000LL);

    // End-to-end try_eval_dda628_o1 with owner + foreign investor + valid/invalid building
    fake_env::reset();
    FakeGroup grp;
    grp.init(0u);
    FakeBType bt_a, bt_b;
    bt_a.init(0u, grp.raw);
    bt_b.init(0u, grp.raw);

    FakeCountry owner_c, foreign_c;
    owner_c.govt.resize(3);
    owner_c.govt[0].init(101u, bt_a.raw, 1u); // active match
    owner_c.govt[1].init(101u, bt_a.raw, 0u); // inactive -> MUST NOT count
    owner_c.govt[2].init(101u, bt_b.raw, 1u); // other btype -> MUST NOT count
    owner_c.priv.resize(1);
    owner_c.priv[0].init(101u, bt_a.raw, 1u); // active match
    owner_c.foreign_ids = {1u};
    owner_c.finalize();

    foreign_c.govt.resize(1);
    foreign_c.govt[0].init(101u, bt_a.raw, 1u); // active match in foreign investor!
    foreign_c.priv.resize(1);
    foreign_c.priv[0].init(102u, bt_a.raw, 1u); // other state -> MUST NOT count
    foreign_c.finalize();

    fake_env::g_countries = {owner_c.raw, foreign_c.raw};

    FakeState st;
    st.init(101u, 0u);
    FakeBuilding bldg;
    bldg.init(true, 15);
    fake_env::g_bldg_ret = bldg.raw;

    const qe::NativeDda628 native{
        fake_env::can_expand, fake_env::is_special_a, fake_env::is_special_b,
        fake_env::group_ok, fake_env::get_country, fake_env::get_building,
    };

    static qe::MultiOwnerCountIndex idx{};
    idx.reset_for_epoch(0, 0);
    qe::InvScopeState scope;
    qe::InvScopeGuard g(scope);

    qe::DdaOut16 out{};
    bool scanned = false;
    // init_ebx = 4, active_queued = 3 (1 govt + 1 priv + 1 foreign), existing = 15
    assert(qe::try_eval_dda628_o1(st.raw, &out, bt_a.raw, 0xCAFE000100000004ULL,
                                  scope.inv_epoch, scope.count_epoch, idx, native, scanned));
    assert(scanned == true);
    assert(out.f00 == 15 + 4 + 3);
    assert(out.f04 == 0);
    assert(out.f08 == static_cast<std::int64_t>(4 + 3) * 100000LL);

    // Second query for same owner -> scanned == false (O(1) hit!)
    assert(qe::try_eval_dda628_o1(st.raw, &out, bt_a.raw, 0x1234000100000000ULL,
                                  scope.inv_epoch, scope.count_epoch, idx, native, scanned));
    assert(scanned == false);
    assert(out.f00 == 15 + 3 && out.f08 == 300000LL);

    // Invalid building (vt[1] returns 0) -> existing = 0!
    bldg.init(false, 999);
    assert(qe::try_eval_dda628_o1(st.raw, &out, bt_a.raw, 0x0000000100000002ULL,
                                  scope.inv_epoch, scope.count_epoch, idx, native, scanned));
    assert(out.f00 == 2 + 3 && out.f04 == 0 && out.f08 == 500000LL);
    fake_env::reset();
}

// (b) btype+0x40 & 0x10 and group+0x40 & 0x40 (and all other 0xdda628) guard fallbacks
void test_b_guard_fallbacks() {
    fake_env::reset();
    FakeGroup grp;
    grp.init(0u);
    FakeBType bt;
    bt.init(0u, grp.raw);
    FakeCountry c;
    c.finalize();
    fake_env::g_countries = {c.raw};
    FakeState st;
    st.init(1u, 0u);
    FakeBuilding bldg;
    bldg.init(true, 1);
    fake_env::g_bldg_ret = bldg.raw;

    const qe::NativeDda628 native{
        fake_env::can_expand, fake_env::is_special_a, fake_env::is_special_b,
        fake_env::group_ok, fake_env::get_country, fake_env::get_building,
    };
    static qe::MultiOwnerCountIndex idx{};
    idx.reset_for_epoch(0, 0);
    qe::DdaOut16 out{};
    bool scanned = false;

    // byte4 == 0 -> fallback
    assert(!qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000000000005ULL, 2, 1, idx, native, scanned));
    // btype+0x40 & 0x10 != 0 -> fallback (0xdda493!)
    bt.init(0x10u, grp.raw);
    assert(!qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000100000005ULL, 2, 1, idx, native, scanned));
    bt.init(0u, grp.raw);
    // group == nullptr -> fallback
    bt.init(0u, nullptr);
    assert(!qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000100000005ULL, 2, 1, idx, native, scanned));
    // group+0x40 & 0x40 != 0 -> fallback (0xdda638!)
    grp.init(0x40u);
    bt.init(0u, grp.raw);
    assert(!qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000100000005ULL, 2, 1, idx, native, scanned));
    grp.init(0u);
    // native predicate failures -> fallback
    fake_env::g_can_expand = 0;
    assert(!qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000100000005ULL, 2, 1, idx, native, scanned));
    fake_env::g_can_expand = 1;
    fake_env::g_special_a = 1;
    assert(!qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000100000005ULL, 2, 1, idx, native, scanned));
    fake_env::g_special_a = 0;
    fake_env::g_special_b = 1;
    assert(!qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000100000005ULL, 2, 1, idx, native, scanned));
    fake_env::g_special_b = 0;
    fake_env::g_group_ok = 0;
    assert(!qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000100000005ULL, 2, 1, idx, native, scanned));
    fake_env::g_group_ok = 1;
    // All guards OK -> succeeds!
    assert(qe::try_eval_dda628_o1(st.raw, &out, bt.raw, 0x0000000100000005ULL, 2, 1, idx, native, scanned));
    assert(out.f00 == 6 && out.f08 == 500000LL);
    fake_env::reset();
}

// (c) uint16_t ah preservation + O(1) span-multiplicity delta (including duplicate span & multi-owner!)
void test_c_uint16_ah_and_span_multiplicity() {
    fake_env::reset();
    FakeGroup grp;
    grp.init(0u);
    FakeBType bt;
    bt.init(0u, grp.raw);

    // Owner 0 lists foreign investor 1 TWICE (duplicate span -> mult == 2!)
    // Owner 2 ALSO lists foreign investor 1 ONCE (multi-owner interleaving -> mult == 1 for owner 2!)
    FakeCountry c0, c1, c2;
    c0.foreign_ids = {1u, 1u};
    c0.finalize();
    c1.govt.resize(2);
    c1.govt[0].init(77u, bt.raw, 1u);
    c1.govt[1].init(77u, bt.raw, 0u);
    c1.finalize();
    c2.foreign_ids = {1u};
    c2.finalize();
    fake_env::g_countries = {c0.raw, c1.raw, c2.raw};

    static qe::MultiOwnerCountIndex idx{};
    idx.reset_for_epoch(0, 0);
    qe::InvScopeState scope;
    qe::InvScopeGuard g(scope);

    bool scanned = false;
    assert(idx.ensure_owner(scope.inv_epoch, scope.count_epoch, c0.raw, fake_env::get_country, scanned));
    assert(scanned);
    assert(idx.ensure_owner(scope.inv_epoch, scope.count_epoch, c2.raw, fake_env::get_country, scanned));
    assert(scanned);
    // Re-querying c0 does NOT rescan (multi-owner cache!)
    assert(idx.ensure_owner(scope.inv_epoch, scope.count_epoch, c0.raw, fake_env::get_country, scanned));
    assert(!scanned);

    // Initial counts: c0 sees c1.govt[0] twice (2); c2 sees c1.govt[0] once (1).
    assert(idx.lookup_count(c0.raw, 77u, bt.raw) == 2u);
    assert(idx.lookup_count(c2.raw, 77u, bt.raw) == 1u);

    // Simulate 0x08f78f0 returning uint16_t 0x0100 (al=0 valid flip 1->0, ah=1 MUST be preserved!)
    const std::uint16_t raw_ret_flip_off = 0x0100u;
    assert((raw_ret_flip_off & 0xffu) == 0u && ((raw_ret_flip_off >> 8u) & 0xffu) == 1u);
    assert(qe::is_known_queue_loop_ret(qe::kRet8f78f0SiteA));
    assert(qe::is_known_queue_loop_ret(qe::kRet8f78f0SiteB));
    assert(!qe::is_known_queue_loop_ret(0x096e8b5u));

    assert(idx.apply_entry_flip(scope.inv_epoch, scope.count_epoch, c1.govt[0].raw, false));
    assert(idx.lookup_count(c0.raw, 77u, bt.raw) == 0u); // -2 for duplicate span!
    assert(idx.lookup_count(c2.raw, 77u, bt.raw) == 0u); // -1 for owner 2!

    // Flip c1.govt[1] from 0 -> 1 (ret = 0x0101 -> al=1, ah=1)
    const std::uint16_t raw_ret_flip_on = 0x0101u;
    assert((raw_ret_flip_on & 0xffu) == 1u && ((raw_ret_flip_on >> 8u) & 0xffu) == 1u);
    assert(idx.apply_entry_flip(scope.inv_epoch, scope.count_epoch, c1.govt[1].raw, true));
    assert(idx.lookup_count(c0.raw, 77u, bt.raw) == 2u); // +2 for duplicate span!
    assert(idx.lookup_count(c2.raw, 77u, bt.raw) == 1u); // +1 for owner 2!

    // Misaligned pointer inside span must NOT match!
    assert(idx.apply_entry_flip(scope.inv_epoch, scope.count_epoch, c1.govt[0].raw + 8u, true));
    assert(idx.lookup_count(c0.raw, 77u, bt.raw) == 2u);
    fake_env::reset();
}

// (d) flags_r9 upper-24-bit garbage masking in Dda1c0Cache
void test_d_flags40_mask_and_dda_memo() {
    static qe::Dda1c0Cache<qe::kDdaMemoSlots> cache{};
    const void* st = reinterpret_cast<const void*>(0x10000100ULL);
    const void* bt = reinterpret_cast<const void*>(0x20000200ULL);

    const std::uint64_t low40_a = 0x0000000100000009ULL;
    const std::uint64_t low40_b = 0x0000000000000009ULL;
    cache.store(3u, st, bt, 0xAABBCC0000000000ULL | low40_a, qe::DdaOut16{7, 2, 700000LL});
    cache.store(3u, st, bt, 0x1122330000000000ULL | low40_b, qe::DdaOut16{8, 1, 800000LL});

    qe::DdaOut16 got{};
    assert(cache.lookup(3u, st, bt, 0xFFFFFF0000000000ULL | low40_a, got));
    assert(got.f00 == 7 && got.f04 == 2 && got.f08 == 700000LL);
    assert(cache.lookup(3u, st, bt, 0x9988770000000000ULL | low40_b, got));
    assert(got.f00 == 8 && got.f04 == 1 && got.f08 == 800000LL);
    // Epoch bump invalidates!
    assert(!cache.lookup(4u, st, bt, low40_a, got));
    assert(!cache.lookup(0u, st, bt, low40_a, got));
}

// (e) 0x1867ba0 memo keyed on (tl_dda_epoch, btype, state, in_err) invalidating on flip
void test_e_1867ba0_memo_and_flip_invalidation() {
    qe::InvScopeState scope;
    static qe::F1867ba0Cache<qe::kF1867ba0MemoSlots> cache{};
    const void* bt = reinterpret_cast<const void*>(0x30000100ULL);
    const void* st = reinterpret_cast<const void*>(0x40000200ULL);

    {
        qe::InvScopeGuard g(scope);
        const std::uint64_t ep = scope.dda_epoch;
        cache.store(ep, bt, st, 0ULL, 0x200000bb8ULL);
        cache.store(ep, bt, st, 0x100000100ULL, 0x600000fa0ULL);

        std::uint64_t out_err = 0;
        assert(cache.lookup(ep, bt, st, 0ULL, out_err) && out_err == 0x200000bb8ULL);
        assert(cache.lookup(ep, bt, st, 0x100000100ULL, out_err) && out_err == 0x600000fa0ULL);
        assert(!cache.lookup(ep, bt, st, 0x200000100ULL, out_err));

        // Flip bumps dda_epoch -> invalidates 0x1867ba0 memo immediately!
        scope.bump_dda_epoch();
        assert(!cache.lookup(scope.dda_epoch, bt, st, 0ULL, out_err));
    }
    assert(!scope.active());
}

// (f) SP flag=1 bypass and strict gate checks
void test_f_sp_bypass_and_gates() {
    int d = 0;
    const void* p = &d;
    qe::DdaOut16 o{};
    std::uint64_t err = 0;

    for (std::uint8_t role : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}}) {
        assert(qe::gate_dda1c0(true, role, p, &o, p, nullptr));
        assert(qe::gate_1867ba0(true, role, qe::kRet1867ba0Site, p, p, 1u, 1u, &err, nullptr));
        assert(qe::gate_8f72b0(true, role, p, p, &err, nullptr));
    }
    assert(!qe::gate_dda1c0(true, 3, p, &o, p, nullptr)); // role > 2 bypass!
    assert(!qe::gate_dda1c0(true, 255, p, &o, p, nullptr));
    assert(!qe::gate_dda1c0(false, 0, p, &o, p, nullptr));
    assert(!qe::gate_dda1c0(true, 0, p, &o, p, p));       // non-null tooltip!
    assert(!qe::gate_dda1c0(true, 0, nullptr, &o, p, nullptr));

    assert(!qe::gate_1867ba0(true, 3, qe::kRet1867ba0Site, p, p, 1u, 1u, &err, nullptr)); // role > 2 bypass!
    assert(!qe::gate_1867ba0(true, 255, qe::kRet1867ba0Site, p, p, 1u, 1u, &err, nullptr));
    assert(!qe::gate_1867ba0(false, 0, qe::kRet1867ba0Site, p, p, 1u, 1u, &err, nullptr));
    assert(!qe::gate_1867ba0(true, 0, 0x08f7a43u, p, p, 1u, 1u, &err, nullptr));
    assert(!qe::gate_1867ba0(true, 0, qe::kRet1867ba0Site, p, p, 2u, 1u, &err, nullptr));
    assert(!qe::gate_1867ba0(true, 0, qe::kRet1867ba0Site, p, p, 1u, 0u, &err, nullptr));
    assert(!qe::gate_1867ba0(true, 0, qe::kRet1867ba0Site, p, p, 1u, 1u, nullptr, nullptr));
    assert(!qe::gate_1867ba0(true, 0, qe::kRet1867ba0Site, p, p, 1u, 1u, &err, p));

    // W7-QUEUE-2 0x08f72b0 gate (role > 2 and non-null tooltip bypass)
    assert(!qe::gate_8f72b0(true, 3, p, p, &err, nullptr));
    assert(!qe::gate_8f72b0(true, 255, p, p, &err, nullptr));
    assert(!qe::gate_8f72b0(false, 0, p, p, &err, nullptr));
    assert(!qe::gate_8f72b0(true, 0, p, p, &err, p));
    assert(!qe::gate_8f72b0(true, 0, nullptr, p, &err, nullptr));
    assert(!qe::gate_8f72b0(true, 0, p, nullptr, &err, nullptr));
    assert(!qe::gate_8f72b0(true, 0, p, p, nullptr, nullptr));
}

struct FakeValidObj {
    static std::uint8_t ret_true(const void*) { return 1u; }
    static std::uint8_t ret_false(const void*) { return 0u; }
};

// W7-QUEUE-2 (a): QueueCountIndex multi-queue + O(1) flip delta + invalid state/btype returns 0
void test_qev2_a_queue_count_index() {
    const void* vt_true[2] = {reinterpret_cast<const void*>(&FakeValidObj::ret_true),
                              reinterpret_cast<const void*>(&FakeValidObj::ret_true)};
    const void* vt_false[2] = {reinterpret_cast<const void*>(&FakeValidObj::ret_false),
                               reinterpret_cast<const void*>(&FakeValidObj::ret_false)};

    FakeBType bt_ok, bt_bad;
    bt_ok.init(0u, nullptr);
    qe::store_pod<const void* const*>(bt_ok.raw, vt_true);
    bt_bad.init(0u, nullptr);
    qe::store_pod<const void* const*>(bt_bad.raw, vt_false);

    FakeState st_ok, st_bad;
    st_ok.init(55u, 0u);
    qe::store_pod<const void* const*>(st_ok.raw, vt_true);
    st_bad.init(55u, 0u);
    qe::store_pod<const void* const*>(st_bad.raw, vt_false);

    FakeCountry c;
    c.govt.resize(3);
    c.govt[0].init(55u, bt_ok.raw, 1u);
    c.govt[1].init(55u, bt_ok.raw, 0u);
    c.govt[2].init(55u, bt_ok.raw, 1u);
    c.priv.resize(2);
    c.priv[0].init(55u, bt_ok.raw, 1u);
    c.priv[1].init(56u, bt_ok.raw, 1u);
    c.finalize();

    static qe::QueueCountIndex qidx{};
    qidx.reset_for_epoch(0, 0);
    qe::InvScopeState scope;
    qe::InvScopeGuard g(scope);

    std::uint32_t cnt = 99u;
    bool scanned = false;
    // Invalid btype or state -> returns 0 without scanning!
    assert(qe::try_eval_08c60a0(c.raw + 0xb28u, bt_bad.raw, st_ok.raw,
                                scope.inv_epoch, scope.queue_epoch, qidx, cnt, scanned));
    assert(cnt == 0u && !scanned);
    assert(qe::try_eval_08c60a0(c.raw + 0xb28u, bt_ok.raw, st_bad.raw,
                                scope.inv_epoch, scope.queue_epoch, qidx, cnt, scanned));
    assert(cnt == 0u && !scanned);

    // Multi-queue: govt (+0xb28) has 2 active, priv (+0xba0) has 1 active for state 55
    assert(qe::try_eval_08c60a0(c.raw + 0xb28u, bt_ok.raw, st_ok.raw,
                                scope.inv_epoch, scope.queue_epoch, qidx, cnt, scanned));
    assert(cnt == 2u && scanned);
    assert(qe::try_eval_08c60a0(c.raw + 0xba0u, bt_ok.raw, st_ok.raw,
                                scope.inv_epoch, scope.queue_epoch, qidx, cnt, scanned));
    assert(cnt == 1u && scanned);
    // Repeat query hits without rescanning
    assert(qe::try_eval_08c60a0(c.raw + 0xb28u, bt_ok.raw, st_ok.raw,
                                scope.inv_epoch, scope.queue_epoch, qidx, cnt, scanned));
    assert(cnt == 2u && !scanned);

    // O(1) flip deltas: flip govt[0] 1->0 and govt[1] 0->1 and priv[0] 1->0
    assert(qidx.apply_entry_flip(scope.inv_epoch, scope.queue_epoch, c.govt[0].raw, false));
    assert(qidx.lookup_count(c.raw + 0xb28u, 55u, bt_ok.raw) == 1u);
    assert(qidx.lookup_count(c.raw + 0xba0u, 55u, bt_ok.raw) == 1u);
    assert(qidx.apply_entry_flip(scope.inv_epoch, scope.queue_epoch, c.govt[1].raw, true));
    assert(qidx.lookup_count(c.raw + 0xb28u, 55u, bt_ok.raw) == 2u);
    assert(qidx.apply_entry_flip(scope.inv_epoch, scope.queue_epoch, c.priv[0].raw, false));
    assert(qidx.lookup_count(c.raw + 0xba0u, 55u, bt_ok.raw) == 0u);
}

// W7-QUEUE-2 (b): ForeignBucketIndex two distinct investors sharing SAME (target_id, state_id, btype)
//                 + Robin-Hood probe chain (cl=1..k & miss->0) + Branch A sum + foreign_epoch invalidation
void test_qev2_b_foreign_bucket_and_branch_a() {
    fake_env::reset();
    const void* vt_true[2] = {reinterpret_cast<const void*>(&FakeValidObj::ret_true),
                              reinterpret_cast<const void*>(&FakeValidObj::ret_true)};
    FakeBType bt;
    bt.init(0u, nullptr);
    qe::store_pod<const void* const*>(bt.raw, vt_true);

    // Build two distinct foreign investors (inv_a, inv_b) investing in the SAME target (target_id=42, state 99)
    // AND construct a Robin-Hood table with mask=7 where a colliding key forces probe chain cl=2!
    struct FakeRhTable {
        alignas(16) unsigned char raw[12 * 0x28]{};
        void clear() { std::memset(raw, 0, sizeof(raw)); }
        void set_slot(std::size_t idx, std::uint8_t dist, std::uint32_t key,
                      const unsigned char* const* vec_data, std::int32_t vec_len) {
            unsigned char* s = raw + idx * 0x28u;
            qe::store_pod<std::uint8_t>(s + 4u, dist);
            qe::store_pod<std::uint32_t>(s + 8u, key);
            qe::store_pod<const unsigned char* const*>(s + 0x10u, vec_data);
            qe::store_pod<std::int32_t>(s + 0x1cu, vec_len);
        }
    };

    const std::uint32_t target_id = 42u;
    const std::size_t h_bucket = static_cast<std::size_t>(qe::fnv1a_u32_le(target_id) & 7u);
    const std::uint32_t missing_target_id = 999u;

    FakeQueueItem e_a1, e_a2, e_a3_inactive, e_b1;
    e_a1.init(99u, bt.raw, 1u);
    e_a2.init(99u, bt.raw, 1u);
    e_a3_inactive.init(99u, bt.raw, 0u);
    e_b1.init(99u, bt.raw, 1u);

    std::vector<const unsigned char*> vec_a = {e_a1.raw, e_a2.raw, e_a3_inactive.raw}; // 2 active
    std::vector<const unsigned char*> vec_b = {e_b1.raw};                               // 1 active

    FakeRhTable rh_a, rh_b;
    rh_a.clear();
    rh_b.clear();
    // Place dummy occupant at h_bucket (dist=1, key=7777) and target_id at h_bucket+1 (dist=2 -> probe chain cl=2!)
    rh_a.set_slot(h_bucket, 1u, 7777u, nullptr, 0);
    rh_a.set_slot(h_bucket + 1u, 2u, target_id, vec_a.data(), static_cast<std::int32_t>(vec_a.size()));
    rh_b.set_slot(h_bucket, 1u, target_id, vec_b.data(), static_cast<std::int32_t>(vec_b.size()));

    FakeCountry target_c, missing_c, inv_a, inv_b;
    target_c.finalize();
    qe::store_pod<std::uint32_t>(target_c.raw + 0x18u, target_id);
    missing_c.finalize();
    qe::store_pod<std::uint32_t>(missing_c.raw + 0x18u, missing_target_id);

    // inv_a also has domestic queues for Branch A testing (1 govt + 2 priv = 3)
    inv_a.govt.resize(1);
    inv_a.govt[0].init(88u, bt.raw, 1u);
    inv_a.priv.resize(2);
    inv_a.priv[0].init(88u, bt.raw, 1u);
    inv_a.priv[1].init(88u, bt.raw, 1u);
    inv_a.finalize();
    qe::store_pod<std::uint32_t>(inv_a.raw + 0x18u, 10u);
    qe::store_pod<const unsigned char*>(inv_a.raw + 0x290u, rh_a.raw);
    qe::store_pod<std::int32_t>(inv_a.raw + 0x29cu, 7);
    qe::store_pod<std::uint8_t>(inv_a.raw + 0x2a0u, 3u);

    inv_b.finalize();
    qe::store_pod<std::uint32_t>(inv_b.raw + 0x18u, 20u);
    qe::store_pod<const unsigned char*>(inv_b.raw + 0x290u, rh_b.raw);
    qe::store_pod<std::int32_t>(inv_b.raw + 0x29cu, 7);
    qe::store_pod<std::uint8_t>(inv_b.raw + 0x2a0u, 3u);

    fake_env::g_countries = {target_c.raw, missing_c.raw};

    FakeState st_target, st_missing, st_domestic;
    st_target.init(99u, 0u); // owner cid 0 -> target_c (id=42)
    qe::store_pod<const void* const*>(st_target.raw, vt_true);
    st_missing.init(99u, 1u); // owner cid 1 -> missing_c (id=999, not in RH table!)
    qe::store_pod<const void* const*>(st_missing.raw, vt_true);
    st_domestic.init(88u, 10u); // owner == inv_a.id (10) -> Branch A!
    qe::store_pod<const void* const*>(st_domestic.raw, vt_true);

    static qe::QueueCountIndex qidx{};
    static qe::ForeignBucketIndex fidx{};
    qidx.reset_for_epoch(0, 0);
    fidx.reset_for_epoch(0, 0);
    qe::InvScopeState scope;
    qe::InvScopeGuard g(scope);

    std::uint32_t cnt = 0u, q_scans = 0u;
    bool f_scanned = false;

    // 1. Two distinct investors (inv_a vs inv_b) sharing EXACT SAME (target_id=42, state_id=99, btype):
    assert(qe::try_eval_09649b0(inv_a.raw, bt.raw, st_target.raw,
                                scope.inv_epoch, scope.queue_epoch, scope.foreign_epoch,
                                qidx, fidx, fake_env::get_country, cnt, q_scans, f_scanned));
    assert(cnt == 2u && f_scanned); // found via probe chain cl=2!

    assert(qe::try_eval_09649b0(inv_b.raw, bt.raw, st_target.raw,
                                scope.inv_epoch, scope.queue_epoch, scope.foreign_epoch,
                                qidx, fidx, fake_env::get_country, cnt, q_scans, f_scanned));
    assert(cnt == 1u && f_scanned); // MUST NOT alias inv_a!

    // Re-query inv_a -> still 2u and NO rescan!
    assert(qe::try_eval_09649b0(inv_a.raw, bt.raw, st_target.raw,
                                scope.inv_epoch, scope.queue_epoch, scope.foreign_epoch,
                                qidx, fidx, fake_env::get_country, cnt, q_scans, f_scanned));
    assert(cnt == 2u && !f_scanned);

    // 2. Robin-Hood miss -> returns 0 and caches empty bucket!
    assert(qe::try_eval_09649b0(inv_a.raw, bt.raw, st_missing.raw,
                                scope.inv_epoch, scope.queue_epoch, scope.foreign_epoch,
                                qidx, fidx, fake_env::get_country, cnt, q_scans, f_scanned));
    assert(cnt == 0u && f_scanned);
    assert(qe::try_eval_09649b0(inv_a.raw, bt.raw, st_missing.raw,
                                scope.inv_epoch, scope.queue_epoch, scope.foreign_epoch,
                                qidx, fidx, fake_env::get_country, cnt, q_scans, f_scanned));
    assert(cnt == 0u && !f_scanned);

    // 3. Branch A domestic sum (govt=1 + priv=2 == 3)
    assert(qe::try_eval_09649b0(inv_a.raw, bt.raw, st_domestic.raw,
                                scope.inv_epoch, scope.queue_epoch, scope.foreign_epoch,
                                qidx, fidx, fake_env::get_country, cnt, q_scans, f_scanned));
    assert(cnt == 3u && q_scans == 2u && !f_scanned);

    // 4. foreign_epoch bump (simulated 0x096ea8d flip) invalidates & reflects updated entry[0x40]!
    qe::store_pod<std::uint8_t>(e_a3_inactive.raw + 0x40u, 1u);
    scope.bump_foreign_epoch();
    assert(qe::try_eval_09649b0(inv_a.raw, bt.raw, st_target.raw,
                                scope.inv_epoch, scope.queue_epoch, scope.foreign_epoch,
                                qidx, fidx, fake_env::get_country, cnt, q_scans, f_scanned));
    assert(cnt == 3u && f_scanned);
    fake_env::reset();
}

void test_domestic_sum_across_queue_eviction() {
    const void* vt[2] = {reinterpret_cast<const void*>(&FakeValidObj::ret_true),
                         reinterpret_cast<const void*>(&FakeValidObj::ret_true)};
    FakeBType bt;
    bt.init(0u, nullptr);
    qe::store_pod<const void* const*>(bt.raw, vt);
    FakeState st;
    st.init(88u, 10u);
    qe::store_pod<const void* const*>(st.raw, vt);
    FakeCountry inv;
    inv.priv.resize(2);
    inv.govt.resize(1);
    for (auto& item : inv.priv) item.init(88u, bt.raw, 1u);
    inv.govt[0].init(88u, bt.raw, 1u);
    static qe::QueueCountIndex index{};
    static qe::ForeignBucketIndex foreign{};
    auto prepare = [&] {
        inv.finalize();
        qe::store_pod<std::uint32_t>(inv.raw + 0x18u, 10u);
        index.reset_for_epoch(1, 1);
    };
    std::uint32_t count = 0, scans = 0;
    bool foreign_scan = false;
    auto evaluate = [&] {
        return qe::try_eval_09649b0(inv.raw, bt.raw, st.raw, 1, 1, 1,
                                    index, foreign, fake_env::get_country,
                                    count, scans, foreign_scan);
    };

    // The single-queue path shares the index. Leave just one free slot.
    FakeCountry filler[qe::kMaxCachedQueues - 1]{};
    for (bool warm : {false, true}) {
        prepare();
        bool built = false;
        for (auto& c : filler) {
            assert(qe::try_eval_08c60a0(c.raw + 0xba0u, bt.raw, st.raw, 1, 1, index, count, built));
            assert(built && count == 0u);
        }
        if (warm) {
            assert(qe::try_eval_08c60a0(inv.raw + 0xba0u, bt.raw, st.raw, 1, 1, index, count, built));
            assert(built && count == 2u);
        }
        assert(evaluate());
        assert(count == 3u && scans == (warm ? 1u : 2u) && !foreign_scan);
        assert(evaluate() && count == 3u && scans == 1u);
        assert(evaluate() && count == 3u && scans == 0u);
    }

    // An almost full key table can also evict the first queue even with spare slots.
    inv.priv.resize(qe::kQueueMapMaxLoad + 1);
    for (std::size_t i = 2; i < inv.priv.size(); ++i)
        inv.priv[i].init(static_cast<std::uint32_t>(i + 100), bt.raw, 1u);
    prepare();
    assert(evaluate() && count == 3u && scans == 2u);

    // If the second queue cannot fit even on retry, the caller must fall back.
    inv.priv.resize(2);
    inv.govt.resize(qe::kQueueMapMaxLoad + 1);
    for (std::size_t i = 1; i < inv.govt.size(); ++i)
        inv.govt[i].init(static_cast<std::uint32_t>(i + 100), bt.raw, 1u);
    prepare();
    count = 999u;
    assert(!evaluate() && count == 999u);
    inv.govt.resize(1);
    inv.finalize();
    qe::store_pod<std::uint32_t>(inv.raw + 0x18u, 10u);
    assert(evaluate() && count == 3u && scans == 2u);
}

void test_sparse_queue_indices() {
    static_assert(sizeof(qe::MultiOwnerCountIndex) + sizeof(qe::QueueCountIndex) +
                  sizeof(qe::ForeignBucketIndex) < 8192);
    qe::MultiOwnerCountIndex owners;
    qe::QueueCountIndex queues;
    qe::ForeignBucketIndex foreign;
    FakeCountry a, b;
    FakeBType bt;
    a.govt.resize(1);
    a.govt[0].init(0xffffffffu, bt.raw, 1);
    a.finalize();
    bool built = false;
    refuse_arrays = true;
    assert(!queues.ensure_queue(1, 1, a.raw + 0xb28, built) && !built);
    assert(!owners.ensure_owner(1, 1, a.raw, fake_env::get_country, built) && !built);
    foreign.reset_for_epoch(1, 1);
    assert(!foreign.add_one(a.raw, 7, 9, bt.raw));
    refuse_arrays = false;
    assert(queues.ensure_queue(1, 1, a.raw + 0xb28, built) && built);
    assert(owners.ensure_owner(1, 1, a.raw, fake_env::get_country, built) && built);
    assert(owners.lookup_count(a.raw, 0xffffffffu, bt.raw) == 1);
    assert(queues.lookup_count(a.raw + 0xb28, 0xffffffffu, bt.raw) == 1);

    // Repeated queue spans must survive growth. A failed scan invalidates
    // the epoch, and a retry must see the original multiplicity exactly once.
    b.foreign_ids.assign(128, 0);
    b.finalize();
    auto resolve = [&](const std::uint32_t*) { return a.raw; };
    refuse_arrays = true;
    assert(!owners.ensure_owner(2, 2, b.raw, resolve, built) && !built);
    assert(!owners.matches_epoch(2, 2));
    refuse_arrays = false;
    assert(owners.ensure_owner(2, 2, b.raw, resolve, built) && built);
    assert(owners.lookup_count(b.raw, 0xffffffffu, bt.raw) == 128);
    assert(owners.apply_entry_flip(2, 2, a.govt[0].raw, false));
    assert(owners.lookup_count(b.raw, 0xffffffffu, bt.raw) == 0);
    assert(owners.apply_entry_flip(2, 2, a.govt[0].raw, true));
    assert(owners.lookup_count(b.raw, 0xffffffffu, bt.raw) == 128);

    // Partial builds cannot publish stale keys or lose existing counts on a failed resize.
    queues.reset_for_epoch(2, 2);
    refuse_arrays = true;
    unsigned n = 0;
    while (n < qe::kQueueMapMaxLoad && queues.add_count(a.raw, n, bt.raw, 1)) ++n;
    assert(n && n < qe::kQueueMapMaxLoad);
    assert(queues.lookup_count(a.raw, n, bt.raw) == 0);
    for (unsigned i = 0; i < n; ++i) assert(queues.lookup_count(a.raw, i, bt.raw) == 1);
    assert(queues.add_count(a.raw, 0, bt.raw, -1));
    assert(!queues.add_count(a.raw, 0, bt.raw, -1));
    refuse_arrays = false;
    for (unsigned i = n; i < qe::kQueueMapMaxLoad; ++i) assert(queues.add_count(a.raw, i, bt.raw, 1));
    assert(!queues.add_count(a.raw, 0x80000000u, bt.raw, 1));
    assert(queues.add_count(a.raw, 0, bt.raw, 2));
    for (unsigned i = 0; i < qe::kQueueMapMaxLoad; ++i)
        assert(queues.lookup_count(a.raw, i, bt.raw) == (i ? 1u : 2u));
    refuse_arrays = true;
    queues.reset_for_epoch(3, 3);
    for (unsigned i = 0; i < qe::kQueueMapMaxLoad; ++i)
        assert(queues.add_count(a.raw, i, bt.raw, 1));
    refuse_arrays = false;

    for (unsigned i = 0; i < qe::kForeignMapMaxLoad; ++i) {
        const auto* investor = i % 2 ? a.raw : b.raw;
        assert(foreign.add_one(investor, i / 2, 0x80000001u, bt.raw));
        if (!(i % 2)) assert(foreign.add_one(investor, i / 2, 0x80000001u, bt.raw));
    }
    for (unsigned i = 0; i < qe::kForeignMapMaxLoad / 2; ++i) {
        assert(foreign.lookup_count(a.raw, i, 0x80000001u, bt.raw) == 1);
        assert(foreign.lookup_count(b.raw, i, 0x80000001u, bt.raw) == 2);
        assert(foreign.lookup_count(a.raw, i, 1u, bt.raw) == 0);
    }
    foreign.map_gen = UINT32_MAX;
    foreign.reset_for_epoch(2, 2);
    assert(foreign.add_one(a.raw, 0xffffffffu, 0x80000001u, bt.raw));
    for (unsigned i = 0; i < qe::kForeignMapMaxLoad / 2; ++i)
        assert(foreign.lookup_count(a.raw, i, 0x80000001u, bt.raw) == 0);
}

// W7-QUEUE-2 (c): 0x08f72b0 all f04 cases 0..6 + >6 fallback + signed boundary + cmovb preservation
void test_qev2_c_8f72b0_switch() {
    // f04 == 4 -> no write even when total_levels > f00 and f08 <= 0
    {
        std::uint64_t err = 0ULL;
        assert(qe::apply_8f72b0_result(qe::DdaOut16{0, 4, 0}, 99, err));
        assert(err == 0ULL);
    }
    // total_levels <= f00 && f08 > 0 -> no write (signed comparison!)
    {
        std::uint64_t err = 0ULL;
        assert(qe::apply_8f72b0_result(qe::DdaOut16{5, 0, 100000LL}, 5, err));
        assert(err == 0ULL);
        assert(qe::apply_8f72b0_result(qe::DdaOut16{-1, 0, 1LL}, -2, err));
        assert(err == 0ULL);
    }
    // total_levels <= f00 BUT f08 <= 0 -> DOES write error!
    {
        std::uint64_t err = 0ULL;
        assert(qe::apply_8f72b0_result(qe::DdaOut16{5, 0, 0LL}, 5, err));
        assert(err == 0x400000bb8ULL);
    }
    // Cases 0, 1, 2, 3, 5 -> 0x400000bb8ULL when low32 < 0xbb8; preserve when low32 >= 0xbb8!
    for (std::int32_t k : {0, 1, 2, 3, 5}) {
        std::uint64_t err = 0x100000bb7ULL; // low32 == 0xbb7 < 0xbb8 -> overwritten
        assert(qe::apply_8f72b0_result(qe::DdaOut16{2, k, 100000LL}, 3, err));
        assert(err == 0x400000bb8ULL);

        std::uint64_t higher = 0x700000bb8ULL; // low32 == 0xbb8 >= 0xbb8 -> preserved!
        assert(qe::apply_8f72b0_result(qe::DdaOut16{2, k, 100000LL}, 3, higher));
        assert(higher == 0x700000bb8ULL);
    }
    // Case 6 -> 0x500000fa0ULL when low32 < 0xfa0; preserve when low32 >= 0xfa0!
    {
        std::uint64_t err = 0x400000bb8ULL; // 0xbb8 < 0xfa0 -> upgraded to 0x500000fa0!
        assert(qe::apply_8f72b0_result(qe::DdaOut16{2, 6, 0LL}, 3, err));
        assert(err == 0x500000fa0ULL);

        std::uint64_t higher = 0x900000fa0ULL; // low32 == 0xfa0 -> preserved!
        assert(qe::apply_8f72b0_result(qe::DdaOut16{2, 6, 0LL}, 3, higher));
        assert(higher == 0x900000fa0ULL);
    }
    // f04 > 6 or negative (unsigned > 6) -> returns false (fallback to orig_08f72b0!)
    {
        std::uint64_t err = 123ULL;
        assert(!qe::apply_8f72b0_result(qe::DdaOut16{0, 7, 0LL}, 1, err));
        assert(!qe::apply_8f72b0_result(qe::DdaOut16{0, -1, 0LL}, 1, err));
        assert(err == 123ULL);
    }
}

void test_reload_during_scope() {
    qe::InvScopeState scope;
    scope.enter();
    const auto old = scope;
    ++v3::session_reset::g_session_gen;
    assert(!scope.active());
    { qe::InvScopeGuard nested(scope); assert(!scope.active()); }
    scope.exit();
    assert(scope.depth == 0);
    qe::InvScopeGuard fresh(scope);
    assert(scope.active() && scope.inv_epoch != old.inv_epoch && scope.dda_epoch != old.dda_epoch);
    assert(scope.count_epoch != old.count_epoch && scope.queue_epoch != old.queue_epoch &&
           scope.foreign_epoch != old.foreign_epoch);
}

#ifdef V3_PROFILE
void test_score_self_time() {
    using Batch = v3::wall_profile::ScoreBatch;
    Batch worker, other;
    const auto loop = worker.enter(Batch::loop);
    const auto eval = worker.enter(Batch::eval);
    const auto investor = worker.enter(Batch::investor);
    const auto first = worker.enter(Batch::queue);
    assert(!worker.leave(Batch::queue, first, 3));
    const auto second = worker.enter(Batch::queue);
    assert(!worker.leave(Batch::queue, second, 7));
    assert(!worker.leave(Batch::investor, investor, 12));
    assert(!worker.leave(Batch::eval, eval, 15, Batch::kind2));
    const auto outside = other.enter(Batch::investor);
    assert(other.leave(Batch::investor, outside, 6));
    assert(other.samples[Batch::other_investor].ticks == 6);
    assert(worker.leave(Batch::loop, loop, 20, Batch::foreign));
    assert(worker.samples[Batch::kind2].ticks == 3 && worker.samples[Batch::foreign].ticks == 5);
    assert(worker.samples[Batch::loop].ticks == 20 && worker.samples[Batch::eval].ticks == 15);
    assert(worker.samples[Batch::loop_self].ticks == 5 && worker.samples[Batch::eval_self].ticks == 3);
    assert(worker.samples[Batch::investor].ticks == 2 && worker.samples[Batch::queue].ticks == 10);
    assert(worker.samples[Batch::queue].calls == 2 && worker.samples[Batch::queue].max_ticks == 7);
    const auto next = worker.enter(Batch::queue);
    assert(worker.leave(Batch::queue, next, 4));
    assert(worker.samples[Batch::other_queue].ticks == 4);

    Batch pricing;
    const auto kind1 = pricing.enter(Batch::eval, Batch::kind1);
    assert(pricing.current == Batch::kind1 && other.current == Batch::count);
    const auto estimate = pricing.enter(Batch::estimate);
    const auto delta = pricing.enter(Batch::need_delta);
    assert(!pricing.leave(Batch::need_delta, delta, 3) && pricing.current == Batch::estimate);
    assert(pricing.samples[Batch::need_delta].ticks == 3 && pricing.completed == 0);
    const auto init = pricing.enter(Batch::market_init);
    const auto queue = pricing.enter(Batch::queue);
    assert(!pricing.leave(Batch::queue, queue, 2));
    assert(!pricing.leave(Batch::market_init, init, 5) && pricing.current == Batch::estimate);
    assert(!pricing.leave(Batch::estimate, estimate, 9) && pricing.current == Batch::kind1);
    const auto direct = pricing.enter(Batch::market_direct);
    assert(!pricing.leave(Batch::market_direct, direct, 2));
    assert(pricing.samples[Batch::market_direct].ticks == 2 && pricing.current == Batch::kind1);
    assert(pricing.leave(Batch::eval, kind1, 13, Batch::kind1) && pricing.current == Batch::count);
    assert(pricing.samples[Batch::market_init].ticks == 3 && pricing.samples[Batch::estimate].ticks == 7);
    assert(pricing.samples[Batch::kind1].ticks == 11 && pricing.samples[Batch::eval_self].ticks == 11);
    const auto another = pricing.enter(Batch::eval, Batch::kind1);
    const auto empty = pricing.enter(Batch::estimate, Batch::estimate_empty);
    assert(!pricing.leave(Batch::estimate, empty, 1, Batch::estimate_empty));
    assert(pricing.leave(Batch::eval, another, 3, Batch::kind1));
    assert(pricing.samples[Batch::estimate].calls == 2 && pricing.samples[Batch::estimate_empty].calls == 1);
    assert(pricing.samples[Batch::estimate].ticks == 8 && pricing.samples[Batch::estimate_empty].ticks == 1);
    assert(pricing.samples[Batch::kind1].ticks == 14 && pricing.completed == 16);

    const auto local = worker.enter(Batch::loop, Batch::domestic);
    assert(worker.domestic_loop);
    worker.observe(&worker, &other, 1, 2);
    worker.observe(&worker, &other, 1, 3);
    worker.observe(&worker, &other, 0, 5);
    worker.observe(&other, &worker, 0, 7);
    assert(worker.leave(Batch::loop, local, 20, Batch::domestic));
    assert(!worker.domestic_loop && worker.samples[Batch::domestic].ticks == 20);
    worker.enter(Batch::loop, Batch::domestic);
    worker.observe(&other, &worker, 1, 1);
    assert(worker.samples[Batch::check].calls == 5 && worker.samples[Batch::repeat].ticks == 8);
    assert(worker.samples[Batch::changed].calls == 1);
    worker.enter(Batch::loop, Batch::domestic);
    assert(!worker.domestic_loop);
}
#endif

void test_qev_diag_snapshot_contract() {
    qe::QevDiagSnapshot snap{};
    assert(snap.on_0918e00_calls == 0ULL);
    assert(snap.on_0918e00_qpc_total == 0ULL);
    assert(snap.on_0918e00_qpc_max == 0ULL);
    assert(snap.mp_bypass_calls == 0ULL);
    assert(snap.tooltip_bypass_calls == 0ULL);
    assert(snap.ungated_08c60a0_calls == 0ULL);
    assert(snap.ungated_09649b0_calls == 0ULL);
    assert(snap.ungated_0dda1c0_calls == 0ULL);
    static_assert(sizeof(qe::QevDiagSnapshot) == 8u * sizeof(std::uint64_t));
    static_assert(std::is_trivially_copyable_v<qe::QevDiagSnapshot>);
    static_assert(std::is_same_v<decltype(&qe::diag_snapshot),
                                 void (*)(qe::QevDiagSnapshot&) noexcept>);
    static_assert(std::is_same_v<decltype(&qe::qev_0918_qpc_total),
                                 std::uint64_t (*)() noexcept>);

    snap.on_0918e00_calls = 11ULL;
    snap.on_0918e00_qpc_total = 22ULL;
    snap.on_0918e00_qpc_max = 33ULL;
    snap.mp_bypass_calls = 44ULL;
    snap.tooltip_bypass_calls = 55ULL;
    snap.ungated_08c60a0_calls = 66ULL;
    snap.ungated_09649b0_calls = 77ULL;
    snap.ungated_0dda1c0_calls = 88ULL;
    const qe::QevDiagSnapshot copy = snap;
    assert(copy.on_0918e00_calls == 11ULL);
    assert(copy.on_0918e00_qpc_total == 22ULL);
    assert(copy.on_0918e00_qpc_max == 33ULL);
    assert(copy.mp_bypass_calls == 44ULL);
    assert(copy.tooltip_bypass_calls == 55ULL);
    assert(copy.ungated_08c60a0_calls == 66ULL);
    assert(copy.ungated_09649b0_calls == 77ULL);
    assert(copy.ungated_0dda1c0_calls == 88ULL);
}

} // namespace

int main() {
    test_a_dda628_exact_math();
    test_b_guard_fallbacks();
    test_c_uint16_ah_and_span_multiplicity();
    test_d_flags40_mask_and_dda_memo();
    test_e_1867ba0_memo_and_flip_invalidation();
    test_f_sp_bypass_and_gates();
    test_qev2_a_queue_count_index();
    test_qev2_b_foreign_bucket_and_branch_a();
    test_domestic_sum_across_queue_eviction();
    test_sparse_queue_indices();
    test_qev2_c_8f72b0_switch();
    test_qev_diag_snapshot_contract();
    test_reload_during_scope();
#ifdef V3_PROFILE
    test_score_self_time();
#endif
    std::printf("queue_eval_fast_test: ok\n");
    return 0;
}
