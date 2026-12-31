/*
 * Victoria 3 Historical & Smart AI (v3_hist_smart_ai)
 * Zero-Allocation Explicit Economic & Institutional-Historical Planner (Iter 2 v0.3.0)
 *
 * SPDX-License-Identifier: MIT
 *
 * Iter 2 Upgrades (#25 / #26 / #27 / #30 / #32):
 * 1. CMA-ES + Live-1837 Forensics Calibrated Parameters (`roi_weight = 0.7296`, `bottleneck_relief = 2.9476`,
 *    `railway_boost = 3.7115`, `port_boost = 2.3197`, `infra_deficit_factory_penalty = 2.3800`, etc.);
 * 2. Paper bottleneck relief (`V3AI_GOOD_PAPER`) integrated into `chain_relief` (fixes AUS/BEL paper gridlock);
 * 3. Anti-hollow-port & anti-hollow-utility guard (`empty_ratio > 0.45` blocks stacking empty ports like SWE 19%);
 * 4. Construction Sector building-material shortage gate (`max(iron, wood, tools) > 0.25` blocks CS boost,
 *    `> 0.40` dampens CS expansion so existing CP builds iron/wood/tools first — fixes #32 year-1 overheating!);
 * 5. Proactive thin-infrastructure factory damping (`infra_bal < 0.10 || mkt_access < 0.985` — fixes #32 GBR/BRZ).
 */
#ifndef V3AI_PLANNER_HPP
#define V3AI_PLANNER_HPP

#include <cmath>
#include <cstdint>
#include "v3ai_types.h"

