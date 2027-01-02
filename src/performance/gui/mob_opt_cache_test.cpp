#include "mob_opt_cache.cpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
std::uint64_t g_test_cmd_epoch = 42ULL * v3::pace::ActivityScope::step;
std::uint64_t g_test_sel_epoch = 1u;
}

MH_STATUS WINAPI MH_CreateHook(void*, void*, void**) { return MH_ERROR_NOT_INITIALIZED; }
MH_STATUS WINAPI MH_RemoveHook(void*) { return MH_ERROR_NOT_INITIALIZED; }
std::uint64_t v3::pace::command_epoch() noexcept { return g_test_cmd_epoch; }
std::uint64_t v3::gui_cache::current_sel_epoch() noexcept { return g_test_sel_epoch; }

namespace {
alignas(8) unsigned char g_base[0x5c9d6dc]{};
alignas(8) unsigned char g_app[0x610]{};
alignas(8) unsigned char g_logic[0x118]{};
alignas(8) unsigned char g_form[0x400]{};
alignas(8) unsigned char g_opt_truck[0x20]{};
alignas(8) unsigned char g_opt_rail[0x20]{};
alignas(8) unsigned char g_opt_aid[0x20]{};
alignas(8) unsigned char g_opt_query[0x220]{};
std::uintptr_t g_active_buf[4]{};

int g_calls_act = 0;
int g_calls_deact = 0;
int g_calls_poss = 0;
std::uint8_t g_ret_act = 1u;
std::uint8_t g_ret_deact = 0u;
std::uint8_t g_ret_poss = 1u;
bool g_nest_poss = false;
bool g_mutate_access_in_call = false;
bool g_mutate_active_in_call = false;
bool g_mutate_fid_in_call = false;
bool g_mutate_cid_in_call = false;
bool g_mutate_ver_in_call = false;
bool g_mutate_sel_in_call = false;
bool g_mutate_cmd_in_call = false;
bool g_mutate_busy_in_call = false;

template <class T>
void put(void* p, T v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

void set_active(const std::uintptr_t* ptrs, std::int32_t count) noexcept {
    put(g_form + v3::mob_opt_cache::kOffFormActiveCount, count);
    if (count > 0 && ptrs) {
        std::memcpy(g_active_buf, ptrs, static_cast<std::size_t>(count) * sizeof(std::uintptr_t));
        put(g_form + v3::mob_opt_cache::kOffFormActivePtr,
            static_cast<const std::uintptr_t*>(g_active_buf));
    } else {
        put(g_form + v3::mob_opt_cache::kOffFormActivePtr, ptrs);
    }
}

void set_access(std::int32_t v) noexcept {
    __atomic_store_n(reinterpret_cast<std::int32_t*>(
                         g_base + v3::mob_opt_cache::kRvaGameStateAccess),
                     v, __ATOMIC_RELEASE);
}

void set_role(std::uint8_t role) noexcept {
    __atomic_store_n(g_base + v3::mp_state::kRvaMpRole, role, __ATOMIC_RELEASE);
}

std::uint8_t WINAPI fake_poss(const unsigned char*, const unsigned char*, void*) {
    ++g_calls_poss;
    if (g_mutate_ver_in_call) {
        put<std::uint32_t>(g_logic + 0x08, 222u);
    }
    return g_ret_poss;
}

std::uint8_t WINAPI fake_deact(const unsigned char*, const unsigned char*, void*) {
    ++g_calls_deact;
    return g_ret_deact;
}

std::uint8_t WINAPI fake_act(const unsigned char* opt, const unsigned char* form, void*) {
    ++g_calls_act;
    if (g_nest_poss) {
        const auto p = v3::mob_opt_cache::on_mob_opt_query<
            v3::mob_opt_cache::kModeCheckPossible>(opt, form, nullptr);
        if (!p) return 0u;
    }
    if (g_mutate_access_in_call) set_access(2);
    if (g_mutate_active_in_call) {
        const std::uintptr_t swapped[] = {reinterpret_cast<std::uintptr_t>(g_opt_rail)};
        set_active(swapped, 1);
    }
    if (g_mutate_fid_in_call) put<std::uint32_t>(g_form + v3::mob_opt_cache::kOffFormId, 99u);
    if (g_mutate_cid_in_call) put<std::uint32_t>(g_form + v3::mob_opt_cache::kOffFormCountryId, 88u);
    if (g_mutate_sel_in_call) ++g_test_sel_epoch;
    if (g_mutate_cmd_in_call) g_test_cmd_epoch += v3::pace::ActivityScope::step;
    if (g_mutate_busy_in_call) g_test_cmd_epoch += 1u;
    return g_ret_act;
}

void reset_fixture() noexcept {
    using namespace v3::mob_opt_cache;
    g_image = g_base;
    g_enabled = true;
    g_hooked = true;
    g_empty_ok = true;
    g_shadow = false;
    g_tripped.store(0u, std::memory_order_release);
    g_hits.store(0u, std::memory_order_relaxed);
    g_misses.store(0u, std::memory_order_relaxed);
    g_bypass.store(0u, std::memory_order_relaxed);
    g_empty_hits.store(0u, std::memory_order_relaxed);
    g_shadow_chk.store(0u, std::memory_order_relaxed);
    g_shadow_diff.store(0u, std::memory_order_relaxed);
    // Default test option has non-empty triggers so UI-cache tests exercise the full path.
    put<std::uint32_t>(g_opt_query + kOffOptCanDeactivate + kOffTriggerCount, 1u);
    put<std::uint32_t>(g_opt_query + kOffOptCanActivate + kOffTriggerCount, 1u);
    g_orig[kModeCanActivate] = fake_act;
    g_orig[kModeCanDeactivate] = fake_deact;
    g_orig[kModeCheckPossible] = fake_poss;
    if (g_fls_slot.load(std::memory_order_acquire) == FLS_OUT_OF_INDEXES) {
        const DWORD slot = FlsAlloc(table_dtor);
        assert(slot != FLS_OUT_OF_INDEXES);
        g_fls_slot.store(slot, std::memory_order_release);
    }
    if (auto* tbl = get_or_create_table()) tbl->init();

    const auto* a = g_app;
    const auto* l = g_logic;
    put(g_base + 0x5c70d70, a);
    put(g_app + 0x608, l);
    g_app[0x588] = 4;
    g_app[0x58c] = 6;
    g_base[0x5c9d6db] = 1;
    set_access(1);
    set_role(0);
    put<std::uint32_t>(g_logic + 0x08, 100u);
    put<std::uint32_t>(g_form + kOffFormId, 11u);
    put<std::uint32_t>(g_form + kOffFormCountryId, 7u);
    const std::uintptr_t truck[] = {reinterpret_cast<std::uintptr_t>(g_opt_truck)};
    set_active(truck, 1);

    g_test_cmd_epoch = 42ULL * v3::pace::ActivityScope::step;
    g_test_sel_epoch = 1u;
    g_calls_act = g_calls_deact = g_calls_poss = 0;
    g_ret_act = 1u;
    g_ret_deact = 0u;
    g_ret_poss = 1u;
    g_nest_poss = false;
    g_mutate_access_in_call = false;
    g_mutate_active_in_call = false;
    g_mutate_fid_in_call = false;
    g_mutate_cid_in_call = false;
    g_mutate_ver_in_call = false;
    g_mutate_sel_in_call = false;
    g_mutate_cmd_in_call = false;
    g_mutate_busy_in_call = false;
    reset_session();
}

void test_fnv_and_table_unit() {
    using namespace v3::mob_opt_cache;

    // Zeroed allocation equivalent (HeapAlloc HEAP_ZERO_MEMORY) must never produce false hits.
    alignas(MobOptCacheTable) static unsigned char raw_zeroed[sizeof(MobOptCacheTable)]{};
    auto& zeroed = *reinterpret_cast<MobOptCacheTable*>(raw_zeroed);
    const EpochKey ek{1, 1, 0x100, 0x200, 65536, 1, 10};
    const QueryKey qk{0, 0, 0, 0, 0, 0, 0};
    std::uint8_t val = 99u;
    assert(!zeroed.lookup(ek, qk, val));
    zeroed.init();
    assert(!zeroed.lookup(ek, qk, val));

    // Hash rejects invalid counts and distinguishes mutually exclusive swaps and order.
    std::uint64_t h0 = 0, h_truck = 0, h_rail = 0, h_ab = 0, h_ba = 0;
    assert(!hash_active_options(nullptr, -1, h0));
    assert(!hash_active_options(nullptr, kMaxActiveOptions + 1, h0));
    assert(!hash_active_options(nullptr, 1, h0));
    assert(hash_active_options(nullptr, 0, h0));
    const std::uintptr_t truck[] = {reinterpret_cast<std::uintptr_t>(g_opt_truck)};
    const std::uintptr_t rail[] = {reinterpret_cast<std::uintptr_t>(g_opt_rail)};
    const std::uintptr_t ab[] = {reinterpret_cast<std::uintptr_t>(g_opt_truck),
                                 reinterpret_cast<std::uintptr_t>(g_opt_aid)};
    const std::uintptr_t ba[] = {reinterpret_cast<std::uintptr_t>(g_opt_aid),
                                 reinterpret_cast<std::uintptr_t>(g_opt_truck)};
    assert(hash_active_options(truck, 1, h_truck));
    assert(hash_active_options(rail, 1, h_rail));
    assert(hash_active_options(ab, 2, h_ab));
    assert(hash_active_options(ba, 2, h_ba));
    assert(h_truck != h_rail && h_ab != h_ba && h_truck != h0);

    // Rollback to an earlier logic_ver never revives stale results.
    MobOptCacheTable tbl{};
    tbl.init();
    const QueryKey qk1{reinterpret_cast<std::uintptr_t>(g_opt_query),
                       reinterpret_cast<std::uintptr_t>(g_form),
                       h_truck, 11u, 7u, 1, kModeCanActivate};
    assert(!tbl.lookup(ek, qk1, val));
    assert(tbl.store_if_gen(tbl.generation(), ek, qk1, 1u));
    assert(tbl.lookup(ek, qk1, val) && val == 1u);
    auto ek2 = ek;
    ek2.logic_ver = 11u;
    assert(!tbl.lookup(ek2, qk1, val));
    assert(!tbl.lookup(ek, qk1, val));
}

void test_gating_and_active_swap() {
    using namespace v3::mob_opt_cache;
    reset_fixture();

    // SP, MP client, MP host all eligible when access == 1 and idle.
    for (std::uint8_t role : {0u, 1u, 2u}) {
        reset_fixture();
        set_role(role);
        assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
        assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
        assert(g_calls_act == 1 && g_hits.load() == 1u && g_misses.load() == 1u);
    }

    // Mutually exclusive option swap (truck <-> rail) with same active_count == 1 must miss!
    reset_fixture();
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 1);
    g_ret_act = 0u;
    const std::uintptr_t rail[] = {reinterpret_cast<std::uintptr_t>(g_opt_rail)};
    set_active(rail, 1);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(g_calls_act == 2);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(g_calls_act == 2);

    // Invalid active counts / null active ptr bypass cache completely.
    reset_fixture();
    put<std::int32_t>(g_form + kOffFormActiveCount, -1);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    put<std::int32_t>(g_form + kOffFormActiveCount, kMaxActiveOptions + 1);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    set_active(nullptr, 1);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 4 && g_hits.load() == 0u && g_bypass.load() == 4u);

