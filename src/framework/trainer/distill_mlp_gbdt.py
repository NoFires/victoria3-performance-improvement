#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Victoria 3 (1.15.3) Counterfactual Advantage-Weighted Distillation & Binary Exporter.

100% ABI-aligned with `plugins/v3_hist_smart_ai/native/v3ai_types.h` and
`v3ai_inference.hpp` (`V3AiWeightsHeader` 64B + 16B `V3AiGbdtNode` + SSE2 MLP):
  1. Compact 2-Hidden-Layer MLP (`FeatureDim -> 32 -> 16 -> 1`, ReLU -> ReLU -> Linear)
     trained via exact NumPy backpropagation, AdamW, cosine annealing, advantage-weighted
     Smooth-L1 (Huber) loss + intra-group pairwise margin ranking loss;
  2. Fixed-Depth Full-Binary-Tree GBDT Ensemble (`T` trees of fixed depth `D <= 4`,
     `nodes_per_tree = (1 << (D + 1)) - 1 <= 31`, 16-byte `V3AiGbdtNode` layout)
     trained via advantage-weighted second-order histogram splits;
  3. Supports standalone (`V3AI_MODEL_MLP=1`, `V3AI_MODEL_GBDT=2`) and residual
     blending (`V3AI_MODEL_MLP_RESIDUAL=3`, `V3AI_MODEL_GBDT_RESIDUAL=4`) modes;
  4. Compact `"V3AI"` v1 16-byte aligned binary weight serializer & Fail-Closed verifier
     with IEEE 802.3 CRC32 checksums over payload and header prefix.

