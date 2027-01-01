/*
 * Victoria 3 Historical & Smart AI (v3_hist_smart_ai)
 * Stable C11 / C++20 Shared ABI, Feature Vector Contract & Data Structures
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef V3AI_TYPES_H
#define V3AI_TYPES_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3AI_ABI_VERSION          1u
#define V3AI_FEATURE_DIM          24u
#define V3AI_MAX_FEATURES         32u
#define V3AI_CORE_GOODS_COUNT     8u
#define V3AI_HISTOGRAM_BUCKETS    8u
#define V3AI_WEIGHTS_MAGIC_STR    "V3AI"
#define V3AI_WEIGHTS_MAGIC_U32    0x49413356u /* Little-endian "V3AI" */

/* ---- Runtime Operating Modes ---- */
typedef enum V3AiMode {
    V3AI_MODE_VANILLA = 0, /* 100% pass-through to vanilla score, zero intervention */
    V3AI_MODE_SHADOW  = 1, /* Evaluate & record telemetry in lock-free ring, keep vanilla score */
    V3AI_MODE_PLANNER = 2, /* Explicit economic + historical-institutional planner active */
    V3AI_MODE_NEURAL  = 3  /* Zero-dep SSE2 MLP/GBDT inference active (auto-fallbacks on CRC fail) */
} V3AiMode;

/* ---- Building Archetype Categories (derived from real building definitions, zero TAG hardcoding) ---- */
typedef enum V3AiBuildingCategory {
    V3AI_BLDG_UNKNOWN               = 0,
    V3AI_BLDG_EXTRACTION_MINERAL    = 1,  /* Coal, Iron, Lead, Sulfur, Oil mines */
    V3AI_BLDG_LOGGING_FORESTRY      = 2,  /* Logging camps, Rubber */
    V3AI_BLDG_AGRICULTURE_RURAL     = 3,  /* Farms, Ranches, Plantations, Fishing */
    V3AI_BLDG_LIGHT_MANUFACTURING   = 4,  /* Textiles, Groceries, Furniture, Glass, Paper */
    V3AI_BLDG_TOOLING_WORKSHOP      = 5,  /* Tooling workshops (universal industrial multiplier) */
    V3AI_BLDG_HEAVY_INDUSTRY        = 6,  /* Steel mills, Chemical plants, Explosives, Fertilizer */
    V3AI_BLDG_ADVANCED_MACHINERY    = 7,  /* Motor industries (Engines), Electrics, Munitions, Shipyards */
    V3AI_BLDG_INFRA_RAILWAY         = 8,  /* Railways (infrastructure & transportation) */
    V3AI_BLDG_INFRA_PORT            = 9,  /* Ports (convoys, coastal market access & infrastructure) */
    V3AI_BLDG_GOV_ADMIN             = 10, /* Government administration (bureaucracy & tax capacity) */
    V3AI_BLDG_CONSTRUCTION_SECTOR   = 11, /* Construction sectors */
    V3AI_BLDG_UNIVERSITY_RESEARCH   = 12  /* Universities & Arts */
} V3AiBuildingCategory;

/* ---- Economic System Law Codes (matches common/laws/01_economic_system.txt) ---- */
typedef enum V3AiEconLaw {
    V3AI_ECON_UNKNOWN               = 0,
    V3AI_ECON_TRADITIONALISM        = 1,
    V3AI_ECON_AGRARIANISM           = 2,
    V3AI_ECON_INTERVENTIONISM       = 3,
    V3AI_ECON_LAISSEZ_FAIRE         = 4,
    V3AI_ECON_COMMAND_ECONOMY       = 5,
    V3AI_ECON_COOPERATIVE_OWNERSHIP = 6,
    V3AI_ECON_INDUSTRY_BANNED       = 7,
    V3AI_ECON_EXTRACTION_ECONOMY    = 8
} V3AiEconLaw;

