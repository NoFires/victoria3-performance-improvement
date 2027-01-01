/*
 * Victoria 3 Historical & Smart AI (v3_hist_smart_ai)
 * V3ModFramework C++20 Native Plugin Entrypoint, 8 Zero-Collision Hooks, SeqLock Cache & C ABI (v0.5.0)
 *
 * SPDX-License-Identifier: MIT
 *
 * Strict Engineering & Safety Guarantees (Iter 5 v0.5.0):
 * 1. Fail-Closed & Zero Raw RVAs: all 22 engine anchors resolved dynamically via `sdk/v3mf_anchor.h`
 *    and pre-verified at load time via `v3mf_safe_mem_read` (0 overlap with all 584 `V3Performance v0.5.5` hooks).
 * 2. Zero Runtime Engine Calls & Clean Process Exit (#60 / #63 / #64):
 *    `on_main_frame` removed; all 4 Jomini DB singleton control blocks and 4 entity pools are statically
 *    RIP-decoded into read-only `.data` slots; `V3MF_EVENT_PROCESS_EXIT` immediately sets `shutting_down`
 *    to bypass all hooks with 0 memory touches during `Transition Game->Empty` / `RtlExitUserProcess`.
 * 3. Multiplayer Isolation & Human Exemption: bypasses 100% when live `mp_role != 0`;
 *    `v3mf_plugin_manifest.flags` strictly omits `V3MF_FLAG_MULTIPLAYER_SAFE`; human countries exempted.
 * 4. Zero Heap Allocation & < 2.5% 120d Overhead: 3-stage `< 5 ns` hot-path pre-filter on building & PM hooks,
 *    zero `new`/`malloc`/`HeapAlloc`/STL heap containers anywhere, 8-slot generational ring (`slots[8]`).
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "v3mf.h"
#include "v3mf_anchor.h"
#include "v3mf_ini.h"
#include "v3mf_safe.h"

#include "v3ai_engine_bridge.hpp"
#include "v3ai_inference.hpp"
#include "v3ai_planner.hpp"
#include "v3ai_pm_bridge.hpp"
#include "v3ai_seh_read.hpp"
#include "v3ai_telemetry.hpp"
#include "v3ai_types.h"

/*
 * Static Plugin Manifest inspected directly from disk PE before LoadLibraryW.
 * Require the supported build and leave multiplayer safety undeclared.
 */
V3MF_PLUGIN_MANIFEST_EX(
    "v3_hist_smart_ai",
    "0.5.0",
    "V3HistSmartAI",
    "Historical & Smart AI Native C++20 Plugin for Victoria 3 1.15.3 (Singleplayer Only)",
    "release/1.15.3",
    nullptr,
    "hook script",
    V3MF_FLAG_REQUIRE_BUILD,
    V3MF_API_VERSION
);

namespace {

constexpr const char *kTag             = "v3_hist_smart_ai";
constexpr const char *kServiceName     = "v3_hist_smart_ai.v1";
constexpr size_t      kMaxPathBuf      = 1024u;
constexpr size_t      kMaxIniBytes     = 65536u;
constexpr size_t      kMaxBinBytes     = 262144u;
constexpr LONG        kConfigSlotCount = 8;
constexpr LONG        kConfigSlotMask  = kConfigSlotCount - 1;

struct V3AiServiceTableV1 {
    uint32_t version;
    int    (*get_mode)(void);
    int    (*set_mode)(int mode);
    double (*eval_candidate)(const V3AiCandidateInput *input, int32_t *out_reason_code);
    void   (*get_telemetry)(V3AiTelemetrySummary *out_summary);
};

struct alignas(64) RuntimeConfigSlot {
    uint64_t                generation;
    int32_t                 configured_mode;
    int32_t                 neural_fallback_mode;
    bool                    exempt_human_player;
    uint32_t                telemetry_sample_stride;
    char                    weights_rel_path[256];
    char                    weights_status_msg[160];
    V3AiPlannerParams       planner;
    v3ai::PmPolicyParams    pm_policy;
    v3ai::CompiledModelSlot model;
};

struct PluginGlobalState {
    const V3MF_API              *api;
    int                          host_load_mode;
    bool                         initialized;
    bool                         script_telemetry_linked;
    uint32_t                     live_hooks_installed;
    volatile LONG                shutting_down; /* Set to 1 on `V3MF_EVENT_PROCESS_EXIT` for instant bypass */

    v3ai::ResolvedEngineBindings rt;
    v3ai::PageValidTlb           page_tlb;
    v3ai::EngineDbCatalog        db_catalog;
    v3ai::PmStaticCatalog        pm_catalog;   /* Global `.bss` ~310 KB static PM/PMG LUT (#96 rule 2) */
    v3ai::EngineSimCache         sim_cache;

    /* Fiscal, queue & PM unblocking/damping counters for live diagnostics */
    volatile LONG64              fiscal_healthy_unblocks;
    volatile LONG64              fiscal_debt_brakes;
    volatile LONG64              building_writes;
    volatile LONG64              gold_reserve_gate_unblocks;
    volatile LONG64              queue_depth_unblocks;
    volatile LONG64              tax_drop_blocks;
    volatile LONG64              cs_spending_mods;
    volatile LONG64              pause_softened;
    v3ai::PmTelemetryCounters    pm_telemetry;

    char                         plugin_dir_utf8[kMaxPathBuf];
    char                         mod_root_utf8[kMaxPathBuf];

    /* Readers pin a generation; the single writer only reuses unpinned inactive slots. */
    volatile LONG                active_slot_idx;
    volatile LONG                slot_readers[kConfigSlotCount];
    volatile LONG64              reload_generation;
    volatile LONG                mode_override;
    volatile LONG                reload_busy;

    RuntimeConfigSlot            slots[kConfigSlotCount];
    v3ai::TelemetryHub           telemetry;

    /* Static scratch buffers used exclusively under `reload_busy` on cold reload path (zero HeapAlloc!) */
    char                         reload_ini_buf[kMaxIniBytes];
    uint8_t                      reload_bin_buf[kMaxBinBytes];
};

/* Global static BSS state (zero dynamic heap allocation anywhere in DLL) */
PluginGlobalState g_st{};

const char *mode_to_name(int mode) noexcept {
    switch (mode) {
        case V3AI_MODE_VANILLA: return "vanilla";
        case V3AI_MODE_SHADOW:  return "shadow";
        case V3AI_MODE_PLANNER: return "planner";
        case V3AI_MODE_NEURAL:  return "neural";
        default:                return "unknown";
    }
}

int parse_mode_name(const char *s, int default_mode) noexcept {
    if (!s || s[0] == '\0') return default_mode;
    while (*s == ' ' || *s == '\t') ++s;
    size_t len = std::strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        --len;
    }
    if (v3mf_ascii_ieq_n(s, len, "vanilla", 7) || v3mf_ascii_ieq_n(s, len, "0", 1) || v3mf_ascii_ieq_n(s, len, "off", 3)) {
        return V3AI_MODE_VANILLA;
    }
    if (v3mf_ascii_ieq_n(s, len, "shadow", 6) || v3mf_ascii_ieq_n(s, len, "1", 1)) {
        return V3AI_MODE_SHADOW;
    }
    if (v3mf_ascii_ieq_n(s, len, "planner", 7) || v3mf_ascii_ieq_n(s, len, "2", 1)) {
        return V3AI_MODE_PLANNER;
    }
    if (v3mf_ascii_ieq_n(s, len, "neural", 6) || v3mf_ascii_ieq_n(s, len, "3", 1) ||
        v3mf_ascii_ieq_n(s, len, "mlp", 3) || v3mf_ascii_ieq_n(s, len, "gbdt", 4)) {
        return V3AI_MODE_NEURAL;
    }
    return default_mode;
}

float ini_get_f32(const char *text, size_t len, const char *sec, const char *key, float def_val, float lo, float hi) noexcept {
    char buf[64];
    if (!v3mf_ini_get_str(text, len, sec, key, buf, sizeof(buf), nullptr) || buf[0] == '\0') {
        return def_val;
    }
    char *end = nullptr;
    const float val = std::strtof(buf, &end);
    if (!end || *end != '\0' || !v3ai::is_finite_f32(val)) {
        return def_val;
    }
    return v3ai_clampf(val, lo, hi);
}

void init_default_slot(RuntimeConfigSlot &slot) noexcept {
    slot.generation              = 0ULL;
    slot.configured_mode         = V3AI_MODE_NEURAL;
    slot.neural_fallback_mode    = V3AI_MODE_PLANNER;
    slot.exempt_human_player     = true;
    slot.telemetry_sample_stride = 64u;
    std::snprintf(slot.weights_rel_path, sizeof(slot.weights_rel_path), "%s", "weights/v3ai_model.bin");
    std::snprintf(slot.weights_status_msg, sizeof(slot.weights_status_msg), "%s", "not_loaded (using fallback)");
    slot.planner   = v3ai::default_planner_params();
    slot.pm_policy = v3ai::default_pm_policy_params();
    v3ai::clear_model_slot(slot.model);
}

void ensure_initialized() noexcept {
    if (g_st.initialized) return;
    v3ai::page_tlb_init(g_st.page_tlb);
    v3ai::clear_db_catalog(g_st.db_catalog);
    v3ai::clear_pm_catalog(g_st.pm_catalog);
    v3ai::clear_sim_cache(g_st.sim_cache);
    for (LONG i = 0; i < kConfigSlotCount; ++i) {
        init_default_slot(g_st.slots[i]);
    }
    v3ai::telemetry_init(g_st.telemetry);
    g_st.mode_override = -1;
    g_st.initialized   = true;
}

class ConfigRead {
    LONG idx;
public:
    ConfigRead() noexcept {
        /* Pin first, then recheck publication before touching the data. A stale
         * reader racing a writer's zero-count check must retry or see its new publication. */
        for (;;) {
            idx = __atomic_load_n(&g_st.active_slot_idx, __ATOMIC_SEQ_CST);
            __atomic_add_fetch(&g_st.slot_readers[idx], 1, __ATOMIC_SEQ_CST);
            if (__atomic_load_n(&g_st.active_slot_idx, __ATOMIC_SEQ_CST) == idx) return;
            __atomic_sub_fetch(&g_st.slot_readers[idx], 1, __ATOMIC_SEQ_CST);
        }
    }
    ~ConfigRead() { __atomic_sub_fetch(&g_st.slot_readers[idx], 1, __ATOMIC_SEQ_CST); }
    ConfigRead(const ConfigRead &) = delete;
    ConfigRead &operator=(const ConfigRead &) = delete;
    const RuntimeConfigSlot &get() const noexcept { return g_st.slots[idx]; }
};

bool begin_reload(LONG &cur_idx, LONG &next_idx) noexcept {
    if (InterlockedCompareExchange(&g_st.reload_busy, 1, 0) != 0) return false;
    cur_idx = __atomic_load_n(&g_st.active_slot_idx, __ATOMIC_SEQ_CST);
    for (LONG offset = 1; offset < kConfigSlotCount; ++offset) {
        next_idx = (cur_idx + offset) & kConfigSlotMask;
        if (__atomic_load_n(&g_st.slot_readers[next_idx], __ATOMIC_SEQ_CST) == 0) return true;
    }
    InterlockedExchange(&g_st.reload_busy, 0);
    return false;
}

void compute_parent_dir(const char *dir_utf8, char *out_buf, size_t out_cap) noexcept {
    if (!out_buf || out_cap == 0) return;
    out_buf[0] = '\0';
    if (!dir_utf8 || dir_utf8[0] == '\0') return;

    size_t len = std::strlen(dir_utf8);
    if (len >= out_cap) len = out_cap - 1;
    std::memcpy(out_buf, dir_utf8, len);
    out_buf[len] = '\0';

    while (len > 0 && (out_buf[len - 1] == '\\' || out_buf[len - 1] == '/')) {
        out_buf[--len] = '\0';
    }
    while (len > 0 && out_buf[len - 1] != '\\' && out_buf[len - 1] != '/') {
        --len;
    }
    out_buf[len] = '\0';
}

/* Discover the DLL's own directory via `KERNEL32` so relative `weights/v3ai_model.bin` lookup works everywhere */
void resolve_self_module_dirs(char *out_dll_dir, size_t dll_cap, char *out_parent_dir, size_t parent_cap) noexcept {
    if (out_dll_dir && dll_cap > 0) out_dll_dir[0] = '\0';
    if (out_parent_dir && parent_cap > 0) out_parent_dir[0] = '\0';
    if (!out_dll_dir || dll_cap == 0) return;

    HMODULE self_mod = nullptr;
    const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    if (!GetModuleHandleExW(flags, reinterpret_cast<LPCWSTR>(&resolve_self_module_dirs), &self_mod) || !self_mod) {
        return;
    }
    wchar_t wmod[kMaxPathBuf];
    const DWORD wlen = GetModuleFileNameW(self_mod, wmod, static_cast<DWORD>(kMaxPathBuf));
    if (wlen == 0u || wlen >= kMaxPathBuf) return;

    char full_utf8[kMaxPathBuf];
    const int ulen = WideCharToMultiByte(CP_UTF8, 0, wmod, -1, full_utf8, static_cast<int>(sizeof(full_utf8)), nullptr, nullptr);
    if (ulen <= 0) return;

    compute_parent_dir(full_utf8, out_dll_dir, dll_cap);
    if (out_parent_dir && parent_cap > 0) {
        compute_parent_dir(out_dll_dir, out_parent_dir, parent_cap);
    }
}

bool utf8_to_wide_bounded(const char *utf8, wchar_t *wbuf, size_t wcap) noexcept {
    if (!utf8 || utf8[0] == '\0' || !wbuf || wcap == 0) return false;
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, static_cast<int>(wcap));
    return n > 0;
}

