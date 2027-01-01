#include "../native/v3_hist_smart_ai.cpp"
#include <cstdio>

int main() {
    static RuntimeConfigSlot slot;
    int failed = 0;
    constexpr char disabled[] = "[general]\nenable_pm_eval=false\n[pm]\nenable_pm_eval=true\n";
    parse_ini_into_slot(disabled, sizeof(disabled) - 1, slot);
    if (slot.pm_policy.enable_pm_eval) {
        std::puts("FAIL: legacy PM setting overrode explicit general disable");
        ++failed;
    }
    constexpr char legacy[] = "[pm]\nenable_pm_eval=false\n";
    parse_ini_into_slot(legacy, sizeof(legacy) - 1, slot);
    if (slot.pm_policy.enable_pm_eval) ++failed;
    if (!(v3mf_plugin_manifest.flags & V3MF_FLAG_REQUIRE_BUILD) ||
        std::strcmp(v3mf_plugin_manifest.game_builds, "release/1.15.3") != 0) {
        std::puts("FAIL: plugin accepts an untested game version");
        ++failed;
    }
    alignas(8) unsigned char app[0x610]{}, logic[0x128]{};
    const void *app_ptr = app, *logic_ptr = logic, *world = app;
    std::memcpy(app + 0x608, &logic_ptr, sizeof(logic_ptr));
    v3ai::PageValidTlb tlb{};
    v3ai::page_tlb_init(tlb);
    auto stamp = [&](int32_t hour, const void *state) {
        std::memcpy(logic + 8, &hour, sizeof(hour));
        std::memcpy(logic + 0x120, &state, sizeof(state));
        return v3ai::simulation_epoch(tlb, &app_ptr);
    };
    const auto epoch = stamp(169, world);
    if (!epoch || stamp(169, world) != epoch || stamp(335, world) != epoch ||
        stamp(336, world) != epoch + 1 || stamp(170, world) != epoch + 2 ||
        stamp(170, logic) != epoch + 3 || stamp(171, nullptr) != 0) ++failed;

    uint64_t budgets[v3ai::kCountryCacheSlots]{};
    auto allow = [&](uint32_t ep, int32_t len) {
        return v3ai::hot_check_queue_unblock_cooldown(budgets, 3, ep, len, 2);
    };
    if (!allow(epoch, 1) || !allow(epoch, 1) || allow(epoch, 1) ||
        !allow(epoch, 2) || !allow(epoch + 1, 1)) ++failed;

    uint8_t role = 0;
    g_st.rt.mp_role_flag_ptr = &role;
    if (!may_write()) ++failed;
    role = 1;
    if (may_write()) ++failed;
    role = 2;
    if (may_write()) ++failed;
    role = 0;
    g_st.shutting_down = 1;
    if (may_write()) ++failed;
    std::printf("Runtime configuration, simulation clock and role checks: %d failures\n", failed);
    return failed;
}
