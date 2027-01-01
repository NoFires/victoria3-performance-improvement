/*
 * Victoria 3 Historical & Smart AI (v3_hist_smart_ai)
 * Zero-Collision 1.15.3 Anchor Table (22 Anchors / 8 Hooks), Dual-Gate GovQ, Exact Orders & SeqLock (Iter 5 v0.5.0)
 *
 * SPDX-License-Identifier: MIT
 *
 * Architectural Guarantees (Resolving #28 / #29 / #43 / #60 / #64 / #70 / #77 / #85 / #87 / #88 / #96 / #97):
 * 1. Zero Raw RVAs & Zero V3Performance v0.5.5 Overlap: all 22 anchors (8 active `hook_safe` targets +
 *    2 staged probes + 12 read-only extractors) resolve dynamically via `v3mf_anchor.h` with 0 overlap
 *    against all 584 V3Performance v0.5.5 hooks, PrologueGuards, and `.pdata` function bodies.
 * 2. Dual-Gate Positive-Surplus `GovQ` Unblocker (#87) + Phase 3 Exact Order/Qualification Feed (#97):
 *    - `ro.gov_queue_prod_action` resolves exact `[gov_queue_fn_lo, gov_queue_fn_hi)` from PE `.pdata`;
 *    - `MarketCachePayload` & `StateCachePayload` persist exact decoded market buy/sell unit volumes and
 *      state skilled qualification headcounts (`engineers`, `academics`, `machinists`) with ZERO extra
 *      kernel syscalls, feeding Hook 8 (`ai.pm.eval_pm_score`) post-switch market shock prevention.
 * 3. Zero Engine Function Calls at Runtime & >97% Syscall Reduction (#64 / #77): static RIP `.data` decode,
 *    `0x24E2` `CCountry` & `0x1DD0` `CState` bulk reads, per-epoch pool cache, and negative cache slots.
 */
#ifndef V3AI_ENGINE_BRIDGE_HPP
#define V3AI_ENGINE_BRIDGE_HPP

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "v3mf.h"
#include "v3mf_anchor.h"
#include "v3mf_safe.h"
#include "v3ai_seh_read.hpp"
#include "v3ai_types.h"

namespace v3ai {

constexpr int64_t  kFixedScale          = 100000LL;
constexpr uint32_t kMaxGoodsCatalog     = 128u;
constexpr uint32_t kMaxBuildingCatalog  = 1024u;
constexpr uint32_t kMaxLawCatalog       = 512u;
constexpr uint32_t kMaxIgTypeCatalog    = 64u;
constexpr uint32_t kBTypePtrLutSlots    = 2048u;
constexpr uint32_t kBTypePtrLutMask     = kBTypePtrLutSlots - 1u;
constexpr uint32_t kLawTypePtrLutSlots  = 1024u;
constexpr uint32_t kLawTypePtrLutMask   = kLawTypePtrLutSlots - 1u;

constexpr uint32_t kCountryCacheSlots   = 2048u;
constexpr uint32_t kCountryCacheMask    = kCountryCacheSlots - 1u;
constexpr uint32_t kMarketCacheSlots    = 1024u;
constexpr uint32_t kMarketCacheMask     = kMarketCacheSlots - 1u;
constexpr uint32_t kStateCacheSlots     = 4096u;
constexpr uint32_t kStateCacheMask      = kStateCacheSlots - 1u;
constexpr uint32_t kCountryPtrLutSlots  = 4096u;
constexpr uint32_t kCountryPtrLutMask   = kCountryPtrLutSlots - 1u;
constexpr uint32_t kInstRefreshEpochs   = 4u; /* Laws & ruling IGs refresh every 4 snapshot epochs (~6 s) */

constexpr uint32_t kInvalidHandle       = 0xFFFFFFFFu;
constexpr uint32_t kHandleIndexMask     = (1u << 24u) - 1u; /* 24-bit pool slot mask without RVA-range hex */
constexpr uint32_t kHandleGenMask       = ~kHandleIndexMask; /* High 8-bit generation tag mask */
constexpr int32_t  kDefaultBaseHour     = 43800000;          /* Default epoch offset in `CCountry::IsInDefault` */

enum AnchorIdx : size_t {
    /* Active Zero-Collision Hook Targets (Iter 5: 8 hooks, 0 RNG consumption, 0 V3Performance v0.5.5 overlap) */
    kAncHookEvalBuildingCand       = 0,  /* SPotentialBuildingConstruction::Evaluate (post) */
    kAncHookPauseConstruction      = 1,  /* CAIAction Pause/Resume Construction (pre) */
    kAncHookChangeTaxLevel         = 2,  /* CAIAction Change Tax Level (pre) */
    kAncHookIsBudgetHealthy        = 3,  /* CCountryBudget::IsBudgetHealthy (post) */
    kAncHookCanQueueProdBuilding   = 4,  /* CCountry::CanQueueProductionBuilding (post) */
    kAncHookEvalConstructionSector = 5,  /* CAIStrategy::EvaluateConstructionSectorSpending (post) */
    kAncHookPredGoldReservesFrac   = 6,  /* CCountryBudget::GetPredictedGoldReservesFraction (post, #87 Gate 5) */
    kAncHookEvalPmScore            = 7,  /* CAIStrategy::EvaluateProductionMethodScore (post, #94/#97 Phase 3 PM) */

    /* Staged Verified Zero-Collision Probes (resolved offline, not hooked in Iter 5) */
    kAncProbeCheckChangePms        = 8,
    kAncProbeCanQueueGovBuilding   = 9,

    /* Read-Only Engine Instruction & `.pdata` Bounds Extractors (NEVER hooked!) */
    kAncRoMpFlagReader             = 10,
    kAncRoIsPlayerTrigger          = 11,
    kAncRoResolveCountry           = 12,
    kAncRoResolveState             = 13,
    kAncRoResolveMarket            = 14,
    kAncRoResolveLaw               = 15,
    kAncRoGetGoodsDb               = 16,
    kAncRoGetBuildingTypeDb        = 17,
    kAncRoGetLawTypeDb             = 18,
    kAncRoGetPopTypeDb             = 19,
    kAncRoIsCountryInDefault       = 20,
    kAncRoGovQueueProdAction       = 21, /* CAIAction_GovQueueProductionBuilding `.pdata` bounds (#87) */

    kAncTotalCount                 = 22
};

struct ResolvedEngineBindings {
    bool                 bound;
    uint32_t             decoded_data_slots_mask; /* Bitmask [0..7]: 4 pool `.data` slots + 4 DB control blocks */
    const uint8_t       *mp_role_flag_ptr;
    uintptr_t            mp_role_flag_rva;
    const void *const   *global_app_slot;
    uintptr_t            global_app_slot_rva;

    void                *hook_target_eval_building_cand;
    uintptr_t            hook_eval_building_cand_rva;
    void                *hook_target_pause_construction;
    uintptr_t            hook_pause_construction_rva;
    void                *hook_target_change_tax_level;
    uintptr_t            hook_change_tax_level_rva;
    void                *hook_target_is_budget_healthy;
    uintptr_t            hook_is_budget_healthy_rva;
    void                *hook_target_can_queue_prod_building;
    uintptr_t            hook_can_queue_prod_building_rva;
    void                *hook_target_eval_construction_sector;
    uintptr_t            hook_eval_construction_sector_rva;
    void                *hook_target_pred_gold_reserves_frac;
    uintptr_t            hook_pred_gold_reserves_frac_rva;
    void                *hook_target_eval_pm_score;
    uintptr_t            hook_eval_pm_score_rva;

    /* Dynamically resolved `.pdata` `[lo, hi)` bounds of `CAIAction_GovQueueProductionBuilding` (0 raw RVAs!) */
    uintptr_t            gov_queue_fn_lo;
    uintptr_t            gov_queue_fn_hi;
    size_t               gov_queue_fn_len;

    /* Pure read-only `.data` pool slots decoded from `ro.resolve_* + 0x04` (`48 8B 05 <disp32>`) */
    const void *const   *country_pool_slot;
    const void *const   *state_pool_slot;
    const void *const   *market_pool_slot;
    const void *const   *law_pool_slot;

    /* Pure read-only `.data` singleton slots decoded from `ro.get_*_db + 0x84` (`4C 8D 25 <disp32>`) */
    const void *const   *goods_db_slot;
    const uint8_t       *goods_db_created;
    const void *const   *btype_db_slot;
    const uint8_t       *btype_db_created;
    const void *const   *law_db_slot;
    const uint8_t       *law_db_created;
    const void *const   *pop_db_slot;
    const uint8_t       *pop_db_created;
};

/* MSVC x64 SRET result buffer for `CAIStrategy::EvaluateConstructionSectorSpending` (`0x1673b60`) */
struct SpendingEvalResultSret {
    const void *vtable;        /* +0x00 */
    int64_t     score_100k;    /* +0x08: CFixedPoint (x100000) */
    int64_t     reserved_10;   /* +0x10 */
    int32_t     priority_tier; /* +0x18: 0=EXCESSIVE, 1=NICE, 2=WANTS, 3=SHOULD, 4=MUST, 5=DISABLED */
    int32_t     pad_1c;
};

struct BudgetSnapshot {
    int64_t  reg_income_100k;     /* 15 channels excluding +0xb60 investment_pool_transfer */
    int64_t  inv_transfer_100k;   /* +0xb60: weekly_income[7] private construction reimbursement */
    int64_t  tot_income_100k;     /* Full 16 weekly income channels */
    int64_t  tot_expenses_100k;   /* Full 22 weekly expense channels */
    int64_t  gold_reserves_100k;  /* budget + 0x020 (country + 0x1330) */
    int64_t  credit_limit_100k;   /* budget + 0xec0 (country + 0x21d0) */
    int64_t  debt_principal_100k; /* budget + 0xec8 (country + 0x21d8) */
    int64_t  debt_ratio_100k;     /* [0 .. 100000+] */
    int64_t  int_burden_100k;     /* Weekly interest / tot_income [0 .. 100000+] */
    int32_t  gov_queue_len;       /* country + 0xb94 */
    int32_t  priv_queue_len;      /* country + 0xc0c */
    int32_t  tax_level;           /* country + 0x24d0 (0..4) */
    uint8_t  is_paused;           /* country + 0x24e1 */
    uint8_t  in_default;          /* via ro.is_country_in_default */
};

struct BuildingTypeMeta {
    uint16_t category;          /* V3AiBuildingCategory */
    uint8_t  skip_intervention; /* 1 for military / ownership / subsistence / monument buildings */
    uint8_t  skill_tier;        /* 0=unskilled, 1=machinists/clerks, 2=engineers/academics */
    int16_t  out_good_idx;      /* Primary output good index in CGoodsMap, or -1 */
    int16_t  in_good_idx[2];    /* Up to 2 critical upstream input good indices, or -1 */
};

struct LawTypeMeta {
    uint8_t econ_code;  /* V3AiEconLaw */
    uint8_t land_code;  /* V3AiLandLaw */
    uint8_t trade_code; /* 1=Mercantilism, 2=Protectionism, 3=FreeTrade, 4=Isolationism */
    uint8_t reserved;
};

struct alignas(64) EngineDbCatalog {
    volatile LONG    ready;
    volatile LONG    init_busy;
    const void      *cached_goods_db_ptr;

    int16_t          core_good_idx[V3AI_CORE_GOODS_COUNT];
    uint8_t          good_is_local[kMaxGoodsCatalog];
    uint32_t         n_indexed_goods;

    /* Auxiliary staple & intermediate good indices */
    int16_t          idx_grain;
    int16_t          idx_fish;
    int16_t          idx_fabric;
    int16_t          idx_clothes;
    int16_t          idx_groceries;
    int16_t          idx_furniture;
    int16_t          idx_glass;
    int16_t          idx_fertilizer;
    int16_t          idx_explosives;
    int16_t          idx_sulfur;
    int16_t          idx_lead;
    int16_t          idx_oil;
    int16_t          idx_rubber;
    int16_t          idx_dye;
    int16_t          idx_silk;
    int16_t          idx_electricity;
    int16_t          idx_clippers;
    int16_t          idx_steamers;
    int16_t          idx_small_arms;
    int16_t          idx_artillery;
    int16_t          idx_ammunition;

    /* PopType qualification indices */
    int16_t          pop_idx_engineers;
    int16_t          pop_idx_machinists;
    int16_t          pop_idx_academics;
    int16_t          pop_idx_clerks;
    int16_t          pop_idx_capitalists;

    BuildingTypeMeta btypes[kMaxBuildingCatalog];
    LawTypeMeta      laws[kMaxLawCatalog];

    /* Open-addressed pointer hash tables: O(1) lookup & pointer authentication with 0 engine derefs! */
    uintptr_t        btype_ptr_keys[kBTypePtrLutSlots];
    int16_t          btype_ptr_vals[kBTypePtrLutSlots];
    uintptr_t        lawtype_ptr_keys[kLawTypePtrLutSlots];
    int16_t          lawtype_ptr_vals[kLawTypePtrLutSlots];

    volatile uint8_t ig_known[kMaxIgTypeCatalog];
    uint16_t         ig_mask[kMaxIgTypeCatalog];
};

/* ============================================================================
 * Lock-Free `.bss` SeqLock Simulation Caches (Zero Heap, Zero Locks, < 50ns Hit)
 * ============================================================================ */

struct CountryCachePayload {
    uint32_t       epoch;
    uint32_t       country_id;
    uint32_t       market_id;
    uint32_t       inst_epoch;
    uintptr_t      country_ptr;
    uint8_t        is_valid;
    uint8_t        neg_cached;
    uint8_t        is_human;
    uint8_t        in_default;
    uint8_t        econ_law_code;
    uint8_t        land_law_code;
    uint8_t        trade_law_code;
    uint16_t       gov_ig_mask;
    float          literacy_rate;
    float          raw_debt_ratio;
    float          cash_reserves_ratio;
    float          interest_to_income_ratio;
    float          net_treasury_ratio;
    BudgetSnapshot budget; /* Full fiscal snapshot captured during the single-thread refresh */
};

struct alignas(64) CountryCacheSlot {
    volatile uint64_t   seq;
    CountryCachePayload data;
};

struct MarketCachePayload {
    uint32_t epoch;
    uint32_t market_id;
    uint8_t  is_valid;
    uint8_t  neg_cached;
    uint8_t  has_exact_orders;
    uint8_t  pad;
    float    core_price_rel[V3AI_CORE_GOODS_COUNT];
    int8_t   good_price_q100[kMaxGoodsCatalog];  /* Quantized [-75 .. +75] == [-0.75 .. +0.75] */
    float    good_buy_units[kMaxGoodsCatalog];   /* Exact market buy orders in units (FP5 / 100000.0f) */
    float    good_sell_units[kMaxGoodsCatalog];  /* Exact market sell orders in units (FP5 / 100000.0f) */
};

struct alignas(64) MarketCacheSlot {
    volatile uint64_t  seq;
    MarketCachePayload data;
};

struct StateCachePayload {
    uint32_t epoch;
    uint32_t state_id;
    uint8_t  is_valid;
    uint8_t  neg_cached;
    uint8_t  has_local_coal_or_iron;
    uint8_t  zero_engineers;
    uint8_t  zero_machinists;
    uint8_t  is_coastal_state;
    uint8_t  has_exact_quals;
    uint8_t  has_local_orders;
    float    market_access;
    float    available_labor_norm;
    float    infra_balance_norm;
    float    local_transp_price_rel;
    float    local_elec_price_rel;
    float    avail_eng_acad;    /* Available engineers + academics qualifications (headcount) */
    float    avail_all_skilled; /* Available engineers + academics + machinists qualifications */
    float    local_transp_buy;
    float    local_transp_sell;
    float    local_elec_buy;
    float    local_elec_sell;
};

struct alignas(64) StateCacheSlot {
    volatile uint64_t seq;
    StateCachePayload data;
};

constexpr uint32_t kMaxCachedCtrlSlots = 1024u;

/* Owned EXCLUSIVELY by the single thread holding `EngineSimCache::refresh_lock` (zero race, zero stack bloat) */
struct SnapshotEpochMeta {
    uint32_t        epoch;
    const uint8_t  *country_slots;
    uint32_t        country_cap;
    const uint8_t  *state_slots;
    uint32_t        state_cap;
    const uint8_t  *market_slots;
    uint32_t        market_cap;
    const uint8_t  *law_slots;
    uint32_t        law_cap;

    const uint8_t  *gamestate;
    uint32_t        ctrl_cap;
    uint8_t         ctrl_human_flags[kMaxCachedCtrlSlots];
    bool            ctrl_valid;

    const uint32_t *law_sparse;
    uint32_t        law_sparse_cap;
    const uint8_t  *law_dense;
    bool            law_mgr_ok;

    const uint32_t *ig_sparse;
    uint32_t        ig_sparse_cap;
    const uint8_t  *ig_dense;
    bool            ig_mgr_ok;

    alignas(16) uint8_t scratch[0x2600u];
};

struct alignas(64) EngineSimCache {
    CountryCacheSlot  countries[kCountryCacheSlots];
    MarketCacheSlot   markets[kMarketCacheSlots];
    StateCacheSlot    states[kStateCacheSlots];

    /* Single global refresher token: at most ONE thread rebuilds any snapshot entry at a time */
    alignas(64) volatile LONG refresh_lock;
    volatile LONG64           refresh_count;
    SnapshotEpochMeta         refresh_meta;

    /* Lock-free pointer-identity whitelists (POD keys only, NEVER dereferenced on hot paths) */
    alignas(64) volatile uintptr_t cptr_keys[kCountryPtrLutSlots];
    volatile uint64_t              cptr_vals[kCountryPtrLutSlots];   /* (1 << 32) | country_id */
    volatile uintptr_t             strat_keys[kCountryPtrLutSlots];
    volatile uint64_t              strat_vals[kCountryPtrLutSlots];  /* (1 << 32) | country_id */

    /* Coastal state ids learned from valid `building_port` candidates (stores state_id + 1) */
    volatile uint32_t              coastal_state_ids[kStateCacheSlots];

