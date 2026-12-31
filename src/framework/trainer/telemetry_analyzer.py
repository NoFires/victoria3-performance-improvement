#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Victoria 3 (1.15.3) AI Telemetry & Five-Pathology Quantitative Diagnostic Analyzer.

Reads annual multi-country snapshots (JSONL / JSON / CSV / Paradox debug.log lines)
and C++ ring-buffer decision telemetry produced by `bench-runner` and `ai-coder`,
and outputs a quantitative report covering five core pathologies:
  1. Core industrial goods (coal, iron, steel, tools, wood, engines, railways, paper)
     extreme shortage frequency & upstream supply-chain root-cause attribution;
  2. Empty-factory rate caused by qualification mismatch vs. labor exhaustion;
  3. Infrastructure deficit, market-access (<100%) state share & railway/port lag;
  4. Fiscal health (interest-to-revenue burden, defaults/bankruptcies, reckless
     deficit expansion, and cash-hoarding idle construction capacity);
  5. Historical differentiation & plausibility audit based strictly on real engine
     institutional/literacy/endowment state (ZERO TAG hardcoding!), classifying five
     structural archetypes and flagging premature serfdom heavy-industrialization
     and global structural homogenization (via Jensen-Shannon Divergence).

Zero heavy external dependencies: Python standard library + NumPy only.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
from collections import defaultdict
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

import numpy as np

# ---------------------------------------------------------------------------
# Constants: Core Industrial Goods & Vic3 1.15.3 Supply-Chain Topology
# ---------------------------------------------------------------------------

CORE_GOODS: Tuple[str, ...] = (
    "coal",
    "iron",
    "steel",
    "tools",
    "wood",
    "engines",
    "railways",
    "paper",
)

GOOD_ALIASES: Dict[str, str] = {
    "coal": "coal",
    "iron": "iron",
    "steel": "steel",
    "tools": "tools",
    "tool": "tools",
    "wood": "wood",
    "hardwood": "wood",
    "lumber": "wood",
    "engines": "engines",
    "engine": "engines",
    "railways": "railways",
    "railway": "railways",
    "transportation": "railways",
    "transport": "railways",
    "paper": "paper",
}

# Directed upstream dependencies: good -> tuple of upstream core inputs required
# to sustain or expand modern production methods in Victoria 3 1.15.3.
UPSTREAM_CHAIN: Dict[str, Tuple[str, ...]] = {
    "wood": ("tools",),
    "coal": ("tools", "wood"),
    "iron": ("tools", "coal"),
    "tools": ("wood", "iron", "steel"),
    "paper": ("wood", "coal"),
    "steel": ("iron", "coal", "tools"),
    "engines": ("steel", "coal", "tools"),
    "railways": ("engines", "coal", "wood"),
}

# Five structural historical archetypes (derived strictly from real state, never TAG)
ARCHETYPE_MARITIME_INDUSTRIAL = "MARITIME_EARLY_INDUSTRIAL"
ARCHETYPE_COAL_IRON_CATCHUP = "HIGH_LIT_COAL_IRON_CATCHUP"
ARCHETYPE_SERF_LAND_EMPIRE = "TRADITIONAL_SERF_LAND_EMPIRE"
ARCHETYPE_NEW_WORLD_FRONTIER = "NEW_WORLD_FRONTIER_RESOURCE"
ARCHETYPE_NICHE_SPECIALIST = "MARKET_NICHE_SPECIALIST"

ALL_ARCHETYPES: Tuple[str, ...] = (
    ARCHETYPE_MARITIME_INDUSTRIAL,
    ARCHETYPE_COAL_IRON_CATCHUP,
    ARCHETYPE_SERF_LAND_EMPIRE,
    ARCHETYPE_NEW_WORLD_FRONTIER,
    ARCHETYPE_NICHE_SPECIALIST,
)

# 5-sector structural composition vector order for JSD homogenization audit:
# [agri_plantation, light_consumer, resource_extraction, heavy_machinery, maritime_trade_infra]
SECTOR_KEYS: Tuple[str, ...] = (
    "agri_plantation",
    "light_consumer",
    "resource_extraction",
    "heavy_machinery",
    "maritime_trade_infra",
)


# ---------------------------------------------------------------------------
# Normalized Data Structures
# ---------------------------------------------------------------------------

@dataclass
class GoodStatus:
    """Normalized market status for a single core industrial good in a country-year."""
    price_rel: float = 0.0        # Relative price deviation in [-0.75, +0.75]
    supply: float = 100.0         # Sell orders
    demand: float = 100.0         # Buy orders
    building_levels: float = 0.0  # Domestic producer building levels
    employment_ratio: float = 1.0 # Average occupancy of domestic producers [0, 1]
    queued_levels: float = 0.0    # Currently queued producer levels


@dataclass
class CountryYearSnapshot:
    """Normalized country-year observation independent of raw log dialect."""
    country_id: str
    year: int
    is_human: bool = False
    # Macro & demographics
    gdp: float = 1.0e6
    population: float = 1.0e6
    sol: float = 10.0
    literacy: float = 0.25             # [0, 1]
    peasant_share: float = 0.50        # [0, 1]
    unemployed_share: float = 0.03     # [0, 1]
    available_labor: float = 1.0e5
    qualified_labor_pool: float = 2.0e4
    arable_land_per_million: float = 30.0
    coastal_state_share: float = 0.30  # [0, 1]
    coal_iron_endowment: float = 0.30  # Normalized [0, 1] local coal+iron potential
    is_customs_union_junior: bool = False
    rank_tier: int = 3                 # 1=Great Power, 2=Major, 3=Minor, 4=Unrecognized/Insignificant
    # Institutional laws (decoded strictly from game state)
    has_serfdom: bool = False
    has_traditionalism: bool = False
    econ_modernity: float = 0.5        # 0.0=traditionalism, 0.5=agrarianism/intervention, 1.0=LF/modern
    trade_openness: float = 0.5        # 0.0=isolationism, 0.5=mercantilism/protectionism, 1.0=free_trade
    # Employment & factories
    total_factory_levels: float = 10.0
    vacant_factory_levels: float = 0.0
    high_tech_vacant_levels: float = 0.0
    labor_exhausted_vacant_levels: float = 0.0
    # Infrastructure & market access
    state_count: int = 4
    low_access_states: int = 0         # Market access < 100% (or < 0.985)
    severe_isolated_states: int = 0    # Market access < 75%
    min_market_access: float = 1.0     # [0, 1]
    mean_market_access: float = 1.0    # [0, 1]
    infra_deficit_ratio: float = 0.0   # max(0, usage-cap)/max(1, cap)
    has_railways_tech: bool = False
    queued_railways: float = 0.0
    queued_ports: float = 0.0
    convoy_balance_ratio: float = 0.1  # (supply - required) / max(1, required)
    # Fiscal & construction
    weekly_revenue: float = 10000.0
    weekly_balance: float = 0.0
    weekly_interest: float = 0.0
    debt_to_credit_ratio: float = 0.0  # [0, 1+]
    gold_reserve_ratio: float = 0.2    # [0, 1+]
    in_default: bool = False
    bankruptcy_declared: bool = False
    construction_points_cap: float = 20.0
    construction_points_used: float = 16.0
    gov_queue_active_levels: float = 2.0
    # Political stability
    radical_share: float = 0.05
    in_civil_war: bool = False
    # Structural composition (5 sectors, need not sum to 1 before normalization)
    sector_levels: Dict[str, float] = field(default_factory=dict)
    # Core goods map
    goods: Dict[str, GoodStatus] = field(default_factory=dict)


@dataclass
class CppDecisionRecord:
    """Optional C++ ring-buffer decision telemetry entry."""
    country_id: str = "UNK"
    year: int = 1836
    mode: str = "shadow"
    candidates_evaluated: int = 0
    interventions: int = 0
    fallback_count: int = 0
    eval_time_us: float = 0.0
    chosen_category: str = ""
    planner_score: float = 0.0
    vanilla_score: float = 0.0


# ---------------------------------------------------------------------------
# Flexible Normalization & Input Loaders
# ---------------------------------------------------------------------------

def _as_float(val: Any, default: float = 0.0) -> float:
    if val is None or val == "":
        return default
    if isinstance(val, bool):
        return 1.0 if val else 0.0
    try:
        f = float(val)
        return f if math.isfinite(f) else default
    except (TypeError, ValueError):
        return default


def _as_int(val: Any, default: int = 0) -> int:
    if val is None or val == "":
        return default
    try:
        return int(float(val))
    except (TypeError, ValueError):
        return default


def _as_bool(val: Any, default: bool = False) -> bool:
    if val is None or val == "":
        return default
    if isinstance(val, bool):
        return val
    if isinstance(val, (int, float)):
        return val != 0
    s = str(val).strip().lower()
    if s in ("1", "true", "yes", "y", "on"):
        return True
    if s in ("0", "false", "no", "n", "off"):
        return False
    return default