/* ---- Land Reform Law Codes (matches common/laws/01_land_reform.txt + variants) ---- */
typedef enum V3AiLandLaw {
    V3AI_LAND_UNKNOWN               = 0,
    V3AI_LAND_SERFDOM               = 1, /* Includes law_manorialism */
    V3AI_LAND_TENANT_FARMERS        = 2, /* Includes law_latifundias */
    V3AI_LAND_HOMESTEADING          = 3, /* Includes law_peasant_proprietorship */
    V3AI_LAND_COMMERCIALIZED_AGRI   = 4,
    V3AI_LAND_COLLECTIVIZED_AGRI    = 5
} V3AiLandLaw;

/* ---- Ruling Interest Group Bitmask (matches common/script_values/v3ai_telemetry_values.txt) ---- */
#define V3AI_IG_LANDOWNERS          (1u << 0)
#define V3AI_IG_DEVOUT              (1u << 1)
#define V3AI_IG_ARMED_FORCES        (1u << 2)
#define V3AI_IG_RURAL_FOLK          (1u << 3)
#define V3AI_IG_PETTY_BOURGEOISIE   (1u << 4)
#define V3AI_IG_INDUSTRIALISTS      (1u << 5)
#define V3AI_IG_INTELLIGENTSIA      (1u << 6)
#define V3AI_IG_TRADE_UNIONS        (1u << 7)

/* ---- Core 8 Industrial Goods Indices ---- */
typedef enum V3AiCoreGoodIndex {
    V3AI_GOOD_COAL           = 0,
    V3AI_GOOD_IRON           = 1,
    V3AI_GOOD_STEEL          = 2,
    V3AI_GOOD_TOOLS          = 3,
    V3AI_GOOD_WOOD           = 4,
    V3AI_GOOD_ENGINES        = 5,
    V3AI_GOOD_TRANSPORTATION = 6,
    V3AI_GOOD_PAPER          = 7
} V3AiCoreGoodIndex;

/* ---- Decision Attribution Reason Codes (for telemetry & pathology diagnosis) ---- */
typedef enum V3AiReasonCode {
    V3AI_REASON_VANILLA_PASSTHROUGH = 0,
    V3AI_REASON_MP_BYPASS           = 1,
    V3AI_REASON_HUMAN_EXEMPT        = 2,
    V3AI_REASON_FAIL_CLOSED         = 3,
    V3AI_REASON_SHADOW_OBSERVED     = 4,
    V3AI_REASON_PLANNER_BALANCED    = 5,
    V3AI_REASON_BOTTLENECK_RELIEF   = 6,
    V3AI_REASON_EMPTY_FACTORY_VETO  = 7,
    V3AI_REASON_INFRA_EMERGENCY     = 8,
    V3AI_REASON_DEBT_SAFETY_VALVE   = 9,
    V3AI_REASON_HIST_PLAUSIBILITY   = 10,
    V3AI_REASON_NEURAL_MLP          = 11,
    V3AI_REASON_NEURAL_GBDT         = 12
} V3AiReasonCode;

/*
 * Standardized AI Candidate Input Record (POD, ABI-frozen, 128 bytes).
 * Populated either by live engine safe-memory readers or offline Python ctypes simulation.
 * Strictly zero Country TAG fields: differentiation emerges solely from real economic & institutional state.
 */
