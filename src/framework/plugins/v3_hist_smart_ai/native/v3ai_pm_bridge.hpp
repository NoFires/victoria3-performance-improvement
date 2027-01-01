/*
 * Victoria 3 Historical & Smart AI (v3_hist_smart_ai)
 * Phase 3 Production Method (PM) Smart Evaluation & Anti-Shortage Chain Guard (Iter 5 v0.5.0)
 *
 * SPDX-License-Identifier: MIT
 *
 * Architectural & Gate Compliance Guarantees (#43 / #45 / #85 / #93):
 * 1. Zero Raw RVAs & Zero V3Performance v0.5.5 Overlap:
 *    `kAnchorEvalPmScore` (`ai.pm.eval_pm_score`) resolves dynamically via `sdk/v3mf_anchor.h` with
 *    zero overlap against all 584 V3Performance v0.5.5 hooks, PrologueGuards, and `.pdata` ranges.
 * 2. Zero Kernel Syscalls & Zero Second-Level Dereferences on Hot Path:
 *    - UI Tooltip isolation: `call->args[7] != 0ULL` returns on line 1 with zero memory touches.
 *    - `pm` (`args[3]`) and `pmg` (`args[4]`) pointers are used strictly as `uintptr_t` identity keys
 *      into the `.bss` static open-addressing hash maps (`pm_ptr_map` / `pmg_ptr_map`) and are NEVER
 *      dereferenced on the hot path (automatically rejecting engine dummy PM/PMG singletons in O(1)).
 *    - Only first-level fixed positive offsets of engine-passed call arguments are read via
 *      `hot_arg_read_pod` / `hot_arg_read_bytes`: `*out_score` (`+0x00`), `country_id` (`country + 0x18`),
 *      and `(state_id, building_level)` (`building + 0xE4..0xEC`).
 *    - The ONLY write target is the hook output parameter `*out_score` (`args[0]`); `INT64_MIN` invalid
 *      sentinels (`<= -900000000000000LL`) are strictly preserved untouched.
 * 3. Single-Thread Cold Catalog Rebuild & Zero Runtime Engine Function Calls:
 *    `rebuild_pm_catalog_snapshot` reads statically RIP-decoded Jomini DB slots (`goods_db_slot`,
 *    `pop_db_slot`, `btype_db_slot`) only after `*_db_created != 0` under the global `refresh_lock`
 *    token, decoding `CProductionMethod` input/output `CGoodsBundle` (`+0x48` / `+0x98`) and 1-level
 *    `building_modifiers` Robin-Hood hash buckets (`(*(pm + 0x5A0))[0] + 0x10`).
 * 4. Sign-Aware Monotonic Score Scaling:
 *    Never multiplies negative (loss-making) scores by `< 1.0` factors (preventing sign-inversion rank
 *    promotion of unprofitable PMs); clamps adjusted scores to `[-100000000000000LL, +100000000000000LL]`.
 */
#ifndef V3AI_PM_BRIDGE_HPP
#define V3AI_PM_BRIDGE_HPP

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "v3ai_engine_bridge.hpp"