    // Gating: access == 0 and access == 2 (logic write!), err != nullptr, busy(ce), role > 2, !live_logic.
    reset_fixture();
    int dummy_err = 0;
    set_access(0);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    set_access(2);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    set_access(1);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, &dummy_err) == 1u);
    g_test_cmd_epoch += 1u; // ActivityScope::busy
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    g_test_cmd_epoch -= 1u;
    set_role(3u);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    set_role(0u);
    g_base[0x5c9d6db] = 0u;
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 6 && g_hits.load() == 0u && g_bypass.load() == 6u);
}

void test_nesting_and_post_validation() {
    using namespace v3::mob_opt_cache;

    // Nested CanActivate -> CheckPossible stores BOTH entries without clearing outer.
    reset_fixture();
    g_nest_poss = true;
    g_ret_poss = 1u;
    g_ret_act = 1u;
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 1 && g_calls_poss == 1);
    assert(on_mob_opt_query<kModeCheckPossible>(g_opt_query, g_form, nullptr) == 1u);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 1 && g_calls_poss == 1);
    assert(on_mob_opt_query<kModeCanDeactivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(on_mob_opt_query<kModeCanDeactivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(g_calls_deact == 1);

    // Nested mutation of logic_ver prevents outer store even if restored later.
    reset_fixture();
    g_nest_poss = true;
    g_mutate_ver_in_call = true;
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    g_nest_poss = false;
    g_mutate_ver_in_call = false;
    put<std::uint32_t>(g_logic + 0x08, 100u);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 2);

    // Post-call mutation of access / active_options / formation_id / country_id / sel / cmd / busy rejects store.
    for (int which = 0; which < 7; ++which) {
        reset_fixture();
        if (which == 0) g_mutate_access_in_call = true;
        if (which == 1) g_mutate_active_in_call = true;
        if (which == 2) g_mutate_fid_in_call = true;
        if (which == 3) g_mutate_cid_in_call = true;
        if (which == 4) g_mutate_sel_in_call = true;
        if (which == 5) g_mutate_cmd_in_call = true;
        if (which == 6) g_mutate_busy_in_call = true;
        assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
        assert(g_calls_act == 1);
        g_mutate_access_in_call = false;
        g_mutate_active_in_call = false;
        g_mutate_fid_in_call = false;
        g_mutate_cid_in_call = false;
        g_mutate_sel_in_call = false;
        g_mutate_cmd_in_call = false;
        g_mutate_busy_in_call = false;
        set_access(1);
        const std::uintptr_t truck[] = {reinterpret_cast<std::uintptr_t>(g_opt_truck)};
        set_active(truck, 1);
        put<std::uint32_t>(g_form + kOffFormId, 11u);
        put<std::uint32_t>(g_form + kOffFormCountryId, 7u);
        if (which == 6) g_test_cmd_epoch -= 1u;
        assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
        assert(g_calls_act == 2);
    }

    // session_reset::g_session_gen and mob_opt_cache::reset_session invalidate cached values.
    reset_fixture();
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    reset_session();
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 2);
    v3::session_reset::g_session_gen.fetch_add(1u, std::memory_order_release);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 3);
}