def _norm_ratio(val: Any, default: float = 0.0, allow_over_one: bool = False) -> float:
    """Normalize a ratio that may be logged as [0, 1], percentage [0, 100], or 100k fixed-point."""
    raw = _as_float(val, default=float("nan"))
    if math.isnan(raw):
        return default
    if abs(raw) > 1000.0:
        # Engine fixed-point 100000 scale
        raw = raw / 100000.0
    elif abs(raw) > 1.5 and not (allow_over_one and abs(raw) <= 5.0):
        # Percentage 0..100 scale
        raw = raw / 100.0
    if not allow_over_one:
        return max(0.0, min(1.0, raw))
    return max(-1.0, raw)


def _norm_price_rel(val: Any, supply: float, demand: float) -> float:
    """Normalize relative market price deviation into [-0.75, +0.75]."""
    if val is not None and val != "":
        p = _as_float(val, 0.0)
        if abs(p) > 1000.0:
            p = p / 100000.0
        elif abs(p) > 1.5:
            p = p / 100.0
        return max(-0.75, min(0.75, p))
    # Derive Vic3 linear price offset from supply/demand ratio when explicit price_rel omitted
    denom = max(supply, demand, 1.0e-6)
    imbalance = (demand - supply) / denom
    return max(-0.75, min(0.75, 0.75 * imbalance))


def _pick(raw: Dict[str, Any], keys: Sequence[str], default: Any = None) -> Any:
    for k in keys:
        if k in raw and raw[k] is not None and raw[k] != "":
            return raw[k]
    return default