namespace v3ai {

constexpr uint32_t kPmMaxPops            = 32u;
constexpr uint32_t kPmMaxCatalogPms      = 1024u;
constexpr uint32_t kPmMaxCatalogPmgs     = 512u;
constexpr uint32_t kPmPtrHashSlotsPms    = 2048u; /* Power of 2 >= 2 * kPmMaxCatalogPms */
constexpr uint32_t kPmPtrHashMaskPms     = kPmPtrHashSlotsPms - 1u;
constexpr uint32_t kPmPtrHashSlotsPmgs   = 1024u; /* Power of 2 >= 2 * kPmMaxCatalogPmgs */
constexpr uint32_t kPmPtrHashMaskPmgs    = kPmPtrHashSlotsPmgs - 1u;
constexpr uint32_t kPmMaxSparseIo        = 8u;
constexpr uint32_t kPmMaxGroupMembers    = 16u;

/* Fixed-point scale (10^5) & safe clamping bounds well clear of `INT64_MIN` invalid sentinel */
constexpr int64_t  kPmInvalidCutoffFp5   = -900000000000000LL;
constexpr int64_t  kPmScoreClampMinFp5   = -100000000000000LL;
constexpr int64_t  kPmScoreClampMaxFp5   =  100000000000000LL;

/* Verified Victoria 3 1.15.3 structure offsets (all <= 0x0FE4) */
constexpr size_t   kOffDbItemsPtr        = 0x0080u;
constexpr size_t   kOffDbItemsCount      = 0x008Cu;
constexpr size_t   kOffEntrySeqIdx       = 0x0010u;
constexpr size_t   kOffEntryKeyStr       = 0x0018u;

constexpr size_t   kOffGoodFlags         = 0x0040u;
constexpr size_t   kOffGoodBasePrice     = 0x0044u;
constexpr size_t   kOffPopsDbModIdsPtr   = 0x0FD8u;
constexpr size_t   kOffPopsDbModIdsLen   = 0x0FE4u;

constexpr size_t   kOffBTypePmgsPtr      = 0x0098u;
constexpr size_t   kOffBTypePmgsCount    = 0x00A4u;
constexpr size_t   kOffPmgPmsPtr         = 0x0040u;
constexpr size_t   kOffPmgPmsCount       = 0x004Cu;

constexpr size_t   kOffPmOverrideKind    = 0x0042u;
constexpr size_t   kOffPmInputBundle     = 0x0048u;
constexpr size_t   kOffPmOutputBundle    = 0x0098u;
constexpr size_t   kOffPmCompiledModsPtr = 0x05A0u;

constexpr size_t   kOffBundleAmountsPtr  = 0x0008u;
constexpr size_t   kOffBundleAmountsLen  = 0x0014u;
constexpr size_t   kOffBundleBitset      = 0x0020u;

constexpr size_t   kOffModNodeInline     = 0x0010u;
constexpr size_t   kOffModNodeBucketsPtr = 0x0008u;
constexpr size_t   kOffModNodeCount      = 0x0010u;
constexpr size_t   kOffModNodeMask       = 0x0014u;
constexpr size_t   kOffModNodeMaxProbe   = 0x0018u;
constexpr size_t   kModNodeBucketStride  = 0x0018u;

/* First-level offsets on engine-passed hook arguments (`country_rdx`, `building_r8`) */
constexpr size_t   kOffArgCountryId      = 0x0018u;
constexpr size_t   kOffArgBldgStateId    = 0x00E4u; /* Followed immediately by `int32_t level` at `+0x00E8` */

/*
 * Zero-collision IDA signature for `CAIStrategy::EvaluateProductionMethodScore` (`ai.pm.eval_pm_score`):
 * - 0 RNG reads/advances across the entire function body;
 * - 0 overlap with all 584 V3Performance v0.5.5 hooks, PrologueGuards, and `.pdata` ranges.
 */
inline V3mfAnchor make_eval_pm_score_anchor() noexcept {
    const V3mfAnchor a = {
        "ai.pm.eval_pm_score",
        nullptr,
        "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 48 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 C8 E7 FF FF B8 38 19 00",
        V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
    };
    return a;
}

struct PmGoodAmount {
    uint16_t good_idx;
    uint16_t is_local;
    float    amount_per_lvl; /* Units per building level (FP5 / 100000.0f) */
    float    base_price;
};

struct PmCatalogEntry {
    uintptr_t    pm_ptr;         /* Identity key ONLY; never dereferenced on hot path */
    int32_t      pm_seq_idx;
    uint8_t      override_kind;  /* 0 = normal, 1 = low_pop_method, 2 = coastal/port special */
    uint8_t      input_count;
    uint8_t      output_count;
    uint8_t      reserved_pad;
    PmGoodAmount inputs[kPmMaxSparseIo];
    PmGoodAmount outputs[kPmMaxSparseIo];
    float        input_value_per_lvl;
    float        output_value_per_lvl;
    float        eng_acad_per_lvl;
    float        machinists_per_lvl;
    float        total_skilled_per_lvl;
    float        total_workforce_per_lvl;
};

struct PmgCatalogEntry {
    uintptr_t pm_group_ptr; /* Identity key ONLY; never dereferenced on hot path */
    uint16_t  member_lut_ids[kPmMaxGroupMembers];
    uint16_t  baseline_lut_id; /* Member with the lowest input value per level ("floor" PM) */
    uint8_t   member_count;
    uint8_t   reserved_pad[3];
};

struct PmPtrMapSlot {
    uintptr_t key_ptr;
    uint16_t  lut_id; /* 1-based index into `pms[]` / `pmgs[]` (`0` = empty slot) */
    uint16_t  pad[3];
};

struct alignas(64) PmStaticCatalog {
    volatile LONG   ready; /* 0 = empty, 1 = ready */
    uint32_t        pm_count;
    uint32_t        pmg_count;
    uint32_t        goods_count;
    const void     *cached_btype_db_ptr;
    uint8_t         good_is_local[kMaxGoodsCatalog];
    float           good_base_price[kMaxGoodsCatalog];
    PmCatalogEntry  pms[kPmMaxCatalogPms];
    PmgCatalogEntry pmgs[kPmMaxCatalogPmgs];
    PmPtrMapSlot    pm_ptr_map[kPmPtrHashSlotsPms];
    PmPtrMapSlot    pmg_ptr_map[kPmPtrHashSlotsPmgs];
};

inline void clear_pm_catalog(PmStaticCatalog &lut) noexcept {
    std::memset(&lut, 0, sizeof(lut));
}

/* Hot-reloadable `.ini` policy parameters for Phase 3 PM evaluation */
struct PmPolicyParams {
    bool  enable_pm_eval;               /* [general] / [pm] master toggle (default: true) */
    float zero_supply_mult;             /* 0.02: hard block when required upstream supply == 0 */
    float severe_shortage_thresh;       /* 0.45: projected post-switch relative price >= +45% */
    float severe_shortage_mult;         /* 0.08: strong damping on severe post-switch shortage */
    float tight_input_thresh;           /* 0.22: projected post-switch relative price >= +22% */
    float tight_input_base_mult;        /* 0.55: entry damping at tight_input_thresh */
    float active_starved_damping;       /* 0.65: self-rescue damping on currently active starved PM */
    float active_starved_price_rel;     /* 0.58: active PM input starvation price threshold */
    float min_eng_cov_ratio;            /* 0.50: minimum state engineer+academic qualification ratio */
    float min_skilled_cov_ratio;        /* 0.85: minimum state total skilled qualification ratio */
    float low_literacy_thresh;          /* 0.22: literacy threshold for premodern high-tech PM guard */
    float abundant_labor_ratio;         /* 0.12: free labor ratio above which labor-saving PM is damped */
    float scarce_labor_ratio;           /* 0.035: free labor ratio below which automation is boosted */
    float labor_saving_surplus_damping; /* 0.30: damping when burning scarce inputs to fire cheap peasants */
    float labor_saving_scarce_boost;    /* 1.25: boost for clean automation in labor-exhausted states */
    float scarce_output_relief_thresh;  /* 0.25: output price threshold for safe expansion PM boost */
    float scarce_output_relief_boost;   /* 1.14: mild stickiness-overcoming boost when inputs are healthy */
};

inline PmPolicyParams default_pm_policy_params() noexcept {
    PmPolicyParams p{};
    p.enable_pm_eval               = true;
    p.zero_supply_mult             = 0.02f;
    p.severe_shortage_thresh       = 0.45f;
    p.severe_shortage_mult         = 0.08f;
    p.tight_input_thresh           = 0.22f;
    p.tight_input_base_mult        = 0.55f;
    p.active_starved_damping       = 0.65f;
    p.active_starved_price_rel     = 0.58f;
    p.min_eng_cov_ratio            = 0.50f;
    p.min_skilled_cov_ratio        = 0.85f;
    p.low_literacy_thresh          = 0.22f;
    p.abundant_labor_ratio         = 0.12f;
    p.scarce_labor_ratio           = 0.035f;
    p.labor_saving_surplus_damping = 0.30f;
    p.labor_saving_scarce_boost    = 1.25f;
    p.scarce_output_relief_thresh  = 0.25f;
    p.scarce_output_relief_boost   = 1.14f;
    return p;
}

/* Lock-free atomic diagnostic counters for `v3ai.status` and exit telemetry dumps */
struct alignas(64) PmTelemetryCounters {
    volatile LONG64 eval_calls;
    volatile LONG64 tooltip_bypasses;
    volatile LONG64 shadow_evals;
    volatile LONG64 active_starved_damps;
    volatile LONG64 cand_supply_damps;
    volatile LONG64 cand_qual_damps;
    volatile LONG64 cand_labor_saving_damps;
    volatile LONG64 cand_automation_boosts;
    volatile LONG64 cand_output_relief_boosts;
};

/* POD snapshot views consumed by `eval_pm_score_core` (zero pointers, zero syscalls) */
struct PmCountryView {
    uint8_t  valid;
    uint8_t  is_human;
    uint8_t  is_premodern_law; /* Traditionalism or Serfdom active */
    uint8_t  in_default;
    uint32_t market_id;
    float    literacy;         /* [0.0 .. 1.0] */
};

struct PmStateView {
    uint8_t valid;
    uint8_t has_exact_quals;   /* 1 when `avail_eng_acad` / `avail_all_skilled` carry exact headcounts */
    uint8_t zero_engineers;
    uint8_t zero_machinists;
    float   market_access;     /* [0.0 .. 1.0] */
    float   free_labor_ratio;  /* (peasants + unemployed) / max(total_workforce, 1) */
    float   avail_eng_acad;    /* Available qualifications: engineers + academics (headcount) */
    float   avail_all_skilled; /* Available qualifications: engineers + academics + machinists */
};

struct PmGoodView {
    uint8_t valid;
    uint8_t has_exact_orders;  /* 1 when `buy_orders` & `sell_orders` carry exact market/state units */
    uint8_t pad[2];
    float   buy_orders;
    float   sell_orders;
    float   price_rel;         /* [-0.75 .. +0.75] */
};

using PmQueryCountryFn = bool (*)(const void *ctx, uint32_t country_id, PmCountryView &out) noexcept;
using PmQueryStateFn   = bool (*)(const void *ctx, uint32_t state_id, PmStateView &out) noexcept;
using PmQueryGoodFn    = bool (*)(
    const void *ctx,
    uint32_t market_id,
    uint32_t state_id,
    uint16_t good_idx,
    uint8_t is_local,
    PmGoodView &out
) noexcept;

struct PmSnapshotAdapter {
    const void      *user_ctx;
    PmQueryCountryFn query_country;
    PmQueryStateFn   query_state;
    PmQueryGoodFn    query_good;
    const uint8_t   *mp_role_flag = nullptr; /* Only offline adapters omit the live flag. */
    const void      *commit_ctx = nullptr;
    bool (*can_commit)(const void *, uint32_t) = nullptr;
};

/* ============================================================================
 * Lock-Free Static Pointer Open-Addressing Hash Helpers (Zero Dereferences)
 * ============================================================================ */

inline uint32_t pm_hash_ptr_identity(uintptr_t p) noexcept {
    uint64_t x = static_cast<uint64_t>(p);
    x ^= (x >> 33u);
    x *= 0xFF51AFD7ED558CCDULL;
    x ^= (x >> 33u);
    return static_cast<uint32_t>(x);
}

inline bool pm_ptr_map_find(
    const PmPtrMapSlot *table,
    uint32_t cap_pow2,
    uintptr_t key_ptr,
    uint16_t &out_idx0
) noexcept {
    if (!table || key_ptr == 0u || cap_pow2 == 0u) return false;
    const uint32_t mask = cap_pow2 - 1u;
    const uint32_t base = pm_hash_ptr_identity(key_ptr) & mask;
    for (uint32_t probe = 0u; probe < 64u && probe < cap_pow2; ++probe) {
        const uint32_t slot = (base + probe) & mask;
        const uintptr_t k = table[slot].key_ptr;
        if (k == key_ptr && table[slot].lut_id > 0u) {
            out_idx0 = static_cast<uint16_t>(table[slot].lut_id - 1u);
            return true;
        }
        if (k == 0u) return false;
    }
    return false;
}

inline bool pm_ptr_map_insert(
    PmPtrMapSlot *table,
    uint32_t cap_pow2,
    uintptr_t key_ptr,
    uint16_t idx0
) noexcept {
    if (!table || key_ptr == 0u || cap_pow2 == 0u) return false;
    const uint32_t mask = cap_pow2 - 1u;
    const uint32_t base = pm_hash_ptr_identity(key_ptr) & mask;
    for (uint32_t probe = 0u; probe < cap_pow2; ++probe) {
        const uint32_t slot = (base + probe) & mask;
        if (table[slot].key_ptr == key_ptr || table[slot].key_ptr == 0u) {
            table[slot].key_ptr = key_ptr;
            table[slot].lut_id  = static_cast<uint16_t>(idx0 + 1u);
            return true;
        }
    }
    return false;
}

/* ============================================================================
 * Cold-Path Static Catalog Builder (Single-Threaded under `refresh_lock`)
 * - Every function touching `snapshot_read_*` carries `rebuild` / `snapshot` in its name.
 * - Zero runtime calls into any engine function; reads RIP-decoded `.data` DB slots only.
 * ============================================================================ */

inline bool rebuild_pm_read_std_string(
    PageValidTlb &tlb,
    const uint8_t *str_ptr,
    char *out_buf,
    size_t out_cap
) noexcept {
    if (!out_buf || out_cap == 0u) return false;
    out_buf[0] = '\0';
    if (!str_ptr) return false;

    uint8_t raw[0x20u] = {0};
    if (!snapshot_read_bytes(tlb, str_ptr, raw, sizeof(raw), alignof(void *), false)) return false;

    uint64_t len = 0u;
    uint64_t cap = 0u;
    std::memcpy(&len, raw + 0x10u, sizeof(uint64_t));
    std::memcpy(&cap, raw + 0x18u, sizeof(uint64_t));
    if (len == 0u) return true;
    if (len > cap || len > 256u) return false;

    size_t copy_n = static_cast<size_t>(len);
    if (copy_n >= out_cap) copy_n = out_cap - 1u;

    if (cap <= 15u) {
        std::memcpy(out_buf, raw, copy_n);
        out_buf[copy_n] = '\0';
        return true;
    }

    const void *heap_ptr = nullptr;
    std::memcpy(&heap_ptr, raw, sizeof(heap_ptr));
    if (!snapshot_read_bytes(tlb, heap_ptr, out_buf, copy_n, 1u, false)) {
        out_buf[0] = '\0';
        return false;
    }
    out_buf[copy_n] = '\0';
    return true;
}

inline bool rebuild_pm_decode_bundle(
    PageValidTlb &tlb,
    const uint8_t *bundle_ptr,
    const PmStaticCatalog &lut,
    PmGoodAmount out_list[kPmMaxSparseIo],
    uint8_t &out_count
) noexcept {
    out_count = 0u;
    if (!bundle_ptr || lut.goods_count == 0u) return false;

    uint8_t hdr[0x30u] = {0};
    if (!snapshot_read_bytes(tlb, bundle_ptr, hdr, sizeof(hdr), alignof(void *), false)) return false;

    int64_t amounts_fp5[kMaxGoodsCatalog];
    if (!snapshot_decode_goods_map_header(tlb, hdr, nullptr, amounts_fp5)) return false;

    uint8_t cnt = 0u;
    for (uint32_t g = 0u; g < kMaxGoodsCatalog; ++g) {
        const int64_t raw = amounts_fp5[g];
        if (raw == 0) continue;
        if (g >= lut.goods_count || cnt == kPmMaxSparseIo || lut.good_base_price[g] <= 0.0f) return false;
        /* A stored amount must identify one FP5 value when comparing group members. */
        if (raw < 0 || raw >= (1LL << 53)) return false;
        const float units = static_cast<float>(raw) / static_cast<float>(kFixedScale);
        if (static_cast<int64_t>(static_cast<double>(units) * kFixedScale + 0.5) != raw) return false;
        out_list[cnt++] = {static_cast<uint16_t>(g), lut.good_is_local[g], units, lut.good_base_price[g]};
    }
    out_count = cnt;
    return true;
}

inline bool rebuild_pm_catalog_snapshot_from_dbs(
    PageValidTlb &tlb,
    const uint8_t *goods_db_ptr,
    const uint8_t *pop_db_ptr,
    const uint8_t *btype_db_ptr,
    PmStaticCatalog &lut
) noexcept {
    if (!goods_db_ptr || !pop_db_ptr || !btype_db_ptr) return false;
    if (__atomic_load_n(&lut.ready, __ATOMIC_ACQUIRE) != 0 && lut.cached_btype_db_ptr == btype_db_ptr) {
        return true;
    }

    clear_pm_catalog(lut);

    /* 1. Decode `CGoodsDataBase`: per-good `is_local (+0x40 bit0)` and `base_price (+0x44)` */
    const void *const *good_items_ptr = nullptr;
    int32_t good_items_cnt = 0;
    if (!snapshot_read_pod(tlb, goods_db_ptr + kOffDbItemsPtr,   &good_items_ptr, false) ||
        !snapshot_read_pod(tlb, goods_db_ptr + kOffDbItemsCount, &good_items_cnt, false) ||
        !good_items_ptr || good_items_cnt <= 0) {
        return false;
    }
    if (static_cast<uint32_t>(good_items_cnt) > kMaxGoodsCatalog) {
        good_items_cnt = static_cast<int32_t>(kMaxGoodsCatalog);
    }
    const uint8_t *good_ptrs[kMaxGoodsCatalog] = {nullptr};
    if (!snapshot_read_bytes(
            tlb, good_items_ptr, good_ptrs,
            static_cast<size_t>(good_items_cnt) * sizeof(void *), alignof(void *), false)) {
        return false;
    }
    lut.goods_count = static_cast<uint32_t>(good_items_cnt);
    for (int32_t i = 0; i < good_items_cnt; ++i) {
        if (!good_ptrs[i]) continue;
        int32_t seq_idx = -1;
        uint8_t flags   = 0u;
        int16_t base_p  = 20;
        if (!snapshot_read_pod(tlb, good_ptrs[i] + kOffEntrySeqIdx, &seq_idx, false)) continue;
        if (seq_idx < 0 || static_cast<uint32_t>(seq_idx) >= kMaxGoodsCatalog) continue;
        if (!snapshot_read_pod(tlb, good_ptrs[i] + kOffGoodFlags,     &flags,  false) ||
            !snapshot_read_pod(tlb, good_ptrs[i] + kOffGoodBasePrice, &base_p, false)) continue;
        lut.good_is_local[seq_idx]   = ((flags & 0x01u) != 0u) ? 1u : 0u;
        lut.good_base_price[seq_idx] = (base_p > 0) ? static_cast<float>(base_p) : 20.0f;
    }

    /* 2. Decode `CPopTypeDataBase`: `building_employment_{}_add` modifier IDs (`[seq * 19 + 9]`) & skill roles */
    uint16_t pop_emp_mod_ids[kPmMaxPops];
    uint8_t  pop_role_kind[kPmMaxPops]; /* 0 = other workforce, 1 = engineers/academics, 2 = machinists */
    std::memset(pop_emp_mod_ids, 0xFF, sizeof(pop_emp_mod_ids));
    std::memset(pop_role_kind,   0,    sizeof(pop_role_kind));

    const void *const *pop_items_ptr = nullptr;
    int32_t pop_items_cnt = 0;
    uint32_t pop_count = 0u;
    if (snapshot_read_pod(tlb, pop_db_ptr + kOffDbItemsPtr,   &pop_items_ptr, false) &&
        snapshot_read_pod(tlb, pop_db_ptr + kOffDbItemsCount, &pop_items_cnt, false) &&
        pop_items_ptr && pop_items_cnt > 0) {
        if (static_cast<uint32_t>(pop_items_cnt) > kPmMaxPops) {
            pop_items_cnt = static_cast<int32_t>(kPmMaxPops);
        }
        const uint8_t *pop_ptrs[kPmMaxPops] = {nullptr};
        if (snapshot_read_bytes(
                tlb, pop_items_ptr, pop_ptrs,
                static_cast<size_t>(pop_items_cnt) * sizeof(void *), alignof(void *), false)) {
            pop_count = static_cast<uint32_t>(pop_items_cnt);
            const uint16_t *pop_mod_arr_ptr = nullptr;
            int32_t pop_mod_arr_len = 0;
            uint16_t raw_pop_mods[kPmMaxPops * 19u] = {0};
            if (snapshot_read_pod(tlb, pop_db_ptr + kOffPopsDbModIdsPtr, &pop_mod_arr_ptr, false) &&
                snapshot_read_pod(tlb, pop_db_ptr + kOffPopsDbModIdsLen, &pop_mod_arr_len, false) &&
                pop_mod_arr_ptr &&
                pop_mod_arr_len >= static_cast<int32_t>(pop_count * 19u) &&
                static_cast<uint32_t>(pop_mod_arr_len) <= (kPmMaxPops * 19u) &&
                snapshot_read_bytes(
                    tlb, pop_mod_arr_ptr, raw_pop_mods,
                    static_cast<size_t>(pop_mod_arr_len) * sizeof(uint16_t), alignof(uint16_t), false)) {
                for (uint32_t i = 0u; i < pop_count; ++i) {
                    if (!pop_ptrs[i]) continue;
                    int32_t p_seq = -1;
                    if (!snapshot_read_pod(tlb, pop_ptrs[i] + kOffEntrySeqIdx, &p_seq, false)) continue;
                    if (p_seq < 0 || static_cast<uint32_t>(p_seq) >= pop_count) continue;
                    pop_emp_mod_ids[p_seq] = raw_pop_mods[static_cast<uint32_t>(p_seq) * 19u + 9u];
                    char key_buf[64] = {0};
                    if (rebuild_pm_read_std_string(tlb, pop_ptrs[i] + kOffEntryKeyStr, key_buf, sizeof(key_buf))) {
                        if (std::strcmp(key_buf, "engineers") == 0 || std::strcmp(key_buf, "academics") == 0) {
                            pop_role_kind[p_seq] = 1u;
                        } else if (std::strcmp(key_buf, "machinists") == 0) {
                            pop_role_kind[p_seq] = 2u;
                        }
                    }
                }
            }
        }
    }

    /* 3. Walk `CBuildingTypeDataBase -> PMG (+0x98/+0xA4) -> PM (+0x40/+0x4C)` */
    const void *const *bt_items_ptr = nullptr;
    int32_t bt_items_cnt = 0;
    if (!snapshot_read_pod(tlb, btype_db_ptr + kOffDbItemsPtr,   &bt_items_ptr, false) ||
        !snapshot_read_pod(tlb, btype_db_ptr + kOffDbItemsCount, &bt_items_cnt, false) ||
        !bt_items_ptr || bt_items_cnt <= 0) {
        return false;
    }
    if (static_cast<uint32_t>(bt_items_cnt) > kMaxBuildingCatalog) {
        bt_items_cnt = static_cast<int32_t>(kMaxBuildingCatalog);
    }

    for (int32_t bi = 0; bi < bt_items_cnt; ++bi) {
        const uint8_t *btype_ptr = nullptr;
        if (!snapshot_read_pod(
                tlb,
                reinterpret_cast<const uint8_t *>(bt_items_ptr) + static_cast<size_t>(bi) * sizeof(void *),
                &btype_ptr, false) || !btype_ptr) {
            continue;
        }

        const void *const *pmg_arr_ptr = nullptr;
        int32_t pmg_cnt = 0;
        if (!snapshot_read_pod(tlb, btype_ptr + kOffBTypePmgsPtr,   &pmg_arr_ptr, false) ||
            !snapshot_read_pod(tlb, btype_ptr + kOffBTypePmgsCount, &pmg_cnt,     false) ||
            !pmg_arr_ptr || pmg_cnt <= 0) {
            continue;
        }
        if (pmg_cnt > 32) pmg_cnt = 32;
        const uint8_t *pmg_ptrs[32] = {nullptr};
        if (!snapshot_read_bytes(
                tlb, pmg_arr_ptr, pmg_ptrs,
                static_cast<size_t>(pmg_cnt) * sizeof(void *), alignof(void *), false)) {
            continue;
        }

        for (int32_t gi = 0; gi < pmg_cnt; ++gi) {
            const uint8_t *pmg_ptr = pmg_ptrs[gi];
            if (!pmg_ptr) continue;
            const uintptr_t pmg_key = reinterpret_cast<uintptr_t>(pmg_ptr);
            uint16_t existing_pmg_id = 0u;
            if (pm_ptr_map_find(lut.pmg_ptr_map, kPmPtrHashSlotsPmgs, pmg_key, existing_pmg_id)) {
                continue;
            }
            if (lut.pmg_count >= kPmMaxCatalogPmgs) break;

            const void *const *pm_arr_ptr = nullptr;
            int32_t pm_cnt = 0;
            if (!snapshot_read_pod(tlb, pmg_ptr + kOffPmgPmsPtr,   &pm_arr_ptr, false) ||
                !snapshot_read_pod(tlb, pmg_ptr + kOffPmgPmsCount, &pm_cnt,     false) ||
                !pm_arr_ptr || pm_cnt <= 0) {
                continue;
            }
            if (static_cast<uint32_t>(pm_cnt) > kPmMaxGroupMembers) continue;
            const uint8_t *pm_ptrs[kPmMaxGroupMembers] = {nullptr};
            if (!snapshot_read_bytes(
                    tlb, pm_arr_ptr, pm_ptrs,
                    static_cast<size_t>(pm_cnt) * sizeof(void *), alignof(void *), false)) {
                continue;
            }

            const uint16_t new_pmg_id = static_cast<uint16_t>(lut.pmg_count++);
            PmgCatalogEntry &pmg_entry = lut.pmgs[new_pmg_id];
            pmg_entry.pm_group_ptr = pmg_key;
            pmg_entry.member_count = 0u;
            (void)pm_ptr_map_insert(lut.pmg_ptr_map, kPmPtrHashSlotsPmgs, pmg_key, new_pmg_id);

            for (int32_t mi = 0; mi < pm_cnt; ++mi) {
                const uint8_t *pm_ptr = pm_ptrs[mi];
                if (!pm_ptr) continue;
                const uintptr_t pm_key = reinterpret_cast<uintptr_t>(pm_ptr);
                uint16_t pm_lut_id = 0u;

                if (!pm_ptr_map_find(lut.pm_ptr_map, kPmPtrHashSlotsPms, pm_key, pm_lut_id)) {
                    if (lut.pm_count >= kPmMaxCatalogPms) continue;
                    pm_lut_id = static_cast<uint16_t>(lut.pm_count);
                    PmCatalogEntry &pe = lut.pms[pm_lut_id];
                    pe = {};
                    pe.pm_ptr = pm_key;
                    if (!snapshot_read_pod(tlb, pm_ptr + kOffEntrySeqIdx,    &pe.pm_seq_idx,    false) ||
                        !snapshot_read_pod(tlb, pm_ptr + kOffPmOverrideKind, &pe.override_kind, false) ||
                        !rebuild_pm_decode_bundle(tlb, pm_ptr + kOffPmInputBundle,  lut, pe.inputs,  pe.input_count) ||
                        !rebuild_pm_decode_bundle(tlb, pm_ptr + kOffPmOutputBundle, lut, pe.outputs, pe.output_count)) {
                        continue;
                    }
                    for (uint8_t k = 0u; k < pe.input_count; ++k) {
                        pe.input_value_per_lvl += pe.inputs[k].amount_per_lvl * pe.inputs[k].base_price;
                    }
                    for (uint8_t k = 0u; k < pe.output_count; ++k) {
                        pe.output_value_per_lvl += pe.outputs[k].amount_per_lvl * pe.outputs[k].base_price;
                    }

                    /* 1-level merged `building_modifiers` Robin-Hood hash node at `(*(pm + 0x5A0))[0] + 0x10` */
                    const void *const *compiled_arr_ptr = nullptr;
                    const uint8_t *mod0_ptr = nullptr;
                    if (!snapshot_read_pod(tlb, pm_ptr + kOffPmCompiledModsPtr, &compiled_arr_ptr, false) ||
                        (compiled_arr_ptr && !snapshot_read_pod(tlb, compiled_arr_ptr, &mod0_ptr, false))) {
                        continue;
                    }
                    if (mod0_ptr) {
                        const uint8_t *node_ptr = mod0_ptr + kOffModNodeInline;
                        const uint8_t *buckets_ptr = nullptr;
                        int32_t node_cnt  = 0;
                        int32_t mask      = 0;
                        uint8_t max_probe = 0u;
                        if (!snapshot_read_pod(tlb, node_ptr + kOffModNodeCount, &node_cnt, false) ||
                            node_cnt < 0 || node_cnt > 256) continue;
                        if (node_cnt > 0) {
                            if (!pop_count ||
                                !snapshot_read_pod(tlb, node_ptr + kOffModNodeBucketsPtr, &buckets_ptr, false) ||
                                !snapshot_read_pod(tlb, node_ptr + kOffModNodeMask,       &mask,        false) ||
                                !snapshot_read_pod(tlb, node_ptr + kOffModNodeMaxProbe,   &max_probe,   false) ||
                                !buckets_ptr || mask < 0 || mask >= 4096) continue;
                            int32_t span = mask + 1 + static_cast<int32_t>(max_probe);
                            if (span > 256) span = 256;
                            int32_t remaining = node_cnt;
                            for (int32_t b_idx = 0; b_idx < span && remaining > 0; ++b_idx) {
                                uint8_t bkt[kModNodeBucketStride] = {0};
                                if (!snapshot_read_bytes(
                                        tlb,
                                        buckets_ptr + static_cast<size_t>(b_idx) * kModNodeBucketStride,
                                        bkt, sizeof(bkt), alignof(uint64_t), false)) {
                                    break;
                                }
                                if (bkt[0x04u] == 0u || bkt[0x04u] == 0xffu) continue;
                                uint16_t mod_id = 0u;
                                int64_t val_fp5 = 0LL;
                                std::memcpy(&mod_id,  bkt + 0x08u, sizeof(uint16_t));
                                std::memcpy(&val_fp5, bkt + 0x10u, sizeof(int64_t));
                                if (val_fp5 == INT64_MIN) break;
                                --remaining;
                                /* Automation can remove jobs. Employment modifiers are signed deltas. */
                                if (val_fp5 == 0LL) continue;
                                for (uint32_t pi = 0u; pi < pop_count; ++pi) {
                                    if (pop_emp_mod_ids[pi] != 0xFFFFu && pop_emp_mod_ids[pi] == mod_id) {
                                        const float headcount = static_cast<float>(val_fp5) / static_cast<float>(kFixedScale);
                                        pe.total_workforce_per_lvl += headcount;
                                        if (pop_role_kind[pi] == 1u) {
                                            pe.eng_acad_per_lvl      += headcount;
                                            pe.total_skilled_per_lvl += headcount;
                                        } else if (pop_role_kind[pi] == 2u) {
                                            pe.machinists_per_lvl    += headcount;
                                            pe.total_skilled_per_lvl += headcount;
                                        }
                                        break;
                                    }
                                }
                            }
                            if (remaining != 0) continue;
                        }
                    }

                    ++lut.pm_count;
                    (void)pm_ptr_map_insert(lut.pm_ptr_map, kPmPtrHashSlotsPms, pm_key, pm_lut_id);
                }

                if (pmg_entry.member_count < kPmMaxGroupMembers) {
                    pmg_entry.member_lut_ids[pmg_entry.member_count++] = pm_lut_id;
                }
            }
            /* Missing members could hide a different current consumption level. */
            if (pmg_entry.member_count != pm_cnt) pmg_entry.member_count = 0u;
        }
    }

    /* 4. Precompute each PMG's baseline ("floor") PM = member with minimum input value per level */
    for (uint32_t gi = 0u; gi < lut.pmg_count; ++gi) {
        PmgCatalogEntry &ge = lut.pmgs[gi];
        float best_val = 3.4e38f;
        ge.baseline_lut_id = (ge.member_count > 0u) ? ge.member_lut_ids[0] : 0u;
        for (uint8_t m = 0u; m < ge.member_count; ++m) {
            const uint16_t mid = ge.member_lut_ids[m];
            const float v = lut.pms[mid].input_value_per_lvl;
            if (v < best_val) {
                best_val = v;
                ge.baseline_lut_id = mid;
            }
        }
    }

    if (lut.pm_count == 0u || lut.pmg_count == 0u) {
        return false;
    }
    lut.cached_btype_db_ptr = btype_db_ptr;
    __atomic_store_n(&lut.ready, 1, __ATOMIC_RELEASE);
    return true;
}

/* Live-binding wrapper reading statically RIP-decoded Jomini DB slots (0 engine function calls!) */
inline bool rebuild_pm_catalog_snapshot(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    PmStaticCatalog &lut
) noexcept {
    if (!rt.bound || !rt.goods_db_slot || !rt.goods_db_created ||
        !rt.pop_db_slot || !rt.pop_db_created ||
        !rt.btype_db_slot || !rt.btype_db_created) {
        return false;
    }
    uint8_t g_ok = 0u, p_ok = 0u, b_ok = 0u;
    if (!snapshot_read_pod(tlb, rt.goods_db_created, &g_ok, false) || g_ok == 0u ||
        !snapshot_read_pod(tlb, rt.pop_db_created,   &p_ok, false) || p_ok == 0u ||
        !snapshot_read_pod(tlb, rt.btype_db_created, &b_ok, false) || b_ok == 0u) {
        return false;
    }
    const uint8_t *goods_db_ptr = nullptr;
    const uint8_t *pop_db_ptr   = nullptr;
    const uint8_t *btype_db_ptr = nullptr;
    if (!snapshot_read_pod(tlb, rt.goods_db_slot, &goods_db_ptr, false) || !goods_db_ptr ||
        !snapshot_read_pod(tlb, rt.pop_db_slot,   &pop_db_ptr,   false) || !pop_db_ptr ||
        !snapshot_read_pod(tlb, rt.btype_db_slot, &btype_db_ptr, false) || !btype_db_ptr) {
        return false;
    }
    return rebuild_pm_catalog_snapshot_from_dbs(tlb, goods_db_ptr, pop_db_ptr, btype_db_ptr, lut);
}

/* Recheck readiness after a concurrent first build. */
inline bool hot_pm_catalog_ready(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    EngineSimCache &sc,
    PmStaticCatalog &lut,
    bool allow_refresh
) noexcept {
    if (__atomic_load_n(&lut.ready, __ATOMIC_ACQUIRE) != 0) return true;
    if (!allow_refresh) return false;
    refresh_acquire(sc);
    const bool ok = __atomic_load_n(&lut.ready, __ATOMIC_ACQUIRE) != 0 ||
                    rebuild_pm_catalog_snapshot(rt, tlb, lut);
    refresh_release(sc);
    return ok;
}

/* ============================================================================
 * Hot-Path Pure Evaluation Kernel (Zero Kernel Syscalls, First-Level Reads Only)
 * ============================================================================ */

inline float pm_find_good_amount(const PmGoodAmount *list, uint8_t count, uint16_t good_idx) noexcept {
    if (!list) return 0.0f;
    for (uint8_t i = 0u; i < count; ++i) {
        if (list[i].good_idx == good_idx) return list[i].amount_per_lvl;
    }
    return 0.0f;
}

inline bool pm_query_orders(const PmSnapshotAdapter &adapter, uint32_t market_id, uint32_t state_id,
                            const PmGoodAmount &good, PmGoodView &view) noexcept {
    return adapter.query_good(adapter.user_ctx, market_id, state_id, good.good_idx,
                              static_cast<uint8_t>(good.is_local), view) &&
           view.valid && view.has_exact_orders &&
           std::isfinite(view.buy_orders) && view.buy_orders >= 0.0f &&
           std::isfinite(view.sell_orders) && view.sell_orders >= 0.0f &&
           view.price_rel >= -0.75f && view.price_rel <= 0.75f;
}

inline bool pm_write_score(const PmSnapshotAdapter &adapter, uint32_t country_id, void *dst, int64_t score) noexcept {
    if (adapter.can_commit && !adapter.can_commit(adapter.commit_ctx, country_id)) return false;
    if (adapter.mp_role_flag && __atomic_load_n(adapter.mp_role_flag, __ATOMIC_ACQUIRE) != 0u) return false;
    return hot_out_param_write_pod<int64_t>(dst, 0u, score);
}

/*
 * Sign-aware monotonic scaling:
 * - Positive score & `mult < 1`: shrinks toward zero (`base * mult`);
 * - Negative score & `mult < 1`: divides by `max(mult, 0.08)` so loss-making PMs become MORE negative;
 * - Clamps to `[kPmScoreClampMinFp5, kPmScoreClampMaxFp5]` well clear of `INT64_MIN`.
 */
inline int64_t apply_pm_monotonic_adjustment(
    int64_t raw_score_fp5,
    int64_t additive_penalty_fp5,
    float mult
) noexcept {
    /* Clamping a pre-existing outlier can reverse the direction of a penalty or boost. */
    if (raw_score_fp5 < kPmScoreClampMinFp5 || raw_score_fp5 > kPmScoreClampMaxFp5) return raw_score_fp5;
    const double base = static_cast<double>(raw_score_fp5) - static_cast<double>(additive_penalty_fp5);
    double scaled = base;
    if (mult < 0.02f) mult = 0.02f;
    if (mult > 2.00f) mult = 2.00f;

    if (mult < 1.0f) {
        if (base >= 0.0) {
            scaled = base * static_cast<double>(mult);
        } else {
            const double denom = (mult > 0.08f) ? static_cast<double>(mult) : 0.08;
            scaled = base / denom;
        }
    } else if (mult > 1.0f) {
        scaled = (base >= 0.0)
               ? (base * static_cast<double>(mult))
               : (base / static_cast<double>(mult));
    }

    if (scaled <= static_cast<double>(kPmScoreClampMinFp5)) return kPmScoreClampMinFp5;
    if (scaled >= static_cast<double>(kPmScoreClampMaxFp5)) return kPmScoreClampMaxFp5;
    return static_cast<int64_t>(scaled);
}

enum PmEvalDecisionKind : uint8_t {
    kPmDecUnchanged          = 0u,
    kPmDecActiveStarvedDamp  = 1u,
    kPmDecSupplyShortageDamp = 2u,
    kPmDecQualShortageDamp   = 3u,
    kPmDecLaborSavingDamp    = 4u,
    kPmDecAutomationBoost    = 5u,
    kPmDecOutputReliefBoost  = 6u
};

/*
 * Pure POD decision engine shared by live `hook_safe` callback and offline C/C++ unit tests.
 * Zero memory dereferences outside POD structs & `hot_arg_read_*` / `hot_out_param_write_pod`.
 */
inline PmEvalDecisionKind eval_pm_score_with_adapter(
    V3MF_HookCall *call,
    const PmStaticCatalog &lut,
    const PmSnapshotAdapter &adapter,
    const PmPolicyParams &params,
    bool exempt_human,
    bool write_out_score,
    PmTelemetryCounters *counters = nullptr
) noexcept {
    if (!call || !params.enable_pm_eval) return kPmDecUnchanged;
    if (call->args[7] != 0ULL) {
        /* Human UI hover tooltip breakdown: 100% untouched zero-side-effect pass-through */
        if (counters) InterlockedIncrement64(&counters->tooltip_bypasses);
        return kPmDecUnchanged;
    }
    if (__atomic_load_n(&lut.ready, __ATOMIC_ACQUIRE) == 0 ||
        !adapter.query_country || !adapter.query_state || !adapter.query_good) {
        return kPmDecUnchanged;
    }

    void       *out_score_ptr = reinterpret_cast<void *>(call->args[0]);
    const void *country_ptr   = reinterpret_cast<const void *>(call->args[1]);
    const void *building_ptr  = reinterpret_cast<const void *>(call->args[2]);
    const uintptr_t pm_key    = static_cast<uintptr_t>(call->args[3]);
    const uintptr_t pmg_key   = static_cast<uintptr_t>(call->args[4]);
    const uint8_t is_cand     = static_cast<uint8_t>(call->args[6] & 0xFFULL);

    /* Stage 1: O(1) `.bss` pointer-identity whitelist check (0 dereferences of `pm` or `pmg`!) */
    uint16_t eval_pm_id = 0u;
    uint16_t pmg_id     = 0u;
    if (!pm_ptr_map_find(lut.pm_ptr_map,  kPmPtrHashSlotsPms,  pm_key,  eval_pm_id)) return kPmDecUnchanged;
    if (!pm_ptr_map_find(lut.pmg_ptr_map, kPmPtrHashSlotsPmgs, pmg_key, pmg_id))     return kPmDecUnchanged;
    if (is_cand > 1u || pmg_id >= lut.pmg_count || eval_pm_id >= lut.pm_count) return kPmDecUnchanged;
    const PmgCatalogEntry &ge = lut.pmgs[pmg_id];
    if (ge.member_count < 2u || ge.member_count > kPmMaxGroupMembers ||
        ge.baseline_lut_id >= lut.pm_count || eval_pm_id == ge.baseline_lut_id) {
        return kPmDecUnchanged;
    }
    bool found = false, has_floor = false;
    for (uint8_t m = 0u; m < ge.member_count; ++m) {
        const uint16_t id = ge.member_lut_ids[m];
        if (id >= lut.pm_count) return kPmDecUnchanged;
        if (id == eval_pm_id) found = true;
        if (id == ge.baseline_lut_id) has_floor = true;
    }
    if (!found || !has_floor) return kPmDecUnchanged;

    /* Stage 2: First-level fixed-offset reads of engine-passed `out_score`, `country`, and `building` */
    int64_t raw_score = 0LL;
    if (!hot_arg_read_pod(out_score_ptr, 0u, &raw_score)) return kPmDecUnchanged;
    if (raw_score <= kPmInvalidCutoffFp5) {
        /* Engine `INT64_MIN` invalid/locked PM sentinel: strictly preserve untouched! */
        return kPmDecUnchanged;
    }

    uint32_t country_id = kInvalidHandle;
    if (!hot_arg_read_pod(country_ptr, kOffArgCountryId, &country_id) || country_id == kInvalidHandle) {
        return kPmDecUnchanged;
    }

    uint32_t bldg_head[2] = {kInvalidHandle, 0u}; /* `+0xE4` state_id, `+0xE8` int32_t building_level */
    if (!hot_arg_read_bytes(building_ptr, kOffArgBldgStateId, bldg_head, sizeof(bldg_head), alignof(uint32_t))) {
        return kPmDecUnchanged;
    }
    const uint32_t state_id = bldg_head[0];
    int32_t bldg_level = 0;
    std::memcpy(&bldg_level, &bldg_head[1], sizeof(int32_t));
    if (state_id == kInvalidHandle || bldg_level <= 0) {
        return kPmDecUnchanged;
    }
    const float lvl_f = static_cast<float>(bldg_level);

    /* Stage 3: Pure `.bss` snapshot queries (zero syscalls) */
    PmCountryView c_view{};
    if (!adapter.query_country(adapter.user_ctx, country_id, c_view) || !c_view.valid) {
        return kPmDecUnchanged;
    }
    if (exempt_human && c_view.is_human != 0u) {
        return kPmDecUnchanged;
    }

    if (counters) InterlockedIncrement64(&counters->eval_calls);

    const PmCatalogEntry  &cand_pe = lut.pms[eval_pm_id];
    const PmCatalogEntry  &base_pe = lut.pms[ge.baseline_lut_id];

    /* ---- Branch A: Currently Active PM (`is_cand == 0`) self-rescue damping under input starvation ---- */
    if (is_cand == 0u) {
        bool starved = false;
        for (uint8_t k = 0u; k < cand_pe.input_count; ++k) {
            const float base_amt = pm_find_good_amount(base_pe.inputs, base_pe.input_count, cand_pe.inputs[k].good_idx);
            if (cand_pe.inputs[k].amount_per_lvl - base_amt <= 0.01f) {
                continue; /* Only damp if switching down to the floor PM would actually shed this input */
            }
            PmGoodView gv{};
            if (!pm_query_orders(adapter, c_view.market_id, state_id, cand_pe.inputs[k], gv))
                return kPmDecUnchanged;
            if (gv.sell_orders <= 0.05f || gv.price_rel >= params.active_starved_price_rel) starved = true;
        }
        if (!starved) return kPmDecUnchanged;

        const int64_t new_score = apply_pm_monotonic_adjustment(
            raw_score, 150LL * kFixedScale, params.active_starved_damping
        );
        if (new_score == raw_score) return kPmDecUnchanged;
        if (write_out_score) {
            if (!pm_write_score(adapter, country_id, out_score_ptr, new_score)) return kPmDecUnchanged;
            if (counters) InterlockedIncrement64(&counters->active_starved_damps);
        } else if (counters) {
            InterlockedIncrement64(&counters->shadow_evals);
        }
        return kPmDecActiveStarvedDamp;
    }

    /* ---- Branch B: Candidate PM (`is_cand != 0`) ---- */
    PmStateView s_view{};
    if (!adapter.query_state(adapter.user_ctx, state_id, s_view) || !s_view.valid) {
        return kPmDecUnchanged;
    }

    float   mult                 = 1.0f;
    int64_t penalty_fp5          = 0LL;
    bool    has_increased_input  = false;
    float   max_added_rel        = -0.75f;
    PmEvalDecisionKind reason    = kPmDecUnchanged;

    /* Gate A: Upstream supply & post-switch market shock (`delta_per_lvl * building_level`) */
    for (uint8_t k = 0u; k < cand_pe.input_count; ++k) {
        const uint16_t g_idx = cand_pe.inputs[k].good_idx;
        /* The buy book includes existing consumption. The hook does not identify
         * the current method when scoring a candidate. Only use the floor amount
         * if every possible predecessor consumes exactly that amount. */
        const float base_amt = pm_find_good_amount(base_pe.inputs, base_pe.input_count, g_idx);
        for (uint8_t m = 0u; m < ge.member_count; ++m) {
            const uint16_t id = ge.member_lut_ids[m];
            if (id == eval_pm_id || id == ge.baseline_lut_id) continue;
            const auto &other = lut.pms[id];
            if (pm_find_good_amount(other.inputs, other.input_count, g_idx) != base_amt)
                return kPmDecUnchanged;
        }

        PmGoodView gv{};
        if (!pm_query_orders(adapter, c_view.market_id, state_id, cand_pe.inputs[k], gv))
            return kPmDecUnchanged;
        const float delta_per_lvl = cand_pe.inputs[k].amount_per_lvl - base_amt;
        if (delta_per_lvl <= 0.01f) {
            if (gv.sell_orders <= 0.05f) max_added_rel = 0.75f;
            else if (gv.price_rel > max_added_rel) max_added_rel = gv.price_rel;
            continue;
        }
        has_increased_input = true;
        if (gv.sell_orders <= 0.05f) {
            mult        *= params.zero_supply_mult;
            penalty_fp5 += 800LL * kFixedScale;
            max_added_rel = 0.75f;
            reason        = kPmDecSupplyShortageDamp;
            continue;
        }

        float eff_rel = gv.price_rel;
        const float post_ratio = (gv.buy_orders + delta_per_lvl * lvl_f) / gv.sell_orders;
        const float proj_rel   = v3ai_clampf((post_ratio - 1.0f) * 0.75f, -0.75f, 0.75f);
        if (proj_rel > eff_rel) eff_rel = proj_rel;

        if (cand_pe.inputs[k].is_local == 0u && s_view.market_access < 0.85f && eff_rel > 0.0f) {
            eff_rel = v3ai_clampf(eff_rel + (0.85f - s_view.market_access) * 0.50f, -0.75f, 0.75f);
        }
        if (eff_rel > max_added_rel) max_added_rel = eff_rel;

        if (eff_rel >= params.severe_shortage_thresh) {
            mult        *= params.severe_shortage_mult;
            penalty_fp5 += 450LL * kFixedScale;
            reason       = kPmDecSupplyShortageDamp;
        } else if (eff_rel >= params.tight_input_thresh) {
            const float span = params.severe_shortage_thresh - params.tight_input_thresh;
            const float t    = (span > 0.01f) ? ((eff_rel - params.tight_input_thresh) / span) : 1.0f;
            mult        *= params.tight_input_base_mult * (1.0f - t) + params.severe_shortage_mult * t;
            penalty_fp5 += static_cast<int64_t>(
                (eff_rel - params.tight_input_thresh) * 600.0f * static_cast<float>(kFixedScale)
            );
            reason       = kPmDecSupplyShortageDamp;
        }
    }

    /* Gate B: Skilled qualifications (`engineers` / `academics` / `machinists`) + literacy/institution guard */
    const float d_eng = (cand_pe.eng_acad_per_lvl - base_pe.eng_acad_per_lvl) * lvl_f;
    const float d_sk  = (cand_pe.total_skilled_per_lvl - base_pe.total_skilled_per_lvl) * lvl_f;
    if (d_eng > 1.0f) {
        if (s_view.has_exact_quals != 0u) {
            const float cov = s_view.avail_eng_acad / d_eng;
            if (cov < params.min_eng_cov_ratio) {
                mult        *= 0.10f;
                penalty_fp5 += 400LL * kFixedScale;
                if (reason == kPmDecUnchanged) reason = kPmDecQualShortageDamp;
            } else if (c_view.literacy < params.low_literacy_thresh &&
                       (c_view.is_premodern_law != 0u || cov < 1.50f)) {
                mult        *= 0.40f;
                penalty_fp5 += 180LL * kFixedScale;
                if (reason == kPmDecUnchanged) reason = kPmDecQualShortageDamp;
            }
        } else if (s_view.zero_engineers != 0u) {
            mult        *= 0.10f;
            penalty_fp5 += 400LL * kFixedScale;
            if (reason == kPmDecUnchanged) reason = kPmDecQualShortageDamp;
        } else if (c_view.literacy < params.low_literacy_thresh && c_view.is_premodern_law != 0u) {
            mult        *= 0.40f;
            penalty_fp5 += 180LL * kFixedScale;
            if (reason == kPmDecUnchanged) reason = kPmDecQualShortageDamp;
        }
    }

    if (d_sk > 1.0f) {
        if (s_view.has_exact_quals != 0u) {
            const float cov = s_view.avail_all_skilled / d_sk;
            if (cov < params.min_skilled_cov_ratio) {
                const float damp = v3ai_clampf(0.18f + 0.65f * cov, 0.18f, 0.78f);
                mult        *= damp;
                if (cov < 1.0f)
                    penalty_fp5 += static_cast<int64_t>((1.0f - cov) * 250.0f * static_cast<float>(kFixedScale));
                if (reason == kPmDecUnchanged) reason = kPmDecQualShortageDamp;
            }
        } else if ((cand_pe.machinists_per_lvl - base_pe.machinists_per_lvl) * lvl_f > 1.0f &&
                   s_view.zero_machinists != 0u) {
            mult        *= 0.25f;
            penalty_fp5 += 220LL * kFixedScale;
            if (reason == kPmDecUnchanged) reason = kPmDecQualShortageDamp;
        }
    }

    /* Gate C: Factor endowment alignment for pure labor-saving automation PMs (0 output gain, cuts >=400 jobs) */
    const float output_val_gain = cand_pe.output_value_per_lvl - base_pe.output_value_per_lvl;
    const bool is_labor_saving  = (cand_pe.override_kind == 0u) &&
                                  has_increased_input &&
                                  (output_val_gain <= 1.0f) &&
                                  ((cand_pe.total_workforce_per_lvl - base_pe.total_workforce_per_lvl) <= -400.0f);
    if (is_labor_saving) {
        if (s_view.free_labor_ratio > params.abundant_labor_ratio && max_added_rel > 0.10f) {
            mult        *= params.labor_saving_surplus_damping;
            penalty_fp5 += 150LL * kFixedScale;
            if (reason == kPmDecUnchanged) reason = kPmDecLaborSavingDamp;
        } else if (s_view.free_labor_ratio < params.scarce_labor_ratio &&
                   max_added_rel < 0.15f &&
                   mult >= 0.95f &&
                   penalty_fp5 == 0LL) {
            mult  *= params.labor_saving_scarce_boost;
            reason = kPmDecAutomationBoost;
        }
    }

    /* Gate D: Safe output bottleneck relief boost (only when all inputs & skilled labor are healthy!) */
    if (!is_labor_saving &&
        mult >= 0.98f &&
        penalty_fp5 == 0LL &&
        params.scarce_output_relief_boost > 1.0f) {
        float best_scarce_out_rel = 0.0f;
        for (uint8_t k = 0u; k < cand_pe.output_count; ++k) {
            const uint16_t g_idx = cand_pe.outputs[k].good_idx;
            const float d_out = cand_pe.outputs[k].amount_per_lvl -
                                pm_find_good_amount(base_pe.outputs, base_pe.output_count, g_idx);
            if (d_out <= 0.5f) continue;
            PmGoodView gv{};
            if (!pm_query_orders(adapter, c_view.market_id, state_id, cand_pe.outputs[k], gv))
                return kPmDecUnchanged;
            if (gv.price_rel >= params.scarce_output_relief_thresh && gv.price_rel > best_scarce_out_rel) {
                best_scarce_out_rel = gv.price_rel;
            }
        }
        if (best_scarce_out_rel >= params.scarce_output_relief_thresh && max_added_rel < 0.15f) {
            const float span = 0.75f - params.scarce_output_relief_thresh;
            const float t = (span > 0.01f)
                          ? v3ai_clampf((best_scarce_out_rel - params.scarce_output_relief_thresh) / span, 0.0f, 1.0f)
                          : 1.0f;
            mult  *= (1.02f + (params.scarce_output_relief_boost - 1.02f) * t);
            reason = kPmDecOutputReliefBoost;
        }
    }

    if (penalty_fp5 == 0LL && std::fabs(mult - 1.0f) <= 1.0e-4f) {
        return kPmDecUnchanged;
    }

    const int64_t new_score = apply_pm_monotonic_adjustment(raw_score, penalty_fp5, mult);
    if (new_score == raw_score) return kPmDecUnchanged;

    if (write_out_score) {
        if (!pm_write_score(adapter, country_id, out_score_ptr, new_score)) return kPmDecUnchanged;
        if (counters) {
            switch (reason) {
                case kPmDecSupplyShortageDamp:
                    InterlockedIncrement64(&counters->cand_supply_damps);
                    break;
                case kPmDecQualShortageDamp:
                    InterlockedIncrement64(&counters->cand_qual_damps);
                    break;
                case kPmDecLaborSavingDamp:
                    InterlockedIncrement64(&counters->cand_labor_saving_damps);
                    break;
                case kPmDecAutomationBoost:
                    InterlockedIncrement64(&counters->cand_automation_boosts);
                    break;
                case kPmDecOutputReliefBoost:
                    InterlockedIncrement64(&counters->cand_output_relief_boosts);
                    break;
                default:
                    break;
            }
        }
    } else if (counters) {
        InterlockedIncrement64(&counters->shadow_evals);
    }
    return reason;
}

/* ============================================================================
 * Zero-Syscall Live `EngineSimCache` Adapter for `v3_hist_smart_ai.cpp`
 * - Uses SeqLock snapshots (`CountryCacheSlot`, `StateCacheSlot`, `MarketCacheSlot`).
 * - Allows at most ONE thread process-wide to refresh stale entries via `allow_refresh`.
 * ============================================================================ */

struct LivePmSimBridgeCtx {
    const ResolvedEngineBindings *rt;
    PageValidTlb                 *tlb;
    EngineDbCatalog              *db_cat;
    EngineSimCache               *sim_cache;
    uint32_t                      epoch;
    bool                          allow_refresh;
};

inline bool live_pm_query_country(const void *raw_ctx, uint32_t country_id, PmCountryView &out) noexcept {
    const auto *ctx = static_cast<const LivePmSimBridgeCtx *>(raw_ctx);
    if (!ctx || !ctx->rt || !ctx->tlb || !ctx->db_cat || !ctx->sim_cache) return false;
    CountryCachePayload cc{};
    if (!get_country_snapshot(*ctx->rt, *ctx->tlb, *ctx->db_cat, *ctx->sim_cache,
                              ctx->epoch, country_id, ctx->allow_refresh, cc)) {
        return false;
    }
    out.valid            = cc.is_valid;
    out.is_human         = cc.is_human;
    out.is_premodern_law = (cc.econ_law_code == V3AI_ECON_TRADITIONALISM ||
                            cc.land_law_code == V3AI_LAND_SERFDOM) ? 1u : 0u;
    out.in_default       = cc.in_default;
    out.market_id        = cc.market_id;
    out.literacy         = cc.literacy_rate;
    return out.valid != 0u;
}

inline bool live_pm_query_state(const void *raw_ctx, uint32_t state_id, PmStateView &out) noexcept {
    const auto *ctx = static_cast<const LivePmSimBridgeCtx *>(raw_ctx);
    if (!ctx || !ctx->rt || !ctx->tlb || !ctx->db_cat || !ctx->sim_cache) return false;
    StateCachePayload stc{};
    if (!get_state_snapshot(*ctx->rt, *ctx->tlb, *ctx->db_cat, *ctx->sim_cache,
                            ctx->epoch, state_id, ctx->allow_refresh, stc)) {
        return false;
    }
    out.valid             = stc.is_valid;
    out.has_exact_quals   = stc.has_exact_quals;
    out.zero_engineers    = stc.zero_engineers;
    out.zero_machinists   = stc.zero_machinists;
    out.market_access     = stc.market_access;
    out.free_labor_ratio  = stc.available_labor_norm;
    out.avail_eng_acad    = stc.avail_eng_acad;
    out.avail_all_skilled = stc.avail_all_skilled;
    return out.valid != 0u;
}

inline bool live_pm_query_good(
    const void *raw_ctx,
    uint32_t market_id,
    uint32_t state_id,
    uint16_t good_idx,
    uint8_t is_local,
    PmGoodView &out
) noexcept {
    const auto *ctx = static_cast<const LivePmSimBridgeCtx *>(raw_ctx);
    if (!ctx || !ctx->rt || !ctx->tlb || !ctx->db_cat || !ctx->sim_cache) return false;
    if (good_idx >= kMaxGoodsCatalog || good_idx >= ctx->db_cat->n_indexed_goods) return false;

    std::memset(&out, 0, sizeof(out));
    if (is_local != 0u) {
        StateCachePayload stc{};
        if (!get_state_snapshot(*ctx->rt, *ctx->tlb, *ctx->db_cat, *ctx->sim_cache,
                                ctx->epoch, state_id, ctx->allow_refresh, stc) || stc.is_valid == 0u) {
            return false;
        }
        if (!stc.has_local_orders) return false;
        if (static_cast<int16_t>(good_idx) == ctx->db_cat->core_good_idx[V3AI_GOOD_TRANSPORTATION]) {
            out.has_exact_orders = stc.has_local_orders;
            out.buy_orders       = stc.local_transp_buy;
            out.sell_orders      = stc.local_transp_sell;
            out.price_rel        = stc.local_transp_price_rel;
        } else if (static_cast<int16_t>(good_idx) == ctx->db_cat->idx_electricity) {
            out.has_exact_orders = stc.has_local_orders;
            out.buy_orders       = stc.local_elec_buy;
            out.sell_orders      = stc.local_elec_sell;
            out.price_rel        = stc.local_elec_price_rel;
        } else {
            return false;
        }
        out.valid = 1u;
        return true;
    }

    MarketCachePayload mc{};
    if (!get_market_snapshot(*ctx->rt, *ctx->tlb, *ctx->db_cat, *ctx->sim_cache,
                             ctx->epoch, market_id, ctx->allow_refresh, mc) || mc.is_valid == 0u) {
        return false;
    }
    if (!mc.has_exact_orders) return false;
    out.valid            = 1u;
    out.has_exact_orders = mc.has_exact_orders;
    out.buy_orders       = mc.good_buy_units[good_idx];
    out.sell_orders      = mc.good_sell_units[good_idx];
    out.price_rel        = static_cast<float>(mc.good_price_q100[good_idx]) * 0.01f;
    return true;
}

/*
 * Drop-in live `post` handler for `[Hook 8] ai.pm.eval_pm_score`:
 * - Checks UI tooltip bypass before touching the catalog or simulation epoch.
 */
template <class CanCommit = bool (*)(uint32_t)>
inline PmEvalDecisionKind eval_pm_score_live_post(
    V3MF_HookCall *call,
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    EngineDbCatalog &db_cat,
    EngineSimCache &sim_cache,
    PmStaticCatalog &pm_lut,
    const PmPolicyParams &params,
    bool exempt_human,
    bool allow_refresh,
    bool write_out_score,
    PmTelemetryCounters *counters = nullptr,
    CanCommit can_commit = [](uint32_t) { return true; }
) noexcept {
    if (!call || !params.enable_pm_eval) return kPmDecUnchanged;
    if (call->args[7] != 0ULL) {
        if (counters) InterlockedIncrement64(&counters->tooltip_bypasses);
        return kPmDecUnchanged;
    }
    if (!rt.bound || !rt.mp_role_flag_ptr ||
        __atomic_load_n(rt.mp_role_flag_ptr, __ATOMIC_ACQUIRE) != 0u) return kPmDecUnchanged;
    const uint32_t epoch = simulation_epoch(tlb, rt.global_app_slot);
    if (epoch == 0u) return kPmDecUnchanged;
    if (!hot_db_catalog_ready(rt, tlb, db_cat, sim_cache, allow_refresh)) return kPmDecUnchanged;
    if (!hot_pm_catalog_ready(rt, tlb, sim_cache, pm_lut, allow_refresh)) return kPmDecUnchanged;

    LivePmSimBridgeCtx bridge_ctx{
        &rt, &tlb, &db_cat, &sim_cache, epoch, allow_refresh
    };
    PmSnapshotAdapter adapter{
        &bridge_ctx,
        &live_pm_query_country,
        &live_pm_query_state,
        &live_pm_query_good,
        rt.mp_role_flag_ptr,
        &can_commit,
        [](const void *ctx, uint32_t cid) { return (*static_cast<const CanCommit *>(ctx))(cid); }
    };
    return eval_pm_score_with_adapter(
        call, pm_lut, adapter, params, exempt_human, write_out_score, counters
    );
}

} // namespace v3ai

#endif /* V3AI_PM_BRIDGE_HPP */