namespace v3ai {

inline constexpr V3AiPlannerParams default_planner_params() noexcept {
    V3AiPlannerParams p{};
    p.roi_weight                     = 0.729561f;
    p.output_price_signal_weight     = 1.540000f;
    p.bottleneck_relief_weight       = 3.220000f;
    p.input_starvation_penalty       = 2.640024f;
    p.qualification_shortage_penalty = 2.060474f;
    p.existing_empty_factory_penalty = 4.033201f;
    p.low_labor_pool_penalty         = 2.538890f;
    p.infra_deficit_railway_boost    = 3.711544f;
    p.infra_deficit_port_boost       = 2.550000f;
    p.infra_deficit_factory_penalty  = 2.380000f;
    p.admin_tax_waste_boost          = 1.917785f;
    p.debt_safety_threshold          = 0.573544f;
    p.debt_crisis_penalty            = 2.797659f;
    p.interest_burden_penalty        = 1.670104f;
    p.surplus_construction_boost     = 0.200000f;
    p.min_score_multiplier           = 0.050000f;
    p.max_score_multiplier           = 4.500000f;

    p.traditionalism_advanced_damp   = 0.264057f;
    p.serfdom_urban_industry_damp    = 0.427040f;
    p.low_literacy_threshold         = 0.204200f;
    p.low_literacy_advanced_damp     = 0.356794f;
    p.laissez_faire_industry_boost   = 1.328543f;
    p.interventionism_heavy_boost    = 1.239320f;
    p.landowner_agrarian_bias        = 1.021963f;
    p.landowner_heavy_industry_damp  = 0.744201f;
    p.industrialist_chain_boost      = 1.419599f;
    p.intelligentsia_admin_uni_boost = 1.581289f;
    p.local_resource_endowment_boost = 1.811211f;
    return p;
}

struct PlannerEvalResult {
    float          multiplier;
    V3AiReasonCode primary_reason;
};

inline PlannerEvalResult evaluate_planner_multiplier(
    const V3AiCandidateInput &in,
    const V3AiPlannerParams &p
) noexcept {
    const uint16_t cat       = in.building_category;
    const float roi          = v3ai_clampf(in.expected_roi, -1.0f, 3.0f);
    const float out_price    = v3ai_clampf(in.output_price_rel, -0.75f, 0.75f);
    const float in_short     = v3ai_clampf(in.input_shortage_severity, 0.0f, 1.0f);
    const float relief       = v3ai_clampf(in.upstream_bottleneck_relief, 0.0f, 1.0f);
    const float labor_avail  = v3ai_clampf(in.state_available_labor_norm, 0.0f, 2.0f);
    const float qual_ratio   = v3ai_clampf(in.state_qualified_labor_ratio, 0.0f, 1.0f);
    const float empty_ratio  = v3ai_clampf(in.state_existing_empty_ratio, 0.0f, 1.0f);
    const float infra_bal    = v3ai_clampf(in.state_infra_balance_norm, -2.0f, 2.0f);
    const float mkt_access   = v3ai_clampf(in.state_market_access, 0.0f, 1.0f);
    const float local_res    = v3ai_clampf(in.state_local_resource_potential, 0.0f, 1.0f);
    const float literacy     = v3ai_clampf(in.literacy_rate, 0.0f, 1.0f);
    const float debt_ratio   = v3ai_clampf(in.scaled_debt_ratio, 0.0f, 1.5f);
    const float interest_rat = v3ai_clampf(in.interest_to_income_ratio, 0.0f, 1.0f);
    const float treasury_rat = v3ai_clampf(in.net_treasury_ratio, -1.0f, 1.0f);
    const float cash_rat     = v3ai_clampf(in.cash_reserves_ratio, 0.0f, 1.0f);
    const float tax_waste    = v3ai_clampf(in.tax_waste_ratio, 0.0f, 1.0f);
    const float convoy_def   = v3ai_clampf(in.convoy_deficit_ratio, 0.0f, 1.0f);

    const float coal_p  = v3ai_clampf(in.core_price_rel[V3AI_GOOD_COAL], -0.75f, 0.75f);
    const float iron_p  = v3ai_clampf(in.core_price_rel[V3AI_GOOD_IRON], -0.75f, 0.75f);
    const float tool_p  = v3ai_clampf(in.core_price_rel[V3AI_GOOD_TOOLS], -0.75f, 0.75f);
    const float wood_p  = v3ai_clampf(in.core_price_rel[V3AI_GOOD_WOOD], -0.75f, 0.75f);
    const float paper_p = v3ai_clampf(in.core_price_rel[V3AI_GOOD_PAPER], -0.75f, 0.75f);
    const float max_build_mat_p = (iron_p > wood_p)
                                ? ((iron_p > tool_p) ? iron_p : tool_p)
                                : ((wood_p > tool_p) ? wood_p : tool_p);

    const bool is_public_utility = (cat == V3AI_BLDG_INFRA_RAILWAY ||
                                    cat == V3AI_BLDG_INFRA_PORT ||
                                    cat == V3AI_BLDG_GOV_ADMIN ||
                                    cat == V3AI_BLDG_CONSTRUCTION_SECTOR ||
                                    cat == V3AI_BLDG_UNIVERSITY_RESEARCH);

    float mult = 1.0f;
    V3AiReasonCode reason = V3AI_REASON_PLANNER_BALANCED;
    float strongest_effect = 0.12f;

    /* 1. ROI, Market Price Signal & Unprofitable/Deflation Circuit-Breaker */
    float econ_term = 1.0f + 0.28f * p.roi_weight * roi + 0.40f * p.output_price_signal_weight * out_price;
    econ_term = v3ai_clampf(econ_term, 0.08f, 2.75f);

    if (!is_public_utility) {
        if (roi <= 0.02f || out_price < -0.22f) {
            const float loss_damp = (roi <= -0.05f || out_price < -0.40f) ? 0.06f : 0.10f;
            if (econ_term > loss_damp) {
                econ_term = loss_damp;
            }
            strongest_effect = 1.50f;
            reason = V3AI_REASON_EMPTY_FACTORY_VETO;
        } else if ((cat == V3AI_BLDG_AGRICULTURE_RURAL || cat == V3AI_BLDG_LIGHT_MANUFACTURING) &&
                   out_price > 0.12f && roi > 0.08f) {
            const float sol_boost = 1.0f + 1.45f * out_price + 0.30f * v3ai_clampf(roi, 0.0f, 1.5f);
            econ_term *= sol_boost;
        }
    }
    mult *= econ_term;

    /* 2. Supply-Chain Bottleneck Relief (Coal/Iron/Tools/Wood + Iter-2 Paper #25) vs Upstream Starvation */
    float chain_relief = relief;
    if (cat == V3AI_BLDG_EXTRACTION_MINERAL && out_price > -0.15f) {
        const float pos_ci = ((coal_p > iron_p) ? coal_p : iron_p);
        if (pos_ci > 0.0f && pos_ci * 1.35f > chain_relief) {
            chain_relief = v3ai_clampf(pos_ci * 1.35f, 0.0f, 1.0f);
        }
    } else if (cat == V3AI_BLDG_TOOLING_WORKSHOP && out_price > -0.15f) {
        const float pos_t = (tool_p > 0.0f) ? tool_p : 0.0f;
        if (pos_t * 1.45f > chain_relief) chain_relief = v3ai_clampf(pos_t * 1.45f, 0.0f, 1.0f);
    } else if (cat == V3AI_BLDG_LOGGING_FORESTRY && out_price > -0.15f) {
        const float pos_w = (wood_p > 0.0f) ? wood_p : 0.0f;
        if (pos_w * 1.35f > chain_relief) chain_relief = v3ai_clampf(pos_w * 1.35f, 0.0f, 1.0f);
    } else if (cat == V3AI_BLDG_LIGHT_MANUFACTURING && paper_p > 0.18f && out_price >= paper_p - 0.06f) {
        /* #25 / #30: Paper Mill bottleneck relief to unblock AUS/BEL/USA administrative & research paper starvation */
        const float pr_rel = v3ai_clampf(paper_p * 1.35f, 0.0f, 1.0f);
        if (pr_rel > chain_relief) chain_relief = pr_rel;
    }

    if (chain_relief > 0.10f && cat != V3AI_BLDG_CONSTRUCTION_SECTOR &&
        (is_public_utility || (roi > 0.02f && out_price >= -0.20f))) {
        const float boost = 1.0f + p.bottleneck_relief_weight * chain_relief;
        mult *= boost;
        if ((boost - 1.0f) > strongest_effect) {
            strongest_effect = boost - 1.0f;
            reason = V3AI_REASON_BOTTLENECK_RELIEF;
        }
    }

    if (in_short > 0.12f && cat != V3AI_BLDG_INFRA_RAILWAY && cat != V3AI_BLDG_INFRA_PORT) {
        /* #84: Break tool-mother-machine chicken-and-egg deadlock when tools themselves are scarce (>+22%) */
        const float eff_short = (cat == V3AI_BLDG_TOOLING_WORKSHOP && tool_p > 0.22f && out_price >= 0.18f)
                              ? (in_short * 0.40f) : in_short;
        if (eff_short > 0.10f) {
            const float starv_damp = 1.0f / (1.0f + p.input_starvation_penalty * (eff_short + eff_short * eff_short));
            mult *= starv_damp;
        }
    }

    if (cat == V3AI_BLDG_HEAVY_INDUSTRY && (coal_p > 0.28f || iron_p > 0.28f) && local_res <= 0.50f) {
        const float mineral_gap = ((coal_p > iron_p) ? coal_p : iron_p) - 0.20f;
        mult *= v3ai_clampf(1.0f / (1.0f + 2.80f * mineral_gap), 0.18f, 0.75f);
    }

    /* #32 / #46 / #47: Construction Sector overheating guard (materials > +25% or no real full-balance surplus) */
    if (cat == V3AI_BLDG_CONSTRUCTION_SECTOR) {
        if (max_build_mat_p > 0.40f) {
            mult *= 0.38f;
            if (mult > 0.55f) mult = 0.55f;
        } else if (max_build_mat_p > 0.25f || treasury_rat <= 0.03f) {
            mult *= 0.60f;
            if (mult > 0.85f) mult = 0.85f;
        }
    }

    /* 3. Anti-Empty-Factory, Hollow-Port/Utility Guard (#20/#27) & Qualification Guard */
    if (cat == V3AI_BLDG_INFRA_PORT || cat == V3AI_BLDG_INFRA_RAILWAY || cat == V3AI_BLDG_GOV_ADMIN) {
        /* Prevent stacking hollow ports/railways/admin in states where existing ones are < 55% staffed (e.g. SWE 19% port!) */
        if (empty_ratio > 0.45f) {
            const float hollow_util_damp = v3ai_clampf(1.10f - empty_ratio * 1.15f, 0.18f, 0.60f);
            mult *= hollow_util_damp;
            strongest_effect = 1.40f;
            reason = V3AI_REASON_EMPTY_FACTORY_VETO;
        }
    } else {
        float labor_penalty = 0.0f;
        const bool severe_hollow_state = (empty_ratio >= 0.35f);
        const bool severe_qual_deficit = ((cat == V3AI_BLDG_ADVANCED_MACHINERY ||
                                           cat == V3AI_BLDG_HEAVY_INDUSTRY ||
                                           cat == V3AI_BLDG_UNIVERSITY_RESEARCH) && qual_ratio < 0.30f);
        if (empty_ratio > 0.10f) {
            const float ex = empty_ratio - 0.10f;
            labor_penalty += p.existing_empty_factory_penalty * (ex + 2.8f * ex * ex);
        }
        if (qual_ratio < 0.78f) {
            const float q_gap = 0.78f - qual_ratio;
            const float cat_q_scale = (cat == V3AI_BLDG_ADVANCED_MACHINERY) ? 1.80f
                                    : (cat == V3AI_BLDG_HEAVY_INDUSTRY || cat == V3AI_BLDG_UNIVERSITY_RESEARCH) ? 1.40f
                                    : 0.75f;
            labor_penalty += p.qualification_shortage_penalty * q_gap * cat_q_scale;
        }
        if (labor_avail < 0.35f) {
            const float l_gap = 0.35f - labor_avail;
            labor_penalty += p.low_labor_pool_penalty * (l_gap * 2.4f + l_gap * l_gap * 4.0f);
        }
        if (labor_penalty > 0.05f) {
            float damp = 1.0f / (1.0f + labor_penalty);
            if (severe_hollow_state && severe_qual_deficit) {
                damp *= 0.32f;
                if (mult * damp > 0.24f) {
                    mult = 0.24f / damp;
                }
            }
            mult *= damp;
            if ((damp <= 0.68f || empty_ratio > 0.20f) &&
                ((1.0f - damp) * 2.2f > strongest_effect || (severe_hollow_state && severe_qual_deficit))) {
                strongest_effect = (1.0f - damp) * 2.2f + 0.5f;
                reason = V3AI_REASON_EMPTY_FACTORY_VETO;
            }
        }
    }

    /* 4. Proactive Infrastructure, Market Access, Port Convoys & Early Thin-Infra Damping (#32) */
    const float transp_p = v3ai_clampf(in.core_price_rel[V3AI_GOOD_TRANSPORTATION], -0.75f, 0.75f);
    const bool has_infra_warning = (infra_bal < 0.10f) || (mkt_access < 0.985f);
    const float infra_severity = v3ai_clampf(
        ((infra_bal < 0.10f) ? (0.10f - infra_bal) : 0.0f) +
        ((mkt_access < 0.99f) ? (0.99f - mkt_access) * 3.2f : 0.0f),
        0.0f, 2.5f
    );

    if (cat == V3AI_BLDG_INFRA_RAILWAY) {
        if ((has_infra_warning || transp_p > 0.18f) && empty_ratio <= 0.45f) {
            const float pos_tp = (transp_p > 0.0f) ? transp_p : 0.0f;
            float rail_boost = 1.0f + p.infra_deficit_railway_boost * (0.55f * infra_severity + 0.65f * pos_tp);
            if (mkt_access < 0.96f) {
                rail_boost *= (1.0f + 1.20f * v3ai_clampf(0.96f - mkt_access, 0.0f, 0.50f));
            }
            mult *= rail_boost;
            if ((rail_boost - 1.0f) > strongest_effect) {
                strongest_effect = rail_boost - 1.0f;
                reason = V3AI_REASON_INFRA_EMERGENCY;
            }
        } else if (infra_bal > 0.25f && transp_p <= 0.0f) {
            mult *= 0.22f;
        }
    } else if (cat == V3AI_BLDG_INFRA_PORT && in.state_is_coastal != 0u) {
        if ((convoy_def > 0.06f || (has_infra_warning && infra_severity > 0.10f)) && empty_ratio <= 0.45f) {
            const float port_boost = 1.0f + p.infra_deficit_port_boost * (convoy_def + 0.85f * infra_severity);
            mult *= port_boost;
            if ((port_boost - 1.0f) > strongest_effect) {
                strongest_effect = port_boost - 1.0f;
                reason = V3AI_REASON_INFRA_EMERGENCY;
            }
        } else if (convoy_def <= 0.0f && infra_bal > 0.30f && treasury_rat < 0.0f) {
            mult *= 0.35f;
        }
    } else if (cat == V3AI_BLDG_GOV_ADMIN) {
        const float pos_paper = (paper_p > 0.0f) ? paper_p : 0.0f;
        if (tax_waste > 0.04f && in.state_is_incorporated != 0u && empty_ratio <= 0.45f) {
            const float paper_guard = (pos_paper > 0.55f) ? 0.65f : 1.0f;
            const float adm_boost = 1.0f + p.admin_tax_waste_boost * tax_waste * paper_guard;
            mult *= adm_boost;
            if ((adm_boost - 1.0f) > strongest_effect) {
                strongest_effect = adm_boost - 1.0f;
                reason = V3AI_REASON_INFRA_EMERGENCY;
            }
        } else if (tax_waste <= 0.01f && treasury_rat < -0.05f) {
            mult *= 0.45f;
        }
    } else if (!is_public_utility && has_infra_warning && infra_severity > 0.04f) {
        /* #32: Proactive thin-infrastructure factory damping (prevents GBR/BRZ states from dropping below 80% access) */
        const float inland_scale = (in.state_is_coastal == 0u && infra_bal <= 0.02f) ? 1.35f : 1.0f;
        const float iso_damp = 1.0f / (1.0f + p.infra_deficit_factory_penalty * infra_severity * inland_scale);
        mult *= iso_damp;
    }

    /* 5. Tightened Fiscal Deficit & Sovereign Default Safety Valve + Material-Gated Surplus Boost (#32) */
    const bool fiscal_stress = (in.in_default != 0u) ||
                               (debt_ratio > p.debt_safety_threshold) ||
                               (interest_rat > 0.18f && treasury_rat < -0.06f);
    if (fiscal_stress) {
        const bool high_fiscal_drain = (cat == V3AI_BLDG_CONSTRUCTION_SECTOR ||
                                        cat == V3AI_BLDG_UNIVERSITY_RESEARCH ||
                                        (cat == V3AI_BLDG_GOV_ADMIN && tax_waste < 0.12f));
        const float excess_debt = (debt_ratio > p.debt_safety_threshold)
                                ? (debt_ratio - p.debt_safety_threshold) : 0.0f;
        const float default_pen = (in.in_default != 0u) ? 2.40f : 0.0f;
        const float deficit_pen = (treasury_rat < -0.04f) ? (-treasury_rat * 1.65f) : 0.0f;
        const float stress_mag  = excess_debt * p.debt_crisis_penalty +
                                  interest_rat * p.interest_burden_penalty + default_pen + deficit_pen;
        const float drain_scale = (cat == V3AI_BLDG_CONSTRUCTION_SECTOR) ? 3.10f
                                : (high_fiscal_drain ? 2.00f : 0.55f);
        float fiscal_damp = 1.0f / (1.0f + stress_mag * drain_scale);
        if (cat == V3AI_BLDG_CONSTRUCTION_SECTOR && (in.in_default != 0u || debt_ratio >= 0.72f)) {
            if (mult * fiscal_damp > 0.22f) {
                mult = 0.22f / fiscal_damp;
            }
        }
        mult *= fiscal_damp;
        if ((1.0f - fiscal_damp) * 2.0f > strongest_effect ||
            (high_fiscal_drain && (in.in_default != 0u || debt_ratio >= 0.70f))) {
            strongest_effect = (1.0f - fiscal_damp) * 2.0f + 0.4f;
            reason = V3AI_REASON_DEBT_SAFETY_VALVE;
        }
    } else if (cash_rat > 0.60f && treasury_rat > 0.05f && debt_ratio < 0.12f) {
        if (cat == V3AI_BLDG_EXTRACTION_MINERAL || cat == V3AI_BLDG_TOOLING_WORKSHOP) {
            mult *= (1.0f + p.surplus_construction_boost * cash_rat);
        }
    }

    /* 6. Historical & Institutional Plausibility Layer (Zero Country TAG Hardcoding) */
    float hist_mult = 1.0f;

    if ((cat == V3AI_BLDG_EXTRACTION_MINERAL || cat == V3AI_BLDG_LOGGING_FORESTRY ||
         cat == V3AI_BLDG_AGRICULTURE_RURAL) && local_res > 0.20f) {
        hist_mult *= (1.0f + (p.local_resource_endowment_boost - 1.0f) * local_res);
    }

    if (in.econ_law_code == V3AI_ECON_TRADITIONALISM) {
        if (cat == V3AI_BLDG_ADVANCED_MACHINERY) {
            hist_mult *= p.traditionalism_advanced_damp;
        } else if (cat == V3AI_BLDG_HEAVY_INDUSTRY) {
            hist_mult *= (0.45f + 0.55f * p.traditionalism_advanced_damp);
        } else if (cat == V3AI_BLDG_AGRICULTURE_RURAL || cat == V3AI_BLDG_LOGGING_FORESTRY) {
            hist_mult *= 1.18f;
        }
    } else if (in.econ_law_code == V3AI_ECON_AGRARIANISM) {
        if (cat == V3AI_BLDG_AGRICULTURE_RURAL || cat == V3AI_BLDG_LOGGING_FORESTRY ||
            cat == V3AI_BLDG_LIGHT_MANUFACTURING) {
            hist_mult *= 1.22f;
        } else if (cat == V3AI_BLDG_ADVANCED_MACHINERY && literacy < 0.35f) {
            hist_mult *= 0.72f;
        }
    } else if (in.econ_law_code == V3AI_ECON_LAISSEZ_FAIRE) {
        if (cat == V3AI_BLDG_LIGHT_MANUFACTURING || cat == V3AI_BLDG_TOOLING_WORKSHOP ||
            cat == V3AI_BLDG_HEAVY_INDUSTRY || cat == V3AI_BLDG_ADVANCED_MACHINERY) {
            hist_mult *= p.laissez_faire_industry_boost;
        }
    } else if (in.econ_law_code == V3AI_ECON_INTERVENTIONISM ||
               in.econ_law_code == V3AI_ECON_COMMAND_ECONOMY) {
        if (cat == V3AI_BLDG_EXTRACTION_MINERAL || cat == V3AI_BLDG_HEAVY_INDUSTRY ||
            cat == V3AI_BLDG_INFRA_RAILWAY) {
            hist_mult *= p.interventionism_heavy_boost;
        }
    } else if (in.econ_law_code == V3AI_ECON_INDUSTRY_BANNED ||
               in.econ_law_code == V3AI_ECON_EXTRACTION_ECONOMY) {
        if (cat == V3AI_BLDG_HEAVY_INDUSTRY || cat == V3AI_BLDG_ADVANCED_MACHINERY) {
            hist_mult *= 0.12f;
        }
    }

    if (in.land_law_code == V3AI_LAND_SERFDOM) {
        if (cat == V3AI_BLDG_ADVANCED_MACHINERY || cat == V3AI_BLDG_HEAVY_INDUSTRY) {
            hist_mult *= p.serfdom_urban_industry_damp;
        } else if (cat == V3AI_BLDG_AGRICULTURE_RURAL || cat == V3AI_BLDG_LOGGING_FORESTRY) {
            hist_mult *= 1.12f;
        }
    } else if (in.land_law_code == V3AI_LAND_HOMESTEADING) {
        if (cat == V3AI_BLDG_AGRICULTURE_RURAL || cat == V3AI_BLDG_LOGGING_FORESTRY ||
            cat == V3AI_BLDG_LIGHT_MANUFACTURING) {
            hist_mult *= 1.15f;
        }
    }

    if (literacy < p.low_literacy_threshold && p.low_literacy_threshold > 0.01f) {
        const float lit_ratio = literacy / p.low_literacy_threshold;
        if (cat == V3AI_BLDG_ADVANCED_MACHINERY) {
            const float lit_damp = p.low_literacy_advanced_damp +
                                   (1.0f - p.low_literacy_advanced_damp) * lit_ratio;
            hist_mult *= lit_damp;
        } else if (cat == V3AI_BLDG_HEAVY_INDUSTRY && chain_relief < 0.35f) {
            const float lit_damp = 0.60f + 0.40f * lit_ratio;
            hist_mult *= lit_damp;
        }
    }

    if ((in.gov_ig_mask & V3AI_IG_LANDOWNERS) != 0u && (in.gov_ig_mask & V3AI_IG_INDUSTRIALISTS) == 0u) {
        if (cat == V3AI_BLDG_AGRICULTURE_RURAL) {
            hist_mult *= p.landowner_agrarian_bias;
        } else if (cat == V3AI_BLDG_HEAVY_INDUSTRY || cat == V3AI_BLDG_ADVANCED_MACHINERY) {
            hist_mult *= p.landowner_heavy_industry_damp;
        }
    }
    if ((in.gov_ig_mask & V3AI_IG_INDUSTRIALISTS) != 0u) {
        if (cat == V3AI_BLDG_EXTRACTION_MINERAL || cat == V3AI_BLDG_TOOLING_WORKSHOP ||
            cat == V3AI_BLDG_HEAVY_INDUSTRY || cat == V3AI_BLDG_ADVANCED_MACHINERY ||
            cat == V3AI_BLDG_INFRA_RAILWAY) {
            hist_mult *= p.industrialist_chain_boost;
        }
    }
    if ((in.gov_ig_mask & V3AI_IG_INTELLIGENTSIA) != 0u) {
        if ((cat == V3AI_BLDG_UNIVERSITY_RESEARCH && !fiscal_stress) ||
            (cat == V3AI_BLDG_GOV_ADMIN && tax_waste > 0.04f)) {
            hist_mult *= p.intelligentsia_admin_uni_boost;
        }
    }

    mult *= hist_mult;
    const float hist_dev = std::fabs(hist_mult - 1.0f);
    if (hist_dev > strongest_effect && reason == V3AI_REASON_PLANNER_BALANCED) {
        reason = V3AI_REASON_HIST_PLAUSIBILITY;
    }

    mult = v3ai_clampf(mult, p.min_score_multiplier, p.max_score_multiplier);

    PlannerEvalResult res{};
    res.multiplier     = mult;
    res.primary_reason = reason;
    return res;
}

} // namespace v3ai

#endif /* V3AI_PLANNER_HPP */