    /* Per-country per-epoch failed-bid cooldowns (#68 / #87): stops re-triggering engine eval when queue stalls */
    alignas(64) volatile uint64_t  gov_unblock_cooldown[kCountryCacheSlots];
    volatile uint64_t              priv_unblock_cooldown[kCountryCacheSlots];
    volatile uint64_t              budget_unblock_cooldown[kCountryCacheSlots];
    volatile uint64_t              gold_frac_unblock_cooldown[kCountryCacheSlots];
};

inline void clear_sim_cache(EngineSimCache &sc) noexcept {
    std::memset(&sc, 0, sizeof(sc));
}

inline uint32_t hash_ptr_u64(uintptr_t p) noexcept {
    uint64_t x = static_cast<uint64_t>(p) >> 4u;
    x ^= (x >> 30u);
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= (x >> 27u);
    return static_cast<uint32_t>(x);
}

inline void insert_btype_ptr_lut(EngineDbCatalog &cat, uintptr_t ptr, int16_t b_idx) noexcept {
    if (ptr == 0u || b_idx < 0) return;
    uint32_t h = hash_ptr_u64(ptr) & kBTypePtrLutMask;
    for (uint32_t step = 0; step < kBTypePtrLutSlots; ++step) {
        const uint32_t slot = (h + step) & kBTypePtrLutMask;
        if (cat.btype_ptr_keys[slot] == 0u || cat.btype_ptr_keys[slot] == ptr) {
            cat.btype_ptr_keys[slot] = ptr;
            cat.btype_ptr_vals[slot] = b_idx;
            return;
        }
    }
}

inline int16_t lookup_btype_ptr_lut(const EngineDbCatalog &cat, const void *ptr) noexcept {
    const uintptr_t key = reinterpret_cast<uintptr_t>(ptr);
    if (key == 0u) return -1;
    uint32_t h = hash_ptr_u64(key) & kBTypePtrLutMask;
    for (uint32_t step = 0; step < 32u; ++step) {
        const uint32_t slot = (h + step) & kBTypePtrLutMask;
        const uintptr_t k = cat.btype_ptr_keys[slot];
        if (k == key) return cat.btype_ptr_vals[slot];
        if (k == 0u)  return -1;
    }
    return -1;
}

inline void insert_lawtype_ptr_lut(EngineDbCatalog &cat, uintptr_t ptr, int16_t l_idx) noexcept {
    if (ptr == 0u || l_idx < 0) return;
    uint32_t h = hash_ptr_u64(ptr) & kLawTypePtrLutMask;
    for (uint32_t step = 0; step < kLawTypePtrLutSlots; ++step) {
        const uint32_t slot = (h + step) & kLawTypePtrLutMask;
        if (cat.lawtype_ptr_keys[slot] == 0u || cat.lawtype_ptr_keys[slot] == ptr) {
            cat.lawtype_ptr_keys[slot] = ptr;
            cat.lawtype_ptr_vals[slot] = l_idx;
            return;
        }
    }
}

inline int16_t lookup_lawtype_ptr_lut(const EngineDbCatalog &cat, const void *ptr) noexcept {
    const uintptr_t key = reinterpret_cast<uintptr_t>(ptr);
    if (key == 0u) return -1;
    uint32_t h = hash_ptr_u64(key) & kLawTypePtrLutMask;
    for (uint32_t step = 0; step < 32u; ++step) {
        const uint32_t slot = (h + step) & kLawTypePtrLutMask;
        const uintptr_t k = cat.lawtype_ptr_keys[slot];
        if (k == key) return cat.lawtype_ptr_vals[slot];
        if (k == 0u)  return -1;
    }
    return -1;
}

inline void clear_db_catalog(EngineDbCatalog &cat) noexcept {
    std::memset(&cat, 0, sizeof(cat));
    for (uint32_t i = 0; i < V3AI_CORE_GOODS_COUNT; ++i) cat.core_good_idx[i] = -1;
    cat.idx_grain = cat.idx_fish = cat.idx_fabric = cat.idx_clothes = -1;
    cat.idx_groceries = cat.idx_furniture = cat.idx_glass = cat.idx_fertilizer = -1;
    cat.idx_explosives = cat.idx_sulfur = cat.idx_lead = cat.idx_oil = -1;
    cat.idx_rubber = cat.idx_dye = cat.idx_silk = cat.idx_electricity = -1;
    cat.idx_clippers = cat.idx_steamers = cat.idx_small_arms = cat.idx_artillery = cat.idx_ammunition = -1;
    cat.pop_idx_engineers = cat.pop_idx_machinists = cat.pop_idx_academics = -1;
    cat.pop_idx_clerks = cat.pop_idx_capitalists = -1;
    for (uint32_t i = 0; i < kMaxBuildingCatalog; ++i) {
        cat.btypes[i].skip_intervention = 1u;
        cat.btypes[i].out_good_idx      = -1;
        cat.btypes[i].in_good_idx[0]    = -1;
        cat.btypes[i].in_good_idx[1]    = -1;
    }
    for (uint32_t i = 0; i < kBTypePtrLutSlots; ++i)   cat.btype_ptr_vals[i]   = -1;
    for (uint32_t i = 0; i < kLawTypePtrLutSlots; ++i) cat.lawtype_ptr_vals[i] = -1;
}

inline void populate_anchor_table(V3mfAnchor out[kAncTotalCount]) noexcept {
    static const V3mfAnchor kTable[kAncTotalCount] = {
        /* [0] SPotentialBuildingConstruction::Evaluate — unified gov+private scorer */
        {
            "ai.econ.eval_building_cand",
            nullptr,
            "40 53 56 57 41 56 41 57 48 81 EC 90 01 00 00 4D 8B F1 49 8B D8 48 8B F9 C7 41 08 FF FF FF FF 33",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [1] CAIAction: Pause/Resume Government Construction (0 RNG usage) */
        {
            "ai.budget.pause_construction",
            nullptr,
            "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 4C 89 4C 24 20 55 41 56 41 57 48 8B EC 48 83 EC 70 4D 8B F0 48",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [2] CAIAction: Budget Tax Level adjustment (0 RNG usage) */
        {
            "ai.budget.change_tax_level",
            nullptr,
            "48 89 5C 24 08 4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 D9 48 81 EC A0 00 00 00 48",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [3] CCountryBudget::IsBudgetHealthy — Gate 3 fiscal unblocker (0 RNG usage) */
        {
            "ai.budget.is_budget_healthy",
            nullptr,
            "48 89 5C 24 08 4C 89 4C 24 20 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 50 FB FF FF 48 81 EC B0 05 00 00",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [4] CCountry::CanQueueProductionBuilding — Gate 1 concurrent queue depth (0 RNG usage) */
        {
            "ai.econ.can_queue_prod_building",
            nullptr,
            "48 89 5C 24 10 57 48 83 EC 30 44 8B C2 48 8B F9 83 FA 01 75 09 33 DB B8 00 0C 00 00 EB 37",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [5] CAIStrategy::EvaluateConstructionSectorSpending — SRET score & tier (0 RNG usage) */
        {
            "ai.budget.eval_construction_sector",
            nullptr,
            "4C 8B DC 45 89 4B 20 4D 89 43 18 55 56 57 41 57 48 83 EC 58 49 89 5B D8 48 8D 05 ? ? ? ? 48 89 01",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [6] CCountryBudget::GetPredictedGoldReservesFraction — Gate 5 gold-reserve fraction floor (0 RNG usage) */
        {
            "ai.budget.get_predicted_gold_reserves_frac",
            nullptr,
            "48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 20 49 8B D8 48 8B F2 45 33 C0 48 8D 54 24 30 48 8B F9 E8 ? ? ? ? 4C 8B 4F 20 4C 03 CB",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [7] CAIStrategy::EvaluateProductionMethodScore — Phase 3 PM anti-shortage chain scorer (0 RNG usage) */
        {
            "ai.pm.eval_pm_score",
            nullptr,
            "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 48 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 C8 E7 FF FF B8 38 19 00",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [8] Tier-3 staged probe: CheckForWantedCommands_ChangeProductionMethods */
        {
            "ai.pm.check_change_pms",
            "CheckForWantedCommands_ChangeProductionMethods",
            "48 89 5C 24 18 4C 89 4C 24 20 48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 D9 48 81 EC A0 00 00 00 4D 8B F0 48 8B 41",
            V3MF_XREF_BY_PROLOGUE, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [8] Staged probe: CCountry::CanQueueGovernmentBuilding */
        {
            "ai.econ.can_queue_gov_building",
            nullptr,
            "41 57 48 83 EC 60 4C 8B C2 4C 8B F9 E8 ? ? ? ? 84 C0 74 09 32 C0 48 83 C4 60 41 5F C3 49 8B C8",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [9] Dynamic RIP extractor for multiplayer 3-state enum byte */
        {
            "ro.mp_flag_reader",
            nullptr,
            "83 3D A5 BC 49 04 FF 0F 8F 6C 01 00 00 0F B6 05 24 E8 CF 04 A8 FD 0F 85 5D 01 00 00",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [10] CIsPlayerTrigger::Evaluate — dynamic RIP extractor for global CApplication** slot */
        {
            "ro.is_player_trigger",
            nullptr,
            "40 53 48 83 EC 30 83 3D CB 0F CE 02 00 48 8B DA 75 18 48 8D 05 77 AA 52 03 48 8D 0D 90 35 00 02 48 89 44 24 28 E8 D6 1D 67 01 48 8B 05 4F C4 4E",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [11] ResolveCountryById */
        {
            "ro.resolve_country",
            nullptr,
            "48 83 EC 58 48 8B 05 75 86 50 05 8B 11 48 85 C0 75 67 83 FA FF 0F 84 8B 00 00 00 48 8D 15 2E 70 50 05 48 8D",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [12] ResolveStateById */
        {
            "ro.resolve_state",
            nullptr,
            "48 83 EC 58 48 8B 05 25 A3 50 05 8B 11 48 85 C0 75 67 83 FA FF 0F 84 8B 00 00 00 48 8D 15 6E 74 50 05 48 8D",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [13] ResolveMarketById (GOODS_MARKET_BUY_ORDERS_VALUE market pool extractor) */
        {
            "ro.resolve_market",
            nullptr,
            "48 83 EC 58 48 8B 05 6D 1D 32 05 8B 11 48 85 C0 75 67 83 FA FF 0F 84 8B 00 00 00 48 8D 15 8E 21 2B 05 48 8D",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [14] ResolveLawById */
        {
            "ro.resolve_law",
            nullptr,
            "48 83 EC 58 48 8B 05 B5 3C 32 05 8B 11 48 85 C0 75 67 83 FA FF 0F 84 8B 00 00 00 48 8D 15 2E 40 2B 05 48 8D",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [15] GetGoodsDbSlot */
        {
            "ro.get_goods_db",
            nullptr,
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 54 41 55 41 56 41 57 48 83 EC 30 65 48 8B 04 25 58 00 00 00 48 8B 18 41 BF B0 86 00 00 41 8B 04 1F 41 BD F8 86 00 00 4A 8D 34 2B A8 01 75 10 83 C8 01 41 89 04 1F 48 8B CE E8 D1 20 65 03 90",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [16] GetBuildingTypeDbSlot */
        {
            "ro.get_building_type_db",
            nullptr,
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 54 41 55 41 56 41 57 48 83 EC 30 65 48 8B 04 25 58 00 00 00 48 8B 18 41 BF B0 86 00 00 41 8B 04 1F 41 BD F8 86 00 00 4A 8D 34 2B A8 01 75 10 83 C8 01 41 89 04 1F 48 8B CE E8 D1 FC 64 03 90",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [17] GetLawTypeDbSlot */
        {
            "ro.get_law_type_db",
            nullptr,
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 54 41 55 41 56 41 57 48 83 EC 30 65 48 8B 04 25 58 00 00 00 48 8B 18 41 BF B0 86 00 00 41 8B 04 1F 41 BD F8 86 00 00 4A 8D 34 2B A8 01 75 10 83 C8 01 41 89 04 1F 48 8B CE E8 11 7A 64 03 90",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [18] GetPopTypeDbSlot */
        {
            "ro.get_pop_type_db",
            nullptr,
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 54 41 55 41 56 41 57 48 83 EC 30 65 48 8B 04 25 58 00 00 00 48 8B 18 41 BF B0 86 00 00 41 8B 04 1F 41 BD F8 86 00 00 4A 8D 34 2B A8 01 75 10 83 C8 01 41 89 04 1F 48 8B CE E8 91 60 64 03 90",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [19] CCountry::IsInDefaultOrRecentBankruptcy */
        {
            "ro.is_country_in_default",
            nullptr,
            "0F BF 81 AE 0C 00 00 66 85 C0 79 46 8B 89 A8 0C 00 00 B8 AB AA AA 2A 81 E9 C0 55 9C 02 F7 E9",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        },
        /* [20] Read-only `.pdata` caller-bounds anchor: CAIAction_GovQueueProductionBuilding (#87, NEVER hooked) */
        {
            "ro.gov_queue_prod_action",
            nullptr,
            "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 C8 FE FF FF 48 81 EC 38 02 00 00",
            V3MF_XREF_ALL_SAME_FN, 0, nullptr, nullptr, nullptr, {0}
        }
    };
    std::memcpy(out, kTable, sizeof(kTable));
}

/*
 * Cold snapshot-only kernel reader (`v3mf_safe_mem_read` = kernel `ReadProcessMemory`):
 * used EXCLUSIVELY by single-thread `refresh_*` / `rebuild_*` / `*snapshot*` functions — never by hot paths.
 */
inline bool snapshot_read_bytes(PageValidTlb & /*tlb*/, const void *src, void *dst, size_t len, size_t align = 1u, bool /*allow_tlb*/ = false) noexcept {
    if (!dst || !is_valid_user_range(src, len, align)) return false;
    return v3mf_safe_mem_read(src, dst, len) == V3MF_OK;
}

template <typename T>
inline bool snapshot_read_pod(PageValidTlb &tlb, const void *src, T *out, bool /*allow_tlb*/ = false) noexcept {
    return snapshot_read_bytes(tlb, src, out, sizeof(T), alignof(T), false);
}

/*
 * Hot-path first-level argument reader: ONLY for fixed offsets inside objects the engine passed directly
 * as arguments to the hooked function (`cand`, `budget`, `country`, `strategy`, `action`, SRET buffer),
 * which the engine itself is reading/writing during this very call. Checks: non-null, natural alignment,
 * canonical user range `[0x10000, 0x7FFFFFFEFFFF]`. NEVER used to follow a pointer read from memory.
 */
constexpr uintptr_t kHotArgMaxAddr = 0x00007FFFFFFEFFFFULL;

inline bool hot_arg_range_ok(const void *base, size_t off, size_t len, size_t align) noexcept {
    const uintptr_t b = reinterpret_cast<uintptr_t>(base);
    if (b < kMinUserAddr || b > kHotArgMaxAddr || (b & 7u) != 0u) return false;
    const uintptr_t a = b + off;
    if (a < b || a > kHotArgMaxAddr || len > (kHotArgMaxAddr - a + 1ULL)) return false;
    if (align > 1u && (a & (align - 1u)) != 0u) return false;
    return true;
}

inline bool hot_arg_read_bytes(const void *arg_base, size_t off, void *dst, size_t len, size_t align = 1u) noexcept {
    if (!dst || !hot_arg_range_ok(arg_base, off, len, align)) return false;
    std::memcpy(dst, static_cast<const uint8_t *>(arg_base) + off, len);
    return true;
}

template <typename T>
inline bool hot_arg_read_pod(const void *arg_base, size_t off, T *out) noexcept {
    return hot_arg_read_bytes(arg_base, off, out, sizeof(T), alignof(T));
}

/* Output-parameter writer (candidate score slot / SRET buffer owned by the current engine call) */
template <typename T>
inline bool hot_out_param_write_pod(void *out_base, size_t off, const T &val) noexcept {
    if (!hot_arg_range_ok(out_base, off, sizeof(T), alignof(T))) return false;
    std::memcpy(static_cast<uint8_t *>(out_base) + off, &val, sizeof(T));
    return true;
}

/* Load-time static RIP decoder for `48 8B 05 <disp32>` (`mov rax, [rip + disp32]`) -> `.data` pointer slot */
inline bool decode_rip_mov_rax_data_slot(
    const void *fn_base,
    size_t ins_off,
    uintptr_t data_lo,
    uintptr_t data_hi,
    const void *const **out_slot
) noexcept {
    if (!fn_base || !out_slot) return false;
    *out_slot = nullptr;
    const auto *ins = static_cast<const uint8_t *>(fn_base) + ins_off;
    uint8_t raw[7] = {0};
    if (v3mf_safe_mem_read(ins, raw, sizeof(raw)) != V3MF_OK) return false;
    if (raw[0] != 0x48u || raw[1] != 0x8Bu || raw[2] != 0x05u) return false;
    int32_t disp = 0;
    std::memcpy(&disp, raw + 3u, sizeof(disp));
    if (disp == 0) return false;
    const uintptr_t slot_va = reinterpret_cast<uintptr_t>(ins + 7u) + static_cast<intptr_t>(disp);
    if (slot_va < data_lo || (slot_va + sizeof(void *)) > data_hi || (slot_va & 7u) != 0u) return false;
    void *probe_ptr = nullptr;
    if (v3mf_safe_mem_read(reinterpret_cast<const void *>(slot_va), &probe_ptr, sizeof(probe_ptr)) != V3MF_OK) {
        return false;
    }
    *out_slot = reinterpret_cast<const void *const *>(slot_va);
    return true;
}

/* Load-time static RIP decoder for `4C 8D 25 <disp32>` (`lea r12, [rip + disp32]`) -> singleton control block */
inline bool decode_rip_lea_r12_db_ctrl(
    const void *fn_base,
    size_t ins_off,
    uintptr_t data_lo,
    uintptr_t data_hi,
    const void *const **out_inst_slot,
    const uint8_t **out_created_flag
) noexcept {
    if (!fn_base || !out_inst_slot || !out_created_flag) return false;
    *out_inst_slot    = nullptr;
    *out_created_flag = nullptr;
    const auto *ins = static_cast<const uint8_t *>(fn_base) + ins_off;
    uint8_t raw[7] = {0};
    if (v3mf_safe_mem_read(ins, raw, sizeof(raw)) != V3MF_OK) return false;
    if (raw[0] != 0x4Cu || raw[1] != 0x8Du || raw[2] != 0x25u) return false;
    int32_t disp = 0;
    std::memcpy(&disp, raw + 3u, sizeof(disp));
    if (disp == 0) return false;
    const uintptr_t ctrl_va = reinterpret_cast<uintptr_t>(ins + 7u) + static_cast<intptr_t>(disp);
    if (ctrl_va < data_lo || (ctrl_va + 0x28u) > data_hi || (ctrl_va & 7u) != 0u) return false;
    void   *probe_ptr = nullptr;
    uint8_t probe_u8  = 0u;
    if (v3mf_safe_mem_read(reinterpret_cast<const void *>(ctrl_va + 0x18u), &probe_ptr, sizeof(probe_ptr)) != V3MF_OK ||
        v3mf_safe_mem_read(reinterpret_cast<const void *>(ctrl_va + 0x20u), &probe_u8,  sizeof(probe_u8))  != V3MF_OK) {
        return false;
    }
    *out_inst_slot    = reinterpret_cast<const void *const *>(ctrl_va + 0x18u);
    *out_created_flag = reinterpret_cast<const uint8_t *>(ctrl_va + 0x20u);
    return true;
}

/*
 * Load-time `.pdata` function-bounds extractor (#85 / #87 / #88):
 * Resolves exact `[out_lo, out_hi)` from PE `.pdata` `RUNTIME_FUNCTION` entries via `v3mf_safe_mem_read`
 * without hardcoding any raw RVA or hardcoded function byte length.
 */
inline bool resolve_pdata_function_bounds(
    uintptr_t image_base,
    size_t image_size,
    const void *fn_resolved,
    uintptr_t *out_lo,
    uintptr_t *out_hi
) noexcept {
    if (!fn_resolved || !out_lo || !out_hi) return false;
    *out_lo = 0u;
    *out_hi = 0u;
    const uintptr_t fn_va = reinterpret_cast<uintptr_t>(fn_resolved);
    if (fn_va < image_base || (fn_va - image_base) >= image_size) return false;

    V3mfPeSection pdata_sec{};
    if (!v3mf_find_pe_section(image_base, image_size, ".pdata", &pdata_sec) || pdata_sec.size < 12u) {
        return false;
    }
    const uint32_t target_off = static_cast<uint32_t>(fn_va - image_base);
    size_t lo = 0u;
    size_t hi = pdata_sec.size / 12u;
    while (lo < hi) {
        const size_t mid = lo + ((hi - lo) >> 1u);
        uint32_t entry[3] = {0u, 0u, 0u};
        if (v3mf_safe_mem_read(pdata_sec.base + mid * 12u, entry, sizeof(entry)) != V3MF_OK) {
            return false;
        }
        const uint32_t b = entry[0];
        const uint32_t e = entry[1];
        if (target_off < b) {
            hi = mid;
        } else if (target_off >= e) {
            lo = mid + 1u;
        } else {
            if (b != target_off || e <= b || e > image_size) return false;
            *out_lo = image_base + static_cast<uintptr_t>(b);
            *out_hi = image_base + static_cast<uintptr_t>(e);
            return true;
        }
    }
    return false;
}

inline bool is_caller_gov_queue_prod_action(const ResolvedEngineBindings &rt, const void *ret_addr) noexcept {
    const uintptr_t va = reinterpret_cast<uintptr_t>(ret_addr);
    return (rt.gov_queue_fn_hi > rt.gov_queue_fn_lo) && (va >= rt.gov_queue_fn_lo) && (va < rt.gov_queue_fn_hi);
}

inline int bind_engine_anchors(
    const V3MF_API *api,
    const char *log_tag,
    V3mfAnchor anchors[kAncTotalCount],
    ResolvedEngineBindings &out_rt
) noexcept {
    std::memset(&out_rt, 0, sizeof(out_rt));
    if (!api) return V3MF_EARG;

    populate_anchor_table(anchors);
    if (v3mf_anchor_resolve_all(api, log_tag, anchors, kAncTotalCount) != 0) {
        return V3MF_EFAIL;
    }

    const uintptr_t base   = api->image_base();
    const size_t    img_sz = api->image_size();
    V3mfPeSection   data_sec{};
    if (!v3mf_find_pe_section(base, img_sz, ".data", &data_sec)) {
        return V3MF_EFAIL;
    }
    const uintptr_t data_lo = reinterpret_cast<uintptr_t>(data_sec.base);
    const uintptr_t data_hi = data_lo + data_sec.size;

    /* 1. Dynamic RIP decode of MP 3-state enum byte from `ro.mp_flag_reader + 0x0D` (`0F B6 05 <disp32>`) */
    const auto *mp_ins = static_cast<const uint8_t *>(anchors[kAncRoMpFlagReader].resolved) + 0x0Du;
    uint8_t op[3] = {0, 0, 0};
    int32_t disp = 0;
    if (v3mf_safe_mem_read(mp_ins, op, sizeof(op)) != V3MF_OK) return V3MF_EFAIL;
    if (op[0] != 0x0Fu || op[1] != 0xB6u || op[2] != 0x05u) return V3MF_EFAIL;
    if (v3mf_safe_mem_read(mp_ins + 3, &disp, sizeof(disp)) != V3MF_OK || disp == 0) return V3MF_EFAIL;

    const uintptr_t mp_va = reinterpret_cast<uintptr_t>(mp_ins + 7) + static_cast<intptr_t>(disp);
    if (mp_va < data_lo || mp_va >= data_hi) return V3MF_EFAIL;
    uint8_t probe_u8 = 0;
    if (v3mf_safe_mem_read(reinterpret_cast<const void *>(mp_va), &probe_u8, 1) != V3MF_OK) return V3MF_EFAIL;

    /* 2. Dynamic RIP decode of global `CApplication**` slot from `ro.is_player_trigger + 0x2A` */
    if (!decode_rip_mov_rax_data_slot(anchors[kAncRoIsPlayerTrigger].resolved, 0x2Au, data_lo, data_hi, &out_rt.global_app_slot)) {
        return V3MF_EFAIL;
    }

    /* 3. Dynamic RIP decode of 4 sparse object-pool `.data` slots (`ro.resolve_* + 0x04`) — 0 runtime calls! */
    uint32_t slots_mask = 0u;
    if (!decode_rip_mov_rax_data_slot(anchors[kAncRoResolveCountry].resolved, 0x04u, data_lo, data_hi, &out_rt.country_pool_slot)) return V3MF_EFAIL;
    slots_mask |= (1u << 0u);
    if (!decode_rip_mov_rax_data_slot(anchors[kAncRoResolveState].resolved,   0x04u, data_lo, data_hi, &out_rt.state_pool_slot))   return V3MF_EFAIL;
    slots_mask |= (1u << 1u);
    if (!decode_rip_mov_rax_data_slot(anchors[kAncRoResolveMarket].resolved,  0x04u, data_lo, data_hi, &out_rt.market_pool_slot))  return V3MF_EFAIL;
    slots_mask |= (1u << 2u);
    if (!decode_rip_mov_rax_data_slot(anchors[kAncRoResolveLaw].resolved,     0x04u, data_lo, data_hi, &out_rt.law_pool_slot))     return V3MF_EFAIL;
    slots_mask |= (1u << 3u);

    /* 4. Dynamic RIP decode of 4 Jomini DB singleton control blocks (`ro.get_*_db + 0x84`) — 0 runtime calls! */
    if (!decode_rip_lea_r12_db_ctrl(anchors[kAncRoGetGoodsDb].resolved,        0x84u, data_lo, data_hi, &out_rt.goods_db_slot, &out_rt.goods_db_created)) return V3MF_EFAIL;
    slots_mask |= (1u << 4u);
    if (!decode_rip_lea_r12_db_ctrl(anchors[kAncRoGetBuildingTypeDb].resolved, 0x84u, data_lo, data_hi, &out_rt.btype_db_slot, &out_rt.btype_db_created)) return V3MF_EFAIL;
    slots_mask |= (1u << 5u);
    if (!decode_rip_lea_r12_db_ctrl(anchors[kAncRoGetLawTypeDb].resolved,      0x84u, data_lo, data_hi, &out_rt.law_db_slot,   &out_rt.law_db_created))   return V3MF_EFAIL;
    slots_mask |= (1u << 6u);
    if (!decode_rip_lea_r12_db_ctrl(anchors[kAncRoGetPopTypeDb].resolved,      0x84u, data_lo, data_hi, &out_rt.pop_db_slot,   &out_rt.pop_db_created))   return V3MF_EFAIL;
    slots_mask |= (1u << 7u);

    /* 5. Sanity-verify `ro.is_country_in_default` instruction layout (`+0x0CAE` / `+0x0CA8` arithmetic) */
    uint8_t def_sig[7] = {0};
    if (v3mf_safe_mem_read(anchors[kAncRoIsCountryInDefault].resolved, def_sig, sizeof(def_sig)) != V3MF_OK ||
        def_sig[0] != 0x0Fu || def_sig[1] != 0xBFu || def_sig[2] != 0x81u ||
        def_sig[3] != 0xAEu || def_sig[4] != 0x0Cu) {
        return V3MF_EFAIL;
    }

    /* 6. Dynamic `.pdata` bounds resolution for `ro.gov_queue_prod_action` (#87 caller filter, 0 raw RVAs!) */
    if (!resolve_pdata_function_bounds(base, img_sz, anchors[kAncRoGovQueueProdAction].resolved,
                                       &out_rt.gov_queue_fn_lo, &out_rt.gov_queue_fn_hi)) {
        return V3MF_EFAIL;
    }
    out_rt.gov_queue_fn_len = static_cast<size_t>(out_rt.gov_queue_fn_hi - out_rt.gov_queue_fn_lo);

    out_rt.mp_role_flag_ptr                      = reinterpret_cast<const uint8_t *>(mp_va);
    out_rt.mp_role_flag_rva                      = mp_va - base;
    out_rt.global_app_slot_rva                   = reinterpret_cast<uintptr_t>(out_rt.global_app_slot) - base;

    out_rt.hook_target_eval_building_cand        = anchors[kAncHookEvalBuildingCand].resolved;
    out_rt.hook_eval_building_cand_rva           = reinterpret_cast<uintptr_t>(out_rt.hook_target_eval_building_cand) - base;
    out_rt.hook_target_pause_construction        = anchors[kAncHookPauseConstruction].resolved;
    out_rt.hook_pause_construction_rva           = reinterpret_cast<uintptr_t>(out_rt.hook_target_pause_construction) - base;
    out_rt.hook_target_change_tax_level          = anchors[kAncHookChangeTaxLevel].resolved;
    out_rt.hook_change_tax_level_rva             = reinterpret_cast<uintptr_t>(out_rt.hook_target_change_tax_level) - base;
    out_rt.hook_target_is_budget_healthy         = anchors[kAncHookIsBudgetHealthy].resolved;
    out_rt.hook_is_budget_healthy_rva            = reinterpret_cast<uintptr_t>(out_rt.hook_target_is_budget_healthy) - base;
    out_rt.hook_target_can_queue_prod_building   = anchors[kAncHookCanQueueProdBuilding].resolved;
    out_rt.hook_can_queue_prod_building_rva      = reinterpret_cast<uintptr_t>(out_rt.hook_target_can_queue_prod_building) - base;
    out_rt.hook_target_eval_construction_sector  = anchors[kAncHookEvalConstructionSector].resolved;
    out_rt.hook_eval_construction_sector_rva     = reinterpret_cast<uintptr_t>(out_rt.hook_target_eval_construction_sector) - base;
    out_rt.hook_target_pred_gold_reserves_frac   = anchors[kAncHookPredGoldReservesFrac].resolved;
    out_rt.hook_pred_gold_reserves_frac_rva      = reinterpret_cast<uintptr_t>(out_rt.hook_target_pred_gold_reserves_frac) - base;
    out_rt.hook_target_eval_pm_score             = anchors[kAncHookEvalPmScore].resolved;
    out_rt.hook_eval_pm_score_rva                = reinterpret_cast<uintptr_t>(out_rt.hook_target_eval_pm_score) - base;

    out_rt.decoded_data_slots_mask               = slots_mask;
    out_rt.bound                                 = true;
    return V3MF_OK;
}

/*
 * Pure read-only sparse object-pool resolver (`country / state / market / law`) via kernel `snapshot_read_*`:
 * - Returns `nullptr` immediately when `*pool_slot == nullptr` (e.g. `Transition Game->Empty` teardown),
 *   NEVER calling any engine function or acquiring engine logging / singleton locks (#64).
 * - Validates both `< pool_cap` (`pool + 0x2C`) and the high-8-bit generation tag (`slot + 0x04`).
 */
inline const uint8_t *snapshot_resolve_pool_entity(
    PageValidTlb &tlb,
    const void *const *pool_slot,
    uint32_t handle_id
) noexcept {
    if (!pool_slot || handle_id == kInvalidHandle) return nullptr;
    const uint8_t *pool_ptr = nullptr;
    if (!snapshot_read_pod(tlb, pool_slot, &pool_ptr, false) || !pool_ptr) {
        return nullptr;
    }
    const uint8_t *slots_base = nullptr;
    uint32_t pool_cap = 0u;
    if (!snapshot_read_pod(tlb, pool_ptr + 0x20u, &slots_base, false) || !slots_base ||
        !snapshot_read_pod(tlb, pool_ptr + 0x2Cu, &pool_cap, false)) {
        return nullptr;
    }
    const uint32_t idx = handle_id & kHandleIndexMask;
    if (idx >= pool_cap) return nullptr;

    uint8_t slot_raw[16] = {0};
    if (!snapshot_read_bytes(tlb, slots_base + (static_cast<size_t>(idx) << 4u), slot_raw, sizeof(slot_raw), alignof(void *), false)) {
        return nullptr;
    }
    uint32_t slot_gen = 0u;
    const uint8_t *obj_ptr = nullptr;
    std::memcpy(&slot_gen, slot_raw + 0x04u, sizeof(uint32_t));
    std::memcpy(&obj_ptr,  slot_raw + 0x08u, sizeof(obj_ptr));
    if (!obj_ptr || slot_gen != (handle_id & kHandleGenMask)) {
        return nullptr;
    }
    return obj_ptr;
}

/* Pure read-only inline arithmetic mirror of `CCountry::IsInDefaultOrRecentBankruptcy` (#64) */
inline bool snapshot_read_country_default_flag(
    PageValidTlb &tlb,
    const uint8_t *country,
    uint8_t *out_in_default
) noexcept {
    if (!country || !out_in_default) return false;
    *out_in_default = 0u;
    int16_t cae = 0;
    if (!snapshot_read_pod(tlb, country + 0x0CAEu, &cae, false)) {
        return false;
    }
    if (cae >= 0) {
        *out_in_default = (cae > 1) ? 1u : 0u;
        return true;
    }
    int32_t ca8 = 0;
    if (!snapshot_read_pod(tlb, country + 0x0CA8u, &ca8, false)) {
        return false;
    }
    const int32_t elapsed_years = ((ca8 - kDefaultBaseHour) / 24) / 365;
    *out_in_default = (elapsed_years > 1) ? 1u : 0u;
    return true;
}

/* Read MSVC `std::string` (`0x20` layout: +0x00 SSO/ptr, +0x10 len, +0x18 cap) via kernel-safe read */
inline bool snapshot_read_pdx_string(
    PageValidTlb &tlb,
    const void *str_obj,
    char *out_buf,
    size_t out_cap
) noexcept {
    if (!out_buf || out_cap == 0) return false;
    out_buf[0] = '\0';
    uint8_t raw[32];
    if (!snapshot_read_bytes(tlb, str_obj, raw, sizeof(raw), alignof(void *), false)) {
        return false;
    }
    uint64_t slen = 0, scap = 0;
    std::memcpy(&slen, raw + 0x10u, sizeof(uint64_t));
    std::memcpy(&scap, raw + 0x18u, sizeof(uint64_t));
    if (slen == 0 || slen >= out_cap || scap < slen || scap > 4096u) {
        return false;
    }
    if (scap <= 15u) {
        std::memcpy(out_buf, raw, static_cast<size_t>(slen));
        out_buf[slen] = '\0';
        return true;
    }
    const char *heap_ptr = nullptr;
    std::memcpy(&heap_ptr, raw, sizeof(heap_ptr));
    if (!snapshot_read_bytes(tlb, heap_ptr, out_buf, static_cast<size_t>(slen), 1u, false)) {
        out_buf[0] = '\0';
        return false;
    }
    out_buf[slen] = '\0';
    return true;
}

inline bool str_contains(const char *haystack, const char *needle) noexcept {
    return (haystack && needle) ? (std::strstr(haystack, needle) != nullptr) : false;
}

inline bool str_eq(const char *a, const char *b) noexcept {
    return (a && b) ? (std::strcmp(a, b) == 0) : false;
}

inline uint16_t map_ig_key_to_mask(const char *key) noexcept {
    if (!key) return 0u;
    if (str_contains(key, "landowners"))        return V3AI_IG_LANDOWNERS;
    if (str_contains(key, "devout"))            return V3AI_IG_DEVOUT;
    if (str_contains(key, "armed_forces"))      return V3AI_IG_ARMED_FORCES;
    if (str_contains(key, "rural_folk"))        return V3AI_IG_RURAL_FOLK;
    if (str_contains(key, "petty_bourgeoisie")) return V3AI_IG_PETTY_BOURGEOISIE;
    if (str_contains(key, "industrialists"))    return V3AI_IG_INDUSTRIALISTS;
    if (str_contains(key, "intelligentsia"))    return V3AI_IG_INTELLIGENTSIA;
    if (str_contains(key, "trade_unions"))      return V3AI_IG_TRADE_UNIONS;
    return 0u;
}

inline void classify_building_entry(
    const char *key,
    const char *grp_key,
    const EngineDbCatalog &cat,
    BuildingTypeMeta &m
) noexcept {
    m.category          = V3AI_BLDG_UNKNOWN;
    m.skip_intervention = 1u;
    m.skill_tier        = 0u;
    m.out_good_idx      = -1;
    m.in_good_idx[0]    = -1;
    m.in_good_idx[1]    = -1;

    if (!key || key[0] == '\0') return;

    if (str_contains(key, "barrack") || str_contains(key, "naval_base") ||
        str_contains(key, "conscription") || str_contains(key, "subsistence") ||
        str_contains(key, "financial_district") || str_contains(key, "manor_house") ||
        str_contains(key, "company_headquarter") || str_contains(key, "urban_center") ||
        str_contains(key, "trade_center") || str_contains(key, "canal") ||
        (grp_key && (str_contains(grp_key, "military") || str_contains(grp_key, "monument") ||
                     str_contains(grp_key, "subsistence") || str_contains(grp_key, "ownership")))) {
        return;
    }

    m.skip_intervention = 0u;

    if (str_eq(key, "building_railway") || str_contains(key, "railway")) {
        m.category       = V3AI_BLDG_INFRA_RAILWAY;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.core_good_idx[V3AI_GOOD_TRANSPORTATION];
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_ENGINES];
        m.in_good_idx[1] = cat.core_good_idx[V3AI_GOOD_COAL];
        return;
    }
    if (str_eq(key, "building_port") || (grp_key && str_contains(grp_key, "bg_ports"))) {
        m.category       = V3AI_BLDG_INFRA_PORT;
        m.skill_tier     = 1u;
        m.in_good_idx[0] = cat.idx_clippers;
        m.in_good_idx[1] = cat.idx_steamers;
        return;
    }
    if (str_contains(key, "government_administration")) {
        m.category       = V3AI_BLDG_GOV_ADMIN;
        m.skill_tier     = 1u;
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_PAPER];
        return;
    }
    if (str_contains(key, "construction_sector")) {
        m.category       = V3AI_BLDG_CONSTRUCTION_SECTOR;
        m.skill_tier     = 0u;
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_IRON];
        m.in_good_idx[1] = cat.core_good_idx[V3AI_GOOD_WOOD];
        return;
    }
    if (str_contains(key, "university") || str_contains(key, "arts_academy")) {
        m.category       = V3AI_BLDG_UNIVERSITY_RESEARCH;
        m.skill_tier     = 2u;
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_PAPER];
        return;
    }

    if (str_contains(key, "tooling_workshop")) {
        m.category       = V3AI_BLDG_TOOLING_WORKSHOP;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.core_good_idx[V3AI_GOOD_TOOLS];
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_IRON];
        m.in_good_idx[1] = cat.core_good_idx[V3AI_GOOD_WOOD];
        return;
    }
    if (str_contains(key, "logging_camp") || str_contains(key, "rubber_plantation")) {
        m.category       = V3AI_BLDG_LOGGING_FORESTRY;
        m.skill_tier     = 0u;
        m.out_good_idx   = str_contains(key, "rubber") ? cat.idx_rubber : cat.core_good_idx[V3AI_GOOD_WOOD];
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_TOOLS];
        return;
    }
    if (str_contains(key, "coal_mine")) {
        m.category       = V3AI_BLDG_EXTRACTION_MINERAL;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.core_good_idx[V3AI_GOOD_COAL];
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_TOOLS];
        return;
    }
    if (str_contains(key, "iron_mine")) {
        m.category       = V3AI_BLDG_EXTRACTION_MINERAL;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.core_good_idx[V3AI_GOOD_IRON];
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_TOOLS];
        m.in_good_idx[1] = cat.core_good_idx[V3AI_GOOD_COAL];
        return;
    }
    if (str_contains(key, "lead_mine") || str_contains(key, "sulfur_mine") ||
        str_contains(key, "gold_mine") || str_contains(key, "oil_rig") ||
        (grp_key && (str_contains(grp_key, "mining") || str_contains(grp_key, "extraction")))) {
        m.category       = V3AI_BLDG_EXTRACTION_MINERAL;
        m.skill_tier     = 1u;
        m.out_good_idx   = str_contains(key, "lead") ? cat.idx_lead
                         : str_contains(key, "sulfur") ? cat.idx_sulfur
                         : str_contains(key, "oil") ? cat.idx_oil : -1;
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_TOOLS];
        return;
    }

    if (str_contains(key, "steel_mill")) {
        m.category       = V3AI_BLDG_HEAVY_INDUSTRY;
        m.skill_tier     = 2u;
        m.out_good_idx   = cat.core_good_idx[V3AI_GOOD_STEEL];
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_IRON];
        m.in_good_idx[1] = cat.core_good_idx[V3AI_GOOD_COAL];
        return;
    }
    if (str_contains(key, "chemical_plant") || str_contains(key, "fertilizer") ||
        str_contains(key, "explosives") || str_contains(key, "synthetics") ||
        str_contains(key, "power_plant")) {
        m.category       = V3AI_BLDG_HEAVY_INDUSTRY;
        m.skill_tier     = 2u;
        m.out_good_idx   = str_contains(key, "explosives") ? cat.idx_explosives
                         : str_contains(key, "synthetics") ? cat.idx_dye
                         : str_contains(key, "power_plant") ? cat.idx_electricity
                         : cat.idx_fertilizer;
        m.in_good_idx[0] = str_contains(key, "power_plant") ? cat.core_good_idx[V3AI_GOOD_COAL] : cat.idx_sulfur;
        m.in_good_idx[1] = str_contains(key, "power_plant") ? cat.core_good_idx[V3AI_GOOD_ENGINES] : cat.core_good_idx[V3AI_GOOD_IRON];
        return;
    }
    if (str_contains(key, "motor_industry") || str_contains(key, "automotive") ||
        str_contains(key, "electrics") || str_contains(key, "munition") ||
        str_contains(key, "arms_industry") || str_contains(key, "artillery") ||
        str_contains(key, "shipyard") || str_contains(key, "war_machine")) {
        m.category       = V3AI_BLDG_ADVANCED_MACHINERY;
        m.skill_tier     = 2u;
        m.out_good_idx   = str_contains(key, "motor_industry") ? cat.core_good_idx[V3AI_GOOD_ENGINES]
                         : str_contains(key, "arms_industry") ? cat.idx_small_arms
                         : str_contains(key, "artillery") ? cat.idx_artillery
                         : str_contains(key, "munition") ? cat.idx_ammunition
                         : str_contains(key, "shipyard") ? cat.idx_steamers : -1;
        m.in_good_idx[0] = str_contains(key, "shipyard") ? cat.core_good_idx[V3AI_GOOD_WOOD] : cat.core_good_idx[V3AI_GOOD_STEEL];
        m.in_good_idx[1] = str_contains(key, "motor_industry") ? cat.core_good_idx[V3AI_GOOD_COAL] : cat.core_good_idx[V3AI_GOOD_TOOLS];
        return;
    }

    if (str_contains(key, "paper_mill")) {
        m.category       = V3AI_BLDG_LIGHT_MANUFACTURING;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.core_good_idx[V3AI_GOOD_PAPER];
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_WOOD];
        m.in_good_idx[1] = cat.idx_sulfur;
        return;
    }
    if (str_contains(key, "textile_mill")) {
        m.category       = V3AI_BLDG_LIGHT_MANUFACTURING;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.idx_clothes;
        m.in_good_idx[0] = cat.idx_fabric;
        m.in_good_idx[1] = cat.idx_dye;
        return;
    }
    if (str_contains(key, "furniture")) {
        m.category       = V3AI_BLDG_LIGHT_MANUFACTURING;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.idx_furniture;
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_WOOD];
        m.in_good_idx[1] = cat.core_good_idx[V3AI_GOOD_TOOLS];
        return;
    }
    if (str_contains(key, "food_industry")) {
        m.category       = V3AI_BLDG_LIGHT_MANUFACTURING;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.idx_groceries;
        m.in_good_idx[0] = cat.idx_grain;
        return;
    }
    if (str_contains(key, "glassworks")) {
        m.category       = V3AI_BLDG_LIGHT_MANUFACTURING;
        m.skill_tier     = 1u;
        m.out_good_idx   = cat.idx_glass;
        m.in_good_idx[0] = cat.core_good_idx[V3AI_GOOD_WOOD];
        m.in_good_idx[1] = cat.idx_lead;
        return;
    }

    if (str_contains(key, "_farm") || str_contains(key, "_ranch") ||
        str_contains(key, "_plantation") || str_contains(key, "fishing") ||
        str_contains(key, "whaling") ||
        (grp_key && (str_contains(grp_key, "agriculture") || str_contains(grp_key, "ranching") ||
                     str_contains(grp_key, "plantation") || str_contains(grp_key, "fishing")))) {
        m.category   = V3AI_BLDG_AGRICULTURE_RURAL;
        m.skill_tier = 0u;
        if (str_contains(key, "_farm"))           m.out_good_idx = cat.idx_grain;
        else if (str_contains(key, "cotton") || str_contains(key, "_ranch")) m.out_good_idx = cat.idx_fabric;
        else if (str_contains(key, "fishing"))    m.out_good_idx = cat.idx_fish;
        else if (str_contains(key, "dye"))        m.out_good_idx = cat.idx_dye;
        else if (str_contains(key, "silk"))       m.out_good_idx = cat.idx_silk;
        return;
    }

    if (grp_key && str_contains(grp_key, "manufacturing")) {
        m.category   = V3AI_BLDG_LIGHT_MANUFACTURING;
        m.skill_tier = 1u;
        return;
    }

    m.skip_intervention = 1u;
}

inline void classify_law_entry(const char *key, LawTypeMeta &lm) noexcept {
    lm = LawTypeMeta{0, 0, 0, 0};
    if (!key) return;
    if (str_contains(key, "traditionalism"))             lm.econ_code = V3AI_ECON_TRADITIONALISM;
    else if (str_contains(key, "agrarianism"))           lm.econ_code = V3AI_ECON_AGRARIANISM;
    else if (str_contains(key, "interventionism"))       lm.econ_code = V3AI_ECON_INTERVENTIONISM;
    else if (str_contains(key, "laissez_faire"))         lm.econ_code = V3AI_ECON_LAISSEZ_FAIRE;
    else if (str_contains(key, "command_economy"))       lm.econ_code = V3AI_ECON_COMMAND_ECONOMY;
    else if (str_contains(key, "cooperative_ownership")) lm.econ_code = V3AI_ECON_COOPERATIVE_OWNERSHIP;
    else if (str_contains(key, "industry_banned"))       lm.econ_code = V3AI_ECON_INDUSTRY_BANNED;
    else if (str_contains(key, "extraction_economy"))    lm.econ_code = V3AI_ECON_EXTRACTION_ECONOMY;

    if (str_contains(key, "serfdom") || str_contains(key, "manorialism")) {
        lm.land_code = V3AI_LAND_SERFDOM;
    } else if (str_contains(key, "tenant_farmers") || str_contains(key, "latifundia")) {
        lm.land_code = V3AI_LAND_TENANT_FARMERS;
    } else if (str_contains(key, "homesteading") || str_contains(key, "peasant_proprietorship")) {
        lm.land_code = V3AI_LAND_HOMESTEADING;
    } else if (str_contains(key, "commercialized_agriculture")) {
        lm.land_code = V3AI_LAND_COMMERCIALIZED_AGRI;
    } else if (str_contains(key, "collectivized_agriculture")) {
        lm.land_code = V3AI_LAND_COLLECTIVIZED_AGRI;
    }

    if (str_contains(key, "mercantilism"))                        lm.trade_code = 1u;
    else if (str_contains(key, "protectionism"))                  lm.trade_code = 2u;
    else if (str_contains(key, "free_trade"))                     lm.trade_code = 3u;
    else if (str_contains(key, "isolationism") || str_contains(key, "canton")) lm.trade_code = 4u;
}

/*
 * Single-writer lazy Jomini DB indexer via pure `.data` read-only control slots (#63 / #64):
 * - NEVER invokes `CTransactionScopedSingleton<T>::GetInstanceSlot()` (`ro.get_*_db`), so it can NEVER
 *   acquire engine SRWLOCKs, touch engine TLS, or poison the singleton destructor table `atexit` list.
 * - Requires all 4 engine `is_created` flags (`ctrl + 0x20`) to be non-zero and all 4 instance slots
 *   (`ctrl + 0x18`) to be non-null before indexing.
 */
inline bool refresh_db_catalog_snapshot(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    EngineDbCatalog &cat
) noexcept {
    if (__atomic_load_n(&cat.ready, __ATOMIC_ACQUIRE) != 0) {
        return true;
    }
    if (!rt.bound || !rt.goods_db_slot || !rt.goods_db_created ||
        !rt.btype_db_slot || !rt.btype_db_created ||
        !rt.law_db_slot   || !rt.law_db_created   ||
        !rt.pop_db_slot   || !rt.pop_db_created) {
        return false;
    }
    if (InterlockedCompareExchange(&cat.init_busy, 1, 0) != 0) {
        return false;
    }

    uint8_t c_goods = 0u, c_btype = 0u, c_law = 0u, c_pop = 0u;
    const uint8_t *goods_db = nullptr;
    const uint8_t *bt_db    = nullptr;
    const uint8_t *law_db   = nullptr;
    const uint8_t *pop_db   = nullptr;
    if (!snapshot_read_pod(tlb, rt.goods_db_created, &c_goods, false) || c_goods == 0u ||
        !snapshot_read_pod(tlb, rt.btype_db_created, &c_btype, false) || c_btype == 0u ||
        !snapshot_read_pod(tlb, rt.law_db_created,   &c_law,   false) || c_law   == 0u ||
        !snapshot_read_pod(tlb, rt.pop_db_created,   &c_pop,   false) || c_pop   == 0u ||
        !snapshot_read_pod(tlb, rt.goods_db_slot,    &goods_db, false) || !goods_db ||
        !snapshot_read_pod(tlb, rt.btype_db_slot,    &bt_db,    false) || !bt_db    ||
        !snapshot_read_pod(tlb, rt.law_db_slot,      &law_db,   false) || !law_db   ||
        !snapshot_read_pod(tlb, rt.pop_db_slot,      &pop_db,   false) || !pop_db) {
        InterlockedExchange(&cat.init_busy, 0);
        return false;
    }

    int32_t n_goods = 0;
    const void *const *goods_arr = nullptr;
    if (!snapshot_read_pod(tlb, goods_db + 0x8cu, &n_goods, false) ||
        !snapshot_read_pod(tlb, goods_db + 0x80u, &goods_arr, false) ||
        n_goods <= 0 || n_goods > 256 || !goods_arr) {
        InterlockedExchange(&cat.init_busy, 0);
        return false;
    }

    clear_db_catalog(cat);
    cat.cached_goods_db_ptr = goods_db;
    cat.n_indexed_goods     = (static_cast<uint32_t>(n_goods) < kMaxGoodsCatalog)
                            ? static_cast<uint32_t>(n_goods) : kMaxGoodsCatalog;

    /* 1. Index Goods */
    for (int32_t i = 0; i < n_goods; ++i) {
        const uint8_t *entry = nullptr;
        if (!snapshot_read_pod(tlb, goods_arr + i, &entry, false) || !entry) continue;
        int32_t g_idx = -1;
        uint8_t g_flags = 0;
        if (!snapshot_read_pod(tlb, entry + 0x10u, &g_idx, false) || g_idx < 0 ||
            static_cast<uint32_t>(g_idx) >= kMaxGoodsCatalog) {
            continue;
        }
        (void)snapshot_read_pod(tlb, entry + 0x40u, &g_flags, false);
        cat.good_is_local[g_idx] = ((g_flags & 1u) != 0u) ? 1u : 0u;

        char key[96];
        if (!snapshot_read_pdx_string(tlb, entry + 0x18u, key, sizeof(key))) continue;
        const int16_t gi = static_cast<int16_t>(g_idx);

        if (str_eq(key, "coal"))                cat.core_good_idx[V3AI_GOOD_COAL] = gi;
        else if (str_eq(key, "iron"))           cat.core_good_idx[V3AI_GOOD_IRON] = gi;
        else if (str_eq(key, "steel"))          cat.core_good_idx[V3AI_GOOD_STEEL] = gi;
        else if (str_eq(key, "tools"))          cat.core_good_idx[V3AI_GOOD_TOOLS] = gi;
        else if (str_eq(key, "wood"))           cat.core_good_idx[V3AI_GOOD_WOOD] = gi;
        else if (str_eq(key, "engines"))        cat.core_good_idx[V3AI_GOOD_ENGINES] = gi;
        else if (str_eq(key, "transportation")) cat.core_good_idx[V3AI_GOOD_TRANSPORTATION] = gi;
        else if (str_eq(key, "paper"))          cat.core_good_idx[V3AI_GOOD_PAPER] = gi;
        else if (str_eq(key, "grain"))          cat.idx_grain = gi;
        else if (str_eq(key, "fish"))           cat.idx_fish = gi;
        else if (str_eq(key, "fabric"))         cat.idx_fabric = gi;
        else if (str_eq(key, "clothes"))        cat.idx_clothes = gi;
        else if (str_eq(key, "groceries"))      cat.idx_groceries = gi;
        else if (str_eq(key, "furniture"))      cat.idx_furniture = gi;
        else if (str_eq(key, "glass"))          cat.idx_glass = gi;
        else if (str_eq(key, "fertilizer"))     cat.idx_fertilizer = gi;
        else if (str_eq(key, "explosives"))     cat.idx_explosives = gi;
        else if (str_eq(key, "sulfur"))         cat.idx_sulfur = gi;
        else if (str_eq(key, "lead"))           cat.idx_lead = gi;
        else if (str_eq(key, "oil"))            cat.idx_oil = gi;
        else if (str_eq(key, "rubber"))         cat.idx_rubber = gi;
        else if (str_eq(key, "dye"))            cat.idx_dye = gi;
        else if (str_eq(key, "silk"))           cat.idx_silk = gi;
        else if (str_eq(key, "electricity"))    cat.idx_electricity = gi;
        else if (str_eq(key, "clippers"))       cat.idx_clippers = gi;
        else if (str_eq(key, "steamers"))       cat.idx_steamers = gi;
        else if (str_eq(key, "small_arms"))     cat.idx_small_arms = gi;
        else if (str_eq(key, "artillery"))      cat.idx_artillery = gi;
        else if (str_eq(key, "ammunition"))     cat.idx_ammunition = gi;
    }

    /* 2. Index Building Types & Populate Zero-Deref `BTypePtrLut` */
    int32_t n_bts = 0;
    const void *const *bt_arr = nullptr;
    if (snapshot_read_pod(tlb, bt_db + 0x8cu, &n_bts, false) &&
        snapshot_read_pod(tlb, bt_db + 0x80u, &bt_arr, false) &&
        n_bts > 0 && n_bts <= static_cast<int32_t>(kMaxBuildingCatalog) && bt_arr) {
        for (int32_t i = 0; i < n_bts; ++i) {
            const uint8_t *entry = nullptr;
            if (!snapshot_read_pod(tlb, bt_arr + i, &entry, false) || !entry) continue;
            int32_t b_idx = -1;
            if (!snapshot_read_pod(tlb, entry + 0x10u, &b_idx, false) ||
                b_idx < 0 || static_cast<uint32_t>(b_idx) >= kMaxBuildingCatalog) {
                continue;
            }
            char key[128] = {0};
            char grp_key[128] = {0};
            if (!snapshot_read_pdx_string(tlb, entry + 0x18u, key, sizeof(key))) continue;
            const uint8_t *grp_ptr = nullptr;
            if (snapshot_read_pod(tlb, entry + 0x168u, &grp_ptr, false) && grp_ptr) {
                (void)snapshot_read_pdx_string(tlb, grp_ptr + 0x18u, grp_key, sizeof(grp_key));
            }
            classify_building_entry(key, grp_key[0] ? grp_key : nullptr, cat, cat.btypes[b_idx]);
            insert_btype_ptr_lut(cat, reinterpret_cast<uintptr_t>(entry), static_cast<int16_t>(b_idx));
        }
    }

    /* 3. Index Law Types & Populate Authenticated `LawTypePtrLut` */
    int32_t n_laws = 0;
    const void *const *law_arr = nullptr;
    if (snapshot_read_pod(tlb, law_db + 0x8cu, &n_laws, false) &&
        snapshot_read_pod(tlb, law_db + 0x80u, &law_arr, false) &&
        n_laws > 0 && n_laws <= static_cast<int32_t>(kMaxLawCatalog) && law_arr) {
        for (int32_t i = 0; i < n_laws; ++i) {
            const uint8_t *entry = nullptr;
            if (!snapshot_read_pod(tlb, law_arr + i, &entry, false) || !entry) continue;
            int32_t l_idx = -1;
            if (!snapshot_read_pod(tlb, entry + 0x10u, &l_idx, false) ||
                l_idx < 0 || static_cast<uint32_t>(l_idx) >= kMaxLawCatalog) {
                continue;
            }
            char key[128] = {0};
            if (!snapshot_read_pdx_string(tlb, entry + 0x18u, key, sizeof(key))) continue;
            classify_law_entry(key, cat.laws[l_idx]);
            insert_lawtype_ptr_lut(cat, reinterpret_cast<uintptr_t>(entry), static_cast<int16_t>(l_idx));
        }
    }

    /* 4. Index Pop Types */
    int32_t n_pops = 0;
    const void *const *pop_arr = nullptr;
    if (snapshot_read_pod(tlb, pop_db + 0x8cu, &n_pops, false) &&
        snapshot_read_pod(tlb, pop_db + 0x80u, &pop_arr, false) &&
        n_pops > 0 && n_pops <= 64 && pop_arr) {
        for (int32_t i = 0; i < n_pops; ++i) {
            const uint8_t *entry = nullptr;
            if (!snapshot_read_pod(tlb, pop_arr + i, &entry, false) || !entry) continue;
            int32_t p_idx = -1;
            if (!snapshot_read_pod(tlb, entry + 0x10u, &p_idx, false) || p_idx < 0 || p_idx >= 64) {
                continue;
            }
            char key[64] = {0};
            if (!snapshot_read_pdx_string(tlb, entry + 0x18u, key, sizeof(key))) continue;
            const int16_t pi = static_cast<int16_t>(p_idx);
            if (str_eq(key, "engineers"))        cat.pop_idx_engineers = pi;
            else if (str_eq(key, "machinists"))  cat.pop_idx_machinists = pi;
            else if (str_eq(key, "academics"))   cat.pop_idx_academics = pi;
            else if (str_eq(key, "clerks"))      cat.pop_idx_clerks = pi;
            else if (str_eq(key, "capitalists")) cat.pop_idx_capitalists = pi;
        }
    }

    __atomic_store_n(&cat.ready, 1, __ATOMIC_RELEASE);
    InterlockedExchange(&cat.init_busy, 0);
    return true;
}

inline float price_rel_from_orders(int64_t buy, int64_t sell) noexcept {
    if (buy <= 0 && sell <= 0) return 0.0f;
    if (sell <= 0) return 0.75f;
    if (buy <= 0)  return -0.75f;
    if (buy >= sell) {
        const int64_t diff = buy - sell;
        if (diff >= sell) return 0.75f;
        return v3ai_clampf(0.75f * static_cast<float>(diff) / static_cast<float>(sell), -0.75f, 0.75f);
    }
    const int64_t diff = sell - buy;
    if (diff >= buy) return -0.75f;
    return v3ai_clampf(-0.75f * static_cast<float>(diff) / static_cast<float>(buy), -0.75f, 0.75f);
}

/* Decode a pre-read 0x50-byte `CGoodsMap` header with optional 128-bit `interest_mask` filter (#77) */
inline void snapshot_decode_goods_map_header(
    PageValidTlb &tlb,
    const uint8_t *hdr_0x50,
    const uint64_t interest_mask[2],
    int64_t out_orders[kMaxGoodsCatalog]
) noexcept {
    std::memset(out_orders, 0, sizeof(int64_t) * kMaxGoodsCatalog);
    if (!hdr_0x50) return;

    uint64_t bitset[2] = {0ULL, 0ULL};
    std::memcpy(bitset, hdr_0x50 + 0x20u, sizeof(bitset));
    if (interest_mask) {
        bitset[0] &= interest_mask[0];
        bitset[1] &= interest_mask[1];
    }
    if ((bitset[0] | bitset[1]) == 0ULL) return;

    int32_t cap = 0;
    const int64_t *vals = nullptr;
    std::memcpy(&cap,  hdr_0x50 + 0x14u, sizeof(int32_t));
    std::memcpy(&vals, hdr_0x50 + 0x08u, sizeof(vals));
    if (cap <= 0 || !vals) return;

    const uint32_t max_n = (static_cast<uint32_t>(cap) < kMaxGoodsCatalog)
                         ? static_cast<uint32_t>(cap) : kMaxGoodsCatalog;
    uint32_t highest_needed = 0u;
    for (uint32_t g = 0u; g < max_n; ++g) {
        if (((bitset[g >> 6u] >> (g & 63u)) & 1ULL) != 0ULL) {
            highest_needed = g + 1u;
        }
    }
    if (highest_needed == 0u) return;

    int64_t raw_vals[kMaxGoodsCatalog];
    if (!snapshot_read_bytes(tlb, vals, raw_vals, static_cast<size_t>(highest_needed) * sizeof(int64_t), alignof(int64_t), false)) {
        return;
    }
    for (uint32_t g = 0u; g < highest_needed; ++g) {
        if (((bitset[g >> 6u] >> (g & 63u)) & 1ULL) != 0ULL) {
            out_orders[g] = raw_vals[g];
        }
    }
}

/* Read one sparse-pool header `(slots_base [+0x20], pool_cap [+0x2C])` in 2 syscalls once per epoch */
inline void snapshot_load_pool_header(
    PageValidTlb &tlb,
    const void *const *pool_slot,
    const uint8_t **out_slots,
    uint32_t *out_cap
) noexcept {
    *out_slots = nullptr;
    *out_cap   = 0u;
    if (!pool_slot) return;
    const uint8_t *pool_ptr = nullptr;
    if (!snapshot_read_pod(tlb, pool_slot, &pool_ptr, false) || !pool_ptr) return;
    uint8_t hdr16[16] = {0};
    if (!snapshot_read_bytes(tlb, pool_ptr + 0x20u, hdr16, sizeof(hdr16), alignof(void *), false)) return;
    const uint8_t *s_base = nullptr;
    uint32_t cap = 0u;
    std::memcpy(&s_base, hdr16 + 0x00u, sizeof(s_base));
    std::memcpy(&cap,    hdr16 + 0x0Cu, sizeof(uint32_t));
    if (s_base && cap > 0u && cap < (1u << 22u)) {
        *out_slots = s_base;
        *out_cap   = cap;
    }
}

/* Fast 1-syscall sparse-pool entity lookup using the per-epoch cached `(slots_base, pool_cap)` (#77) */
inline const uint8_t *snapshot_resolve_cached_pool(
    PageValidTlb &tlb,
    const uint8_t *slots_base,
    uint32_t pool_cap,
    uint32_t handle_id
) noexcept {
    if (!slots_base || handle_id == kInvalidHandle) return nullptr;
    const uint32_t idx = handle_id & kHandleIndexMask;
    if (idx >= pool_cap) return nullptr;
    uint8_t slot_raw[16] = {0};
    if (!snapshot_read_bytes(tlb, slots_base + (static_cast<size_t>(idx) << 4u), slot_raw, sizeof(slot_raw), alignof(void *), false)) {
        return nullptr;
    }
    uint32_t slot_gen = 0u;
    const uint8_t *obj_ptr = nullptr;
    std::memcpy(&slot_gen, slot_raw + 0x04u, sizeof(uint32_t));
    std::memcpy(&obj_ptr,  slot_raw + 0x08u, sizeof(obj_ptr));
    return (obj_ptr && slot_gen == (handle_id & kHandleGenMask)) ? obj_ptr : nullptr;
}

/*
 * Once-per-epoch metadata loader (called ONLY under single-thread `sc.refresh_lock`):
 * caches all 4 sparse pool headers, `gamestate`, the human player control table, and ECS law/IG manager headers
 * in ~10 syscalls total, saving >4,000 redundant `VirtualQuery + ReadProcessMemory` calls per epoch (#77).
 */
inline void snapshot_prepare_epoch_meta(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    EngineSimCache &sc,
    uint32_t epoch
) noexcept {
    SnapshotEpochMeta &m = sc.refresh_meta;
    if (m.epoch == epoch) return;

    m.epoch          = epoch;
    m.country_slots  = nullptr; m.country_cap = 0u;
    m.state_slots    = nullptr; m.state_cap   = 0u;
    m.market_slots   = nullptr; m.market_cap  = 0u;
    m.law_slots      = nullptr; m.law_cap     = 0u;
    m.gamestate      = nullptr;
    m.ctrl_cap       = 0u;
    m.ctrl_valid     = false;
    m.law_sparse     = nullptr; m.law_sparse_cap = 0u; m.law_dense = nullptr; m.law_mgr_ok = false;
    m.ig_sparse      = nullptr; m.ig_sparse_cap  = 0u; m.ig_dense  = nullptr; m.ig_mgr_ok  = false;
    std::memset(m.ctrl_human_flags, 0, sizeof(m.ctrl_human_flags));

    snapshot_load_pool_header(tlb, rt.country_pool_slot, &m.country_slots, &m.country_cap);
    snapshot_load_pool_header(tlb, rt.state_pool_slot,   &m.state_slots,   &m.state_cap);
    snapshot_load_pool_header(tlb, rt.market_pool_slot,  &m.market_slots,  &m.market_cap);
    snapshot_load_pool_header(tlb, rt.law_pool_slot,     &m.law_slots,     &m.law_cap);

    const uint8_t *app_ptr   = nullptr;
    const uint8_t *logic_ptr = nullptr;
    if (rt.global_app_slot &&
        snapshot_read_pod(tlb, rt.global_app_slot, &app_ptr, false) && app_ptr &&
        snapshot_read_pod(tlb, app_ptr + 0x608u, &logic_ptr, false) && logic_ptr) {
        uint8_t logic_hdr[0x48u] = {0}; /* covers logic + 0xE0 .. + 0x128 in 1 read */
        if (snapshot_read_bytes(tlb, logic_ptr + 0xE0u, logic_hdr, sizeof(logic_hdr), alignof(void *), false)) {
            const uint32_t *ctrl_arr = nullptr;
            uint32_t ctrl_cap = 0u;
            const uint8_t *gs = nullptr;
            std::memcpy(&ctrl_arr, logic_hdr + 0x00u, sizeof(ctrl_arr));
            std::memcpy(&ctrl_cap, logic_hdr + 0x0Cu, sizeof(uint32_t));
            std::memcpy(&gs,       logic_hdr + 0x40u, sizeof(gs));
            m.gamestate = gs;
            m.ctrl_cap  = ctrl_cap;
            if (ctrl_arr && ctrl_cap > 0u) {
                const uint32_t read_n = (ctrl_cap < kMaxCachedCtrlSlots) ? ctrl_cap : kMaxCachedCtrlSlots;
                uint32_t raw_modes[kMaxCachedCtrlSlots];
                if (snapshot_read_bytes(tlb, ctrl_arr, raw_modes, static_cast<size_t>(read_n) * sizeof(uint32_t), 4u, false)) {
                    for (uint32_t i = 0u; i < read_n; ++i) {
                        m.ctrl_human_flags[i] = (raw_modes[i] == 1u || raw_modes[i] == 2u) ? 1u : 0u;
                    }
                    m.ctrl_valid = true;
                }
            } else if (ctrl_cap == 0u) {
                m.ctrl_valid = true;
            }
        }
    }

    if (m.gamestate) {
        uint8_t mgr_hdr[0x20u] = {0}; /* +0xA8 sparse_arr, +0xB4 sparse_cap, +0xC0 dense_arr */
        if (snapshot_read_bytes(tlb, m.gamestate + 0xEA0u + 0xA8u, mgr_hdr, sizeof(mgr_hdr), alignof(void *), false)) {
            std::memcpy(&m.law_sparse,     mgr_hdr + 0x00u, sizeof(m.law_sparse));
            std::memcpy(&m.law_sparse_cap, mgr_hdr + 0x0Cu, sizeof(uint32_t));
            std::memcpy(&m.law_dense,      mgr_hdr + 0x18u, sizeof(m.law_dense));
            m.law_mgr_ok = (m.law_sparse != nullptr && m.law_dense != nullptr && m.law_sparse_cap > 0u);
        }
        if (snapshot_read_bytes(tlb, m.gamestate + 0x8D0u + 0xA8u, mgr_hdr, sizeof(mgr_hdr), alignof(void *), false)) {
            std::memcpy(&m.ig_sparse,     mgr_hdr + 0x00u, sizeof(m.ig_sparse));
            std::memcpy(&m.ig_sparse_cap, mgr_hdr + 0x0Cu, sizeof(uint32_t));
            std::memcpy(&m.ig_dense,      mgr_hdr + 0x18u, sizeof(m.ig_dense));
            m.ig_mgr_ok = (m.ig_sparse != nullptr && m.ig_dense != nullptr && m.ig_sparse_cap > 0u);
        }
    }
}

/* Kernel-safe ECS law & ruling IG extractor using cached per-epoch manager headers & block reads */
inline void snapshot_extract_country_institutions(
    PageValidTlb &tlb,
    EngineDbCatalog &cat,
    const SnapshotEpochMeta &meta,
    uint32_t country_id,
    CountryCachePayload &out_c
) noexcept {
    out_c.econ_law_code  = V3AI_ECON_INTERVENTIONISM;
    out_c.land_law_code  = V3AI_LAND_TENANT_FARMERS;
    out_c.trade_law_code = 2u;
    out_c.gov_ig_mask    = 0u;
    if (!meta.gamestate || country_id == kInvalidHandle) return;

    const uint32_t cid_idx = country_id & kHandleIndexMask;

    /* A. Active Laws via cached `law_mgr` (`gamestate + 0xea0`) + 1 block read of `lstate` */
    if (meta.law_mgr_ok && meta.law_slots && cid_idx < meta.law_sparse_cap) {
        uint32_t pair[2] = {0, 0};
        if (snapshot_read_bytes(tlb, meta.law_sparse + static_cast<size_t>(cid_idx) * 2u, pair, sizeof(pair), 4u, false) &&
            pair[0] == country_id && pair[1] < 4096u) {
            uint8_t lstate_raw[0x88u] = {0};
            if (snapshot_read_bytes(tlb, meta.law_dense + static_cast<size_t>(pair[1]) * 0x88u, lstate_raw, sizeof(lstate_raw), alignof(void *), false) &&
                lstate_raw[0x80u] != 0u) {
                const uint8_t *buckets = nullptr;
                int32_t mask = 0;
                const uint8_t max_probe = lstate_raw[0x58u];
                std::memcpy(&buckets, lstate_raw + 0x48u, sizeof(buckets));
                std::memcpy(&mask,    lstate_raw + 0x54u, sizeof(int32_t));
                if (buckets && mask >= 0 && mask < 128) {
                    int32_t total_buckets = mask + 1 + static_cast<int32_t>(max_probe);
                    if (total_buckets > 128) total_buckets = 128;
                    uint8_t raw_buckets[128 * 0x18u];
                    const size_t copy_bytes = static_cast<size_t>(total_buckets) * 0x18u;
                    if (total_buckets > 0 &&
                        snapshot_read_bytes(tlb, buckets, raw_buckets, copy_bytes, 4u, false)) {
                        for (int32_t b = 0; b < total_buckets; ++b) {
                            const uint8_t *bptr = raw_buckets + static_cast<size_t>(b) * 0x18u;
                            int8_t dist = -1;
                            uint32_t law_id = kInvalidHandle;
                            std::memcpy(&dist, bptr + 0x04u, sizeof(int8_t));
                            std::memcpy(&law_id, bptr + 0x10u, sizeof(uint32_t));
                            if (dist < 0 || law_id == kInvalidHandle) continue;

                            const uint8_t *law_obj = snapshot_resolve_cached_pool(tlb, meta.law_slots, meta.law_cap, law_id);
                            const void *ltype_ptr = nullptr;
                            if (!law_obj || !snapshot_read_pod(tlb, law_obj + 0x38u, &ltype_ptr, false) || !ltype_ptr) {
                                continue;
                            }
                            const int16_t lt_idx = lookup_lawtype_ptr_lut(cat, ltype_ptr);
                            if (lt_idx >= 0 && static_cast<uint32_t>(lt_idx) < kMaxLawCatalog) {
                                const LawTypeMeta &lm = cat.laws[lt_idx];
                                if (lm.econ_code != 0u)  out_c.econ_law_code  = lm.econ_code;
                                if (lm.land_code != 0u)  out_c.land_law_code  = lm.land_code;
                                if (lm.trade_code != 0u) out_c.trade_law_code = lm.trade_code;
                            }
                        }
                    }
                }
            }
        }
    }

    /* B. Ruling Interest Groups via cached `ig_mgr` (`gamestate + 0x8d0`) + 1 block read of `slot` */
    if (meta.ig_mgr_ok && cid_idx < meta.ig_sparse_cap) {
        uint32_t pair[2] = {0, 0};
        if (snapshot_read_bytes(tlb, meta.ig_sparse + static_cast<size_t>(cid_idx) * 2u, pair, sizeof(pair), 4u, false) &&
            pair[0] == country_id && pair[1] < 4096u) {
            uint8_t slot_raw[32u] = {0};
            if (snapshot_read_bytes(tlb, meta.ig_dense + static_cast<size_t>(pair[1]) * 32u, slot_raw, sizeof(slot_raw), alignof(void *), false) &&
                slot_raw[0x18u] != 0u) {
                const void *const *ig_list_ptr = nullptr;
                int32_t ig_cnt = 0;
                std::memcpy(&ig_list_ptr, slot_raw + 0x00u, sizeof(ig_list_ptr));
                std::memcpy(&ig_cnt,      slot_raw + 0x0Cu, sizeof(int32_t));
                if (ig_list_ptr && ig_cnt > 0 && ig_cnt <= 16) {
                    const uint8_t *ig_ptrs[16] = {nullptr};
                    if (snapshot_read_bytes(tlb, ig_list_ptr, ig_ptrs, static_cast<size_t>(ig_cnt) * sizeof(void *), alignof(void *), false)) {
                        for (int32_t i = 0; i < ig_cnt; ++i) {
                            const uint8_t *ig = ig_ptrs[i];
                            if (!ig) continue;
                            uint8_t in_gov = 0;
                            if (!snapshot_read_pod(tlb, ig + 0xb0u, &in_gov, false) || in_gov == 0u) continue;
                            const uint8_t *ig_type = nullptr;
                            int32_t igt_idx = -1;
                            if (!snapshot_read_pod(tlb, ig + 0xe8u, &ig_type, false) || !ig_type) continue;
                            if (!snapshot_read_pod(tlb, ig_type + 0x10u, &igt_idx, false) ||
                                igt_idx < 0 || static_cast<uint32_t>(igt_idx) >= kMaxIgTypeCatalog) {
                                continue;
                            }
                            if (__atomic_load_n(&cat.ig_known[igt_idx], __ATOMIC_ACQUIRE) == 0u) {
                                char ig_key[64] = {0};
                                if (snapshot_read_pdx_string(tlb, ig_type + 0x18u, ig_key, sizeof(ig_key))) {
                                    cat.ig_mask[igt_idx] = map_ig_key_to_mask(ig_key);
                                    __atomic_store_n(&cat.ig_known[igt_idx], 1u, __ATOMIC_RELEASE);
                                }
                            }
                            out_c.gov_ig_mask |= cat.ig_mask[igt_idx];
                        }
                    }
                }
            }
        }
    }
}

/* ============================================================================
 * Lock-Free POD Pointer-Identity Whitelists (country / strategy pointer -> country_id)
 * Keys are compared by VALUE only; hot paths NEVER dereference any stored pointer.
 * ============================================================================ */

inline void ptr_lut_insert(volatile uintptr_t *keys, volatile uint64_t *vals, uintptr_t ptr, uint32_t cid) noexcept {
    if (ptr == 0u || cid == kInvalidHandle) return;
    const uint64_t packed = (1ULL << 32u) | static_cast<uint64_t>(cid);
    const uint32_t h = hash_ptr_u64(ptr) & kCountryPtrLutMask;
    for (uint32_t step = 0; step < 64u; ++step) {
        const uint32_t slot = (h + step) & kCountryPtrLutMask;
        uintptr_t k = __atomic_load_n(&keys[slot], __ATOMIC_ACQUIRE);
        if (k == ptr) {
            __atomic_store_n(&vals[slot], packed, __ATOMIC_RELEASE);
            return;
        }
        if (k == 0u) {
            uintptr_t expected = 0u;
            if (__atomic_compare_exchange_n(&keys[slot], &expected, ptr, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                __atomic_store_n(&vals[slot], packed, __ATOMIC_RELEASE);
                return;
            }
            if (expected == ptr) {
                __atomic_store_n(&vals[slot], packed, __ATOMIC_RELEASE);
                return;
            }
        }
    }
}

inline uint32_t ptr_lut_lookup(const volatile uintptr_t *keys, const volatile uint64_t *vals, uintptr_t ptr) noexcept {
    if (ptr == 0u) return kInvalidHandle;
    const uint32_t h = hash_ptr_u64(ptr) & kCountryPtrLutMask;
    for (uint32_t step = 0; step < 64u; ++step) {
        const uint32_t slot = (h + step) & kCountryPtrLutMask;
        const uintptr_t k = __atomic_load_n(&keys[slot], __ATOMIC_ACQUIRE);
        if (k == ptr) {
            const uint64_t v = __atomic_load_n(&vals[slot], __ATOMIC_ACQUIRE);
            return ((v >> 32u) != 0u) ? static_cast<uint32_t>(v & 0xFFFFFFFFULL) : kInvalidHandle;
        }
        if (k == 0u) return kInvalidHandle;
    }
    return kInvalidHandle;
}

inline void mark_state_coastal(EngineSimCache &sc, uint32_t state_id) noexcept {
    if (state_id == kInvalidHandle) return;
    __atomic_store_n(&sc.coastal_state_ids[state_id & kStateCacheMask], state_id + 1u, __ATOMIC_RELEASE);
}

inline bool is_state_known_coastal(const EngineSimCache &sc, uint32_t state_id) noexcept {
    if (state_id == kInvalidHandle) return false;
    return __atomic_load_n(&sc.coastal_state_ids[state_id & kStateCacheMask], __ATOMIC_ACQUIRE) == state_id + 1u;
}

/*
 * Lock-free O(1) per-epoch failed-bid cooldown (#68):
 * Packs `(uint64_t(epoch) << 32) | (uint32_t(q_len & 0xFFFF) << 16) | uint32_t(attempts & 0xFFFF)`.
 * Allows up to `max_attempts` overrides per 2.5s epoch while `cur_q_len` fails to grow; immediately resets
 * if a building successfully enters the queue (`cur_q_len > prev_q`) or when a new epoch begins.
 */
inline bool hot_check_queue_unblock_cooldown(
    volatile uint64_t *cooldown_arr,
    uint32_t country_id,
    uint32_t epoch,
    int32_t cur_q_len,
    uint32_t max_attempts
) noexcept {
    if (!cooldown_arr || country_id == kInvalidHandle) return false;
    const uint32_t slot = country_id & kCountryCacheMask;
    const uint32_t clamped_q = (cur_q_len < 0) ? 0u : ((cur_q_len > 32767) ? 32767u : static_cast<uint32_t>(cur_q_len));
    const uint64_t prev = __atomic_load_n(&cooldown_arr[slot], __ATOMIC_RELAXED);
    const uint32_t prev_ep    = static_cast<uint32_t>(prev >> 32u);
    const uint32_t prev_q     = static_cast<uint32_t>((prev >> 16u) & 0xFFFFu);
    const uint32_t prev_tries = static_cast<uint32_t>(prev & 0xFFFFu);

    if (prev_ep != epoch || clamped_q > prev_q) {
        const uint64_t next = (static_cast<uint64_t>(epoch) << 32u) |
                              (static_cast<uint64_t>(clamped_q) << 16u) | 1ULL;
        __atomic_store_n(&cooldown_arr[slot], next, __ATOMIC_RELAXED);
        return true;
    }
    if (prev_tries >= max_attempts) {
        return false;
    }
    const uint64_t next = (static_cast<uint64_t>(epoch) << 32u) |
                          (static_cast<uint64_t>(prev_q) << 16u) |
                          static_cast<uint64_t>(prev_tries + 1u);
    __atomic_store_n(&cooldown_arr[slot], next, __ATOMIC_RELAXED);
    return true;
}

/* ============================================================================
 * Single-Thread Snapshot Refresh Token (CAS) + Stale-While-Revalidate SeqLock Slots
 * - Hot paths: pure `.bss` reads (~5-40 ns), zero kernel syscalls.
 * - At most ONE thread process-wide rebuilds a stale entry at any moment (global `refresh_lock`);
 *   every other worker continues with the last published snapshot with zero waiting.
 * ============================================================================ */

inline bool refresh_try_acquire(EngineSimCache &sc) noexcept {
    if (__atomic_load_n(&sc.refresh_lock, __ATOMIC_RELAXED) != 0) return false;
    return InterlockedCompareExchange(&sc.refresh_lock, 1, 0) == 0;
}

inline void refresh_release(EngineSimCache &sc) noexcept {
    InterlockedIncrement64(&sc.refresh_count);
    InterlockedExchange(&sc.refresh_lock, 0);
}

template <typename SlotT, typename PayloadT>
inline bool seqlock_read_slot(SlotT &slot, PayloadT &out) noexcept {
    for (int attempt = 0; attempt < 3; ++attempt) {
        const uint64_t s1 = __atomic_load_n(&slot.seq, __ATOMIC_ACQUIRE);
        if ((s1 & 1ULL) != 0ULL) continue;
        std::memcpy(&out, const_cast<const PayloadT *>(&slot.data), sizeof(PayloadT));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        const uint64_t s2 = __atomic_load_n(&slot.seq, __ATOMIC_ACQUIRE);
        if (s1 == s2) {
            return true;
        }
    }
    return false;
}

template <typename SlotT, typename PayloadT>
inline void seqlock_publish_slot(SlotT &slot, const PayloadT &val) noexcept {
    const uint64_t s0 = __atomic_load_n(&slot.seq, __ATOMIC_RELAXED);
    const uint64_t s_even = (s0 & 1ULL) ? (s0 + 1ULL) : s0;
    __atomic_store_n(&slot.seq, s_even + 1ULL, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    std::memcpy(&slot.data, &val, sizeof(PayloadT));
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&slot.seq, s_even + 2ULL, __ATOMIC_RELEASE);
}

/*
 * Single-thread bulk rebuild of one `CCountry` entry (#77):
 * - Uses per-epoch cached pool & player-control table + ONE `0x24E2`-byte bulk `snapshot_read_bytes`
 *   covering the entire `CCountry` & embedded `CCountryBudget (+0x1310)` (collapsing ~18 syscalls -> 2!).
 */
inline bool rebuild_country_snapshot_entry(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    EngineDbCatalog &cat,
    EngineSimCache &sc,
    uint32_t epoch,
    uint32_t country_id,
    const CountryCachePayload *stale,
    CountryCachePayload &built
) noexcept {
    std::memset(&built, 0, sizeof(built));
    snapshot_prepare_epoch_meta(rt, tlb, sc, epoch);
    SnapshotEpochMeta &meta = sc.refresh_meta;
    if (!meta.country_slots) return false;

    const uint32_t cid_idx = country_id & kHandleIndexMask;
    bool is_human = true;
    if (meta.ctrl_valid) {
        if (cid_idx >= meta.ctrl_cap) {
            is_human = false;
        } else if (cid_idx < kMaxCachedCtrlSlots) {
            is_human = (meta.ctrl_human_flags[cid_idx] != 0u);
        }
    }

    const uint8_t *country_ptr = snapshot_resolve_cached_pool(tlb, meta.country_slots, meta.country_cap, country_id);
    if (!country_ptr) return false;

    uint8_t *cbuf = meta.scratch;
    if (!snapshot_read_bytes(tlb, country_ptr, cbuf, 0x24E2u, alignof(void *), false)) {
        return false;
    }

    uint32_t verify_cid = kInvalidHandle;
    std::memcpy(&verify_cid, cbuf + 0x0018u, sizeof(uint32_t));
    if (verify_cid != country_id) return false;

    /* Fast skip for human-controlled countries: no need to decode budget or ECS laws/IGs */
    if (is_human) {
        built.epoch       = epoch;
        built.country_id  = country_id;
        built.market_id   = kInvalidHandle;
        built.country_ptr = reinterpret_cast<uintptr_t>(country_ptr);
        built.is_valid    = 1u;
        built.is_human    = 1u;
        ptr_lut_insert(sc.cptr_keys, sc.cptr_vals, built.country_ptr, country_id);
        return true;
    }

    uint32_t market_id = kInvalidHandle;
    int64_t  lit_100k  = 30000LL;
    std::memcpy(&market_id, cbuf + 0x0B1Cu, sizeof(uint32_t));
    if (market_id == kInvalidHandle) {
        std::memcpy(&market_id, cbuf + 0x0020u, sizeof(uint32_t));
    }
    std::memcpy(&lit_100k, cbuf + 0x0478u, sizeof(int64_t));

    /* Decode `BudgetSnapshot` directly from `cbuf` (`budget == cbuf + 0x1310u`, 0 extra syscalls!) */
    BudgetSnapshot bsnap{};
    int16_t cae = 0;
    int32_t ca8 = 0;
    std::memcpy(&cae, cbuf + 0x0CAEu, sizeof(int16_t));
    std::memcpy(&ca8, cbuf + 0x0CA8u, sizeof(int32_t));
    if (cae >= 0) {
        bsnap.in_default = (cae > 1) ? 1u : 0u;
    } else {
        bsnap.in_default = ((((ca8 - kDefaultBaseHour) / 24) / 365) > 1) ? 1u : 0u;
    }

    int64_t exp_arr[22];
    int64_t inc_arr[16];
    int64_t credit_and_debt[2];
    std::memcpy(&bsnap.gold_reserves_100k, cbuf + 0x1310u + 0x0020u, sizeof(int64_t));
    std::memcpy(exp_arr,                   cbuf + 0x1310u + 0x0A78u, sizeof(exp_arr));
    std::memcpy(inc_arr,                   cbuf + 0x1310u + 0x0B28u, sizeof(inc_arr));
    std::memcpy(credit_and_debt,           cbuf + 0x1310u + 0x0EC0u, sizeof(credit_and_debt));
    std::memcpy(&bsnap.gov_queue_len,      cbuf + 0x0B94u, sizeof(int32_t));
    std::memcpy(&bsnap.priv_queue_len,     cbuf + 0x0C0Cu, sizeof(int32_t));
    std::memcpy(&bsnap.tax_level,          cbuf + 0x24D0u, sizeof(int32_t));
    bsnap.is_paused = cbuf[0x24E1u];

    int64_t tot_exp = 0, reg_inc = 0, inv_tr = 0;
    for (size_t k = 0; k < 22u; ++k) tot_exp += exp_arr[k];
    for (size_t k = 0; k < 16u; ++k) {
        if (k == 7u) inv_tr = inc_arr[k];
        else         reg_inc += inc_arr[k];
    }
    const int64_t tot_inc      = reg_inc + inv_tr;
    bsnap.reg_income_100k      = reg_inc;
    bsnap.inv_transfer_100k    = inv_tr;
    bsnap.tot_income_100k      = tot_inc;
    bsnap.tot_expenses_100k    = tot_exp;
    bsnap.credit_limit_100k    = credit_and_debt[0];
    bsnap.debt_principal_100k  = credit_and_debt[1];
    if (bsnap.in_default == 0u && bsnap.credit_limit_100k > 0 &&
        bsnap.debt_principal_100k >= bsnap.credit_limit_100k && bsnap.gold_reserves_100k <= 0) {
        bsnap.in_default = 1u;
    }
    if (bsnap.debt_principal_100k > 0 && bsnap.credit_limit_100k > 0) {
        if (bsnap.debt_principal_100k > 90000000000000LL) {
            const int64_t c_div = (bsnap.credit_limit_100k / kFixedScale);
            bsnap.debt_ratio_100k = (c_div > 0) ? (bsnap.debt_principal_100k / c_div) : kFixedScale;
        } else {
            bsnap.debt_ratio_100k = (bsnap.debt_principal_100k * kFixedScale) / bsnap.credit_limit_100k;
        }
        const int64_t denom = (tot_inc > kFixedScale) ? tot_inc : kFixedScale;
        bsnap.int_burden_100k = ((bsnap.debt_principal_100k / 1000LL) * 135LL) / (denom / 100LL + 1LL);
    }

    built.epoch       = epoch;
    built.country_id  = country_id;
    built.market_id   = market_id;
    built.country_ptr = reinterpret_cast<uintptr_t>(country_ptr);
    built.is_valid    = 1u;
    built.is_human    = 0u;
    built.in_default  = bsnap.in_default;
    built.budget      = bsnap;

    if (stale && stale->is_valid != 0u && stale->country_id == country_id &&
        (epoch - stale->inst_epoch) < kInstRefreshEpochs) {
        built.econ_law_code  = stale->econ_law_code;
        built.land_law_code  = stale->land_law_code;
        built.trade_law_code = stale->trade_law_code;
        built.gov_ig_mask    = stale->gov_ig_mask;
        built.inst_epoch     = stale->inst_epoch;
    } else {
        snapshot_extract_country_institutions(tlb, cat, meta, country_id, built);
        built.inst_epoch = epoch;
    }

    built.literacy_rate = v3ai_clampf(static_cast<float>(lit_100k) / 100000.0f, 0.0f, 1.0f);
    if (bsnap.credit_limit_100k > kFixedScale) {
        built.raw_debt_ratio = v3ai_clampf(static_cast<float>(bsnap.debt_ratio_100k) / 100000.0f, 0.0f, 1.5f);
        built.cash_reserves_ratio = v3ai_clampf(
            static_cast<float>(static_cast<double>(bsnap.gold_reserves_100k) /
                               (static_cast<double>(bsnap.credit_limit_100k) * 0.5)),
            0.0f, 1.0f
        );
    }
    built.interest_to_income_ratio = v3ai_clampf(static_cast<float>(bsnap.int_burden_100k) / 100000.0f, 0.0f, 1.0f);

    const int64_t rev_denom = (bsnap.tot_income_100k > bsnap.tot_expenses_100k)
                            ? bsnap.tot_income_100k : bsnap.tot_expenses_100k;
    built.net_treasury_ratio = (rev_denom > kFixedScale)
        ? v3ai_clampf(static_cast<float>(static_cast<double>(bsnap.tot_income_100k - bsnap.tot_expenses_100k) /
                                         static_cast<double>(rev_denom)), -1.0f, 1.0f)
        : 0.0f;

    ptr_lut_insert(sc.cptr_keys, sc.cptr_vals, built.country_ptr, country_id);
    return true;
}

/* Single-thread bulk rebuild of one `CMarket` entry (1 dual-map header read + 2 array reads = 4 syscalls total) */
inline bool rebuild_market_snapshot_entry(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    const EngineDbCatalog &cat,
    EngineSimCache &sc,
    uint32_t epoch,
    uint32_t market_id,
    MarketCachePayload &built
) noexcept {
    std::memset(&built, 0, sizeof(built));
    snapshot_prepare_epoch_meta(rt, tlb, sc, epoch);
    const SnapshotEpochMeta &meta = sc.refresh_meta;
    built.epoch     = epoch;
    built.market_id = market_id;
    if (!meta.market_slots) {
        built.is_valid = 1u;
        return true;
    }

    const uint8_t *cand_mkt = snapshot_resolve_cached_pool(tlb, meta.market_slots, meta.market_cap, market_id);
    if (!cand_mkt) return false;

    uint8_t mkt_hdrs[0xA0u] = {0}; /* +0x1D8 buy_orders (0x50 B) + +0x228 sell_orders (0x50 B) in 1 syscall! */
    if (!snapshot_read_bytes(tlb, cand_mkt + 0x1D8u, mkt_hdrs, sizeof(mkt_hdrs), alignof(void *), false)) {
        return false;
    }
    int32_t buy_cap = 0, sell_cap = 0;
    std::memcpy(&buy_cap,  mkt_hdrs + 0x14u, sizeof(int32_t));
    std::memcpy(&sell_cap, mkt_hdrs + 0x64u, sizeof(int32_t));
    if (buy_cap <= 0 && sell_cap <= 0) {
        return false;
    }

    built.is_valid         = 1u;
    built.has_exact_orders = 1u;
    int64_t buy_orders[kMaxGoodsCatalog];
    int64_t sell_orders[kMaxGoodsCatalog];
    snapshot_decode_goods_map_header(tlb, mkt_hdrs + 0x00u, nullptr, buy_orders);
    snapshot_decode_goods_map_header(tlb, mkt_hdrs + 0x50u, nullptr, sell_orders);

    const uint32_t n = (cat.n_indexed_goods > 0u && cat.n_indexed_goods <= kMaxGoodsCatalog)
                     ? cat.n_indexed_goods : kMaxGoodsCatalog;
    for (uint32_t g = 0; g < n; ++g) {
        if (cat.good_is_local[g] != 0u) continue;
        built.good_buy_units[g]  = (buy_orders[g]  > 0LL) ? (static_cast<float>(buy_orders[g])  / 100000.0f) : 0.0f;
        built.good_sell_units[g] = (sell_orders[g] > 0LL) ? (static_cast<float>(sell_orders[g]) / 100000.0f) : 0.0f;
        const float pr = price_rel_from_orders(buy_orders[g], sell_orders[g]);
        const int32_t q = static_cast<int32_t>(pr * 100.0f + (pr >= 0.0f ? 0.5f : -0.5f));
        built.good_price_q100[g] = static_cast<int8_t>((q < -75) ? -75 : (q > 75 ? 75 : q));
    }
    for (uint32_t cg = 0; cg < V3AI_CORE_GOODS_COUNT; ++cg) {
        const int16_t gi = cat.core_good_idx[cg];
        if (gi >= 0 && static_cast<uint32_t>(gi) < kMaxGoodsCatalog && cat.good_is_local[gi] == 0u) {
            built.core_price_rel[cg] = static_cast<float>(built.good_price_q100[gi]) * 0.01f;
        }
    }
    return true;
}

/*
 * Single-thread bulk rebuild of one `CState` entry (#77):
 * - ONE `0x1DD0`-byte bulk `snapshot_read_bytes` fetches `+0x08` id, `+0x58` access, `+0x80/+0xD0` local
 *   `CGoodsMap` headers, `+0x1270..0x1288` workforce triplet, `+0x1350/+0x135C` qualifications, and
 *   `+0x1D98/+0x1DC8` infrastructure; local order arrays are read ONLY when coal/iron/transp/elec bits are set!
 */
inline bool rebuild_state_snapshot_entry(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    const EngineDbCatalog &cat,
    EngineSimCache &sc,
    uint32_t epoch,
    uint32_t state_id,
    StateCachePayload &built
) noexcept {
    std::memset(&built, 0, sizeof(built));
    snapshot_prepare_epoch_meta(rt, tlb, sc, epoch);
    SnapshotEpochMeta &meta = sc.refresh_meta;
    if (!meta.state_slots) return false;

    const uint8_t *state_ptr = snapshot_resolve_cached_pool(tlb, meta.state_slots, meta.state_cap, state_id);
    if (!state_ptr) return false;

    uint8_t *sbuf = meta.scratch;
    if (!snapshot_read_bytes(tlb, state_ptr, sbuf, 0x1DD0u, alignof(void *), false)) {
        return false;
    }

    uint32_t verify_sid = kInvalidHandle;
    std::memcpy(&verify_sid, sbuf + 0x0008u, sizeof(uint32_t));
    if (verify_sid != state_id) return false;

    int64_t mkt_acc_100k     = kFixedScale;
    int64_t labor_triplet[3] = {0, 0, 0};
    int64_t infra_sup_100k   = 20LL * kFixedScale;
    int64_t infra_use_100k   = 0LL;
    std::memcpy(&mkt_acc_100k,   sbuf + 0x0058u, sizeof(int64_t));
    std::memcpy(labor_triplet,   sbuf + 0x1270u, sizeof(labor_triplet));
    std::memcpy(&infra_sup_100k, sbuf + 0x1D98u, sizeof(int64_t));
    std::memcpy(&infra_use_100k, sbuf + 0x1DC8u, sizeof(int64_t));

    built.epoch         = epoch;
    built.state_id      = state_id;
    built.is_valid      = 1u;
    built.market_access = v3ai_clampf(static_cast<float>(mkt_acc_100k) / 100000.0f, 0.0f, 1.0f);

    const int64_t emp_pop   = (labor_triplet[0] > 0) ? labor_triplet[0] : 0LL;
    const int64_t peas_pop  = (labor_triplet[1] > 0) ? labor_triplet[1] : 0LL;
    const int64_t unemp_pop = (labor_triplet[2] > 0) ? labor_triplet[2] : 0LL;
    const int64_t avail_pop = peas_pop + unemp_pop;
    const int64_t total_wf  = emp_pop + avail_pop;
    built.available_labor_norm = (total_wf > 0)
        ? v3ai_clampf(static_cast<float>(static_cast<double>(avail_pop) / static_cast<double>(total_wf)), 0.0f, 1.5f)
        : 0.50f;

    const int64_t inf_denom = (infra_sup_100k > 10LL * kFixedScale) ? infra_sup_100k : (10LL * kFixedScale);
    built.infra_balance_norm = v3ai_clampf(
        static_cast<float>(static_cast<double>(infra_sup_100k - infra_use_100k) / static_cast<double>(inf_denom)),
        -2.0f, 2.0f
    );

    const int64_t *qual_arr = nullptr;
    int32_t qual_cnt = 0;
    std::memcpy(&qual_arr, sbuf + 0x1350u, sizeof(qual_arr));
    std::memcpy(&qual_cnt, sbuf + 0x135Cu, sizeof(int32_t));
    if (qual_arr && qual_cnt > 0 && qual_cnt <= 64) {
        int64_t q_buf[64] = {0};
        if (snapshot_read_bytes(tlb, qual_arr, q_buf, static_cast<size_t>(qual_cnt) * sizeof(int64_t), alignof(int64_t), false)) {
            float eng_head  = 0.0f;
            float acad_head = 0.0f;
            float mach_head = 0.0f;
            if (cat.pop_idx_engineers >= 0 && cat.pop_idx_engineers < qual_cnt) {
                if (q_buf[cat.pop_idx_engineers] <= 0) built.zero_engineers = 1u;
                else eng_head = static_cast<float>(q_buf[cat.pop_idx_engineers]) / 100000.0f;
            }
            if (cat.pop_idx_academics >= 0 && cat.pop_idx_academics < qual_cnt && q_buf[cat.pop_idx_academics] > 0) {
                acad_head = static_cast<float>(q_buf[cat.pop_idx_academics]) / 100000.0f;
            }
            if (cat.pop_idx_machinists >= 0 && cat.pop_idx_machinists < qual_cnt) {
                if (q_buf[cat.pop_idx_machinists] <= 0) built.zero_machinists = 1u;
                else mach_head = static_cast<float>(q_buf[cat.pop_idx_machinists]) / 100000.0f;
            }
            if (cat.pop_idx_engineers >= 0 || cat.pop_idx_machinists >= 0) {
                built.has_exact_quals   = 1u;
                built.avail_eng_acad    = eng_head + acad_head;
                built.avail_all_skilled = eng_head + acad_head + mach_head;
            }
        }
    }

    /* Filter local state `CGoodsMap` reads to ONLY the 4 state-relevant goods (0 syscalls for pure rural states!) */
    const int16_t gi_coal   = cat.core_good_idx[V3AI_GOOD_COAL];
    const int16_t gi_iron   = cat.core_good_idx[V3AI_GOOD_IRON];
    const int16_t gi_transp = cat.core_good_idx[V3AI_GOOD_TRANSPORTATION];
    const int16_t gi_elec   = cat.idx_electricity;

    uint64_t buy_mask[2]  = {0ULL, 0ULL};
    uint64_t sell_mask[2] = {0ULL, 0ULL};
    const auto add_mask_bit = [](uint64_t m[2], int16_t gi) noexcept {
        if (gi >= 0 && static_cast<uint32_t>(gi) < kMaxGoodsCatalog) {
            const uint32_t u = static_cast<uint32_t>(gi);
            m[u >> 6u] |= (1ULL << (u & 63u));
        }
    };
    add_mask_bit(buy_mask,  gi_transp);
    add_mask_bit(buy_mask,  gi_elec);
    add_mask_bit(sell_mask, gi_coal);
    add_mask_bit(sell_mask, gi_iron);
    add_mask_bit(sell_mask, gi_transp);
    add_mask_bit(sell_mask, gi_elec);

    int64_t st_buy[kMaxGoodsCatalog];
    int64_t st_sell[kMaxGoodsCatalog];
    snapshot_decode_goods_map_header(tlb, sbuf + 0x0080u, buy_mask,  st_buy);
    snapshot_decode_goods_map_header(tlb, sbuf + 0x00D0u, sell_mask, st_sell);

    if ((gi_coal >= 0 && st_sell[gi_coal] > 0) || (gi_iron >= 0 && st_sell[gi_iron] > 0)) {
        built.has_local_coal_or_iron = 1u;
    }
    built.has_local_orders = 1u;
    if (gi_transp >= 0 && static_cast<uint32_t>(gi_transp) < kMaxGoodsCatalog) {
        built.local_transp_buy       = (st_buy[gi_transp]  > 0LL) ? (static_cast<float>(st_buy[gi_transp])  / 100000.0f) : 0.0f;
        built.local_transp_sell      = (st_sell[gi_transp] > 0LL) ? (static_cast<float>(st_sell[gi_transp]) / 100000.0f) : 0.0f;
        built.local_transp_price_rel = price_rel_from_orders(st_buy[gi_transp], st_sell[gi_transp]);
    }
    if (gi_elec >= 0 && static_cast<uint32_t>(gi_elec) < kMaxGoodsCatalog) {
        built.local_elec_buy       = (st_buy[gi_elec]  > 0LL) ? (static_cast<float>(st_buy[gi_elec])  / 100000.0f) : 0.0f;
        built.local_elec_sell      = (st_sell[gi_elec] > 0LL) ? (static_cast<float>(st_sell[gi_elec]) / 100000.0f) : 0.0f;
        built.local_elec_price_rel = price_rel_from_orders(st_buy[gi_elec], st_sell[gi_elec]);
    }
    return true;
}

/*
 * Hot-path cache getters with negative-cache fast reject (#77):
 * - Zero syscalls on every path that does not own the refresh token.
 * - Failed rebuilds publish a negative cache entry for the current epoch so invalid handles are never re-probed.
 */
inline bool get_country_snapshot(
    const ResolvedEngineBindings &rt, PageValidTlb &tlb, EngineDbCatalog &cat, EngineSimCache &sc,
    uint32_t epoch, uint32_t country_id, bool allow_refresh, CountryCachePayload &out
) noexcept {
    if (country_id == kInvalidHandle) return false;
    CountryCacheSlot &slot = sc.countries[country_id & kCountryCacheMask];
    CountryCachePayload snap{};
    const bool slot_ok = seqlock_read_slot(slot, snap) && snap.country_id == country_id;
    const bool have_valid = slot_ok && snap.is_valid != 0u;
    if (slot_ok && snap.epoch == epoch) {
        if (have_valid) { out = snap; return true; }
        if (snap.neg_cached != 0u) return false;
    }
    if (!allow_refresh || !refresh_try_acquire(sc)) {
        if (have_valid) { out = snap; return true; }
        return false;
    }
    CountryCachePayload built{};
    const bool ok = rebuild_country_snapshot_entry(rt, tlb, cat, sc, epoch, country_id, have_valid ? &snap : nullptr, built);
    if (ok) {
        seqlock_publish_slot(slot, built);
    } else if (!have_valid) {
        CountryCachePayload neg{};
        neg.epoch      = epoch;
        neg.country_id = country_id;
        neg.neg_cached = 1u;
        seqlock_publish_slot(slot, neg);
    }
    refresh_release(sc);
    if (ok) { out = built; return true; }
    if (have_valid) { out = snap; return true; }
    return false;
}

inline bool get_market_snapshot(
    const ResolvedEngineBindings &rt, PageValidTlb &tlb, const EngineDbCatalog &cat, EngineSimCache &sc,
    uint32_t epoch, uint32_t market_id, bool allow_refresh, MarketCachePayload &out
) noexcept {
    std::memset(&out, 0, sizeof(out));
    if (market_id == kInvalidHandle) return true;
    MarketCacheSlot &slot = sc.markets[market_id & kMarketCacheMask];
    MarketCachePayload snap{};
    const bool slot_ok = seqlock_read_slot(slot, snap) && snap.market_id == market_id;
    const bool have_valid = slot_ok && snap.is_valid != 0u;
    if (slot_ok && snap.epoch == epoch) {
        if (have_valid) { out = snap; return true; }
        if (snap.neg_cached != 0u) return false;
    }
    if (!allow_refresh || !refresh_try_acquire(sc)) {
        if (have_valid) { out = snap; return true; }
        return false;
    }
    MarketCachePayload built{};
    const bool ok = rebuild_market_snapshot_entry(rt, tlb, cat, sc, epoch, market_id, built);
    if (ok) {
        seqlock_publish_slot(slot, built);
    } else if (!have_valid) {
        MarketCachePayload neg{};
        neg.epoch      = epoch;
        neg.market_id  = market_id;
        neg.neg_cached = 1u;
        seqlock_publish_slot(slot, neg);
    }
    refresh_release(sc);
    if (ok) { out = built; return true; }
    if (have_valid) { out = snap; return true; }
    return false;
}

inline bool get_state_snapshot(
    const ResolvedEngineBindings &rt, PageValidTlb &tlb, const EngineDbCatalog &cat, EngineSimCache &sc,
    uint32_t epoch, uint32_t state_id, bool allow_refresh, StateCachePayload &out
) noexcept {
    if (state_id == kInvalidHandle) return false;
    StateCacheSlot &slot = sc.states[state_id & kStateCacheMask];
    StateCachePayload snap{};
    const bool slot_ok = seqlock_read_slot(slot, snap) && snap.state_id == state_id;
    const bool have_valid = slot_ok && snap.is_valid != 0u;
    if (slot_ok && snap.epoch == epoch) {
        if (have_valid) { out = snap; return true; }
        if (snap.neg_cached != 0u) return false;
    }
    if (!allow_refresh || !refresh_try_acquire(sc)) {
        if (have_valid) { out = snap; return true; }
        return false;
    }
    StateCachePayload built{};
    const bool ok = rebuild_state_snapshot_entry(rt, tlb, cat, sc, epoch, state_id, built);
    if (ok) {
        seqlock_publish_slot(slot, built);
    } else if (!have_valid) {
        StateCachePayload neg{};
        neg.epoch      = epoch;
        neg.state_id   = state_id;
        neg.neg_cached = 1u;
        seqlock_publish_slot(slot, neg);
    }
    refresh_release(sc);
    if (ok) { out = built; return true; }
    if (have_valid) { out = snap; return true; }
    return false;
}

/* Non-blocking DB catalog gate for hot paths: only the refresh-token owner may build the catalog */
inline bool hot_db_catalog_ready(
    const ResolvedEngineBindings &rt, PageValidTlb &tlb, EngineDbCatalog &cat, EngineSimCache &sc, bool allow_refresh
) noexcept {
    if (__atomic_load_n(&cat.ready, __ATOMIC_ACQUIRE) != 0) return true;
    if (!allow_refresh || !refresh_try_acquire(sc)) return false;
    const bool ok = refresh_db_catalog_snapshot(rt, tlb, cat);
    refresh_release(sc);
    return ok;
}

inline float lookup_cached_good_price(
    const EngineDbCatalog &cat,
    const MarketCachePayload &mc,
    const StateCachePayload &stc,
    int16_t good_idx
) noexcept {
    if (good_idx < 0 || static_cast<uint32_t>(good_idx) >= kMaxGoodsCatalog) return 0.0f;
    if (good_idx == cat.core_good_idx[V3AI_GOOD_TRANSPORTATION]) return stc.local_transp_price_rel;
    if (good_idx == cat.idx_electricity)                         return stc.local_elec_price_rel;
    return static_cast<float>(mc.good_price_q100[good_idx]) * 0.01f;
}

/*
 * Fast 3-Stage First-Level Candidate Extractor for `0x166afe0` (`cand_ptr` passed directly by the engine):
 *  - Stage 1 (< 2 ns): single range check + `valid (+0x80)` & `raw_score (+0x38) <= 0` short-circuit
 *    (eliminates 144-byte stack copy & epoch clock read for ~85%+ of rejected/non-positive candidates).
 *  - Stage 2 (< 5 ns): `btype_ptr (+0x10)` lookup in `BTypePtrLut` short-circuits all military /
 *    subsistence / ownership / urban-center candidates before touching any SeqLock cache slot.
 *  - Stage 3 (~35 ns): reads remaining 6 scalar fields at fixed offsets and assembles `V3AiCandidateInput`
 *    from `.bss` SeqLock snapshots. Zero pointer chasing, zero kernel syscalls on cache hits.
 */
inline bool extract_live_building_candidate_fast(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    EngineDbCatalog &cat,
    EngineSimCache &sc,
    uint64_t epoch_interval_ms,
    const void *cand_ptr,
    bool exempt_human,
    bool allow_refresh,
    bool *out_arg_invalid,
    bool *out_human_skipped,
    int64_t *out_raw_score,
    V3AiCandidateInput &out_in
) noexcept {
    if (out_arg_invalid)   *out_arg_invalid   = false;
    if (out_human_skipped) *out_human_skipped = false;
    if (out_raw_score)     *out_raw_score     = 0LL;
    if (!rt.bound) return false;

    if (!hot_arg_range_ok(cand_ptr, 0u, 0x90u, 8u)) {
        if (out_arg_invalid) *out_arg_invalid = true;
        return false;
    }
    const auto *cb = static_cast<const uint8_t *>(cand_ptr);

    /* Stage 1: instant short-circuit for invalid or non-positive candidates */
    if (cb[0x80u] == 0u) return false;
    int64_t raw_score = 0LL;
    std::memcpy(&raw_score, cb + 0x38u, sizeof(int64_t));
    if (raw_score <= 0LL) return false;

    /* Stage 2: instant `BTypePtrLut` filter before reading remaining fields or SeqLock caches */
    const void *btype_ptr = nullptr;
    std::memcpy(&btype_ptr, cb + 0x10u, sizeof(btype_ptr));
    if (!btype_ptr) return false;

    if (!hot_db_catalog_ready(rt, tlb, cat, sc, allow_refresh)) {
        return false;
    }
    const int16_t btype_idx = lookup_btype_ptr_lut(cat, btype_ptr);
    if (btype_idx < 0 || static_cast<uint32_t>(btype_idx) >= kMaxBuildingCatalog) {
        return false;
    }
    const BuildingTypeMeta &bm = cat.btypes[btype_idx];
    if (bm.skip_intervention != 0u || bm.category == V3AI_BLDG_UNKNOWN) {
        return false;
    }

    /* Stage 3: active economic candidate — read remaining fixed-offset scalar fields */
    uint32_t best_state_id    = kInvalidHandle;
    uint32_t country_id       = kInvalidHandle;
    int64_t  cand_avail_labor = 0LL;
    int64_t  occ_100k         = kFixedScale;
    int32_t  pool_mode        = 0;
    std::memcpy(&best_state_id, cb + 0x08u, sizeof(uint32_t));
    std::memcpy(&country_id,    cb + 0x0Cu, sizeof(uint32_t));
    if (best_state_id == kInvalidHandle || country_id == kInvalidHandle) {
        return false;
    }
    std::memcpy(&cand_avail_labor, cb + 0x58u, sizeof(int64_t));
    std::memcpy(&occ_100k,         cb + 0x68u, sizeof(int64_t));
    /*
     * Forensics-verified (#70 `iter3c_labor_and_cand_forensics_1153.md`):
     * - `cb[0x74]` = `existing_bldg_stalled_hiring` (`1` iff existing building in state failed to grow employment,
     *                including a 0-employee hollow building; `0` when 0-level new building OR actively hiring).
     * - `cb[0x76]` = `has_workforce_for_queue_plus_one` (`1` when state peasants+unemployed cover queued + 1 level).
     */
    const uint8_t stalled_existing = cb[0x74u];
    const uint8_t enough_wf_queue  = cb[0x76u];
    std::memcpy(&pool_mode,        cb + 0x84u, sizeof(int32_t));

    if (bm.category == V3AI_BLDG_INFRA_PORT) {
        /* A valid port candidate proves the target state is coastal (#37 is_coastal_state fix) */
        mark_state_coastal(sc, best_state_id);
    }

    const uint32_t epoch = page_tlb_current_or_advance_epoch(tlb, epoch_interval_ms);
    if (out_raw_score) *out_raw_score = raw_score;

    CountryCachePayload cc{};
    if (!get_country_snapshot(rt, tlb, cat, sc, epoch, country_id, allow_refresh, cc)) {
        return false;
    }
    if (exempt_human && cc.is_human != 0u) {
        if (out_human_skipped) *out_human_skipped = true;
        return false;
    }

    StateCachePayload stc{};
    if (!get_state_snapshot(rt, tlb, cat, sc, epoch, best_state_id, allow_refresh, stc)) {
        return false;
    }

    MarketCachePayload mc{};
    if (!get_market_snapshot(rt, tlb, cat, sc, epoch, cc.market_id, allow_refresh, mc)) {
        std::memset(&mc, 0, sizeof(mc));
    }

    std::memset(&out_in, 0, sizeof(out_in));
    out_in.vanilla_score         = static_cast<double>(raw_score) / static_cast<double>(kFixedScale);
    out_in.mp_role               = 0u;
    out_in.is_human_player       = cc.is_human;
    out_in.in_default            = cc.in_default;
    out_in.is_coastal_country    = 1u;
    out_in.econ_law_code         = cc.econ_law_code;
    out_in.land_law_code         = cc.land_law_code;
    out_in.trade_law_code        = cc.trade_law_code;
    out_in.country_rank_tier     = 4u;
    out_in.gov_ig_mask           = cc.gov_ig_mask;
    out_in.building_category     = bm.category;
    out_in.state_is_incorporated = 1u;
    out_in.state_is_coastal      = (bm.category == V3AI_BLDG_INFRA_PORT || is_state_known_coastal(sc, best_state_id)) ? 1u : 0u;

    out_in.literacy_rate            = cc.literacy_rate;
    out_in.scaled_debt_ratio        = (pool_mode == 1 && cc.in_default == 0u)
                                    ? (cc.raw_debt_ratio * 0.35f) : cc.raw_debt_ratio;
    out_in.interest_to_income_ratio = cc.interest_to_income_ratio;
    out_in.net_treasury_ratio       = cc.net_treasury_ratio;
    out_in.cash_reserves_ratio      = cc.cash_reserves_ratio;

    float labor_norm = stc.available_labor_norm;
    if (enough_wf_queue != 0u && labor_norm < 0.36f) {
        labor_norm = 0.36f; /* Engine confirmed peasants+unemployed cover current state queue + 1 new level (#70) */
    } else if (labor_norm < 0.02f && cand_avail_labor > 5000LL) {
        labor_norm = 0.40f;
    }
    out_in.state_available_labor_norm = labor_norm;
    out_in.state_market_access        = stc.market_access;
    out_in.state_infra_balance_norm   = stc.infra_balance_norm;

    float existing_empty = 0.0f;
    if (occ_100k <= 0LL) {
        /* 0-level new building (`stalled_existing == 0`) -> 0.0f; true 0-worker stalled factory (`== 1`) -> 1.0f */
        existing_empty = (stalled_existing != 0u) ? 1.0f : 0.0f;
    } else if (occ_100k < kFixedScale) {
        existing_empty = v3ai_clampf(1.0f - static_cast<float>(occ_100k) / 100000.0f, 0.0f, 1.0f);
        if (stalled_existing == 0u) {
            existing_empty *= 0.35f; /* Newly built level actively ramping up hiring (#70) */
        }
    }
    out_in.state_existing_empty_ratio = existing_empty;

    float qual_est = 1.0f;
    if (bm.skill_tier >= 1u) {
        const float serf_mult = (cc.land_law_code == V3AI_LAND_SERFDOM) ? 0.45f : 1.0f;
        if (bm.skill_tier >= 2u) {
            qual_est = v3ai_clampf(((cc.literacy_rate - 0.10f) / 0.32f) * serf_mult, 0.12f, 1.0f);
            if (stc.zero_engineers != 0u) qual_est *= 0.35f;
        } else {
            qual_est = v3ai_clampf(((cc.literacy_rate - 0.05f) / 0.24f) * (0.65f + 0.35f * serf_mult), 0.25f, 1.0f);
            if (stc.zero_machinists != 0u) qual_est *= 0.35f;
        }
    }
    out_in.state_qualified_labor_ratio = qual_est;

    if (bm.category == V3AI_BLDG_EXTRACTION_MINERAL || bm.category == V3AI_BLDG_LOGGING_FORESTRY ||
        bm.category == V3AI_BLDG_AGRICULTURE_RURAL) {
        out_in.state_local_resource_potential = 0.75f;
    } else if (bm.category == V3AI_BLDG_HEAVY_INDUSTRY) {
        out_in.state_local_resource_potential = (stc.has_local_coal_or_iron != 0u) ? 0.88f : 0.22f;
    } else {
        out_in.state_local_resource_potential = 0.50f;
    }

    for (uint32_t g = 0; g < V3AI_CORE_GOODS_COUNT; ++g) {
        out_in.core_price_rel[g] = mc.core_price_rel[g];
    }
    out_in.core_price_rel[V3AI_GOOD_TRANSPORTATION] = stc.local_transp_price_rel;

    const float out_p = lookup_cached_good_price(cat, mc, stc, bm.out_good_idx);
    float max_in_p = 0.0f;
    for (int k = 0; k < 2; ++k) {
        if (bm.in_good_idx[k] >= 0) {
            const float ip = lookup_cached_good_price(cat, mc, stc, bm.in_good_idx[k]);
            if (ip > max_in_p) max_in_p = ip;
        }
    }

    out_in.output_price_rel           = out_p;
    out_in.input_shortage_severity    = v3ai_clampf(max_in_p, 0.0f, 1.0f);
    out_in.upstream_bottleneck_relief = (out_p > 0.0f) ? v3ai_clampf(out_p * 1.30f, 0.0f, 1.0f) : 0.0f;

    const float spread_roi = (0.32f + 0.90f * out_p - 0.55f * ((max_in_p > 0.0f) ? max_in_p : 0.0f)) *
                             (0.40f + 0.60f * out_in.state_market_access);
    out_in.expected_roi = v3ai_clampf(spread_roi, -1.0f, 2.5f);
    return true;
}

/* ============================================================================
 * Phase 2 Fiscal Helpers (hot paths: first-level argument reads + POD snapshot only)
 * ============================================================================ */

/*
 * Serial main-thread AI Action country resolver (#87):
 * - Fast-paths `ptr_lut_lookup(cptr_keys, country_val)`;
 * - If not yet registered (e.g. cold-start country skipped during parallel `refresh_lock` contention),
 *   reads `country_id` at `+0x18` of the engine-passed `CCountry` object and performs bidirectional pool
 *   verification via `get_country_snapshot(..., allow_refresh=true)`, registering `cptr_keys` on tick 1!
 */
inline bool hot_resolve_serial_country_snapshot(
    const ResolvedEngineBindings &rt,
    PageValidTlb &tlb,
    EngineDbCatalog &cat,
    EngineSimCache &sc,
    uint32_t epoch,
    uintptr_t country_val,
    bool allow_cold_register,
    uint32_t *out_cid,
    CountryCachePayload &out_cc
) noexcept {
    if (out_cid) *out_cid = kInvalidHandle;
    if (country_val < kMinUserAddr) return false;

    uint32_t cid = ptr_lut_lookup(sc.cptr_keys, sc.cptr_vals, country_val);
    if (cid == kInvalidHandle) {
        if (!allow_cold_register) return false;
        uint32_t probed_cid = kInvalidHandle;
        if (!hot_arg_read_pod(reinterpret_cast<const void *>(country_val), 0x0018u, &probed_cid) ||
            probed_cid == kInvalidHandle) {
            return false;
        }
        if (!hot_db_catalog_ready(rt, tlb, cat, sc, true)) return false;
        if (!get_country_snapshot(rt, tlb, cat, sc, epoch, probed_cid, true, out_cc)) return false;
        if (out_cc.country_ptr != country_val) return false;
        if (out_cid) *out_cid = probed_cid;
        return true;
    }

    if (!get_country_snapshot(rt, tlb, cat, sc, epoch, cid, allow_cold_register, out_cc)) return false;
    if (out_cc.country_ptr != country_val) return false;
    if (out_cid) *out_cid = cid;
    return true;
}

/*
 * Reads the 22 expense / 16 income channels, gold, credit & debt DIRECTLY from the engine-provided
 * `budget` argument (first level, fixed positive offsets), AND reads live `gov_queue_len (+0x0B94)` &
 * `is_paused (+0x24E1)` from the enclosing `CCountry` (`budget - 0x1310`, already verified == `cc.country_ptr`)
 * so newly queued buildings reset per-epoch cooldowns immediately (#87). Zero kernel syscalls.
 */
inline bool hot_read_budget_from_arg(const void *budget_arg, const CountryCachePayload &cc, BudgetSnapshot &out) noexcept {
    out = cc.budget;
    int64_t exp_arr[22];
    int64_t inc_arr[16];
    int64_t credit_and_debt[2];
    int64_t gold = 0;
    if (!hot_arg_read_bytes(budget_arg, 0x0A78u, exp_arr, sizeof(exp_arr), alignof(int64_t)) ||
        !hot_arg_read_bytes(budget_arg, 0x0B28u, inc_arr, sizeof(inc_arr), alignof(int64_t)) ||
        !hot_arg_read_bytes(budget_arg, 0x0EC0u, credit_and_debt, sizeof(credit_and_debt), alignof(int64_t)) ||
        !hot_arg_read_pod(budget_arg, 0x0020u, &gold)) {
        return false;
    }
    const uintptr_t b_val = reinterpret_cast<uintptr_t>(budget_arg);
    if (b_val >= 0x1310u + kMinUserAddr && (b_val - 0x1310u) == cc.country_ptr) {
        const void *country_base = reinterpret_cast<const void *>(b_val - 0x1310u);
        (void)hot_arg_read_pod(country_base, 0x0B94u, &out.gov_queue_len);
        (void)hot_arg_read_pod(country_base, 0x0C0Cu, &out.priv_queue_len);
        (void)hot_arg_read_pod(country_base, 0x24D0u, &out.tax_level);
        (void)hot_arg_read_pod(country_base, 0x24E1u, &out.is_paused);
    }
    int64_t tot_exp = 0, reg_inc = 0, inv_tr = 0;
    for (size_t k = 0; k < 22u; ++k) tot_exp += exp_arr[k];
    for (size_t k = 0; k < 16u; ++k) {
        if (k == 7u) inv_tr = inc_arr[k];
        else         reg_inc += inc_arr[k];
    }
    out.reg_income_100k     = reg_inc;
    out.inv_transfer_100k   = inv_tr;
    out.tot_income_100k     = reg_inc + inv_tr;
    out.tot_expenses_100k   = tot_exp;
    out.gold_reserves_100k  = gold;
    out.credit_limit_100k   = credit_and_debt[0];
    out.debt_principal_100k = credit_and_debt[1];
    out.debt_ratio_100k     = 0;
    out.int_burden_100k     = 0;
    if (out.debt_principal_100k > 0 && out.credit_limit_100k > 0) {
        if (out.debt_principal_100k > 90000000000000LL) {
            const int64_t c_div = out.credit_limit_100k / kFixedScale;
            out.debt_ratio_100k = (c_div > 0) ? (out.debt_principal_100k / c_div) : kFixedScale;
        } else {
            out.debt_ratio_100k = (out.debt_principal_100k * kFixedScale) / out.credit_limit_100k;
        }
        const int64_t denom = (out.tot_income_100k > kFixedScale) ? out.tot_income_100k : kFixedScale;
        out.int_burden_100k = ((out.debt_principal_100k / 1000LL) * 135LL) / (denom / 100LL + 1LL);
    }
    if (out.in_default == 0u && out.credit_limit_100k > 0 &&
        out.debt_principal_100k >= out.credit_limit_100k && out.gold_reserves_100k <= 0) {
        out.in_default = 1u;
    }
    return true;
}

/* Core Gate-3 decision for `ai.budget.is_budget_healthy` (`0x0952e20`, post-hook) */
inline uint64_t eval_healthy_budget_override(uint64_t vanilla_ret_u64, const BudgetSnapshot &s) noexcept {
    const uint8_t vanilla_ok = static_cast<uint8_t>(vanilla_ret_u64 & 0xFFu);

    if (s.in_default != 0u ||
        (s.debt_ratio_100k > 72000LL && s.int_burden_100k > 24000LL) ||
        s.debt_ratio_100k > 80000LL) {
        return 0ULL;
    }
    if (vanilla_ok != 0u) {
        return 1ULL;
    }

    /* Case A: Full weekly balance (restoring omitted `+0xb60` private pool transfer) is in surplus */
    if (s.tot_income_100k >= s.tot_expenses_100k &&
        s.debt_ratio_100k < 45000LL &&
        s.int_burden_100k < 22000LL) {
        return 1ULL;
    }

    const int64_t deficit = s.tot_expenses_100k - s.tot_income_100k;

    /* Case B: Zero debt & idle gold covering >= 24 weeks of mild deficit (<= 18%) */
    if (s.debt_principal_100k <= 0 &&
        s.gold_reserves_100k > 0 &&
        deficit > 0 &&
        s.gold_reserves_100k >= deficit * 24LL &&
        (s.tot_income_100k * 100LL) >= (s.tot_expenses_100k * 82LL)) {
        return 1ULL;
    }

    /* Case C: Empty government queue anti-stall ignition under low debt (< 20%) & mild deficit (<= 12%) */
    if (s.gov_queue_len == 0 &&
        s.is_paused == 0u &&
        s.debt_ratio_100k < 20000LL &&
        s.int_burden_100k < 10000LL &&
        (s.tot_income_100k * 100LL) >= (s.tot_expenses_100k * 88LL)) {
        return 1ULL;
    }
    return 0ULL;
}

} // namespace v3ai

#endif /* V3AI_ENGINE_BRIDGE_HPP */
