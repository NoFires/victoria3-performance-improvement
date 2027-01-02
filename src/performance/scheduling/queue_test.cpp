#include "queue.hpp"
#include "features.hpp"
#include "join_transfer.hpp"

static_assert(v3::feature::valid(v3::feature::player));
static_assert(v3::feature::valid(v3::feature::wait | v3::feature::migration));
static_assert(v3::feature::valid(v3::feature::quick_wait | v3::feature::pool));
static_assert(!v3::feature::valid(v3::feature::wait | v3::feature::quick_wait));
static_assert(!v3::feature::valid(v3::feature::memory_only | v3::feature::pool));
static_assert(!v3::feature::valid(v3::feature::wake));
static_assert(!v3::feature::valid(v3::feature::trivial_action | v3::feature::timing));
static_assert(!v3::feature::valid(v3::feature::fast_rate | v3::feature::timing));
static_assert(!v3::feature::valid(0) && !v3::feature::valid(8192));
static_assert(!v3::feature::valid(v3::feature::country_grain | v3::feature::timing));
static_assert(!v3::feature::valid(v3::feature::direct_lookup | v3::feature::timing));
static_assert(!v3::feature::valid(v3::feature::audit_lookup | v3::feature::direct_lookup |
                                 v3::feature::copy_slots | v3::feature::timing));
static_assert(!v3::feature::valid(v3::feature::audit_distance | v3::feature::timing));
static_assert(v3::feature::valid(v3::feature::pricing_grain | v3::feature::copy_slots));
static_assert(v3::feature::valid(v3::feature::pricing_grain));
static_assert(!v3::feature::valid(v3::feature::audit_distance | v3::feature::fast_distance |
                                 v3::feature::observe_calls | v3::feature::timing));
static_assert(!v3::feature::valid(v3::feature::adaptive_search | v3::feature::pause_search));
static_assert(!v3::feature::valid(v3::feature::adaptive_search | v3::feature::observe_search));
static_assert(!v3::feature::valid(v3::feature::pause_search | v3::feature::observe_search));
static_assert(!v3::feature::valid(v3::feature::widget_counts | v3::feature::timing));
static_assert(v3::feature::valid(v3::feature::compact_save));
static_assert(!v3::feature::valid(v3::feature::observe_save));
static_assert(!v3::feature::valid(v3::feature::compact_save | v3::feature::observe_save | v3::feature::timing));
static_assert(v3::feature::valid(v3::feature::market_grain));
static_assert(v3::feature::valid(v3::feature::market_grain | v3::feature::pricing_grain));
static_assert(v3::feature::valid(v3::feature::smart_pace));
static_assert(v3::feature::valid(v3::feature::release_short_label));
static_assert(v3::feature::valid(v3::feature::construction_grain));
static_assert(v3::feature::valid(v3::feature::diplomacy_fast));
static_assert(v3::feature::valid(v3::feature::fast_isqrt));
static_assert(v3::feature::valid(v3::feature::yield_fast_skip));
static_assert(v3::feature::valid(v3::feature::smart_pace | v3::feature::smart_lock_gate));
static_assert(!v3::feature::valid(v3::feature::smart_lock_gate));
static_assert(v3::feature::valid(v3::feature::map_diorama_opt));
static_assert(v3::feature::valid(v3::feature::marker_diff_fast));
static_assert(v3::feature::valid(v3::feature::military_gui_cache));
static_assert(v3::feature::valid(v3::feature::astar_fast));
static_assert(v3::feature::valid(v3::feature::pop_qual_fast));
static_assert(v3::feature::player == 3816307413915568132ULL);
static_assert(!v3::feature::player_paths(v3::feature::memory_only));
static_assert(!v3::feature::player_paths(v3::feature::player ^ v3::feature::queue_eval_fast));
#ifdef V3_PROFILE
static_assert(!v3::feature::player_paths(v3::feature::player));
#else
static_assert(v3::feature::player_paths(v3::feature::player));
#endif
static_assert(v3::feature::valid(v3::feature::copy_slots | v3::feature::migration_direct_lookup));
static_assert(!v3::feature::valid(v3::feature::migration_direct_lookup));
static_assert(v3::feature::valid(v3::feature::state_trades_fast));
static_assert(v3::feature::valid(v3::feature::migration_commit_fast));
static_assert(v3::feature::valid(v3::feature::smart_pace | v3::feature::adaptive_pace));
static_assert(!v3::feature::valid(v3::feature::adaptive_pace));
static_assert(v3::feature::valid(v3::feature::smart_pace | v3::feature::gui_update_skip));
static_assert(!v3::feature::valid(v3::feature::gui_update_skip));
static_assert(v3::feature::valid(v3::feature::cnpm_fast));
static_assert(v3::feature::valid(v3::feature::market_delta_fast));
static_assert(v3::feature::valid(v3::feature::supply_astar_fast));
static_assert(v3::feature::valid(v3::feature::pop_set_fast));
static_assert(v3::feature::valid(v3::feature::queue_eval_fast));
static_assert(v3::feature::valid(v3::feature::player | v3::feature::queue_eval_fast));
// Retired experimental bit slots must be rejected by valid().
static_assert(!v3::feature::valid(1ULL << 47));
static_assert(!v3::feature::valid(1ULL << 48));
static_assert(!v3::feature::valid(1ULL << 51));
static_assert(!v3::feature::valid(1ULL << 56));
static_assert(!v3::feature::valid(1ULL << 57));
static_assert(!v3::feature::valid(1ULL << 59));
#ifdef V3_PROFILE
static_assert(v3::feature::valid(v3::feature::player | v3::feature::mp_resync_guard));
static_assert(v3::feature::valid(v3::feature::player | v3::feature::mp_resync_guard | v3::feature::mp_join_fast));
static_assert(!v3::feature::valid(v3::feature::player | v3::feature::mp_join_fast));
static_assert(v3::feature::valid(v3::feature::mp_resync_guard | v3::feature::mp_join_fast));
static_assert(!v3::feature::valid(v3::feature::mp_resync_guard | v3::feature::mp_join_fast | v3::feature::timing));
static_assert(!v3::feature::valid(v3::feature::memory_only | v3::feature::mp_resync_guard));
static_assert(v3::feature::valid(v3::feature::wall_profile));
static_assert(v3::feature::valid(v3::feature::player | v3::feature::wall_profile));
static_assert(v3::feature::valid(v3::feature::player | v3::feature::wall_profile | v3::feature::queue_eval_fast));
static_assert(v3::feature::valid(v3::feature::wall_profile | v3::feature::smart_pace | v3::feature::gui_update_skip));
static_assert(!v3::feature::valid(v3::feature::wall_profile | v3::feature::gui_update_skip));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::smart_pace | v3::feature::adaptive_pace));
static_assert(!v3::feature::valid(v3::feature::wall_profile | v3::feature::timing));
static_assert(!v3::feature::valid(v3::feature::wall_profile | v3::feature::opt_probe));
constexpr uint64_t player_no_probe_conflict =
    v3::feature::player & ~(v3::feature::map_diorama_opt | v3::feature::military_gui_cache);
