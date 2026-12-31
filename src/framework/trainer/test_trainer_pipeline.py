#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
End-to-End Verification Suite for the Victoria 3 AI Research & Distillation Toolchain.

Covers the complete closed loop on deterministic synthetic multi-country trajectories:
  1. Five-pathology telemetry diagnostics (JSONL + CSV + `[V3AI_SNAP]` + Paradox Mod
     `V3AI_SNAPSHOT|...` pipe logs), supply-chain root-cause attribution, human-player
     exemption, ZERO-TAG historical archetype classification, serfdom premature
     heavy-industry detection (H-04), and JSD + Cosine homogenization audit (H-05);
  2. CMA-ES & Adaptive Coordinate Search hyperparameter optimization with diagnostic
     priors, state persistence (`ask` / `tell`), and 1:1 `v3_hist_smart_ai.ini` export;
  3. Counterfactual Advantage-Weighted Distillation (CAWD) for both Compact 2-Layer MLP
     (`24 -> 32 -> 16 -> 1`) and Fixed-Depth Full-Binary-Tree GBDT (`16B V3AiGbdtNode`);
  4. `"V3AI"` v1 16-byte aligned binary weight export, independent byte-level simulator,
     Fail-Closed CRC32 corruption rejection, AND direct `ctypes` live interoperability
     against `plugins/v3_hist_smart_ai/native/v3_hist_smart_ai.dll`!
