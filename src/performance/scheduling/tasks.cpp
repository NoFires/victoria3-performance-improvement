#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "queue.hpp"
#include "../../framework/src/hook_registry.h"
#include "features.hpp"
#include "task_selection.hpp"
#include "session_reset.hpp"
#include "join_transfer.hpp"
#include "../../shared/diag_log.hpp"
#include "../diag/infra_sync_fix.hpp"
#include "../diag/load_crash_guard.hpp"
#include "../diag/log_filter.hpp"
#include "../diag/mp_gui_diag.hpp"
#include "../memory/oos_checksum_fast.hpp"
#include "../memory/low_mem_gfx.hpp"
#include "../memory/shader_reflect_mini.hpp"
#include "../memory/font_map_ro.hpp"
#include "../memory/particle_pages.hpp"
#include "../memory/vfs_neg_cache.hpp"
#include "../memory/gui_anim_pool.hpp"
#include "../memory/mi_worker_collect.hpp"
#include "../memory/debug_mesh_skip.hpp"
#include "../memory/token_lookup_fast.hpp"
#include "../memory/gfx_driver_opt.hpp"
#include "../map/state_adjacency.hpp"
#include "../map/border_scratch.hpp"
#include "../memory/stream_save.hpp"
#include "../economy/building_eval_fast.hpp"
#include "../economy/employment_soa_fast.hpp"
#include "../economy/invest_priority_fast.hpp"
#include "../economy/invest_eval_fast.hpp"
#include "../economy/eval_goods.hpp"
#include "../economy/invest_stage2_fast.hpp"
#include "../economy/post_cmd_refresh_fast.hpp"
#include "../economy/state_trades_soa.hpp"
#include "../population/pop_aux_fast.hpp"
#include "../population/pop_rewrite_fast.hpp"
#include "../gui/mob_opt_cache.hpp"
#include "../ai/action_runtime_fast.hpp"
#include "../ai/ai_a39_fast.hpp"
#include "../ai/mob_ai_fast.hpp"
#include "../ai/formation_astar_fast.hpp"
#include "../ai/navy_ai_prep_fast.hpp"
#include "multicore_boost.hpp"
#include "../wait/policy.hpp"
#ifdef V3_PROFILE
#include "../diag/formation_trace.hpp"
#include "../diag/frame_telemetry.hpp"
#include "../diag/seed_trace.hpp"
#include "../economy/employment_runtime.hpp"
#include "../profiling/schedule_trace.hpp"
#endif

bool prepare_save(unsigned char*, unsigned);
void save_stats(unsigned long long*);
namespace v3::growth {
bool prepare(unsigned char*, uint64_t);
void stats(unsigned long long*);
void modifier_stats(unsigned long long*);
void price_stats(unsigned long long*);
void construction_stats(unsigned long long*);
#ifdef V3_PROFILE
unsigned long long schedule_changes() noexcept;
#endif
}
namespace v3::pace {
bool prepare(unsigned char*, uint64_t, const V3PerfRenderingV1*);
bool prepare(unsigned char*, uint64_t, const V3PerfRenderingV1&);
void stats(unsigned long long*);
unsigned long long fast_skip_count() noexcept;
}
namespace v3::ai {
bool prepare(unsigned char*, uint64_t, bool);
void stats(unsigned long long*);
}
namespace v3::astar_fast {
bool prepare(unsigned char*, uint64_t);
void stats(unsigned long long*);
}
namespace v3::pop_fast {
bool prepare(unsigned char*, uint64_t);
void stats(unsigned long long*);
}
namespace v3::employment_commit_fast {
bool prepare(unsigned char*, bool);
}
namespace v3::migration {
bool prepare(unsigned char*, uint64_t, bool);
void activate_lookup();
unsigned long long direct_lookup_count() noexcept;
void stats(unsigned long long*);
}
namespace v3::migration_commit {
bool prepare(unsigned char*, bool);
void stats(unsigned long long*);
#ifdef V3_PROFILE
unsigned long long sort_batches() noexcept;
unsigned long long skipped_rows() noexcept;
unsigned long long schedule_skips() noexcept;
unsigned long long schedule_reuses() noexcept;
#endif
}
namespace v3::state_trades_fast {
bool prepare(unsigned char*, bool);
void stats(unsigned long long*);
#ifdef V3_PROFILE
bool prepare_review(unsigned char*, std::uint64_t, bool);
std::size_t review_summary(char*, std::size_t);
std::size_t p1_summary(char*, std::size_t);
#endif
}
namespace v3::map_opt {
bool prepare(unsigned char*, uint64_t);
void stats(unsigned long long*);
}
namespace v3::marker_diff {
bool prepare(unsigned char*, uint64_t);
void stats(unsigned long long*);
}
namespace v3::gui_cache {
bool prepare(unsigned char*, uint64_t);
void stats(unsigned long long*);
}
namespace v3::gui_update_fast {
bool prepare(unsigned char*, bool);
void stats(unsigned long long*);
}
namespace v3::cnpm_fast {
bool prepare(unsigned char*, bool);
void stats(unsigned long long*);
#ifdef V3_PROFILE
void init_schedule(std::uint64_t, bool, std::uint64_t);
void init_schedule(std::uint64_t, bool);
bool schedule_tracing() noexcept;
std::size_t pool_summary(char*, std::size_t);
void filter_stats(unsigned long long*) noexcept;
#endif
}
namespace v3::market_delta_fast {
bool prepare(unsigned char*, bool);
void stats(unsigned long long*);
#ifdef V3_PROFILE
unsigned long long schedule_changes() noexcept;
void sparse_stats(unsigned long long*) noexcept;
void incremental_stats(unsigned long long*) noexcept;
#endif
}
namespace v3::goods_price_fast {
bool prepare(unsigned char*, bool);
}
namespace v3::supply_astar_fast {
#ifdef V3_PROFILE
unsigned long long schedule_reuses() noexcept;
#endif
bool ensure_updateai_scope(unsigned char*);
bool prepare(unsigned char*, bool);
void stats(unsigned long long*);
}
namespace v3::pop_set_fast {
bool prepare(unsigned char*, bool);
void stats(unsigned long long*);
#ifdef V3_PROFILE
void index_stats(unsigned long long*) noexcept;
#endif
}
namespace v3::queue_eval_fast {
bool prepare(unsigned char*, bool);
void stats(unsigned long long*);
}
#include "../ai/mp_unlock.hpp"
#include "../memory/join_deflate.hpp"
#include "../ai/ship_queue_batch_fast.hpp"
#ifndef V3_PROFILE
#include "../diag/region_order.hpp"
#else
#include "../ai/updateai_commit_probe.hpp"
namespace v3::weekly {
bool prepare(unsigned char*, uint64_t, uint64_t);
bool prepare(unsigned char*, uint64_t);
bool active() noexcept;
}
bool prepare_profile(unsigned char*, unsigned);
bool prepare_search(unsigned char*, unsigned);
void search_stats(unsigned long long*);
bool prepare_opt_probe(unsigned char*, uint64_t);
namespace v3::wall_profile {
bool prepare(unsigned char*, bool, bool, uint64_t);
}
namespace v3::dependency_join {
bool prepare(unsigned char*);
void stats(unsigned long long*) noexcept;
}
#endif
extern "C" BOOL WINAPI V3OpenTaskPool();
extern "C" void* WINAPI V3TakeTask(void*, size_t, unsigned);
extern "C" BOOL WINAPI V3ReturnTask(void*, void*);
extern "C" size_t WINAPI V3TaskPoolBytes();
extern "C" void v3_task_batch_begin(const unsigned char* image) noexcept;
extern "C" void v3_task_batch_commit() noexcept;
extern "C" void v3_task_batch_rollback_prepared() noexcept;
extern "C" MH_STATUS v3_task_batch_enable_all(MH_STATUS* out_rollback, MH_STATUS* out_retry) noexcept;

