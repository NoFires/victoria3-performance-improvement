#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Victoria 3 (1.15.3) Explicit Planner Hyperparameter Optimizer.

Implements two derivative-free optimization engines operating in normalized
box-constrained parameter space [0, 1]^D with diagnostic-prior injection:
  1. (mu/mu_w, lambda)-CMA-ES (Covariance Matrix Adaptation Evolution Strategy)
     with cumulative step-size adaptation (CSA), rank-1 + rank-mu covariance
     updates, eigendecomposition conditioning guards, and reflective box bounds;
  2. Adaptive Coordinate & Pattern Search (Rosenbrock/Compass style) with
     per-axis step-size adaptation and directional momentum steps.

Covers the five planner control domains:
  - [supply_chain]: industrial bottleneck & upstream bootstrap weights
  - [roi_discount]: marginal ROI, payback discounting & small-market price damping
  - [employment_guard]: literacy/qualification thresholds & empty-factory vetoes
  - [infra_fiscal]: market-access repair urgency, debt safety valve & cash-hoard anti-idle
  - [historical_modulation]: state-driven institutional & resource comparative advantage

Exports clean `.ini` candidate files 100% compatible with `V3ModFramework/sdk/v3mf_ini.h`
(including an optional `[fixed_point_100k]` integer mirror section for `v3mf_ini_get_int`).

Zero heavy external dependencies: Python standard library + NumPy only.
"""

from __future__ import annotations

import argparse
import json
import math
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Sequence, Tuple

import numpy as np


# ---------------------------------------------------------------------------
# Parameter Specification & Default 20-D Planner Search Space
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class ParamSpec:
    section: str
    key: str
    lower: float
    upper: float
    default: float
    description: str

    @property
    def full_name(self) -> str:
        return f"{self.section}.{self.key}"


DEFAULT_PARAM_SPECS: Tuple[ParamSpec, ...] = (
    # [planner] - Explicit economic, supply-chain, recruitment, infra & fiscal parameters
    # Exact 1:1 section/key alignment with `v3_hist_smart_ai.ini` and `V3AiPlannerParams`
    ParamSpec("planner", "roi_weight", 0.25, 3.00, 1.25, "Marginal weekly ROI base weight"),
    ParamSpec("planner", "output_price_signal_weight", 0.15, 2.50, 0.85, "Output good market price deviation signal weight"),
    ParamSpec("planner", "bottleneck_relief_weight", 0.50, 4.00, 1.65, "Core industrial supply-chain bottleneck relief bonus"),
    ParamSpec("planner", "input_starvation_penalty", 0.30, 3.50, 1.40, "Penalty on downstream expansion when upstream inputs starve"),
    ParamSpec("planner", "qualification_shortage_penalty", 0.40, 4.50, 1.80, "Penalty when state literacy/qualifications cannot staff advanced PMs"),
    ParamSpec("planner", "existing_empty_factory_penalty", 0.50, 5.00, 2.40, "Veto penalty when state already has unfilled non-subsistence factories"),
    ParamSpec("planner", "low_labor_pool_penalty", 0.20, 3.00, 1.10, "Penalty when state available peasant/unemployed labor pool is depleted"),
    ParamSpec("planner", "infra_deficit_railway_boost", 0.60, 5.00, 2.20, "Emergency boost for railways under infrastructure/market-access deficit"),
    ParamSpec("planner", "infra_deficit_port_boost", 0.50, 4.00, 1.75, "Emergency boost for ports under coastal infra or convoy deficit"),
    ParamSpec("planner", "infra_deficit_factory_penalty", 0.30, 3.50, 1.35, "Damping on new infra-consuming factories in isolated states"),
    ParamSpec("planner", "admin_tax_waste_boost", 0.40, 3.50, 1.60, "Paper & government administration boost under bureaucracy/tax waste"),
    ParamSpec("planner", "debt_safety_threshold", 0.25, 0.85, 0.55, "Scaled debt-to-credit threshold triggering fiscal throttling"),
    ParamSpec("planner", "debt_crisis_penalty", 0.50, 4.50, 2.10, "Throttle penalty above debt safety threshold"),
    ParamSpec("planner", "interest_burden_penalty", 0.30, 4.00, 1.50, "Fiscal damping against high weekly interest-to-income ratio"),
    ParamSpec("planner", "surplus_construction_boost", 0.10, 1.80, 0.45, "Expansion boost when cash reserves fill up with positive surplus"),
    # [history] - State-driven institutional, literacy, ruling-IG & resource modulation (ZERO TAG)
    ParamSpec("history", "traditionalism_advanced_damp", 0.10, 0.90, 0.52, "Damping on advanced heavy/machinery buildings under Traditionalism"),
    ParamSpec("history", "serfdom_urban_industry_damp", 0.10, 0.90, 0.58, "Damping on urban heavy industry under Serfdom/Manorialism"),
    ParamSpec("history", "low_literacy_threshold", 0.16, 0.42, 0.28, "National literacy gate below which engineer-heavy industries are damped"),
    ParamSpec("history", "low_literacy_advanced_damp", 0.10, 0.90, 0.50, "Heavy/advanced industry multiplier below low_literacy_threshold"),
    ParamSpec("history", "laissez_faire_industry_boost", 0.90, 1.80, 1.22, "Private-capital industrial chain synergy under Laissez-Faire"),
    ParamSpec("history", "interventionism_heavy_boost", 0.90, 1.75, 1.15, "Directed heavy/rail synergy under Interventionism"),
    ParamSpec("history", "landowner_agrarian_bias", 0.85, 1.85, 1.20, "Agrarian/plantation affinity when Landowners are in government"),
    ParamSpec("history", "landowner_heavy_industry_damp", 0.45, 1.05, 0.82, "Heavy-industry restraint when Landowners dominate government"),
    ParamSpec("history", "industrialist_chain_boost", 0.95, 1.90, 1.25, "Coal-iron-steel-engine chain boost when Industrialists govern"),
    ParamSpec("history", "intelligentsia_admin_uni_boost", 0.90, 1.80, 1.18, "University & administration affinity when Intelligentsia govern"),
    ParamSpec("history", "local_resource_endowment_boost", 0.85, 2.20, 1.30, "Comparative-advantage multiplier for local mine/forestry/arable richness"),
)


# ---------------------------------------------------------------------------
# Coordinate Normalization & INI Serialization Helpers
# ---------------------------------------------------------------------------

def params_dict_to_unit_vec(params: Dict[str, float], specs: Sequence[ParamSpec] = DEFAULT_PARAM_SPECS) -> np.ndarray:
    u = np.zeros(len(specs), dtype=np.float64)
    for i, sp in enumerate(specs):
        val = params.get(sp.full_name, params.get(sp.key, sp.default))
        span = max(1.0e-9, sp.upper - sp.lower)
        u[i] = max(0.0, min(1.0, (float(val) - sp.lower) / span))
    return u


def unit_vec_to_params_dict(u: np.ndarray, specs: Sequence[ParamSpec] = DEFAULT_PARAM_SPECS) -> Dict[str, float]:
    out: Dict[str, float] = {}
    for i, sp in enumerate(specs):
        ui = max(0.0, min(1.0, float(u[i])))
        val = sp.lower + ui * (sp.upper - sp.lower)
        out[sp.full_name] = round(val, 6)
    return out


def reflect_to_unit_box(u: np.ndarray) -> np.ndarray:
    """Reflective boundary handling into [0, 1]^D so covariance steps don't stick on walls."""
    r = np.asarray(u, dtype=np.float64).copy()
    # Fold into [0, 2] then mirror [1, 2] -> [1, 0]
    r = np.mod(r, 2.0)
    r = np.where(r > 1.0, 2.0 - r, r)
    return np.clip(r, 0.0, 1.0)


