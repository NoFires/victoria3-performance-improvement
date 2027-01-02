#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_performance.h"
#include "../scheduling/features.hpp"
#include "../wait/policy.hpp"

V3MF_PLUGIN_MANIFEST_EX("v3_simulation", "1.0.0", "V3Performance",
                        "Task queues, economy, population, AI and multiplayer",
                        "*", NULL, NULL, V3MF_FLAG_EARLY_INIT, 2u);

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API* api) {
    if (!V3MF_HAS(api, is_early_init_phase) || api->api_version < 2 ||
        !V3MF_HAS(api, register_service)) return V3MF_EARG;
    if (!api->is_early_init_phase()) return V3MF_EPERM;
    const auto* boot = v3perf_boot_get(api);
    if (!boot) return V3MF_ENOTFOUND;

    using namespace v3::feature;
    constexpr uint64_t paths = batch | wait | growth | init_rows | migration | copy_slots |
        quick_wait | modifiers | pricing_grain | market_grain | construction_grain |
        diplomacy_fast | fast_isqrt | astar_fast | pop_qual_fast | migration_direct_lookup |
        state_trades_fast | migration_commit_fast | cnpm_fast | market_delta_fast |
        supply_astar_fast | pop_set_fast | queue_eval_fast | mp_resync_guard | mp_join_fast;
    v3::wait::Policy policy;
    if (boot->requested & (wait | quick_wait)) {
        policy = v3::wait::calibrate();
        if (boot->requested & quick_wait) policy = v3::wait::quick(policy);
    }
    // An independent renderer or allocator opt-out must not change the simulation policy.
    static const V3PerfSimulationV1 service{
        sizeof(service), 1, boot->requested & paths, !boot->profile && boot->requested == player,
        policy.rounds, policy.cap, policy.pause_ns
    };
    return api->register_service(V3PERF_SIMULATION_SERVICE, &service);
}
