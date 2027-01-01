/*
 * Victoria 3 Historical & Smart AI (v3_hist_smart_ai v0.5.0)
 * Offline Real Executable (`v3mf_testkit.h`), 22-Anchor / 8-Hook, PM 4-Gate & SSE2 Unit Test Suite
 *
 * SPDX-License-Identifier: MIT
 *
 * NOTE: Zero developer absolute paths hardcoded! Discovers `victoria3.exe` strictly via:
 *   1. CLI argument `argv[1]`
 *   2. Environment variable `V3MF_VIC3_EXE`
 * When `V3MF_VIC3_EXE` is unset or does not exist (e.g. GitHub Actions `windows-latest` CI),
 * the live PE mapping block is cleanly skipped while all pure logic, GBDT/MLP, CRC32,
 * PM 4-Gate, and safety boundary tests execute and return exit code 0.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "v3mf.h"
#include "v3mf_safe.h"
#include "v3mf_testkit.h"
#include "../native/v3ai_types.h"

static int g_checks = 0;
static int g_failures = 0;

#define EXPECT_TRUE(cond, msg)                                                  \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_failures;                                                       \
            fprintf(stderr, "FAIL [line %d]: %s\n", __LINE__, (msg));           \
        }                                                                       \
    } while (0)

static int file_exists_utf8(const char *path) {
    if (!path || path[0] == '\0') return 0;
    wchar_t wpath[2048];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 2048) <= 0) return 0;
    DWORD attr = GetFileAttributesW(wpath);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static int discover_vic3_exe(int argc, char **argv, char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap == 0) return 0;
    out_buf[0] = '\0';

    if (argc >= 2 && argv[1] && file_exists_utf8(argv[1])) {
        snprintf(out_buf, out_cap, "%s", argv[1]);
        return 1;
    }

    const char *env_exe = getenv("V3MF_VIC3_EXE");
    if (env_exe && file_exists_utf8(env_exe)) {
        snprintf(out_buf, out_cap, "%s", env_exe);
        return 1;
    }

    out_buf[0] = '\0';
    return 0;
}

static const char *find_plugin_dll(int argc, char **argv) {
    if (argc >= 3 && argv[2] && file_exists_utf8(argv[2])) {
        return argv[2];
    }
    const char *env_dll = getenv("V3AI_PLUGIN_DLL");
    if (env_dll && file_exists_utf8(env_dll)) {
        return env_dll;
    }
    static const char *candidates[] = {
        "plugins\\v3_hist_smart_ai\\native\\v3_hist_smart_ai.dll",
        "src\\framework\\plugins\\v3_hist_smart_ai\\native\\v3_hist_smart_ai.dll",
        "native\\v3_hist_smart_ai.dll",
        "..\\native\\v3_hist_smart_ai.dll",
        NULL
    };
    for (int i = 0; candidates[i]; ++i) {
        if (file_exists_utf8(candidates[i])) {
            return candidates[i];
        }
    }
    return NULL;
}

static const char *find_packaged_weights_bin(void) {
    static const char *candidates[] = {
        "plugins\\v3_hist_smart_ai\\weights\\v3ai_model.bin",
        "src\\framework\\plugins\\v3_hist_smart_ai\\weights\\v3ai_model.bin",
        "weights\\v3ai_model.bin",
        "..\\weights\\v3ai_model.bin",
        NULL
    };
    for (int i = 0; candidates[i]; ++i) {
        if (file_exists_utf8(candidates[i])) {
            return candidates[i];
        }
    }
    return NULL;
}

/* Clausewitz First-Chance VEH Stress Guard: fails the test immediately if ANY user-mode 0xC0000005 occurs! */
static volatile LONG g_veh_access_violations = 0;
static LONG WINAPI strict_first_chance_veh(PEXCEPTION_POINTERS ep) {
    if (ep && ep->ExceptionRecord && ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        InterlockedIncrement(&g_veh_access_violations);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

typedef uint32_t  (*fn_abi_ver_t)(void);
typedef uint32_t  (*fn_u32_void_t)(void);
typedef int       (*fn_int_void_t)(void);
typedef int       (*fn_sim_exit_t)(int32_t);
typedef uintptr_t (*fn_rva_t)(void);
typedef void      (*fn_inv_tlb_t)(void);
typedef int       (*fn_set_mode_t)(int);
typedef int       (*fn_get_mode_t)(void);
typedef int       (*fn_load_ini_t)(const char *, size_t);
typedef int       (*fn_load_weights_buf_t)(const void *, size_t);
typedef uint32_t  (*fn_crc32_t)(const void *, size_t);
typedef int       (*fn_extract_feat_t)(const V3AiCandidateInput *, float *, uint32_t);
typedef double    (*fn_eval_cand_t)(const V3AiCandidateInput *, int32_t *);
typedef int       (*fn_eval_batch_t)(const V3AiCandidateInput *, size_t, double *, int32_t *);
typedef void      (*fn_get_tel_t)(V3AiTelemetrySummary *);
typedef void      (*fn_reset_tel_t)(void);

typedef struct ModelReload {
    fn_load_weights_buf_t load;
    const void *original;
    const void *modified;
    size_t size;
} ModelReload;

static DWORD WINAPI reload_models(void *arg) {
    const ModelReload *ctx = (const ModelReload *)arg;
    /* A period of three changes the weights even when the eight-slot ring wraps. */
    for (int i = 0; i < 384; ++i) {
        if (ctx->load(i % 3 == 2 ? ctx->modified : ctx->original, ctx->size) != V3MF_OK)
            return 1;
    }
    return 0;
}

#define LOAD_SYM(hmod, dst, name)                                     \
    do {                                                              \
        FARPROC raw_ = GetProcAddress((hmod), (name));                \
        dst = NULL;                                                   \
        if (raw_) memcpy(&(dst), &raw_, sizeof(dst));                 \
    } while (0)

static V3AiCandidateInput make_baseline_candidate(void) {
    V3AiCandidateInput c;
    memset(&c, 0, sizeof(c));
    c.vanilla_score                  = 100.0;
    c.mp_role                        = 0;
    c.is_human_player                = 0;
    c.in_default                     = 0;
    c.is_coastal_country             = 1;
    c.econ_law_code                  = V3AI_ECON_INTERVENTIONISM;
    c.land_law_code                  = V3AI_LAND_TENANT_FARMERS;
    c.trade_law_code                 = 2;
    c.country_rank_tier              = 6;
    c.gov_ig_mask                    = V3AI_IG_INDUSTRIALISTS;
    c.building_category              = V3AI_BLDG_TOOLING_WORKSHOP;
    c.state_is_incorporated          = 1;
    c.state_is_coastal               = 1;
    c.literacy_rate                  = 0.48f;
    c.scaled_debt_ratio              = 0.15f;
    c.interest_to_income_ratio       = 0.04f;
    c.net_treasury_ratio             = 0.08f;
    c.cash_reserves_ratio            = 0.35f;
    c.tax_waste_ratio                = 0.0f;
    c.convoy_deficit_ratio           = 0.0f;
    c.state_available_labor_norm     = 0.80f;
    c.state_qualified_labor_ratio    = 0.90f;
    c.state_existing_empty_ratio     = 0.02f;
    c.state_infra_balance_norm       = 0.35f;
    c.state_market_access            = 1.00f;
    c.state_local_resource_potential = 0.50f;
    c.expected_roi                   = 0.60f;
    c.output_price_rel               = 0.15f;
    c.input_shortage_severity        = 0.0f;
    c.upstream_bottleneck_relief     = 0.25f;
    return c;
}

int main(int argc, char **argv) {
    PVOID veh_handle = AddVectoredExceptionHandler(1, &strict_first_chance_veh);

    const char *dll_path = find_plugin_dll(argc, argv);
    EXPECT_TRUE(dll_path != NULL, "located compiled v3_hist_smart_ai.dll");
    if (!dll_path) return 1;

    wchar_t wdll[2048];
    MultiByteToWideChar(CP_UTF8, 0, dll_path, -1, wdll, 2048);
    HMODULE mod = LoadLibraryW(wdll);
    EXPECT_TRUE(mod != NULL, "LoadLibraryW(v3_hist_smart_ai.dll) succeeded");
    if (!mod) return 1;

    const V3MF_PluginManifest *man = (const V3MF_PluginManifest *)GetProcAddress(mod, "v3mf_plugin_manifest");
    v3mf_plugin_load_fn load_fn = NULL;
    LOAD_SYM(mod, load_fn, "v3mf_plugin_load");

    EXPECT_TRUE(man != NULL, "exported v3mf_plugin_manifest");
    EXPECT_TRUE(load_fn != NULL, "exported v3mf_plugin_load");
    if (man) {
        EXPECT_TRUE(man->struct_size == sizeof(V3MF_PluginManifest), "manifest struct_size matches ABI");
        EXPECT_TRUE((man->flags & V3MF_FLAG_MULTIPLAYER_SAFE) == 0u,
                    "CRITICAL: V3MF_FLAG_MULTIPLAYER_SAFE must NOT be set");
        EXPECT_TRUE(man->id && strcmp(man->id, "v3_hist_smart_ai") == 0, "manifest id == v3_hist_smart_ai");
        EXPECT_TRUE(man->version && strcmp(man->version, "0.5.0") == 0, "manifest version == 0.5.0");
    }

    /* 1. Offline Real Victoria 3 1.15.3 Executable Mapping & 22-Anchor / 8-Hook Verification */
    int had_exe_mapped = 0;
    char exe_path[2048];
    if (discover_vic3_exe(argc, argv, exe_path, sizeof(exe_path))) {
        printf("[test_v3_hist_smart_ai] Read-only mapping Victoria 3 executable...\n");
        const V3MF_API *tk_api = v3mf_testkit_open_exe(exe_path, 0);
        EXPECT_TRUE(tk_api != NULL, "v3mf_testkit_open_exe succeeded");
        if (tk_api) {
            EXPECT_TRUE(strcmp(tk_api->game_version(), "release/1.15.3") == 0, "game_version == release/1.15.3");
            EXPECT_TRUE(strcmp(tk_api->game_build_id(), "6b0d428d-612f000") == 0, "build_id == 6b0d428d-612f000");
            if (man) {
                EXPECT_TRUE(tk_api->build_matches(man->game_builds) == 1, "manifest game_builds matches 1.15.3");
            }

            int lrc = load_fn(tk_api);
            EXPECT_TRUE(lrc == V3MF_OK, "v3mf_plugin_load(tk_api) returned V3MF_OK across all 22 anchors");
            EXPECT_TRUE(g_v3mf_tk_.commands_registered == 4, "registered all 4 console commands (v3ai.*)");
            EXPECT_TRUE(g_v3mf_tk_.services_registered == 1, "registered shared service v3_hist_smart_ai.v1");
            EXPECT_TRUE(g_v3mf_tk_.frames_registered == 0,
                        "CRITICAL (#63/#64): 0 early on_frame callbacks registered (prevents CTransactionScopedSingleton atexit deadlock)");
            EXPECT_TRUE(g_v3mf_tk_.events_subscribed == 2,
                        "subscribed to both V3MF_EVENT_CONFIG_RELOAD and V3MF_EVENT_PROCESS_EXIT");
            EXPECT_TRUE(g_v3mf_tk_.hooks_installed == 8,
                        "installed all 8 zero-collision Iter 5 hooks (eval + budget + gold_frac + pm + queue + cs + tax + pause)");

            fn_rva_t get_mp_rva = NULL;
            fn_rva_t get_hook_rva = NULL;
            fn_rva_t get_budget_rva = NULL;
            fn_rva_t get_pm_rva = NULL;
            fn_u32_void_t get_slots_mask = NULL;
            fn_u32_void_t get_govq_len = NULL;
            LOAD_SYM(mod, get_mp_rva,     "v3ai_get_resolved_mp_flag_rva");
            LOAD_SYM(mod, get_hook_rva,   "v3ai_get_resolved_eval_hook_rva");
            LOAD_SYM(mod, get_budget_rva, "v3ai_get_resolved_budget_hook_rva");
            LOAD_SYM(mod, get_pm_rva,     "v3ai_get_resolved_pm_hook_rva");
            LOAD_SYM(mod, get_slots_mask, "v3ai_get_decoded_data_slots_mask");
            LOAD_SYM(mod, get_govq_len,   "v3ai_get_gov_queue_fn_len");
            EXPECT_TRUE(get_mp_rva != NULL && get_hook_rva != NULL && get_budget_rva != NULL &&
                        get_pm_rva != NULL && get_slots_mask != NULL && get_govq_len != NULL,
                        "exported RVA, static RIP `.data` slot, `.pdata` bounds & PM hook diagnostic inspectors");
            if (get_mp_rva && get_hook_rva && get_budget_rva && get_pm_rva && get_slots_mask && get_govq_len) {
                uintptr_t mp_rva     = get_mp_rva();
                uintptr_t eval_rva   = get_hook_rva();
                uintptr_t budget_rva = get_budget_rva();
                uintptr_t pm_rva     = get_pm_rva();
                uint32_t  slots_mask = get_slots_mask();
                uint32_t  govq_len   = get_govq_len();
                printf("  resolved RVAs: mp_role=0x%llx eval_cand=0x%llx is_budget_healthy=0x%llx eval_pm_score=0x%llx decoded_data_slots=0x%02x gov_queue_fn_len=%u\n",
                       (unsigned long long)mp_rva,
                       (unsigned long long)eval_rva,
                       (unsigned long long)budget_rva,
                       (unsigned long long)pm_rva,
                       (unsigned)slots_mask,
                       (unsigned)govq_len);
                EXPECT_TRUE(mp_rva == 0x5c9d578ULL, "dynamic anchor resolved exact 1.15.3 mp_role flag");
                EXPECT_TRUE(eval_rva == 0x166afe0ULL, "dynamic anchor resolved exact 1.15.3 eval_building_cand");
                EXPECT_TRUE(budget_rva == 9776672ULL, "dynamic anchor resolved exact 1.15.3 is_budget_healthy");
                EXPECT_TRUE(pm_rva == 23415920ULL, "dynamic anchor resolved exact 1.15.3 eval_pm_score (CAIStrategy::EvaluateProductionMethodScore)");
                EXPECT_TRUE(slots_mask == 0xFFu,
                            "CRITICAL (#64): all 4 entity-pool `.data` slots & all 4 Jomini DB singleton control blocks statically RIP-decoded");
                EXPECT_TRUE(govq_len == 1295u,
                            "CRITICAL (#87): `.pdata` dynamically resolved exact 1295-byte bounds of CAIAction_GovQueueProductionBuilding");
            }

            /* Verify out-of-the-box auto-loading & CRC32 verification of packaged `weights/v3ai_model.bin` (#113) */
            {
                fn_get_mode_t tk_get_mode = NULL;
                fn_get_tel_t  tk_get_tel  = NULL;
                fn_eval_cand_t tk_eval_oob = NULL;
                LOAD_SYM(mod, tk_get_mode, "v3ai_get_mode");
                LOAD_SYM(mod, tk_get_tel,  "v3ai_get_telemetry_summary");
                LOAD_SYM(mod, tk_eval_oob, "v3ai_eval_candidate");
                EXPECT_TRUE(tk_get_mode != NULL && tk_get_tel != NULL && tk_eval_oob != NULL,
                            "bound out-of-the-box mode & telemetry inspectors");
                if (tk_get_mode && tk_get_tel && tk_eval_oob) {
                    V3AiTelemetrySummary oob_tel;
                    memset(&oob_tel, 0, sizeof(oob_tel));
                    tk_get_tel(&oob_tel);
                    printf("  out-of-the-box config: active_mode=%d effective_mode=%d weights_loaded=%d model_type=%u crc32=0x%08x\n",
                           oob_tel.active_mode, oob_tel.effective_mode,
                           oob_tel.weights_loaded, oob_tel.weights_model_type, oob_tel.weights_crc32);
                    EXPECT_TRUE(tk_get_mode() == V3AI_MODE_NEURAL &&
                                oob_tel.active_mode == V3AI_MODE_NEURAL &&
                                oob_tel.effective_mode == V3AI_MODE_NEURAL,
                                "CRITICAL (#113): out-of-the-box default mode boots directly into NEURAL");
                    EXPECT_TRUE(oob_tel.weights_loaded == 1 &&
                                oob_tel.weights_model_type == V3AI_MODEL_GBDT_RESIDUAL &&
                                oob_tel.weights_crc32 != 0u,
                                "CRITICAL (#113): packaged weights/v3ai_model.bin (GBDT_RESIDUAL) auto-discovered & passed IEEE CRC32");
                    V3AiCandidateInput oob_in = make_baseline_candidate();
                    int32_t oob_reason = 0;
                    double oob_score = tk_eval_oob(&oob_in, &oob_reason);
                    EXPECT_TRUE(oob_score > 0.0 && oob_reason == V3AI_REASON_NEURAL_GBDT,
                                "CRITICAL (#113): out-of-the-box evaluation executes live GBDT_RESIDUAL inference");
                }
            }

            /* Hot-path 100,000-call latency benchmark WITH live mapped `engine_mp_role_ptr` active! */
            {
                fn_set_mode_t tk_set_mode = NULL;
                fn_load_ini_t tk_load_ini = NULL;
                fn_eval_cand_t tk_eval = NULL;
                LOAD_SYM(mod, tk_set_mode, "v3ai_set_mode");
                LOAD_SYM(mod, tk_load_ini, "v3ai_load_ini_text");
                LOAD_SYM(mod, tk_eval,     "v3ai_eval_candidate");
                if (tk_set_mode && tk_load_ini && tk_eval) {
                    const char *fast_ini = "[general]\nmode = planner\ntelemetry_sample_stride = 64\n";
                    tk_load_ini(fast_ini, strlen(fast_ini));
                    tk_set_mode(V3AI_MODE_PLANNER);
                    V3AiCandidateInput bench_in = make_baseline_candidate();
                    LARGE_INTEGER f0, t0, t1;
                    QueryPerformanceFrequency(&f0);
                    QueryPerformanceCounter(&t0);
                    double acc = 0.0;
                    const int kBenchIters = 100000;
                    for (int bi = 0; bi < kBenchIters; ++bi) {
                        acc += tk_eval(&bench_in, NULL);
                    }
                    QueryPerformanceCounter(&t1);
                    double total_ns = ((double)(t1.QuadPart - t0.QuadPart) * 1e9) / (double)f0.QuadPart;
                    double per_call_ns = total_ns / (double)kBenchIters;
                    printf("  100k hot-path benchmark (live mapped mp_flag): %.2f ns/call (acc=%.1f)\n",
                           per_call_ns, acc);
                    EXPECT_TRUE(per_call_ns < 400.0 && acc > 0.0,
                                "hot-path evaluation < 400 ns/call");
                }
            }

            v3mf_testkit_close();
            had_exe_mapped = 1;
        }
    } else {
        printf("[test_v3_hist_smart_ai] SKIP offline PE mapping: V3MF_VIC3_EXE not set or victoria3.exe not present\n");
    }

    /* 2. Bind C ABI Evaluation & Inference Exports */
    fn_abi_ver_t          abi_ver = NULL;
    fn_set_mode_t         set_mode = NULL;
    fn_get_mode_t         get_mode = NULL;
    fn_load_ini_t         load_ini = NULL;
    fn_load_weights_buf_t load_wbuf = NULL;
    fn_crc32_t            crc32_fn = NULL;
    fn_extract_feat_t     extract_fn = NULL;
    fn_eval_cand_t        eval_fn = NULL;
    fn_eval_batch_t       batch_fn = NULL;
    fn_get_tel_t          get_tel = NULL;
    fn_reset_tel_t        reset_tel = NULL;

    LOAD_SYM(mod, abi_ver,    "v3ai_abi_version");
    LOAD_SYM(mod, set_mode,   "v3ai_set_mode");
    LOAD_SYM(mod, get_mode,   "v3ai_get_mode");
    LOAD_SYM(mod, load_ini,   "v3ai_load_ini_text");
    LOAD_SYM(mod, load_wbuf,  "v3ai_load_weights_buffer");
    LOAD_SYM(mod, crc32_fn,   "v3ai_crc32_compute");
    LOAD_SYM(mod, extract_fn, "v3ai_extract_features");
    LOAD_SYM(mod, eval_fn,    "v3ai_eval_candidate");
    LOAD_SYM(mod, batch_fn,   "v3ai_eval_batch");
    LOAD_SYM(mod, get_tel,    "v3ai_get_telemetry_summary");
    LOAD_SYM(mod, reset_tel,  "v3ai_reset_telemetry");

    EXPECT_TRUE(abi_ver && abi_ver() == V3AI_ABI_VERSION, "v3ai_abi_version == 1");
    EXPECT_TRUE(set_mode && get_mode && load_ini && load_wbuf && crc32_fn &&
                extract_fn && eval_fn && batch_fn && get_tel && reset_tel,
                "all 11 core C ABI exports present");
    if (!eval_fn || !set_mode || !get_mode || !load_wbuf || !crc32_fn || !get_tel || !reset_tel) {
        FreeLibrary(mod);
        return 1;
    }

    /* 2b. Clausewitz First-Chance VEH + VirtualFree Dynamic Heap Stress Test (#29 / #30):
       Verify that reading from an explicit `VirtualAlloc -> VirtualFree` freed page AND reading
       from the unmapped `v3mf_testkit_close()` image raises ZERO First-Chance VEH exceptions! */
    {
        void *dyn_page = VirtualAlloc(NULL, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        EXPECT_TRUE(dyn_page != NULL, "VirtualAlloc allocated 8KB test page");
        if (dyn_page) {
            memset(dyn_page, 0x42, 8192);
            uint64_t tmp_val = 0;
            EXPECT_TRUE(v3mf_safe_mem_read(dyn_page, &tmp_val, sizeof(tmp_val)) == V3MF_OK,
                        "v3mf_safe_mem_read succeeded on live VirtualAlloc page");
            BOOL freed = VirtualFree(dyn_page, 0, MEM_RELEASE);
            EXPECT_TRUE(freed != FALSE, "VirtualFree(MEM_RELEASE) released dynamic page (simulating ECS bucket resize)");
            EXPECT_TRUE(v3mf_safe_mem_read(dyn_page, &tmp_val, sizeof(tmp_val)) != V3MF_OK,
                        "v3mf_safe_mem_read cleanly rejected freed page in kernel without user-mode fault");
        }

        fn_inv_tlb_t inv_tlb = NULL;
        LOAD_SYM(mod, inv_tlb, "v3ai_invalidate_page_cache");
        EXPECT_TRUE(inv_tlb != NULL, "exported v3ai_invalidate_page_cache");
        if (inv_tlb) inv_tlb();
        if (had_exe_mapped) {
            reset_tel();
            set_mode(V3AI_MODE_PLANNER);
            V3AiCandidateInput probe_after_unmap = make_baseline_candidate();
            int32_t unmap_reason = -1;
            double unmap_score = eval_fn(&probe_after_unmap, &unmap_reason);
            EXPECT_TRUE(unmap_score == 100.0 && unmap_reason == V3AI_REASON_MP_BYPASS,
                        "PageValidTlb + v3mf_safe_mem_read caught unmapped engine pointer Fail-Closed");
        }
        EXPECT_TRUE(g_veh_access_violations == 0,
                    "CRITICAL: ZERO First-Chance VEH 0xC0000005 exceptions raised across VirtualFree & unmap tests!");
    }

    /* Reload fresh plugin instance for standalone C ABI numerical tests */
    FreeLibrary(mod);
    mod = LoadLibraryW(wdll);
    EXPECT_TRUE(mod != NULL, "reloaded fresh DLL instance for standalone C ABI simulation tests");
    LOAD_SYM(mod, set_mode,   "v3ai_set_mode");
    LOAD_SYM(mod, get_mode,   "v3ai_get_mode");
    LOAD_SYM(mod, load_ini,   "v3ai_load_ini_text");
    LOAD_SYM(mod, load_wbuf,  "v3ai_load_weights_buffer");
    LOAD_SYM(mod, crc32_fn,   "v3ai_crc32_compute");
    LOAD_SYM(mod, extract_fn, "v3ai_extract_features");
    LOAD_SYM(mod, eval_fn,    "v3ai_eval_candidate");
    LOAD_SYM(mod, batch_fn,   "v3ai_eval_batch");
    LOAD_SYM(mod, get_tel,    "v3ai_get_telemetry_summary");
    LOAD_SYM(mod, reset_tel,  "v3ai_reset_telemetry");

    /* 3. Multiplayer Bypass & Human Player Exemption Tests */
    set_mode(V3AI_MODE_PLANNER);
    V3AiCandidateInput mp_cand = make_baseline_candidate();
    mp_cand.mp_role = 1;
    int32_t rsn = 0;
    double s_mp = eval_fn(&mp_cand, &rsn);
    EXPECT_TRUE(s_mp == 100.0 && rsn == V3AI_REASON_MP_BYPASS, "MP Client 100% bypassed");

    V3AiCandidateInput human_cand = make_baseline_candidate();
    human_cand.is_human_player = 1;
    double s_hum = eval_fn(&human_cand, &rsn);
    EXPECT_TRUE(s_hum == 100.0 && rsn == V3AI_REASON_HUMAN_EXEMPT, "Human player country exempted by default");

    /* 4. Shadow Mode Test */
    set_mode(V3AI_MODE_SHADOW);
    V3AiCandidateInput sh_cand = make_baseline_candidate();
    sh_cand.core_price_rel[V3AI_GOOD_TOOLS] = 0.65f;
    double s_sh = eval_fn(&sh_cand, &rsn);
    EXPECT_TRUE(s_sh == 100.0 && rsn == V3AI_REASON_SHADOW_OBSERVED, "Shadow mode preserves exact vanilla_score");

    /* 5. Explicit Planner Economic Smartness, Iter-2 Hollow-Port & Material-Overheating Guard Tests */
    set_mode(V3AI_MODE_PLANNER);

    /* 5a) Supply-chain bottleneck (coal + Iter-2 paper #25) */
    V3AiCandidateInput coal_mine = make_baseline_candidate();
    coal_mine.building_category = V3AI_BLDG_EXTRACTION_MINERAL;
    coal_mine.core_price_rel[V3AI_GOOD_COAL] = 0.70f;
    coal_mine.output_price_rel = 0.70f;
    coal_mine.upstream_bottleneck_relief = 0.85f;

    V3AiCandidateInput starved_motor = make_baseline_candidate();
    starved_motor.building_category = V3AI_BLDG_ADVANCED_MACHINERY;
    starved_motor.input_shortage_severity = 0.80f;
    starved_motor.upstream_bottleneck_relief = 0.0f;

    int32_t r_coal = 0, r_motor = 0;
    double s_coal  = eval_fn(&coal_mine, &r_coal);
    double s_motor = eval_fn(&starved_motor, &r_motor);
    EXPECT_TRUE(s_coal > 220.0 && s_coal > s_motor * 2.5, "Planner prioritizes upstream coal bottleneck over starved downstream factory");
    EXPECT_TRUE(r_coal == V3AI_REASON_BOTTLENECK_RELIEF, "Coal bottleneck attributed to BOTTLENECK_RELIEF");

    V3AiCandidateInput paper_mill = make_baseline_candidate();
    paper_mill.building_category = V3AI_BLDG_LIGHT_MANUFACTURING;
    paper_mill.core_price_rel[V3AI_GOOD_PAPER] = 0.56f;
    paper_mill.output_price_rel = 0.56f;
    paper_mill.upstream_bottleneck_relief = 0.0f;
    int32_t r_paper = 0;
    double s_paper = eval_fn(&paper_mill, &r_paper);
    EXPECT_TRUE(s_paper > 350.0 && r_paper == V3AI_REASON_BOTTLENECK_RELIEF,
                "Iter 2 paper bottleneck relief strongly boosts paper_mill under +56% AUS/BEL shortage");

    /* 5b) Anti-empty-factory & Iter-2 SWE 19%-occupancy hollow-port stacking veto (#20 / #27) */
    V3AiCandidateInput empty_trap = make_baseline_candidate();
    empty_trap.building_category = V3AI_BLDG_ADVANCED_MACHINERY;
    empty_trap.state_existing_empty_ratio = 0.65f;
    empty_trap.state_qualified_labor_ratio = 0.12f;
    empty_trap.state_available_labor_norm = 0.05f;
    int32_t r_empty = 0;
    double s_empty = eval_fn(&empty_trap, &r_empty);
    EXPECT_TRUE(s_empty < 45.0 && r_empty == V3AI_REASON_EMPTY_FACTORY_VETO,
                "Anti-empty-factory guard strongly dampens expansion in unqualified/empty state");

    V3AiCandidateInput hollow_port = make_baseline_candidate();
    hollow_port.building_category = V3AI_BLDG_INFRA_PORT;
    hollow_port.state_infra_balance_norm = -0.15f;
    hollow_port.state_market_access = 0.82f;
    hollow_port.state_existing_empty_ratio = 0.81f; /* 19% staffed port like SWE Svealand */
    int32_t r_hport = 0;
    double s_hport = eval_fn(&hollow_port, &r_hport);
    EXPECT_TRUE(s_hport < 40.0 && r_hport == V3AI_REASON_EMPTY_FACTORY_VETO,
                "Iter 2 hollow-port guard blocks stacking new ports when existing port is 81% empty");

    /* 5c) Infrastructure emergency on healthy railway & Iter-2 CS material shortage gate (#32) */
    V3AiCandidateInput rail_emerg = make_baseline_candidate();
    rail_emerg.building_category = V3AI_BLDG_INFRA_RAILWAY;
    rail_emerg.state_infra_balance_norm = -0.75f;
    rail_emerg.state_market_access = 0.72f;
    rail_emerg.core_price_rel[V3AI_GOOD_TRANSPORTATION] = 0.45f;
    int32_t r_rail = 0;
    double s_rail = eval_fn(&rail_emerg, &r_rail);
    EXPECT_TRUE(s_rail > 240.0 && r_rail == V3AI_REASON_INFRA_EMERGENCY,
                "Infrastructure crisis strongly boosts railway repair");

    V3AiCandidateInput healthy_cs = make_baseline_candidate();
    healthy_cs.building_category = V3AI_BLDG_CONSTRUCTION_SECTOR;
    healthy_cs.cash_reserves_ratio = 0.85f;
    healthy_cs.net_treasury_ratio = 0.12f;
    healthy_cs.output_price_rel = 0.0f;
    healthy_cs.upstream_bottleneck_relief = 0.0f;

    V3AiCandidateInput overheated_cs = healthy_cs;
    overheated_cs.core_price_rel[V3AI_GOOD_IRON] = 0.55f; /* Iron starving at +55% */
    double s_cs_ok  = eval_fn(&healthy_cs, NULL);
    double s_cs_hot = eval_fn(&overheated_cs, NULL);
    EXPECT_TRUE(s_cs_hot < 60.0 && s_cs_hot < s_cs_ok * 0.5,
                "Iter 2 material-shortage gate dampens construction_sector expansion when iron is +55%");

    /* 5d) Fiscal deficit safety valve */
    V3AiCandidateInput debt_const = make_baseline_candidate();
    debt_const.building_category = V3AI_BLDG_CONSTRUCTION_SECTOR;
    debt_const.scaled_debt_ratio = 0.88f;
    debt_const.interest_to_income_ratio = 0.35f;
    debt_const.net_treasury_ratio = -0.25f;
    int32_t r_debt = 0;
    double s_debt = eval_fn(&debt_const, &r_debt);
    EXPECT_TRUE(s_debt < 55.0 && r_debt == V3AI_REASON_DEBT_SAFETY_VALVE,
                "Debt safety valve suppresses construction sector bloat during fiscal crisis");

    /* 5e) Historical Plausibility (Zero TAG cheat) */
    V3AiCandidateInput feudal_adv = make_baseline_candidate();
    feudal_adv.building_category = V3AI_BLDG_ADVANCED_MACHINERY;
    feudal_adv.econ_law_code = V3AI_ECON_TRADITIONALISM;
    feudal_adv.land_law_code = V3AI_LAND_SERFDOM;
    feudal_adv.literacy_rate = 0.12f;
    feudal_adv.gov_ig_mask   = V3AI_IG_LANDOWNERS;

    V3AiCandidateInput modern_adv = feudal_adv;
    modern_adv.econ_law_code = V3AI_ECON_LAISSEZ_FAIRE;
    modern_adv.land_law_code = V3AI_LAND_COMMERCIALIZED_AGRI;
    modern_adv.literacy_rate = 0.68f;
    modern_adv.gov_ig_mask   = V3AI_IG_INDUSTRIALISTS;

    double s_feudal_adv = eval_fn(&feudal_adv, NULL);
    double s_modern_adv = eval_fn(&modern_adv, NULL);
    printf("  historical divergence (advanced machinery): feudal/serfdom=%.2f vs modern/laissez=%.2f\n",
           s_feudal_adv, s_modern_adv);
    EXPECT_TRUE(s_modern_adv > s_feudal_adv * 4.0,
                "Institutional & literacy state naturally differentiates industrial propensity >4x without TAG hardcoding");

    /* 5f) Deflation/Loss Circuit-Breaker vs Staple SoL Shortage Response */
    V3AiCandidateInput glut_steel = make_baseline_candidate();
    glut_steel.building_category = V3AI_BLDG_HEAVY_INDUSTRY;
    glut_steel.econ_law_code = V3AI_ECON_LAISSEZ_FAIRE;
    glut_steel.literacy_rate = 0.72f;
    glut_steel.output_price_rel = -0.45f;
    glut_steel.expected_roi = -0.10f;
    glut_steel.upstream_bottleneck_relief = 0.0f;
    int32_t r_glut = 0;
    double s_glut = eval_fn(&glut_steel, &r_glut);
    EXPECT_TRUE(s_glut < 20.0 && r_glut == V3AI_REASON_EMPTY_FACTORY_VETO,
                "Deflation/loss circuit-breaker crushes oversupplied negative-ROI factory (<0.20x)");

    V3AiCandidateInput staple_farm = make_baseline_candidate();
    staple_farm.building_category = V3AI_BLDG_AGRICULTURE_RURAL;
    staple_farm.output_price_rel = 0.48f;
    staple_farm.expected_roi = 0.75f;
    staple_farm.state_local_resource_potential = 0.80f;
    double s_staple = eval_fn(&staple_farm, NULL);
    EXPECT_TRUE(s_staple > 300.0,
                "Staple SoL response strongly boosts profitable food/textile expansion under shortage");

    /* 6. Pure C++20/SSE2 MLP & GBDT Binary Weights + CRC32 Corruption Fallback Test */
    {
        set_mode(V3AI_MODE_NEURAL);
        EXPECT_TRUE(get_mode() == V3AI_MODE_PLANNER, "Neural mode without loaded weights safely falls back to planner");

        const uint32_t F = V3AI_FEATURE_DIM;
        const uint32_t H1 = 8u;
        const uint32_t H2 = 4u;
        const size_t n_floats = (size_t)H1 * F + H1 + (size_t)H2 * H1 + H2 + H2 + 1u;
        uint8_t mlp_blob[sizeof(V3AiWeightsHeader) + 1024 * sizeof(float)];
        memset(mlp_blob, 0, sizeof(mlp_blob));

        float *pf = (float *)(mlp_blob + sizeof(V3AiWeightsHeader));
        pf[0 * F + 0] = 1.0f;
        pf[0 * F + 3] = 1.0f;
        float *b1 = pf + H1 * F;
        b1[0] = 0.15f;
        float *w2 = b1 + H1;
        w2[0 * H1 + 0] = 2.0f;
        float *b2 = w2 + H2 * H1;
        b2[0] = 0.10f;
        float *w3 = b2 + H2;
        w3[0] = 0.5f;
        float *b3 = w3 + H2;
        b3[0] = 0.70f;

        V3AiWeightsHeader hdr;
        memset(&hdr, 0, sizeof(hdr));
        memcpy(hdr.magic, "V3AI", 4);
        hdr.version        = 1u;
        hdr.model_type     = V3AI_MODEL_MLP;
        hdr.feature_dim    = F;
        hdr.layer_sizes[0] = H1;
        hdr.layer_sizes[1] = H2;
        hdr.layer_sizes[2] = 1u;
        hdr.layer_sizes[3] = 0u;
        hdr.payload_bytes  = (uint32_t)(n_floats * sizeof(float));
        hdr.payload_crc32  = crc32_fn(pf, hdr.payload_bytes);
        hdr.output_scale   = 1.0f;
        hdr.output_bias    = 0.0f;
        memcpy(mlp_blob, &hdr, sizeof(hdr));

        int wrc = load_wbuf(mlp_blob, sizeof(V3AiWeightsHeader) + hdr.payload_bytes);
        EXPECT_TRUE(wrc == V3MF_OK, "Loaded valid SSE2 MLP binary weights");
        EXPECT_TRUE(get_mode() == V3AI_MODE_NEURAL, "Effective mode promoted to NEURAL once valid CRC32 weights loaded");

        V3AiCandidateInput base_in = make_baseline_candidate();
        int32_t r_mlp = 0;
        double s_mlp = eval_fn(&base_in, &r_mlp);
        printf("  SSE2 MLP output score = %.6f (expected 175.000000)\n", s_mlp);
        EXPECT_TRUE(fabs(s_mlp - 175.0) < 1e-3 && r_mlp == V3AI_REASON_NEURAL_MLP,
                    "SSE2 MLP forward pass matches analytical ground truth (1.75 * 100.0 = 175.0)");

        mlp_blob[sizeof(V3AiWeightsHeader) + 4] ^= 0x5Au;
        int bad_rc = load_wbuf(mlp_blob, sizeof(V3AiWeightsHeader) + hdr.payload_bytes);
        EXPECT_TRUE(bad_rc != V3MF_OK, "CRC32 corruption rejected Fail-Closed");
        EXPECT_TRUE(get_mode() == V3AI_MODE_PLANNER, "Corrupted weights automatically fell back to PLANNER");

        uint8_t gbdt_blob[sizeof(V3AiWeightsHeader) + 6 * sizeof(V3AiGbdtNode)];
        memset(gbdt_blob, 0, sizeof(gbdt_blob));
        V3AiGbdtNode *nodes = (V3AiGbdtNode *)(gbdt_blob + sizeof(V3AiWeightsHeader));
        nodes[0].feature_idx = 0; nodes[0].left_child = 1; nodes[0].right_child = 2; nodes[0].is_leaf = 0; nodes[0].threshold_or_value = 0.50f;
        nodes[1].is_leaf = 1; nodes[1].threshold_or_value = 0.80f;
        nodes[2].is_leaf = 1; nodes[2].threshold_or_value = 1.30f;
        nodes[3].feature_idx = 10; nodes[3].left_child = 1; nodes[3].right_child = 2; nodes[3].is_leaf = 0; nodes[3].threshold_or_value = 0.60f;
        nodes[4].is_leaf = 1; nodes[4].threshold_or_value = 0.25f;
        nodes[5].is_leaf = 1; nodes[5].threshold_or_value = 0.55f;

        memset(&hdr, 0, sizeof(hdr));
        memcpy(hdr.magic, "V3AI", 4);
        hdr.version        = 1u;
        hdr.model_type     = V3AI_MODEL_GBDT;
        hdr.feature_dim    = F;
        hdr.layer_sizes[0] = 2u;
        hdr.layer_sizes[1] = 3u;
        hdr.payload_bytes  = (uint32_t)(6u * sizeof(V3AiGbdtNode));
        hdr.payload_crc32  = crc32_fn(nodes, hdr.payload_bytes);
        hdr.output_scale   = 1.0f;
        hdr.output_bias    = 0.0f;
        memcpy(gbdt_blob, &hdr, sizeof(hdr));

        int grc = load_wbuf(gbdt_blob, sizeof(gbdt_blob));
        EXPECT_TRUE(grc == V3MF_OK, "Loaded valid GBDT binary weights");
        int32_t r_gbdt = 0;
        double s_gbdt = eval_fn(&base_in, &r_gbdt);
        printf("  GBDT output score = %.6f (expected 155.000000)\n", s_gbdt);
        EXPECT_TRUE(fabs(s_gbdt - 155.0) < 1e-3 && r_gbdt == V3AI_REASON_NEURAL_GBDT,
                    "GBDT ensemble traversal matches ground truth ((1.30 + 0.25) * 100 = 155.0)");

        /* One batch must keep its model while another thread publishes many generations. */
        {
            enum { N = 8192 };
            static V3AiCandidateInput inputs[N];
            static double scores[N];
            static int32_t reasons[N];
            for (int i = 0; i < N; ++i) inputs[i] = base_in;
            uint8_t modified[sizeof(gbdt_blob)];
            memcpy(modified, gbdt_blob, sizeof(modified));
            hdr.output_bias = 0.20f;
            memcpy(modified, &hdr, sizeof(hdr));
            ModelReload ctx = {load_wbuf, gbdt_blob, modified, sizeof(gbdt_blob)};
            HANDLE writer = CreateThread(NULL, 0, reload_models, &ctx, 0, NULL);
            EXPECT_TRUE(writer != NULL, "start concurrent model reloads");
            if (writer) {
                int consistent = 1;
                do {
                    if (batch_fn(inputs, N, scores, reasons) != V3MF_OK ||
                        !(fabs(scores[0] - 155.0) < 1e-3 || fabs(scores[0] - 175.0) < 1e-3))
                        consistent = 0;
                    for (int i = 0; i < N; ++i) {
                        if (scores[i] != scores[0] || reasons[i] != V3AI_REASON_NEURAL_GBDT)
                            consistent = 0;
                    }
                } while (WaitForSingleObject(writer, 0) == WAIT_TIMEOUT);
                DWORD rc = 1;
                EXPECT_TRUE(GetExitCodeThread(writer, &rc) && rc == 0, "reload during batch succeeds");
                CloseHandle(writer);
                EXPECT_TRUE(consistent, "a batch keeps one complete model across concurrent ring wraps");
                EXPECT_TRUE(fabs(eval_fn(&base_in, &r_gbdt) - 175.0) < 1e-3 && r_gbdt == V3AI_REASON_NEURAL_GBDT,
                            "the next evaluation sees the final published model");
            }
        }

        /* Also verify the packaged champion `weights/v3ai_model.bin` (6,016 B GBDT_RESIDUAL) directly via C ABI */
        const char *pkg_wpath = find_packaged_weights_bin();
        EXPECT_TRUE(pkg_wpath != NULL, "located packaged weights/v3ai_model.bin on disk");
        if (pkg_wpath) {
            FILE *wfp = fopen(pkg_wpath, "rb");
            EXPECT_TRUE(wfp != NULL, "opened packaged weights/v3ai_model.bin");
            if (wfp) {
                uint8_t pkg_buf[16384];
                size_t pkg_len = fread(pkg_buf, 1, sizeof(pkg_buf), wfp);
                fclose(wfp);
                EXPECT_TRUE(pkg_len == 6016u, "packaged weights/v3ai_model.bin exact size == 6016 bytes");
                EXPECT_TRUE(load_wbuf(pkg_buf, pkg_len) == V3MF_OK,
                            "packaged champion GBDT_RESIDUAL weights passed IEEE CRC32 & finite bounds validation");
                set_mode(V3AI_MODE_NEURAL);
                int32_t r_pkg = 0;
                double s_pkg = eval_fn(&base_in, &r_pkg);
                EXPECT_TRUE(s_pkg > 0.0 && r_pkg == V3AI_REASON_NEURAL_GBDT,
                            "packaged champion GBDT_RESIDUAL weights executed live C ABI residual inference");
            }
        }
    }

    /* 7. Generational 8-Slot Ring Rotation Test */
    for (int gen = 0; gen < 12; ++gen) {
        char ini_buf[256];
        snprintf(ini_buf, sizeof(ini_buf),
                 "[general]\nmode = planner\ntelemetry_sample_stride = 1\n[planner]\nroi_weight = %.2f\n",
                 1.00f + 0.05f * (float)gen);
        int irc = load_ini(ini_buf, strlen(ini_buf));
        EXPECT_TRUE(irc == V3MF_OK, "8-slot generational ring hot-reload succeeded");
    }

    V3AiTelemetrySummary tel;
    get_tel(&tel);
    EXPECT_TRUE(tel.total_calls >= 10, "telemetry recorded evaluation calls");

    /* 8. Anti-Degenerate Telemetry Distribution & Process Exit Quiescence Test (#60 / #63 / #68 / #69) */
    {
        reset_tel();
        set_mode(V3AI_MODE_PLANNER);
        for (int k = 0; k < 200; ++k) {
            V3AiCandidateInput c_new = make_baseline_candidate();
            /* Simulate healthy new first-level candidates (`existing_empty == 0.0f`, `labor_norm ~ 0.60f`) */
            c_new.state_existing_empty_ratio = 0.0f;
            c_new.state_available_labor_norm = 0.45f + 0.002f * (float)(k % 100);
            c_new.building_category = (uint16_t)(1 + (k % 7));
            if ((k % 4) == 0) {
                c_new.core_price_rel[V3AI_GOOD_IRON] = 0.42f;
                c_new.output_price_rel = 0.42f;
                c_new.upstream_bottleneck_relief = 0.55f;
            }
            (void)eval_fn(&c_new, NULL);
        }
        V3AiTelemetrySummary dist_tel;
        get_tel(&dist_tel);
        EXPECT_TRUE(dist_tel.total_calls == 200 && dist_tel.empty_factory_vetoes < 20 && dist_tel.bottleneck_boosts >= 30,
                    "CRITICAL (#68/#69): non-degenerate multiplier distribution on new first-level buildings (veto << 85%, bottleneck_boosts active)");

        fn_int_void_t pm_self_test = NULL;
        LOAD_SYM(mod, pm_self_test, "v3ai_run_pm_self_test");
        EXPECT_TRUE(pm_self_test != NULL, "exported v3ai_run_pm_self_test Phase 3 PM end-to-end verifier");
        if (pm_self_test) {
            int pm_rc = pm_self_test();
            printf("  Phase 3 PM 9-stage self-test result: rc=%d\n", pm_rc);
            EXPECT_TRUE(pm_rc == V3MF_OK,
                        "CRITICAL (#94/#96/#97): Phase 3 PM catalog rebuild, tooltip/INT64_MIN isolation, post-switch shock, qual guard, sign-monotonicity & hot-toggle all passed");
        }

        fn_sim_exit_t sim_exit = NULL;
        LOAD_SYM(mod, sim_exit, "v3ai_simulate_process_exit");
        EXPECT_TRUE(sim_exit != NULL, "exported v3ai_simulate_process_exit lifecycle test hook");
        if (sim_exit) {
            EXPECT_TRUE(sim_exit(0) == V3MF_OK,
                        "V3MF_EVENT_PROCESS_EXIT cleanly quiesced all plugin hooks (shutting_down == 1)");
        }
    }

    EXPECT_TRUE(g_veh_access_violations == 0, "Zero First-Chance VEH exceptions across entire test suite");
    printf("[test_v3_hist_smart_ai] Telemetry summary: calls=%llu avg_call_ns=%llu veh_faults=%ld\n",
           (unsigned long long)tel.total_calls,
           (unsigned long long)tel.avg_call_ns,
           (long)g_veh_access_violations);

    BOOL unloaded_ok = FreeLibrary(mod);
    EXPECT_TRUE(unloaded_ok != FALSE && g_veh_access_violations == 0,
                "clean FreeLibrary unload after V3MF_EVENT_PROCESS_EXIT with 0 faults");
    if (veh_handle) RemoveVectoredExceptionHandler(veh_handle);

    if (g_failures > 0) {
        fprintf(stderr, "[test_v3_hist_smart_ai] FAILED: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("[test_v3_hist_smart_ai] PASS: %d/%d checks passed!\n", g_checks, g_checks);
    return 0;
}