def parse_ini_text(text: str) -> Dict[str, Dict[str, str]]:
    """Parse an INI string following the exact rules of `sdk/v3mf_ini.h`."""
    if text.startswith("\ufeff"):
        text = text[1:]
    sections: Dict[str, Dict[str, str]] = {}
    cur_sec = ""
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if line.startswith("[") and "]" in line:
            cur_sec = line[1:line.index("]")].strip().lower()
            sections.setdefault(cur_sec, {})
            continue
        if "=" not in line:
            continue
        k_part, v_part = line.split("=", 1)
        key = k_part.strip().lower()
        if not key:
            continue
        val = v_part.strip()
        if len(val) >= 2 and val[0] in ('"', "'") and val[-1] == val[0]:
            val = val[1:-1]
        else:
            for idx, ch in enumerate(val):
                if ch in ("#", ";") and (idx == 0 or val[idx - 1] in (" ", "\t")):
                    val = val[:idx].strip()
                    break
        sections.setdefault(cur_sec, {})[key] = val
    return sections


def load_params_from_ini(
    ini_path: Path,
    specs: Sequence[ParamSpec] = DEFAULT_PARAM_SPECS,
) -> Tuple[Dict[str, float], Dict[str, Dict[str, str]]]:
    """Load tunable parameters and preserve non-tuned sections/keys from an existing INI file."""
    parsed = parse_ini_text(ini_path.read_text(encoding="utf-8-sig"))
    fp_sec = parsed.get("fixed_point_100k", {})
    params: Dict[str, float] = {}
    for sp in specs:
        sec_map = parsed.get(sp.section.lower(), {})
        raw_v = sec_map.get(sp.key.lower())
        if raw_v is not None:
            try:
                params[sp.full_name] = float(raw_v)
                continue
            except ValueError:
                pass
        fp_key = f"{sp.section}_{sp.key}".lower()
        if fp_key in fp_sec:
            try:
                params[sp.full_name] = int(fp_sec[fp_key]) / 100000.0
                continue
            except ValueError:
                pass
        params[sp.full_name] = sp.default
    return params, parsed


