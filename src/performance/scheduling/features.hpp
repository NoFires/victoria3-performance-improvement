#pragma once

#include <cstdint>
#ifdef V3_PROFILE
#include <atomic>
#endif

// Stable selection bits for comparisons of individual 1.15.3 engine paths.
// These select implementations, never the number of game workers.
namespace v3::feature {
#ifdef V3_PROFILE
inline std::atomic<unsigned> schedule_mode{};
inline bool combined_schedule() noexcept {
    return schedule_mode.load(std::memory_order_relaxed) == 3;
}
#endif

constexpr uint64_t batch = 3; // 1 observes, 2 coalesces, 3 considers the shared ring.
constexpr uint64_t wait = 4;
constexpr uint64_t pool = 8;
constexpr uint64_t growth = 16;
constexpr uint64_t init_rows = 32;
constexpr uint64_t memory_only = 64;
constexpr uint64_t timing = 128;
constexpr uint64_t migration = 256;
constexpr uint64_t render_budget = 512;
constexpr uint64_t short_label = 1024;
constexpr uint64_t copy_slots = 2048;
constexpr uint64_t wake = 4096;
constexpr uint64_t pulse_filter = 8192;
constexpr uint64_t quick_wait = 16384;
constexpr uint64_t modifiers = 32768;
constexpr uint64_t observe_search = 65536;
constexpr uint64_t pause_search = 131072;
constexpr uint64_t observe_calls = 262144;
constexpr uint64_t trivial_action = 524288;
constexpr uint64_t observe_save = 1048576;
constexpr uint64_t compact_save = 2097152;
constexpr uint64_t fast_rate = 4194304;
constexpr uint64_t country_grain = 8388608;
constexpr uint64_t audit_lookup = 16777216;
constexpr uint64_t direct_lookup = 33554432;
constexpr uint64_t audit_distance = 67108864;
constexpr uint64_t fast_distance = 134217728;
constexpr uint64_t pricing_grain = 268435456;
constexpr uint64_t adaptive_search = 536870912;
constexpr uint64_t widget_counts = 1073741824;
constexpr uint64_t market_grain = 1ULL << 31;
constexpr uint64_t smart_pace = 1ULL << 32;
constexpr uint64_t release_short_label = 1ULL << 33;
constexpr uint64_t construction_grain = 1ULL << 34;
constexpr uint64_t diplomacy_fast = 1ULL << 35;
constexpr uint64_t fast_isqrt = 1ULL << 36;
constexpr uint64_t opt_probe = 1ULL << 37;
constexpr uint64_t yield_fast_skip = 1ULL << 38;
constexpr uint64_t smart_lock_gate = 1ULL << 39;
constexpr uint64_t map_diorama_opt = 1ULL << 40;
constexpr uint64_t marker_diff_fast = 1ULL << 41;
constexpr uint64_t military_gui_cache = 1ULL << 42;
constexpr uint64_t astar_fast = 1ULL << 43;
constexpr uint64_t pop_qual_fast = 1ULL << 44;
constexpr uint64_t migration_direct_lookup = 1ULL << 45;
constexpr uint64_t wall_profile = 1ULL << 46;
// Bits 47, 48, 51, 56, 57, 59 retired (unpromoted experimental paths pruned).
constexpr uint64_t state_trades_fast = 1ULL << 49;
constexpr uint64_t migration_commit_fast = 1ULL << 50;
constexpr uint64_t adaptive_pace = 1ULL << 52;
constexpr uint64_t gui_update_skip = 1ULL << 53;
constexpr uint64_t cnpm_fast = 1ULL << 54;
constexpr uint64_t market_delta_fast = 1ULL << 55;
constexpr uint64_t supply_astar_fast = 1ULL << 58;
constexpr uint64_t pop_set_fast = 1ULL << 60;
constexpr uint64_t queue_eval_fast = 1ULL << 61;
constexpr uint64_t mp_resync_guard = 1ULL << 62;
constexpr uint64_t mp_join_fast = 1ULL << 63;
constexpr uint64_t search = observe_search | pause_search | adaptive_search;
constexpr uint64_t player = wait | copy_slots | modifiers | compact_save |
                            pricing_grain | market_grain |
                            smart_pace | release_short_label | construction_grain |
                            diplomacy_fast | fast_isqrt | yield_fast_skip |
                            map_diorama_opt | marker_diff_fast | military_gui_cache |
                            astar_fast | pop_qual_fast | migration_direct_lookup |
                            state_trades_fast | migration_commit_fast | adaptive_pace |
                            gui_update_skip | cnpm_fast | market_delta_fast |
                            supply_astar_fast | pop_set_fast | queue_eval_fast;

// Profiling builds keep explicit opt-in for paired runs with the same task mask.
constexpr bool player_paths(uint64_t mode) {
#ifdef V3_PROFILE
    (void)mode;
    return false;
#else
    return mode == player;
#endif
}

constexpr uint64_t needs_timer = render_budget | short_label | wake | observe_calls |
                                 trivial_action | observe_save | pulse_filter | fast_rate |
                                 country_grain | audit_lookup | direct_lookup | audit_distance | fast_distance |
                                 widget_counts;
constexpr uint64_t diagnostic = timing | needs_timer | search | opt_probe | wall_profile | mp_join_fast;
constexpr uint64_t tasks = batch | wait | pool | growth | init_rows | migration |
                           copy_slots | quick_wait | modifiers | pricing_grain | market_grain | compact_save |
                           smart_pace | release_short_label | construction_grain |
                           diplomacy_fast | fast_isqrt | yield_fast_skip | smart_lock_gate |
                           map_diorama_opt | marker_diff_fast | military_gui_cache |
                           astar_fast | pop_qual_fast | migration_direct_lookup |
                           state_trades_fast | migration_commit_fast | adaptive_pace |
                           gui_update_skip | cnpm_fast | market_delta_fast |
                           supply_astar_fast | pop_set_fast | queue_eval_fast | mp_resync_guard;

constexpr bool valid(uint64_t mode) {
    if (mode == memory_only) return true;
    if (!mode || (mode & ~(tasks | diagnostic))) return false;
    if ((mode & mp_join_fast) && !(mode & mp_resync_guard)) return false;
    if ((mode & needs_timer) && !(mode & timing)) return false;
    if ((mode & wall_profile) && (mode & (timing | opt_probe))) return false;
    if ((mode & timing) && (mode & (smart_pace | mp_join_fast | release_short_label | opt_probe |
                                      yield_fast_skip | smart_lock_gate))) return false;
    if ((mode & smart_lock_gate) && !(mode & smart_pace)) return false;
    if ((mode & adaptive_pace) && !(mode & smart_pace)) return false;
    if ((mode & gui_update_skip) && !(mode & smart_pace)) return false;
    if ((mode & opt_probe) && (mode & (map_diorama_opt | military_gui_cache))) return false;
    if ((mode & observe_calls) && (mode & (construction_grain | diplomacy_fast | fast_isqrt))) return false;
    if ((mode & (trivial_action | pulse_filter | fast_rate | country_grain |
                 audit_distance | fast_distance | widget_counts)) && !(mode & observe_calls)) return false;
    if ((mode & (audit_lookup | direct_lookup)) && !(mode & copy_slots)) return false;
    if ((mode & (audit_lookup | direct_lookup)) == (audit_lookup | direct_lookup)) return false;
    if ((mode & migration_direct_lookup) && !(mode & copy_slots)) return false;
    if ((mode & migration_direct_lookup) && (mode & (audit_lookup | direct_lookup))) return false;
    if ((mode & audit_distance) && (mode & fast_distance)) return false;
    if ((mode & observe_save) && (mode & compact_save)) return false;
    if ((mode & wait) && (mode & quick_wait)) return false;
    const uint64_t retry = mode & search;
    if (retry && (retry & (retry - 1))) return false;
    if (retry && (mode & (pricing_grain | market_grain))) return false;
#ifndef V3_PROFILE
    if (mode & diagnostic) return false;
#endif
    return true;
}

// Prune bits whose prerequisites were removed when intersecting a valid requested
// mask with the union of enabled official plugins. Never adds bits.
constexpr uint64_t sanitize_subset(uint64_t mode) noexcept {
    if (mode == memory_only) return memory_only;
    mode &= ~memory_only;
    mode &= (tasks | diagnostic);
#ifndef V3_PROFILE
    mode &= ~diagnostic;
#endif
    constexpr std::uint64_t kNeedsObserveCalls =
        trivial_action | pulse_filter | fast_rate | country_grain |
        audit_distance | fast_distance | widget_counts;
    for (;;) {
        const uint64_t prev = mode;
        if (!(mode & mp_resync_guard)) mode &= ~mp_join_fast;
        if (!(mode & timing)) mode &= ~needs_timer;
        if (!(mode & smart_pace)) mode &= ~(smart_lock_gate | adaptive_pace | gui_update_skip);
        if (!(mode & observe_calls)) mode &= ~kNeedsObserveCalls;
        if (!(mode & copy_slots)) mode &= ~(audit_lookup | direct_lookup | migration_direct_lookup);
        if (mode == prev) break;
    }
    return mode;
}

namespace detail {
inline constexpr std::uint64_t kMaskMemory = compact_save | memory_only | pool;
inline constexpr std::uint64_t kMaskRendering =
    smart_pace | release_short_label | yield_fast_skip | smart_lock_gate |
    map_diorama_opt | marker_diff_fast | military_gui_cache | adaptive_pace | gui_update_skip;
inline constexpr std::uint64_t kMaskSimulation =
    batch | wait | growth | init_rows | migration | copy_slots | quick_wait | modifiers |
    pricing_grain | market_grain | construction_grain | diplomacy_fast | fast_isqrt |
    astar_fast | pop_qual_fast | migration_direct_lookup | state_trades_fast |
    migration_commit_fast | cnpm_fast | market_delta_fast | supply_astar_fast |
    pop_set_fast | queue_eval_fast | mp_resync_guard | mp_join_fast;
inline constexpr std::uint64_t kMaskDiagnostics =
    timing | render_budget | short_label | wake | pulse_filter | observe_calls |
    trivial_action | observe_save | fast_rate | country_grain | audit_lookup |
    direct_lookup | audit_distance | fast_distance | widget_counts | search |
    opt_probe | wall_profile;

static_assert((kMaskMemory & kMaskRendering) == 0);
static_assert((kMaskMemory & kMaskSimulation) == 0);
static_assert((kMaskMemory & kMaskDiagnostics) == 0);
static_assert((kMaskRendering & kMaskSimulation) == 0);
static_assert((kMaskRendering & kMaskDiagnostics) == 0);
static_assert((kMaskSimulation & kMaskDiagnostics) == 0);
static_assert((kMaskMemory | kMaskRendering | kMaskSimulation | kMaskDiagnostics) ==
              (tasks | diagnostic | memory_only));

constexpr bool check_subset_closure_for(uint64_t req) noexcept {
    if (!valid(req)) return false;
    // Check all 16 official-plugin on/off subsets.
    for (unsigned s = 0; s < 16u; ++s) {
        const uint64_t combined =
            ((s & 1u) ? kMaskMemory : 0ULL) |
            ((s & 2u) ? kMaskSimulation : 0ULL) |
            ((s & 4u) ? kMaskRendering : 0ULL) |
            ((s & 8u) ? kMaskDiagnostics : 0ULL);
        const uint64_t inter = req & combined;
        const uint64_t cleaned = sanitize_subset(inter);
        if ((cleaned & ~inter) != 0ULL) return false;
        if (cleaned != 0ULL && !valid(cleaned)) return false;
        if (sanitize_subset(cleaned) != cleaned) return false;
        if (valid(inter) && cleaned != inter) return false;
    }
    // Check single-bit removals across every set bit in req.
    for (unsigned b = 0; b < 64u; ++b) {
        const uint64_t bit = 1ULL << b;
        if (!(req & bit)) continue;
        const uint64_t sub = req & ~bit;
        const uint64_t cleaned = sanitize_subset(sub);
        if ((cleaned & ~sub) != 0ULL) return false;
        if (cleaned != 0ULL && !valid(cleaned)) return false;
        if (sanitize_subset(cleaned) != cleaned) return false;
        if (valid(sub) && cleaned != sub) return false;
    }
    return true;
}

constexpr bool verify_sanitize_closure() noexcept {
    const uint64_t common_reqs[] = {
        player,
        memory_only,
        player | mp_resync_guard,
        player | pool | batch | growth | init_rows | migration,
        smart_pace | smart_lock_gate | adaptive_pace | gui_update_skip,
        quick_wait | copy_slots | migration_direct_lookup,
    };
    for (uint64_t req : common_reqs) {
        if (!check_subset_closure_for(req)) return false;
    }
#ifdef V3_PROFILE
    const uint64_t profile_reqs[] = {
        player | mp_resync_guard | mp_join_fast,
        player | wall_profile,
        timing | copy_slots | audit_lookup | observe_calls | country_grain |
            widget_counts | fast_distance | trivial_action | pulse_filter | fast_rate |
            wake | render_budget | short_label | observe_save,
        timing | copy_slots | direct_lookup | observe_calls | audit_distance,
        adaptive_search | copy_slots | migration_direct_lookup | compact_save,
        (player & ~(map_diorama_opt | military_gui_cache)) | opt_probe | smart_lock_gate,
    };
    for (uint64_t req : profile_reqs) {
        if (!check_subset_closure_for(req)) return false;
    }
#endif
    return true;
}

static_assert(verify_sanitize_closure(), "sanitize_subset must keep every valid request closed under plugin subsets");
} // namespace detail
} // namespace v3::feature