bool file_exists_utf8(const char *utf8_path) noexcept {
    wchar_t wpath[kMaxPathBuf];
    if (!utf8_to_wide_bounded(utf8_path, wpath, kMaxPathBuf)) return false;
    const DWORD attr = GetFileAttributesW(wpath);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

int read_file_bounded_utf8(const char *utf8_path, void *dst, size_t max_bytes, size_t *out_bytes) noexcept {
    if (out_bytes) *out_bytes = 0;
    if (!utf8_path || !dst || max_bytes == 0) return V3MF_EARG;

    wchar_t wpath[kMaxPathBuf];
    if (!utf8_to_wide_bounded(utf8_path, wpath, kMaxPathBuf)) return V3MF_EARG;

    HANDLE hf = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        return V3MF_ENOTFOUND;
    }

    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < 0 || static_cast<uint64_t>(fsz.QuadPart) > max_bytes) {
        CloseHandle(hf);
        return V3MF_EQUOTA;
    }

    const DWORD want = static_cast<DWORD>(fsz.QuadPart);
    DWORD got = 0;
    const BOOL ok = (want == 0u) ? TRUE : ReadFile(hf, dst, want, &got, nullptr);
    CloseHandle(hf);
    if (!ok || got != want) {
        return V3MF_EFAIL;
    }
    if (out_bytes) *out_bytes = static_cast<size_t>(got);
    return V3MF_OK;
}

bool parse_ini_into_slot(const char *text, size_t len, RuntimeConfigSlot &slot, bool require_mode = false) noexcept {
    init_default_slot(slot);
    if (!text || len == 0) return !require_mode;

    char mode_str[64];
    v3mf_ini_get_str(text, len, "general", "mode", mode_str, sizeof(mode_str), nullptr);
    slot.configured_mode = parse_mode_name(mode_str, require_mode ? -1 : V3AI_MODE_NEURAL);
    if (slot.configured_mode < 0) return false;

    char fb_str[64];
    v3mf_ini_get_str(text, len, "general", "neural_fallback", fb_str, sizeof(fb_str), "planner");
    const int fb = parse_mode_name(fb_str, V3AI_MODE_PLANNER);
    slot.neural_fallback_mode = (fb == V3AI_MODE_VANILLA) ? V3AI_MODE_VANILLA : V3AI_MODE_PLANNER;

    slot.exempt_human_player = (v3mf_ini_get_bool(text, len, "general", "exempt_human_player", 1) != 0);

    const long long stride = v3mf_ini_get_int(text, len, "general", "telemetry_sample_stride", 64LL);
    slot.telemetry_sample_stride = (stride >= 1LL && stride <= 65536LL) ? static_cast<uint32_t>(stride) : 64u;

    char rel_buf[256];
    rel_buf[0] = '\0';
    if (!v3mf_ini_get_str(text, len, "general", "weights_path", rel_buf, sizeof(rel_buf), nullptr) || rel_buf[0] == '\0') {
        v3mf_ini_get_str(text, len, "general", "weights_rel_path", rel_buf, sizeof(rel_buf), "weights/v3ai_model.bin");
    }
    if (v3mf_path_is_safe_rel(rel_buf)) {
        std::snprintf(slot.weights_rel_path, sizeof(slot.weights_rel_path), "%s", rel_buf);
    }

    V3AiPlannerParams &p = slot.planner;
    p.roi_weight                     = ini_get_f32(text, len, "planner", "roi_weight", p.roi_weight, 0.0f, 10.0f);
    p.output_price_signal_weight     = ini_get_f32(text, len, "planner", "output_price_signal_weight", p.output_price_signal_weight, 0.0f, 10.0f);
    p.bottleneck_relief_weight       = ini_get_f32(text, len, "planner", "bottleneck_relief_weight", p.bottleneck_relief_weight, 0.0f, 10.0f);
    p.input_starvation_penalty       = ini_get_f32(text, len, "planner", "input_starvation_penalty", p.input_starvation_penalty, 0.0f, 10.0f);
    p.qualification_shortage_penalty = ini_get_f32(text, len, "planner", "qualification_shortage_penalty", p.qualification_shortage_penalty, 0.0f, 10.0f);
    p.existing_empty_factory_penalty = ini_get_f32(text, len, "planner", "existing_empty_factory_penalty", p.existing_empty_factory_penalty, 0.0f, 10.0f);
    p.low_labor_pool_penalty         = ini_get_f32(text, len, "planner", "low_labor_pool_penalty", p.low_labor_pool_penalty, 0.0f, 10.0f);
    p.infra_deficit_railway_boost    = ini_get_f32(text, len, "planner", "infra_deficit_railway_boost", p.infra_deficit_railway_boost, 0.0f, 10.0f);
    p.infra_deficit_port_boost       = ini_get_f32(text, len, "planner", "infra_deficit_port_boost", p.infra_deficit_port_boost, 0.0f, 10.0f);
    p.infra_deficit_factory_penalty  = ini_get_f32(text, len, "planner", "infra_deficit_factory_penalty", p.infra_deficit_factory_penalty, 0.0f, 10.0f);
    p.admin_tax_waste_boost          = ini_get_f32(text, len, "planner", "admin_tax_waste_boost", p.admin_tax_waste_boost, 0.0f, 10.0f);
    p.debt_safety_threshold          = ini_get_f32(text, len, "planner", "debt_safety_threshold", p.debt_safety_threshold, 0.05f, 1.20f);
    p.debt_crisis_penalty            = ini_get_f32(text, len, "planner", "debt_crisis_penalty", p.debt_crisis_penalty, 0.0f, 10.0f);
    p.interest_burden_penalty        = ini_get_f32(text, len, "planner", "interest_burden_penalty", p.interest_burden_penalty, 0.0f, 10.0f);
    p.surplus_construction_boost     = ini_get_f32(text, len, "planner", "surplus_construction_boost", p.surplus_construction_boost, 0.0f, 5.0f);
    p.min_score_multiplier           = ini_get_f32(text, len, "planner", "min_score_multiplier", p.min_score_multiplier, 0.01f, 1.0f);
    p.max_score_multiplier           = ini_get_f32(text, len, "planner", "max_score_multiplier", p.max_score_multiplier, 1.0f, 20.0f);

    p.traditionalism_advanced_damp   = ini_get_f32(text, len, "history", "traditionalism_advanced_damp", p.traditionalism_advanced_damp, 0.05f, 1.5f);
    p.serfdom_urban_industry_damp    = ini_get_f32(text, len, "history", "serfdom_urban_industry_damp", p.serfdom_urban_industry_damp, 0.05f, 1.5f);
    p.low_literacy_threshold         = ini_get_f32(text, len, "history", "low_literacy_threshold", p.low_literacy_threshold, 0.05f, 0.90f);
    p.low_literacy_advanced_damp     = ini_get_f32(text, len, "history", "low_literacy_advanced_damp", p.low_literacy_advanced_damp, 0.05f, 1.5f);
    p.laissez_faire_industry_boost   = ini_get_f32(text, len, "history", "laissez_faire_industry_boost", p.laissez_faire_industry_boost, 0.5f, 3.0f);
    p.interventionism_heavy_boost    = ini_get_f32(text, len, "history", "interventionism_heavy_boost", p.interventionism_heavy_boost, 0.5f, 3.0f);
    p.landowner_agrarian_bias        = ini_get_f32(text, len, "history", "landowner_agrarian_bias", p.landowner_agrarian_bias, 0.5f, 3.0f);
    p.landowner_heavy_industry_damp  = ini_get_f32(text, len, "history", "landowner_heavy_industry_damp", p.landowner_heavy_industry_damp, 0.1f, 1.5f);
    p.industrialist_chain_boost      = ini_get_f32(text, len, "history", "industrialist_chain_boost", p.industrialist_chain_boost, 0.5f, 3.0f);
    p.intelligentsia_admin_uni_boost = ini_get_f32(text, len, "history", "intelligentsia_admin_uni_boost", p.intelligentsia_admin_uni_boost, 0.5f, 3.0f);
    p.local_resource_endowment_boost = ini_get_f32(text, len, "history", "local_resource_endowment_boost", p.local_resource_endowment_boost, 0.5f, 3.0f);

    v3ai::PmPolicyParams &pm = slot.pm_policy;
    const int legacy_pm = v3mf_ini_get_bool(text, len, "pm", "enable_pm_eval", 1);
    pm.enable_pm_eval               = (v3mf_ini_get_bool(text, len, "general", "enable_pm_eval", legacy_pm) != 0);
    pm.zero_supply_mult             = ini_get_f32(text, len, "pm", "zero_supply_mult", pm.zero_supply_mult, 0.01f, 1.0f);
    pm.severe_shortage_thresh       = ini_get_f32(text, len, "pm", "severe_shortage_thresh", pm.severe_shortage_thresh, 0.10f, 0.75f);
    pm.severe_shortage_mult         = ini_get_f32(text, len, "pm", "severe_shortage_mult", pm.severe_shortage_mult, 0.02f, 1.0f);
    pm.tight_input_thresh           = ini_get_f32(text, len, "pm", "tight_input_thresh", pm.tight_input_thresh, 0.05f, 0.70f);
    pm.tight_input_base_mult        = ini_get_f32(text, len, "pm", "tight_input_base_mult", pm.tight_input_base_mult, 0.05f, 1.0f);
    pm.active_starved_damping       = ini_get_f32(text, len, "pm", "active_starved_damping", pm.active_starved_damping, 0.10f, 1.0f);
    pm.active_starved_price_rel     = ini_get_f32(text, len, "pm", "active_starved_price_rel", pm.active_starved_price_rel, 0.25f, 0.75f);
    pm.min_eng_cov_ratio            = ini_get_f32(text, len, "pm", "min_eng_cov_ratio", pm.min_eng_cov_ratio, 0.05f, 2.0f);
    pm.min_skilled_cov_ratio        = ini_get_f32(text, len, "pm", "min_skilled_cov_ratio", pm.min_skilled_cov_ratio, 0.05f, 2.0f);
    pm.low_literacy_thresh          = ini_get_f32(text, len, "pm", "low_literacy_thresh", pm.low_literacy_thresh, 0.05f, 0.80f);
    pm.abundant_labor_ratio         = ini_get_f32(text, len, "pm", "abundant_labor_ratio", pm.abundant_labor_ratio, 0.02f, 0.80f);
    pm.scarce_labor_ratio           = ini_get_f32(text, len, "pm", "scarce_labor_ratio", pm.scarce_labor_ratio, 0.005f, 0.30f);
    pm.labor_saving_surplus_damping = ini_get_f32(text, len, "pm", "labor_saving_surplus_damping", pm.labor_saving_surplus_damping, 0.05f, 1.0f);
    pm.labor_saving_scarce_boost    = ini_get_f32(text, len, "pm", "labor_saving_scarce_boost", pm.labor_saving_scarce_boost, 1.0f, 2.0f);
    pm.scarce_output_relief_thresh  = ini_get_f32(text, len, "pm", "scarce_output_relief_thresh", pm.scarce_output_relief_thresh, 0.10f, 0.75f);
    pm.scarce_output_relief_boost   = ini_get_f32(text, len, "pm", "scarce_output_relief_boost", pm.scarce_output_relief_boost, 1.0f, 1.80f);
    return true;
}

int get_requested_mode(const RuntimeConfigSlot &slot) noexcept {
    const LONG ov = __atomic_load_n(&g_st.mode_override, __ATOMIC_RELAXED);
    if (ov >= V3AI_MODE_VANILLA && ov <= V3AI_MODE_NEURAL) {
        return static_cast<int>(ov);
    }
    return slot.configured_mode;
}

int get_effective_mode(const RuntimeConfigSlot &slot) noexcept {
    const int req = get_requested_mode(slot);
    if (req == V3AI_MODE_NEURAL && !slot.model.valid) {
        return slot.neural_fallback_mode;
    }
    return req;
}

/*
 * Fault-Proof Multiplayer 3-State Enum Reader (`0` = SP, `1` = Client, `2` = Host):
 * - In live game modes (`host_load_mode == 1..3`), `rt.mp_role_flag_ptr` resides in the permanent
 *   main-module `.data` PE section (pre-verified at load time via `v3mf_safe_mem_read`), so a relaxed
 *   atomic load takes < 2 ns with zero kernel transitions and zero possibility of unmapping!
 * - In `V3MF_MODE_OFFLINE_TESTKIT` mode, `fast_safe_read_pod(..., allow_cache=true)` checks `PageValidTlb`
 *   (< 3 ns when mapped; 100% crash-proof `v3mf_safe_mem_read` fallback after testkit `VirtualFree`!).
 */
inline uint8_t read_live_mp_role_safe() noexcept {
    const uint8_t *ptr = g_st.rt.mp_role_flag_ptr;
    if (!ptr) {
        return 0u; /* Standalone ctypes simulation without mapped engine image */
    }
    if (g_st.host_load_mode != V3MF_MODE_OFFLINE_TESTKIT && g_st.host_load_mode != 0) {
        return __atomic_load_n(ptr, __ATOMIC_RELAXED);
    }
    uint8_t role_byte = 1u;
    if (!v3ai::fast_safe_read_pod(g_st.page_tlb, ptr, &role_byte, true)) {
        InterlockedIncrement64(&g_st.telemetry.fail_closed_fallbacks);
        return 1u;
    }
    return role_byte;
}