void test_empty_trigger_fast_path() {
    using namespace v3::mob_opt_cache;
    int dummy_err = 0;

    // CanDeactivate empty trigger returns 1 in ALL contexts (UI, AI/sim access==2, MP, err!=null).
    reset_fixture();
    put<std::uint32_t>(g_opt_query + kOffOptCanDeactivate + kOffTriggerCount, 0u);
    set_access(2);
    set_role(3u);
    g_test_cmd_epoch += 1u;
    assert(on_mob_opt_query<kModeCanDeactivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(on_mob_opt_query<kModeCanDeactivate>(g_opt_query, g_form, &dummy_err) == 1u);
    assert(g_calls_deact == 0 && g_empty_hits.load() == 2u);

    // Non-empty CanDeactivate trigger falls through normally.
    put<std::uint32_t>(g_opt_query + kOffOptCanDeactivate + kOffTriggerCount, 2u);
    assert(on_mob_opt_query<kModeCanDeactivate>(g_opt_query, g_form, &dummy_err) == 0u);
    assert(g_calls_deact == 1 && g_empty_hits.load() == 2u);

    // CanActivate empty trigger with err == nullptr delegates to CheckPossible (UI cache + AI/sim).
    reset_fixture();
    put<std::uint32_t>(g_opt_query + kOffOptCanActivate + kOffTriggerCount, 0u);
    g_ret_poss = 0u;
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(g_calls_act == 0 && g_calls_poss == 1 && g_empty_hits.load() == 2u && g_hits.load() == 1u);
    // AI/sim (access == 2) still bypasses CanActivate body and calls orig CheckPossible directly.
    set_access(2);
    g_ret_poss = 1u;
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 0 && g_calls_poss == 2 && g_empty_hits.load() == 3u);
    // err != nullptr must fall through to orig CanActivate.
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, &dummy_err) == 1u);
    assert(g_calls_act == 1 && g_empty_hits.load() == 3u);

    // g_empty_ok == false disables empty-trigger fast paths cleanly.
    reset_fixture();
    g_empty_ok = false;
    put<std::uint32_t>(g_opt_query + kOffOptCanDeactivate + kOffTriggerCount, 0u);
    put<std::uint32_t>(g_opt_query + kOffOptCanActivate + kOffTriggerCount, 0u);
    assert(on_mob_opt_query<kModeCanDeactivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_deact == 1 && g_calls_act == 1 && g_empty_hits.load() == 0u);

    // Shadow mismatch on empty CanDeactivate trips permanently and returns native result.
    reset_fixture();
    g_shadow = true;
    put<std::uint32_t>(g_opt_query + kOffOptCanDeactivate + kOffTriggerCount, 0u);
    g_ret_deact = 1u;
    assert(on_mob_opt_query<kModeCanDeactivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_shadow_chk.load() == 1u && g_shadow_diff.load() == 0u && g_tripped.load() == 0u);
    g_ret_deact = 0u;
    assert(on_mob_opt_query<kModeCanDeactivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(g_shadow_chk.load() == 2u && g_shadow_diff.load() == 1u && g_tripped.load() == 1u);

    // Shadow mismatch on empty CanActivate trips permanently and returns native result.
    reset_fixture();
    g_shadow = true;
    put<std::uint32_t>(g_opt_query + kOffOptCanActivate + kOffTriggerCount, 0u);
    g_ret_poss = 1u;
    g_ret_act = 1u;
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 1 && g_shadow_chk.load() == 1u && g_shadow_diff.load() == 0u &&
           g_tripped.load() == 0u);
    // Call 2 hits CheckPossible cache (shadow_chk +1) then trips on CanActivate mismatch (shadow_chk +1).
    g_ret_act = 0u;
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(g_calls_act == 2 && g_shadow_chk.load() == 3u && g_shadow_diff.load() == 1u &&
           g_tripped.load() == 1u);
}