static_assert(!v3::feature::valid(v3::feature::player | v3::feature::opt_probe));
static_assert(v3::feature::valid(player_no_probe_conflict | v3::feature::opt_probe));
static_assert(v3::feature::valid(player_no_probe_conflict | v3::feature::yield_fast_skip |
                                 v3::feature::smart_lock_gate | v3::feature::marker_diff_fast |
                                 v3::feature::opt_probe));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::opt_probe));
static_assert(!v3::feature::valid(v3::feature::opt_probe | v3::feature::map_diorama_opt));
static_assert(!v3::feature::valid(v3::feature::opt_probe | v3::feature::military_gui_cache));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::yield_fast_skip));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::smart_pace | v3::feature::smart_lock_gate));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::smart_pace));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::release_short_label));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::observe_calls | v3::feature::construction_grain));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::observe_calls | v3::feature::diplomacy_fast));
static_assert(!v3::feature::valid(v3::feature::timing | v3::feature::observe_calls | v3::feature::fast_isqrt));
static_assert(!v3::feature::valid(v3::feature::copy_slots | v3::feature::migration_direct_lookup |
                                  v3::feature::audit_lookup | v3::feature::timing));
static_assert(!v3::feature::valid(v3::feature::copy_slots | v3::feature::migration_direct_lookup |
                                  v3::feature::direct_lookup | v3::feature::timing));
static_assert(v3::feature::valid(v3::feature::market_grain | v3::feature::timing | v3::feature::observe_calls));
static_assert(v3::feature::valid(v3::feature::widget_counts | v3::feature::timing | v3::feature::observe_calls));
static_assert(v3::feature::valid(v3::feature::adaptive_search | v3::feature::copy_slots));
static_assert(!v3::feature::valid(v3::feature::player | v3::feature::pause_search));
static_assert(!v3::feature::valid(v3::feature::adaptive_search | v3::feature::pricing_grain));
static_assert(!v3::feature::valid(v3::feature::observe_search | v3::feature::market_grain));
static_assert(v3::feature::valid(v3::feature::fast_distance | v3::feature::observe_calls | v3::feature::timing));
static_assert(v3::feature::valid(v3::feature::country_grain | v3::feature::observe_calls |
                                 v3::feature::copy_slots | v3::feature::timing | v3::feature::audit_lookup));
static_assert(v3::feature::valid(v3::feature::observe_calls | v3::feature::timing));
static_assert(v3::feature::valid(v3::feature::pulse_filter | v3::feature::fast_rate |
                                 v3::feature::observe_calls | v3::feature::timing));