bool reload_from_disk(bool initial_load) noexcept {
    ensure_initialized();
    LONG cur_idx, next_idx;
    if (!begin_reload(cur_idx, next_idx)) return false;

    RuntimeConfigSlot &next_slot = g_st.slots[next_idx];

    // Keep using the startup location if a playset config disappears during an edit.
    char path[kMaxPathBuf];
    if (initial_load && g_st.mod_root_utf8[0]) {
        std::snprintf(path, sizeof(path), "%sv3_hist_smart_ai.ini", g_st.mod_root_utf8);
        if (!file_exists_utf8(path)) g_st.mod_root_utf8[0] = '\0';
    }
    const char *root = g_st.mod_root_utf8[0] ? g_st.mod_root_utf8 : g_st.plugin_dir_utf8;
    size_t ini_len = 0;
    const int ini_size = std::snprintf(path, sizeof(path), "%sv3_hist_smart_ai.ini", root);
    const bool loaded_ini = *root && ini_size > 0 && static_cast<size_t>(ini_size) < sizeof(path) &&
        read_file_bounded_utf8(path, g_st.reload_ini_buf, kMaxIniBytes - 1u, &ini_len) == V3MF_OK;
    if (!parse_ini_into_slot(g_st.reload_ini_buf, ini_len, next_slot, !initial_load)) {
        InterlockedExchange(&g_st.reload_busy, 0);
        if (g_st.api && V3MF_HAS(g_st.api, log)) {
            g_st.api->log(V3MF_LOG_WARN, kTag,
                          "reload rejected: unreadable INI or missing/invalid [general] mode, keeping current settings");
        }
        return false;
    }

    size_t bin_len = 0;
    const int bin_size = std::snprintf(path, sizeof(path), "%s%s", root, next_slot.weights_rel_path);
    if (*root && bin_size > 0 && static_cast<size_t>(bin_size) < sizeof(path) &&
        v3mf_path_is_safe_rel(next_slot.weights_rel_path) &&
        read_file_bounded_utf8(path, g_st.reload_bin_buf, kMaxBinBytes, &bin_len) == V3MF_OK) {
        char err_msg[128] = {0};
        if (v3ai::load_model_from_bytes(g_st.reload_bin_buf, bin_len, next_slot.model, err_msg, sizeof(err_msg)) == V3MF_OK) {
            std::snprintf(next_slot.weights_status_msg, sizeof(next_slot.weights_status_msg),
                          "OK (type=%u dim=%u crc=0x%08x)",
                          next_slot.model.model_type, next_slot.model.feature_dim, next_slot.model.payload_crc32);
        } else {
            std::snprintf(next_slot.weights_status_msg, sizeof(next_slot.weights_status_msg),
                          "REJECTED (%s) -> fallback=%s", err_msg, mode_to_name(next_slot.neural_fallback_mode));
            if (g_st.api && V3MF_HAS(g_st.api, log)) {
                g_st.api->log(V3MF_LOG_WARN, kTag, "weights CRC/validation failed: %s; auto-falling back to %s",
                              err_msg, mode_to_name(next_slot.neural_fallback_mode));
            }
        }
    } else {
        std::snprintf(next_slot.weights_status_msg, sizeof(next_slot.weights_status_msg),
                      "optional file absent (%s) -> fallback=%s",
                      next_slot.weights_rel_path, mode_to_name(next_slot.neural_fallback_mode));
    }

    next_slot.generation = static_cast<uint64_t>(InterlockedIncrement64(&g_st.reload_generation));
    (void)v3ai::page_tlb_advance_epoch(g_st.page_tlb);
    __atomic_store_n(&g_st.active_slot_idx, next_idx, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_st.mode_override, -1, __ATOMIC_RELEASE);
    const ConfigRead log_view; /* Keep next_slot live across the host callback. */
    InterlockedExchange(&g_st.reload_busy, 0);

    if (g_st.api && V3MF_HAS(g_st.api, log)) {
        g_st.api->log(V3MF_LOG_INFO, kTag, "config loaded [slot=%ld gen=%llu] (ini=%s, req_mode=%s, eff_mode=%s, weights=%s)",
                      static_cast<long>(next_idx),
                      static_cast<unsigned long long>(next_slot.generation),
                      loaded_ini ? "disk" : "defaults",
                      mode_to_name(get_requested_mode(next_slot)),
                      mode_to_name(get_effective_mode(next_slot)),
                      next_slot.weights_status_msg);
    }
    return true;
}

/* ---- Core Hot-Path Decision Kernel (zero-syscall, shared by live 0x166afe0 hook & exported C ABI) ---- */
double evaluate_candidate_core(const V3AiCandidateInput *in_ptr, uint8_t live_mp, int32_t *out_reason,
                               const RuntimeConfigSlot &cfg) noexcept {
    if (!in_ptr) {
        InterlockedIncrement64(&g_st.telemetry.fail_closed_fallbacks);
        if (out_reason) *out_reason = V3AI_REASON_FAIL_CLOSED;
        return 0.0;
    }

    const V3AiCandidateInput &in = *in_ptr;
    const double base_score = std::isfinite(in.vanilla_score) ? in.vanilla_score : 0.0;
    if (!std::isfinite(in.vanilla_score)) {
        InterlockedIncrement64(&g_st.telemetry.fail_closed_fallbacks);
        if (out_reason) *out_reason = V3AI_REASON_FAIL_CLOSED;
        return 0.0;
    }

    if (live_mp != 0u || in.mp_role != 0u) {
        InterlockedIncrement64(&g_st.telemetry.mp_bypass_calls);
        if (out_reason) *out_reason = V3AI_REASON_MP_BYPASS;
        return base_score;
    }

    if (cfg.exempt_human_player && in.is_human_player != 0u) {
        InterlockedIncrement64(&g_st.telemetry.human_exempt_calls);
        if (out_reason) *out_reason = V3AI_REASON_HUMAN_EXEMPT;
        return base_score;
    }

    const int eff_mode = get_effective_mode(cfg);
    if (eff_mode == V3AI_MODE_VANILLA) {
        InterlockedIncrement64(&g_st.telemetry.total_calls);
        if (out_reason) *out_reason = V3AI_REASON_VANILLA_PASSTHROUGH;
        return base_score;
    }

    const uint32_t stride = (cfg.telemetry_sample_stride == 0u) ? 1u : cfg.telemetry_sample_stride;
    const uint64_t approx_next = static_cast<uint64_t>(__atomic_load_n(&g_st.telemetry.total_calls, __ATOMIC_RELAXED)) + 1ULL;
    const bool measure_qpc = (stride == 1u) || ((approx_next % stride) == 0ULL);
    const uint64_t t0 = measure_qpc ? v3ai::telemetry_qpc_now() : 0ULL;

    float final_mult = 1.0f;
    V3AiReasonCode reason = V3AI_REASON_PLANNER_BALANCED;

    if (eff_mode == V3AI_MODE_NEURAL && cfg.model.valid) {
        alignas(16) float feats[v3ai::kMaxFeaturesPadded] = {0.0f};
        (void)v3ai_extract_features_inline(&in, feats, v3ai::kMaxFeaturesPadded);
        const float model_out = v3ai::infer_model_sse2(cfg.model, feats);

        if (cfg.model.model_type == V3AI_MODEL_MLP_RESIDUAL ||
            cfg.model.model_type == V3AI_MODEL_GBDT_RESIDUAL) {
            const v3ai::PlannerEvalResult pr = v3ai::evaluate_planner_multiplier(in, cfg.planner);
            final_mult = v3ai_clampf(
                pr.multiplier + cfg.model.residual_alpha * model_out,
                cfg.planner.min_score_multiplier,
                cfg.planner.max_score_multiplier
            );
        } else {
            final_mult = v3ai_clampf(
                model_out,
                cfg.planner.min_score_multiplier,
                cfg.planner.max_score_multiplier
            );
        }
        const bool is_gbdt = (cfg.model.model_type == V3AI_MODEL_GBDT ||
                              cfg.model.model_type == V3AI_MODEL_GBDT_RESIDUAL);
        reason = is_gbdt ? V3AI_REASON_NEURAL_GBDT : V3AI_REASON_NEURAL_MLP;
        InterlockedIncrement64(&g_st.telemetry.neural_inferences);
    } else {
        const v3ai::PlannerEvalResult pr = v3ai::evaluate_planner_multiplier(in, cfg.planner);
        final_mult = pr.multiplier;
        reason     = pr.primary_reason;
        if (eff_mode == V3AI_MODE_PLANNER) {
            InterlockedIncrement64(&g_st.telemetry.planner_interventions);
        }
    }

    double evaluated_score = base_score;
    if (base_score > 0.0) {
        evaluated_score = base_score * static_cast<double>(final_mult);
    } else if (base_score < 0.0 && final_mult > 0.01f) {
        evaluated_score = base_score / static_cast<double>(final_mult);
    }

    const uint64_t elapsed_ticks = measure_qpc ? ((v3ai::telemetry_qpc_now() - t0) * stride) : 0ULL;

    if (eff_mode == V3AI_MODE_SHADOW) {
        InterlockedIncrement64(&g_st.telemetry.shadow_evals);
        v3ai::telemetry_record_decision(
            g_st.telemetry, in, evaluated_score, final_mult,
            static_cast<uint8_t>(V3AI_MODE_SHADOW), reason, elapsed_ticks, stride
        );
        if (out_reason) *out_reason = V3AI_REASON_SHADOW_OBSERVED;
        return base_score;
    }

    v3ai::telemetry_record_decision(
        g_st.telemetry, in, evaluated_score, final_mult,
        static_cast<uint8_t>(eff_mode), reason, elapsed_ticks, stride
    );
    if (out_reason) *out_reason = static_cast<int32_t>(reason);
    return evaluated_score;
}

/* ============================================================================
 * Live engine callbacks
 * HOT-PATH IRON LAWS (#43 / #45):
 *  - Resolve the game clock and ownership through checked snapshot reads.
 *  - Only first-level fixed-offset reads of objects the engine passed as arguments; all second-level data
 *    comes from POD `.bss` snapshots; stored engine pointers are compared by value, never dereferenced.
 *  - Only output parameters / return values are modified (`cand + 0x38` score slot, SRET buffer, `ret`).
 * ============================================================================ */

/* Live-game MP role (`.data` byte of the main module, permanently mapped): relaxed atomic load, < 2 ns */
inline uint8_t read_live_mp_role_hot() noexcept {
    const uint8_t *ptr = g_st.rt.mp_role_flag_ptr;
    if (!ptr) return 1u; /* Unbound -> treat as MP -> 100% bypass (Fail-Closed) */
    return __atomic_load_n(ptr, __ATOMIC_RELAXED);
}

inline bool hot_is_shutting_down() noexcept {
    return __atomic_load_n(&g_st.shutting_down, __ATOMIC_RELAXED) != 0;
}

inline bool hot_mode_is_intervening(int eff_mode) noexcept {
    return eff_mode == V3AI_MODE_PLANNER || eff_mode == V3AI_MODE_NEURAL;
}

inline bool may_write() noexcept {
    return !hot_is_shutting_down() && read_live_mp_role_hot() == 0u;
}

inline bool config_allows_write(const RuntimeConfigSlot &cfg) noexcept {
    // ConfigRead keeps this slot pinned until the callback returns.
    return &cfg == &g_st.slots[__atomic_load_n(&g_st.active_slot_idx, __ATOMIC_SEQ_CST)] &&
           hot_mode_is_intervening(get_effective_mode(cfg)) &&
           !__atomic_load_n(&g_st.reload_busy, __ATOMIC_ACQUIRE);
}

inline bool may_commit(const RuntimeConfigSlot &cfg, uint32_t cid) noexcept {
    return may_write() && v3ai::live_country_allowed(g_st.rt, cid, cfg.exempt_human_player) &&
           config_allows_write(cfg) && may_write();
}

/*
 * [Hook 1] `ai.econ.eval_building_cand` (post):
 * Multi-threaded building candidate scorer (covers both `mode==0` gov & `mode==1` private pool).
 */
void on_eval_building_cand_post(V3MF_HookCall *call) {
    if (!call || hot_is_shutting_down()) return;
    if (read_live_mp_role_hot() != 0u) {
        InterlockedIncrement64(&g_st.telemetry.mp_bypass_calls);
        return;
    }

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    const int eff_mode = get_effective_mode(cfg);
    if (eff_mode == V3AI_MODE_VANILLA) {
        return;
    }
    const bool intervening = hot_mode_is_intervening(eff_mode);

    void *cand_ptr     = reinterpret_cast<void *>(call->args[0]);
    bool arg_invalid   = false;
    bool human_skipped = false;
    int64_t raw_score  = 0LL;
    uint32_t cid = v3ai::kInvalidHandle;
    V3AiCandidateInput in{};
    if (!v3ai::extract_live_building_candidate_fast(
            g_st.rt, g_st.page_tlb, g_st.db_catalog, g_st.sim_cache,
            cand_ptr, cfg.exempt_human_player, true,
            &arg_invalid, &human_skipped, &raw_score, in, &cid)) {
        if (arg_invalid) {
            InterlockedIncrement64(&g_st.telemetry.fail_closed_fallbacks);
        } else if (human_skipped) {
            InterlockedIncrement64(&g_st.telemetry.human_exempt_calls);
        }
        return;
    }

    int32_t reason = 0;
    const double new_score_f64 = evaluate_candidate_core(&in, read_live_mp_role_hot(), &reason, cfg);
    if (!intervening || reason <= V3AI_REASON_SHADOW_OBSERVED || !std::isfinite(new_score_f64) ||
        new_score_f64 == in.vanilla_score) {
        return;
    }

    const double scaled_f64 = new_score_f64 * static_cast<double>(v3ai::kFixedScale);
    constexpr double kMaxSafeFixed = 4.0e15;
    int64_t new_fixed = 1LL;
    if (scaled_f64 >= kMaxSafeFixed) {
        new_fixed = static_cast<int64_t>(kMaxSafeFixed);
    } else if (scaled_f64 > 1.0) {
        new_fixed = static_cast<int64_t>(scaled_f64);
    }
    uint32_t current_id;
    if (new_fixed != raw_score && get_effective_mode(cfg) == eff_mode &&
        v3ai::hot_arg_read_pod(cand_ptr, 0x0Cu, &current_id) && current_id == cid &&
        may_commit(cfg, cid) && v3ai::hot_out_param_write_pod<int64_t>(cand_ptr, 0x38u, new_fixed)) {
        InterlockedIncrement64(&g_st.building_writes);
    }
}

/*
 * [Hook 2] `ai.budget.is_budget_healthy` (post):
 * - Isolates `CAIAction_GovQueueProductionBuilding` via `call->return_address` against `.pdata` bounds (#87):
 *   non-production spending checks (`CAISpendingItem` 4x calls) NEVER consume `budget_unblock_cooldown` tickets
 *   and NEVER override `0 -> 1` (they only apply high-debt safety brakes).
 * - For `gov_queue_prod_action`, restores all 16 weekly income channels (reimbursement + consumption/tariff/minting)
 *   with live `gov_queue_len` cooldown tracking (`max_attempts = 4u`) and serial tick-1 `cptr_keys` registration.
 */