def normalize_country_snapshot(raw: Dict[str, Any]) -> CountryYearSnapshot:
    """Convert an arbitrary JSON/CSV/V3AI_SNAPSHOT row dictionary into a clean CountryYearSnapshot."""
    cid = str(_pick(raw, ("country_id", "country", "tag", "id"), "UNK")).strip()
    raw_date = _pick(raw, ("year", "date_year", "yr", "date"), 1836)
    if isinstance(raw_date, str) and "." in raw_date:
        year = _as_int(raw_date.split(".", 1)[0], 1836)
    else:
        year = _as_int(raw_date, 1836)

    if "ai" in raw and "is_human" not in raw and "is_player" not in raw:
        is_human = (_as_int(raw["ai"], 1) == 0)
    else:
        is_human = _as_bool(_pick(raw, ("is_human", "is_player", "human"), False))

    gdp = max(1.0, _as_float(_pick(raw, ("gdp", "annual_gdp"), 1.0e6), 1.0e6))
    pop = max(1.0, _as_float(_pick(raw, ("population", "pop", "total_pop"), 1.0e6), 1.0e6))
    sol = _as_float(_pick(raw, ("sol", "standard_of_living", "avg_sol"), 10.0), 10.0)
    literacy = _norm_ratio(_pick(raw, ("literacy", "literacy_rate", "lit"), 0.25), 0.25)
    peasant_share = _norm_ratio(_pick(raw, ("peasant_share", "peasants_ratio"), 0.65 if literacy < 0.25 else 0.42), 0.50)
    unemployed_share = _norm_ratio(_pick(raw, ("unemployed_share", "unemployment_rate"), 0.03), 0.03)

    avail_labor = _as_float(
        _pick(raw, ("available_labor", "idle_labor"), pop * (0.25 * peasant_share + unemployed_share)),
        pop * 0.15,
    )
    qual_pool = _as_float(
        _pick(raw, ("qualified_labor_pool", "qualified_pool"), avail_labor * max(0.05, literacy)),
        avail_labor * literacy,
    )
    arable_per_m = _as_float(
        _pick(raw, ("arable_land_per_million", "arable_per_million_pop", "arable_per_capita"), 30.0),
        30.0,
    )
    coastal_share = _norm_ratio(
        _pick(raw, ("coastal_state_share", "coastal_state_ratio", "coastal_ratio", "maritime_share"), 0.30),
        0.30,
    )
    raw_ci = _as_float(_pick(raw, ("coal_iron_endowment", "coal_iron_potential"), 0.30), 0.30)
    if raw_ci > 2.0:
        # Raw mine cap levels (e.g. 40..2712 in real 1.15.3 state_regions) -> normalize to [0, 1]
        coal_iron = min(1.0, raw_ci / 500.0)
    else:
        coal_iron = max(0.0, min(1.0, raw_ci))
    cu_junior = _as_bool(_pick(raw, ("is_customs_union_junior", "is_market_junior", "is_subject_market"), False))

    if "rank_tier" in raw:
        rank_tier = _as_int(raw["rank_tier"], 3)
    elif "is_major_or_gp" in raw:
        rank_tier = 1 if _as_bool(raw["is_major_or_gp"], False) else 3
    elif "rank" in raw or "country_rank" in raw:
        # Vic3 script country_rank: 7=Great Power, 6=Major Power, 4..5=Minor/Unrecognized Major, <=3=Insignificant
        r_val = _as_int(_pick(raw, ("rank", "country_rank"), 3), 3)
        if r_val >= 7:
            rank_tier = 1
        elif r_val >= 5:
            rank_tier = 2
        else:
            rank_tier = max(1, min(4, r_val))
    else:
        rank_tier = 3

    # Laws & institutional decoding (supports both string names and V3AI_SNAPSHOT integer codes)
    land_raw = _pick(raw, ("land_law", "law_land", "land_law_code"), "")
    econ_raw = _pick(raw, ("econ_law", "economic_system", "law_econ", "econ_law_code"), "")
    trade_law = str(_pick(raw, ("trade_law", "law_trade"), "")).strip().lower()

    land_law = str(land_raw).strip().lower()
    econ_law = str(econ_raw).strip().lower()
    land_code = _as_int(land_raw, -1) if land_law.isdigit() else -1
    econ_code = _as_int(econ_raw, -1) if econ_law.isdigit() else -1

    has_serfdom = _as_bool(_pick(raw, ("has_serfdom", "serfdom"), (land_code == 1) or ("serfdom" in land_law) or ("manorial" in land_law)))
    has_trad = _as_bool(_pick(raw, ("has_traditionalism", "traditionalism"), (econ_code in (1, 7)) or ("traditionalism" in econ_law)))

    if "econ_modernity" in raw:
        econ_mod = _norm_ratio(raw["econ_modernity"], 0.5)
    elif econ_code > 0:
        code_map = {1: 0.05, 2: 0.40, 3: 0.80, 4: 1.00, 5: 0.90, 6: 0.90, 7: 0.05, 8: 0.20}
        econ_mod = code_map.get(econ_code, 0.50)
    elif has_trad:
        econ_mod = 0.05
    elif "laissez" in econ_law or "cooperative" in econ_law:
        econ_mod = 0.95
    elif "intervention" in econ_law:
        econ_mod = 0.80
    elif "agrarian" in econ_law or "industry_banned" in econ_law:
        econ_mod = 0.35
    else:
        econ_mod = 0.55

    if "trade_openness" in raw:
        trade_open = _norm_ratio(raw["trade_openness"], 0.5)
    elif "isolation" in trade_law:
        trade_open = 0.05
    elif "free_trade" in trade_law:
        trade_open = 0.95
    elif "protection" in trade_law:
        trade_open = 0.45
    elif "mercantil" in trade_law:
        trade_open = 0.60
    else:
        trade_open = 0.50

    # Factories & vacancies (supports `bldg_lvls` and `empty_lvls` from V3AI_SNAPSHOT)
    tot_fac = max(
        0.0,
        _as_float(
            _pick(raw, ("total_factory_levels", "non_subsistence_levels", "factory_levels", "bldg_lvls"), 10.0),
            10.0,
        ),
    )
    if "vacant_factory_levels" in raw or "empty_lvls" in raw:
        vac_fac = max(0.0, _as_float(_pick(raw, ("vacant_factory_levels", "empty_lvls"), 0.0), 0.0))
    elif any(k in raw for k in ("empty_factory_rate", "empty_factory_ratio", "vacant_ratio")):
        vr = _norm_ratio(_pick(raw, ("empty_factory_rate", "empty_factory_ratio", "vacant_ratio"), 0.0), 0.0)
        vac_fac = tot_fac * vr
    else:
        vac_fac = 0.0

    high_tech_vac = _as_float(
        _pick(raw, ("high_tech_vacant_levels", "qual_mismatch_vacant_levels"), -1.0),
        -1.0,
    )
    labor_exh_vac = _as_float(
        _pick(raw, ("labor_exhausted_vacant_levels", "no_labor_vacant_levels"), -1.0),
        -1.0,
    )
    if high_tech_vac < 0.0 and labor_exh_vac < 0.0:
        # Attribute vacancy based on observed literacy/qualification vs labor pool exhaustion
        if vac_fac > 0.0:
            if literacy < 0.32 and peasant_share > 0.25:
                high_tech_vac = 0.80 * vac_fac
                labor_exh_vac = 0.20 * vac_fac
            elif peasant_share < 0.06 and unemployed_share < 0.02:
                high_tech_vac = 0.20 * vac_fac
                labor_exh_vac = 0.80 * vac_fac
            else:
                qual_ratio = min(1.0, qual_pool / max(1.0, vac_fac * 1500.0))
                high_tech_vac = vac_fac * (1.0 - 0.7 * qual_ratio)
                labor_exh_vac = max(0.0, vac_fac - high_tech_vac)
        else:
            high_tech_vac = 0.0
            labor_exh_vac = 0.0
    else:
        high_tech_vac = max(0.0, high_tech_vac)
        labor_exh_vac = max(0.0, labor_exh_vac)

    # Infrastructure & market access (supports `states`, `low_ma_states`, `market_access_ok_ratio`, `infra_gap`)
    state_cnt = max(1, _as_int(_pick(raw, ("state_count", "num_states", "states"), 10), 10))
    ma_ok_raw = raw.get("market_access_ok_ratio")
    default_ma = _norm_ratio(ma_ok_raw, 1.0) if ma_ok_raw is not None else 1.0
    mean_ma = _norm_ratio(_pick(raw, ("mean_market_access", "market_access", "avg_market_access"), default_ma), default_ma)
    min_ma = _norm_ratio(_pick(raw, ("min_market_access",), mean_ma), mean_ma)

    if "low_access_states" in raw or "low_ma_states" in raw:
        low_ma_states = max(0, min(state_cnt, _as_int(_pick(raw, ("low_access_states", "low_ma_states"), 0), 0)))
        if "mean_market_access" not in raw and low_ma_states > 0:
            mean_ma = max(0.50, 1.0 - 0.25 * (low_ma_states / state_cnt))
    elif "low_access_state_share" in raw:
        low_ma_states = int(round(state_cnt * _norm_ratio(raw["low_access_state_share"], 0.0)))
    elif ma_ok_raw is not None:
        low_ma_states = max(0, min(state_cnt, int(round(state_cnt * (1.0 - default_ma)))))
    else:
        low_ma_states = int(round(state_cnt * max(0.0, min(1.0, (0.995 - mean_ma) * 2.5)))) if mean_ma < 0.995 else 0

    if "severe_isolated_states" in raw:
        sev_ma_states = max(0, min(low_ma_states, _as_int(raw["severe_isolated_states"], 0)))
    else:
        sev_ma_states = 1 if (min_ma < 0.75 and low_ma_states > 0) else 0

    if "infra_deficit_ratio" in raw or "infra_deficit" in raw:
        infra_def = _norm_ratio(_pick(raw, ("infra_deficit_ratio", "infra_deficit"), 0.0), 0.0, allow_over_one=True)
    elif "infra_gap" in raw:
        infra_def = _as_float(raw["infra_gap"], 0.0) / max(20.0, state_cnt * 25.0)
    else:
        infra_def = 0.0
    infra_def = max(0.0, infra_def)
    has_rail = _as_bool(_pick(raw, ("has_railways_tech", "railways_unlocked"), year >= 1848 and literacy >= 0.30))
    q_rail = max(0.0, _as_float(_pick(raw, ("queued_railways", "railway_queue"), 0.0), 0.0))
    q_port = max(0.0, _as_float(_pick(raw, ("queued_ports", "port_queue"), 0.0), 0.0))
    convoy_bal = _as_float(_pick(raw, ("convoy_balance_ratio", "convoy_surplus_ratio"), 0.1), 0.1)

    # Fiscal & construction (supports `debt` and `default` from V3AI_SNAPSHOT)
    rev = max(1.0, _as_float(_pick(raw, ("weekly_revenue", "revenue", "income"), 10000.0), 10000.0))
    bal = _as_float(_pick(raw, ("weekly_balance", "net_balance", "fiscal_balance"), 0.0), 0.0)
    if "weekly_interest" in raw or "interest" in raw:
        interest = max(0.0, _as_float(_pick(raw, ("weekly_interest", "interest"), 0.0), 0.0))
    elif "interest_to_revenue_ratio" in raw or "interest_burden" in raw:
        ib = _pick(raw, ("interest_to_revenue_ratio", "interest_burden"), 0.0)
        interest = rev * max(0.0, _norm_ratio(ib, 0.0, allow_over_one=True))
    else:
        interest = 0.0

    debt_ratio = max(0.0, _norm_ratio(_pick(raw, ("debt_to_credit_ratio", "debt_ratio", "debt"), 0.0), 0.0, allow_over_one=True))
    gold_ratio = max(0.0, _norm_ratio(_pick(raw, ("gold_reserve_ratio", "cash_reserve_ratio"), 0.2), 0.2, allow_over_one=True))
    in_default = _as_bool(_pick(raw, ("in_default", "is_defaulting", "default"), False))
    bankrupt = _as_bool(_pick(raw, ("bankruptcy_declared", "is_bankrupt"), False))

    cp_cap = max(0.0, _as_float(_pick(raw, ("construction_points_cap", "construction_cap", "cp_cap"), 20.0), 20.0))
    if "construction_points_used" in raw or "cp_used" in raw:
        cp_used = max(0.0, _as_float(_pick(raw, ("construction_points_used", "cp_used"), cp_cap * 0.8), cp_cap * 0.8))
    elif "construction_utilization" in raw:
        cp_used = cp_cap * _norm_ratio(raw["construction_utilization"], 0.8)
    else:
        cp_used = cp_cap * 0.8
    gov_q = max(0.0, _as_float(_pick(raw, ("gov_queue_active_levels", "gov_construction_queue"), 2.0), 2.0))

    radicals = _norm_ratio(_pick(raw, ("radical_share", "radicals_ratio"), 0.05), 0.05)
    civil_war = _as_bool(_pick(raw, ("in_civil_war", "civil_war", "revolution_active"), False))

    # Sector structural composition (supports 5-key `sector_levels` or 4-key `sector_shares` from eval_harness)
    raw_sectors = raw.get("sector_levels") or raw.get("sectors") or {}
    sector_levels: Dict[str, float] = {}
    for sk in SECTOR_KEYS:
        if isinstance(raw_sectors, dict) and sk in raw_sectors:
            sector_levels[sk] = max(0.0, _as_float(raw_sectors[sk], 0.0))
        else:
            flat_val = _pick(raw, (f"sector_{sk}", sk), None)
            if flat_val is not None:
                sector_levels[sk] = max(0.0, _as_float(flat_val, 0.0))

    raw_sec_shares = raw.get("sector_shares") or raw.get("sector_mix")
    if sum(sector_levels.values()) <= 1.0e-6 and isinstance(raw_sec_shares, dict):
        sh_heavy = max(0.0, _as_float(raw_sec_shares.get("heavy", 0.0), 0.0))
        sh_base = max(0.0, _as_float(raw_sec_shares.get("base_resource", 0.0), 0.0))
        sh_la = max(0.0, _as_float(raw_sec_shares.get("light_agro", 0.0), 0.0))
        sh_inf = max(0.0, _as_float(raw_sec_shares.get("infra_gov", 0.0), 0.0))
        agr_split = min(0.85, max(0.20, peasant_share))
        sector_levels = {
            "agri_plantation": sh_la * agr_split * 100.0,
            "light_consumer": sh_la * (1.0 - agr_split) * 100.0,
            "resource_extraction": sh_base * 100.0,
            "heavy_machinery": sh_heavy * 100.0,
            "maritime_trade_infra": sh_inf * 100.0,
        }

    # Core industrial goods parsing (supports nested `goods` or `core_good_shortages` or flat columns)
    goods_map: Dict[str, GoodStatus] = {}
    nested_goods = raw.get("goods") if isinstance(raw.get("goods"), dict) else raw.get("core_good_shortages")
    if isinstance(nested_goods, dict):
        for raw_gname, gpayload in nested_goods.items():
            canon = GOOD_ALIASES.get(str(raw_gname).strip().lower())
            if not canon:
                continue
            if isinstance(gpayload, dict):
                sup = max(0.0, _as_float(_pick(gpayload, ("supply", "sell_orders"), 100.0), 100.0))
                dem = max(0.0, _as_float(_pick(gpayload, ("demand", "buy_orders"), 100.0), 100.0))
                prel = _norm_price_rel(_pick(gpayload, ("price_rel", "price_deviation", "rel_price"), None), sup, dem)
                blev = max(0.0, _as_float(_pick(gpayload, ("building_levels", "levels"), 0.0), 0.0))
                emp = _norm_ratio(_pick(gpayload, ("employment_ratio", "occupancy"), 1.0), 1.0)
                qlev = max(0.0, _as_float(_pick(gpayload, ("queued_levels", "queued"), 0.0), 0.0))
                goods_map[canon] = GoodStatus(
                    price_rel=prel,
                    supply=sup,
                    demand=dem,
                    building_levels=blev,
                    employment_ratio=emp,
                    queued_levels=qlev,
                )
            else:
                # Scalar shorthand = relative price deviation
                prel = _norm_price_rel(gpayload, 100.0, 100.0)
                goods_map[canon] = GoodStatus(price_rel=prel)

    # Decode `short_mask` and `pricier_mask` bitmasks from V3AI_SNAPSHOT Paradox script telemetry
    # bit 0..7 -> coal, iron, steel, tools, wood, engines, railways(transportation), paper
    if "short_mask" in raw or "pricier_mask" in raw:
        s_mask = _as_int(raw.get("short_mask", 0), 0)
        p_mask = _as_int(raw.get("pricier_mask", 0), 0)
        for bit_idx, g in enumerate(CORE_GOODS):
            if g in goods_map:
                continue
            is_short = ((s_mask >> bit_idx) & 1) != 0
            is_pricier = ((p_mask >> bit_idx) & 1) != 0
            if is_short:
                goods_map[g] = GoodStatus(price_rel=0.72, supply=40.0, demand=160.0)
            elif is_pricier:
                goods_map[g] = GoodStatus(price_rel=0.45, supply=70.0, demand=120.0)
            else:
                goods_map[g] = GoodStatus(price_rel=0.05, supply=100.0, demand=105.0)

    for g in CORE_GOODS:
        if g in goods_map:
            continue
        flat_price = _pick(raw, (f"price_{g}", f"good_{g}_price_rel", f"{g}_price_rel"), None)
        flat_sup = _pick(raw, (f"supply_{g}", f"{g}_supply"), None)
        flat_dem = _pick(raw, (f"demand_{g}", f"{g}_demand"), None)
        flat_short = _pick(raw, (f"shortage_{g}", f"{g}_shortage"), None)
        if any(x is not None for x in (flat_price, flat_sup, flat_dem, flat_short)):
            sup = max(0.0, _as_float(flat_sup, 100.0))
            dem = max(0.0, _as_float(flat_dem, 100.0))
            if flat_price is not None:
                prel = _norm_price_rel(flat_price, sup, dem)
            elif _as_bool(flat_short, False):
                prel = 0.68
                dem = max(dem, sup * 2.0)
            else:
                prel = _norm_price_rel(None, sup, dem)
            blev = max(0.0, _as_float(_pick(raw, (f"levels_{g}", f"{g}_levels"), 0.0), 0.0))
            emp = _norm_ratio(_pick(raw, (f"emp_{g}", f"{g}_employment_ratio"), 1.0), 1.0)
            qlev = max(0.0, _as_float(_pick(raw, (f"queued_{g}", f"{g}_queued"), 0.0), 0.0))
            goods_map[g] = GoodStatus(
                price_rel=prel,
                supply=sup,
                demand=dem,
                building_levels=blev,
                employment_ratio=emp,
                queued_levels=qlev,
            )

    # Fallback synthesis of 5-sector structure from goods/macro if explicit sectors absent
    if sum(sector_levels.values()) <= 1.0e-6:
        heavy = (
            goods_map.get("steel", GoodStatus()).building_levels
            + goods_map.get("engines", GoodStatus()).building_levels * 1.5
        )
        extract = (
            goods_map.get("coal", GoodStatus()).building_levels
            + goods_map.get("iron", GoodStatus()).building_levels
            + goods_map.get("wood", GoodStatus()).building_levels
        )
        maritime = q_port * 2.0 + coastal_share * max(1.0, tot_fac * 0.15)
        agri = max(1.0, peasant_share * 20.0)
        light = max(1.0, tot_fac - heavy - extract * 0.5)
        sector_levels = {
            "agri_plantation": agri,
            "light_consumer": light,
            "resource_extraction": max(0.5, extract),
            "heavy_machinery": max(0.0, heavy),
            "maritime_trade_infra": max(0.2, maritime),
        }

    return CountryYearSnapshot(
        country_id=cid,
        year=year,
        is_human=is_human,
        gdp=gdp,
        population=pop,
        sol=sol,
        literacy=literacy,
        peasant_share=peasant_share,
        unemployed_share=unemployed_share,
        available_labor=avail_labor,
        qualified_labor_pool=qual_pool,
        arable_land_per_million=arable_per_m,
        coastal_state_share=coastal_share,
        coal_iron_endowment=coal_iron,
        is_customs_union_junior=cu_junior,
        rank_tier=rank_tier,
        has_serfdom=has_serfdom,
        has_traditionalism=has_trad,
        econ_modernity=econ_mod,
        trade_openness=trade_open,
        total_factory_levels=tot_fac,
        vacant_factory_levels=vac_fac,
        high_tech_vacant_levels=high_tech_vac,
        labor_exhausted_vacant_levels=labor_exh_vac,
        state_count=state_cnt,
        low_access_states=low_ma_states,
        severe_isolated_states=sev_ma_states,
        min_market_access=min_ma,
        mean_market_access=mean_ma,
        infra_deficit_ratio=infra_def,
        has_railways_tech=has_rail,
        queued_railways=q_rail,
        queued_ports=q_port,
        convoy_balance_ratio=convoy_bal,
        weekly_revenue=rev,
        weekly_balance=bal,
        weekly_interest=interest,
        debt_to_credit_ratio=debt_ratio,
        gold_reserve_ratio=gold_ratio,
        in_default=in_default,
        bankruptcy_declared=bankrupt,
        construction_points_cap=cp_cap,
        construction_points_used=cp_used,
        gov_queue_active_levels=gov_q,
        radical_share=radicals,
        in_civil_war=civil_war,
        sector_levels=sector_levels,
        goods=goods_map,
    )