def render_candidate_ini(
    params: Dict[str, float],
    specs: Sequence[ParamSpec] = DEFAULT_PARAM_SPECS,
    candidate_id: str = "cand_00",
    generation: int = 0,
    algorithm: str = "cma_es",
    preserved_sections: Optional[Dict[str, Dict[str, str]]] = None,
    emit_fixed_point_100k: bool = True,
) -> str:
    """
    Render a clean, deterministic `.ini` file 100% compatible with `sdk/v3mf_ini.h`.
    Provides standard float keys per section and an optional `[fixed_point_100k]`
    section scaled by 100,000 for zero-float `v3mf_ini_get_int` C/C++ consumers.
    """
    lines: List[str] = [
        "# V3ModFramework - v3_hist_smart_ai Candidate Configuration",
        f"# candidate_id = {candidate_id} | generation = {generation} | optimizer = {algorithm}",
        "# Generated by trainer/hyperparam_optimizer.py (compatible with sdk/v3mf_ini.h)",
        "",
    ]

    tuned_sec_keys = {(sp.section.lower(), sp.key.lower()) for sp in specs}

    # Emit preserved non-tuned sections first (e.g., [general] mode = planner)
    if preserved_sections:
        for sec, kv in preserved_sections.items():
            if sec == "fixed_point_100k":
                continue
            untuned_items = [(k, v) for k, v in kv.items() if (sec, k) not in tuned_sec_keys]
            if not untuned_items:
                continue
            if sec:
                lines.append(f"[{sec}]")
            for k, v in untuned_items:
                lines.append(f"{k} = {v}")
            lines.append("")
    else:
        lines.extend([
            "[general]",
            "mode = planner",
            "neural_fallback = planner",
            "exempt_human_player = true",
            "telemetry_sample_stride = 1",
            "weights_rel_path = weights/v3ai_model.bin",
            "",
        ])

    # Group specs by section in canonical order
    grouped: Dict[str, List[ParamSpec]] = {}
    for sp in specs:
        grouped.setdefault(sp.section, []).append(sp)

    for sec, sec_specs in grouped.items():
        lines.append(f"[{sec}]")
        for sp in sec_specs:
            val = float(params.get(sp.full_name, sp.default))
            val = max(sp.lower, min(sp.upper, val))
            lines.append(f"{sp.key} = {val:.6f} ; [{sp.lower:.2f}, {sp.upper:.2f}] {sp.description}")
        if sec == "planner" and (not preserved_sections or "min_score_multiplier" not in preserved_sections.get("planner", {})):
            lines.append("min_score_multiplier = 0.050000")
            lines.append("max_score_multiplier = 4.500000")
        lines.append("")

    if emit_fixed_point_100k:
        lines.append("[fixed_point_100k]")
        for sp in specs:
            val = float(params.get(sp.full_name, sp.default))
            val = max(sp.lower, min(sp.upper, val))
            fp_val = int(round(val * 100000.0))
            lines.append(f"{sp.section}_{sp.key} = {fp_val}")
        lines.append("")

    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Multi-Objective Scalarized Fitness Function (with Safety & History Barriers)
# ---------------------------------------------------------------------------

def compute_scalar_fitness(
    metrics: Dict[str, Any],
    smartness_weight: float = 0.52,
    history_weight: float = 0.48,
    max_perf_penalty_pct: float = 5.0,
) -> float:
    """
    Compute a unified maximization objective combining SmartnessScore and HistoryScore
    while enforcing hard barrier penalties against >5% performance regression,
    anachronistic serfdom heavy-industrialization, or global structural homogenization.
    """
    scores_sub = metrics.get("scores", metrics)
    smart = float(scores_sub.get("SmartnessScore", scores_sub.get("smartness_score", 0.0)))
    hist = float(scores_sub.get("HistoryScore", scores_sub.get("history_score", 0.0)))
    perf_pen = float(metrics.get("PerfPenalty", metrics.get("perf_penalty_pct", 0.0)))

    # Balanced weighted mean + anti-lopsidedness penalty if one axis lags >18 pts behind
    base = smartness_weight * smart + history_weight * hist
    imbalance = max(0.0, abs(smart - hist) - 18.0)
    imbalance_pen = 0.25 * imbalance

    # Performance barrier: <= 5.0% incurs mild slope; > 5.0% incurs steep quadratic rejection
    if perf_pen <= 0.0:
        perf_cost = 0.0
    elif perf_pen <= max_perf_penalty_pct:
        perf_cost = 0.4 * perf_pen
    else:
        over = perf_pen - max_perf_penalty_pct
        perf_cost = 2.0 + 6.0 * over + 1.5 * (over ** 2)

    # Anti-anachronism & VETO barrier from telemetry report if embedded
    veto_cost = 0.0
    if metrics.get("veto", False) or metrics.get("audit_veto", False):
        veto_cost += 60.0
    p5 = metrics.get("pathology_5_historical_differentiation", {})
    if p5.get("global_homogenization_anomaly", False):
        veto_cost += 20.0
    veto_cost += 8.0 * int(p5.get("serf_premature_heavy_industry_count", 0))

    return float(base - imbalance_pen - perf_cost - veto_cost)


# ---------------------------------------------------------------------------
# Engine A: (mu/mu_w, lambda)-CMA-ES Optimizer in Unit Hypercube [0, 1]^D
# ---------------------------------------------------------------------------