void on_is_budget_healthy_post(V3MF_HookCall *call) {
    if (!call || hot_is_shutting_down()) return;
    if (call->args[3] != 0ULL || (static_cast<uint8_t>(call->args[1]) != 0u)) return; /* UI tooltip / custom income */
    if (read_live_mp_role_hot() != 0u) return;

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    if (!hot_mode_is_intervening(get_effective_mode(cfg))) return;

    const uintptr_t budget_val = static_cast<uintptr_t>(call->args[0]);
    if (budget_val < 0x1310u + v3ai::kMinUserAddr) return;
    const uintptr_t country_val = budget_val - 0x1310u;

    const bool from_gov_prod_queue = v3ai::is_caller_gov_queue_prod_action(g_st.rt, call->return_address);
    const uint64_t old_ret = call->ret;
    /* Non-production callers returning false need zero work and must never steal cooldown tickets (#87) */
    if (!from_gov_prod_queue && (old_ret & 0xFFULL) == 0ULL) return;

    const uint32_t epoch = v3ai::simulation_epoch(g_st.page_tlb, g_st.rt.global_app_slot);
    if (!epoch) return;
    uint32_t cid = v3ai::kInvalidHandle;
    v3ai::CountryCachePayload cc{};
    if (!v3ai::hot_resolve_serial_country_snapshot(
            g_st.rt, g_st.page_tlb, g_st.db_catalog, g_st.sim_cache,
            epoch, country_val, from_gov_prod_queue, &cid, cc)) {
        return;
    }
    if (cfg.exempt_human_player && cc.is_human != 0u) return;

    v3ai::BudgetSnapshot snap{};
    if (!v3ai::hot_read_budget_from_arg(reinterpret_cast<const void *>(budget_val), cc, snap)) return;

    if (!from_gov_prod_queue) {
        /* Non-production caller with vanilla_ret == true: apply high-debt safety brake only */
        if (snap.in_default != 0u ||
            (snap.debt_ratio_100k > 72000LL && snap.int_burden_100k > 24000LL) ||
            snap.debt_ratio_100k > 80000LL) {
            if (!may_commit(cfg, cid)) return;
            call->ret = (old_ret & ~0xFFULL);
            InterlockedIncrement64(&g_st.fiscal_debt_brakes);
        }
        return;
    }

    uint64_t new_ret = v3ai::eval_healthy_budget_override(old_ret, snap);
    if (new_ret != 0ULL && (old_ret & 0xFFULL) == 0ULL) {
        if (!v3ai::hot_check_queue_unblock_cooldown(
                g_st.sim_cache.budget_unblock_cooldown, cid, epoch, snap.gov_queue_len, 4u)) {
            new_ret = 0ULL;
        }
    }
    if (new_ret != (old_ret & 0xFFULL) && may_commit(cfg, cid)) {
        call->ret = (old_ret & ~0xFFULL) | (new_ret & 0xFFULL);
        if (new_ret != 0ULL) {
            InterlockedIncrement64(&g_st.fiscal_healthy_unblocks);
        } else {
            InterlockedIncrement64(&g_st.fiscal_debt_brakes);
        }
    }
}

/*
 * [Hook 3] `ai.econ.can_queue_prod_building` (post):
 * Adaptive continuation depth (up to 3 gov items for low-debt >=106% surplus powers, 4 private items)
 * with serial tick-1 `cptr_keys` registration and 4-attempt per-epoch cooldown (#87).
 */
void on_can_queue_prod_building_post(V3MF_HookCall *call) {
    if (!call || hot_is_shutting_down()) return;
    if ((call->ret & 0xFFULL) != 0ULL) return;
    if (read_live_mp_role_hot() != 0u) return;

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    if (!hot_mode_is_intervening(get_effective_mode(cfg))) return;

    const void *country_arg = reinterpret_cast<const void *>(call->args[0]);
    const auto is_private   = static_cast<int32_t>(call->args[1]);
    const uintptr_t country_val = reinterpret_cast<uintptr_t>(country_arg);

    const uint32_t epoch = v3ai::simulation_epoch(g_st.page_tlb, g_st.rt.global_app_slot);
    if (!epoch) return;
    uint32_t cid = v3ai::kInvalidHandle;
    v3ai::CountryCachePayload cc{};
    if (!v3ai::hot_resolve_serial_country_snapshot(
            g_st.rt, g_st.page_tlb, g_st.db_catalog, g_st.sim_cache,
            epoch, country_val, (is_private == 0), &cid, cc)) {
        return;
    }
    if (cfg.exempt_human_player && cc.is_human != 0u) return;
    if (cc.in_default != 0u) return;

    int32_t gq_len = 0;
    int32_t pq_len = 0;
    uint8_t paused = 1u;
    if (!v3ai::hot_arg_read_pod(country_arg, 0x0B94u, &gq_len) ||
        !v3ai::hot_arg_read_pod(country_arg, 0x0C0Cu, &pq_len) ||
        !v3ai::hot_arg_read_pod(country_arg, 0x24E1u, &paused) || paused != 0u) {
        return;
    }

    bool allow_more = false;
    if (is_private == 0) {
        if (gq_len >= 0 && gq_len < 3) {
            v3ai::BudgetSnapshot snap{};
            if (!v3ai::hot_read_budget_from_arg(static_cast<const uint8_t *>(country_arg) + 0x1310u, cc, snap)) return;
            const int64_t deficit    = snap.tot_expenses_100k - snap.tot_income_100k;
            const int64_t req_margin = (gq_len == 0) ? 102LL : ((gq_len == 1) ? 104LL : 107LL);
            const int64_t max_debt   = (gq_len <= 1) ? 22000LL : 15000LL;
            const bool fiscally_solid = (snap.in_default == 0u) && (snap.debt_ratio_100k < max_debt) &&
                ((snap.tot_income_100k * 100LL >= snap.tot_expenses_100k * req_margin) ||
                 (gq_len == 0 && snap.debt_principal_100k <= 0 && deficit > 0 && snap.gold_reserves_100k >= deficit * 24LL));
            if (fiscally_solid &&
                v3ai::hot_check_queue_unblock_cooldown(g_st.sim_cache.gov_unblock_cooldown, cid, epoch, gq_len, 4u)) {
                allow_more = true;
            }
        }
    } else if (is_private == 1) {
        if (pq_len >= 0 && pq_len < 4 &&
            v3ai::hot_check_queue_unblock_cooldown(g_st.sim_cache.priv_unblock_cooldown, cid, epoch, pq_len, 2u)) {
            allow_more = true;
        }
    }

    if (allow_more && may_commit(cfg, cid)) {
        call->ret = (call->ret & ~0xFFULL) | 1ULL;
        InterlockedIncrement64(&g_st.queue_depth_unblocks);
    }
}

/*
 * [Hook 7] `ai.budget.get_predicted_gold_reserves_frac` (post — #87 Gate 5 `CONSTRUCTION_RESERVES_NEW_CONSTRUCTIONS` fix):
 * - Scoped EXCLUSIVELY to `is_caller_gov_queue_prod_action(g_st.rt, call->return_address)` (all other callers 100% untouched!).
 * - Breaks the permanent deadlock where low-debt (`< 22%`) surplus countries have `gold_reserves == 0` (due to `debt > 0`)
 *   or recently debt-free countries sit idle for 20-40 weeks waiting to hoard 10% of max gold cap before queueing!
 */
void on_get_predicted_gold_reserves_frac_post(V3MF_HookCall *call) {
    if (!call || hot_is_shutting_down()) return;
    if (!v3ai::is_caller_gov_queue_prod_action(g_st.rt, call->return_address)) return;
    if (read_live_mp_role_hot() != 0u) return;

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    if (!hot_mode_is_intervening(get_effective_mode(cfg))) return;

    void *out_frac_ptr = reinterpret_cast<void *>(call->args[1]);
    int64_t cur_frac = 0LL;
    if (!v3ai::hot_arg_read_pod(out_frac_ptr, 0u, &cur_frac) || cur_frac >= 10000LL) {
        return; /* Vanilla reserve fraction already >= 10% threshold */
    }

    const uintptr_t budget_val = static_cast<uintptr_t>(call->args[0]);
    if (budget_val < 0x1310u + v3ai::kMinUserAddr) return;
    const uintptr_t country_val = budget_val - 0x1310u;

    const uint32_t epoch = v3ai::simulation_epoch(g_st.page_tlb, g_st.rt.global_app_slot);
    if (!epoch) return;
    uint32_t cid = v3ai::kInvalidHandle;
    v3ai::CountryCachePayload cc{};
    if (!v3ai::hot_resolve_serial_country_snapshot(
            g_st.rt, g_st.page_tlb, g_st.db_catalog, g_st.sim_cache,
            epoch, country_val, true, &cid, cc)) {
        return;
    }
    if (cfg.exempt_human_player && cc.is_human != 0u) return;

    v3ai::BudgetSnapshot snap{};
    if (!v3ai::hot_read_budget_from_arg(reinterpret_cast<const void *>(budget_val), cc, snap)) return;
    if (snap.in_default != 0u || snap.is_paused != 0u) return;
    if (snap.gov_queue_len < 0 || snap.gov_queue_len >= 3) return;
    if (snap.debt_ratio_100k >= 22000LL || snap.int_burden_100k >= 10000LL) return;

    const auto delta_100k = static_cast<int64_t>(call->args[2]); /* negative expected weekly construction cost */
    const int64_t net_now = snap.tot_income_100k - snap.tot_expenses_100k;
    const __int128 post_q_balance = static_cast<__int128>(net_now) + delta_100k;

    bool allow_floor = false;
    if (snap.gov_queue_len == 0) {
        /* Empty government queue ignition: positive full-balance surplus (>=102%) & bounded post-queue draw */
        const bool solid_surplus = (snap.tot_income_100k * 100LL >= snap.tot_expenses_100k * 102LL) &&
                                   (post_q_balance >= -(snap.tot_income_100k / 10LL) || snap.debt_ratio_100k < 10000LL);
        allow_floor = solid_surplus;
    } else {
        /* Continuation items (1..2): full weekly balance must stay non-negative EVEN AFTER adding `delta_100k`! */
        allow_floor = (snap.debt_ratio_100k < 15000LL) &&
                      (snap.tot_income_100k * 100LL >= snap.tot_expenses_100k * 104LL) &&
                      (post_q_balance >= 0LL);
    }

    if (allow_floor &&
        v3ai::hot_check_queue_unblock_cooldown(
            g_st.sim_cache.gold_frac_unblock_cooldown, cid, epoch, snap.gov_queue_len, 4u)) {
        if (may_commit(cfg, cid) && v3ai::hot_out_param_write_pod<int64_t>(out_frac_ptr, 0u, 10000LL)) {
            InterlockedIncrement64(&g_st.gold_reserve_gate_unblocks);
        }
    }
}

inline int64_t damped_construction_score(int64_t score) noexcept {
    const auto reduced = static_cast<int64_t>(static_cast<__int128>(score) * 2 / 5);
    return reduced > 0 ? reduced : 1;
}

/*
 * [Hook 4] `ai.budget.eval_construction_sector` (post) — conservative CS guardrail (#46/#47/#48/#49):
 * - SUPPRESS (tiers 2/3 -> 1, score x0.4) when existing CP is under-utilized (gov queue <= 1), when the
 *   full-balance surplus margin is < 3%, or when iron/wood/tools/fabric exceed +25%.
 * - MILD BOOST (tier 1/2 -> 3, score x1.15) ONLY when existing CP is saturated (gov queue >= 4 and private
 *   queue >= 2), surplus >= 15%, debt < 10%, all building materials <= +10%, and never for unreformed
 *   Traditionalist / low-literacy Serfdom countries (H-04). Vanilla MUST_HAVE (4) / EXCESSIVE (0) untouched.
 */
void on_eval_construction_sector_post(V3MF_HookCall *call) {
    if (!call || hot_is_shutting_down()) return;
    if (read_live_mp_role_hot() != 0u) return;

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    if (!hot_mode_is_intervening(get_effective_mode(cfg))) return;

    if (static_cast<int32_t>(call->args[3]) != 1) return;

    void *out_res_ptr    = reinterpret_cast<void *>(call->args[0]);
    const void *strategy = reinterpret_cast<const void *>(call->args[1]);

    v3ai::SpendingEvalResultSret res{};
    if (!v3ai::hot_arg_read_pod(out_res_ptr, 0u, &res) || res.score_100k <= 0LL) return;

    uint32_t cid = v3ai::kInvalidHandle;
    if (!v3ai::hot_arg_read_pod(strategy, 0x50u, &cid) || cid == v3ai::kInvalidHandle) return;
    v3ai::ptr_lut_insert(g_st.sim_cache.strat_keys, g_st.sim_cache.strat_vals, reinterpret_cast<uintptr_t>(strategy), cid);

    const uint32_t epoch = v3ai::simulation_epoch(g_st.page_tlb, g_st.rt.global_app_slot);
    if (!epoch) return;
    if (!v3ai::hot_db_catalog_ready(g_st.rt, g_st.page_tlb, g_st.db_catalog, g_st.sim_cache, true)) return;

    v3ai::CountryCachePayload cc{};
    if (!v3ai::get_country_snapshot(g_st.rt, g_st.page_tlb, g_st.db_catalog, g_st.sim_cache, epoch, cid, true, cc)) return;
    if (cfg.exempt_human_player && cc.is_human != 0u) return;

    v3ai::MarketCachePayload mc{};
    if (!v3ai::get_market_snapshot(g_st.rt, g_st.page_tlb, g_st.db_catalog, g_st.sim_cache, epoch, cc.market_id, true, mc)) {
        return;
    }

    const float iron_p = mc.core_price_rel[V3AI_GOOD_IRON];
    const float wood_p = mc.core_price_rel[V3AI_GOOD_WOOD];
    const float tool_p = mc.core_price_rel[V3AI_GOOD_TOOLS];
    const int16_t gi_fab = g_st.db_catalog.idx_fabric;
    const float fab_p = (gi_fab >= 0 && static_cast<uint32_t>(gi_fab) < v3ai::kMaxGoodsCatalog)
                      ? static_cast<float>(mc.good_price_q100[gi_fab]) * 0.01f : 0.0f;
    float max_mat_p = iron_p;
    if (wood_p > max_mat_p) max_mat_p = wood_p;
    if (tool_p > max_mat_p) max_mat_p = tool_p;
    if (fab_p > max_mat_p)  max_mat_p = fab_p;

    const v3ai::BudgetSnapshot &b = cc.budget;
    const bool surplus_3  = (b.tot_income_100k * 100LL) >= (b.tot_expenses_100k * 103LL);
    const bool surplus_15 = (b.tot_income_100k * 100LL) >= (b.tot_expenses_100k * 115LL);
    const bool cp_idle      = (b.gov_queue_len <= 1);
    const bool cp_saturated = (b.gov_queue_len >= 4 && b.priv_queue_len >= 2);
    const bool is_unreformed_feudal = (cc.econ_law_code == V3AI_ECON_TRADITIONALISM) ||
                                      (cc.land_law_code == V3AI_LAND_SERFDOM && cc.literacy_rate < 0.30f);

    bool mutated = false;
    if (cp_idle || !surplus_3 || max_mat_p > 0.25f || b.in_default != 0u) {
        if (res.priority_tier == 2 || res.priority_tier == 3) {
            res.priority_tier = 1;
            mutated = true;
        }
        if (res.priority_tier >= 1 && res.priority_tier <= 3) {
            res.score_100k = damped_construction_score(res.score_100k);
            mutated = true;
        }
    } else if (cp_saturated && surplus_15 && b.debt_ratio_100k < 10000LL && max_mat_p <= 0.10f && !is_unreformed_feudal) {
        if (res.priority_tier == 1 || res.priority_tier == 2) {
            res.priority_tier = 3;
            if (res.score_100k < 1000000000000LL) {
                res.score_100k = (res.score_100k * 115LL) / 100LL;
            }
            mutated = true;
        }
    }

    if (mutated && may_commit(cfg, cid) && v3ai::hot_out_param_write_pod(out_res_ptr, 0u, res)) {
        InterlockedIncrement64(&g_st.cs_spending_mods);
    }
}