def normalize_cpp_record(raw: Dict[str, Any]) -> CppDecisionRecord:
    return CppDecisionRecord(
        country_id=str(_pick(raw, ("country_id", "country", "tag"), "UNK")),
        year=_as_int(_pick(raw, ("year", "yr"), 1836), 1836),
        mode=str(_pick(raw, ("mode", "ai_mode"), "shadow")),
        candidates_evaluated=_as_int(_pick(raw, ("candidates_evaluated", "calls", "eval_calls"), 0), 0),
        interventions=_as_int(_pick(raw, ("interventions", "override_count"), 0), 0),
        fallback_count=_as_int(_pick(raw, ("fallback_count", "fallbacks"), 0), 0),
        eval_time_us=_as_float(_pick(raw, ("eval_time_us", "latency_us"), 0.0), 0.0),
        chosen_category=str(_pick(raw, ("chosen_category", "building_group"), "")),
        planner_score=_as_float(_pick(raw, ("planner_score", "custom_score"), 0.0), 0.0),
        vanilla_score=_as_float(_pick(raw, ("vanilla_score", "native_score"), 0.0), 0.0),
    )


def load_telemetry_inputs(paths: Sequence[Path]) -> Tuple[List[CountryYearSnapshot], List[CppDecisionRecord]]:
    """Load snapshots and optional C++ ring-buffer telemetry from JSONL, JSON, CSV, or log files."""
    snapshots: List[CountryYearSnapshot] = []
    cpp_records: List[CppDecisionRecord] = []

    for p in paths:
        path = Path(p)
        if not path.exists():
            raise FileNotFoundError(f"Telemetry input file not found: {path}")
        suffix = path.suffix.lower()
        text = path.read_text(encoding="utf-8-sig")

        if suffix == ".csv":
            reader = csv.DictReader(text.splitlines())
            for row in reader:
                if row.get("record_type") == "cpp_decision":
                    cpp_records.append(normalize_cpp_record(row))
                else:
                    snapshots.append(normalize_country_snapshot(row))
        elif suffix == ".json":
            payload = json.loads(text)
            if isinstance(payload, list):
                for item in payload:
                    if isinstance(item, dict):
                        if item.get("record_type") == "cpp_decision" or "candidates_evaluated" in item:
                            cpp_records.append(normalize_cpp_record(item))
                        else:
                            snapshots.append(normalize_country_snapshot(item))
            elif isinstance(payload, dict):
                for item in payload.get("snapshots", []):
                    snapshots.append(normalize_country_snapshot(item))
                for item in payload.get("cpp_telemetry", []):
                    cpp_records.append(normalize_cpp_record(item))
        else:
            # JSONL or Paradox debug.log containing `[V3AI_SNAP] {...}` or `V3AI_TELEM|k=v|...`
            for raw_line in text.splitlines():
                line = raw_line.strip()
                if not line:
                    continue
                if "[V3AI_SNAP]" in line:
                    json_part = line.split("[V3AI_SNAP]", 1)[1].strip()
                    obj = json.loads(json_part)
                    snapshots.append(normalize_country_snapshot(obj))
                elif "[V3AI_CPP]" in line:
                    json_part = line.split("[V3AI_CPP]", 1)[1].strip()
                    obj = json.loads(json_part)
                    cpp_records.append(normalize_cpp_record(obj))
                elif "V3AI_SNAPSHOT|" in line or "V3AI_TELEM|" in line:
                    marker = "V3AI_SNAPSHOT|" if "V3AI_SNAPSHOT|" in line else "V3AI_TELEM|"
                    kv_part = line.split(marker, 1)[1].strip().rstrip('"')
                    kv: Dict[str, Any] = {}
                    for token in kv_part.split("|"):
                        if "=" in token:
                            k, v = token.split("=", 1)
                            kv[k.strip()] = v.strip()
                    snapshots.append(normalize_country_snapshot(kv))
                elif line.startswith("{") and line.endswith("}"):
                    obj = json.loads(line)
                    if obj.get("record_type") == "cpp_decision" or (
                        "candidates_evaluated" in obj and "gdp" not in obj
                    ):
                        cpp_records.append(normalize_cpp_record(obj))
                    else:
                        snapshots.append(normalize_country_snapshot(obj))

    return snapshots, cpp_records


