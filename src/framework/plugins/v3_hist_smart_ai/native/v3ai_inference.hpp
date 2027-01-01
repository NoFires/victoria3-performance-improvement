/*
 * Victoria 3 Historical & Smart AI (v3_hist_smart_ai)
 * Zero-Dependency C++20 / SSE2 Inline MLP & GBDT Inference Engine with IEEE CRC32 Guard
 *
 * SPDX-License-Identifier: MIT
 *
 * Safety & Performance Contract:
 * - Pure x86_64 SSE2 (`<emmintrin.h>`), zero `-mavx` global pollution, zero external DLLs.
 * - Fixed static `alignas(16)` weight buffers: zero `new` / `malloc` / heap allocations.
 * - Full IEEE 802.3 CRC32 verification, finite-float validation, and tree cycle bounds:
 *   any corruption or mismatch fails closed and automatically falls back to `planner` / `vanilla`.
 */
#ifndef V3AI_INFERENCE_HPP
#define V3AI_INFERENCE_HPP

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>
#include "v3ai_types.h"

namespace v3ai {

constexpr uint32_t kMaxFeaturesPadded = 32u;
constexpr uint32_t kMaxMlpHidden1     = 64u;
constexpr uint32_t kMaxMlpHidden2     = 32u;
constexpr uint32_t kMaxGbdtTrees      = 64u;
constexpr uint32_t kMaxGbdtNodesTree  = 31u;
constexpr uint32_t kMaxGbdtTotalNodes = kMaxGbdtTrees * kMaxGbdtNodesTree;

/* Pure scalar IEEE 802.3 CRC32 (polynomial 0xEDB88320u, zero table allocation needed) */
inline uint32_t compute_crc32(const void *data, size_t len) noexcept {
    if (!data && len > 0) return 0u;
    const auto *bytes = static_cast<const uint8_t *>(data);
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(bytes[i]);
        for (int bit = 0; bit < 8; ++bit) {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

inline bool is_finite_f32(float v) noexcept {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return ((bits & 0x7F800000u) != 0x7F800000u);
}

struct alignas(64) CompiledModelSlot {
    bool     valid;
    uint32_t model_type;      /* V3AiModelType */
    uint32_t feature_dim;     /* 1..32 */
    uint32_t h1_dim;          /* MLP hidden 1 (1..64) */
    uint32_t h2_dim;          /* MLP hidden 2 (1..32) */
    uint32_t num_trees;       /* GBDT tree count (1..64) */
    uint32_t nodes_per_tree;  /* GBDT max nodes per tree (1..31) */
    uint32_t payload_crc32;
    float    output_scale;
    float    output_bias;
    float    residual_alpha;

    alignas(16) float feat_mean[kMaxFeaturesPadded];
    alignas(16) float feat_inv_std[kMaxFeaturesPadded];

    /* 16-byte aligned row-padded MLP weights for 4-wide SSE2 dot products */
    alignas(16) float mlp_w1[kMaxMlpHidden1][kMaxFeaturesPadded];
    alignas(16) float mlp_b1[kMaxMlpHidden1];
    alignas(16) float mlp_w2[kMaxMlpHidden2][kMaxMlpHidden1];
    alignas(16) float mlp_b2[kMaxMlpHidden2];
    alignas(16) float mlp_w3[kMaxMlpHidden2];
    float             mlp_b3;

    /* Fixed-size GBDT node storage */
    alignas(16) V3AiGbdtNode gbdt_nodes[kMaxGbdtTotalNodes];
};

inline void clear_model_slot(CompiledModelSlot &slot) noexcept {
    std::memset(&slot, 0, sizeof(slot));
    slot.output_scale   = 1.0f;
    slot.output_bias    = 0.0f;
    slot.residual_alpha = 0.25f;
    for (uint32_t i = 0; i < kMaxFeaturesPadded; ++i) {
        slot.feat_inv_std[i] = 1.0f;
    }
}

/* Horizontal sum of 4 packed float32 lanes in an SSE2 `__m128` register */
inline float sse2_hsum_ps(__m128 v) noexcept {
    __m128 shuf = _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1));
    __m128 sums = _mm_add_ps(v, shuf);
    shuf        = _mm_movehl_ps(shuf, sums);
    sums        = _mm_add_ss(sums, shuf);
    return _mm_cvtss_f32(sums);
}

/*
 * Parse and validate a binary "V3AI" weights image into `out_slot`.
 * Fail-Closed: returns V3MF_OK (0) ONLY when magic, version, bounds, CRC32, and all floats/nodes are valid.
 */
inline int load_model_from_bytes(const void *raw_buf, size_t total_len, CompiledModelSlot &out_slot, char *err_buf, size_t err_cap) noexcept {
    clear_model_slot(out_slot);
    auto set_err = [&](const char *msg) -> int {
        if (err_buf && err_cap > 0) {
            size_t n = std::strlen(msg);
            if (n >= err_cap) n = err_cap - 1;
            std::memcpy(err_buf, msg, n);
            err_buf[n] = '\0';
        }
        return V3MF_EFAIL;
    };

    if (!raw_buf || total_len < sizeof(V3AiWeightsHeader)) {
        return set_err("buffer smaller than 64-byte V3AiWeightsHeader");
    }

    V3AiWeightsHeader hdr{};
    std::memcpy(&hdr, raw_buf, sizeof(hdr));

    if (std::memcmp(hdr.magic, V3AI_WEIGHTS_MAGIC_STR, 4) != 0) {
        return set_err("invalid weights magic (expected 'V3AI')");
    }
    if (hdr.version != 1u) {
        return set_err("unsupported weights format version");
    }
    if (hdr.feature_dim == 0u || hdr.feature_dim > V3AI_MAX_FEATURES) {
        return set_err("feature_dim out of supported range [1, 32]");
    }
    if (hdr.payload_bytes > total_len - sizeof(V3AiWeightsHeader)) {
        return set_err("payload_bytes exceeds file size");
    }

    const auto *payload = static_cast<const uint8_t *>(raw_buf) + sizeof(V3AiWeightsHeader);
    const uint32_t actual_crc = compute_crc32(payload, hdr.payload_bytes);
    if (actual_crc != hdr.payload_crc32) {
        return set_err("CRC32 checksum mismatch (corrupted weights rejected)");
    }

    const float scale = (is_finite_f32(hdr.output_scale) && std::fabs(hdr.output_scale) > 1e-8f)
                      ? hdr.output_scale : 1.0f;
    const float bias  = is_finite_f32(hdr.output_bias) ? hdr.output_bias : 0.0f;
    const float alpha = is_finite_f32(hdr.residual_alpha) ? v3ai_clampf(hdr.residual_alpha, 0.0f, 2.0f) : 0.25f;

    const bool is_mlp = (hdr.model_type == V3AI_MODEL_MLP || hdr.model_type == V3AI_MODEL_MLP_RESIDUAL);
    const bool is_gbdt = (hdr.model_type == V3AI_MODEL_GBDT || hdr.model_type == V3AI_MODEL_GBDT_RESIDUAL);
    if (!is_mlp && !is_gbdt) {
        return set_err("unknown model_type in V3AiWeightsHeader");
    }

    size_t cursor = 0;
    const uint32_t flags = is_mlp ? hdr.layer_sizes[3] : hdr.layer_sizes[2];
    if ((flags & V3AI_WEIGHT_FLAG_HAS_NORM) != 0u) {
        const size_t norm_bytes = static_cast<size_t>(hdr.feature_dim) * 2u * sizeof(float);
        if (cursor + norm_bytes > hdr.payload_bytes) {
            return set_err("payload truncated in feature normalization stats");
        }
        std::memcpy(out_slot.feat_mean, payload + cursor, hdr.feature_dim * sizeof(float));
        cursor += hdr.feature_dim * sizeof(float);
        std::memcpy(out_slot.feat_inv_std, payload + cursor, hdr.feature_dim * sizeof(float));
        cursor += hdr.feature_dim * sizeof(float);
        for (uint32_t i = 0; i < hdr.feature_dim; ++i) {
            if (!is_finite_f32(out_slot.feat_mean[i]) || !is_finite_f32(out_slot.feat_inv_std[i])) {
                clear_model_slot(out_slot);
                return set_err("non-finite float in feature normalization stats");
            }
        }
    }

    if (is_mlp) {
        const uint32_t h1  = hdr.layer_sizes[0];
        const uint32_t h2  = hdr.layer_sizes[1];
        const uint32_t out = (hdr.layer_sizes[2] == 0u) ? 1u : hdr.layer_sizes[2];
        if (h1 == 0u || h1 > kMaxMlpHidden1 || h2 == 0u || h2 > kMaxMlpHidden2 || out != 1u) {
            clear_model_slot(out_slot);
            return set_err("MLP layer dimensions exceed static inline capacities (max 64x32x1)");
        }

        const size_t total_floats = static_cast<size_t>(h1) * hdr.feature_dim + h1 +
                                    static_cast<size_t>(h2) * h1 + h2 +
                                    static_cast<size_t>(h2) + 1u;
        const size_t needed_bytes = total_floats * sizeof(float);
        if (cursor + needed_bytes > hdr.payload_bytes) {
            clear_model_slot(out_slot);
            return set_err("MLP payload shorter than required weight tensor count");
        }

        auto read_f32 = [&](float &dst) -> bool {
            std::memcpy(&dst, payload + cursor, sizeof(float));
            cursor += sizeof(float);
            return is_finite_f32(dst);
        };

        for (uint32_t r = 0; r < h1; ++r) {
            for (uint32_t c = 0; c < hdr.feature_dim; ++c) {
                if (!read_f32(out_slot.mlp_w1[r][c])) {
                    clear_model_slot(out_slot);
                    return set_err("NaN/Inf detected in MLP W1");
                }
            }
        }
        for (uint32_t r = 0; r < h1; ++r) {
            if (!read_f32(out_slot.mlp_b1[r])) {
                clear_model_slot(out_slot);
                return set_err("NaN/Inf detected in MLP B1");
            }
        }
        for (uint32_t r = 0; r < h2; ++r) {
            for (uint32_t c = 0; c < h1; ++c) {
                if (!read_f32(out_slot.mlp_w2[r][c])) {
                    clear_model_slot(out_slot);
                    return set_err("NaN/Inf detected in MLP W2");
                }
            }
        }
        for (uint32_t r = 0; r < h2; ++r) {
            if (!read_f32(out_slot.mlp_b2[r])) {
                clear_model_slot(out_slot);
                return set_err("NaN/Inf detected in MLP B2");
            }
        }
        for (uint32_t c = 0; c < h2; ++c) {
            if (!read_f32(out_slot.mlp_w3[c])) {
                clear_model_slot(out_slot);
                return set_err("NaN/Inf detected in MLP W3");
            }
        }
        if (!read_f32(out_slot.mlp_b3)) {
            clear_model_slot(out_slot);
            return set_err("NaN/Inf detected in MLP B3");
        }

        out_slot.h1_dim = h1;
        out_slot.h2_dim = h2;
    } else {
        const uint32_t n_trees = hdr.layer_sizes[0];
        const uint32_t n_nodes = hdr.layer_sizes[1];
        if (n_trees == 0u || n_trees > kMaxGbdtTrees || n_nodes == 0u || n_nodes > kMaxGbdtNodesTree) {
            clear_model_slot(out_slot);
            return set_err("GBDT dimensions exceed static inline capacities (max 64 trees x 31 nodes)");
        }
        const size_t total_nodes  = static_cast<size_t>(n_trees) * n_nodes;
        const size_t needed_bytes = total_nodes * sizeof(V3AiGbdtNode);
        if (cursor + needed_bytes > hdr.payload_bytes) {
            clear_model_slot(out_slot);
            return set_err("GBDT payload shorter than required node array");
        }

        std::memcpy(out_slot.gbdt_nodes, payload + cursor, needed_bytes);
        for (size_t i = 0; i < total_nodes; ++i) {
            const V3AiGbdtNode &nd = out_slot.gbdt_nodes[i];
            if (!is_finite_f32(nd.threshold_or_value)) {
                clear_model_slot(out_slot);
                return set_err("NaN/Inf detected in GBDT node value");
            }
            if (nd.is_leaf == 0u) {
                if (nd.feature_idx < 0 || static_cast<uint32_t>(nd.feature_idx) >= hdr.feature_dim) {
                    clear_model_slot(out_slot);
                    return set_err("GBDT split feature_idx out of bounds");
                }
                if (nd.left_child <= 0 || static_cast<uint32_t>(nd.left_child) >= n_nodes ||
                    nd.right_child <= 0 || static_cast<uint32_t>(nd.right_child) >= n_nodes) {
                    clear_model_slot(out_slot);
                    return set_err("GBDT child index out of bounds or cyclic");
                }
            }
        }
        out_slot.num_trees      = n_trees;
        out_slot.nodes_per_tree = n_nodes;
    }

    out_slot.model_type     = hdr.model_type;
    out_slot.feature_dim    = hdr.feature_dim;
    out_slot.payload_crc32  = actual_crc;
    out_slot.output_scale   = scale;
    out_slot.output_bias    = bias;
    out_slot.residual_alpha = alpha;
    out_slot.valid          = true;
    return V3MF_OK;
}

/*
 * Fast SSE2 inline forward pass on fixed stack-aligned registers/arrays.
 * Zero heap allocation, zero locks, bounded constant-time execution.
 */
inline float infer_model_sse2(const CompiledModelSlot &m, const float *raw_features) noexcept {
    if (!m.valid || !raw_features) {
        return 1.0f;
    }

    alignas(16) float x[kMaxFeaturesPadded] = {0.0f};
    const uint32_t f_pad4 = (m.feature_dim + 3u) & ~3u;
    for (uint32_t i = 0; i < m.feature_dim; ++i) {
        x[i] = raw_features[i];
    }

    /* Vectorized feature normalization: x = (x - mean) * inv_std */
    for (uint32_t i = 0; i < f_pad4; i += 4u) {
        __m128 vx    = _mm_load_ps(&x[i]);
        __m128 vmean = _mm_load_ps(&m.feat_mean[i]);
        __m128 vstd  = _mm_load_ps(&m.feat_inv_std[i]);
        __m128 vnorm = _mm_mul_ps(_mm_sub_ps(vx, vmean), vstd);
        _mm_store_ps(&x[i], vnorm);
    }
    for (uint32_t i = m.feature_dim; i < f_pad4; ++i) {
        x[i] = 0.0f;
    }

    float raw_out = 0.0f;
    const bool is_mlp = (m.model_type == V3AI_MODEL_MLP || m.model_type == V3AI_MODEL_MLP_RESIDUAL);
    if (is_mlp) {
        alignas(16) float h1[kMaxMlpHidden1] = {0.0f};
        alignas(16) float h2[kMaxMlpHidden2] = {0.0f};
        const uint32_t h1_pad4 = (m.h1_dim + 3u) & ~3u;
        const uint32_t h2_pad4 = (m.h2_dim + 3u) & ~3u;
        const __m128 vzero = _mm_setzero_ps();

        /* Layer 1: H1 = ReLU(W1 * x + B1) */
        for (uint32_t r = 0; r < m.h1_dim; ++r) {
            __m128 acc = _mm_setzero_ps();
            for (uint32_t c = 0; c < f_pad4; c += 4u) {
                __m128 vw = _mm_load_ps(&m.mlp_w1[r][c]);
                __m128 vx = _mm_load_ps(&x[c]);
                acc = _mm_add_ps(acc, _mm_mul_ps(vw, vx));
            }
            const float val = sse2_hsum_ps(acc) + m.mlp_b1[r];
            h1[r] = (val > 0.0f) ? val : 0.0f;
        }
        /* Vectorized ReLU clamp & zero tail */
        for (uint32_t r = 0; r < h1_pad4; r += 4u) {
            __m128 vh = _mm_load_ps(&h1[r]);
            _mm_store_ps(&h1[r], _mm_max_ps(vh, vzero));
        }

        /* Layer 2: H2 = ReLU(W2 * H1 + B2) */
        for (uint32_t r = 0; r < m.h2_dim; ++r) {
            __m128 acc = _mm_setzero_ps();
            for (uint32_t c = 0; c < h1_pad4; c += 4u) {
                __m128 vw = _mm_load_ps(&m.mlp_w2[r][c]);
                __m128 vh = _mm_load_ps(&h1[c]);
                acc = _mm_add_ps(acc, _mm_mul_ps(vw, vh));
            }
            const float val = sse2_hsum_ps(acc) + m.mlp_b2[r];
            h2[r] = (val > 0.0f) ? val : 0.0f;
        }

        /* Output Layer: Linear(W3 * H2 + B3) */
        __m128 out_acc = _mm_setzero_ps();
        for (uint32_t c = 0; c < h2_pad4; c += 4u) {
            __m128 vw = _mm_load_ps(&m.mlp_w3[c]);
            __m128 vh = _mm_load_ps(&h2[c]);
            out_acc = _mm_add_ps(out_acc, _mm_mul_ps(vw, vh));
        }
        raw_out = sse2_hsum_ps(out_acc) + m.mlp_b3;
    } else {
        /* GBDT Ensemble traversal (bounded depth <= nodes_per_tree) */
        float sum = 0.0f;
        for (uint32_t t = 0; t < m.num_trees; ++t) {
            const V3AiGbdtNode *tree = &m.gbdt_nodes[t * m.nodes_per_tree];
            uint32_t idx = 0u;
            for (uint32_t step = 0; step < m.nodes_per_tree; ++step) {
                const V3AiGbdtNode &nd = tree[idx];
                if (nd.is_leaf != 0u) {
                    sum += nd.threshold_or_value;
                    break;
                }
                const float fval = x[static_cast<uint32_t>(nd.feature_idx)];
                const uint32_t next = (fval <= nd.threshold_or_value)
                                    ? static_cast<uint32_t>(nd.left_child)
                                    : static_cast<uint32_t>(nd.right_child);
                if (next <= idx || next >= m.nodes_per_tree) {
                    break;
                }
                idx = next;
            }
        }
        raw_out = sum;
    }

    const float scaled = raw_out * m.output_scale + m.output_bias;
    return is_finite_f32(scaled) ? scaled : 1.0f;
}

} // namespace v3ai

#endif /* V3AI_INFERENCE_HPP */