/* Resolve the AI country id from a `CAIAction*` argument by strategy pointer VALUE (whitelisted by Hook 4) */
inline bool hot_action_country_snapshot(const void *action_arg, bool exempt_human, v3ai::CountryCachePayload &cc) noexcept {
    uintptr_t strategy_val = 0u;
    if (!v3ai::hot_arg_read_pod(action_arg, 0x10u, &strategy_val) || strategy_val == 0u) return false;
    const uint32_t cid = v3ai::ptr_lut_lookup(g_st.sim_cache.strat_keys, g_st.sim_cache.strat_vals, strategy_val);
    uint32_t live_cid = v3ai::kInvalidHandle;
    if (cid == v3ai::kInvalidHandle || !v3ai::hot_arg_range_ok(reinterpret_cast<const void *>(strategy_val), 0x50u, sizeof(live_cid), 4u) ||
        !v3ai::snapshot_read_pod(g_st.page_tlb, reinterpret_cast<const void *>(strategy_val + 0x50u), &live_cid) ||
        live_cid != cid) return false;
    const uint32_t epoch = v3ai::simulation_epoch(g_st.page_tlb, g_st.rt.global_app_slot);
    if (!epoch) return false;
    if (!v3ai::get_country_snapshot(g_st.rt, g_st.page_tlb, g_st.db_catalog, g_st.sim_cache, epoch, cid, true, cc)) return false;
    if (exempt_human && cc.is_human != 0u) return false;
    return true;
}

/*
 * [Hook 5] `ai.budget.change_tax_level` (pre, 0 RNG usage):
 * Blocks premature cuts to `low` while regular taxes alone cannot cover full expenses (#27 deadlock).
 */
void on_change_tax_level_pre(V3MF_HookCall *call) {
    if (!call || hot_is_shutting_down()) return;
    if (read_live_mp_role_hot() != 0u) return;

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    if (!hot_mode_is_intervening(get_effective_mode(cfg))) return;

    v3ai::CountryCachePayload cc{};
    if (!hot_action_country_snapshot(reinterpret_cast<const void *>(call->args[0]), cfg.exempt_human_player, cc)) return;
    const v3ai::BudgetSnapshot &s = cc.budget;
    if (s.in_default != 0u) return;

    if (s.tax_level <= 2 &&
        (s.reg_income_100k * 100LL) < (s.tot_expenses_100k * 105LL) &&
        s.debt_ratio_100k < 48000LL &&
        (s.debt_principal_100k > 0LL || s.gold_reserves_100k < s.tot_expenses_100k * 40LL)) {
        if (!may_commit(cfg, cc.country_id)) return;
        call->skip_original = 1;
        InterlockedIncrement64(&g_st.tax_drop_blocks);
    }
}

/*
 * [Hook 6] `ai.budget.pause_construction` (pre, 0 RNG usage):
 * Softens the rigid 40% pause cliff to 55% under healthy interest burden (< 20%).
 */
void on_pause_construction_pre(V3MF_HookCall *call) {
    if (!call || hot_is_shutting_down()) return;
    if (read_live_mp_role_hot() != 0u) return;

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    if (!hot_mode_is_intervening(get_effective_mode(cfg))) return;

    v3ai::CountryCachePayload cc{};
    if (!hot_action_country_snapshot(reinterpret_cast<const void *>(call->args[0]), cfg.exempt_human_player, cc)) return;
    const v3ai::BudgetSnapshot &s = cc.budget;

    if (s.is_paused == 0u && s.in_default == 0u &&
        s.debt_ratio_100k >= 39000LL && s.debt_ratio_100k < 55000LL &&
        s.int_burden_100k < 20000LL) {
        if (!may_commit(cfg, cc.country_id)) return;
        call->skip_original = 1;
        InterlockedIncrement64(&g_st.pause_softened);
    }
}

/*
 * [Hook 8] `ai.pm.eval_pm_score` (post, 0 RNG usage, #94 / #96 / #97):
 * - First checks `shutting_down` and live `mp_role != 0` for 100% zero-side-effect MP bypass;
 * - Isolates UI tooltips (`call->args[7] != 0ULL`), preserves `INT64_MIN` invalid sentinels, and enforces
 *   `write_out_score = false` in `shadow` mode;
 * - Prevents post-GovQ-expansion newly built mines/farms/factories from blindly switching onto high
 *   tools/coal/iron/skilled-labor PMs when upstream supply or state qualifications cannot sustain them.
 */
void on_eval_pm_score_post(V3MF_HookCall *call) {
    if (!call || hot_is_shutting_down()) return;
    if (read_live_mp_role_hot() != 0u) return;

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    if (!cfg.pm_policy.enable_pm_eval) return;

    const int eff_mode = get_effective_mode(cfg);
    if (eff_mode == V3AI_MODE_VANILLA) return;

    const bool intervening = hot_mode_is_intervening(eff_mode);
    (void)v3ai::eval_pm_score_live_post(
        call,
        g_st.rt,
        g_st.page_tlb,
        g_st.db_catalog,
        g_st.sim_cache,
        g_st.pm_catalog,
        cfg.pm_policy,
        cfg.exempt_human_player,
        true, /* Shadow also needs a populated catalog and snapshots. */
        intervening, /* write_out_score: strictly false in shadow mode (#96 rule 1) */
        &g_st.pm_telemetry,
        [&](uint32_t cid) { return may_commit(cfg, cid); }
    );
}

/*
 * Note (#63 / #64): `on_main_frame` was deliberately removed in v0.3.2!
 * Early frame callbacks during `PeekMessageW` execute BEFORE Victoria 3 constructs its Jomini DBs;
 * lazy DB catalog indexing now runs exclusively via pure read-only `.data` control blocks (`ctrl+0x20`)
 * when the first active AI simulation tick acquires `refresh_lock`.
 */

/* ---- Console Command Handlers ---- */
void cmd_v3ai_status(const char * /*args*/, void * /*user*/) {
    if (!g_st.api || !V3MF_HAS(g_st.api, print)) return;

    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    V3AiTelemetrySummary sum{};
    v3ai_get_telemetry_summary(&sum);

    const uint8_t live_mp = read_live_mp_role_safe();
    g_st.api->print(
        "[%s v0.5.0] mode=%s (effective=%s, pm_eval=%s, gen=%llu) | hooks=%u/8 (eval=0x%llx, budget=0x%llx, gold_frac=0x%llx, pm=0x%llx) | db=%ld pm_lut=%ld(%u/%u) slots=0x%x | mp_role=%u (0x%llx)",
        kTag,
        mode_to_name(sum.active_mode),
        mode_to_name(sum.effective_mode),
        cfg.pm_policy.enable_pm_eval ? "on" : "off",
        static_cast<unsigned long long>(cfg.generation),
        g_st.live_hooks_installed,
        static_cast<unsigned long long>(g_st.rt.hook_eval_building_cand_rva),
        static_cast<unsigned long long>(g_st.rt.hook_is_budget_healthy_rva),
        static_cast<unsigned long long>(g_st.rt.hook_pred_gold_reserves_frac_rva),
        static_cast<unsigned long long>(g_st.rt.hook_eval_pm_score_rva),
        static_cast<long>(__atomic_load_n(&g_st.db_catalog.ready, __ATOMIC_RELAXED)),
        static_cast<long>(__atomic_load_n(&g_st.pm_catalog.ready, __ATOMIC_RELAXED)),
        static_cast<unsigned>(g_st.pm_catalog.pm_count),
        static_cast<unsigned>(g_st.pm_catalog.pmg_count),
        static_cast<unsigned>(g_st.rt.decoded_data_slots_mask),
        static_cast<unsigned>(live_mp),
        static_cast<unsigned long long>(g_st.rt.mp_role_flag_rva)
    );
    g_st.api->print(
        "[%s] calls=%llu shadow=%llu planner=%llu neural=%llu avg=%llu ns | fiscal_unblock=%lld gold_gate=%lld debt_brake=%lld q_depth=%lld tax_hold=%lld cs_mod=%lld",
        kTag,
        static_cast<unsigned long long>(sum.total_calls),
        static_cast<unsigned long long>(sum.shadow_evals),
        static_cast<unsigned long long>(sum.planner_interventions),
        static_cast<unsigned long long>(sum.neural_inferences),
        static_cast<unsigned long long>(sum.avg_call_ns),
        static_cast<long long>(__atomic_load_n(&g_st.fiscal_healthy_unblocks, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.gold_reserve_gate_unblocks, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.fiscal_debt_brakes, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.queue_depth_unblocks, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.tax_drop_blocks, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.cs_spending_mods, __ATOMIC_RELAXED))
    );
    g_st.api->print(
        "[%s] pm_eval_calls=%lld pm_active_starved=%lld pm_supply_damp=%lld pm_qual_damp=%lld pm_labor_damp=%lld pm_auto_boost=%lld pm_out_boost=%lld pm_shadow=%lld pm_tooltip_skip=%lld",
        kTag,
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.eval_calls, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.active_starved_damps, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_supply_damps, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_qual_damps, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_labor_saving_damps, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_automation_boosts, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_output_relief_boosts, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.shadow_evals, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.tooltip_bypasses, __ATOMIC_RELAXED))
    );
}

void cmd_v3ai_mode(const char *args, void * /*user*/) {
    if (!g_st.api || !V3MF_HAS(g_st.api, print)) return;

    if (!args || args[0] == '\0') {
        const ConfigRead view;
        const RuntimeConfigSlot &cfg = view.get();
        g_st.api->print("[%s] current mode=%s (effective=%s). Usage: v3ai.mode <vanilla|shadow|planner|neural>",
                        kTag, mode_to_name(get_requested_mode(cfg)), mode_to_name(get_effective_mode(cfg)));
        return;
    }

    const int parsed = parse_mode_name(args, -1);
    if (parsed < V3AI_MODE_VANILLA || parsed > V3AI_MODE_NEURAL) {
        g_st.api->print("[%s] unknown mode '%s'. Expected: vanilla | shadow | planner | neural", kTag, args);
        return;
    }

    v3ai_set_mode(parsed);
    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    g_st.api->print("[%s] switched mode -> requested=%s, effective=%s (zero-restart hot-swap)",
                    kTag, mode_to_name(parsed), mode_to_name(get_effective_mode(cfg)));
}

void cmd_v3ai_reload_on_main(void * /*user*/) {
    const bool ok = reload_from_disk(false);
    if (g_st.api && V3MF_HAS(g_st.api, print)) {
        const ConfigRead view;
        const RuntimeConfigSlot &cfg = view.get();
        g_st.api->print("[%s] reload %s [gen=%llu]: requested=%s effective=%s weights=%s",
                        kTag, ok ? "OK" : "failed (settings unchanged)",
                        static_cast<unsigned long long>(cfg.generation),
                        mode_to_name(get_requested_mode(cfg)),
                        mode_to_name(get_effective_mode(cfg)),
                        cfg.weights_status_msg);
    }
}

void cmd_v3ai_reload(const char * /*args*/, void * /*user*/) {
    if (g_st.api && g_st.host_load_mode != V3MF_MODE_OFFLINE_TESTKIT && V3MF_HAS(g_st.api, run_on_main) &&
        V3MF_HAS(g_st.api, main_thread_id) && GetCurrentThreadId() != g_st.api->main_thread_id()) {
        if (g_st.api->run_on_main(&cmd_v3ai_reload_on_main, nullptr) == V3MF_OK) {
            return;
        }
    }
    cmd_v3ai_reload_on_main(nullptr);
}