# ---------------------------------------------------------------------------
# Archetype Classification (Strictly State-Driven, ZERO TAG Cheating)
# ---------------------------------------------------------------------------

def classify_historical_archetype(snap: CountryYearSnapshot) -> str:
    """
    Classify a country into one of the five historical structural archetypes
    using ONLY observable institutional, demographic, literacy, and geographic/resource
    endowment variables. Country TAG / ID is completely ignored.
    """
    # 1. Traditional / Serf large land agrarian empire:
    #    Serfdom or Traditionalism active + low literacy + massive peasant agrarian base.
    if (
        (snap.has_serfdom or snap.has_traditionalism)
        and snap.literacy < 0.32
        and snap.peasant_share >= 0.58
        and snap.population >= 1.2e7
    ):
        return ARCHETYPE_SERF_LAND_EMPIRE

    # 2. Small/medium market niche specialist or customs-union junior partner:
    if snap.is_customs_union_junior or (snap.population < 8.5e6 and snap.rank_tier >= 3):
        return ARCHETYPE_NICHE_SPECIALIST

    # 3. New World frontier / high land-per-capita migration & resource expansion state:
    if (
        not snap.has_serfdom
        and not snap.has_traditionalism
        and snap.arable_land_per_million >= 75.0
    ):
        return ARCHETYPE_NEW_WORLD_FRONTIER

    # 4. Maritime colonial & early industrial power:
    if (
        not snap.has_serfdom
        and snap.econ_modernity >= 0.55
        and snap.coastal_state_share >= 0.45
        and (snap.literacy >= 0.42 or snap.trade_openness >= 0.60)
        and snap.rank_tier <= 2
    ):
        return ARCHETYPE_MARITIME_INDUSTRIAL

    # 5. High-literacy coal/iron continental catch-up power:
    if (
        not snap.has_serfdom
        and snap.literacy >= 0.48
        and snap.coal_iron_endowment >= 0.45
    ):
        return ARCHETYPE_COAL_IRON_CATCHUP

    # Fallback assignment by dominant real endowment distance
    if snap.has_serfdom or (snap.has_traditionalism and snap.literacy < 0.35):
        return ARCHETYPE_SERF_LAND_EMPIRE
    if snap.coastal_state_share >= 0.55 and snap.trade_openness >= 0.55:
        return ARCHETYPE_MARITIME_INDUSTRIAL
    if snap.arable_land_per_million >= 55.0:
        return ARCHETYPE_NEW_WORLD_FRONTIER
    if snap.coal_iron_endowment >= 0.40 and snap.literacy >= 0.38:
        return ARCHETYPE_COAL_IRON_CATCHUP
    return ARCHETYPE_NICHE_SPECIALIST


def _cosine_similarity(p: np.ndarray, q: np.ndarray) -> float:
    denom = float(np.linalg.norm(p) * np.linalg.norm(q))
    if denom <= 1.0e-12:
        return 1.0
    return max(0.0, min(1.0, float(np.dot(p, q)) / denom))


def _jensen_shannon_divergence(p: np.ndarray, q: np.ndarray) -> float:
    """Symmetric Jensen-Shannon Divergence in [0, ln(2)] normalized to [0, 1]."""
    eps = 1.0e-12
    p_norm = np.maximum(p, eps)
    p_norm = p_norm / np.sum(p_norm)
    q_norm = np.maximum(q, eps)
    q_norm = q_norm / np.sum(q_norm)
    m = 0.5 * (p_norm + q_norm)
    kl_pm = float(np.sum(p_norm * np.log(p_norm / m)))
    kl_qm = float(np.sum(q_norm * np.log(q_norm / m)))
    jsd = 0.5 * (kl_pm + kl_qm) / math.log(2.0)
    return max(0.0, min(1.0, jsd))


# ---------------------------------------------------------------------------
# Five-Pathology Diagnostic Engine
# ---------------------------------------------------------------------------

def _is_extreme_shortage(gs: GoodStatus) -> bool:
    sd_ratio = gs.supply / max(gs.demand, 1.0e-6) if gs.demand > 1.0e-6 else 1.0
    return gs.price_rel >= 0.58 or (gs.demand > 5.0 and sd_ratio < 0.55)


def _is_tight_supply(gs: GoodStatus) -> bool:
    sd_ratio = gs.supply / max(gs.demand, 1.0e-6) if gs.demand > 1.0e-6 else 1.0
    return gs.price_rel >= 0.35 or (gs.demand > 5.0 and sd_ratio < 0.75)