static_assert(v3::feature::valid(v3::feature::wake | v3::feature::timing));
#else
static_assert(v3::feature::valid(v3::feature::mp_resync_guard));
static_assert(!v3::feature::valid(v3::feature::player | v3::feature::mp_resync_guard | v3::feature::mp_join_fast));
static_assert(v3::feature::valid(v3::feature::player | v3::feature::mp_resync_guard));
static_assert(!v3::feature::valid(v3::feature::wall_profile));
static_assert(!v3::feature::valid(v3::feature::player | v3::feature::wall_profile));
static_assert(!v3::feature::valid(v3::feature::player | v3::feature::opt_probe));
static_assert(!v3::feature::valid(v3::feature::opt_probe));
static_assert(!v3::feature::valid(v3::feature::adaptive_search));
static_assert(!v3::feature::valid(v3::feature::timing));
#endif
// sanitize_subset closure & pruning assertions.
static_assert(v3::feature::sanitize_subset(0) == 0);
static_assert(v3::feature::sanitize_subset(v3::feature::memory_only) == v3::feature::memory_only);
static_assert(v3::feature::sanitize_subset(v3::feature::player) == v3::feature::player);
static_assert(v3::feature::sanitize_subset(v3::feature::adaptive_pace | v3::feature::gui_update_skip |
                                           v3::feature::smart_lock_gate) == 0);
static_assert(v3::feature::sanitize_subset(v3::feature::wait | v3::feature::adaptive_pace |
                                           v3::feature::gui_update_skip) == v3::feature::wait);
static_assert(v3::feature::sanitize_subset(v3::feature::migration_direct_lookup | v3::feature::wait) ==
              v3::feature::wait);
static_assert(v3::feature::sanitize_subset(v3::feature::mp_join_fast) == 0);
#ifdef V3_PROFILE
static_assert(v3::feature::sanitize_subset(v3::feature::timing | v3::feature::audit_lookup |
                                           v3::feature::direct_lookup) == v3::feature::timing);
static_assert(v3::feature::sanitize_subset(v3::feature::timing | v3::feature::country_grain |
                                           v3::feature::widget_counts) == v3::feature::timing);
static_assert(v3::feature::sanitize_subset(v3::feature::observe_calls | v3::feature::country_grain) == 0);
static_assert(v3::feature::sanitize_subset(v3::feature::player | v3::feature::mp_resync_guard |
                                           v3::feature::mp_join_fast) ==
              (v3::feature::player | v3::feature::mp_resync_guard | v3::feature::mp_join_fast));
#else
static_assert(v3::feature::sanitize_subset(v3::feature::timing | v3::feature::wait) == v3::feature::wait);
#endif
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
#ifdef V3_PROFILE
    for (unsigned mode : {1u, 2u, 3u, 0u}) {
        v3::feature::schedule_mode.store(mode);
        assert(v3::feature::combined_schedule() == (mode == 3));
    }
#endif
    using namespace v3::join_transfer;
    Config cfg{1024000, 1, 1, 1};
    assert(!tune(cfg, 2, 2) && cfg.chunk == 1024000);
    cfg.fast = 0;
    assert(!tune(cfg, 4, 2) && !tune(cfg, 2, 0));
    assert(tune(cfg, 2, 2) && cfg.chunk == 0x78000 && cfg.simultaneous == 1);
    assert(!tune(cfg, 2, 2));
    cfg = {16000, 2, 0, 1};
    assert(tune(cfg, 2, 1) && cfg.chunk == 16000 && cfg.simultaneous == 3 && !tune(cfg, 2, 1));
    cfg.chunk = -1;
    assert(!tune(cfg, 2, 2));
    assert(!due(-1) && !due(0.0159) && due(0.016) && due(1.0 / 12) && !due(0.1));
    for (int n : {1, 2, 3, 6, 12, 33, 64, 96, 128}) {
        std::vector<v3::WaitSlot> slots(n);
        v3::Batch batch{slots.data(), n};
        for (int requested : {1, 2, n, n + 1, 5 * n}) {
            for (int mode : {-1, 0, 2, 3 * n}) {
                for (int initial = 0; initial < 81; ++initial) {
                    int code = initial, ready = 0, sleeping = 0;
                    for (auto& slot : slots) {
                        slot.state = code % 3;
                        ready += slot.state == 2;
                        sleeping += slot.state == 1;
                        code = code / 3 + (code % 3) * 27;
                    }
                    int signals = 0;
                    auto signal = [&](v3::WaitSlot* slot) {
                        assert(slot->state != 2);
                        ++signals;
                        slot->state = 2;
                    };
                    if (mode < 0) batch.notify(requested, signal);
                    else batch.notify_pending(requested, mode, signal);
                    const int expected = mode < 0
                        ? (sleeping < requested ? n : ready + requested)
                        : std::min(n, std::max(requested, mode));
                    assert(ready + signals >= expected && signals <= n - ready);
                }
            }
        }
    }
    std::puts("PASS queue notification, saturation, transition, sleep, ready, 1..128 slots");
}