namespace {
struct TaskBatchGuard {
    bool active = true;
    explicit TaskBatchGuard(const unsigned char* image) noexcept { v3_task_batch_begin(image); }
    TaskBatchGuard(const TaskBatchGuard&) = delete;
    TaskBatchGuard& operator=(const TaskBatchGuard&) = delete;
    MH_STATUS enable_all(MH_STATUS& rollback, MH_STATUS& retry) noexcept {
        active = false;
        return v3_task_batch_enable_all(&rollback, &retry);
    }
    ~TaskBatchGuard() noexcept {
        if (active) v3_task_batch_rollback_prepared();
    }
};
using NotifyBatch = void (WINAPI*)(unsigned char*, int);
using SignalSlot = void (WINAPI*)(v3::WaitSlot*);
NotifyBatch original;
SignalSlot signal_slot;
unsigned policy;
std::atomic<unsigned long long> calls{}, signals{}, large_batches{}, waits{};
v3::wait::Policy wait_policy{};
using Alloc = void* (WINAPI*)(void*, size_t, unsigned);
using Free = void (WINAPI*)(void*, void*);
Alloc allocate_original;
Free free_original;
std::atomic<bool> pool_active{};
std::atomic<unsigned> active_extensions{};
#ifndef V3_PROFILE
std::atomic<bool> rel_non_mem_mode{};
#endif

void* WINAPI allocate_task(void* owner, size_t size, unsigned alignment) {
    if (pool_active.load(std::memory_order_acquire))
        if (auto p = V3TakeTask(owner, size, alignment)) return p;
    return allocate_original(owner, size, alignment);
}

void WINAPI free_task(void* owner, void* ptr) {
    if (!V3ReturnTask(owner, ptr)) free_original(owner, ptr);
}

bool prepare_pool(unsigned char* image) {
    const unsigned char alloc[] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,
        0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20,0x41,0x56,0x48,0x83,0xec,0x30,0x45,0x8b,0xf0,
        0x48,0x8b,0xf2,0x48,0x8b,0xf9};
    const unsigned char release[] = {0x48,0x85,0xd2,0x0f,0x84,0xc4,0,0,0,0x48,0x89,0x5c,
        0x24,0x10,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xf9,0x48,0x89};
    auto methods = reinterpret_cast<void**>(image + 0x4b30798);
    if (methods[0] != image + 0x3e22c40 || methods[1] != image + 0x3e22d80 ||
        std::memcmp(methods[0], alloc, sizeof(alloc)) ||
        std::memcmp(methods[1], release, sizeof(release)) || !V3OpenTaskPool()) return false;
    // Until all entry points are in place every allocation follows the stock path.
    return MH_CreateHook(methods[1], reinterpret_cast<void*>(free_task),
                         reinterpret_cast<void**>(&free_original)) == MH_OK &&
           MH_CreateHook(methods[0], reinterpret_cast<void*>(allocate_task),
                         reinterpret_cast<void**>(&allocate_original)) == MH_OK;
}

template<bool record>
void WINAPI wait_one(void* handle) {
    if constexpr (record) waits.fetch_add(1, std::memory_order_relaxed);
#ifdef V3_PROFILE
    if (v3::schedule_trace::enabled)
        return v3::schedule_trace::wait([&] { v3::wait::wait_task(handle, wait_policy); },
                                        v3::schedule_trace::now);
#endif
    v3::wait::wait_task(handle, wait_policy);
}

void WINAPI notify_batch(unsigned char* queue, int requested) {
    const int count = __atomic_load_n(reinterpret_cast<int*>(queue + 0x18), __ATOMIC_ACQUIRE);
    auto slots = *reinterpret_cast<v3::WaitSlot**>(queue);
    if (!slots || count <= 0 || requested <= 0) return original(queue, requested);
    calls.fetch_add(1, std::memory_order_relaxed);
    if (requested >= count) large_batches.fetch_add(1, std::memory_order_relaxed);
    if (policy == 1) return original(queue, requested);
    const v3::Batch batch{slots, count};
    unsigned sent = 0;
    const auto wake = [&](v3::WaitSlot* slot) {
        signal_slot(slot);
        ++sent;
    };
    auto ring = *reinterpret_cast<unsigned char**>(queue + 0x298);
    if (policy == 3 && ring) {
        const auto written = __atomic_load_n(reinterpret_cast<unsigned*>(ring + 0x80), __ATOMIC_ACQUIRE);
        const auto read = __atomic_load_n(reinterpret_cast<unsigned*>(ring + 0xc0), __ATOMIC_ACQUIRE);
        batch.notify_pending(requested, static_cast<int>(written - read), wake);
    } else {
        batch.notify(requested, wake);
    }
    signals.fetch_add(sent, std::memory_order_relaxed);
}
void log_task_fail(const char* reason, uint64_t mode, int mh_status = 0, DWORD error = GetLastError(),
                   MH_STATUS rollback = MH_OK, MH_STATUS retry = MH_OK) {
    char details[256]{};
    char extra[96]{};
    if (rollback != MH_OK) {
        std::snprintf(extra, sizeof(extra), "rollback_status=%d\nrollback_retry_status=%d\n",
                      static_cast<int>(rollback), static_cast<int>(retry));
    }
    std::snprintf(details, sizeof(details), "mode=%llu\nmh_status=%d\n%s",
                  static_cast<unsigned long long>(mode), mh_status, extra);
    v3::diag::append_error_log(v3::diag::default_log_dir_from_exe(),
                               "v3start_tasks", reason, error, details);
}