class CmaEsEngine:
    """Pure NumPy (mu/mu_w, lambda)-CMA-ES with serializable state."""

    def __init__(
        self,
        mean_u: np.ndarray,
        sigma: float = 0.18,
        pop_size: Optional[int] = None,
        seed: int = 1836,
    ) -> None:
        self.dim = int(mean_u.shape[0])
        self.mean = np.clip(np.asarray(mean_u, dtype=np.float64), 0.0, 1.0)
        self.sigma = float(max(1.0e-4, min(0.5, sigma)))
        self.lam = int(pop_size) if pop_size is not None and pop_size >= 4 else (4 + int(3.0 * math.log(max(2, self.dim))))
        self.mu = max(2, self.lam // 2)

        raw_w = np.log(self.mu + 0.5) - np.log(np.arange(1, self.mu + 1, dtype=np.float64))
        self.weights = raw_w / np.sum(raw_w)
        self.mu_eff = float(1.0 / np.sum(self.weights ** 2))

        # Strategy adaptation constants (Hansen 2016)
        self.c_sigma = (self.mu_eff + 2.0) / (self.dim + self.mu_eff + 5.0)
        self.d_sigma = 1.0 + 2.0 * max(0.0, math.sqrt((self.mu_eff - 1.0) / (self.dim + 1.0)) - 1.0) + self.c_sigma
        self.c_c = (4.0 + self.mu_eff / self.dim) / (self.dim + 4.0 + 2.0 * self.mu_eff / self.dim)
        self.c_1 = 2.0 / ((self.dim + 1.3) ** 2 + self.mu_eff)
        self.c_mu = min(
            1.0 - self.c_1,
            2.0 * (self.mu_eff - 2.0 + 1.0 / self.mu_eff) / ((self.dim + 2.0) ** 2 + self.mu_eff),
        )
        self.chi_n = math.sqrt(self.dim) * (1.0 - 1.0 / (4.0 * self.dim) + 1.0 / (21.0 * (self.dim ** 2)))

        self.p_sigma = np.zeros(self.dim, dtype=np.float64)
        self.p_c = np.zeros(self.dim, dtype=np.float64)
        self.cov = np.eye(self.dim, dtype=np.float64)
        self.generation = 0
        self.seed = int(seed)
        self.rng = np.random.default_rng(self.seed)

        self.best_u = self.mean.copy()
        self.best_fitness = -1.0e18
        self.pending_candidates: Optional[np.ndarray] = None

    def _eigen_factor(self) -> Tuple[np.ndarray, np.ndarray, np.ndarray]:
        sym_c = 0.5 * (self.cov + self.cov.T)
        eigvals, eigvecs = np.linalg.eigh(sym_c)
        # Condition number & positive-definiteness guard
        eigvals = np.clip(eigvals, 1.0e-10, 1.0e6)
        if float(np.max(eigvals) / np.min(eigvals)) > 1.0e8:
            floor = float(np.max(eigvals)) * 1.0e-8
            eigvals = np.maximum(eigvals, floor)
        d_diag = np.sqrt(eigvals)
        inv_sqrt_c = eigvecs @ np.diag(1.0 / d_diag) @ eigvecs.T
        return eigvecs, d_diag, inv_sqrt_c

    def ask(self, prior_delta_u: Optional[np.ndarray] = None) -> np.ndarray:
        """Sample `lambda` candidate vectors in [0, 1]^D (optionally injecting 1 diagnostic prior step)."""
        b_mat, d_diag, _ = self._eigen_factor()
        candidates = np.zeros((self.lam, self.dim), dtype=np.float64)

        start_idx = 0
        if prior_delta_u is not None and np.linalg.norm(prior_delta_u) > 1.0e-8:
            # Candidate 0 follows diagnostic pathology prior step from current best/mean
            anchor = self.best_u if self.best_fitness > -1.0e17 else self.mean
            candidates[0] = reflect_to_unit_box(anchor + prior_delta_u)
            start_idx = 1
        elif self.best_fitness > -1.0e17:
            # Low-budget elitist anchor: preserve global best so covariance mean never drifts worse
            candidates[0] = self.best_u.copy()
            start_idx = 1

        for k in range(start_idx, self.lam):
            z = self.rng.standard_normal(self.dim)
            step = b_mat @ (d_diag * z)
            candidates[k] = reflect_to_unit_box(self.mean + self.sigma * step)

        self.pending_candidates = candidates.copy()
        return candidates

    def tell(self, candidates_u: np.ndarray, fitnesses: Sequence[float]) -> None:
        """Update CMA-ES distribution given evaluated candidate vectors (maximization)."""
        x = np.asarray(candidates_u, dtype=np.float64)
        fit = np.asarray(fitnesses, dtype=np.float64)
        if x.shape[0] != fit.shape[0] or x.shape[0] < self.mu:
            raise ValueError(f"CMA-ES tell expected at least {self.mu} evaluated candidates, got {x.shape[0]}.")

        # Sort descending (maximization)
        order = np.argsort(-fit)
        x_sorted = x[order]
        fit_sorted = fit[order]

        if float(fit_sorted[0]) > self.best_fitness:
            self.best_fitness = float(fit_sorted[0])
            self.best_u = x_sorted[0].copy()

        old_mean = self.mean.copy()
        elite = x_sorted[:self.mu]
        self.mean = np.clip(np.sum(elite * self.weights[:, None], axis=0), 0.0, 1.0)

        _, _, inv_sqrt_c = self._eigen_factor()
        y_w = (self.mean - old_mean) / max(self.sigma, 1.0e-10)

        # Cumulative step-size control path p_sigma
        self.p_sigma = (
            (1.0 - self.c_sigma) * self.p_sigma
            + math.sqrt(self.c_sigma * (2.0 - self.c_sigma) * self.mu_eff) * (inv_sqrt_c @ y_w)
        )
        norm_ps = float(np.linalg.norm(self.p_sigma))

        self.generation += 1
        h_sigma_thresh = (1.4 + 2.0 / (self.dim + 1.0)) * self.chi_n * math.sqrt(
            1.0 - (1.0 - self.c_sigma) ** (2 * self.generation)
        )
        h_sigma = 1.0 if norm_ps < h_sigma_thresh else 0.0

        # Covariance evolution path p_c
        self.p_c = (
            (1.0 - self.c_c) * self.p_c
            + h_sigma * math.sqrt(self.c_c * (2.0 - self.c_c) * self.mu_eff) * y_w
        )

        # Rank-1 + Rank-mu covariance update
        artmp = (elite - old_mean[None, :]) / max(self.sigma, 1.0e-10)
        rank_mu_mat = np.zeros((self.dim, self.dim), dtype=np.float64)
        for i in range(self.mu):
            vi = artmp[i][:, None]
            rank_mu_mat += self.weights[i] * (vi @ vi.T)

        delta_h = (1.0 - h_sigma) * self.c_c * (2.0 - self.c_c)
        self.cov = (
            (1.0 - self.c_1 - self.c_mu + self.c_1 * delta_h) * self.cov
            + self.c_1 * np.outer(self.p_c, self.p_c)
            + self.c_mu * rank_mu_mat
        )
        self.cov = 0.5 * (self.cov + self.cov.T)

        # Step-size update clamped to safe exploration window
        self.sigma *= math.exp((self.c_sigma / self.d_sigma) * (norm_ps / self.chi_n - 1.0))
        self.sigma = float(max(0.015, min(0.45, self.sigma)))
        self.pending_candidates = None

    def to_state_dict(self) -> Dict[str, Any]:
        return {
            "engine": "cma_es",
            "dim": self.dim,
            "mean": self.mean.tolist(),
            "sigma": self.sigma,
            "lam": self.lam,
            "p_sigma": self.p_sigma.tolist(),
            "p_c": self.p_c.tolist(),
            "cov": self.cov.tolist(),
            "generation": self.generation,
            "seed": self.seed + self.generation * 97 + 1,
            "best_u": self.best_u.tolist(),
            "best_fitness": self.best_fitness,
            "pending_candidates": self.pending_candidates.tolist() if self.pending_candidates is not None else None,
        }

    @classmethod
    def from_state_dict(cls, d: Dict[str, Any]) -> "CmaEsEngine":
        obj = cls(
            mean_u=np.array(d["mean"], dtype=np.float64),
            sigma=float(d["sigma"]),
            pop_size=int(d["lam"]),
            seed=int(d.get("seed", 1836)),
        )
        obj.p_sigma = np.array(d["p_sigma"], dtype=np.float64)
        obj.p_c = np.array(d["p_c"], dtype=np.float64)
        obj.cov = np.array(d["cov"], dtype=np.float64)
        obj.generation = int(d["generation"])
        obj.best_u = np.array(d["best_u"], dtype=np.float64)
        obj.best_fitness = float(d["best_fitness"])
        if d.get("pending_candidates") is not None:
            obj.pending_candidates = np.array(d["pending_candidates"], dtype=np.float64)
        return obj


# ---------------------------------------------------------------------------
# Engine B: Adaptive Coordinate & Pattern Search in Unit Hypercube [0, 1]^D
# ---------------------------------------------------------------------------

class AdaptiveCoordinateSearchEngine:
    """
    Adaptive Coordinate Search with per-axis step sizes, cyclic/priority axis batching,
    diagnostic-prior probe, and Hooke-Jeeves pattern acceleration step.
    Ideal when game evaluations per iteration are small (e.g. batch_size = 4..8).
    """

    def __init__(
        self,
        init_u: np.ndarray,
        init_step: float = 0.14,
        batch_size: int = 6,
    ) -> None:
        self.dim = int(init_u.shape[0])
        self.center_u = np.clip(np.asarray(init_u, dtype=np.float64), 0.0, 1.0)
        self.steps = np.full(self.dim, max(0.01, min(0.40, float(init_step))), dtype=np.float64)
        self.batch_size = max(2, int(batch_size))
        self.cursor = 0
        self.generation = 0
        self.best_fitness = -1.0e18
        self.momentum_dir = np.zeros(self.dim, dtype=np.float64)
        self.pending_axes: List[int] = []
        self.pending_candidates: Optional[np.ndarray] = None

    def ask(self, prior_delta_u: Optional[np.ndarray] = None) -> np.ndarray:
        cands: List[np.ndarray] = []
        probed_axes: List[int] = []

        # Slot 0: If first evaluation ever, include exact baseline center; otherwise pattern or prior step
        if self.best_fitness <= -1.0e17:
            cands.append(self.center_u.copy())
            probed_axes.append(-1)
        elif prior_delta_u is not None and np.linalg.norm(prior_delta_u) > 1.0e-8:
            cands.append(np.clip(self.center_u + prior_delta_u, 0.0, 1.0))
            probed_axes.append(-2)
        elif np.linalg.norm(self.momentum_dir) > 1.0e-8:
            cands.append(np.clip(self.center_u + 1.25 * self.momentum_dir, 0.0, 1.0))
            probed_axes.append(-3)

        # Prioritize axes with non-zero diagnostic prior, then cycle through all coordinates
        axis_queue: List[int] = []
        if prior_delta_u is not None:
            ranked = np.argsort(-np.abs(prior_delta_u))
            for idx in ranked:
                if abs(float(prior_delta_u[idx])) > 1.0e-6:
                    axis_queue.append(int(idx))

        for offset in range(self.dim):
            ax = (self.cursor + offset) % self.dim
            if ax not in axis_queue:
                axis_queue.append(ax)

        ax_ptr = 0
        while len(cands) < self.batch_size and ax_ptr < len(axis_queue):
            ax = axis_queue[ax_ptr]
            ax_ptr += 1
            delta = float(self.steps[ax])

            # Plus probe
            if self.center_u[ax] + 1.0e-6 < 1.0:
                p_plus = self.center_u.copy()
                p_plus[ax] = min(1.0, p_plus[ax] + delta)
                cands.append(p_plus)
                probed_axes.append(ax)
                if len(cands) >= self.batch_size:
                    break

            # Minus probe
            if self.center_u[ax] - 1.0e-6 > 0.0:
                p_minus = self.center_u.copy()
                p_minus[ax] = max(0.0, p_minus[ax] - delta)
                cands.append(p_minus)
                probed_axes.append(ax)

        self.cursor = (self.cursor + max(1, ax_ptr)) % self.dim
        mat = np.vstack(cands)
        self.pending_axes = probed_axes
        self.pending_candidates = mat.copy()
        return mat

    def tell(self, candidates_u: np.ndarray, fitnesses: Sequence[float]) -> None:
        x = np.asarray(candidates_u, dtype=np.float64)
        fit = np.asarray(fitnesses, dtype=np.float64)
        best_idx = int(np.argmax(fit))
        best_val = float(fit[best_idx])

        improved_axes = set()
        if best_val > self.best_fitness + 1.0e-9:
            prev_center = self.center_u.copy()
            was_initialized = self.best_fitness > -1.0e17
            self.best_fitness = best_val
            self.center_u = x[best_idx].copy()
            if was_initialized:
                self.momentum_dir = self.center_u - prev_center
                for ax in range(self.dim):
                    if abs(self.center_u[ax] - prev_center[ax]) > 1.0e-7:
                        improved_axes.add(ax)
                        self.steps[ax] = min(0.35, self.steps[ax] * 1.25)
        else:
            self.momentum_dir *= 0.3

        # Shrink step sizes on axes that were probed in this batch without improvement
        probed_set = {ax for ax in self.pending_axes if ax >= 0}
        for ax in probed_set:
            if ax not in improved_axes:
                self.steps[ax] = max(0.01, self.steps[ax] * 0.55)

        self.generation += 1
        self.pending_candidates = None
        self.pending_axes = []

    def to_state_dict(self) -> Dict[str, Any]:
        return {
            "engine": "coord_search",
            "dim": self.dim,
            "center_u": self.center_u.tolist(),
            "steps": self.steps.tolist(),
            "batch_size": self.batch_size,
            "cursor": self.cursor,
            "generation": self.generation,
            "best_fitness": self.best_fitness,
            "momentum_dir": self.momentum_dir.tolist(),
            "pending_axes": self.pending_axes,
            "pending_candidates": self.pending_candidates.tolist() if self.pending_candidates is not None else None,
        }

    @classmethod
    def from_state_dict(cls, d: Dict[str, Any]) -> "AdaptiveCoordinateSearchEngine":
        obj = cls(
            init_u=np.array(d["center_u"], dtype=np.float64),
            batch_size=int(d["batch_size"]),
        )
        obj.steps = np.array(d["steps"], dtype=np.float64)
        obj.cursor = int(d["cursor"])
        obj.generation = int(d["generation"])
        obj.best_fitness = float(d["best_fitness"])
        obj.momentum_dir = np.array(d["momentum_dir"], dtype=np.float64)
        obj.pending_axes = list(d.get("pending_axes", []))
        if d.get("pending_candidates") is not None:
            obj.pending_candidates = np.array(d["pending_candidates"], dtype=np.float64)
        return obj


# ---------------------------------------------------------------------------
# Unified High-Level Planner Hyperparameter Optimizer Facade
# ---------------------------------------------------------------------------

class PlannerHyperparamOptimizer:
    """High-level facade bridging telemetry priors, CMA-ES / Coordinate Search, and `.ini` export."""

    def __init__(
        self,
        algorithm: str = "cma_es",
        specs: Sequence[ParamSpec] = DEFAULT_PARAM_SPECS,
        base_params: Optional[Dict[str, float]] = None,
        preserved_sections: Optional[Dict[str, Dict[str, str]]] = None,
        batch_size: int = 8,
        sigma: float = 0.16,
        seed: int = 1836,
    ) -> None:
        self.specs: Tuple[ParamSpec, ...] = tuple(specs)
        self.algorithm = algorithm.lower().strip()
        self.preserved_sections = preserved_sections or {}
        init_params = dict(base_params) if base_params else {sp.full_name: sp.default for sp in self.specs}
        init_u = params_dict_to_unit_vec(init_params, self.specs)

        if self.algorithm == "cma_es":
            self.engine: Any = CmaEsEngine(init_u, sigma=sigma, pop_size=batch_size, seed=seed)
        elif self.algorithm in ("coord_search", "coordinate", "acs"):
            self.algorithm = "coord_search"
            self.engine = AdaptiveCoordinateSearchEngine(init_u, init_step=sigma, batch_size=batch_size)
        else:
            raise ValueError(f"Unsupported optimizer algorithm '{algorithm}'. Choose 'cma_es' or 'coord_search'.")

        self.history: List[Dict[str, Any]] = []

    def priors_to_unit_delta(self, priors: Optional[Dict[str, float]], scale: float = 0.35) -> Optional[np.ndarray]:
        """Translate telemetry_analyzer `optimizer_priors` into a bounded unit-space step vector."""
        if not priors:
            return None
        delta = np.zeros(len(self.specs), dtype=np.float64)
        for i, sp in enumerate(self.specs):
            raw_shift = priors.get(sp.full_name, priors.get(sp.key, 0.0))
            if abs(float(raw_shift)) > 1.0e-9:
                # Interpret prior shift as normalized directional push clamped to [-0.25, +0.25]
                delta[i] = max(-0.25, min(0.25, float(raw_shift) * scale))
        return delta if float(np.linalg.norm(delta)) > 1.0e-8 else None

    def ask_candidates(
        self,
        diagnostic_priors: Optional[Dict[str, float]] = None,
    ) -> List[Dict[str, float]]:
        """Generate the next batch of candidate parameter dictionaries."""
        prior_u = self.priors_to_unit_delta(diagnostic_priors)
        mat_u = self.engine.ask(prior_delta_u=prior_u)
        return [unit_vec_to_params_dict(mat_u[i], self.specs) for i in range(mat_u.shape[0])]

    def export_candidate_inis(
        self,
        candidates: Sequence[Dict[str, float]],
        out_dir: Path,
        prefix: str = "cand",
        emit_fixed_point_100k: bool = True,
    ) -> List[Path]:
        """Write a batch of candidate `.ini` files and a `candidates_manifest.json`."""
        out_dir = Path(out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)
        gen = int(self.engine.generation)
        written: List[Path] = []
        manifest_entries: List[Dict[str, Any]] = []

        for idx, params in enumerate(candidates):
            cid = f"{prefix}_g{gen:02d}_{idx:02d}"
            ini_path = out_dir / f"{cid}.ini"
            ini_text = render_candidate_ini(
                params=params,
                specs=self.specs,
                candidate_id=cid,
                generation=gen,
                algorithm=self.algorithm,
                preserved_sections=self.preserved_sections,
                emit_fixed_point_100k=emit_fixed_point_100k,
            )
            ini_path.write_text(ini_text, encoding="utf-8")
            written.append(ini_path)
            manifest_entries.append({
                "candidate_id": cid,
                "ini_file": ini_path.name,
                "params": params,
            })

        (out_dir / "candidates_manifest.json").write_text(
            json.dumps(
                {
                    "generation": gen,
                    "algorithm": self.algorithm,
                    "candidates": manifest_entries,
                },
                indent=2,
                ensure_ascii=False,
            ),
            encoding="utf-8",
        )
        return written

    def tell_results(
        self,
        candidates: Sequence[Dict[str, float]],
        fitnesses: Sequence[float],
    ) -> Dict[str, Any]:
        """Feed scalar fitness results back into the optimizer and return best-so-far summary."""
        mat_u = np.vstack([params_dict_to_unit_vec(c, self.specs) for c in candidates])
        self.engine.tell(mat_u, fitnesses)

        best_u = self.engine.best_u if hasattr(self.engine, "best_u") else self.engine.center_u
        best_params = unit_vec_to_params_dict(best_u, self.specs)
        summary = {
            "generation": int(self.engine.generation),
            "batch_best_fitness": round(float(np.max(fitnesses)), 4),
            "global_best_fitness": round(float(self.engine.best_fitness), 4),
            "best_params": best_params,
        }
        self.history.append(summary)
        return summary

    def save_state(self, state_path: Path) -> None:
        state_path = Path(state_path)
        state_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "algorithm": self.algorithm,
            "specs": [asdict(sp) for sp in self.specs],
            "preserved_sections": self.preserved_sections,
            "engine_state": self.engine.to_state_dict(),
            "history": self.history,
        }
        state_path.write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")

    @classmethod
    def load_state(cls, state_path: Path) -> "PlannerHyperparamOptimizer":
        payload = json.loads(Path(state_path).read_text(encoding="utf-8"))
        specs = tuple(ParamSpec(**item) for item in payload["specs"])
        alg = payload["algorithm"]
        opt = cls(
            algorithm=alg,
            specs=specs,
            preserved_sections=payload.get("preserved_sections", {}),
        )
        if alg == "cma_es":
            opt.engine = CmaEsEngine.from_state_dict(payload["engine_state"])
        else:
            opt.engine = AdaptiveCoordinateSearchEngine.from_state_dict(payload["engine_state"])
        opt.history = list(payload.get("history", []))
        return opt