typedef struct V3AiCandidateInput {
    double   vanilla_score;                     /* +0x00: Engine baseline candidate evaluation score */

    /* Country & Session Gate Flags (+0x08 .. +0x13) */
    uint8_t  mp_role;                           /* +0x08: 0=Singleplayer, 1=MP Client, 2=MP Host */
    uint8_t  is_human_player;                   /* +0x09: 1 if controlled by a human player */
    uint8_t  in_default;                        /* +0x0A: 1 if country is in sovereign debt default */
    uint8_t  is_coastal_country;                /* +0x0B: 1 if country owns at least one coastal state */
    uint8_t  econ_law_code;                     /* +0x0C: V3AiEconLaw (1..8) */
    uint8_t  land_law_code;                     /* +0x0D: V3AiLandLaw (1..5) */
    uint8_t  trade_law_code;                    /* +0x0E: 1=Mercantilism, 2=Protectionism, 3=FreeTrade, 4=Isolationism */
    uint8_t  country_rank_tier;                 /* +0x0F: Rank tier (1=Insignificant .. 7=Great Power) */
    uint16_t gov_ig_mask;                       /* +0x10: Bitmask of V3AI_IG_* currently in government */
    uint16_t building_category;                 /* +0x12: V3AiBuildingCategory (0..12) */

    /* State Flags (+0x14 .. +0x17) */
    uint8_t  state_is_incorporated;             /* +0x14: 1 if target state is incorporated */
    uint8_t  state_is_coastal;                  /* +0x15: 1 if target state has coast */
    uint16_t reserved_u16;                      /* +0x16: Explicit alignment padding (must be 0) */

    /* Country Macro & Fiscal Indicators (+0x18 .. +0x33) */
    float    literacy_rate;                     /* +0x18: [0.0, 1.0] National literacy rate */
    float    scaled_debt_ratio;                 /* +0x1C: [0.0, 1.5] Debt / Credit limit */
    float    interest_to_income_ratio;          /* +0x20: [0.0, 1.0] Weekly interest / Weekly income */
    float    net_treasury_ratio;                /* +0x24: [-1.0, 1.0] Net weekly balance / Weekly income */
    float    cash_reserves_ratio;               /* +0x28: [0.0, 1.0] Gold reserves / Gold limit */
    float    tax_waste_ratio;                   /* +0x2C: [0.0, 1.0] Bureaucracy & state tax waste share */
    float    convoy_deficit_ratio;              /* +0x30: [0.0, 1.0] Convoy shortage ratio */

    /* Target State Labor, Qualifications & Infrastructure (+0x34 .. +0x4F) */
    float    state_available_labor_norm;        /* +0x34: [0.0, 2.0] Available unemployed + mobile peasants / 50k */
    float    state_qualified_labor_ratio;       /* +0x38: [0.0, 1.0] Qualification sufficiency for required jobs */
    float    state_existing_empty_ratio;        /* +0x3C: [0.0, 1.0] Unfilled capacity ratio in existing non-sub buildings */
    float    state_infra_balance_norm;          /* +0x40: [-2.0, 2.0] (infra - usage) / max(usage, 20) */
    float    state_market_access;               /* +0x44: [0.0, 1.0] State market access ratio */
    float    state_local_resource_potential;    /* +0x48: [0.0, 1.0] Remaining mine/forestry/arable potential & bonus */

    /* Candidate Economic & Supply-Chain Signals (+0x4C .. +0x5F) */
    float    expected_roi;                      /* +0x4C: [-1.0, 3.0] Expected profit / construction cost normalized */
    float    output_price_rel;                  /* +0x50: [-0.75, 0.75] Primary output price deviation vs base */
    float    input_shortage_severity;           /* +0x54: [0.0, 1.0] Severity of input good shortages for this PM */
    float    upstream_bottleneck_relief;        /* +0x58: [0.0, 1.0] Direct contribution to relieving market shortages */
    float    reserved_f32;                      /* +0x5C: Explicit alignment padding */

    /* Market Core 8 Industrial Goods Relative Price Signals (+0x60 .. +0x7F) */
    float    core_price_rel[V3AI_CORE_GOODS_COUNT]; /* +0x60: [-0.75, 0.75] coal,iron,steel,tools,wood,engines,transp,paper */
} V3AiCandidateInput;

V3MF_STATIC_ASSERT(sizeof(V3AiCandidateInput) == 128, "V3AiCandidateInput size must be 128 bytes");

/* ---- Tunable Explicit Planner & Historical Modulation Hyperparameters ---- */
typedef struct V3AiPlannerParams {
    float roi_weight;
    float output_price_signal_weight;
    float bottleneck_relief_weight;
    float input_starvation_penalty;
    float qualification_shortage_penalty;
    float existing_empty_factory_penalty;
    float low_labor_pool_penalty;
    float infra_deficit_railway_boost;
    float infra_deficit_port_boost;
    float infra_deficit_factory_penalty;
    float admin_tax_waste_boost;
    float debt_safety_threshold;
    float debt_crisis_penalty;
    float interest_burden_penalty;
    float surplus_construction_boost;
    float min_score_multiplier;
    float max_score_multiplier;

    /* Historical & Institutional Plausibility Coefficients */
    float traditionalism_advanced_damp;
    float serfdom_urban_industry_damp;
    float low_literacy_threshold;
    float low_literacy_advanced_damp;
    float laissez_faire_industry_boost;
    float interventionism_heavy_boost;
    float landowner_agrarian_bias;
    float landowner_heavy_industry_damp;
    float industrialist_chain_boost;
    float intelligentsia_admin_uni_boost;
    float local_resource_endowment_boost;
} V3AiPlannerParams;