void test_shadow_and_summary() {
    using namespace v3::mob_opt_cache;
    reset_fixture();
    g_shadow = true;
    // Miss populates cache.
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 1 && g_shadow_chk.load() == 0u);
    // Matching hit checks shadow and keeps active.
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 1u);
    assert(g_calls_act == 2 && g_shadow_chk.load() == 1u && g_shadow_diff.load() == 0u &&
           g_tripped.load() == 0u);
    // Mismatch trips permanently and returns native result.
    g_ret_act = 0u;
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(g_calls_act == 3 && g_shadow_chk.load() == 2u && g_shadow_diff.load() == 1u &&
           g_tripped.load() == 1u);
    // Subsequent calls bypass cache permanently.
    assert(on_mob_opt_query<kModeCanActivate>(g_opt_query, g_form, nullptr) == 0u);
    assert(g_calls_act == 4 && g_bypass.load() == 1u);

    char buf[256]{};
    const std::size_t n = summary(buf, sizeof(buf));
    assert(n > 0u && n == std::strlen(buf));
    assert(std::strcmp(buf,
                       "[mob_opt_cache] enabled=1 hooked=1 shadow=1 tripped=1 "
                       "hits=0 misses=1 bypass=1 empty=0 shadow_chk=2 shadow_diff=1\n") == 0);
    assert(summary(nullptr, sizeof(buf)) == 0u);
    assert(summary(buf, 0u) == 0u);
    char small[16]{};
    const std::size_t sn = summary(small, sizeof(small));
    assert(sn == 15u && small[15] == '\0');
}
} // namespace

int main() {
    test_fnv_and_table_unit();
    test_gating_and_active_swap();
    test_nesting_and_post_validation();
    test_empty_trigger_fast_path();
    test_shadow_and_summary();
    std::puts("PASS mob_opt_cache FNV-1a swap, strict access==1 gating, nesting, rollback, empty triggers, shadow trip, summary");
    return 0;
}