def analyze_telemetry(
    snapshots: Sequence[CountryYearSnapshot],
    cpp_records: Optional[Sequence[CppDecisionRecord]] = None,
    exclude_humans: bool = True,
) -> Dict[str, Any]:
    """
    Execute the complete 5-pathology diagnostic suite and return a structured
    JSON-serializable report dictionary including SmartnessScore, HistoryScore,
    and actionable hyperparameter adjustment priors.
    """
    active = [s for s in snapshots if not (exclude_humans and s.is_human)]
    if not active:
        raise ValueError("No AI country snapshots available for telemetry analysis.")

    active.sort(key=lambda x: (x.country_id, x.year))
    n_obs = len(active)
    by_country: Dict[str, List[CountryYearSnapshot]] = defaultdict(list)
    for s in active:
        by_country[s.country_id].append(s)

    # -----------------------------------------------------------------------
    # Pathology 1: Core Industrial Goods Shortage & Supply-Chain Root-Cause
    # -----------------------------------------------------------------------
    good_extreme_counts: Dict[str, int] = {g: 0 for g in CORE_GOODS}
    good_tight_counts: Dict[str, int] = {g: 0 for g in CORE_GOODS}
    good_peak_price: Dict[str, float] = {g: -0.75 for g in CORE_GOODS}
    broken_chain_edges: Dict[str, int] = defaultdict(int)
    root_cause_counts: Dict[str, int] = {
        "UPSTREAM_INPUT_STARVATION": 0,
        "EMPTY_PRODUCER_FACTORY": 0,
        "MARKET_ACCESS_ISOLATION": 0,
        "UNQUEUED_CAPACITY_UNDERBUILD": 0,
        "IN_PROGRESS_CONSTRUCTION_LAG": 0,
    }

    total_good_obs = 0
    total_extreme_events = 0

    for s in active:
        for g in CORE_GOODS:
            gs = s.goods.get(g)
            if gs is None:
                continue
            total_good_obs += 1
            if gs.price_rel > good_peak_price[g]:
                good_peak_price[g] = gs.price_rel
            if _is_tight_supply(gs):
                good_tight_counts[g] += 1
            if _is_extreme_shortage(gs):
                good_extreme_counts[g] += 1
                total_extreme_events += 1

                # Trace upstream dependencies in UPSTREAM_CHAIN
                upstream_starved = []
                for up_g in UPSTREAM_CHAIN.get(g, ()):
                    up_gs = s.goods.get(up_g)
                    if up_gs is not None and _is_tight_supply(up_gs):
                        upstream_starved.append(up_g)
                        broken_chain_edges[f"{up_g} -> {g}"] += 1

                if upstream_starved:
                    root_cause_counts["UPSTREAM_INPUT_STARVATION"] += 1
                elif gs.building_levels >= 1.0 and gs.employment_ratio < 0.55:
                    root_cause_counts["EMPTY_PRODUCER_FACTORY"] += 1
                elif s.mean_market_access < 0.85 or s.severe_isolated_states > 0:
                    root_cause_counts["MARKET_ACCESS_ISOLATION"] += 1
                elif gs.queued_levels <= 0.0:
                    root_cause_counts["UNQUEUED_CAPACITY_UNDERBUILD"] += 1
                else:
                    root_cause_counts["IN_PROGRESS_CONSTRUCTION_LAG"] += 1

    extreme_shortage_rate = total_extreme_events / max(1, total_good_obs)
    per_good_report: Dict[str, Any] = {}
    for g in CORE_GOODS:
        per_good_report[g] = {
            "extreme_shortage_count": good_extreme_counts[g],
            "extreme_shortage_freq": round(good_extreme_counts[g] / max(1, n_obs), 4),
            "tight_supply_freq": round(good_tight_counts[g] / max(1, n_obs), 4),
            "peak_price_rel": round(max(-0.75, good_peak_price[g]), 4),
        }

    top_broken_chains = sorted(
        [{"edge": k, "count": v} for k, v in broken_chain_edges.items()],
        key=lambda item: (-item["count"], item["edge"]),
    )

    pathology_1 = {
        "total_good_observations": total_good_obs,
        "total_extreme_shortages": total_extreme_events,
        "overall_extreme_shortage_rate": round(extreme_shortage_rate, 4),
        "per_good": per_good_report,
        "root_cause_attribution": root_cause_counts,
        "top_broken_supply_chains": top_broken_chains[:16],
    }

    # -----------------------------------------------------------------------
    # Pathology 2: Recruitment & Qualification Mismatch Empty-Factory Rate
    # -----------------------------------------------------------------------
    sum_factory_levels = sum(s.total_factory_levels for s in active)
    sum_vacant_levels = sum(s.vacant_factory_levels for s in active)
    sum_qual_vacant = sum(s.high_tech_vacant_levels for s in active)
    sum_labor_vacant = sum(s.labor_exhausted_vacant_levels for s in active)

    weighted_empty_rate = sum_vacant_levels / max(1.0, sum_factory_levels)
    qual_mismatch_share = sum_qual_vacant / max(1.0e-6, sum_vacant_levels) if sum_vacant_levels > 0 else 0.0
    labor_exhaust_share = sum_labor_vacant / max(1.0e-6, sum_vacant_levels) if sum_vacant_levels > 0 else 0.0

    severe_empty_obs = [
        {"country_id": s.country_id, "year": s.year, "empty_rate": round(s.vacant_factory_levels / max(1.0, s.total_factory_levels), 4), "literacy": round(s.literacy, 3)}
        for s in active
        if s.total_factory_levels >= 5.0 and (s.vacant_factory_levels / s.total_factory_levels) >= 0.25
    ]

    pathology_2 = {
        "weighted_empty_factory_rate": round(weighted_empty_rate, 4),
        "total_factory_levels_observed": round(sum_factory_levels, 1),
        "total_vacant_levels_observed": round(sum_vacant_levels, 1),
        "qualification_mismatch_vacancy_share": round(min(1.0, qual_mismatch_share), 4),
        "labor_exhaustion_vacancy_share": round(min(1.0, labor_exhaust_share), 4),
        "estimated_wasted_construction_points": round(sum_vacant_levels * 450.0 / max(1, len(by_country)), 1),
        "severe_empty_incidents_count": len(severe_empty_obs),
        "worst_incidents": sorted(severe_empty_obs, key=lambda x: x["empty_rate"], reverse=True)[:5],
    }

    # -----------------------------------------------------------------------
    # Pathology 3: Infrastructure Deficit, Market Access (<100%) & Port/Rail Lag
    # -----------------------------------------------------------------------
    tot_states = sum(s.state_count for s in active)
    tot_low_access = sum(s.low_access_states for s in active)
    tot_severe_isolated = sum(s.severe_isolated_states for s in active)
    mean_infra_deficit = float(np.mean([s.infra_deficit_ratio for s in active]))
    gdp_weighted_ma = sum(s.mean_market_access * s.gdp for s in active) / max(1.0, sum(s.gdp for s in active))

    rail_needed_obs = 0
    rail_lag_obs = 0
    port_needed_obs = 0
    port_lag_obs = 0

    for s in active:
        needs_infra = s.low_access_states > 0 or s.infra_deficit_ratio > 0.08
        if needs_infra and s.has_railways_tech:
            rail_needed_obs += 1
            rail_gs = s.goods.get("railways")
            eng_gs = s.goods.get("engines")
            if s.queued_railways <= 0.0 or (rail_gs and _is_extreme_shortage(rail_gs)) or (eng_gs and _is_extreme_shortage(eng_gs)):
                rail_lag_obs += 1
        if s.coastal_state_share > 0.15 and (s.convoy_balance_ratio < 0.0 or (needs_infra and not s.has_railways_tech)):
            port_needed_obs += 1
            if s.queued_ports <= 0.0:
                port_lag_obs += 1

    low_access_share = tot_low_access / max(1, tot_states)
    severe_isolated_share = tot_severe_isolated / max(1, tot_states)
    railway_lag_rate = rail_lag_obs / max(1, rail_needed_obs) if rail_needed_obs > 0 else 0.0
    port_lag_rate = port_lag_obs / max(1, port_needed_obs) if port_needed_obs > 0 else 0.0

    pathology_3 = {
        "low_market_access_state_share": round(low_access_share, 4),
        "severe_isolated_state_share": round(severe_isolated_share, 4),
        "gdp_weighted_market_access": round(gdp_weighted_ma, 4),
        "mean_infra_deficit_ratio": round(mean_infra_deficit, 4),
        "railway_response_lag_rate": round(railway_lag_rate, 4),
        "port_convoy_response_lag_rate": round(port_lag_rate, 4),
    }

    # -----------------------------------------------------------------------
    # Pathology 4: Fiscal Health (Interest, Bankruptcy, Reckless Deficit, Idle Cash)
    # -----------------------------------------------------------------------
    interest_ratios = [s.weekly_interest / max(1.0, s.weekly_revenue) for s in active]
    cp_utils = [min(1.0, s.construction_points_used / max(1.0e-6, s.construction_points_cap)) if s.construction_points_cap > 0 else 1.0 for s in active]

    default_obs = sum(1 for s in active if s.in_default)
    bankrupt_events = sum(1 for s in active if s.bankruptcy_declared)

    reckless_deficit_count = 0
    cash_hoard_idle_count = 0

    for s, ir, cu in zip(active, interest_ratios, cp_utils):
        # Reckless deficit expansion: heavy debt (>70% ceiling) or crushing interest (>30% rev)
        # combined with steep deficit (>15% rev) while still running >80% construction utilization
        if (s.debt_to_credit_ratio >= 0.70 or ir >= 0.30) and s.weekly_balance < -0.15 * s.weekly_revenue:
            if cu >= 0.80 and s.gov_queue_active_levels > 0.0:
                reckless_deficit_count += 1
        # Cash hoarding idle CP: treasury >85% full with positive balance, yet CP utilization <70%
        if s.gold_reserve_ratio >= 0.85 and s.weekly_balance > 0.0 and cu < 0.70:
            cash_hoard_idle_count += 1

    mean_interest_burden = float(np.mean(interest_ratios))
    p90_interest_burden = float(np.percentile(interest_ratios, 90))
    mean_cp_util = float(np.mean(cp_utils))
    reckless_deficit_rate = reckless_deficit_count / max(1, n_obs)
    cash_hoard_idle_rate = cash_hoard_idle_count / max(1, n_obs)

    pathology_4 = {
        "mean_interest_to_revenue_ratio": round(mean_interest_burden, 4),
        "p90_interest_to_revenue_ratio": round(p90_interest_burden, 4),
        "default_country_years": default_obs,
        "bankruptcy_count": bankrupt_events,
        "reckless_deficit_expansion_rate": round(reckless_deficit_rate, 4),
        "cash_hoarding_idle_cp_rate": round(cash_hoard_idle_rate, 4),
        "mean_construction_utilization": round(mean_cp_util, 4),
    }

    # -----------------------------------------------------------------------
    # Pathology 5: Historical Differentiation & Anti-Anachronism Audit (ZERO TAG)
    # -----------------------------------------------------------------------
    initial_archetypes: Dict[str, str] = {}
    archetype_members: Dict[str, List[str]] = defaultdict(list)
    country_growth_summary: Dict[str, Dict[str, Any]] = {}

    serf_premature_heavy_flags: List[Dict[str, Any]] = []
    civil_war_spiral_flags: List[str] = []

    # Final-period structural vectors per country for JSD homogenization audit
    country_sector_dist: Dict[str, np.ndarray] = {}

    for cid, series in by_country.items():
        first = series[0]
        last = series[-1]
        arch = classify_historical_archetype(first)
        initial_archetypes[cid] = arch
        archetype_members[arch].append(cid)

        # Compute sector probability vector at final observation window (last up to 3 snapshots)
        tail = series[-min(3, len(series)):]
        vec = np.zeros(len(SECTOR_KEYS), dtype=np.float64)
        for snap in tail:
            for idx, sk in enumerate(SECTOR_KEYS):
                vec[idx] += max(0.0, snap.sector_levels.get(sk, 0.0))
        vec_sum = float(np.sum(vec))
        if vec_sum <= 1.0e-9:
            vec = np.ones(len(SECTOR_KEYS), dtype=np.float64) / len(SECTOR_KEYS)
        else:
            vec = vec / vec_sum
        country_sector_dist[cid] = vec

        # Detect premature heavy industrialization while still under serfdom/traditionalism & low literacy
        # Aligned with VETO_RUBRIC H-04 (heavy share > 22% under <0.25..0.28 literacy, or heavy occupancy < 40%)
        for snap in series:
            tot_sec = sum(max(0.0, snap.sector_levels.get(sk, 0.0)) for sk in SECTOR_KEYS)
            non_agri = max(1.0, tot_sec - snap.sector_levels.get("agri_plantation", 0.0))
            heavy_lvl = snap.sector_levels.get("heavy_machinery", 0.0)
            heavy_ind_share = heavy_lvl / non_agri

            steel_emp = snap.goods.get("steel", GoodStatus()).employment_ratio if "steel" in snap.goods else 1.0
            eng_emp = snap.goods.get("engines", GoodStatus()).employment_ratio if "engines" in snap.goods else 1.0
            min_heavy_emp = min(steel_emp, eng_emp)

            if (snap.has_serfdom or snap.has_traditionalism) and snap.literacy < 0.28:
                thresh = 0.22 if (snap.year <= 1855 and snap.literacy < 0.25) else 0.28
                if (heavy_ind_share > thresh and heavy_lvl >= 2.5) or (heavy_lvl >= 3.0 and min_heavy_emp < 0.40):
                    serf_premature_heavy_flags.append({
                        "country_id": cid,
                        "year": snap.year,
                        "archetype": arch,
                        "literacy": round(snap.literacy, 3),
                        "has_serfdom": snap.has_serfdom,
                        "has_traditionalism": snap.has_traditionalism,
                        "heavy_share_of_non_agri": round(heavy_ind_share, 4),
                        "min_heavy_employment_ratio": round(min_heavy_emp, 4),
                        "anomaly": "SERF_PREMATURE_HEAVY_INDUSTRY",
                    })

        # Civil war / radical turmoil spiral check
        cw_years = sum(1 for snap in series if snap.in_civil_war or snap.radical_share > 0.40)
        if len(series) >= 3 and (cw_years / len(series)) >= 0.50:
            civil_war_spiral_flags.append(cid)

        years_span = max(1, last.year - first.year)
        gdp_cagr = (last.gdp / max(1.0, first.gdp)) ** (1.0 / years_span) - 1.0 if last.year > first.year else 0.0
        country_growth_summary[cid] = {
            "initial_archetype": arch,
            "final_archetype": classify_historical_archetype(last),
            "reformed_institutions": (first.has_serfdom and not last.has_serfdom) or (first.has_traditionalism and not last.has_traditionalism),
            "gdp_cagr": round(gdp_cagr, 4),
            "sol_delta": round(last.sol - first.sol, 2),
            "literacy_delta": round(last.literacy - first.literacy, 4),
            "final_sector_shares": {sk: round(float(vec[i]), 4) for i, sk in enumerate(SECTOR_KEYS)},
        }

    # Pairwise cross-archetype Jensen-Shannon Divergence & Cosine Similarity (aligned with VETO_RUBRIC H-05)
    cids = list(country_sector_dist.keys())
    inter_arch_jsds: List[float] = []
    inter_arch_cos: List[float] = []
    all_pair_jsds: List[float] = []
    all_pair_cos: List[float] = []
    for i in range(len(cids)):
        for j in range(i + 1, len(cids)):
            d = _jensen_shannon_divergence(country_sector_dist[cids[i]], country_sector_dist[cids[j]])
            cs = _cosine_similarity(country_sector_dist[cids[i]], country_sector_dist[cids[j]])
            all_pair_jsds.append(d)
            all_pair_cos.append(cs)
            if initial_archetypes[cids[i]] != initial_archetypes[cids[j]]:
                inter_arch_jsds.append(d)
                inter_arch_cos.append(cs)

    mean_inter_jsd = float(np.mean(inter_arch_jsds)) if inter_arch_jsds else (float(np.mean(all_pair_jsds)) if all_pair_jsds else 0.0)
    mean_inter_cos = float(np.mean(inter_arch_cos)) if inter_arch_cos else (float(np.mean(all_pair_cos)) if all_pair_cos else 1.0)
    distinct_archetypes_count = len(archetype_members)
    # Trigger homogenization anomaly when cross-archetype JSD < 0.035 OR cosine similarity > 0.94 (H-05)
    global_homogenization_flag = (len(cids) >= 3) and (
        (distinct_archetypes_count >= 2 and (mean_inter_jsd < 0.035 or mean_inter_cos > 0.94))
        or (distinct_archetypes_count == 1 and (float(np.mean(all_pair_jsds)) < 0.015 or float(np.mean(all_pair_cos)) > 0.97))
    )

    # Archetype plausibility alignment check (does each archetype exhibit plausible specialization?)
    archetype_alignment_scores: List[float] = []
    for cid, vec in country_sector_dist.items():
        arch = initial_archetypes[cid]
        # [0:agri, 1:light, 2:resource, 3:heavy, 4:maritime]
        if arch == ARCHETYPE_MARITIME_INDUSTRIAL:
            # Expect meaningful maritime + light/heavy industrial balance
            score = min(1.0, (vec[1] + vec[3] + 1.5 * vec[4]) / 0.65)
        elif arch == ARCHETYPE_COAL_IRON_CATCHUP:
            # Expect strong resource extraction (coal/iron) + heavy machinery
            score = min(1.0, (vec[2] + 1.3 * vec[3]) / 0.50)
        elif arch == ARCHETYPE_SERF_LAND_EMPIRE:
            # If still unreformed & low literacy, heavy share must stay restrained while agri/resource/light lead
            reformed = country_growth_summary[cid]["reformed_institutions"]
            if not reformed and by_country[cid][-1].literacy < 0.28:
                score = max(0.0, 1.0 - max(0.0, vec[3] - 0.18) * 3.5)
            else:
                score = min(1.0, (vec[0] + vec[1] + vec[2]) / 0.55)
        elif arch == ARCHETYPE_NEW_WORLD_FRONTIER:
            # Expect strong agri/resource comparative advantage + healthy growth
            score = min(1.0, (vec[0] + 1.2 * vec[2] + 0.5 * vec[1]) / 0.55)
        else:
            # Market niche specialist: reward clear comparative concentration (low entropy / top-2 share)
            top2 = float(np.sum(np.sort(vec)[-2:]))
            score = min(1.0, top2 / 0.60)
        archetype_alignment_scores.append(score)

    mean_archetype_alignment = float(np.mean(archetype_alignment_scores)) if archetype_alignment_scores else 1.0

    pathology_5 = {
        "archetype_distribution": {k: v for k, v in archetype_members.items()},
        "mean_cross_archetype_jsd": round(mean_inter_jsd, 5),
        "mean_cross_archetype_cosine_similarity": round(mean_inter_cos, 5),
        "mean_archetype_plausibility_alignment": round(mean_archetype_alignment, 4),
        "global_homogenization_anomaly": global_homogenization_flag,
        "serf_premature_heavy_industry_count": len(serf_premature_heavy_flags),
        "serf_premature_heavy_industry_flags": serf_premature_heavy_flags[:10],
        "civil_war_turmoil_spiral_countries": civil_war_spiral_flags,
        "country_trajectories": country_growth_summary,
    }

    # -----------------------------------------------------------------------
    # Composite SmartnessScore & HistoryScore (0..100) + Optimizer Priors
    # -----------------------------------------------------------------------
    mean_cagr = float(np.mean([v["gdp_cagr"] for v in country_growth_summary.values()]))
    growth_bonus = min(20.0, max(0.0, mean_cagr * 450.0))  # ~4.4% annual real GDP CAGR -> full 20 pts

    shortage_health = 25.0 * max(0.0, 1.0 - extreme_shortage_rate * 3.2)
    vacancy_health = 20.0 * max(0.0, 1.0 - weighted_empty_rate * 2.5)
    infra_health = 18.0 * max(0.0, 1.0 - (0.6 * low_access_share + 0.4 * railway_lag_rate) * 1.8)
    fiscal_health = 17.0 * max(
        0.0,
        1.0
        - min(1.0, mean_interest_burden * 1.6) * 0.35
        - min(1.0, (bankrupt_events + default_obs) / max(1.0, len(by_country))) * 0.35
        - reckless_deficit_rate * 0.20
        - cash_hoard_idle_rate * 0.10,
    )
    smartness_score = max(0.0, min(100.0, growth_bonus + shortage_health + vacancy_health + infra_health + fiscal_health))

    jsd_diversity_pts = 35.0 * min(1.0, mean_inter_jsd / 0.10) if len(cids) >= 2 else 28.0
    alignment_pts = 40.0 * mean_archetype_alignment
    stability_pts = 25.0 * max(0.0, 1.0 - len(civil_war_spiral_flags) / max(1, len(by_country)))
    anachronism_penalty = min(45.0, 15.0 * len(serf_premature_heavy_flags))
    homogenization_penalty = 25.0 if global_homogenization_flag else 0.0
    history_score = max(
        0.0,
        min(100.0, jsd_diversity_pts + alignment_pts + stability_pts - anachronism_penalty - homogenization_penalty),
    )

    # Generate actionable directional priors directly matching `v3_hist_smart_ai.ini` ([planner] & [history])
    optimizer_priors: Dict[str, float] = {}
    if root_cause_counts["UPSTREAM_INPUT_STARVATION"] > 0 or extreme_shortage_rate > 0.06:
        optimizer_priors["planner.bottleneck_relief_weight"] = +0.35
        optimizer_priors["planner.input_starvation_penalty"] = +0.30
    if good_extreme_counts["paper"] > 0:
        optimizer_priors["planner.admin_tax_waste_boost"] = +0.25
    if weighted_empty_rate > 0.10 and qual_mismatch_share >= 0.45:
        optimizer_priors["planner.qualification_shortage_penalty"] = +0.40
        optimizer_priors["planner.existing_empty_factory_penalty"] = +0.30
    if weighted_empty_rate > 0.10 and labor_exhaust_share > 0.45:
        optimizer_priors["planner.low_labor_pool_penalty"] = +0.30
        optimizer_priors["planner.existing_empty_factory_penalty"] = +0.35
    if low_access_share > 0.10 or railway_lag_rate > 0.20:
        optimizer_priors["planner.infra_deficit_railway_boost"] = +0.45
    if port_lag_rate > 0.20:
        optimizer_priors["planner.infra_deficit_port_boost"] = +0.35
    if reckless_deficit_rate > 0.05 or mean_interest_burden > 0.22 or bankrupt_events > 0:
        optimizer_priors["planner.debt_safety_threshold"] = -0.12
        optimizer_priors["planner.debt_crisis_penalty"] = +0.35
        optimizer_priors["planner.interest_burden_penalty"] = +0.30
    if cash_hoard_idle_rate > 0.08:
        optimizer_priors["planner.surplus_construction_boost"] = +0.25
    if len(serf_premature_heavy_flags) > 0:
        optimizer_priors["history.serfdom_urban_industry_damp"] = -0.35
        optimizer_priors["history.traditionalism_advanced_damp"] = -0.30
        optimizer_priors["history.low_literacy_advanced_damp"] = -0.30
    if global_homogenization_flag or mean_inter_jsd < 0.06:
        optimizer_priors["history.local_resource_endowment_boost"] = +0.35
        optimizer_priors["history.landowner_agrarian_bias"] = +0.25
        optimizer_priors["history.industrialist_chain_boost"] = +0.25

    # Optional C++ ring-buffer performance summary
    cpp_summary: Dict[str, Any] = {}
    if cpp_records:
        latencies = [r.eval_time_us for r in cpp_records if r.eval_time_us > 0]
        cpp_summary = {
            "records_count": len(cpp_records),
            "total_candidates_evaluated": sum(r.candidates_evaluated for r in cpp_records),
            "total_interventions": sum(r.interventions for r in cpp_records),
            "total_fallbacks": sum(r.fallback_count for r in cpp_records),
            "mean_eval_time_us": round(float(np.mean(latencies)), 3) if latencies else 0.0,
            "p95_eval_time_us": round(float(np.percentile(latencies, 95)), 3) if latencies else 0.0,
        }

    return {
        "meta": {
            "countries_analyzed": len(by_country),
            "country_years_analyzed": n_obs,
            "year_min": min(s.year for s in active),
            "year_max": max(s.year for s in active),
        },
        "scores": {
            "SmartnessScore": round(smartness_score, 2),
            "HistoryScore": round(history_score, 2),
            "CompositeBalancedScore": round(0.55 * smartness_score + 0.45 * history_score, 2),
        },
        "pathology_1_industrial_shortages": pathology_1,
        "pathology_2_empty_factories": pathology_2,
        "pathology_3_infrastructure_market_access": pathology_3,
        "pathology_4_fiscal_health": pathology_4,
        "pathology_5_historical_differentiation": pathology_5,
        "cpp_telemetry_summary": cpp_summary,
        "optimizer_priors": optimizer_priors,
    }