Zero heavy external dependencies: Python standard library + NumPy only.
"""

from __future__ import annotations

import argparse
import json
import math
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

import numpy as np


# ---------------------------------------------------------------------------
# Binary ABI Constants (Exact 1:1 Match with `v3ai_types.h` & `v3ai_inference.hpp`)
# ---------------------------------------------------------------------------

V3AI_MAGIC = b"V3AI"
V3AI_VERSION = 1
V3AI_MAX_FEATURES = 32

V3AI_MODEL_MLP = 1
V3AI_MODEL_GBDT = 2
V3AI_MODEL_MLP_RESIDUAL = 3
V3AI_MODEL_GBDT_RESIDUAL = 4

V3AI_WEIGHT_FLAG_HAS_NORM = 0x01

# Exact C struct layout of `V3AiWeightsHeader` (64 bytes, Little-Endian):
# +0x00: char     magic[4]        ("V3AI")
# +0x04: uint32_t version         (= 1)
# +0x08: uint32_t model_type      (1..4)
# +0x0C: uint32_t feature_dim     (1..32, standard 24)
# +0x10: uint32_t layer_sizes[4]  (MLP:[H1, H2, 1, flags]; GBDT:[n_trees, n_nodes, flags, 0])
# +0x20: uint32_t payload_bytes   (16-byte aligned byte length following +0x40)
# +0x24: uint32_t payload_crc32   (IEEE 802.3 CRC32 over payload[0..payload_bytes-1])
# +0x28: float    output_scale
# +0x2C: float    output_bias
# +0x30: float    residual_alpha
# +0x34: uint32_t reserved[0]     (= 0)
# +0x38: uint32_t reserved[1]     (= 0)
# +0x3C: uint32_t reserved[2]     (stores header_crc32 over bytes [0x00..0x3B]; ignored or verified by C++)
HEADER_PREFIX_60_STRUCT = struct.Struct("<4sIII4IIIfffII")
HEADER_FULL_64_STRUCT = struct.Struct("<4sIII4IIIfffIII")
assert HEADER_PREFIX_60_STRUCT.size == 60
assert HEADER_FULL_64_STRUCT.size == 64

# Exact C struct layout of `V3AiGbdtNode` (16 bytes, Little-Endian):
# int16_t  feature_idx;
# int16_t  left_child;         (x[f] <= threshold)
# int16_t  right_child;        (x[f] >  threshold)
# uint16_t is_leaf;            (0 = split, 1 = leaf)
# float    threshold_or_value;
# uint32_t reserved;           (= 0)
GBDT_NODE_STRUCT = struct.Struct("<hhhHfI")
assert GBDT_NODE_STRUCT.size == 16

# Exact 24-D feature vector order from `v3ai_extract_features_inline` in `v3ai_types.h` (ZERO TAG)
STANDARD_FEATURE_NAMES: Tuple[str, ...] = (
    "expected_roi",                   # 0
    "output_price_rel",               # 1
    "input_shortage_severity",        # 2
    "upstream_bottleneck_relief",     # 3
    "state_available_labor_norm",     # 4
    "state_qualified_labor_ratio",    # 5
    "state_existing_empty_ratio",     # 6
    "state_infra_balance_norm",       # 7
    "state_market_access",            # 8
    "state_local_resource_potential", # 9
    "literacy_rate",                  # 10
    "scaled_debt_ratio",              # 11
    "interest_to_income_ratio",       # 12
    "net_treasury_ratio",             # 13
    "cash_reserves_ratio",            # 14
    "tax_waste_ratio",                # 15
    "econ_modernity",                 # 16
    "land_mobility",                  # 17
    "gov_ig_industrial_minus_trad",   # 18
    "is_heavy_or_advanced",           # 19
    "is_extraction_or_tools",         # 20
    "is_infra_or_admin",              # 21
    "is_rural_or_light",              # 22
    "max_upstream_core_shortage",     # 23
)


def align16_bytes(blob: bytes) -> bytes:
    """Zero-pad a byte buffer to an exact 16-byte SIMD boundary."""
    rem = len(blob) % 16
    return blob if rem == 0 else (blob + b"\x00" * (16 - rem))


def crc32_ieee(data: bytes) -> int:
    """Standard IEEE 802.3 CRC-32 unsigned 32-bit checksum (polynomial 0xEDB88320)."""
    return zlib.crc32(data) & 0xFFFFFFFF


# ---------------------------------------------------------------------------
# Counterfactual Advantage-Weighted Distillation (CAWD) Target Estimator
# ---------------------------------------------------------------------------

@dataclass
class DistillationDataset:
    features: np.ndarray        # float64 [N, F]
    targets: np.ndarray         # float64 [N] counterfactual advantage-adjusted multiplier/score
    sample_weights: np.ndarray  # float64 [N] importance weights >= 0
    group_ids: np.ndarray       # int64   [N] decision context group IDs for pairwise ranking


def prepare_counterfactual_distillation_targets(
    features: np.ndarray,
    teacher_scores: np.ndarray,
    realized_returns: Optional[np.ndarray] = None,
    pathology_penalties: Optional[np.ndarray] = None,
    group_ids: Optional[np.ndarray] = None,
    context_feature_indices: Optional[Sequence[int]] = None,
    temperature: float = 0.75,
    advantage_shift_scale: float = 0.45,
    ridge_l2: float = 1.0,
    clamp_targets: Optional[Tuple[float, float]] = (0.05, 4.50),
) -> DistillationDataset:
    """
    Construct counterfactual advantage-weighted distillation targets & sample weights:
      1. Fit a ridge-regression state-value baseline V_hat(s) on country/state context features;
      2. Compute counterfactual advantage: A_i = (R_i - V_hat(s_i)) - Omega_pathology(s_i, a_i);
      3. Compute clipped exponential AWR weights: w_i = clip(exp(A_i / tau), 0.15, 5.0);
      4. Shift teacher multiplier targets away from traps: y*_i = y_teacher_i + eta * tanh(A_i) - 0.35 * pen.
    """
    x = np.asarray(features, dtype=np.float64)
    y_teach = np.asarray(teacher_scores, dtype=np.float64).reshape(-1)
    n_samples, f_dim = x.shape
    if f_dim < 1 or f_dim > V3AI_MAX_FEATURES:
        raise ValueError(f"feature_dim {f_dim} must be within [1, {V3AI_MAX_FEATURES}].")
    if y_teach.shape[0] != n_samples:
        raise ValueError("features and teacher_scores sample counts do not match.")

    g_ids = (
        np.asarray(group_ids, dtype=np.int64).reshape(-1)
        if group_ids is not None
        else (np.arange(n_samples, dtype=np.int64) // 4)
    )

    if realized_returns is None and pathology_penalties is None:
        y_clean = np.clip(y_teach, clamp_targets[0], clamp_targets[1]) if clamp_targets else y_teach.copy()
        return DistillationDataset(
            features=x,
            targets=y_clean,
            sample_weights=np.ones(n_samples, dtype=np.float64),
            group_ids=g_ids,
        )

    ret = (
        np.asarray(realized_returns, dtype=np.float64).reshape(-1)
        if realized_returns is not None
        else y_teach.copy()
    )
    pen = (
        np.asarray(pathology_penalties, dtype=np.float64).reshape(-1)
        if pathology_penalties is not None
        else np.zeros(n_samples, dtype=np.float64)
    )

    # Default state/macro context columns in v3ai_types.h (cols 4..18 & 23 when F=24)
    if context_feature_indices is not None:
        ctx_cols = [c for c in context_feature_indices if 0 <= c < f_dim]
    elif f_dim >= 19:
        ctx_cols = list(range(4, 19)) + ([23] if f_dim >= 24 else [])
    else:
        ctx_cols = list(range(max(1, f_dim // 2)))

    s_mat = np.hstack([x[:, ctx_cols], np.ones((n_samples, 1), dtype=np.float64)])
    reg_eye = np.eye(s_mat.shape[1], dtype=np.float64) * float(ridge_l2)
    reg_eye[-1, -1] = 1.0e-6
    theta_v = np.linalg.solve(s_mat.T @ s_mat + reg_eye, s_mat.T @ ret)
    v_hat = s_mat @ theta_v

    raw_adv = (ret - v_hat) - pen
    adv_std = max(1.0e-4, float(np.std(raw_adv)))
    norm_adv = raw_adv / adv_std

    tau = max(0.1, float(temperature))
    weights = np.clip(np.exp(np.clip(norm_adv / tau, -3.0, 3.0)), 0.15, 5.0)
    weights = weights / max(1.0e-8, float(np.mean(weights)))

    y_star = y_teach + float(advantage_shift_scale) * np.tanh(norm_adv) - 0.35 * pen
    if clamp_targets is not None:
        y_star = np.clip(y_star, clamp_targets[0], clamp_targets[1])

    return DistillationDataset(
        features=x,
        targets=y_star,
        sample_weights=weights,
        group_ids=g_ids,
    )


# ---------------------------------------------------------------------------
# Input Z-Score Normalizer (Exact Float32 Parity with `infer_model_sse2`)
# ---------------------------------------------------------------------------

@dataclass
class InputNormalizer:
    feature_dim: int
    mean: np.ndarray     # float32 [F]
    inv_std: np.ndarray  # float32 [F]

    @classmethod
    def fit(cls, x: np.ndarray, weights: Optional[np.ndarray] = None) -> "InputNormalizer":
        f_dim = int(x.shape[1])
        if weights is not None:
            w = weights / max(1.0e-9, float(np.sum(weights)))
            mu = np.sum(x * w[:, None], axis=0)
            var = np.sum(((x - mu[None, :]) ** 2) * w[:, None], axis=0)
        else:
            mu = np.mean(x, axis=0)
            var = np.var(x, axis=0)

        std = np.sqrt(np.maximum(var, 1.0e-6))
        inv_s = np.where(std > 1.5e-3, 1.0 / std, 1.0)
        return cls(
            feature_dim=f_dim,
            mean=mu.astype(np.float32),
            inv_std=inv_s.astype(np.float32),
        )

    def transform_f32(self, x: np.ndarray) -> np.ndarray:
        """Exact float32 `(x - mean) * inv_std` matching `v3ai::infer_model_sse2`."""
        x_in = np.asarray(x, dtype=np.float32)
        if x_in.ndim == 1:
            x_in = x_in[None, :]
        return (x_in[:, :self.feature_dim] - self.mean[None, :]) * self.inv_std[None, :]


# ---------------------------------------------------------------------------
# Model 1: Compact 2-Layer MLP (`F -> 32 -> 16 -> 1`, ReLU / ReLU / Linear)
# ---------------------------------------------------------------------------

@dataclass
class CompactMlpModel:
    normalizer: InputNormalizer
    h1_dim: int
    h2_dim: int
    w1: np.ndarray               # float32 [H1, F]
    b1: np.ndarray               # float32 [H1]
    w2: np.ndarray               # float32 [H2, H1]
    b2: np.ndarray               # float32 [H2]
    w3: np.ndarray               # float32 [H2]
    b3: float                    # float32 scalar
    output_scale: float = 1.0
    output_bias: float = 0.0
    residual_alpha: float = 0.25
    is_residual: bool = False

    def predict(self, x: np.ndarray) -> np.ndarray:
        """Float32-exact forward pass matching `v3ai::infer_model_sse2`."""
        single = (np.asarray(x).ndim == 1)
        xn = self.normalizer.transform_f32(x)  # [N, F] float32
        z1 = xn @ self.w1.T + self.b1[None, :]
        h1 = np.maximum(np.float32(0.0), z1)
        z2 = h1 @ self.w2.T + self.b2[None, :]
        h2 = np.maximum(np.float32(0.0), z2)
        raw = h2 @ self.w3 + np.float32(self.b3)
        scaled = raw * np.float32(self.output_scale) + np.float32(self.output_bias)
        return float(scaled[0]) if single else scaled


def train_compact_mlp(
    dataset: DistillationDataset,
    h1_dim: int = 32,
    h2_dim: int = 16,
    epochs: int = 130,
    batch_size: int = 64,
    lr: float = 3.5e-3,
    weight_decay: float = 1.0e-4,
    ranking_weight: float = 0.25,
    ranking_margin: float = 0.10,
    is_residual: bool = False,
    residual_alpha: float = 0.25,
    seed: int = 1836,
) -> Tuple[CompactMlpModel, Dict[str, float]]:
    """Train a `F -> 32 -> 16 -> 1` ReLU MLP via pure NumPy AdamW + Huber + Pairwise Ranking."""
    if not (1 <= h1_dim <= 64 and 1 <= h2_dim <= 32):
        raise ValueError("MLP dimensions must satisfy 1 <= h1_dim <= 64 and 1 <= h2_dim <= 32.")

    rng = np.random.default_rng(seed)
    norm = InputNormalizer.fit(dataset.features, dataset.sample_weights)
    x_all = norm.transform_f32(dataset.features).astype(np.float64)
    y_all = dataset.targets.astype(np.float64)
    w_all = dataset.sample_weights.astype(np.float64)
    g_all = dataset.group_ids

    n_samples, f_dim = x_all.shape
    y_mean = float(np.average(y_all, weights=w_all))
    y_std = max(0.05, float(np.sqrt(np.average((y_all - y_mean) ** 2, weights=w_all))))
    y_norm = (y_all - y_mean) / y_std

    perm_init = rng.permutation(n_samples)
    n_val = max(1, min(n_samples // 6, n_samples - 4)) if n_samples >= 12 else 0
    val_idx = perm_init[:n_val] if n_val > 0 else perm_init
    tr_idx = perm_init[n_val:] if n_val > 0 else perm_init

    w1 = rng.normal(0.0, math.sqrt(2.0 / max(1, f_dim)), size=(h1_dim, f_dim))
    b1 = np.zeros(h1_dim, dtype=np.float64)
    w2 = rng.normal(0.0, math.sqrt(2.0 / h1_dim), size=(h2_dim, h1_dim))
    b2 = np.zeros(h2_dim, dtype=np.float64)
    w3 = rng.normal(0.0, math.sqrt(1.0 / h2_dim), size=(h2_dim,))
    b3 = np.array([0.0], dtype=np.float64)

    params: List[np.ndarray] = [w1, b1, w2, b2, w3, b3]
    m_adam = [np.zeros_like(p) for p in params]
    v_adam = [np.zeros_like(p) for p in params]
    beta1, beta2, eps = 0.9, 0.999, 1.0e-8
    step_num = 0

    best_val_loss = 1.0e18
    best_snapshot = [p.copy() for p in params]

    for ep in range(epochs):
        cos_lr = lr * (0.1 + 0.9 * 0.5 * (1.0 + math.cos(math.pi * ep / max(1, epochs))))
        tr_shuffled = tr_idx[rng.permutation(len(tr_idx))]

        for start in range(0, len(tr_shuffled), batch_size):
            b_idx = tr_shuffled[start:start + batch_size]
            xb = x_all[b_idx]
            yb = y_norm[b_idx]
            wb = w_all[b_idx]
            gb = g_all[b_idx]
            bsz = float(len(b_idx))

            z1 = xb @ params[0].T + params[1][None, :]
            h1 = np.maximum(0.0, z1)
            z2 = h1 @ params[2].T + params[3][None, :]
            h2 = np.maximum(0.0, z2)
            pred = h2 @ params[4] + params[5][0]

            diff = pred - yb
            abs_d = np.abs(diff)
            d_pred = np.where(abs_d <= 1.0, diff, np.sign(diff)) * (wb / bsz)

            if ranking_weight > 0.0 and len(b_idx) >= 4:
                half = len(b_idx) // 2
                i_a = np.arange(0, half)
                i_b = np.arange(half, 2 * half)
                dy = yb[i_a] - yb[i_b]
                same_grp = (gb[i_a] == gb[i_b])
                pair_scale = np.where(same_grp, 1.5, 0.5)
                valid_pair = np.abs(dy) > 0.15
                sign_y = np.sign(dy)
                viol = ranking_margin - sign_y * (pred[i_a] - pred[i_b])
                active_p = valid_pair & (viol > 0.0)
                if np.any(active_p):
                    coeff = (ranking_weight / max(1.0, float(half))) * pair_scale * (wb[i_a] + wb[i_b]) * 0.5
                    g_pair = np.where(active_p, -sign_y * coeff, 0.0)
                    np.add.at(d_pred, i_a, g_pair)
                    np.add.at(d_pred, i_b, -g_pair)

            gw3 = h2.T @ d_pred
            gb3 = np.array([float(np.sum(d_pred))], dtype=np.float64)
            dh2 = np.outer(d_pred, params[4])
            dz2 = dh2 * (z2 > 0.0)
            gw2 = dz2.T @ h1
            gb2 = np.sum(dz2, axis=0)
            dh1 = dz2 @ params[2]
            dz1 = dh1 * (z1 > 0.0)
            gw1 = dz1.T @ xb
            gb1 = np.sum(dz1, axis=0)

            grads = [gw1, gb1, gw2, gb2, gw3, gb3]
            step_num += 1
            bc1 = 1.0 - (beta1 ** step_num)
            bc2 = 1.0 - (beta2 ** step_num)

            for idx_p, (p_arr, g_arr) in enumerate(zip(params, grads)):
                m_adam[idx_p] = beta1 * m_adam[idx_p] + (1.0 - beta1) * g_arr
                v_adam[idx_p] = beta2 * v_adam[idx_p] + (1.0 - beta2) * (g_arr * g_arr)
                m_hat = m_adam[idx_p] / bc1
                v_hat = v_adam[idx_p] / bc2
                if idx_p in (0, 2, 4):
                    p_arr *= (1.0 - cos_lr * weight_decay)
                p_arr -= cos_lr * m_hat / (np.sqrt(v_hat) + eps)

        xv = x_all[val_idx]
        yv = y_norm[val_idx]
        wv = w_all[val_idx]
        h1_v = np.maximum(0.0, xv @ params[0].T + params[1][None, :])
        h2_v = np.maximum(0.0, h1_v @ params[2].T + params[3][None, :])
        pred_v = h2_v @ params[4] + params[5][0]
        val_mse = float(np.average((pred_v - yv) ** 2, weights=wv))
        if val_mse < best_val_loss:
            best_val_loss = val_mse
            best_snapshot = [p.copy() for p in params]

    bw1, bb1, bw2, bb2, bw3, bb3 = best_snapshot
    model = CompactMlpModel(
        normalizer=norm,
        h1_dim=h1_dim,
        h2_dim=h2_dim,
        w1=bw1.astype(np.float32),
        b1=bb1.astype(np.float32),
        w2=bw2.astype(np.float32),
        b2=bb2.astype(np.float32),
        w3=bw3.astype(np.float32),
        b3=float(np.float32(bb3[0])),
        output_scale=float(np.float32(y_std)),
        output_bias=float(np.float32(y_mean)),
        residual_alpha=float(np.float32(residual_alpha)),
        is_residual=is_residual,
    )

    preds_full = model.predict(dataset.features).astype(np.float64)
    w_mse = float(np.average((preds_full - y_all) ** 2, weights=w_all))
    corr = float(np.corrcoef(preds_full, y_all)[0, 1]) if np.std(preds_full) > 1.0e-9 and np.std(y_all) > 1.0e-9 else 0.0
    metrics = {
        "weighted_mse": round(w_mse, 6),
        "weighted_rmse": round(math.sqrt(max(0.0, w_mse)), 6),
        "pearson_r": round(corr, 5),
        "pairwise_concordance": round(compute_pairwise_concordance(preds_full, y_all, g_all), 5),
    }
    return model, metrics


# ---------------------------------------------------------------------------
# Model 2: Fixed-Array GBDT Ensemble (`V3AiGbdtNode` 16-Byte Node Layout)
# ---------------------------------------------------------------------------

@dataclass
class GbdtNodeSpec:
    feature_idx: int
    left_child: int
    right_child: int
    is_leaf: int
    threshold_or_value: float


@dataclass
class FixedGbdtModel:
    normalizer: InputNormalizer
    num_trees: int
    nodes_per_tree: int
    trees: List[List[GbdtNodeSpec]]  # [num_trees][nodes_per_tree]
    output_scale: float = 1.0
    output_bias: float = 0.0
    residual_alpha: float = 0.25
    is_residual: bool = False

    def predict(self, x: np.ndarray) -> np.ndarray:
        """Float32-exact 0-indexed node traversal (`fval <= thr ? left : right`) matching `infer_model_sse2`."""
        single = (np.asarray(x).ndim == 1)
        xn = self.normalizer.transform_f32(x)  # [N, F] float32
        n_samples = xn.shape[0]
        out = np.zeros(n_samples, dtype=np.float32)

        for row_i in range(n_samples):
            x_row = xn[row_i]
            t_sum = np.float32(0.0)
            for tree in self.trees:
                idx = 0
                for _ in range(self.nodes_per_tree):
                    nd = tree[idx]
                    if nd.is_leaf != 0:
                        t_sum = np.float32(t_sum + np.float32(nd.threshold_or_value))
                        break
                    fval = x_row[nd.feature_idx]
                    nxt = nd.left_child if fval <= np.float32(nd.threshold_or_value) else nd.right_child
                    if nxt <= idx or nxt >= self.nodes_per_tree:
                        break
                    idx = nxt
            out[row_i] = np.float32(t_sum * np.float32(self.output_scale) + np.float32(self.output_bias))

        return float(out[0]) if single else out


def _build_full_gbdt_tree_nodes(
    xn: np.ndarray,
    grad: np.ndarray,
    hess: np.ndarray,
    cand_thresholds: List[np.ndarray],
    depth: int,
    l2_reg: float,
    min_child_hess: float,
    lr: float,
    col_indices: np.ndarray,
) -> Tuple[List[GbdtNodeSpec], np.ndarray]:
    """
    Build a 0-indexed full binary tree of `nodes_per_tree = (1 << (depth + 1)) - 1` nodes
    matching `v3ai_inference.hpp` (`fval <= threshold` -> `left = 2*i + 1`, else `right = 2*i + 2`).
    """
    n_internal = (1 << depth) - 1
    n_total = (1 << (depth + 1)) - 1
    nodes: List[GbdtNodeSpec] = [GbdtNodeSpec(0, 0, 0, 1, 0.0) for _ in range(n_total)]

    node_samples: Dict[int, np.ndarray] = {0: np.arange(xn.shape[0], dtype=np.int32)}
    fallback_vals: Dict[int, float] = {0: 0.0}

    for nid in range(n_internal):
        left_id = 2 * nid + 1
        right_id = 2 * nid + 2
        s_idx = node_samples.get(nid)

        if s_idx is not None and s_idx.size > 0:
            cur_val = -float(np.sum(grad[s_idx])) / (float(np.sum(hess[s_idx])) + l2_reg)
        else:
            cur_val = fallback_vals.get(nid, 0.0)
        fallback_vals[left_id] = cur_val
        fallback_vals[right_id] = cur_val

        if s_idx is None or s_idx.size < 4:
            # Degenerate split: send everything left (`x[0] <= +1e9`)
            nodes[nid] = GbdtNodeSpec(0, left_id, right_id, 0, float(np.float32(1.0e9)))
            node_samples[left_id] = s_idx if s_idx is not None else np.empty(0, dtype=np.int32)
            node_samples[right_id] = np.empty(0, dtype=np.int32)
            continue

        g_sub = grad[s_idx]
        h_sub = hess[s_idx]
        g_tot = float(np.sum(g_sub))
        h_tot = float(np.sum(h_sub))
        parent_score = (g_tot * g_tot) / (h_tot + l2_reg)

        best_gain = 0.0
        best_f = 0
        best_thr = np.float32(1.0e9)

        for f in col_indices:
            thrs = cand_thresholds[int(f)]
            if thrs.size == 0:
                continue
            xf = xn[s_idx, f]
            # Note exact `<=` left split rule in `v3ai_inference.hpp`!
            left_mask = xf[:, None] <= thrs[None, :]
            g_left = g_sub @ left_mask
            h_left = h_sub @ left_mask
            g_right = g_tot - g_left
            h_right = h_tot - h_left

            valid = (h_left >= min_child_hess) & (h_right >= min_child_hess)
            if not np.any(valid):
                continue

            gains = np.where(
                valid,
                (g_left * g_left) / (h_left + l2_reg) + (g_right * g_right) / (h_right + l2_reg) - parent_score,
                -1.0,
            )
            k_best = int(np.argmax(gains))
            if float(gains[k_best]) > best_gain:
                best_gain = float(gains[k_best])
                best_f = int(f)
                best_thr = np.float32(thrs[k_best])

        nodes[nid] = GbdtNodeSpec(best_f, left_id, right_id, 0, float(best_thr))
        if best_gain <= 1.0e-9:
            node_samples[left_id] = s_idx
            node_samples[right_id] = np.empty(0, dtype=np.int32)
        else:
            go_left = xn[s_idx, best_f] <= best_thr
            node_samples[left_id] = s_idx[go_left]
            node_samples[right_id] = s_idx[~go_left]

    tree_preds = np.zeros(xn.shape[0], dtype=np.float32)
    for lid in range(n_internal, n_total):
        s_idx = node_samples.get(lid)
        if s_idx is not None and s_idx.size > 0:
            raw_leaf = -float(np.sum(grad[s_idx])) / (float(np.sum(hess[s_idx])) + l2_reg)
        else:
            raw_leaf = fallback_vals.get(lid, 0.0)
        leaf_val = float(np.float32(lr * raw_leaf))
        nodes[lid] = GbdtNodeSpec(0, 0, 0, 1, leaf_val)
        if s_idx is not None and s_idx.size > 0:
            tree_preds[s_idx] = np.float32(leaf_val)

    return nodes, tree_preds


def train_fixed_gbdt(
    dataset: DistillationDataset,
    num_trees: int = 24,
    depth: int = 3,
    lr: float = 0.16,
    l2_reg: float = 2.0,
    max_bins: int = 24,
    colsample: float = 0.85,
    is_residual: bool = False,
    residual_alpha: float = 0.25,
    seed: int = 1836,
) -> Tuple[FixedGbdtModel, Dict[str, float]]:
    """Train a fixed-depth GBDT ensemble (`depth <= 4` -> `nodes_per_tree <= 31`)."""
    if not (1 <= depth <= 4):
        raise ValueError("GBDT depth must be in [1, 4] so nodes_per_tree = (1<<(depth+1))-1 <= 31.")
    if not (1 <= num_trees <= 64):
        raise ValueError("num_trees must be in [1, 64] to match CompiledModelSlot static limits.")

    rng = np.random.default_rng(seed)
    norm = InputNormalizer.fit(dataset.features, dataset.sample_weights)
    xn = norm.transform_f32(dataset.features)
    y = dataset.targets.astype(np.float64)
    w = dataset.sample_weights.astype(np.float64)

    f_dim = norm.feature_dim
    base_score = float(np.float32(np.average(y, weights=w)))
    pred = np.full(y.shape[0], base_score, dtype=np.float64)

    cand_thresholds: List[np.ndarray] = []
    quantiles = np.linspace(0.05, 0.95, max_bins)
    for f in range(f_dim):
        qs = np.unique(np.quantile(xn[:, f], quantiles).astype(np.float32))
        cand_thresholds.append(qs)

    nodes_per_tree = (1 << (depth + 1)) - 1
    trees: List[List[GbdtNodeSpec]] = []
    n_cols = max(1, int(round(f_dim * max(0.2, min(1.0, colsample)))))

    for _ in range(num_trees):
        residual = pred - y
        abs_r = np.abs(residual)
        delta = 1.5
        grad = w * np.where(abs_r <= delta, residual, delta * np.sign(residual))
        hess = w * np.where(abs_r <= delta, 1.0, 0.25)

        cols = rng.choice(f_dim, size=n_cols, replace=False) if n_cols < f_dim else np.arange(f_dim)
        t_nodes, t_pred = _build_full_gbdt_tree_nodes(
            xn=xn,
            grad=grad,
            hess=hess,
            cand_thresholds=cand_thresholds,
            depth=depth,
            l2_reg=l2_reg,
            min_child_hess=1.0,
            lr=lr,
            col_indices=cols,
        )
        trees.append(t_nodes)
        pred += t_pred.astype(np.float64)

    model = FixedGbdtModel(
        normalizer=norm,
        num_trees=num_trees,
        nodes_per_tree=nodes_per_tree,
        trees=trees,
        output_scale=1.0,
        output_bias=base_score,
        residual_alpha=float(np.float32(residual_alpha)),
        is_residual=is_residual,
    )

    preds_full = model.predict(dataset.features).astype(np.float64)
    w_mse = float(np.average((preds_full - y) ** 2, weights=w))
    corr = float(np.corrcoef(preds_full, y)[0, 1]) if np.std(preds_full) > 1.0e-9 and np.std(y) > 1.0e-9 else 0.0
    metrics = {
        "weighted_mse": round(w_mse, 6),
        "weighted_rmse": round(math.sqrt(max(0.0, w_mse)), 6),
        "pearson_r": round(corr, 5),
        "pairwise_concordance": round(compute_pairwise_concordance(preds_full, y, dataset.group_ids), 5),
    }
    return model, metrics


def compute_pairwise_concordance(preds: np.ndarray, targets: np.ndarray, group_ids: np.ndarray) -> float:
    """Measure intra-group ranking concordance (C-index) on non-tied candidate pairs."""
    concordant = 0
    total_pairs = 0
    for gid in np.unique(group_ids):
        idx = np.where(group_ids == gid)[0]
        if idx.size < 2:
            continue
        for i in range(idx.size):
            for j in range(i + 1, idx.size):
                dy = targets[idx[i]] - targets[idx[j]]
                if abs(dy) < 0.05:
                    continue
                total_pairs += 1
                if dy * (preds[idx[i]] - preds[idx[j]]) > 0.0:
                    concordant += 1
    if total_pairs == 0:
        n = min(120, preds.size)
        for i in range(n):
            for j in range(i + 1, n):
                dy = targets[i] - targets[j]
                if abs(dy) < 0.05:
                    continue
                total_pairs += 1
                if dy * (preds[i] - preds[j]) > 0.0:
                    concordant += 1
    return concordant / max(1, total_pairs)


# ---------------------------------------------------------------------------
# `"V3AI"` v1 16-Byte Aligned Binary Exporter & Fail-Closed Loader
# ---------------------------------------------------------------------------

def _pack_v3ai_blob(
    model_type: int,
    feature_dim: int,
    layer_sizes: Tuple[int, int, int, int],
    output_scale: float,
    output_bias: float,
    residual_alpha: float,
    raw_payload: bytes,
) -> bytes:
    payload = align16_bytes(raw_payload)
    assert len(payload) % 16 == 0
    pay_crc = crc32_ieee(payload)

    prefix_60 = HEADER_PREFIX_60_STRUCT.pack(
        V3AI_MAGIC,
        V3AI_VERSION,
        int(model_type),
        int(feature_dim),
        int(layer_sizes[0]),
        int(layer_sizes[1]),
        int(layer_sizes[2]),
        int(layer_sizes[3]),
        len(payload),
        pay_crc,
        float(output_scale),
        float(output_bias),
        float(residual_alpha),
        0,
        0,
    )
    hdr_crc = crc32_ieee(prefix_60)
    header = prefix_60 + struct.pack("<I", hdr_crc)
    assert len(header) == 64
    return header + payload


def export_mlp_binary(model: CompactMlpModel, out_path: Optional[Path] = None) -> bytes:
    """Serialize CompactMlpModel to 16-byte aligned `"V3AI"` v1 binary format."""
    f_dim = model.normalizer.feature_dim
    assert model.w1.shape == (model.h1_dim, f_dim)
    assert model.b1.shape == (model.h1_dim,)
    assert model.w2.shape == (model.h2_dim, model.h1_dim)
    assert model.b2.shape == (model.h2_dim,)
    assert model.w3.shape == (model.h2_dim,)

    raw_payload = b"".join([
        np.ascontiguousarray(model.normalizer.mean, dtype="<f4").tobytes(),
        np.ascontiguousarray(model.normalizer.inv_std, dtype="<f4").tobytes(),
        np.ascontiguousarray(model.w1, dtype="<f4").tobytes(),
        np.ascontiguousarray(model.b1, dtype="<f4").tobytes(),
        np.ascontiguousarray(model.w2, dtype="<f4").tobytes(),
        np.ascontiguousarray(model.b2, dtype="<f4").tobytes(),
        np.ascontiguousarray(model.w3, dtype="<f4").tobytes(),
        struct.pack("<f", float(model.b3)),
    ])

    m_type = V3AI_MODEL_MLP_RESIDUAL if model.is_residual else V3AI_MODEL_MLP
    blob = _pack_v3ai_blob(
        model_type=m_type,
        feature_dim=f_dim,
        layer_sizes=(model.h1_dim, model.h2_dim, 1, V3AI_WEIGHT_FLAG_HAS_NORM),
        output_scale=model.output_scale,
        output_bias=model.output_bias,
        residual_alpha=model.residual_alpha,
        raw_payload=raw_payload,
    )
    if out_path is not None:
        p = Path(out_path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(blob)
    return blob


def export_gbdt_binary(model: FixedGbdtModel, out_path: Optional[Path] = None) -> bytes:
    """Serialize FixedGbdtModel (`V3AiGbdtNode` 16B nodes) to 16-byte aligned `"V3AI"` v1 format."""
    f_dim = model.normalizer.feature_dim
    node_chunks: List[bytes] = [
        np.ascontiguousarray(model.normalizer.mean, dtype="<f4").tobytes(),
        np.ascontiguousarray(model.normalizer.inv_std, dtype="<f4").tobytes(),
    ]
    for tree in model.trees:
        if len(tree) != model.nodes_per_tree:
            raise ValueError("Inconsistent tree node count.")
        for nd in tree:
            node_chunks.append(
                GBDT_NODE_STRUCT.pack(
                    int(nd.feature_idx),
                    int(nd.left_child),
                    int(nd.right_child),
                    int(nd.is_leaf),
                    float(nd.threshold_or_value),
                    0,
                )
            )

    m_type = V3AI_MODEL_GBDT_RESIDUAL if model.is_residual else V3AI_MODEL_GBDT
    blob = _pack_v3ai_blob(
        model_type=m_type,
        feature_dim=f_dim,
        layer_sizes=(model.num_trees, model.nodes_per_tree, V3AI_WEIGHT_FLAG_HAS_NORM, 0),
        output_scale=model.output_scale,
        output_bias=model.output_bias,
        residual_alpha=model.residual_alpha,
        raw_payload=b"".join(node_chunks),
    )
    if out_path is not None:
        p = Path(out_path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(blob)
    return blob


def load_binary_model(blob_or_path: bytes | Path) -> Tuple[CompactMlpModel | FixedGbdtModel, Dict[str, Any]]:
    """
    Fail-Closed binary reader verifying Magic, Version, 16-byte alignment,
    Header CRC32 (when stored in `reserved[2]`), Payload CRC32, and node/float bounds.
    """
    data = Path(blob_or_path).read_bytes() if isinstance(blob_or_path, (str, Path)) else bytes(blob_or_path)
    if len(data) < 64:
        raise ValueError(f"Corrupt V3AI weight file: size {len(data)} < 64-byte header.")

    (
        magic,
        version,
        model_type,
        f_dim,
        ls0,
        ls1,
        ls2,
        ls3,
        payload_bytes,
        pay_crc,
        out_scale,
        out_bias,
        res_alpha,
        _res0,
        _res1,
        hdr_crc,
    ) = HEADER_FULL_64_STRUCT.unpack_from(data, 0)

    if magic != V3AI_MAGIC:
        raise ValueError(f"Invalid V3AI magic: {magic!r}")
    if version != V3AI_VERSION:
        raise ValueError(f"Unsupported V3AI version: {version}")

    if hdr_crc != 0:
        calc_hdr_crc = crc32_ieee(data[:60])
        if calc_hdr_crc != hdr_crc:
            raise ValueError(f"Header CRC32 mismatch: expected 0x{hdr_crc:08X}, calculated 0x{calc_hdr_crc:08X}")

    if f_dim < 1 or f_dim > V3AI_MAX_FEATURES:
        raise ValueError(f"feature_dim {f_dim} out of range [1, {V3AI_MAX_FEATURES}]")
    if payload_bytes == 0 or (payload_bytes % 16) != 0 or len(data) < 64 + payload_bytes:
        raise ValueError(f"Invalid or unaligned payload_bytes={payload_bytes} (file size={len(data)})")

    payload = data[64:64 + payload_bytes]
    calc_pay_crc = crc32_ieee(payload)
    if calc_pay_crc != pay_crc:
        raise ValueError(f"Payload CRC32 mismatch: expected 0x{pay_crc:08X}, calculated 0x{calc_pay_crc:08X}")

    is_mlp = model_type in (V3AI_MODEL_MLP, V3AI_MODEL_MLP_RESIDUAL)
    is_gbdt = model_type in (V3AI_MODEL_GBDT, V3AI_MODEL_GBDT_RESIDUAL)
    if not (is_mlp or is_gbdt):
        raise ValueError(f"Unknown model_type: {model_type}")

    flags = ls3 if is_mlp else ls2
    cursor = 0
    if (flags & V3AI_WEIGHT_FLAG_HAS_NORM) != 0:
        mean = np.frombuffer(payload, dtype="<f4", count=f_dim, offset=cursor).copy()
        cursor += f_dim * 4
        inv_std = np.frombuffer(payload, dtype="<f4", count=f_dim, offset=cursor).copy()
        cursor += f_dim * 4
    else:
        mean = np.zeros(f_dim, dtype=np.float32)
        inv_std = np.ones(f_dim, dtype=np.float32)

    normalizer = InputNormalizer(feature_dim=f_dim, mean=mean, inv_std=inv_std)
    meta = {
        "version": version,
        "model_type": model_type,
        "feature_dim": f_dim,
        "layer_sizes": (ls0, ls1, ls2, ls3),
        "payload_bytes": payload_bytes,
        "payload_crc32": f"0x{pay_crc:08X}",
        "header_crc32": f"0x{hdr_crc:08X}",
    }

    if is_mlp:
        h1, h2 = ls0, ls1
        out_d = 1 if ls2 == 0 else ls2
        if h1 == 0 or h1 > 64 or h2 == 0 or h2 > 32 or out_d != 1:
            raise ValueError(f"Invalid MLP dimensions: {(h1, h2, out_d)}")
        needed = (h1 * f_dim + h1 + h2 * h1 + h2 + h2 + 1) * 4
        if cursor + needed > payload_bytes:
            raise ValueError("MLP payload truncated")

        w1 = np.frombuffer(payload, dtype="<f4", count=h1 * f_dim, offset=cursor).reshape(h1, f_dim).copy()
        cursor += h1 * f_dim * 4
        b1 = np.frombuffer(payload, dtype="<f4", count=h1, offset=cursor).copy()
        cursor += h1 * 4
        w2 = np.frombuffer(payload, dtype="<f4", count=h2 * h1, offset=cursor).reshape(h2, h1).copy()
        cursor += h2 * h1 * 4
        b2 = np.frombuffer(payload, dtype="<f4", count=h2, offset=cursor).copy()
        cursor += h2 * 4
        w3 = np.frombuffer(payload, dtype="<f4", count=h2, offset=cursor).copy()
        cursor += h2 * 4
        b3 = float(struct.unpack_from("<f", payload, cursor)[0])

        return (
            CompactMlpModel(
                normalizer=normalizer,
                h1_dim=h1,
                h2_dim=h2,
                w1=w1,
                b1=b1,
                w2=w2,
                b2=b2,
                w3=w3,
                b3=b3,
                output_scale=float(out_scale) if abs(out_scale) > 1.0e-8 else 1.0,
                output_bias=float(out_bias),
                residual_alpha=float(res_alpha),
                is_residual=(model_type == V3AI_MODEL_MLP_RESIDUAL),
            ),
            meta,
        )

    n_trees, n_nodes = ls0, ls1
    if n_trees == 0 or n_trees > 64 or n_nodes == 0 or n_nodes > 31:
        raise ValueError(f"Invalid GBDT dimensions: trees={n_trees}, nodes_per_tree={n_nodes}")
    needed = n_trees * n_nodes * 16
    if cursor + needed > payload_bytes:
        raise ValueError("GBDT payload truncated")

    trees: List[List[GbdtNodeSpec]] = []
    for _ in range(n_trees):
        t_list: List[GbdtNodeSpec] = []
        for _ in range(n_nodes):
            f_idx, lc, rc, is_lf, tv, _ = GBDT_NODE_STRUCT.unpack_from(payload, cursor)
            cursor += 16
            if is_lf == 0:
                if f_idx < 0 or f_idx >= f_dim:
                    raise ValueError("GBDT split feature_idx out of bounds")
                if lc <= 0 or lc >= n_nodes or rc <= 0 or rc >= n_nodes:
                    raise ValueError("GBDT child index out of bounds")
            t_list.append(GbdtNodeSpec(f_idx, lc, rc, is_lf, float(tv)))
        trees.append(t_list)

    return (
        FixedGbdtModel(
            normalizer=normalizer,
            num_trees=n_trees,
            nodes_per_tree=n_nodes,
            trees=trees,
            output_scale=float(out_scale) if abs(out_scale) > 1.0e-8 else 1.0,
            output_bias=float(out_bias),
            residual_alpha=float(res_alpha),
            is_residual=(model_type == V3AI_MODEL_GBDT_RESIDUAL),
        ),
        meta,
    )


# ---------------------------------------------------------------------------
# CLI Dataset Loader & Entrypoint
# ---------------------------------------------------------------------------

def load_distillation_records(
    path: Path,
) -> Tuple[np.ndarray, np.ndarray, Optional[np.ndarray], Optional[np.ndarray], Optional[np.ndarray]]:
    """Load training trajectories from JSONL or NPZ."""
    p = Path(path)
    if p.suffix.lower() == ".npz":
        z = np.load(p)
        return (
            z["features"],
            z["teacher_scores"],
            z["realized_returns"] if "realized_returns" in z else None,
            z["pathology_penalties"] if "pathology_penalties" in z else None,
            z["group_ids"] if "group_ids" in z else None,
        )

    feats: List[List[float]] = []
    teach: List[float] = []
    rets: List[float] = []
    pens: List[float] = []
    grps: List[int] = []
    has_ret = False
    has_pen = False

    for line in p.read_text(encoding="utf-8-sig").splitlines():
        s = line.strip()
        if not s or not s.startswith("{"):
            continue
        obj = json.loads(s)
        feats.append([float(v) for v in obj["features"]])
        teach.append(float(obj.get("teacher_score", obj.get("score", 1.0))))
        if "realized_return" in obj:
            has_ret = True
            rets.append(float(obj["realized_return"]))
        else:
            rets.append(0.0)
        if "pathology_penalty" in obj:
            has_pen = True
            pens.append(float(obj["pathology_penalty"]))
        else:
            pens.append(0.0)
        grps.append(int(obj.get("group_id", len(grps) // 4)))

    return (
        np.array(feats, dtype=np.float64),
        np.array(teach, dtype=np.float64),
        np.array(rets, dtype=np.float64) if has_ret else None,
        np.array(pens, dtype=np.float64) if has_pen else None,
        np.array(grps, dtype=np.int64),
    )


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Victoria 3 Counterfactual Advantage-Weighted MLP/GBDT Distiller & V3AI Binary Exporter"
    )
    parser.add_argument("--data", type=str, required=True, help="Input trajectory dataset (.jsonl or .npz)")
    parser.add_argument("--model-type", type=str, default="both", choices=["mlp", "gbdt", "both"])
    parser.add_argument("--out-dir", type=str, required=True, help="Directory to write .bin/.v3ai binary weights")
    parser.add_argument("--epochs", type=int, default=130)
    parser.add_argument("--trees", type=int, default=20)
    parser.add_argument("--depth", type=int, default=3)
    parser.add_argument("--residual", action="store_true", help="Export as RESIDUAL model over explicit planner")
    parser.add_argument("--seed", type=int, default=1836)
    args = parser.parse_args(argv)

    x, y_teach, r_ret, p_pen, g_ids = load_distillation_records(Path(args.data))
    clamp_bounds = (-2.5, 2.5) if args.residual else (0.05, 4.50)
    ds = prepare_counterfactual_distillation_targets(
        features=x,
        teacher_scores=y_teach,
        realized_returns=r_ret,
        pathology_penalties=p_pen,
        group_ids=g_ids,
        clamp_targets=clamp_bounds,
    )

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    report: Dict[str, Any] = {"samples": int(x.shape[0]), "feature_dim": int(x.shape[1])}

    if args.model_type in ("mlp", "both"):
        mlp, mlp_metrics = train_compact_mlp(ds, epochs=args.epochs, is_residual=args.residual, seed=args.seed)
        mlp_path = out_dir / "v3ai_mlp_32_16_1.bin"
        export_mlp_binary(mlp, mlp_path)
        reloaded_mlp, mlp_meta = load_binary_model(mlp_path)
        max_diff = float(np.max(np.abs(mlp.predict(x) - reloaded_mlp.predict(x))))
        report["mlp"] = {
            "weights_file": mlp_path.name,
            "bytes": mlp_path.stat().st_size,
            "metrics": mlp_metrics,
            "binary_meta": mlp_meta,
            "reload_max_abs_diff": max_diff,
        }

    if args.model_type in ("gbdt", "both"):
        gbdt, gbdt_metrics = train_fixed_gbdt(
            ds, num_trees=args.trees, depth=args.depth, is_residual=args.residual, seed=args.seed
        )
        gbdt_path = out_dir / "v3ai_gbdt_fixed.bin"
        export_gbdt_binary(gbdt, gbdt_path)
        reloaded_gbdt, gbdt_meta = load_binary_model(gbdt_path)
        max_diff = float(np.max(np.abs(gbdt.predict(x) - reloaded_gbdt.predict(x))))
        report["gbdt"] = {
            "weights_file": gbdt_path.name,
            "bytes": gbdt_path.stat().st_size,
            "metrics": gbdt_metrics,
            "binary_meta": gbdt_meta,
            "reload_max_abs_diff": max_diff,
        }

    (out_dir / "distill_report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