void cmd_v3ai_dump(const char *args, void * /*user*/) {
    if (!g_st.api || !V3MF_HAS(g_st.api, print)) return;

    V3AiTelemetrySummary sum{};
    v3ai_get_telemetry_summary(&sum);

    g_st.api->print(
        "[%s] pathology interventions: bottleneck_boosts=%llu empty_factory_vetoes=%llu infra_emergency=%llu debt_valve=%llu hist_mods=%llu | pm_calls=%lld pm_sup_damp=%lld pm_qual_damp=%lld pm_lab_damp=%lld pm_starved=%lld pm_auto_boost=%lld pm_out_boost=%lld",
        kTag,
        static_cast<unsigned long long>(sum.bottleneck_boosts),
        static_cast<unsigned long long>(sum.empty_factory_vetoes),
        static_cast<unsigned long long>(sum.infra_emergency_boosts),
        static_cast<unsigned long long>(sum.debt_valve_damps),
        static_cast<unsigned long long>(sum.hist_plausibility_mods),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.eval_calls, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_supply_damps, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_qual_damps, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_labor_saving_damps, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.active_starved_damps, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_automation_boosts, __ATOMIC_RELAXED)),
        static_cast<long long>(__atomic_load_n(&g_st.pm_telemetry.cand_output_relief_boosts, __ATOMIC_RELAXED))
    );
    g_st.api->print(
        "[%s] multiplier histogram: [<0.5]=%llu [0.5..0.8)=%llu [0.8..0.95)=%llu [0.95..1.05]=%llu (1.05..1.2]=%llu (1.2..1.5]=%llu (1.5..2.0]=%llu [>2.0]=%llu",
        kTag,
        static_cast<unsigned long long>(sum.score_delta_hist[0]),
        static_cast<unsigned long long>(sum.score_delta_hist[1]),
        static_cast<unsigned long long>(sum.score_delta_hist[2]),
        static_cast<unsigned long long>(sum.score_delta_hist[3]),
        static_cast<unsigned long long>(sum.score_delta_hist[4]),
        static_cast<unsigned long long>(sum.score_delta_hist[5]),
        static_cast<unsigned long long>(sum.score_delta_hist[6]),
        static_cast<unsigned long long>(sum.score_delta_hist[7])
    );

    v3ai::TelemetryRingEntry recent[8];
    const size_t n_recent = v3ai::telemetry_read_recent_ring(g_st.telemetry, recent, 8);
    for (size_t i = 0; i < n_recent; ++i) {
        const auto &e = recent[i];
        g_st.api->print(
            "  ring[-%u]: mode=%s cat=%u law=(%u,%u) ig=0x%02x base=%.2f eval=%.2f mult=%.3f reason=%u dt=%u ns",
            static_cast<unsigned>(i + 1u),
            mode_to_name(e.mode),
            static_cast<unsigned>(e.building_category),
            static_cast<unsigned>(e.econ_law_code),
            static_cast<unsigned>(e.land_law_code),
            static_cast<unsigned>(e.gov_ig_mask),
            e.vanilla_score,
            e.evaluated_score,
            static_cast<double>(e.multiplier),
            static_cast<unsigned>(e.reason_code),
            static_cast<unsigned>(e.elapsed_ns)
        );
    }

    if (args && v3mf_ascii_ieq(args, "reset")) {
        v3ai_reset_telemetry();
        g_st.api->print("[%s] telemetry counters reset.", kTag);
    }
}

void on_host_config_reload(const char * /*event_name*/, void *data, void * /*user*/) {
    if (hot_is_shutting_down()) return;
    const auto *target_id = static_cast<const char *>(data);
    if (!target_id || target_id[0] == '\0' || v3mf_ascii_ieq(target_id, kTag)) {
        (void)reload_from_disk(false);
    }
}

void on_host_process_exit(const char * /*event_name*/, void * /*data*/, void * /*user*/) {
    /* Quiesce all hooks immediately upon `RtlExitUserProcess` so teardown touches 0 engine memory */
    if (InterlockedExchange(&g_st.shutting_down, 1) || !g_st.api || !V3MF_HAS(g_st.api, log)) return;
    const auto &pm = g_st.pm_telemetry;
    const LONG64 pm_writes = __atomic_load_n(&pm.active_starved_damps, __ATOMIC_RELAXED) +
        __atomic_load_n(&pm.cand_supply_damps, __ATOMIC_RELAXED) + __atomic_load_n(&pm.cand_qual_damps, __ATOMIC_RELAXED) +
        __atomic_load_n(&pm.cand_labor_saving_damps, __ATOMIC_RELAXED) + __atomic_load_n(&pm.cand_automation_boosts, __ATOMIC_RELAXED) +
        __atomic_load_n(&pm.cand_output_relief_boosts, __ATOMIC_RELAXED);
    g_st.api->log(V3MF_LOG_INFO, kTag, "session: shadow=%lld neural=%lld planner=%lld pm=%lld queue=%lld mp_bypass=%lld building_writes=%lld pm_writes=%lld human_exempt=%lld",
                  __atomic_load_n(&g_st.telemetry.shadow_evals, __ATOMIC_RELAXED),
                  __atomic_load_n(&g_st.telemetry.neural_inferences, __ATOMIC_RELAXED),
                  __atomic_load_n(&g_st.telemetry.planner_interventions, __ATOMIC_RELAXED),
                  __atomic_load_n(&g_st.pm_telemetry.eval_calls, __ATOMIC_RELAXED),
                  __atomic_load_n(&g_st.queue_depth_unblocks, __ATOMIC_RELAXED),
                  __atomic_load_n(&g_st.telemetry.mp_bypass_calls, __ATOMIC_RELAXED),
                  __atomic_load_n(&g_st.building_writes, __ATOMIC_RELAXED), pm_writes,
                  __atomic_load_n(&g_st.telemetry.human_exempt_calls, __ATOMIC_RELAXED));
}

constexpr V3AiServiceTableV1 kServiceTableV1 = {
    V3AI_ABI_VERSION,
    &v3ai_get_mode,
    &v3ai_set_mode,
    &v3ai_eval_candidate,
    &v3ai_get_telemetry_summary
};

} // namespace

/* ============================================================================
 * Exported C ABI Entrypoints (Host Lifecycle + Offline Simulation / Testkit)
 * ============================================================================ */

V3MF_EXPORT uint32_t v3ai_abi_version(void) {
    return V3AI_ABI_VERSION;
}

V3MF_EXPORT uintptr_t v3ai_get_resolved_mp_flag_rva(void) {
    return g_st.rt.mp_role_flag_rva;
}

V3MF_EXPORT uintptr_t v3ai_get_resolved_eval_hook_rva(void) {
    return g_st.rt.hook_eval_building_cand_rva;
}

V3MF_EXPORT uintptr_t v3ai_get_resolved_budget_hook_rva(void) {
    return g_st.rt.hook_is_budget_healthy_rva;
}

V3MF_EXPORT uintptr_t v3ai_get_resolved_pm_hook_rva(void) {
    return g_st.rt.hook_eval_pm_score_rva;
}

V3MF_EXPORT uint32_t v3ai_get_decoded_data_slots_mask(void) {
    return g_st.rt.decoded_data_slots_mask;
}

V3MF_EXPORT uint32_t v3ai_get_gov_queue_fn_len(void) {
    return static_cast<uint32_t>(g_st.rt.gov_queue_fn_len);
}

V3MF_EXPORT int v3ai_simulate_process_exit(int32_t exit_code) {
    on_host_process_exit(V3MF_EVENT_PROCESS_EXIT, &exit_code, nullptr);
    return (__atomic_load_n(&g_st.shutting_down, __ATOMIC_ACQUIRE) == 1) ? V3MF_OK : V3MF_EFAIL;
}

V3MF_EXPORT void v3ai_invalidate_page_cache(void) {
    (void)v3ai::page_tlb_advance_epoch(g_st.page_tlb);
}

V3MF_EXPORT int v3ai_set_mode(int mode) {
    if (mode < V3AI_MODE_VANILLA || mode > V3AI_MODE_NEURAL) {
        return V3MF_EARG;
    }
    ensure_initialized();
    __atomic_store_n(&g_st.mode_override, static_cast<LONG>(mode), __ATOMIC_RELEASE);
    return V3MF_OK;
}

V3MF_EXPORT int v3ai_get_mode(void) {
    if (!g_st.initialized) {
        return V3AI_MODE_PLANNER;
    }
    const ConfigRead view;
    return get_effective_mode(view.get());
}

V3MF_EXPORT int v3ai_load_ini_text(const char *ini_utf8, size_t len) {
    if (!ini_utf8 && len > 0) return V3MF_EARG;
    ensure_initialized();
    LONG cur_idx, next_idx;
    if (!begin_reload(cur_idx, next_idx)) return V3MF_EBUSY;
    RuntimeConfigSlot &next_slot = g_st.slots[next_idx];
    parse_ini_into_slot(ini_utf8, len, next_slot);
    next_slot.generation = static_cast<uint64_t>(InterlockedIncrement64(&g_st.reload_generation));
    next_slot.model = g_st.slots[cur_idx].model;
    if (next_slot.model.valid) {
        std::snprintf(next_slot.weights_status_msg, sizeof(next_slot.weights_status_msg),
                      "OK (retained in-memory crc=0x%08x)", next_slot.model.payload_crc32);
    }
    __atomic_store_n(&g_st.mode_override, -1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_st.active_slot_idx, next_idx, __ATOMIC_SEQ_CST);
    InterlockedExchange(&g_st.reload_busy, 0);
    return V3MF_OK;
}

V3MF_EXPORT int v3ai_load_weights_buffer(const void *buf, size_t len) {
    if (!buf || len == 0) return V3MF_EARG;
    ensure_initialized();
    LONG cur_idx, next_idx;
    if (!begin_reload(cur_idx, next_idx)) return V3MF_EBUSY;
    g_st.slots[next_idx] = g_st.slots[cur_idx];
    g_st.slots[next_idx].generation = static_cast<uint64_t>(InterlockedIncrement64(&g_st.reload_generation));

    char err_msg[128] = {0};
    const int rc = v3ai::load_model_from_bytes(buf, len, g_st.slots[next_idx].model, err_msg, sizeof(err_msg));
    if (rc == V3MF_OK) {
        std::snprintf(g_st.slots[next_idx].weights_status_msg,
                      sizeof(g_st.slots[next_idx].weights_status_msg),
                      "OK (buffer type=%u dim=%u crc=0x%08x)",
                      g_st.slots[next_idx].model.model_type,
                      g_st.slots[next_idx].model.feature_dim,
                      g_st.slots[next_idx].model.payload_crc32);
    } else {
        v3ai::clear_model_slot(g_st.slots[next_idx].model);
        std::snprintf(g_st.slots[next_idx].weights_status_msg,
                      sizeof(g_st.slots[next_idx].weights_status_msg),
                      "REJECTED (%s)", err_msg);
    }

    __atomic_store_n(&g_st.active_slot_idx, next_idx, __ATOMIC_SEQ_CST);
    InterlockedExchange(&g_st.reload_busy, 0);
    return rc;
}

V3MF_EXPORT int v3ai_load_weights_file(const char *path_utf8) {
    if (!path_utf8 || path_utf8[0] == '\0') return V3MF_EARG;
    ensure_initialized();
    LONG cur_idx, next_idx;
    if (!begin_reload(cur_idx, next_idx)) return V3MF_EBUSY;

    size_t got = 0;
    const int rrc = read_file_bounded_utf8(path_utf8, g_st.reload_bin_buf, kMaxBinBytes, &got);
    if (rrc != V3MF_OK) {
        InterlockedExchange(&g_st.reload_busy, 0);
        return rrc;
    }

    g_st.slots[next_idx] = g_st.slots[cur_idx];
    g_st.slots[next_idx].generation = static_cast<uint64_t>(InterlockedIncrement64(&g_st.reload_generation));

    char err_msg[128] = {0};
    const int rc = v3ai::load_model_from_bytes(g_st.reload_bin_buf, got, g_st.slots[next_idx].model, err_msg, sizeof(err_msg));
    if (rc == V3MF_OK) {
        std::snprintf(g_st.slots[next_idx].weights_status_msg,
                      sizeof(g_st.slots[next_idx].weights_status_msg),
                      "OK (file type=%u dim=%u crc=0x%08x)",
                      g_st.slots[next_idx].model.model_type,
                      g_st.slots[next_idx].model.feature_dim,
                      g_st.slots[next_idx].model.payload_crc32);
    } else {
        v3ai::clear_model_slot(g_st.slots[next_idx].model);
        std::snprintf(g_st.slots[next_idx].weights_status_msg,
                      sizeof(g_st.slots[next_idx].weights_status_msg),
                      "REJECTED (%s)", err_msg);
    }

    __atomic_store_n(&g_st.active_slot_idx, next_idx, __ATOMIC_SEQ_CST);
    InterlockedExchange(&g_st.reload_busy, 0);
    return rc;
}

V3MF_EXPORT uint32_t v3ai_crc32_compute(const void *data, size_t len) {
    return v3ai::compute_crc32(data, len);
}

V3MF_EXPORT int v3ai_extract_features(const V3AiCandidateInput *input, float *out_features, uint32_t max_features) {
    return v3ai_extract_features_inline(input, out_features, max_features);
}

V3MF_EXPORT double v3ai_eval_candidate(const V3AiCandidateInput *input, int32_t *out_reason_code) {
    ensure_initialized();
    const ConfigRead view;
    return evaluate_candidate_core(input, read_live_mp_role_safe(), out_reason_code, view.get());
}

V3MF_EXPORT int v3ai_eval_batch(
    const V3AiCandidateInput *inputs,
    size_t count,
    double *out_scores,
    int32_t *out_reasons
) {
    if ((!inputs || !out_scores) && count > 0) {
        return V3MF_EARG;
    }
    ensure_initialized();
    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    for (size_t i = 0; i < count; ++i) {
        int32_t r = 0;
        out_scores[i] = evaluate_candidate_core(&inputs[i], read_live_mp_role_safe(), &r, cfg);
        if (out_reasons) {
            out_reasons[i] = r;
        }
    }
    return V3MF_OK;
}

V3MF_EXPORT void v3ai_get_telemetry_summary(V3AiTelemetrySummary *out_summary) {
    if (!out_summary) return;
    ensure_initialized();
    const ConfigRead view;
    const RuntimeConfigSlot &cfg = view.get();
    v3ai::telemetry_snapshot(
        g_st.telemetry,
        get_requested_mode(cfg),
        get_effective_mode(cfg),
        cfg.model.valid,
        cfg.model.model_type,
        cfg.model.payload_crc32,
        out_summary
    );
}