def format_markdown_report(report: Dict[str, Any]) -> str:
    """Render a concise, human-readable Chinese Markdown diagnostic report."""
    meta = report["meta"]
    sc = report["scores"]
    p1 = report["pathology_1_industrial_shortages"]
    p2 = report["pathology_2_empty_factories"]
    p3 = report["pathology_3_infrastructure_market_access"]
    p4 = report["pathology_4_fiscal_health"]
    p5 = report["pathology_5_historical_differentiation"]

    lines = [
        "# 《维多利亚 3》AI 五大病灶量化诊断与历史分化度审计报告",
        "",
        f"- **样本范围**：`{meta['countries_analyzed']}` 个 AI 国家，`{meta['year_min']}–{meta['year_max']}` 共 `{meta['country_years_analyzed']}` 个国家-年快照",
        f"- **综合评分**：`SmartnessScore = {sc['SmartnessScore']:.2f}` | `HistoryScore = {sc['HistoryScore']:.2f}` | `Balanced = {sc['CompositeBalancedScore']:.2f}`",
        "",
        "## 1. 核心工业品极端短缺与产业链断链溯源",
        f"- 总体极端短缺率：`{p1['overall_extreme_shortage_rate'] * 100:.2f}%`（共 `{p1['total_extreme_shortages']}` 次）",
        f"- 根因归因：`{json.dumps(p1['root_cause_attribution'], ensure_ascii=False)}`",
    ]
    if p1["top_broken_supply_chains"]:
        chains_str = ", ".join(f"`{c['edge']}` ({c['count']})" for c in p1["top_broken_supply_chains"][:5])
        lines.append(f"- 高频断链边：{chains_str}")

    lines.extend([
        "",
        "## 2. 招工与资质错配空厂率",
        f"- 加权空厂率：`{p2['weighted_empty_factory_rate'] * 100:.2f}%`（空置 `{p2['total_vacant_levels_observed']}` / 总计 `{p2['total_factory_levels_observed']}` 级）",
        f"- 资质匮乏错配占比：`{p2['qualification_mismatch_vacancy_share'] * 100:.1f}%` | 劳动力枯竭占比：`{p2['labor_exhaustion_vacancy_share'] * 100:.1f}%`",
        "",
        "## 3. 基建缺口、市场接入度与港口/铁路滞后",
        f"- 市场接入 `<100%` 州占比：`{p3['low_market_access_state_share'] * 100:.2f}%`（严重断联 `<75%` 州占比：`{p3['severe_isolated_state_share'] * 100:.2f}%`）",
        f"- GDP 加权市场接入度：`{p3['gdp_weighted_market_access'] * 100:.2f}%` | 铁路响应滞后率：`{p3['railway_response_lag_rate'] * 100:.1f}%` | 港口/船队响应滞后率：`{p3['port_convoy_response_lag_rate'] * 100:.1f}%`",
        "",
        "## 4. 财政健康度与建造力调度",
        f"- 平均利息占收入比：`{p4['mean_interest_to_revenue_ratio'] * 100:.2f}%`（P90：`{p4['p90_interest_to_revenue_ratio'] * 100:.2f}%`）",
        f"- 违约国家-年：`{p4['default_country_years']}` | 破产次数：`{p4['bankruptcy_count']}`",
        f"- 高危赤字盲目扩建率：`{p4['reckless_deficit_expansion_rate'] * 100:.2f}%` | 满金库闲置建造力率：`{p4['cash_hoarding_idle_cp_rate'] * 100:.2f}%`",
        "",
        "## 5. 历史分化度审计（纯真实状态分型，零 TAG 作弊）",
        f"- 跨原型产业结构 JSD 分化度：`{p5['mean_cross_archetype_jsd']:.5f}` | 原型演进合理度：`{p5['mean_archetype_plausibility_alignment'] * 100:.1f}%`",
        f"- 全球同质化配比异常：`{'[告警 YES]' if p5['global_homogenization_anomaly'] else '正常 (NO)'}`",
        f"- 早期农奴/传统低识字国暴铺重工业异常次数：`{p5['serf_premature_heavy_industry_count']}`",
        f"- 激进内战死循环国家：`{p5['civil_war_turmoil_spiral_countries'] or '无'}`",
        "",
        "## 6. 面向超参优化器的定向修正先验（Diagnostic Priors）",
        f"- `{json.dumps(report['optimizer_priors'], ensure_ascii=False)}`",
        "",
    ])
    return "\n".join(lines)


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Victoria 3 AI Five-Pathology Telemetry Diagnostic Analyzer"
    )
    parser.add_argument(
        "--input",
        "-i",
        nargs="+",
        required=True,
        help="Input snapshot / telemetry files (.jsonl, .json, .csv, or debug.log)",
    )
    parser.add_argument(
        "--out-json",
        type=str,
        default="",
        help="Optional path to write structured diagnostic JSON report",
    )
    parser.add_argument(
        "--out-md",
        type=str,
        default="",
        help="Optional path to write Chinese Markdown diagnostic summary",
    )
    parser.add_argument(
        "--include-humans",
        action="store_true",
        help="Include human-controlled countries in diagnostic statistics",
    )
    args = parser.parse_args(argv)

    in_paths = [Path(x) for x in args.input]
    snapshots, cpp_records = load_telemetry_inputs(in_paths)
    report = analyze_telemetry(snapshots, cpp_records, exclude_humans=not args.include_humans)

    if args.out_json:
        out_j = Path(args.out_json)
        out_j.parent.mkdir(parents=True, exist_ok=True)
        out_j.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")

    md_text = format_markdown_report(report)
    if args.out_md:
        out_m = Path(args.out_md)
        out_m.parent.mkdir(parents=True, exist_ok=True)
        out_m.write_text(md_text, encoding="utf-8")
    else:
        print(md_text)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