/* ---- Binary Model Weights Header ("V3AI", 64 bytes, 16-byte aligned payload start) ---- */
typedef enum V3AiModelType {
    V3AI_MODEL_NONE          = 0,
    V3AI_MODEL_MLP           = 1, /* 2-hidden-layer MLP: input -> H1 (ReLU) -> H2 (ReLU) -> 1 (Linear) */
    V3AI_MODEL_GBDT          = 2, /* Fixed-array GBDT tree ensemble */
    V3AI_MODEL_MLP_RESIDUAL  = 3, /* Planner multiplier + residual_alpha * MLP_out */
    V3AI_MODEL_GBDT_RESIDUAL = 4  /* Planner multiplier + residual_alpha * GBDT_out */
} V3AiModelType;

/* layer_sizes[3] flags for MLP / GBDT */
#define V3AI_WEIGHT_FLAG_HAS_NORM 0x01u /* Payload starts with mean[feature_dim] + inv_std[feature_dim] */

typedef struct V3AiWeightsHeader {
    char     magic[4];        /* +0x00: "V3AI" */
    uint32_t version;         /* +0x04: Format version (= 1) */
    uint32_t model_type;      /* +0x08: V3AiModelType (1..4) */
    uint32_t feature_dim;     /* +0x0C: Input dimension (1..32, standard 24) */
    uint32_t layer_sizes[4];  /* +0x10: MLP:[H1, H2, 1, flags]; GBDT:[num_trees, nodes_per_tree, flags, 0] */
    uint32_t payload_bytes;   /* +0x20: Exact byte length following this 64-byte header */
    uint32_t payload_crc32;   /* +0x24: IEEE 802.3 CRC32 over payload[0..payload_bytes-1] */
    float    output_scale;    /* +0x28: Post-inference scale (0.0f treated as 1.0f) */
    float    output_bias;     /* +0x2C: Post-inference additive bias */
    float    residual_alpha;  /* +0x30: Blending weight for RESIDUAL modes */
    uint32_t reserved[3];     /* +0x34..0x3F: Zeroed padding to 64 bytes */
} V3AiWeightsHeader;

V3MF_STATIC_ASSERT(sizeof(V3AiWeightsHeader) == 64, "V3AiWeightsHeader must be 64 bytes (16-byte aligned)");

/* Compact 16-byte GBDT Node */
typedef struct V3AiGbdtNode {
    int16_t  feature_idx;        /* Feature index [0, feature_dim-1] when is_leaf == 0 */
    int16_t  left_child;         /* Next node index within tree when x[f] <= threshold */
    int16_t  right_child;        /* Next node index within tree when x[f] > threshold */
    uint16_t is_leaf;            /* Non-zero if leaf node */
    float    threshold_or_value; /* Split threshold (internal) or leaf prediction value (leaf) */
    uint32_t reserved;           /* Must be 0 */
} V3AiGbdtNode;

V3MF_STATIC_ASSERT(sizeof(V3AiGbdtNode) == 16, "V3AiGbdtNode must be 16 bytes");

/* ---- Telemetry Snapshot Structure ---- */
typedef struct V3AiTelemetrySummary {
    uint32_t abi_version;
    int32_t  active_mode;
    int32_t  effective_mode;
    int32_t  weights_loaded;
    uint32_t weights_model_type;
    uint32_t weights_crc32;
    uint64_t total_calls;
    uint64_t mp_bypass_calls;
    uint64_t human_exempt_calls;
    uint64_t fail_closed_fallbacks;
    uint64_t shadow_evals;
    uint64_t planner_interventions;
    uint64_t neural_inferences;
    uint64_t empty_factory_vetoes;
    uint64_t bottleneck_boosts;
    uint64_t infra_emergency_boosts;
    uint64_t debt_valve_damps;
    uint64_t hist_plausibility_mods;
    uint64_t total_elapsed_ns;
    uint64_t avg_call_ns;
    uint64_t score_delta_hist[V3AI_HISTOGRAM_BUCKETS];
} V3AiTelemetrySummary;