"""

from __future__ import annotations

import csv
import ctypes
import json
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from typing import Any, Dict, List, Tuple

import numpy as np

TRAINER_DIR = Path(__file__).resolve().parent
if str(TRAINER_DIR.parent) not in sys.path:
    sys.path.insert(0, str(TRAINER_DIR.parent))

from trainer import distill_mlp_gbdt as dist
from trainer import hyperparam_optimizer as hopt
from trainer import telemetry_analyzer as telem


# ---------------------------------------------------------------------------
# ctypes Mirror of `V3AiCandidateInput` (128 bytes, `v3ai_types.h`)
# ---------------------------------------------------------------------------

class CtypesCandidateInput(ctypes.Structure):
    _fields_ = [
        ("vanilla_score", ctypes.c_double),
        ("mp_role", ctypes.c_uint8),
        ("is_human_player", ctypes.c_uint8),
        ("in_default", ctypes.c_uint8),
        ("is_coastal_country", ctypes.c_uint8),
        ("econ_law_code", ctypes.c_uint8),
        ("land_law_code", ctypes.c_uint8),
        ("trade_law_code", ctypes.c_uint8),
        ("country_rank_tier", ctypes.c_uint8),
        ("gov_ig_mask", ctypes.c_uint16),
        ("building_category", ctypes.c_uint16),
        ("state_is_incorporated", ctypes.c_uint8),
        ("state_is_coastal", ctypes.c_uint8),
        ("reserved_u16", ctypes.c_uint16),
        ("literacy_rate", ctypes.c_float),
        ("scaled_debt_ratio", ctypes.c_float),
        ("interest_to_income_ratio", ctypes.c_float),
        ("net_treasury_ratio", ctypes.c_float),
        ("cash_reserves_ratio", ctypes.c_float),
        ("tax_waste_ratio", ctypes.c_float),
        ("convoy_deficit_ratio", ctypes.c_float),
        ("state_available_labor_norm", ctypes.c_float),
        ("state_qualified_labor_ratio", ctypes.c_float),
        ("state_existing_empty_ratio", ctypes.c_float),
        ("state_infra_balance_norm", ctypes.c_float),
        ("state_market_access", ctypes.c_float),
        ("state_local_resource_potential", ctypes.c_float),
        ("expected_roi", ctypes.c_float),
        ("output_price_rel", ctypes.c_float),
        ("input_shortage_severity", ctypes.c_float),
        ("upstream_bottleneck_relief", ctypes.c_float),
        ("reserved_f32", ctypes.c_float),
        ("core_price_rel", ctypes.c_float * 8),
    ]


assert ctypes.sizeof(CtypesCandidateInput) == 128


# ---------------------------------------------------------------------------
# Synthetic Multi-Country Trajectory & Decision Generator (Deterministic)
# ---------------------------------------------------------------------------

def generate_synthetic_snapshots() -> List[Dict[str, Any]]:
    """
    Generate 12 years (1836..1847) of snapshots across 5 distinct institutional/resource
    archetypes using anonymized country IDs (`C_01`..`C_05`) plus 1 human country (`H_PLAYER`)
    to prove zero TAG reliance and human exemption.
    """
    rows: List[Dict[str, Any]] = []

    for yr_offset in range(12):
        year = 1836 + yr_offset

        # 1. Maritime Early Industrial Power (C_01)
        rows.append({
            "country_id": "C_01",
            "year": year,
            "is_human": False,
            "gdp": 3.5e7 * ((1.042) ** yr_offset),
            "population": 2.4e7 * ((1.010) ** yr_offset),
            "sol": 13.2 + 0.15 * yr_offset,
            "literacy": 0.56 + 0.008 * yr_offset,
            "peasant_share": max(0.15, 0.30 - 0.01 * yr_offset),
            "coastal_state_share": 0.80,
            "coal_iron_endowment": 0.65,
            "arable_land_per_million": 22.0,
            "rank_tier": 1,
            "land_law": "commercialized_agriculture",
            "econ_law": "laissez_faire",
            "trade_law": "free_trade",
            "total_factory_levels": 85 + 6 * yr_offset,
            "vacant_factory_levels": 3.0,
            "state_count": 12,
            "low_access_states": 0,
            "mean_market_access": 1.0,
            "infra_deficit_ratio": 0.0,
            "has_railways_tech": True,
            "queued_railways": 2.0,
            "queued_ports": 2.0,
            "convoy_balance_ratio": 0.25,
            "weekly_revenue": 120000.0,
            "weekly_balance": -4000.0,
            "weekly_interest": 6000.0,
            "debt_to_credit_ratio": 0.22,
            "gold_reserve_ratio": 0.30,
            "construction_points_cap": 120.0,
            "construction_points_used": 114.0,
            "sector_levels": {
                "agri_plantation": 18.0,
                "light_consumer": 42.0 + 2.0 * yr_offset,
                "resource_extraction": 28.0 + 1.5 * yr_offset,
                "heavy_machinery": 24.0 + 2.0 * yr_offset,
                "maritime_trade_infra": 26.0 + 1.5 * yr_offset,
            },
            "goods": {
                "coal": {"price_rel": 0.08, "supply": 900, "demand": 940, "building_levels": 18},
                "iron": {"price_rel": 0.10, "supply": 750, "demand": 800, "building_levels": 16},
                "steel": {"price_rel": 0.05, "supply": 420, "demand": 435, "building_levels": 12},
                "tools": {"price_rel": -0.04, "supply": 620, "demand": 600, "building_levels": 14},
                "wood": {"price_rel": 0.06, "supply": 800, "demand": 830, "building_levels": 15},
                "engines": {"price_rel": 0.12, "supply": 210, "demand": 230, "building_levels": 8},
                "railways": {"price_rel": 0.04, "supply": 350, "demand": 360, "building_levels": 10},
                "paper": {"price_rel": 0.02, "supply": 400, "demand": 405, "building_levels": 9},
            },
        })

        # 2. High-Literacy Continental Coal/Iron Catch-Up Power (C_02) - railway lag
        rows.append({
            "country_id": "C_02",
            "year": year,
            "is_human": False,
            "gdp": 1.6e7 * ((1.045) ** yr_offset),
            "population": 1.5e7 * ((1.011) ** yr_offset),
            "sol": 11.8 + 0.12 * yr_offset,
            "literacy": 0.66 + 0.007 * yr_offset,
            "peasant_share": max(0.22, 0.44 - 0.015 * yr_offset),
            "coastal_state_share": 0.25,
            "coal_iron_endowment": 0.85,
            "arable_land_per_million": 26.0,
            "rank_tier": 1,
            "land_law": "homesteading",
            "econ_law": "interventionism",
            "trade_law": "protectionism",
            "total_factory_levels": 45 + 5 * yr_offset,
            "vacant_factory_levels": 2.0,
            "state_count": 10,
            "low_access_states": 4,
            "severe_isolated_states": 1,
            "mean_market_access": 0.84,
            "min_market_access": 0.68,
            "infra_deficit_ratio": 0.24,
            "has_railways_tech": True,
            "queued_railways": 0.0,
            "queued_ports": 0.0,
            "weekly_revenue": 65000.0,
            "weekly_balance": -2000.0,
            "weekly_interest": 4500.0,
            "debt_to_credit_ratio": 0.25,
            "gold_reserve_ratio": 0.20,
            "construction_points_cap": 65.0,
            "construction_points_used": 62.0,
            "sector_levels": {
                "agri_plantation": 15.0,
                "light_consumer": 18.0 + 1.0 * yr_offset,
                "resource_extraction": 30.0 + 2.5 * yr_offset,
                "heavy_machinery": 22.0 + 2.2 * yr_offset,
                "maritime_trade_infra": 4.0,
            },
            "goods": {
                "coal": {"price_rel": -0.05, "supply": 700, "demand": 670, "building_levels": 16},
                "iron": {"price_rel": 0.02, "supply": 600, "demand": 610, "building_levels": 15},
                "steel": {"price_rel": 0.08, "supply": 320, "demand": 340, "building_levels": 11},
                "tools": {"price_rel": 0.05, "supply": 380, "demand": 395, "building_levels": 10},
                "wood": {"price_rel": 0.10, "supply": 450, "demand": 490, "building_levels": 10},
                "engines": {"price_rel": 0.18, "supply": 150, "demand": 175, "building_levels": 7},
                "railways": {"price_rel": 0.66, "supply": 80, "demand": 210, "building_levels": 2, "queued_levels": 0},
                "paper": {"price_rel": 0.15, "supply": 180, "demand": 205, "building_levels": 5},
            },
        })

        # 3. Traditional Serf Agrarian Land Empire (C_03) - premature heavy industry + upstream starvation
        rows.append({
            "country_id": "C_03",
            "year": year,
            "is_human": False,
            "gdp": 2.8e7 * ((1.008) ** yr_offset),
            "population": 5.8e7 * ((1.009) ** yr_offset),
            "sol": 8.9 - 0.04 * yr_offset,
            "literacy": 0.14 + 0.002 * yr_offset,
            "peasant_share": 0.78 - 0.005 * yr_offset,
            "coastal_state_share": 0.20,
            "coal_iron_endowment": 0.45,
            "arable_land_per_million": 32.0,
            "rank_tier": 1,
            "has_serfdom": True,
            "has_traditionalism": True,
            "land_law": "serfdom",
            "econ_law": "traditionalism",
            "trade_law": "mercantilism",
            "total_factory_levels": 40 + 4 * yr_offset,
            "vacant_factory_levels": 18 + 2 * yr_offset,
            "high_tech_vacant_levels": 16 + 1.8 * yr_offset,
            "labor_exhausted_vacant_levels": 2 + 0.2 * yr_offset,
            "state_count": 24,
            "low_access_states": 9,
            "severe_isolated_states": 3,
            "mean_market_access": 0.78,
            "min_market_access": 0.55,
            "infra_deficit_ratio": 0.30,
            "has_railways_tech": False,
            "queued_railways": 0.0,
            "queued_ports": 0.0,
            "convoy_balance_ratio": -0.25,
            "weekly_revenue": 55000.0,
            "weekly_balance": -18000.0,
            "weekly_interest": 21000.0,
            "debt_to_credit_ratio": 0.86,
            "gold_reserve_ratio": 0.0,
            "in_default": yr_offset >= 8,
            "bankruptcy_declared": yr_offset == 10,
            "construction_points_cap": 50.0,
            "construction_points_used": 48.0,
            "gov_queue_active_levels": 8.0,
            "sector_levels": {
                "agri_plantation": 30.0,
                "light_consumer": 10.0,
                "resource_extraction": 6.0,
                "heavy_machinery": 18.0 + 2.0 * yr_offset,
                "maritime_trade_infra": 2.0,
            },
            "goods": {
                "wood": {"price_rel": 0.42, "supply": 300, "demand": 480, "building_levels": 6},
                "tools": {"price_rel": 0.64, "supply": 90, "demand": 230, "building_levels": 3, "queued_levels": 0},
                "coal": {"price_rel": 0.70, "supply": 60, "demand": 220, "building_levels": 2, "queued_levels": 0},
                "iron": {"price_rel": 0.68, "supply": 70, "demand": 240, "building_levels": 2, "queued_levels": 0},
                "steel": {"price_rel": 0.72, "supply": 40, "demand": 180, "building_levels": 10, "employment_ratio": 0.32},
                "engines": {"price_rel": 0.74, "supply": 15, "demand": 110, "building_levels": 8, "employment_ratio": 0.25},
                "paper": {"price_rel": 0.65, "supply": 50, "demand": 140, "building_levels": 2, "queued_levels": 0},
            },
        })

        # 4. New World Frontier Resource State (C_04) - cash hoarding idle CP
        rows.append({
            "country_id": "C_04",
            "year": year,
            "is_human": False,
            "gdp": 6.5e6 * ((1.035) ** yr_offset),
            "population": 5.5e6 * ((1.024) ** yr_offset),
            "sol": 12.5 + 0.1 * yr_offset,
            "literacy": 0.44 + 0.005 * yr_offset,
            "peasant_share": 0.38,
            "coastal_state_share": 0.50,
            "coal_iron_endowment": 0.35,
            "arable_land_per_million": 115.0,
            "rank_tier": 2,
            "land_law": "homesteading",
            "econ_law": "agrarianism",
            "trade_law": "free_trade",
            "total_factory_levels": 18 + 2 * yr_offset,
            "vacant_factory_levels": 1.0,
            "state_count": 8,
            "low_access_states": 0,
            "mean_market_access": 1.0,
            "weekly_revenue": 25000.0,
            "weekly_balance": 7500.0,
            "weekly_interest": 0.0,
            "debt_to_credit_ratio": 0.0,
            "gold_reserve_ratio": 0.94,
            "construction_points_cap": 30.0,
            "construction_points_used": 12.0,
            "sector_levels": {
                "agri_plantation": 34.0 + 2.0 * yr_offset,
                "light_consumer": 10.0 + 0.8 * yr_offset,
                "resource_extraction": 22.0 + 1.5 * yr_offset,
                "heavy_machinery": 3.0,
                "maritime_trade_infra": 8.0,
            },
            "goods": {
                "wood": {"price_rel": -0.15, "supply": 500, "demand": 420, "building_levels": 12},
                "tools": {"price_rel": 0.08, "supply": 140, "demand": 150, "building_levels": 4},
                "coal": {"price_rel": 0.12, "supply": 120, "demand": 135, "building_levels": 4},
                "iron": {"price_rel": 0.10, "supply": 110, "demand": 120, "building_levels": 4},
            },
        })

        # 5. Small Customs-Union Market Niche Specialist (C_05)
        rows.append({
            "country_id": "C_05",
            "year": year,
            "is_human": False,
            "gdp": 2.4e6 * ((1.038) ** yr_offset),
            "population": 2.1e6 * ((1.009) ** yr_offset),
            "sol": 13.0 + 0.12 * yr_offset,
            "literacy": 0.58 + 0.006 * yr_offset,
            "peasant_share": 0.25,
            "coastal_state_share": 0.33,
            "coal_iron_endowment": 0.70,
            "arable_land_per_million": 18.0,
            "is_customs_union_junior": True,
            "rank_tier": 3,
            "land_law": "tenant_farmers",
            "econ_law": "interventionism",
            "trade_law": "protectionism",
            "total_factory_levels": 16 + 2 * yr_offset,
            "vacant_factory_levels": 0.5,
            "state_count": 2,
            "low_access_states": 0,
            "mean_market_access": 1.0,
            "weekly_revenue": 9000.0,
            "weekly_balance": 400.0,
            "weekly_interest": 300.0,
            "debt_to_credit_ratio": 0.12,
            "gold_reserve_ratio": 0.35,
            "construction_points_cap": 14.0,
            "construction_points_used": 13.0,
            "sector_levels": {
                "agri_plantation": 4.0,
                "light_consumer": 18.0 + 1.5 * yr_offset,
                "resource_extraction": 16.0 + 1.2 * yr_offset,
                "heavy_machinery": 6.0,
                "maritime_trade_infra": 2.0,
            },
            "goods": {
                "tools": {"price_rel": -0.08, "supply": 190, "demand": 175, "building_levels": 6},
                "coal": {"price_rel": -0.02, "supply": 200, "demand": 195, "building_levels": 6},
            },
        })

        # 6. Human-Controlled Country (H_PLAYER)
        rows.append({
            "country_id": "H_PLAYER",
            "year": year,
            "is_human": True,
            "gdp": 9.9e9,
            "population": 9.9e8,
            "literacy": 0.01,
            "has_serfdom": True,
            "bankruptcy_declared": True,
            "total_factory_levels": 1000,
            "vacant_factory_levels": 999,
        })

    return rows


def generate_synthetic_distillation_trajectories(
    n_groups: int = 160,
    cands_per_group: int = 4,
    feature_dim: int = 24,
    seed: int = 1836,
) -> Tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """
    Generate 24-D candidate decision trajectories following the exact feature layout
    of `v3ai_extract_features_inline` in `v3ai_types.h`:
      0: expected_roi, 1: output_price_rel, 2: input_shortage_severity,
      3: upstream_bottleneck_relief, 4: avail_labor, 5: qual_ratio,
      6: existing_empty, 7: infra_balance, 8: market_access, 9: resource_pot,
      10: literacy, 11: debt_ratio, 12: interest_ratio, 13: net_treasury,
      14: cash_reserves, 15: tax_waste, 16: econ_modernity, 17: land_mobility,
      18: ig_ind_minus_trad, 19: is_heavy, 20: is_extract_tools,
      21: is_infra_admin, 22: is_rural_light, 23: max_upstream_short.
    """
    rng = np.random.default_rng(seed)
    n_total = n_groups * cands_per_group
    x = np.zeros((n_total, feature_dim), dtype=np.float64)
    y_teacher = np.zeros(n_total, dtype=np.float64)
    realized_ret = np.zeros(n_total, dtype=np.float64)
    path_pen = np.zeros(n_total, dtype=np.float64)
    group_ids = np.zeros(n_total, dtype=np.int64)

    for g in range(n_groups):
        is_serf = (g % 3 == 0)
        literacy = rng.uniform(0.10, 0.24) if is_serf else rng.uniform(0.38, 0.85)
        debt_ratio = rng.uniform(0.0, 0.90)
        interest_ratio = debt_ratio * rng.uniform(0.15, 0.45)
        net_treasury = rng.uniform(-0.30, 0.25)
        cash_res = rng.uniform(0.1, 0.95) if debt_ratio < 0.1 else 0.0
        tax_waste = rng.uniform(0.0, 0.45)
        econ_mod = 0.0 if is_serf else rng.uniform(0.60, 1.0)
        land_mob = 0.0 if is_serf else rng.uniform(0.60, 1.0)
        ig_signal = -0.5 if is_serf else rng.uniform(0.0, 1.0)
        max_up_short = rng.uniform(0.0, 0.72)

        avail_labor = rng.uniform(0.1, 1.8)
        qual_base = min(1.0, literacy * 1.8 + rng.uniform(0.0, 0.2))
        existing_empty = rng.uniform(0.0, 0.65)
        market_access = rng.uniform(0.60, 1.0)
        infra_bal = (market_access - 0.88) * 3.0
        res_pot = rng.uniform(0.1, 1.0)

        for c in range(cands_per_group):
            idx = g * cands_per_group + c
            group_ids[idx] = g

            is_extract = 1.0 if c == 0 else 0.0
            is_heavy = 1.0 if c == 1 else 0.0
            is_infra = 1.0 if c == 2 else 0.0
            is_rural = 1.0 if c == 3 else 0.0

            roi = rng.uniform(-0.2, 2.2)
            out_price = rng.uniform(-0.30, 0.70)
            in_short = rng.uniform(0.0, 0.85) if is_heavy else rng.uniform(0.0, 0.25)
            relief = max_up_short * (1.2 if is_extract else 0.2)
            qual_ratio = qual_base * (0.40 if is_heavy else 1.0)

            full_24 = np.array([
                roi, out_price, in_short, min(1.0, relief),
                avail_labor, min(1.0, qual_ratio), existing_empty, infra_bal,
                market_access, res_pot, literacy, debt_ratio,
                interest_ratio, net_treasury, cash_res, tax_waste,
                econ_mod, land_mob, ig_signal,
                is_heavy, is_extract, is_infra, is_rural, max_up_short,
            ], dtype=np.float64)
            x[idx, :min(feature_dim, 24)] = full_24[:min(feature_dim, 24)]

            # Teacher multiplier around [0.2, 3.2], with naive heavy-industry over-optimism
            teach = (
                0.85
                + 0.45 * roi
                + 0.40 * out_price
                - 0.45 * in_short
                + 0.65 * relief
                + (0.90 if (is_infra and market_access < 0.90) else 0.0)
                - 0.80 * existing_empty
                + 0.40 * is_heavy
            )
            teach = max(0.10, min(3.80, teach))

            penalty = 0.0
            if is_heavy > 0.5 and (land_mob < 0.2 or econ_mod < 0.2 or literacy < 0.26):
                penalty += 1.65
            if qual_ratio < 0.45 and is_heavy > 0.5:
                penalty += 0.90
            if existing_empty > 0.35 and is_infra < 0.5:
                penalty += 0.95
            if debt_ratio > 0.72 and is_heavy > 0.5:
                penalty += 0.65

            true_mult = (
                0.85
                + 0.50 * roi
                + 0.45 * out_price
                - 0.60 * in_short
                + 0.85 * relief
                + (1.25 * (1.0 - market_access) if is_infra > 0.5 else -0.60 * (1.0 - market_access))
                + (0.45 * res_pot if (is_extract > 0.5 or is_rural > 0.5) else 0.0)
                + (0.40 if (is_heavy > 0.5 and literacy > 0.50 and land_mob > 0.5) else 0.0)
                - penalty
                + rng.normal(0.0, 0.05)
            )
            y_teacher[idx] = teach
            realized_ret[idx] = max(0.05, min(4.20, true_mult))
            path_pen[idx] = penalty

    return x, y_teacher, realized_ret, path_pen, group_ids


# ---------------------------------------------------------------------------
# Independent Pure-Byte C++20/SSE2 Reference Simulator (Zero Shared Inference Code)
# ---------------------------------------------------------------------------

class PureByteCppSimulator:
    """Bit-exact pure `struct.unpack` replica of `v3ai::load_model_from_bytes` & `infer_model_sse2`."""

    def __init__(self, raw_bytes: bytes) -> None:
        if len(raw_bytes) < 64:
            raise ValueError("Header smaller than 64 bytes")
        (
            magic,
            self.version,
            self.model_type,
            self.f_dim,
            ls0,
            ls1,
            ls2,
            ls3,
            self.payload_bytes,
            pay_crc,
            self.out_scale,
            self.out_bias,
            self.res_alpha,
            _r0,
            _r1,
            hdr_crc,
        ) = struct.unpack_from("<4sIII4IIIfffIII", raw_bytes, 0)
        if magic != b"V3AI":
            raise ValueError("Invalid magic")
        if hdr_crc != 0 and (zlib.crc32(raw_bytes[:60]) & 0xFFFFFFFF) != hdr_crc:
            raise ValueError("Header CRC32 mismatch")
        if self.payload_bytes == 0 or (self.payload_bytes % 16) != 0 or len(raw_bytes) < 64 + self.payload_bytes:
            raise ValueError("Payload size/alignment invalid")
        payload = raw_bytes[64:64 + self.payload_bytes]
        if (zlib.crc32(payload) & 0xFFFFFFFF) != pay_crc:
            raise ValueError("Payload CRC32 mismatch")
        self.layer_sizes = (ls0, ls1, ls2, ls3)
        self.payload = payload

    @staticmethod
    def _f32(v: float) -> float:
        return struct.unpack("<f", struct.pack("<f", v))[0]

    def evaluate(self, feat_row: np.ndarray) -> float:
        f32 = self._f32
        f_dim = self.f_dim
        is_mlp = self.model_type in (1, 3)
        flags = self.layer_sizes[3] if is_mlp else self.layer_sizes[2]
        cursor = 0
        if flags & 1:
            mean = struct.unpack_from(f"<{f_dim}f", self.payload, cursor)
            cursor += f_dim * 4
            inv_std = struct.unpack_from(f"<{f_dim}f", self.payload, cursor)
            cursor += f_dim * 4
        else:
            mean = (0.0,) * f_dim
            inv_std = (1.0,) * f_dim

        x = [f32(f32(float(feat_row[i]) - mean[i]) * inv_std[i]) for i in range(f_dim)]

        if is_mlp:
            h1_dim, h2_dim = self.layer_sizes[0], self.layer_sizes[1]
            w1 = struct.unpack_from(f"<{h1_dim * f_dim}f", self.payload, cursor)
            cursor += h1_dim * f_dim * 4
            b1 = struct.unpack_from(f"<{h1_dim}f", self.payload, cursor)
            cursor += h1_dim * 4
            w2 = struct.unpack_from(f"<{h2_dim * h1_dim}f", self.payload, cursor)
            cursor += h2_dim * h1_dim * 4
            b2 = struct.unpack_from(f"<{h2_dim}f", self.payload, cursor)
            cursor += h2_dim * 4
            w3 = struct.unpack_from(f"<{h2_dim}f", self.payload, cursor)
            cursor += h2_dim * 4
            b3 = struct.unpack_from("<f", self.payload, cursor)[0]

            h1 = []
            for r in range(h1_dim):
                s = sum(f32(w1[r * f_dim + c] * x[c]) for c in range(f_dim)) + b1[r]
                h1.append(f32(s) if s > 0.0 else 0.0)
            h2 = []
            for r in range(h2_dim):
                s = sum(f32(w2[r * h1_dim + c] * h1[c]) for c in range(h1_dim)) + b2[r]
                h2.append(f32(s) if s > 0.0 else 0.0)
            raw_out = f32(sum(f32(w3[c] * h2[c]) for c in range(h2_dim)) + b3)
        else:
            n_trees, n_nodes = self.layer_sizes[0], self.layer_sizes[1]
            t_sum = 0.0
            for _ in range(n_trees):
                tree_bytes = self.payload[cursor:cursor + n_nodes * 16]
                cursor += n_nodes * 16
                idx = 0
                for _step in range(n_nodes):
                    fi, lc, rc, is_lf, tv, _ = struct.unpack_from("<hhhHfI", tree_bytes, idx * 16)
                    if is_lf != 0:
                        t_sum = f32(t_sum + tv)
                        break
                    nxt = lc if x[fi] <= tv else rc
                    if nxt <= idx or nxt >= n_nodes:
                        break
                    idx = nxt
            raw_out = t_sum

        scale = self.out_scale if abs(self.out_scale) > 1.0e-8 else 1.0
        return float(f32(f32(raw_out * scale) + self.out_bias))


# ---------------------------------------------------------------------------
# Test Suite
# ---------------------------------------------------------------------------

class TestTrainerPipeline(unittest.TestCase):

    def test_01_five_pathology_diagnostics_and_v3ai_snapshot_pipe_format(self) -> None:
        raw_rows = generate_synthetic_snapshots()

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            jsonl_path = tmp_dir / "snapshots.jsonl"
            csv_path = tmp_dir / "snapshots.csv"
            pipe_log_path = tmp_dir / "paradox_debug.log"

            lines = [json.dumps(r, ensure_ascii=False) for r in raw_rows]
            lines.append(json.dumps({
                "record_type": "cpp_decision",
                "country_id": "C_01",
                "year": 1842,
                "mode": "planner",
                "candidates_evaluated": 1280,
                "interventions": 94,
                "fallback_count": 0,
                "eval_time_us": 0.87,
            }))
            jsonl_path.write_text("\n".join(lines), encoding="utf-8")

            # Verify exact `V3AI_SNAPSHOT|...` Paradox Mod pipe log decoding!
            pipe_line = (
                '[22:10:00][jomini_effect.cpp:55]: "V3AI_SNAPSHOT|date=1841.1.1|id=12|tag=ANON_SERF|ai=1|rank=7|'
                'pop=52000000|gdp=24000000|gdp_pc=0.46|sol=8.70|lit=0.1420|states=20|infra_def_states=6|'
                'infra_gap=85.0|low_ma_states=7|debt=0.8200|default=1|short_mask=39|pricier_mask=63|'
                'empty_lvls=16|bldg_lvls=40|econ_law=1|land_law=1|gov_ig=1"'
            )
            pipe_log_path.write_text(pipe_line, encoding="utf-8")
            pipe_snaps, _ = telem.load_telemetry_inputs([pipe_log_path])
            self.assertEqual(len(pipe_snaps), 1)
            ps = pipe_snaps[0]
            self.assertEqual(ps.year, 1841)
            self.assertFalse(ps.is_human)
            self.assertTrue(ps.has_serfdom and ps.has_traditionalism)
            self.assertTrue(ps.in_default)
            self.assertGreater(ps.goods["coal"].price_rel, 0.65)     # bit 0 of short_mask=39
            self.assertGreater(ps.goods["steel"].price_rel, 0.65)    # bit 2 of short_mask=39
            self.assertGreater(ps.goods["engines"].price_rel, 0.65)  # bit 5 of short_mask=39
            self.assertEqual(telem.classify_historical_archetype(ps), telem.ARCHETYPE_SERF_LAND_EMPIRE)

            # Verify CSV format
            csv_fields = ["country_id", "year", "is_human", "gdp", "population", "literacy", "peasant_share", "has_serfdom", "price_coal", "empty_factory_rate"]
            with csv_path.open("w", encoding="utf-8", newline="") as f_csv:
                writer = csv.DictWriter(f_csv, fieldnames=csv_fields)
                writer.writeheader()
                writer.writerow({
                    "country_id": "CSV_SERF",
                    "year": 1840,
                    "is_human": "false",
                    "gdp": 25000000,
                    "population": 45000000,
                    "literacy": 15.0,
                    "peasant_share": 75.0,
                    "has_serfdom": "true",
                    "price_coal": 0.70,
                    "empty_factory_rate": 40.0,
                })
            csv_snaps, _ = telem.load_telemetry_inputs([csv_path])
            self.assertEqual(len(csv_snaps), 1)
            self.assertAlmostEqual(csv_snaps[0].literacy, 0.15, places=4)

            # Run full 5-pathology report on JSONL
            snaps, cpp_recs = telem.load_telemetry_inputs([jsonl_path])
            report = telem.analyze_telemetry(snaps, cpp_recs, exclude_humans=True)

            self.assertEqual(report["meta"]["countries_analyzed"], 5)
            self.assertEqual(report["meta"]["country_years_analyzed"], 60)

            trajs = report["pathology_5_historical_differentiation"]["country_trajectories"]
            self.assertEqual(trajs["C_01"]["initial_archetype"], telem.ARCHETYPE_MARITIME_INDUSTRIAL)
            self.assertEqual(trajs["C_02"]["initial_archetype"], telem.ARCHETYPE_COAL_IRON_CATCHUP)
            self.assertEqual(trajs["C_03"]["initial_archetype"], telem.ARCHETYPE_SERF_LAND_EMPIRE)
            self.assertEqual(trajs["C_04"]["initial_archetype"], telem.ARCHETYPE_NEW_WORLD_FRONTIER)
            self.assertEqual(trajs["C_05"]["initial_archetype"], telem.ARCHETYPE_NICHE_SPECIALIST)

            p1 = report["pathology_1_industrial_shortages"]
            broken_edges = {item["edge"] for item in p1["top_broken_supply_chains"]}
            self.assertIn("coal -> steel", broken_edges)
            self.assertIn("steel -> engines", broken_edges)

            p5 = report["pathology_5_historical_differentiation"]
            self.assertGreaterEqual(p5["serf_premature_heavy_industry_count"], 10)
            self.assertFalse(p5["global_homogenization_anomaly"])
            self.assertLess(p5["mean_cross_archetype_cosine_similarity"], 0.94)

            # Verify priors match exact `v3_hist_smart_ai.ini` section.key names
            priors = report["optimizer_priors"]
            self.assertGreater(priors.get("planner.bottleneck_relief_weight", 0.0), 0.0)
            self.assertLess(priors.get("history.serfdom_urban_industry_damp", 0.0), 0.0)

    def test_02_cma_es_and_coord_search_optimizer_closed_loop(self) -> None:
        target_params = {
            "planner.bottleneck_relief_weight": 2.65,
            "planner.qualification_shortage_penalty": 3.10,
            "planner.infra_deficit_railway_boost": 3.40,
            "planner.debt_safety_threshold": 0.48,
            "history.serfdom_urban_industry_damp": 0.25,
            "history.traditionalism_advanced_damp": 0.24,
        }
        target_u = hopt.params_dict_to_unit_vec(target_params)

        def synthetic_vic3_eval(params: Dict[str, float]) -> Dict[str, Any]:
            u = hopt.params_dict_to_unit_vec(params)
            dist_sq = float(np.mean((u - target_u) ** 2))
            smart = max(0.0, 92.0 - 140.0 * dist_sq)
            hist = max(0.0, 90.0 - 130.0 * dist_sq)
            serf_v = 2 if params["history.serfdom_urban_industry_damp"] > 0.65 else 0
            return {
                "scores": {"SmartnessScore": smart, "HistoryScore": hist},
                "PerfPenalty": 1.1,
                "pathology_5_historical_differentiation": {
                    "global_homogenization_anomaly": False,
                    "serf_premature_heavy_industry_count": serf_v,
                },
            }

        priors = {
            "planner.bottleneck_relief_weight": +0.45,
            "planner.qualification_shortage_penalty": +0.40,
            "history.serfdom_urban_industry_damp": -0.45,
            "history.traditionalism_advanced_damp": -0.40,
        }

        uncalibrated = {sp.full_name: sp.default for sp in hopt.DEFAULT_PARAM_SPECS}
        uncalibrated["planner.bottleneck_relief_weight"] = 0.80
        uncalibrated["history.serfdom_urban_industry_damp"] = 0.78
        baseline_fitness = hopt.compute_scalar_fitness(synthetic_vic3_eval(uncalibrated))

        for algo in ("cma_es", "coord_search"):
            with tempfile.TemporaryDirectory() as tmp:
                tmp_dir = Path(tmp)
                state_path = tmp_dir / f"{algo}_state.json"
                opt = hopt.PlannerHyperparamOptimizer(
                    algorithm=algo,
                    base_params=uncalibrated,
                    batch_size=8,
                    sigma=0.20,
                    seed=1836,
                )

                for gen in range(7):
                    cands = opt.ask_candidates(diagnostic_priors=priors if gen == 0 else None)
                    ini_paths = opt.export_candidate_inis(cands, tmp_dir / f"gen_{gen}")
                    opt.save_state(state_path)
                    opt = hopt.PlannerHyperparamOptimizer.load_state(state_path)

                    parsed_cands = []
                    fitnesses = []
                    for p_ini in ini_paths:
                        p_loaded, _ = hopt.load_params_from_ini(p_ini)
                        parsed_cands.append(p_loaded)
                        fitnesses.append(hopt.compute_scalar_fitness(synthetic_vic3_eval(p_loaded)))
                    summary = opt.tell_results(parsed_cands, fitnesses)

                self.assertGreater(summary["global_best_fitness"], baseline_fitness + 15.0)

    def test_03_distillation_cawd_and_binary_parity(self) -> None:
        x, y_teach, r_ret, p_pen, g_ids = generate_synthetic_distillation_trajectories(
            n_groups=160, cands_per_group=4, feature_dim=24, seed=1836
        )
        ds = dist.prepare_counterfactual_distillation_targets(
            features=x,
            teacher_scores=y_teach,
            realized_returns=r_ret,
            pathology_penalties=p_pen,
            group_ids=g_ids,
        )

        mlp, mlp_metrics = dist.train_compact_mlp(ds, h1_dim=32, h2_dim=16, epochs=130, seed=1836)
        gbdt, gbdt_metrics = dist.train_fixed_gbdt(ds, num_trees=24, depth=3, lr=0.18, seed=1836)

        self.assertGreater(mlp_metrics["pearson_r"], 0.85)
        self.assertGreater(mlp_metrics["pairwise_concordance"], 0.82)
        self.assertGreater(gbdt_metrics["pearson_r"], 0.84)
        self.assertGreater(gbdt_metrics["pairwise_concordance"], 0.80)

        # Counterfactual sanity check under serfdom + 14% literacy
        serf_extract = np.array([
            1.20, 0.45, 0.05, 0.65, 1.40, 0.90, 0.05, 0.20,
            0.95, 0.80, 0.14, 0.25, 0.10, 0.05, 0.20, 0.10,
            0.00, 0.00, -0.50, 0.0, 1.0, 0.0, 0.0, 0.55,
        ], dtype=np.float32)
        serf_heavy = serf_extract.copy()
        serf_heavy[3] = 0.10
        serf_heavy[5] = 0.20
        serf_heavy[19] = 1.0
        serf_heavy[20] = 0.0

        self.assertGreater(mlp.predict(serf_extract), mlp.predict(serf_heavy) + 0.35)
        self.assertGreater(gbdt.predict(serf_extract), gbdt.predict(serf_heavy) + 0.35)

        mlp_blob = dist.export_mlp_binary(mlp)
        gbdt_blob = dist.export_gbdt_binary(gbdt)
        self.assertEqual(len(mlp_blob) % 16, 0)
        self.assertEqual(len(gbdt_blob) % 16, 0)

        sim_mlp = PureByteCppSimulator(mlp_blob)
        sim_gbdt = PureByteCppSimulator(gbdt_blob)

        for i in range(50):
            self.assertLess(abs(float(mlp.predict(x[i])) - sim_mlp.evaluate(x[i])), 1.0e-5)
            self.assertLess(abs(float(gbdt.predict(x[i])) - sim_gbdt.evaluate(x[i])), 1.0e-5)

        # Fail-Closed CRC32 corruption tests
        bad_hdr = bytearray(mlp_blob)
        bad_hdr[16] ^= 0x01
        with self.assertRaisesRegex(ValueError, "Header CRC32 mismatch"):
            dist.load_binary_model(bytes(bad_hdr))

        bad_pay = bytearray(gbdt_blob)
        bad_pay[96] ^= 0x02
        with self.assertRaisesRegex(ValueError, "Payload CRC32 mismatch"):
            dist.load_binary_model(bytes(bad_pay))

    def test_04_cli_and_live_ctypes_dll_interoperability(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)

            # 1) CLI pipeline: telemetry -> optimizer -> distiller
            snaps_jsonl = tmp_dir / "snaps.jsonl"
            snaps_jsonl.write_text("\n".join(json.dumps(r) for r in generate_synthetic_snapshots()), encoding="utf-8")
            diag_json = tmp_dir / "diag.json"
            self.assertEqual(telem.main(["--input", str(snaps_jsonl), "--out-json", str(diag_json), "--out-md", str(tmp_dir / "diag.md")]), 0)

            opt_state = tmp_dir / "opt.json"
            cands_dir = tmp_dir / "cands"
            self.assertEqual(hopt.main(["ask", "--state", str(opt_state), "--out-dir", str(cands_dir), "--batch-size", "4", "--diag-json", str(diag_json)]), 0)
            manifest = json.loads((cands_dir / "candidates_manifest.json").read_text(encoding="utf-8"))

            res_json = tmp_dir / "res.json"
            res_json.write_text(json.dumps([
                {"ini_path": str(cands_dir / item["ini_file"]), "metrics": {"scores": {"SmartnessScore": 78.0, "HistoryScore": 80.0}, "PerfPenalty": 0.5}}
                for item in manifest["candidates"]
            ]), encoding="utf-8")
            champ_ini = tmp_dir / "champion.ini"
            self.assertEqual(hopt.main(["tell", "--state", str(opt_state), "--results-json", str(res_json), "--export-champion-ini", str(champ_ini)]), 0)

            x, yt, rr, pp, gid = generate_synthetic_distillation_trajectories(n_groups=50, cands_per_group=4, seed=42)
            npz_path = tmp_dir / "traj.npz"
            np.savez(npz_path, features=x, teacher_scores=yt, realized_returns=rr, pathology_penalties=pp, group_ids=gid)
            w_dir = tmp_dir / "weights"
            self.assertEqual(dist.main(["--data", str(npz_path), "--model-type", "both", "--out-dir", str(w_dir), "--epochs", "60", "--trees", "16", "--depth", "3"]), 0)

            mlp_bin = (w_dir / "v3ai_mlp_32_16_1.bin").read_bytes()
            gbdt_bin = (w_dir / "v3ai_gbdt_fixed.bin").read_bytes()

            # 2) Direct ctypes verification against real compiled C++20 `v3_hist_smart_ai.dll`!
            dll_path = TRAINER_DIR.parent / "plugins" / "v3_hist_smart_ai" / "native" / "v3_hist_smart_ai.dll"
            if dll_path.exists():
                dll = ctypes.CDLL(str(dll_path))
                dll.v3ai_load_ini_text.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
                dll.v3ai_load_ini_text.restype = ctypes.c_int
                dll.v3ai_load_weights_buffer.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
                dll.v3ai_load_weights_buffer.restype = ctypes.c_int
                dll.v3ai_set_mode.argtypes = [ctypes.c_int]
                dll.v3ai_set_mode.restype = ctypes.c_int
                dll.v3ai_extract_features.argtypes = [ctypes.POINTER(CtypesCandidateInput), ctypes.POINTER(ctypes.c_float), ctypes.c_uint32]
                dll.v3ai_extract_features.restype = ctypes.c_int
                dll.v3ai_eval_candidate.argtypes = [ctypes.POINTER(CtypesCandidateInput), ctypes.POINTER(ctypes.c_int32)]
                dll.v3ai_eval_candidate.restype = ctypes.c_double

                # Verify exported `champion.ini` loads cleanly into the C++20 DLL
                ini_bytes = champ_ini.read_bytes()
                self.assertEqual(dll.v3ai_load_ini_text(ini_bytes, len(ini_bytes)), 0)

                cand = CtypesCandidateInput()
                cand.vanilla_score = 1.0
                cand.mp_role = 0
                cand.is_human_player = 0
                cand.econ_law_code = 3
                cand.land_law_code = 3
                cand.gov_ig_mask = (1 << 5)
                cand.building_category = 6
                cand.literacy_rate = 0.62
                cand.scaled_debt_ratio = 0.20
                cand.interest_to_income_ratio = 0.08
                cand.net_treasury_ratio = 0.05
                cand.cash_reserves_ratio = 0.30
                cand.state_available_labor_norm = 1.10
                cand.state_qualified_labor_ratio = 0.85
                cand.state_existing_empty_ratio = 0.04
                cand.state_infra_balance_norm = 0.30
                cand.state_market_access = 1.0
                cand.state_local_resource_potential = 0.70
                cand.expected_roi = 1.45
                cand.output_price_rel = 0.32
                cand.input_shortage_severity = 0.05
                cand.upstream_bottleneck_relief = 0.40
                for k in range(8):
                    cand.core_price_rel[k] = 0.12

                feat_buf = (ctypes.c_float * 24)()
                self.assertEqual(dll.v3ai_extract_features(ctypes.byref(cand), feat_buf, 24), 0)
                py_feat = np.array([feat_buf[i] for i in range(24)], dtype=np.float32)

                py_mlp, _ = dist.load_binary_model(mlp_bin)
                py_gbdt, _ = dist.load_binary_model(gbdt_bin)

                # Test MLP in real C++20 SSE2 DLL (`V3AI_MODE_NEURAL = 3`)
                self.assertEqual(dll.v3ai_load_weights_buffer(mlp_bin, len(mlp_bin)), 0)
                self.assertEqual(dll.v3ai_set_mode(3), 0)
                reason = ctypes.c_int32(0)
                cpp_mlp_out = dll.v3ai_eval_candidate(ctypes.byref(cand), ctypes.byref(reason))
                self.assertEqual(reason.value, 11)  # V3AI_REASON_NEURAL_MLP
                exp_mlp_clamped = max(0.05, min(4.50, float(py_mlp.predict(py_feat))))
                self.assertLess(abs(cpp_mlp_out - exp_mlp_clamped), 1.0e-5)

                # Test GBDT in real C++20 SSE2 DLL (`V3AI_MODE_NEURAL = 3`)
                self.assertEqual(dll.v3ai_load_weights_buffer(gbdt_bin, len(gbdt_bin)), 0)
                self.assertEqual(dll.v3ai_set_mode(3), 0)
                cpp_gbdt_out = dll.v3ai_eval_candidate(ctypes.byref(cand), ctypes.byref(reason))
                self.assertEqual(reason.value, 12)  # V3AI_REASON_NEURAL_GBDT
                exp_gbdt_clamped = max(0.05, min(4.50, float(py_gbdt.predict(py_feat))))
                self.assertLess(abs(cpp_gbdt_out - exp_gbdt_clamped), 1.0e-5)

                # Test Fail-Closed CRC32 corruption rejection in real C++20 DLL
                corrupted = bytearray(mlp_bin)
                corrupted[100] ^= 0x08
                self.assertNotEqual(dll.v3ai_load_weights_buffer(bytes(corrupted), len(corrupted)), 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
