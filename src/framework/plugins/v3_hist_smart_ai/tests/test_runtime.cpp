#include "../native/v3_hist_smart_ai.cpp"
#include <cstdio>

static int test_config_reload() {
    char dir[64], path[128];
    std::snprintf(dir, sizeof(dir), "v3ai-config-%lu", GetCurrentProcessId());
    if (!CreateDirectoryA(dir, nullptr)) return 1;
    std::snprintf(g_st.plugin_dir_utf8, sizeof(g_st.plugin_dir_utf8), "%s\\", dir);
    std::snprintf(path, sizeof(path), "%s\\v3_hist_smart_ai.ini", dir);
    auto write_ini = [&](const char *text) {
        FILE *fp = std::fopen(path, "wb");
        if (!fp) return false;
        const bool ok = std::fputs(text, fp) >= 0;
        return std::fclose(fp) == 0 && ok;
    };
    int failed = 0;
    if (!write_ini("[general]\nmode=shadow\n") || !reload_from_disk(true) ||
        v3ai_get_mode() != V3AI_MODE_SHADOW) ++failed;
    v3ai_set_mode(V3AI_MODE_VANILLA);
    const LONG active = g_st.active_slot_idx;
    const auto epoch = g_st.page_tlb.epoch;
    auto rejected = [&] {
        return !reload_from_disk(false) && g_st.active_slot_idx == active &&
               g_st.page_tlb.epoch == epoch && v3ai_get_mode() == V3AI_MODE_VANILLA;
    };
    if (std::remove(path) != 0 || !rejected()) ++failed;
    if (!write_ini("") || !rejected()) ++failed;
    if (!write_ini("[general]\nenable_pm_eval=true\n") || !rejected()) ++failed;
    if (!write_ini("[general]\nmode=shado\n") || !rejected()) ++failed;
    char oversized[kMaxIniBytes + 1];
    std::memset(oversized, ' ', kMaxIniBytes);
    constexpr char mode[] = "[general]\nmode=planner\n";
    std::memcpy(oversized, mode, sizeof(mode) - 1);
    oversized[kMaxIniBytes] = '\0';
    if (!write_ini(oversized) || !rejected()) ++failed;
    if (!write_ini("[general]\nmode=shadow\n")) ++failed;
    cmd_v3ai_reload_on_main(nullptr);
    if (v3ai_get_mode() != V3AI_MODE_SHADOW) ++failed;
    v3ai_set_mode(V3AI_MODE_PLANNER);
    if (!write_ini("[general]\nmode=vanilla\n")) ++failed;
    on_host_config_reload(V3MF_EVENT_CONFIG_RELOAD, nullptr, nullptr);
    if (v3ai_get_mode() != V3AI_MODE_VANILLA) ++failed;
    std::remove(path);
    RemoveDirectoryA(dir);
    std::memset(&g_st, 0, sizeof(g_st));
    if (failed) std::puts("FAIL: reload must preserve settings on error and clear overrides on success");
    return failed;
}

int main() {
    static RuntimeConfigSlot slot;
    int failed = 0;
    failed += test_config_reload();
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
    {
        const ConfigRead current;
        const auto &pinned = current.get();
        v3ai_set_mode(V3AI_MODE_PLANNER);
        if (!config_allows_write(pinned) || config_allows_write(slot)) ++failed;
        v3ai_set_mode(V3AI_MODE_SHADOW);
        if (config_allows_write(pinned)) ++failed;
        v3ai_set_mode(V3AI_MODE_VANILLA);
        if (config_allows_write(pinned)) ++failed;
        v3ai_set_mode(V3AI_MODE_PLANNER);
        constexpr char replacement[] = "[general]\nmode=planner\n";
        if (v3ai_load_ini_text(replacement, sizeof(replacement) - 1) != V3MF_OK ||
            config_allows_write(pinned)) ++failed;
    }
    if (damped_construction_score(INT64_MAX) != 3689348814741910322LL ||
        damped_construction_score(1) != 1 || damped_construction_score(9) != 3) ++failed;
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