V3MF_EXPORT void v3ai_reset_telemetry(void) {
    v3ai::telemetry_init(g_st.telemetry);
    __atomic_store_n(&g_st.fiscal_healthy_unblocks, 0LL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_st.fiscal_debt_brakes, 0LL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_st.building_writes, 0LL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_st.gold_reserve_gate_unblocks, 0LL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_st.queue_depth_unblocks, 0LL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_st.tax_drop_blocks, 0LL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_st.cs_spending_mods, 0LL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_st.pause_softened, 0LL, __ATOMIC_RELAXED);
    std::memset(&g_st.pm_telemetry, 0, sizeof(g_st.pm_telemetry));
}

/*
 * Offline end-to-end verification of Phase 3 PM cold-path catalog builder + hot-path 4-gate scorer:
 * exercises `rebuild_pm_catalog_snapshot_from_dbs` and `eval_pm_score_with_adapter` in `.bss` without
 * starting `victoria3.exe`. Returns 0 (`V3MF_OK`) iff all 9 assertions pass.
 */
namespace {

struct OfflinePmMockEnv {
    v3ai::PmCountryView country;
    v3ai::PmStateView   state;
    v3ai::PmGoodView    goods[4]; /* 0=coal, 1=iron, 2=tools, 3=electricity(local) */
};

bool offline_pm_mock_country(const void *ctx, uint32_t cid, v3ai::PmCountryView &out) noexcept {
    const auto *env = static_cast<const OfflinePmMockEnv *>(ctx);
    if (!env || cid != 7u) return false;
    out = env->country;
    return true;
}

bool offline_pm_mock_state(const void *ctx, uint32_t sid, v3ai::PmStateView &out) noexcept {
    const auto *env = static_cast<const OfflinePmMockEnv *>(ctx);
    if (!env || sid != 42u) return false;
    out = env->state;
    return true;
}

bool offline_pm_mock_good(
    const void *ctx,
    uint32_t /*mid*/,
    uint32_t /*sid*/,
    uint16_t g_idx,
    uint8_t /*is_local*/,
    v3ai::PmGoodView &out
) noexcept {
    const auto *env = static_cast<const OfflinePmMockEnv *>(ctx);
    if (!env || g_idx >= 4u) return false;
    out = env->goods[g_idx];
    return true;
}

void write_mock_sso_str(uint8_t *dst, const char *s) noexcept {
    const size_t n = std::strlen(s);
    const uint64_t ulen = static_cast<uint64_t>(n);
    const uint64_t ucap = 15ULL;
    std::memset(dst, 0, 0x20u);
    std::memcpy(dst, s, n);
    std::memcpy(dst + 0x10u, &ulen, sizeof(uint64_t));
    std::memcpy(dst + 0x18u, &ucap, sizeof(uint64_t));
}

v3ai::PmStaticCatalog g_offline_test_pm_lut{};

} // namespace

V3MF_EXPORT int v3ai_run_pm_self_test(void) {
    ensure_initialized();

    alignas(16) uint8_t goods_db[0x1000u] = {0};
    alignas(16) uint8_t pop_db[0x1050u]   = {0};
    alignas(16) uint8_t btype_db[0x100u]  = {0};
    alignas(16) uint8_t good_objs[4][0x60u] = {{0}};
    alignas(16) uint8_t pop_objs[3][0x60u]  = {{0}};
    alignas(16) uint8_t btype_obj[0x120u]   = {0};
    alignas(16) uint8_t pmg_base[0x80u]     = {0};
    alignas(16) uint8_t pmg_auto[0x80u]     = {0};
    alignas(16) uint8_t pm_hand[0x600u]     = {0};
    alignas(16) uint8_t pm_steam[0x600u]    = {0};
    alignas(16) uint8_t pm_no_auto[0x600u]  = {0};
    alignas(16) uint8_t pm_saw_auto[0x600u] = {0};
    alignas(16) uint8_t mod_hand[0x60u]     = {0};
    alignas(16) uint8_t mod_steam[0x60u]    = {0};
    alignas(16) uint8_t mod_no_auto[0x60u]  = {0};
    alignas(16) uint8_t mod_saw_auto[0x60u] = {0};
    alignas(16) uint8_t bkt_hand[48]        = {0};
    alignas(16) uint8_t bkt_steam[48]       = {0};
    alignas(16) uint8_t bkt_no_auto[48]     = {0};
    alignas(16) uint8_t bkt_saw_auto[48]    = {0};

    int64_t steam_in_amts[4]  = {10LL * v3ai::kFixedScale, 0, 5LL * v3ai::kFixedScale, 0};
    int64_t hand_out_amts[4]  = {0, 20LL * v3ai::kFixedScale, 0, 0};
    int64_t steam_out_amts[4] = {0, 45LL * v3ai::kFixedScale, 0, 0};
    int64_t auto_in_amts[4]   = {0, 0, 10LL * v3ai::kFixedScale, 0};
    uint16_t raw_pop_mods[3 * 19] = {0};

    const void *good_ptrs[4]  = {good_objs[0], good_objs[1], good_objs[2], good_objs[3]};
    const void *pop_ptrs[3]   = {pop_objs[0], pop_objs[1], pop_objs[2]};
    const void *btype_ptrs[1] = {btype_obj};
    const void *pmg_ptrs[2]   = {pmg_base, pmg_auto};
    const void *pms_base[2]   = {pm_hand, pm_steam};
    const void *pms_auto[2]   = {pm_no_auto, pm_saw_auto};
    const void *comp_hand[1]  = {mod_hand};
    const void *comp_steam[1] = {mod_steam};
    const void *comp_no_auto[1]  = {mod_no_auto};
    const void *comp_saw_auto[1] = {mod_saw_auto};

    const int16_t base_prices[4] = {30, 40, 40, 30};
    for (int32_t g = 0; g < 4; ++g) {
        const uint8_t flags = (g == 3) ? 1u : 0u;
        std::memcpy(good_objs[g] + v3ai::kOffEntrySeqIdx,   &g,              sizeof(int32_t));
        std::memcpy(good_objs[g] + v3ai::kOffGoodFlags,     &flags,          sizeof(uint8_t));
        std::memcpy(good_objs[g] + v3ai::kOffGoodBasePrice, &base_prices[g], sizeof(int16_t));
    }
    const void *g_arr_ptr = good_ptrs;
    const int32_t g_cnt = 4;
    std::memcpy(goods_db + v3ai::kOffDbItemsPtr,   &g_arr_ptr, sizeof(g_arr_ptr));
    std::memcpy(goods_db + v3ai::kOffDbItemsCount, &g_cnt,     sizeof(int32_t));

    const char *pop_names[3] = {"laborers", "machinists", "engineers"};
    for (int32_t p = 0; p < 3; ++p) {
        std::memcpy(pop_objs[p] + v3ai::kOffEntrySeqIdx, &p, sizeof(int32_t));
        write_mock_sso_str(pop_objs[p] + v3ai::kOffEntryKeyStr, pop_names[p]);
        raw_pop_mods[p * 19 + 9] = static_cast<uint16_t>(100 + p);
    }
    const void *p_arr_ptr = pop_ptrs;
    const int32_t p_cnt = 3;
    const void *pmod_ptr = raw_pop_mods;
    const int32_t pmod_len = 3 * 19;
    std::memcpy(pop_db + v3ai::kOffDbItemsPtr,        &p_arr_ptr, sizeof(p_arr_ptr));
    std::memcpy(pop_db + v3ai::kOffDbItemsCount,      &p_cnt,     sizeof(int32_t));
    std::memcpy(pop_db + v3ai::kOffPopsDbModIdsPtr,   &pmod_ptr,  sizeof(pmod_ptr));
    std::memcpy(pop_db + v3ai::kOffPopsDbModIdsLen,   &pmod_len,  sizeof(int32_t));

    const auto setup_mod = [](uint8_t *mod, uint8_t *bkt, uint16_t m0, int64_t v0, uint16_t m1, int64_t v1) noexcept {
        bkt[0x04u] = 1u;
        std::memcpy(bkt + 0x08u, &m0, sizeof(uint16_t));
        std::memcpy(bkt + 0x10u, &v0, sizeof(int64_t));
        int32_t cnt = 1;
        if (v1 > 0) {
            bkt[24u + 0x04u] = 1u;
            std::memcpy(bkt + 24u + 0x08u, &m1, sizeof(uint16_t));
            std::memcpy(bkt + 24u + 0x10u, &v1, sizeof(int64_t));
            cnt = 2;
        }
        const void *bp = bkt;
        const int32_t mask = 1;
        std::memcpy(mod + v3ai::kOffModNodeInline + v3ai::kOffModNodeBucketsPtr, &bp,   sizeof(bp));
        std::memcpy(mod + v3ai::kOffModNodeInline + v3ai::kOffModNodeCount,      &cnt,  sizeof(int32_t));
        std::memcpy(mod + v3ai::kOffModNodeInline + v3ai::kOffModNodeMask,       &mask, sizeof(int32_t));
    };

    setup_mod(mod_hand,     bkt_hand,     100u, 4500LL * v3ai::kFixedScale, 0u, 0LL);
    setup_mod(mod_steam,    bkt_steam,    100u, 3000LL * v3ai::kFixedScale, 102u, 500LL * v3ai::kFixedScale);
    setup_mod(mod_no_auto,  bkt_no_auto,  100u, 2000LL * v3ai::kFixedScale, 0u, 0LL);
    setup_mod(mod_saw_auto, bkt_saw_auto, 100u,  500LL * v3ai::kFixedScale, 101u, 250LL * v3ai::kFixedScale);

    const void *hand_out_ptr = hand_out_amts;
    const uint64_t iron_bit  = (1ULL << 1u);
    std::memcpy(pm_hand + v3ai::kOffPmOutputBundle + v3ai::kOffBundleAmountsPtr, &hand_out_ptr, sizeof(hand_out_ptr));
    std::memcpy(pm_hand + v3ai::kOffPmOutputBundle + v3ai::kOffBundleAmountsLen, &g_cnt,        sizeof(g_cnt));
    std::memcpy(pm_hand + v3ai::kOffPmOutputBundle + v3ai::kOffBundleBitset,     &iron_bit,     sizeof(uint64_t));
    const void *ch_ptr = comp_hand;
    std::memcpy(pm_hand + v3ai::kOffPmCompiledModsPtr, &ch_ptr, sizeof(ch_ptr));

    const void *steam_in_ptr  = steam_in_amts;
    const void *steam_out_ptr = steam_out_amts;
    const uint64_t coal_tools_bits = (1ULL << 0u) | (1ULL << 2u);
    std::memcpy(pm_steam + v3ai::kOffPmInputBundle  + v3ai::kOffBundleAmountsPtr, &steam_in_ptr,    sizeof(steam_in_ptr));
    std::memcpy(pm_steam + v3ai::kOffPmInputBundle  + v3ai::kOffBundleAmountsLen, &g_cnt,           sizeof(g_cnt));
    std::memcpy(pm_steam + v3ai::kOffPmInputBundle  + v3ai::kOffBundleBitset,     &coal_tools_bits, sizeof(uint64_t));
    std::memcpy(pm_steam + v3ai::kOffPmOutputBundle + v3ai::kOffBundleAmountsPtr, &steam_out_ptr,   sizeof(steam_out_ptr));
    std::memcpy(pm_steam + v3ai::kOffPmOutputBundle + v3ai::kOffBundleAmountsLen, &g_cnt,           sizeof(g_cnt));
    std::memcpy(pm_steam + v3ai::kOffPmOutputBundle + v3ai::kOffBundleBitset,     &iron_bit,        sizeof(uint64_t));
    const void *cs_ptr = comp_steam;
    std::memcpy(pm_steam + v3ai::kOffPmCompiledModsPtr, &cs_ptr, sizeof(cs_ptr));

    const void *cna_ptr = comp_no_auto;
    std::memcpy(pm_no_auto + v3ai::kOffPmCompiledModsPtr, &cna_ptr, sizeof(cna_ptr));

    const void *auto_in_ptr = auto_in_amts;
    const uint64_t tools_bit = (1ULL << 2u);
    std::memcpy(pm_saw_auto + v3ai::kOffPmInputBundle + v3ai::kOffBundleAmountsPtr, &auto_in_ptr, sizeof(auto_in_ptr));
    std::memcpy(pm_saw_auto + v3ai::kOffPmInputBundle + v3ai::kOffBundleAmountsLen, &g_cnt,       sizeof(g_cnt));
    std::memcpy(pm_saw_auto + v3ai::kOffPmInputBundle + v3ai::kOffBundleBitset,     &tools_bit,   sizeof(uint64_t));
    const void *csa_ptr = comp_saw_auto;
    std::memcpy(pm_saw_auto + v3ai::kOffPmCompiledModsPtr, &csa_ptr, sizeof(csa_ptr));

    const void *pb_arr = pms_base;
    const void *pa_arr = pms_auto;
    const int32_t two = 2;
    std::memcpy(pmg_base + v3ai::kOffPmgPmsPtr,   &pb_arr, sizeof(pb_arr));
    std::memcpy(pmg_base + v3ai::kOffPmgPmsCount, &two,    sizeof(int32_t));
    std::memcpy(pmg_auto + v3ai::kOffPmgPmsPtr,   &pa_arr, sizeof(pa_arr));
    std::memcpy(pmg_auto + v3ai::kOffPmgPmsCount, &two,    sizeof(int32_t));

    const void *pmgs_arr = pmg_ptrs;
    std::memcpy(btype_obj + v3ai::kOffBTypePmgsPtr,   &pmgs_arr, sizeof(pmgs_arr));
    std::memcpy(btype_obj + v3ai::kOffBTypePmgsCount, &two,      sizeof(int32_t));

    const void *bt_arr = btype_ptrs;
    const int32_t one = 1;
    std::memcpy(btype_db + v3ai::kOffDbItemsPtr,   &bt_arr, sizeof(bt_arr));
    std::memcpy(btype_db + v3ai::kOffDbItemsCount, &one,    sizeof(int32_t));

    v3ai::clear_pm_catalog(g_offline_test_pm_lut);
    if (!v3ai::rebuild_pm_catalog_snapshot_from_dbs(
            g_st.page_tlb, goods_db, pop_db, btype_db, g_offline_test_pm_lut) ||
        g_offline_test_pm_lut.pm_count != 4u || g_offline_test_pm_lut.pmg_count != 2u) {
        return -1;
    }

    alignas(16) uint8_t country_arg[0x40u] = {0};
    alignas(16) uint8_t bldg_arg[0x100u]   = {0};
    const uint32_t cid = 7u;
    const uint32_t sid = 42u;
    const int32_t  lvl = 10;
    std::memcpy(country_arg + v3ai::kOffArgCountryId,   &cid, sizeof(uint32_t));
    std::memcpy(bldg_arg    + v3ai::kOffArgBldgStateId, &sid, sizeof(uint32_t));
    std::memcpy(bldg_arg    + v3ai::kOffArgBldgStateId + 4u, &lvl, sizeof(int32_t));

    OfflinePmMockEnv env{};
    env.country = {1u, 0u, 0u, 0u, 1u, 0.52f};
    env.state   = {1u, 1u, 0u, 0u, 1.0f, 0.08f, 8000.0f, 20000.0f};
    env.goods[0] = {1u, 1u, {0, 0}, 100.0f, 200.0f, -0.20f}; /* Abundant coal */
    env.goods[1] = {1u, 1u, {0, 0}, 300.0f, 180.0f,  0.48f}; /* Scarce iron (+48%) */
    env.goods[2] = {1u, 1u, {0, 0}, 120.0f, 200.0f, -0.15f}; /* Abundant tools */
    env.goods[3] = {1u, 1u, {0, 0},  10.0f,  20.0f, -0.10f};

    const v3ai::PmSnapshotAdapter adapter{
        &env, &offline_pm_mock_country, &offline_pm_mock_state, &offline_pm_mock_good
    };
    v3ai::PmPolicyParams params = v3ai::default_pm_policy_params();

    int64_t score_box = 1000LL * v3ai::kFixedScale;
    V3MF_HookCall call{};
    call.args[0] = reinterpret_cast<uint64_t>(&score_box);
    call.args[1] = reinterpret_cast<uint64_t>(country_arg);
    call.args[2] = reinterpret_cast<uint64_t>(bldg_arg);
    call.args[3] = reinterpret_cast<uint64_t>(pm_steam);
    call.args[4] = reinterpret_cast<uint64_t>(pmg_base);
    call.args[6] = 1ULL;
    call.args[7] = 0ULL;

    /* 1) UI tooltip (`args[7] != 0`) must leave `score_box` 100% untouched */
    call.args[7] = 0x12345678ULL;
    (void)v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr);
    if (score_box != 1000LL * v3ai::kFixedScale) return -2;
    call.args[7] = 0ULL;

    /* 2) `INT64_MIN` invalid sentinel must remain untouched */
    score_box = INT64_MIN;
    (void)v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr);
    if (score_box != INT64_MIN) return -3;

    /* 3) Healthy upstream inputs + scarce iron output -> Gate D mild output-relief boost (> 1000) */
    score_box = 1000LL * v3ai::kFixedScale;
    const auto d_boost = v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr);
    if (d_boost != v3ai::kPmDecOutputReliefBoost || score_box <= 1000LL * v3ai::kFixedScale) return -4;

    /* 4) Zero coal supply (`sell_orders == 0`) -> Gate A hard shortage crush */
    env.goods[0].sell_orders = 0.0f;
    env.goods[0].price_rel   = 0.75f;
    score_box = 1000LL * v3ai::kFixedScale;
    const auto d_zero = v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr);
    if (d_zero != v3ai::kPmDecSupplyShortageDamp || score_box >= 50LL * v3ai::kFixedScale) return -5;

    /* 5) Negative raw score under shortage must become MORE negative (never inverted toward zero!) */
    score_box = -500LL * v3ai::kFixedScale;
    (void)v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr);
    if (score_box >= -500LL * v3ai::kFixedScale) return -6;

    /* 6) Post-switch shock: AUS/BRZ 10-level mine adding +50 tools demand onto tight 80-unit tool market */
    env.goods[0] = {1u, 1u, {0, 0}, 80.0f, 180.0f, -0.10f};
    env.goods[2] = {1u, 1u, {0, 0}, 78.0f,  80.0f,  0.02f}; /* Pre-switch looks calm (+2%), post-switch = 128/80 -> +45%! */
    score_box = 1000LL * v3ai::kFixedScale;
    const auto d_shock = v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr);
    if (d_shock != v3ai::kPmDecSupplyShortageDamp || score_box >= 150LL * v3ai::kFixedScale) return -7;

    /* 7) Zero engineer qualifications on premodern low-literacy state -> Gate B crush */
    env.goods[2] = {1u, 1u, {0, 0}, 80.0f, 220.0f, -0.20f};
    env.country.is_premodern_law = 1u;
    env.country.literacy         = 0.14f;
    env.state.avail_eng_acad     = 20.0f; /* Needs 500 * 10 = 5000 engineers! */
    score_box = 1000LL * v3ai::kFixedScale;
    const auto d_qual = v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr);
    if (d_qual != v3ai::kPmDecQualShortageDamp || score_box >= 150LL * v3ai::kFixedScale) return -8;

    /* 8) Labor-saving automation in peasant-abundant state (`free_labor=0.35`) with mildly pricey tools (`+0.16`) -> Gate C damp */
    env.country.is_premodern_law = 0u;
    env.country.literacy         = 0.50f;
    env.state.avail_eng_acad     = 9000.0f;
    env.state.avail_all_skilled  = 25000.0f;
    env.state.free_labor_ratio   = 0.35f;
    env.goods[2] = {1u, 1u, {0, 0}, 2200.0f, 2000.0f, 0.16f}; /* Large market: post-switch +0.11 < tight_thresh, triggers Gate C! */
    call.args[3] = reinterpret_cast<uint64_t>(pm_saw_auto);
    call.args[4] = reinterpret_cast<uint64_t>(pmg_auto);
    score_box = 1000LL * v3ai::kFixedScale;
    const auto d_lab = v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr);
    if (d_lab != v3ai::kPmDecLaborSavingDamp || score_box >= 400LL * v3ai::kFixedScale) return -9;

    /* 9) Shadow mode (`write_out_score = false`) & `enable_pm_eval = false` hot toggle */
    score_box = 1000LL * v3ai::kFixedScale;
    (void)v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, false, nullptr);
    if (score_box != 1000LL * v3ai::kFixedScale) return -10;
    params.enable_pm_eval = false;
    if (v3ai::eval_pm_score_with_adapter(&call, g_offline_test_pm_lut, adapter, params, true, true, nullptr) != v3ai::kPmDecUnchanged) {
        return -11;
    }

    return V3MF_OK;
}