/* ---- Finite Clamping Helper (NaN-safe, zero UB) ---- */
static inline float v3ai_clampf(float x, float lo, float hi) {
    if (!(x >= lo && x <= hi)) {
        if (x < lo) return lo;
        if (x > hi) return hi;
        return 0.0f; /* NaN fallback */
    }
    return x;
}

/*
 * Deterministic 24-dimensional feature extractor shared identically between
 * C++20 online inference, offline C/C++ unit tests, and Python trainer distillation.
 */
static inline int v3ai_extract_features_inline(const V3AiCandidateInput *in, float *out_f, uint32_t max_dim) {
    if (!in || !out_f || max_dim < V3AI_FEATURE_DIM) {
        return V3MF_EARG;
    }

    const uint16_t cat = in->building_category;
    const float is_heavy_or_adv = (cat == V3AI_BLDG_HEAVY_INDUSTRY || cat == V3AI_BLDG_ADVANCED_MACHINERY) ? 1.0f : 0.0f;
    const float is_extraction   = (cat == V3AI_BLDG_EXTRACTION_MINERAL || cat == V3AI_BLDG_LOGGING_FORESTRY ||
                                   cat == V3AI_BLDG_TOOLING_WORKSHOP) ? 1.0f : 0.0f;
    const float is_infra_admin  = (cat == V3AI_BLDG_INFRA_RAILWAY || cat == V3AI_BLDG_INFRA_PORT ||
                                   cat == V3AI_BLDG_GOV_ADMIN) ? 1.0f : 0.0f;
    const float is_rural_light  = (cat == V3AI_BLDG_AGRICULTURE_RURAL || cat == V3AI_BLDG_LIGHT_MANUFACTURING) ? 1.0f : 0.0f;

    /* Institutional modernization index derived strictly from real active laws (0.0 = feudal/trad, 1.0 = modern) */
    float econ_modernity = 0.5f;
    switch (in->econ_law_code) {
        case V3AI_ECON_TRADITIONALISM:
        case V3AI_ECON_INDUSTRY_BANNED:       econ_modernity = 0.0f; break;
        case V3AI_ECON_EXTRACTION_ECONOMY:    econ_modernity = 0.2f; break;
        case V3AI_ECON_AGRARIANISM:           econ_modernity = 0.4f; break;
        case V3AI_ECON_INTERVENTIONISM:       econ_modernity = 0.8f; break;
        case V3AI_ECON_COMMAND_ECONOMY:
        case V3AI_ECON_COOPERATIVE_OWNERSHIP: econ_modernity = 0.9f; break;
        case V3AI_ECON_LAISSEZ_FAIRE:         econ_modernity = 1.0f; break;
        default:                              econ_modernity = 0.5f; break;
    }

    float land_mobility = 0.5f;
    switch (in->land_law_code) {
        case V3AI_LAND_SERFDOM:             land_mobility = 0.0f; break;
        case V3AI_LAND_TENANT_FARMERS:      land_mobility = 0.4f; break;
        case V3AI_LAND_HOMESTEADING:        land_mobility = 0.8f; break;
        case V3AI_LAND_COMMERCIALIZED_AGRI:
        case V3AI_LAND_COLLECTIVIZED_AGRI:  land_mobility = 1.0f; break;
        default:                            land_mobility = 0.5f; break;
    }

    const float ig_industrial  = ((in->gov_ig_mask & V3AI_IG_INDUSTRIALISTS) != 0u) ? 1.0f : 0.0f;
    const float ig_traditional = ((in->gov_ig_mask & V3AI_IG_LANDOWNERS) != 0u) ? 1.0f : 0.0f;

    /* Core industrial chain shortage aggregate (max of coal, iron, tools, wood positive price deviation) */
    float max_upstream_short = 0.0f;
    const int upstream_idxs[4] = { V3AI_GOOD_COAL, V3AI_GOOD_IRON, V3AI_GOOD_TOOLS, V3AI_GOOD_WOOD };
    for (int i = 0; i < 4; ++i) {
        float pr = v3ai_clampf(in->core_price_rel[upstream_idxs[i]], -0.75f, 0.75f);
        if (pr > max_upstream_short) max_upstream_short = pr;
    }

    out_f[0]  = v3ai_clampf(in->expected_roi, -1.0f, 3.0f);
    out_f[1]  = v3ai_clampf(in->output_price_rel, -0.75f, 0.75f);
    out_f[2]  = v3ai_clampf(in->input_shortage_severity, 0.0f, 1.0f);
    out_f[3]  = v3ai_clampf(in->upstream_bottleneck_relief, 0.0f, 1.0f);
    out_f[4]  = v3ai_clampf(in->state_available_labor_norm, 0.0f, 2.0f);
    out_f[5]  = v3ai_clampf(in->state_qualified_labor_ratio, 0.0f, 1.0f);
    out_f[6]  = v3ai_clampf(in->state_existing_empty_ratio, 0.0f, 1.0f);
    out_f[7]  = v3ai_clampf(in->state_infra_balance_norm, -2.0f, 2.0f);
    out_f[8]  = v3ai_clampf(in->state_market_access, 0.0f, 1.0f);
    out_f[9]  = v3ai_clampf(in->state_local_resource_potential, 0.0f, 1.0f);
    out_f[10] = v3ai_clampf(in->literacy_rate, 0.0f, 1.0f);
    out_f[11] = v3ai_clampf(in->scaled_debt_ratio, 0.0f, 1.5f);
    out_f[12] = v3ai_clampf(in->interest_to_income_ratio, 0.0f, 1.0f);
    out_f[13] = v3ai_clampf(in->net_treasury_ratio, -1.0f, 1.0f);
    out_f[14] = v3ai_clampf(in->cash_reserves_ratio, 0.0f, 1.0f);
    out_f[15] = v3ai_clampf(in->tax_waste_ratio, 0.0f, 1.0f);
    out_f[16] = econ_modernity;
    out_f[17] = land_mobility;
    out_f[18] = ig_industrial - 0.5f * ig_traditional;
    out_f[19] = is_heavy_or_adv;
    out_f[20] = is_extraction;
    out_f[21] = is_infra_admin;
    out_f[22] = is_rural_light;
    out_f[23] = max_upstream_short;

    for (uint32_t k = V3AI_FEATURE_DIM; k < max_dim; ++k) {
        out_f[k] = 0.0f;
    }
    return V3MF_OK;
}