# ---------------------------------------------------------------------------
# CLI Interface (`ask` / `tell`)
# ---------------------------------------------------------------------------

def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Victoria 3 AI Planner CMA-ES & Adaptive Coordinate Search Optimizer"
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    # Subcommand: ask
    p_ask = sub.add_parser("ask", help="Propose next generation of candidate .ini files")
    p_ask.add_argument("--state", type=str, required=True, help="Path to optimizer_state.json")
    p_ask.add_argument("--out-dir", type=str, required=True, help="Directory to write candidate .ini files")
    p_ask.add_argument("--algo", type=str, default="cma_es", choices=["cma_es", "coord_search"])
    p_ask.add_argument("--batch-size", type=int, default=6)
    p_ask.add_argument("--sigma", type=float, default=0.16)
    p_ask.add_argument("--seed", type=int, default=1836)
    p_ask.add_argument("--base-ini", type=str, default="", help="Optional starting .ini template")
    p_ask.add_argument("--diag-json", type=str, default="", help="Optional telemetry_analyzer JSON report for priors")

    # Subcommand: tell
    p_tell = sub.add_parser("tell", help="Update optimizer state from evaluated candidate metrics")
    p_tell.add_argument("--state", type=str, required=True, help="Path to optimizer_state.json")
    p_tell.add_argument("--results-json", type=str, required=True, help="JSON file mapping candidate .ini/id to metrics or fitness")
    p_tell.add_argument("--export-champion-ini", type=str, default="", help="Optional path to write current best champion .ini")

    args = parser.parse_args(argv)
    state_file = Path(args.state)

    if args.cmd == "ask":
        if state_file.exists():
            opt = PlannerHyperparamOptimizer.load_state(state_file)
        else:
            base_params = None
            preserved = None
            if args.base_ini:
                base_params, preserved = load_params_from_ini(Path(args.base_ini))
            opt = PlannerHyperparamOptimizer(
                algorithm=args.algo,
                base_params=base_params,
                preserved_sections=preserved,
                batch_size=args.batch_size,
                sigma=args.sigma,
                seed=args.seed,
            )

        priors = None
        if args.diag_json:
            diag = json.loads(Path(args.diag_json).read_text(encoding="utf-8"))
            priors = diag.get("optimizer_priors")

        cands = opt.ask_candidates(diagnostic_priors=priors)
        written = opt.export_candidate_inis(cands, Path(args.out_dir))
        opt.save_state(state_file)
        print(f"[hyperparam_optimizer] Generated {len(written)} candidate INI files in {args.out_dir}")
        return 0

    if args.cmd == "tell":
        opt = PlannerHyperparamOptimizer.load_state(state_file)
        res_payload = json.loads(Path(args.results_json).read_text(encoding="utf-8"))
        entries = res_payload["evaluations"] if isinstance(res_payload, dict) and "evaluations" in res_payload else res_payload

        cands_list: List[Dict[str, float]] = []
        fits_list: List[float] = []
        for item in entries:
            if "params" in item:
                p = item["params"]
            elif "ini_path" in item:
                p, _ = load_params_from_ini(Path(item["ini_path"]), opt.specs)
            else:
                raise ValueError("Each evaluation entry must include 'params' or 'ini_path'.")
            cands_list.append(p)
            if "fitness" in item:
                fits_list.append(float(item["fitness"]))
            else:
                fits_list.append(compute_scalar_fitness(item["metrics"]))

        summary = opt.tell_results(cands_list, fits_list)
        opt.save_state(state_file)

        if args.export_champion_ini:
            champ_path = Path(args.export_champion_ini)
            champ_path.parent.mkdir(parents=True, exist_ok=True)
            champ_text = render_candidate_ini(
                params=summary["best_params"],
                specs=opt.specs,
                candidate_id="champion",
                generation=summary["generation"],
                algorithm=opt.algorithm,
                preserved_sections=opt.preserved_sections,
            )
            champ_path.write_text(champ_text, encoding="utf-8")

        print(
            f"[hyperparam_optimizer] Gen {summary['generation']} updated | "
            f"batch_best={summary['batch_best_fitness']:.3f} | global_best={summary['global_best_fitness']:.3f}"
        )
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