/* ============================================================================
 * V3ModFramework Host Entrypoint
 * ============================================================================ */

V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    if (!api || api->api_version < V3MF_API_VERSION) {
        return V3MF_EARG;
    }
    if (!V3MF_HAS(api, hook_safe) || !V3MF_HAS(api, register_command) ||
        !V3MF_HAS(api, image_base) || !V3MF_HAS(api, image_size)) {
        return V3MF_EFAIL;
    }

    std::memset(&g_st, 0, sizeof(g_st));
    g_st.api            = api;
    g_st.host_load_mode = V3MF_HAS(api, load_mode) ? api->load_mode() : 0;
    g_st.mode_override  = -1;
    v3ai::page_tlb_init(g_st.page_tlb);
    v3ai::clear_db_catalog(g_st.db_catalog);
    v3ai::clear_pm_catalog(g_st.pm_catalog);
    v3ai::clear_sim_cache(g_st.sim_cache);
    for (LONG i = 0; i < kConfigSlotCount; ++i) {
        init_default_slot(g_st.slots[i]);
    }
    v3ai::telemetry_init(g_st.telemetry);
    g_st.initialized = true;

    resolve_self_module_dirs(g_st.plugin_dir_utf8, sizeof(g_st.plugin_dir_utf8),
                             g_st.mod_root_utf8, sizeof(g_st.mod_root_utf8));
    if (!g_st.plugin_dir_utf8[0]) return V3MF_EFAIL;
    const char *dirname = g_st.plugin_dir_utf8 + std::strlen(g_st.mod_root_utf8);
    if (_stricmp(dirname, "native\\") != 0 && _stricmp(dirname, "native/") != 0)
        g_st.mod_root_utf8[0] = '\0';

    /* Fail-Closed Engine Anchor Resolution (22 zero-collision 1.15.3 anchors) */
    V3mfAnchor anchors[v3ai::kAncTotalCount];
    if (v3ai::bind_engine_anchors(api, kTag, anchors, g_st.rt) != V3MF_OK) {
        if (V3MF_HAS(api, log)) {
            api->log(V3MF_LOG_ERROR, kTag,
                     "Fail-Closed abort: mandatory 1.15.3 AI anchors failed verification; rolling back cleanly.");
        }
        return V3MF_EFAIL;
    }

    /* Install all 8 zero-collision, zero-RNG `hook_safe` callbacks (host auto-rolls-back on any failure) */
    if (api->hook_safe(g_st.rt.hook_target_eval_building_cand,       nullptr,                    &on_eval_building_cand_post,               nullptr) != V3MF_OK ||
        api->hook_safe(g_st.rt.hook_target_is_budget_healthy,        nullptr,                    &on_is_budget_healthy_post,                nullptr) != V3MF_OK ||
        api->hook_safe(g_st.rt.hook_target_can_queue_prod_building,  nullptr,                    &on_can_queue_prod_building_post,          nullptr) != V3MF_OK ||
        api->hook_safe(g_st.rt.hook_target_eval_construction_sector, nullptr,                    &on_eval_construction_sector_post,         nullptr) != V3MF_OK ||
        api->hook_safe(g_st.rt.hook_target_pred_gold_reserves_frac,  nullptr,                    &on_get_predicted_gold_reserves_frac_post, nullptr) != V3MF_OK ||
        api->hook_safe(g_st.rt.hook_target_eval_pm_score,            nullptr,                    &on_eval_pm_score_post,                    nullptr) != V3MF_OK ||
        api->hook_safe(g_st.rt.hook_target_change_tax_level,         &on_change_tax_level_pre,   nullptr,                                   nullptr) != V3MF_OK ||
        api->hook_safe(g_st.rt.hook_target_pause_construction,       &on_pause_construction_pre, nullptr,                                   nullptr) != V3MF_OK) {
        if (V3MF_HAS(api, log)) {
            api->log(V3MF_LOG_ERROR, kTag, "Fail-Closed abort: one or more Iter 5 hook_safe installations failed.");
        }
        return V3MF_EFAIL;
    }
    g_st.live_hooks_installed = 8u;

    if (g_st.mod_root_utf8[0] != '\0') {
        char on_act_path[kMaxPathBuf];
        std::snprintf(on_act_path, sizeof(on_act_path),
                      "%scommon\\on_actions\\v3ai_telemetry_on_actions.txt", g_st.mod_root_utf8);
        g_st.script_telemetry_linked = file_exists_utf8(on_act_path);
    }

    (void)reload_from_disk(true);

    if (api->register_command("v3ai.status", "Show v3_hist_smart_ai v0.5.0 mode, 8 hooks, fiscal/PM stats & latency", &cmd_v3ai_status, nullptr) != V3MF_OK ||
        api->register_command("v3ai.mode",   "Hot-switch AI mode: vanilla | shadow | planner | neural",               &cmd_v3ai_mode,   nullptr) != V3MF_OK ||
        api->register_command("v3ai.reload", "Hot-reload v3_hist_smart_ai.ini and binary model weights",              &cmd_v3ai_reload, nullptr) != V3MF_OK ||
        api->register_command("v3ai.dump",   "Dump lock-free ring telemetry & pathology/PM histograms",               &cmd_v3ai_dump,   nullptr) != V3MF_OK) {
        if (V3MF_HAS(api, log)) {
            api->log(V3MF_LOG_ERROR, kTag, "Failed to register v3ai.* console commands");
        }
        return V3MF_EFAIL;
    }

    if (V3MF_HAS(api, on_event)) {
        (void)api->on_event(V3MF_EVENT_CONFIG_RELOAD, &on_host_config_reload, nullptr);
        (void)api->on_event(V3MF_EVENT_PROCESS_EXIT,  &on_host_process_exit,  nullptr);
    }

    if (V3MF_HAS(api, register_service)) {
        (void)api->register_service(kServiceName, &kServiceTableV1);
    }

    if (V3MF_HAS(api, log)) {
        const ConfigRead view;
        const RuntimeConfigSlot &cfg = view.get();
        api->log(V3MF_LOG_INFO, kTag,
                 "Initialized v0.5.0 on %s (%s): mode=%s pm_eval=%s hooks=%u data_slots=0x%x govq_len=%u eval=0x%llx budget=0x%llx gold_frac=0x%llx pm=0x%llx q_prod=0x%llx cs=0x%llx tax=0x%llx pause=0x%llx mp_flag=0x%llx",
                 V3MF_HAS(api, game_version) ? api->game_version() : "?",
                 V3MF_HAS(api, game_build_id) ? api->game_build_id() : "?",
                 mode_to_name(get_effective_mode(cfg)),
                 cfg.pm_policy.enable_pm_eval ? "on" : "off",
                 g_st.live_hooks_installed,
                 static_cast<unsigned>(g_st.rt.decoded_data_slots_mask),
                 static_cast<unsigned>(g_st.rt.gov_queue_fn_len),
                 static_cast<unsigned long long>(g_st.rt.hook_eval_building_cand_rva),
                 static_cast<unsigned long long>(g_st.rt.hook_is_budget_healthy_rva),
                 static_cast<unsigned long long>(g_st.rt.hook_pred_gold_reserves_frac_rva),
                 static_cast<unsigned long long>(g_st.rt.hook_eval_pm_score_rva),
                 static_cast<unsigned long long>(g_st.rt.hook_can_queue_prod_building_rva),
                 static_cast<unsigned long long>(g_st.rt.hook_eval_construction_sector_rva),
                 static_cast<unsigned long long>(g_st.rt.hook_change_tax_level_rva),
                 static_cast<unsigned long long>(g_st.rt.hook_pause_construction_rva),
                 static_cast<unsigned long long>(g_st.rt.mp_role_flag_rva));
    }

    return V3MF_OK;
}