/* ---- Exported C ABI Entrypoints (for offline Python ctypes sim & unit tests) ---- */
V3MF_EXPORT uint32_t v3ai_abi_version(void);
V3MF_EXPORT int      v3ai_set_mode(int mode);
V3MF_EXPORT int      v3ai_get_mode(void);
V3MF_EXPORT int      v3ai_load_ini_text(const char *ini_utf8, size_t len);
V3MF_EXPORT int      v3ai_load_weights_buffer(const void *buf, size_t len);
V3MF_EXPORT int      v3ai_load_weights_file(const char *path_utf8);
V3MF_EXPORT uint32_t v3ai_crc32_compute(const void *data, size_t len);
V3MF_EXPORT int      v3ai_extract_features(const V3AiCandidateInput *input, float *out_features, uint32_t max_features);
V3MF_EXPORT double   v3ai_eval_candidate(const V3AiCandidateInput *input, int32_t *out_reason_code);
V3MF_EXPORT int      v3ai_eval_batch(const V3AiCandidateInput *inputs, size_t count, double *out_scores, int32_t *out_reasons);
V3MF_EXPORT void     v3ai_get_telemetry_summary(V3AiTelemetrySummary *out_summary);
V3MF_EXPORT void     v3ai_reset_telemetry(void);

#ifdef __cplusplus
}
#endif

#endif /* V3AI_TYPES_H */