bool env_is_one(const char* name) noexcept {
    char v[8]{};
    const DWORD len = GetEnvironmentVariableA(name, v, sizeof(v));
    return len == 1u && v[0] == '1';
}

std::size_t pe_image_size(const unsigned char* image) noexcept {
    if (!image) return 0u;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0x10000) {
        return 0u;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0u;
    return static_cast<std::size_t>(nt->OptionalHeader.SizeOfImage);
}

template <typename Fn>
void append_summary_block(char* buf, std::size_t cap, std::size_t& n, Fn&& fn) {
    if (!buf || n >= cap) return;
    const std::size_t prev = n;
    if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
        buf[n++] = '\n';
        buf[n] = '\0';
    }
    const std::size_t added = fn(buf + n, cap - n);
    if (added == 0 && n != prev) {
        n = prev;
        buf[n] = '\0';
    } else {
        n += added;
    }
}
} // namespace

// Called once by the verified 1.15.3 host, outside DllMain. No changes to worker
// creation, task execution, shutdown broadcast, simulation callbacks or mod APIs.
bool V3StartTasks(uint64_t mode, bool record, v3::TaskSelection selected) {
    namespace feature = v3::feature;
    if (!feature::valid(mode) || mode == feature::memory_only) {
        log_task_fail("invalid_mode", mode);
        return FALSE;
    }
    auto image = reinterpret_cast<unsigned char*>(GetModuleHandleW(L"victoria3.exe"));
    if (!image) {
        log_task_fail("missing_exe_module", mode);
        return FALSE;
    }
    const unsigned char batch_prologue[] = {
        0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x56,0x48,
        0x83,0xec,0x20,0x8b,0x41,0x18,0x48,0x8b,0xf1,0x8b,0xea,0x90};
    const unsigned char slot_prologue[] = {
        0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9,0xe8,0x16,0x21,
        0x5f,0x00,0x85,0xc0,0x75,0x4d,0x81,0x7b,0x4c,0xff,0xff,0xff,0x7f};
    const unsigned char wait_prologue[] = {
        0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0x59,0x18,0x48,0x85,
        0xdb,0x74,0x73,0x8b,0x43,0x60,0x83,0xf8,0x02,0x74,0x6b,0x33};
    auto entry = image + 0x3e1f510;
    auto wait_entry = image + 0x237d440;
    const unsigned low_mode = static_cast<unsigned>(mode);
    policy = low_mode & static_cast<unsigned>(feature::batch);
    if (policy && (std::memcmp(entry, batch_prologue, sizeof(batch_prologue)) ||
        std::memcmp(image + 0x3e1f700, slot_prologue, sizeof(slot_prologue)))) {
        log_task_fail("batch_signature_mismatch", mode);
        return FALSE;
    }
    const bool use_wait = (mode & (feature::wait | feature::quick_wait)) != 0;
    if (use_wait && !selected.simulation) return false;
    const auto waiter = record ? wait_one<true> : wait_one<false>;
    if (use_wait && std::memcmp(wait_entry, wait_prologue, sizeof(wait_prologue))) {
        log_task_fail("wait_signature_mismatch", mode);
        return FALSE;
    }
    signal_slot = reinterpret_cast<SignalSlot>(image + 0x3e1f700);
    const MH_STATUS init_st = MH_Initialize();
    if (init_st != MH_OK && init_st != MH_ERROR_ALREADY_INITIALIZED) {
        log_task_fail("mh_init_failed", mode, static_cast<int>(init_st));
        return FALSE;
    }
    TaskBatchGuard batch_guard(image);
    if (use_wait) {
        const auto& policy = *selected.simulation;
        wait_policy = {policy.wait_rounds, policy.wait_cap, policy.pause_ns};
    }
    const char* failed_module = nullptr;
    MH_STATUS hook_st = MH_OK;
    const bool player = selected.simulation && selected.simulation->player_paths;
    [[maybe_unused]] const uint64_t requested_mode = selected.requested ? selected.requested : mode;
    bool reset_sessions = player || (!record && (selected.rendering || selected.memory)) || (mode & feature::mp_resync_guard) != 0;
#ifdef V3_PROFILE
    if (selected.simulation && selected.diagnostics)
        v3::cnpm_fast::init_schedule(mode, record, requested_mode);
    v3::schedule_trace::enabled = v3::cnpm_fast::schedule_tracing();
    reset_sessions |= v3::schedule_trace::enabled;
#endif
    if (!v3::session_reset::prepare(image, reset_sessions))
        failed_module = "prepare_mp_resync_guard";
#ifdef V3_PROFILE
    if (selected.diagnostics && !failed_module && record &&
        !v3::weekly::prepare(image, mode, requested_mode))
        failed_module = "prepare_weekly";
    if (selected.simulation) v3::mp_unlock::init(mode, record && selected.diagnostics);
    if (selected.simulation && !failed_module && !v3::employment_runtime::prepare(image, mode, record != FALSE))
        failed_module = "prepare_employment_candidates";
    if (!failed_module && feature::combined_schedule() && !v3::dependency_join::prepare(image))
        failed_module = "prepare_dependency_join";
    if (selected.diagnostics && !failed_module && !prepare_search(image, low_mode)) failed_module = "prepare_search";
    if (!failed_module && (mode & feature::timing) && !prepare_profile(image, low_mode)) failed_module = "prepare_profile";
    if (!failed_module && (mode & feature::opt_probe) && !prepare_opt_probe(image, mode)) failed_module = "prepare_opt_probe";
    const bool hook_inner_stages =
        (mode & (feature::state_trades_fast | feature::migration_commit_fast |
                 feature::cnpm_fast)) == 0;
    // The window already owns the task and tick sites. It accepts only
    // the default mask and excludes schedule and manual profiling experiments.
    if (selected.diagnostics && !failed_module && !v3::weekly::active() &&
        !v3::wall_profile::prepare(image, (mode & feature::wall_profile) != 0,
                                   hook_inner_stages, mode))
        failed_module = "prepare_wall_profile";
#endif
    if (selected.memory && !failed_module && !prepare_save(image, low_mode)) failed_module = "prepare_save";
    if (!failed_module && (mode & feature::pool) && !prepare_pool(image)) failed_module = "prepare_pool";
    if (selected.simulation && !failed_module && !v3::growth::prepare(image, mode)) failed_module = "prepare_growth";
    if (!failed_module && !v3::pace::prepare(image, mode, selected.rendering)) failed_module = "prepare_pace";
    if (selected.rendering && !failed_module && !v3::map_opt::prepare(image, mode)) failed_module = "prepare_map_opt";
    if (selected.rendering && !failed_module && !v3::marker_diff::prepare(image, mode)) failed_module = "prepare_marker_diff";
    if (selected.rendering && !failed_module && !v3::gui_cache::prepare(image, mode)) failed_module = "prepare_gui_cache";
    if (selected.rendering && !failed_module && !v3::mob_opt_cache::prepare(image, (mode & feature::military_gui_cache) != 0))
        failed_module = "prepare_mob_opt_cache";
    if (selected.simulation && !failed_module && !v3::ai::prepare(image, mode, record)) failed_module = "prepare_ai";
    if (selected.simulation && !failed_module && !v3::astar_fast::prepare(image, mode)) failed_module = "prepare_astar_fast";
    if (selected.simulation && !failed_module && !v3::pop_fast::prepare(image, mode)) failed_module = "prepare_pop_fast";
    if (selected.simulation && !failed_module && !v3::employment_commit_fast::prepare(image, (mode & feature::pop_qual_fast) != 0))
        failed_module = "prepare_employment_commit_fast";
#ifdef V3_PROFILE
    // Guard 0xbbd2d0 against double-hooking with employment_runtime or timing stages.cpp.
    const bool emp_soa_enable =
        (mode & feature::pop_qual_fast) != 0 &&
        (mode & feature::timing) == 0 &&
        v3::employment_runtime::option.load(std::memory_order_acquire) == 0u;
#else
    const bool emp_soa_enable = (mode & feature::pop_qual_fast) != 0;
#endif
    if (selected.simulation && !failed_module && !v3::employment_soa_fast::prepare(image, emp_soa_enable))
        failed_module = "prepare_employment_soa_fast";
    if (!failed_module && (mode & (feature::migration | feature::copy_slots | feature::migration_direct_lookup)) &&
        !v3::migration::prepare(image, mode, record)) failed_module = "prepare_migration";
    if (selected.simulation && !failed_module && !v3::migration_commit::prepare(image, (mode & feature::migration_commit_fast) != 0))
        failed_module = "prepare_migration_commit";
    if (selected.simulation && !failed_module && !v3::state_trades_fast::prepare(image, (mode & feature::state_trades_fast) != 0))
        failed_module = "prepare_state_trades_fast";
#ifdef V3_PROFILE
    const bool allow_da5a40_hook = (mode & feature::wall_profile) == 0;
#else
    constexpr bool allow_da5a40_hook = true;
#endif
    if (selected.simulation && !failed_module &&
        !v3::state_trades_soa::prepare(image, (mode & feature::state_trades_fast) != 0,
                                       allow_da5a40_hook))
        failed_module = "prepare_state_trades_soa";
#ifdef V3_PROFILE
    if (selected.diagnostics && selected.simulation && !failed_module && !v3::state_trades_fast::prepare_review(image, mode, record != FALSE))
        failed_module = "prepare_trade_review";
#endif
    if (selected.rendering && !failed_module && !v3::gui_update_fast::prepare(image, (mode & feature::gui_update_skip) != 0))
        failed_module = "prepare_gui_update_fast";
    if (selected.simulation && !failed_module && !v3::cnpm_fast::prepare(image, (mode & feature::cnpm_fast) != 0))
        failed_module = "prepare_cnpm_fast";
    if (selected.simulation && !failed_module && !v3::market_delta_fast::prepare(image, (mode & feature::market_delta_fast) != 0))
        failed_module = "prepare_market_delta_fast";
    if (selected.simulation && !failed_module && !v3::goods_price_fast::prepare(image, (mode & feature::market_delta_fast) != 0))
        failed_module = "prepare_goods_price_fast";
    if (!failed_module && ((mode & feature::supply_astar_fast)
#ifdef V3_PROFILE
                           || v3::mp_unlock::probe_enabled()
#endif
                           ) &&
        !v3::supply_astar_fast::ensure_updateai_scope(image))
        failed_module = "ensure_updateai_scope";
    if (selected.simulation && !failed_module && !v3::supply_astar_fast::prepare(image, (mode & feature::supply_astar_fast) != 0))
        failed_module = "prepare_supply_astar_fast";
#ifdef V3_PROFILE
    const unsigned extensions = v3::mp_unlock::mask();
#else
    const unsigned extensions = player ? v3::mp_unlock::kUnlockShipQueueBatch | v3::mp_unlock::kUnlockJoinCombat : 0;
    if (!failed_module && player && !v3::join_deflate::prepare_rebuild(image))
        failed_module = "prepare_join_rebuild";
    if (!failed_module && player) {
        v3::region_order::prepare(image, true);
        if (!v3::region_order::enabled.load()) failed_module = "prepare_region_order";
    }
#endif
    if (!failed_module && (extensions & v3::mp_unlock::kUnlockShipQueueBatch) &&
        !v3::ship_queue_batch_fast::prepare(image, true))
        failed_module = "prepare_ship_queue_batch_fast";
#ifdef V3_PROFILE
    if (!failed_module && v3::mp_unlock::probe_enabled() &&
        !v3::updateai_commit_probe::prepare(image, true))
        failed_module = "prepare_updateai_commit_probe";
#endif
    if (selected.simulation && !failed_module && !v3::pop_set_fast::prepare(image, (mode & feature::pop_set_fast) != 0))
        failed_module = "prepare_pop_set_fast";
    if (selected.simulation && !failed_module && !v3::queue_eval_fast::prepare(image, (mode & feature::queue_eval_fast) != 0))
        failed_module = "prepare_queue_eval_fast";
    if (selected.simulation && !failed_module &&
        !v3::invest_priority_fast::prepare(
            image, (mode & feature::queue_eval_fast) != 0 && (mode & feature::wall_profile) == 0))
        failed_module = "prepare_invest_priority_fast";
    if (selected.simulation && !failed_module &&
        !v3::invest_eval_fast::prepare(
            image, (mode & feature::queue_eval_fast) != 0 && (mode & feature::wall_profile) == 0))
        failed_module = "prepare_invest_eval_fast";
    // Diagnostic builds use the parent entry for valuation and wall profiling.
    if (!failed_module && player && !v3::eval_goods::prepare(image))
        log_task_fail("eval_goods_skipped", mode);
#ifdef V3_PROFILE
    const bool mcb_combined = v3::feature::combined_schedule();
    const bool mcb_allow_split = !mcb_combined;
    const bool mcb_allow_park = !(mcb_combined || (mode & feature::search) != 0);
#else
    constexpr bool mcb_allow_split = true;
    constexpr bool mcb_allow_park = true;
#endif
    const bool mi_collect_ready =
        selected.memory && !failed_module && v3::mi_worker_collect::prepare(image, true);
    if (selected.simulation && mi_collect_ready && mcb_allow_park)
        v3::multicore_boost::set_park_idle_hook(&v3::mi_worker_collect::on_worker_park);
    if (selected.simulation && !failed_module &&
        !v3::multicore_boost::prepare(image, true,
                                      mcb_allow_split, mcb_allow_park))
        failed_module = "prepare_multicore_boost";
    if (!failed_module && policy &&
        (hook_st = MH_CreateHook(entry, reinterpret_cast<void*>(notify_batch),
                                 reinterpret_cast<void**>(&original))) != MH_OK)
        failed_module = "hook_notify_batch";
    if (!failed_module && use_wait &&
        (hook_st = MH_CreateHook(wait_entry, reinterpret_cast<void*>(waiter),
                                 nullptr)) != MH_OK)
        failed_module = "hook_wait_task";
    if (failed_module) {
        log_task_fail(failed_module, mode, static_cast<int>(hook_st));
        return FALSE;
    }
    // M1 probes are optional unless an experiment depends on their observer slots.
    [[maybe_unused]] const auto mask = selected.simulation ? v3::mp_gui_diag::prepare(image, mode, player) : 0u;
#ifdef V3_PROFILE
    // Weekly valuation::candidate validates native return addresses into 0x167f6b0.
    const bool stage2_allow_weekly = !v3::weekly::active();
#else
    constexpr bool stage2_allow_weekly = true;
#endif
    const bool mp_hooked_167 = v3::mp_gui_diag::is_167fca0_hooked();
    const bool stage2_eligible =
        (mode & feature::queue_eval_fast) != 0 &&
        (mode & (feature::timing | feature::wall_profile)) == 0 &&
        stage2_allow_weekly;
    if (selected.simulation && !v3::invest_stage2_fast::prepare(
            image, stage2_eligible, !mp_hooked_167, mp_hooked_167)) {
        log_task_fail("prepare_invest_stage2_fast", mode);
        return FALSE;
    }
    if (mp_hooked_167 && v3::invest_stage2_fast::is_hooked()) {
        v3::mp_gui_diag::set_inv_score_167_delegate(&v3::invest_stage2_fast::dispatch);
    }
#ifdef V3_PROFILE
    if (v3::weekly::active() && !v3::mp_gui_diag::is_167fca0_hooked()) {
        log_task_fail("prepare_weekly_score", mode);
        return FALSE;
    }
    const bool formation_hooked_token =
        v3::formation_trace::enabled.load(std::memory_order_acquire) != 0;
#else
    constexpr bool formation_hooked_token = false;
#endif
    if (selected.simulation && !v3::oos_checksum_fast::prepare(image, true, formation_hooked_token)) {
        log_task_fail("prepare_oos_checksum_fast", mode);
        return FALSE;
    }
#ifdef V3_PROFILE
    const bool exec_hooked =
        (mode & feature::timing) != 0 || (mode & feature::wall_profile) != 0 ||
        v3::schedule_trace::enabled || v3::weekly::active() || v3::mp_gui_diag::week_tasks_enabled(mode);
    if (selected.diagnostics && !v3::seed_trace::prepare(image, !exec_hooked)) {
        log_task_fail("prepare_seed_trace", mode);
        return FALSE;
    }
    const bool join_with_deflate = (mode & feature::mp_join_fast) != 0;
#else
    constexpr bool join_with_deflate = false;
#endif
    if (selected.simulation &&
        !v3::join_transfer::prepare(image, mask, join_with_deflate)) {
        log_task_fail("prepare_join_transfer", mode);
        return FALSE;
    }
    if (selected.memory && !v3::low_mem_gfx::prepare(image, true, selected.rendering && (mode & feature::smart_pace))) {
        log_task_fail("prepare_low_mem_gfx", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::load_crash_guard::prepare(image, true)) {
        log_task_fail("prepare_load_crash_guard", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::building_eval_fast::prepare(image, true)) {
        log_task_fail("prepare_building_eval_fast", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::formation_astar_fast::prepare(image, true)) {
        log_task_fail("prepare_formation_astar_fast", mode);
        return FALSE;
    }
    // Must verify 0x167e0f0 prologue before navy_ai_prep_fast installs the single hook.
    if (selected.simulation && !v3::action_runtime_fast::prepare(image, true, false)) {
        log_task_fail("prepare_action_runtime_fast", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::navy_ai_prep_fast::prepare(image, true)) {
        log_task_fail("prepare_navy_ai_prep_fast", mode);
        return FALSE;
    }
    if (selected.rendering && !v3::shader_reflect_mini::prepare(image, true)) {
        log_task_fail("prepare_shader_reflect_mini", mode);
        return FALSE;
    }
    if (selected.memory && !v3::font_map_ro::prepare(image, v3::low_mem_gfx::active())) {
        log_task_fail("prepare_font_map_ro", mode);
        return FALSE;
    }
#ifdef V3_PROFILE
    const bool stream_hook_zip = (mode & feature::mp_join_fast) == 0;
#else
    constexpr bool stream_hook_zip = true;
#endif
    if (selected.memory && !v3::stream_save::prepare(image, (mode & feature::compact_save) != 0, stream_hook_zip)) {
        log_task_fail("prepare_stream_save", mode);
        return FALSE;
    }
    if (selected.memory && !v3::vfs_neg_cache::prepare(image, true)) {
        log_task_fail("prepare_vfs_neg_cache", mode);
        return FALSE;
    }
    if (selected.memory && !v3::gui_anim_pool::prepare(image, pe_image_size(image), true)) {
        log_task_fail("prepare_gui_anim_pool", mode);
        return FALSE;
    }
    if (selected.rendering && !v3::debug_mesh_skip::prepare(image, true)) {
        log_task_fail("prepare_debug_mesh_skip", mode);
        return FALSE;
    }
    if (selected.memory && !v3::token_lookup_fast::prepare(image, true)) {
        log_task_fail("prepare_token_lookup_fast", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::log_filter::prepare(image, !record || env_is_one("V3PERF_LOG_FILTER"))) {
        log_task_fail("prepare_log_filter", mode);
        return FALSE;
    }
#ifdef V3_PROFILE
    const bool allow_no_wall = (mode & feature::wall_profile) == 0;
    const bool allow_no_timing_wall = (mode & (feature::timing | feature::wall_profile)) == 0;
#else
    constexpr bool allow_no_wall = true;
    constexpr bool allow_no_timing_wall = true;
#endif
    if (selected.simulation && !v3::ai_a39_fast::prepare(image, true,
                                  allow_no_wall, allow_no_wall)) {
        log_task_fail("prepare_ai_a39_fast", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::mob_ai_fast::prepare(image, true)) {
        log_task_fail("prepare_mob_ai_fast", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::post_cmd_refresh_fast::prepare(image, true,
                                            allow_no_timing_wall, allow_no_wall)) {
        log_task_fail("prepare_post_cmd_refresh_fast", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::pop_rewrite_fast::prepare(image, (mode & feature::pop_qual_fast) != 0,
                                       allow_no_timing_wall)) {
        log_task_fail("prepare_pop_rewrite_fast", mode);
        return FALSE;
    }
    if (selected.simulation && !v3::pop_aux_fast::prepare(image, (mode & feature::pop_qual_fast) != 0, allow_no_wall)) {
        log_task_fail("prepare_pop_aux_fast", mode);
        return FALSE;
    }
    if (v3::low_mem_gfx::active()) {
        v3::particle::prepare(image);
        if (selected.rendering) {
            v3::state_adjacency::prepare(image);
            v3::border_scratch::prepare(image);
        }
    }
#ifdef V3_PROFILE
    if (selected.diagnostics) v3::frame_telemetry::prepare(image, mode);
#endif
    if (policy) v3_hook_counter(entry, "task.batches", []() -> uint64_t {
        return calls.load(std::memory_order_relaxed);
    });
    if (use_wait && record) v3_hook_counter(wait_entry, "task.waits", []() -> uint64_t {
        return waits.load(std::memory_order_relaxed);
    });
    MH_STATUS rollback = MH_OK;
    MH_STATUS retry = MH_OK;
    const MH_STATUS enable_st = batch_guard.enable_all(rollback, retry);
    if (enable_st != MH_OK) {
        const DWORD error = GetLastError();
        log_task_fail("mh_enable_failed", mode, static_cast<int>(enable_st), error, rollback, retry);
        return FALSE;
    }
    // This optional IAT change is outside MinHook's rollback.
    if (selected.rendering && !v3::gfx_driver_opt::prepare(image, true))
        log_task_fail("prepare_gfx_driver_opt", mode);
    if (selected.memory) v3::particle::activate();
    // Install separately so an incompatible infrastructure hook cannot disable the core batch.
    if (selected.simulation && !v3::infra_sync_fix::install(image, true))
        log_task_fail("infra_sync_fix_skipped", mode);
    active_extensions.store(extensions, std::memory_order_release);
#ifndef V3_PROFILE
    rel_non_mem_mode.store(selected.simulation != nullptr && mode != feature::memory_only,
                           std::memory_order_release);
#endif
    if (selected.simulation) v3::migration::activate_lookup();
    if (mode & feature::pool) pool_active.store(true, std::memory_order_release);
    return TRUE;
}

extern "C" __declspec(dllexport) void WINAPI V3TaskStats(unsigned long long* out) {
    out[0] = calls.load(std::memory_order_relaxed);
    out[1] = signals.load(std::memory_order_relaxed);
    out[2] = large_batches.load(std::memory_order_relaxed);
    if (!policy) save_stats(out);
    out[3] = waits.load(std::memory_order_relaxed);
    out[4] = wait_policy.cap;
    out[5] = V3TaskPoolBytes();
    v3::growth::stats(out + 6);
    v3::migration::stats(out + 10);
    v3::growth::modifier_stats(out + 14);
    v3::growth::price_stats(out + 16);
#ifdef V3_PROFILE
    if (!v3::feature::combined_schedule()) search_stats(out + 16);
#endif
}

extern "C" __declspec(dllexport) void WINAPI V3ExtraStats(unsigned long long* out) {
    v3::pace::stats(out);
    v3::growth::construction_stats(out + 4);
    v3::ai::stats(out + 5);
    out[6] = v3::pace::fast_skip_count();
    unsigned long long map_s[4]{};
    v3::map_opt::stats(map_s);
    out[7] = map_s[0] + map_s[1] + map_s[2];
    out[8] = map_s[3];
    unsigned long long marker_s[1]{};
    v3::marker_diff::stats(marker_s);
    out[9] = marker_s[0];
    unsigned long long gui_s[3]{};
    v3::gui_cache::stats(gui_s);
    out[10] = gui_s[0];
    out[11] = gui_s[1];
    v3::astar_fast::stats(out + 12);
    v3::pop_fast::stats(out + 14);
    out[15] = v3::migration::direct_lookup_count();
    v3::state_trades_fast::stats(out + 16);
    v3::migration_commit::stats(out + 18);
    v3::gui_update_fast::stats(out + 22);
    v3::cnpm_fast::stats(out + 24);
    v3::market_delta_fast::stats(out + 26);
    v3::supply_astar_fast::stats(out + 30);
    v3::pop_set_fast::stats(out + 34);
    v3::queue_eval_fast::stats(out + 38);
}

extern "C" __declspec(dllexport) size_t WINAPI V3FormatDiagSummary(char* buf, size_t cap, BOOL reset_window) {
    if (!buf || !cap) return 0;
    const auto unlock = active_extensions.load(std::memory_order_acquire);
    const bool ship_hook = (unlock & v3::mp_unlock::kUnlockShipQueueBatch) != 0;
    int wrote = std::snprintf(buf, cap, "[diag_mp_unlock] mask=0x%x ship_hook=%u\n",
                              unlock, static_cast<unsigned>(ship_hook));
    if (wrote < 0 || static_cast<size_t>(wrote) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    size_t n = static_cast<size_t>(wrote);
    if (unlock & v3::mp_unlock::kUnlockJoinCombat) {
        unsigned long long counts[4]{};
        v3::join_deflate::combat_stats(counts);
        wrote = std::snprintf(buf + n, cap - n, "[diag_join_combat] main=%llu other=%llu fallback=%llu cold=%llu\n",
                              counts[0], counts[1], counts[2], counts[3]);
        if (wrote < 0 || static_cast<size_t>(wrote) >= cap - n) {
            buf[n] = '\0';
            return n;
        }
        n += static_cast<size_t>(wrote);
    }
    if (ship_hook) {
        unsigned long long sq_stats[3]{}, sq_pass[2]{};
        v3::ship_queue_batch_fast::stats(sq_stats);
        v3::ship_queue_batch_fast::pass_stats(sq_pass);
#ifdef V3_PROFILE
        unsigned long long sq_time[2]{};
        v3::ship_queue_batch_fast::timing_stats(sq_time);
        wrote = std::snprintf(
            buf + n, cap - n,
            "[ship_queue_batch] hits=%llu misses=%llu fallbacks=%llu d51800_ms=%.3f scalar_ms=%.3f queue_passes=%llu prefix_items=%llu\n",
            sq_stats[0], sq_stats[1], sq_stats[2],
            static_cast<double>(sq_time[0]) / 1000.0,
            static_cast<double>(sq_time[1]) / 1000.0, sq_pass[0], sq_pass[1]);
#else
        wrote = std::snprintf(buf + n, cap - n,
            "[ship_queue_batch] hits=%llu misses=%llu fallbacks=%llu queue_passes=%llu prefix_items=%llu\n",
            sq_stats[0], sq_stats[1], sq_stats[2], sq_pass[0], sq_pass[1]);
#endif
        if (wrote < 0 || static_cast<size_t>(wrote) >= cap - n) {
            buf[n] = '\0';
            return n;
        }
        n += static_cast<size_t>(wrote);
    }
#ifndef V3_PROFILE
    if (unlock) n += v3::region_order::summary(buf + n, cap - n);
    if constexpr (v3::eval_goods::mode != v3::eval_goods::Mode::off)
        n += v3::eval_goods::summary(buf + n, cap - n);
#else
    n += v3::cnpm_fast::pool_summary(buf + n, cap - n);
    n += v3::employment_runtime::summary(buf + n, cap - n);
    n += v3::state_trades_fast::review_summary(buf + n, cap - n);
    n += v3::state_trades_fast::p1_summary(buf + n, cap - n);
    n += v3::invest_priority_fast::summary(buf + n, cap - n);
    n += v3::invest_eval_fast::summary(buf + n, cap - n);
    n += v3::schedule_trace::format(buf + n, cap - n);
    unsigned long long indices[5]{}, filter[4]{};
    v3::pop_set_fast::index_stats(indices);
    v3::cnpm_fast::filter_stats(filter);
    wrote = std::snprintf(buf + n, cap - n,
        "[diag_migration] parallel_sorts=%llu skipped_rows=%llu\n"
        "[diag_pop_index] rows=%llu slot_bytes=%llu builds=%llu edits=%llu alloc_fallbacks=%llu\n"
        "[diag_cnpm_filter] calls=%llu borrowed_rows=%llu copied_rows=%llu alloc_fallbacks=%llu\n",
        v3::migration_commit::sort_batches(), v3::migration_commit::skipped_rows(),
        indices[0], indices[1], indices[2], indices[3], indices[4],
        filter[0], filter[1], filter[2], filter[3]);
    if (wrote < 0 || static_cast<size_t>(wrote) >= cap - n) {
        buf[n] = '\0';
        return n;
    }
    n += static_cast<size_t>(wrote);
    if (v3::feature::combined_schedule()) {
        unsigned long long search[3]{}, sparse[4]{}, incremental[5]{}, groups[4]{};
        search_stats(search);
        v3::market_delta_fast::sparse_stats(sparse);
        v3::market_delta_fast::incremental_stats(incremental);
        v3::dependency_join::stats(groups);
        wrote = std::snprintf(buf + n, cap - n,
            "[diag_schedule] range_changes=%llu sorted_skips=%llu empty_retries=%llu "
            "order_reuses=%llu direct_prices=%llu sparse_zero=%llu sparse_one=%llu "
            "sparse_many=%llu equal_limits=%llu supply_reuses=%llu "
            "history_batches=%llu weight_reuses=%llu norm_reuses=%llu renormalized=%llu oversized=%llu "
            "paired_groups=%llu sibling_claims=%llu ready_groups=%llu ready_handles=%llu\n",
            v3::growth::schedule_changes(), v3::migration_commit::schedule_skips(), search[0],
            v3::migration_commit::schedule_reuses(), v3::market_delta_fast::schedule_changes(),
            sparse[0], sparse[1], sparse[2], sparse[3], v3::supply_astar_fast::schedule_reuses(),
            incremental[0], incremental[1], incremental[2], incremental[3], incremental[4],
            groups[0], groups[1], groups[2], groups[3]);
        if (wrote < 0 || static_cast<size_t>(wrote) >= cap - n) {
            buf[n] = '\0';
            return n;
        }
        n += static_cast<size_t>(wrote);
    }
#endif
    n += v3::mp_gui_diag::format_summary(buf + n, cap - n, reset_window != FALSE);
#ifndef V3_PROFILE
    if (buf && n < cap) {
        const auto env_on = [](const char* name) noexcept -> unsigned {
            char v[8]{};
            const DWORD len = GetEnvironmentVariableA(name, v, sizeof(v));
            return !(len == 1u && v[0] == '0');
        };
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const auto sr = v3::shader_reflect_mini::stats();
        const auto fr = v3::font_map_ro::stats();
        const unsigned lm = v3::low_mem_gfx::active() ? 1u : 0u;
        const unsigned non_mem = rel_non_mem_mode.load(std::memory_order_acquire) ? 1u : 0u;
        const int added = std::snprintf(
            buf + n, cap - n,
            "[diag_mp_modules] infra_fix=%u oos_fast=%u/%u/%u "
            "form_astar_cfg=%u navy_prep_cfg=%u bldg_eval_cfg=%u "
            "load_guard=%u/%llu low_mem=%u shader_mini=%llu/%llu font_ro=%llu/%llu\n",
            v3::infra_sync_fix::g_enabled.load(std::memory_order_relaxed) ? 1u : 0u,
            v3::oos_checksum_fast::g_enabled.load(std::memory_order_relaxed) ? 1u : 0u,
            v3::oos_checksum_fast::g_tok_hooked.load(std::memory_order_relaxed) ? 1u : 0u,
            v3::oos_checksum_fast::g_fl_hooked.load(std::memory_order_relaxed) ? 1u : 0u,
            (non_mem && env_on("V3PERF_FORMATION_ASTAR_FAST")) ? 1u : 0u,
            (non_mem && env_on("V3PERF_NAVY_AI_PREP_FAST")) ? 1u : 0u,
            (non_mem && env_on("V3PERF_BUILDING_EVAL_FAST")) ? 1u : 0u,
            v3::load_crash_guard::hooked() ? 1u : 0u,
            v3::load_crash_guard::guarded_count(),
            lm,
            static_cast<unsigned long long>(sr.replaced),
            static_cast<unsigned long long>(sr.unexpected_slots),
            static_cast<unsigned long long>(fr.mapped),
            static_cast<unsigned long long>(fr.fallbacks));
        if (added <= 0 || static_cast<std::size_t>(added) >= cap - n) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += static_cast<std::size_t>(added);
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::multicore_boost::format_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::low_mem_gfx::format_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::join_transfer::net_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::invest_eval_fast::summary_compact(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::state_trades_soa::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::employment_soa_fast::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    append_summary_block(buf, cap, n, v3::invest_stage2_fast::summary_compact);
    append_summary_block(buf, cap, n, v3::vfs_neg_cache::summary);
    append_summary_block(buf, cap, n, v3::gui_anim_pool::summary);
    append_summary_block(buf, cap, n, v3::mi_worker_collect::summary);
    append_summary_block(buf, cap, n, v3::debug_mesh_skip::format_summary);
    append_summary_block(buf, cap, n, v3::token_lookup_fast::summary);
    append_summary_block(buf, cap, n, v3::log_filter::summary);
    append_summary_block(buf, cap, n, v3::gfx_driver_opt::summary);
    append_summary_block(buf, cap, n, v3::ai_a39_fast::summary);
    append_summary_block(buf, cap, n, v3::mob_ai_fast::summary);
    append_summary_block(buf, cap, n, v3::mob_opt_cache::summary);
    append_summary_block(buf, cap, n, v3::post_cmd_refresh_fast::summary);
    append_summary_block(buf, cap, n, v3::pop_rewrite_fast::summary_compact);
    append_summary_block(buf, cap, n, v3::pop_aux_fast::format_summary);
#endif
#ifdef V3_PROFILE
    if (buf && n < cap && v3::mp_unlock::has_activity()) {
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        n += v3::mp_unlock::format_summary(buf + n, cap - n);
    }
    if (buf && n < cap && v3::updateai_commit_probe::has_activity()) {
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        n += v3::updateai_commit_probe::format_summary(buf + n, cap - n);
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::oos_checksum_fast::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::infra_sync_fix::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::join_transfer::net_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::building_eval_fast::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::formation_astar_fast::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::navy_ai_prep_fast::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::action_runtime_fast::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::state_trades_soa::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::employment_soa_fast::summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::seed_trace::dump_recent(buf + n, cap - n, 32, true);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::multicore_boost::format_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::low_mem_gfx::format_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        unsigned long long ss[6]{};
        v3::stream_save::stats(ss);
        const int ss_w = std::snprintf(
            buf + n, cap - n,
            "[stream_save] saves_streamed=%llu fallbacks=%llu segs_freed=%llu "
            "bytes_streamed=%llu peak_bytes_saved=%llu seek_fails=%llu\n",
            ss[0], ss[1], ss[2], ss[3], ss[4], ss[5]);
        if (ss_w <= 0 || static_cast<std::size_t>(ss_w) >= cap - n) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += static_cast<std::size_t>(ss_w);
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::shader_reflect_mini::format_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::font_map_ro::format_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    if (buf && n < cap) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        const std::size_t added = v3::load_crash_guard::format_summary(buf + n, cap - n);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
    append_summary_block(buf, cap, n, v3::invest_stage2_fast::summary);
    append_summary_block(buf, cap, n, v3::vfs_neg_cache::summary);
    append_summary_block(buf, cap, n, v3::gui_anim_pool::summary);
    append_summary_block(buf, cap, n, v3::mi_worker_collect::summary);
    append_summary_block(buf, cap, n, v3::debug_mesh_skip::format_summary);
    append_summary_block(buf, cap, n, v3::token_lookup_fast::summary);
    append_summary_block(buf, cap, n, v3::log_filter::summary);
    append_summary_block(buf, cap, n, v3::gfx_driver_opt::summary);
    append_summary_block(buf, cap, n, v3::ai_a39_fast::summary);
    append_summary_block(buf, cap, n, v3::mob_ai_fast::summary);
    append_summary_block(buf, cap, n, v3::mob_opt_cache::summary);
    append_summary_block(buf, cap, n, v3::post_cmd_refresh_fast::summary);
    append_summary_block(buf, cap, n, v3::pop_rewrite_fast::summary);
    append_summary_block(buf, cap, n, v3::pop_aux_fast::format_summary);
    if (buf && n < cap && v3::frame_telemetry::enabled()) {
        const std::size_t prev = n;
        if (n > 0 && buf[n - 1] != '\n' && n + 1 < cap) {
            buf[n++] = '\n';
            buf[n] = '\0';
        }
        unsigned long long mc[3]{};
        v3::gui_cache::stats(mc);
        const std::size_t added =
            v3::frame_telemetry::format_summary(buf + n, cap - n, mc[0], mc[1], mc[2]);
        if (added == 0 && n != prev) {
            n = prev;
            buf[n] = '\0';
        } else {
            n += added;
        }
    }
#endif
    return n;
}

extern "C" __declspec(dllexport) BOOL WINAPI V3HasPendingDiagAlert() {
    return v3::mp_gui_diag::has_pending_alert() ? TRUE : FALSE;
}
