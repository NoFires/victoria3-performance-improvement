// Offline integration tests for official plugin selection closure, cross-plugin
// decoupling, player_paths preservation, gfx_driver_opt hook_registry + rollback,
// infra_sync_fix/infra_parallel rollback, V3_PROFILE access-hook conflict degrade,
// and diag_log host mirroring + 4 MiB rotation.
//
// Build (Release):
//   g++ -std=c++20 -O2 -Wall -Wextra -DV3_TASK_QUEUE -Ithird_party/minhook/include
//       tests/official_selection_test.cpp src/performance/memory/gfx_driver_opt.cpp
//       src/performance/scheduling/pace.cpp src/performance/memory/low_mem_gfx.cpp
//       src/performance/diag/mp_gui_diag.cpp .local/hook_registry.o -luser32
//       -o .local/official_selection_test.exe
// Build (TaskTiming / V3_PROFILE):
//   add -DV3_PROFILE src/performance/diag/frame_telemetry.cpp src/performance/profiling/stages.cpp
//       src/performance/profiling/weekly.cpp src/performance/population/cnpm_fast.cpp -lcrypt32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "../src/framework/include/v3mf.h"
#include "../src/framework/sdk/v3mf_performance.h"
#include "../src/framework/src/hook_registry.h"
#include "../src/shared/diag_log.hpp"
#include "../src/performance/diag/runtime_diag.hpp"
#include "../src/performance/scheduling/features.hpp"
#include "../src/performance/scheduling/mp_state.hpp"
#include "../src/performance/scheduling/task_selection.hpp"
#include "../src/performance/scheduling/pace.hpp"
#include "../src/performance/memory/gfx_driver_opt.hpp"
#include "../src/performance/memory/low_mem_gfx.hpp"
#include "../src/performance/diag/infra_sync_fix.hpp"
#include "../src/performance/diag/mp_gui_diag.hpp"
#include "../src/performance/diag/auto_resync.hpp"
#include "../src/performance/economy/queue_eval_fast.hpp"
#ifdef V3_PROFILE
#include "../src/performance/diag/frame_telemetry.hpp"
#include "../src/performance/profiling/wall_profile.hpp"
#include "../src/performance/profiling/weekly_cost.hpp"
#include "../src/performance/profiling/valuation.hpp"
#include "../src/performance/profiling/wave3.hpp"
#endif

// ---- Lightweight stubs for external modules referenced by linked production units ----
namespace v3::join_transfer {
bool active() noexcept { return false; }
std::size_t summary(char*, std::size_t) noexcept { return 0; }
}
namespace v3::queue_eval_fast {
void diag_snapshot(QevDiagSnapshot& out) noexcept { out = {}; }
std::uint64_t qev_0918_qpc_total() noexcept { return 0; }
}

#ifdef V3_PROFILE
bool prepare_ai(unsigned char*, unsigned) { return true; }
void record_stage(int, int, long long, long long) {}
unsigned stages_access_hooks_skipped() noexcept;
bool prepare_stages_access_hooks(unsigned char*);
namespace v3::pop_set_fast {
void stats(unsigned long long* out) {
    if (out) std::memset(out, 0, sizeof(unsigned long long) * 4);
}
}
namespace v3::opt_probe {
void on_yield_enter(uintptr_t, unsigned char, unsigned char) noexcept {}
void on_yield_after(uintptr_t, unsigned char) noexcept {}
}
namespace v3::wall_profile {
std::atomic<bool> active{false};
bool score_profile = false;
long long record_graphics_enter() noexcept { return 0; }
void record_graphics_exit(long long) noexcept {}
long long record_command_enter() noexcept { return 0; }
void record_command_exit(unsigned, int, long long) noexcept {}
void record_poll_advance(long long) noexcept {}
void record_poll_no_advance(bool, bool) noexcept {}
void record_yield_begin_enter(uintptr_t, unsigned char, unsigned char) noexcept {}
void record_yield_begin_exit(uintptr_t, unsigned char) noexcept {}
long long record_map_enter() noexcept { return 0; }
void record_map_exit(long long) noexcept {}
}
namespace v3::weekly {
bool prepare(unsigned char*, uint64_t, uint64_t);
bool prepare(unsigned char*, uint64_t);
bool active() noexcept;
}
namespace v3::cnpm_fast {
void init_schedule(std::uint64_t, bool, std::uint64_t);
void init_schedule(std::uint64_t, bool);
bool schedule_tracing() noexcept;
}
namespace v3::valuation {
bool prepare(unsigned char*, int, int, long long) { return true; }
bool write(FILE*) { return true; }
void enter(void*) noexcept {}
void leave() noexcept {}
}
#endif

// ---- Deterministic MinHook recorder/mock ----
namespace mh_mock {
struct Call {
    enum Kind { Create, Enable, Disable, Remove } kind;
    void* target;
};
std::vector<Call> log;
std::vector<void*> created;
void* fail_create_target = nullptr;
void* fail_enable_target = nullptr;
void* fail_disable_target = nullptr;
MH_STATUS fail_create_status = MH_ERROR_UNSUPPORTED_FUNCTION;
MH_STATUS disable_status = MH_OK;

void reset() {
    log.clear();
    created.clear();
    fail_create_target = nullptr;
    fail_enable_target = nullptr;
    fail_disable_target = nullptr;
    fail_create_status = MH_ERROR_UNSUPPORTED_FUNCTION;
    disable_status = MH_OK;
}

bool was_created(const void* target) {
    return std::find(created.begin(), created.end(), target) != created.end();
}
} // namespace mh_mock

static void WINAPI dummy_trampoline() {}

extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID target, LPVOID, LPVOID* original) {
    mh_mock::log.push_back({mh_mock::Call::Create, target});
    if (mh_mock::fail_create_target && target == mh_mock::fail_create_target) {
        return mh_mock::fail_create_status;
    }
    if (original) *original = reinterpret_cast<LPVOID>(&dummy_trampoline);
    mh_mock::created.push_back(target);
    return MH_OK;
}

extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID target) {
    mh_mock::log.push_back({mh_mock::Call::Enable, target});
    if (mh_mock::fail_enable_target && target == mh_mock::fail_enable_target) {
        return MH_ERROR_MEMORY_PROTECT;
    }
    return MH_OK;
}

extern "C" MH_STATUS WINAPI MH_DisableHook(LPVOID target) {
    mh_mock::log.push_back({mh_mock::Call::Disable, target});
    if (mh_mock::fail_disable_target && target == mh_mock::fail_disable_target) {
        return MH_ERROR_MEMORY_PROTECT;
    }
    return mh_mock::disable_status;
}

extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID target) {
    mh_mock::log.push_back({mh_mock::Call::Remove, target});
    return MH_OK;
}

namespace {

void test_mp_state_single_source() {
    assert(v3::mp_state::role_relaxed(nullptr) == UINT8_MAX);
    assert(v3::mp_state::role_acquire(nullptr) == UINT8_MAX);
    assert(v3::mp_state::flag_alt_relaxed(nullptr) == UINT8_MAX);
    assert(!v3::mp_state::is_singleplayer(nullptr));

    std::vector<unsigned char> img(v3::mp_state::kRvaMpFlagAlt + 16u, 0u);
    assert(v3::mp_state::role_relaxed(img.data()) == 0u);
    assert(v3::mp_state::role_acquire(img.data()) == 0u);
    assert(v3::mp_state::flag_alt_relaxed(img.data()) == 0u);
    assert(v3::mp_state::is_singleplayer(img.data()));

    img[v3::mp_state::kRvaMpRole] = 2u;
    assert(v3::mp_state::role_relaxed(img.data()) == 2u);
    assert(v3::mp_state::role_acquire(img.data()) == 2u);
    assert(v3::mp_state::flag_alt_relaxed(img.data()) == 0u);
    assert(!v3::mp_state::is_singleplayer(img.data()));

    img[v3::mp_state::kRvaMpRole] = 0u;
    img[v3::mp_state::kRvaMpFlagAlt + 2u] = 0x80u;
    assert(v3::mp_state::role_relaxed(img.data()) == 0u);
    assert(v3::mp_state::flag_alt_relaxed(img.data()) == 1u);
    assert(!v3::mp_state::is_singleplayer(img.data()));
}

void test_sanitize_subset_exhaustive() {
    using namespace v3::feature;
    const uint64_t plugin_masks[4] = {
        detail::kMaskMemory,
        detail::kMaskSimulation,
        detail::kMaskRendering,
        detail::kMaskDiagnostics,
    };

    std::vector<uint64_t> reqs = {
        player,
        memory_only,
        player | mp_resync_guard,
        player | pool | batch | growth | init_rows | migration,
        smart_pace | smart_lock_gate | adaptive_pace | gui_update_skip,
        quick_wait | copy_slots | migration_direct_lookup,
    };
#ifdef V3_PROFILE
    reqs.push_back(player | mp_resync_guard | mp_join_fast);
    reqs.push_back(player | wall_profile);
    reqs.push_back(timing | copy_slots | audit_lookup | observe_calls | country_grain |
                   widget_counts | fast_distance | trivial_action | pulse_filter | fast_rate |
                   wake | render_budget | short_label | observe_save);
    reqs.push_back(timing | copy_slots | direct_lookup | observe_calls | audit_distance);
    reqs.push_back(adaptive_search | copy_slots | migration_direct_lookup | compact_save);
    reqs.push_back((player & ~(map_diorama_opt | military_gui_cache)) | opt_probe | smart_lock_gate);
#endif

    for (uint64_t req : reqs) {
        assert(valid(req));
        for (unsigned subset = 0; subset < 16u; ++subset) {
            uint64_t combined = 0;
            for (unsigned i = 0; i < 4u; ++i) {
                if (subset & (1u << i)) combined |= plugin_masks[i];
            }
            const uint64_t inter = req & combined;
            const uint64_t cleaned = sanitize_subset(inter);
            assert((cleaned & ~inter) == 0ULL);
            assert(cleaned == 0ULL || valid(cleaned));
            assert(sanitize_subset(cleaned) == cleaned);
            if (valid(inter)) assert(cleaned == inter);
        }
    }

#ifdef V3_PROFILE
    // Disabling v3_simulation while v3_diagnostics requests audit_lookup must drop audit_lookup
    // and preserve timing instead of failing valid(mode).
    const uint64_t req = timing | copy_slots | audit_lookup | observe_calls | country_grain;
    const uint64_t no_sim = req & (detail::kMaskMemory | detail::kMaskRendering | detail::kMaskDiagnostics);
    assert(!valid(no_sim));
    const uint64_t sanitized = sanitize_subset(no_sim);
    assert(valid(sanitized));
    assert((sanitized & audit_lookup) == 0ULL);
    assert((sanitized & (timing | observe_calls | country_grain)) ==
           (timing | observe_calls | country_grain));
#endif
}

void test_pace_and_low_mem_decoupling(unsigned char* img) {
    using namespace v3::feature;

    // Populate pace on_command (0x1097c70) and on_sleep (0x6c2360 + 0x3677832) signatures.
    std::memcpy(img + 0x1097c70,
                "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd0\x48", 24);
    std::memcpy(img + 0x6c2360,
                "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xf9\x48\x8d\x4c\x24\x30\xe8", 24);
    std::memcpy(img + 0x3677832, "\xe8\x29\xab\x04\xfd\xb0\x01", 7);

    // 1) v3_rendering disabled (policy == nullptr), v3_simulation enabled with mp_resync_guard:
    //    must install on_command & on_sleep, and must NOT install on_poll/on_graphics/yield.
    mh_mock::reset();
    const uint64_t sim_only_mp = (player & detail::kMaskSimulation) | mp_resync_guard;
    assert(v3::pace::prepare(img, sim_only_mp, nullptr));
    assert(mh_mock::was_created(img + 0x1097c70));
    assert(mh_mock::was_created(img + 0x6c2360));
    assert(!mh_mock::was_created(img + 0xf9ecf0));
    assert(!mh_mock::was_created(img + 0x23dc8b0));
    assert(!mh_mock::was_created(img + 0x147bb50));

    // 2) v3_rendering disabled, Release player simulation only (without mp_resync_guard):
    //    keeps on_command for mp_gui_diag click-drop, skips on_sleep & render hooks.
    mh_mock::reset();
    const uint64_t sim_only_player = player & detail::kMaskSimulation;
    assert(v3::pace::prepare(img, sim_only_player, nullptr));
    assert(mh_mock::was_created(img + 0x1097c70));
    assert(!mh_mock::was_created(img + 0x6c2360));
    assert(!mh_mock::was_created(img + 0x23dc8b0));

    // 3) memory-only tasks (compact_save | pool), rendering disabled: complete no-op.
    mh_mock::reset();
    assert(v3::pace::prepare(img, compact_save | pool, nullptr));
    assert(mh_mock::created.empty());

    // 4) low_mem_gfx without graphics_tick (v3_rendering disabled) must NOT install dead DX11 trim hooks.
    std::memcpy(img + v3::low_mem_gfx::kRvaDx11Init,
                "\x48\x8b\xc4\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\xd0\x04\x00\x00\xc5\xf8\x29", 24);
    std::memcpy(img + v3::low_mem_gfx::kRvaDx11Shutdown,
                "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\x89\xe8\x02\x00\x00\x48\x85\xc9\x74", 24);
    std::memcpy(img + v3::low_mem_gfx::kRvaDx11Dtor,
                "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8d\x05\xe2\x49\xe8\x00\x48\x8b", 24);
    SetEnvironmentVariableA("V3PERF_LOW_MEM", "1");
    SetEnvironmentVariableA("V3PERF_DXGI_TRIM", "1");
    mh_mock::reset();
    assert(v3::low_mem_gfx::prepare(img, true, false));
    assert(!mh_mock::was_created(img + v3::low_mem_gfx::kRvaDx11Init));
    assert(!mh_mock::was_created(img + v3::low_mem_gfx::kRvaDx11Shutdown));
    assert(!mh_mock::was_created(img + v3::low_mem_gfx::kRvaDx11Dtor));

    // With graphics_tick == true, the 3 DX11 trim hooks ARE installed.
    mh_mock::reset();
    assert(v3::low_mem_gfx::prepare(img, true, true));
    assert(mh_mock::was_created(img + v3::low_mem_gfx::kRvaDx11Init));
    assert(mh_mock::was_created(img + v3::low_mem_gfx::kRvaDx11Shutdown));
    assert(mh_mock::was_created(img + v3::low_mem_gfx::kRvaDx11Dtor));
    SetEnvironmentVariableA("V3PERF_LOW_MEM", nullptr);
    SetEnvironmentVariableA("V3PERF_DXGI_TRIM", nullptr);
}

void test_gfx_driver_opt_registry_and_rollback(unsigned char* img) {
    namespace gdo = v3::gfx_driver_opt;
    void** const iat_slot = reinterpret_cast<void**>(img + gdo::kRvaIatD3D11CreateDevice);
    void* const fake_d3d11 = reinterpret_cast<void*>(&dummy_trampoline);

    // Prepare call-site signatures and IAT entry.
    std::memcpy(img + gdo::kRvaCallSite1, gdo::kSigCallSite1, sizeof(gdo::kSigCallSite1) - 1);
    std::memcpy(img + gdo::kRvaCallSite2, gdo::kSigCallSite2, sizeof(gdo::kSigCallSite2) - 1);
    *iat_slot = fake_d3d11;

    // 1) Opt-in Off returns true without touching IAT or hook_registry.
    SetEnvironmentVariableA("V3PERF_DX11_NO_DRIVER_MT", nullptr);
    assert(gdo::prepare(img, true));
    assert(!gdo::is_hooked() && *iat_slot == fake_d3d11);
    V3MF_HookInfo info{};
    info.struct_size = sizeof(info);
    assert(v3_hook_query(iat_slot, &info) == V3MF_ENOTFOUND);

    // 2) Enabled + bad signature must return false (no longer silently true).
    SetEnvironmentVariableA("V3PERF_DX11_NO_DRIVER_MT", "1");
    img[gdo::kRvaCallSite1] ^= 0xffu;
    assert(!gdo::prepare(img, true));
    assert(!gdo::is_hooked() && *iat_slot == fake_d3d11);
    img[gdo::kRvaCallSite1] ^= 0xffu;

    // 3) Pre-claimed IAT slot in hook_registry must fail closed and leave IAT intact.
    assert(v3_hook_claim(iat_slot, V3MF_HOOK_PATCH, sizeof(void*)) == V3MF_OK);
    assert(!gdo::prepare(img, true));
    assert(!gdo::is_hooked() && *iat_slot == fake_d3d11);
    v3_hook_release(iat_slot, V3MF_HOOK_PATCH);

    // 4) Clean prepare claims V3MF_HOOK_PATCH, patches IAT via CAS, updates to ACTIVE.
    assert(gdo::prepare(img, true));
    assert(gdo::is_hooked() && *iat_slot != fake_d3d11);
    info = {};
    info.struct_size = sizeof(info);
    assert(v3_hook_query(iat_slot, &info) == V3MF_OK);
    assert(info.kind == V3MF_HOOK_PATCH && info.state == V3MF_HOOK_ACTIVE && info.writers == 1u);
    assert(info.protected_begin == iat_slot && info.protected_size == sizeof(void*));

    // Idempotent second prepare succeeds without double-claiming.
    assert(gdo::prepare(img, true));
    assert(gdo::is_hooked());

    // 5) Rollback restores IAT pointer via CAS and releases hook_registry entry.
    assert(gdo::rollback());
    assert(!gdo::is_hooked() && *iat_slot == fake_d3d11);
    info = {};
    info.struct_size = sizeof(info);
    assert(v3_hook_query(iat_slot, &info) == V3MF_ENOTFOUND);

    // Idempotent second rollback returns true.
    assert(gdo::rollback());
    SetEnvironmentVariableA("V3PERF_DX11_NO_DRIVER_MT", nullptr);
}

void test_infra_rollback(unsigned char* img) {
    namespace isf = v3::infra_sync_fix;
    std::memcpy(img + isf::kInfraTaskSetupRva, isf::kInfraTaskSetupSig, 24);
    SetEnvironmentVariableW(L"V3PERF_INFRA_SERIAL", nullptr);

    // infra_sync_fix: MH_EnableHook failure must remove hook AND clear orig_setup & g_image.
    mh_mock::reset();
    mh_mock::fail_enable_target = img + isf::kInfraTaskSetupRva;
    assert(!isf::install(img, true));
    assert(!isf::g_enabled.load() && isf::orig_setup == nullptr && isf::g_image == nullptr);

#ifdef V3_PROFILE
    // infra_parallel: partial enable failure must Disable before Remove and zero all orig pointers.
    std::memcpy(img + 0x147fa50, "\x4c\x89\x44\x24\x18\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x08\xfe\xff", 24);
    std::memcpy(img + 0x14803a2, "\xa8\x01\x74\x16\x4c\x8d\x45\x30\x48\x8d\x54\x24\x50\x49\x8b\xce\xe8\x99\xf6\xff\xff\xe9\xb1\x00", 24);
    std::memcpy(img + 0xe314c0, "\x48\x83\xc1\x08\xe9\x27\xcc\xfa\xff\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x8d\x05\x61\xb7\x8d\x03\x48", 24);
    std::memcpy(img + 0xdde0f0, "\x48\x89\x5c\x24\x08\x44\x88\x4c\x24\x20\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56", 24);
    std::memcpy(img + 0xdde405, "\xff\xc6\x41\x3b\xf6\x48\x8d\x1d\x6f\x0f\xed\x04\x0f\x85\x29\xfd\xff\xff\x48\x8b\x9c\x24\x10\x06", 24);
    std::memcpy(img + 0xcbb2e0, "\x48\x89\x5c\x24\x18\x48\x89\x6c\x24\x20\x56\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec\x30\x83", 24);
    std::memcpy(img + 0xdde3cd, "\x44\x0f\xb6\x0d\xb3\x0f\x92\x03\xb2\x04\x49\x8b\xcd\xe8\x01\xcf\xed\xff\x48\x8b\x44\x24\x48\x48", 24);
    unsigned char* const lambda_ptr = img + 0xe314c0;
    std::memcpy(img + 0x470cc38 + 16, &lambda_ptr, sizeof(lambda_ptr));

    mh_mock::reset();
    mh_mock::fail_enable_target = img + 0xcbb2e0; // fail on 3rd enable after 2 succeeded
    assert(!v3::infra_parallel::install_hooks(img, &MH_DisableHook));
    assert(!v3::infra_parallel::ready.load());
    assert(v3::infra_parallel::dispatch == nullptr);
    assert(v3::infra_parallel::run_range == nullptr);
    assert(v3::infra_parallel::road == nullptr);
    assert(v3::infra_parallel::image == nullptr);

    // Verify both enabled hooks were disabled BEFORE any remove ran.
    std::size_t last_disable = 0;
    std::size_t first_remove = mh_mock::log.size();
    unsigned disables = 0, removes = 0;
    for (std::size_t i = 0; i < mh_mock::log.size(); ++i) {
        if (mh_mock::log[i].kind == mh_mock::Call::Disable) {
            ++disables;
            last_disable = i;
        } else if (mh_mock::log[i].kind == mh_mock::Call::Remove) {
            if (removes == 0) first_remove = i;
            ++removes;
        }
    }
    assert(disables == 2u && removes == 3u && last_disable < first_remove);

    // MH_ERROR_DISABLED is treated as safely disabled and still removed + nulled.
    mh_mock::reset();
    mh_mock::fail_enable_target = img + 0xcbb2e0;
    mh_mock::disable_status = MH_ERROR_DISABLED;
    assert(!v3::infra_parallel::install_hooks(img, &MH_DisableHook));
    assert(!v3::infra_parallel::ready.load());
    assert(v3::infra_parallel::dispatch == nullptr);
    assert(v3::infra_parallel::run_range == nullptr);
    assert(v3::infra_parallel::road == nullptr);

    // If MH_DisableHook fails on an already-enabled hook (0xdde0f0), its trampoline
    // and orig pointer (run_range) MUST be retained (never removed or nulled), while
    // the disabled (0x147fa50) and never-enabled (0xcbb2e0) hooks are removed and nulled.
    mh_mock::reset();
    mh_mock::fail_enable_target = img + 0xcbb2e0;
    mh_mock::fail_disable_target = img + 0xdde0f0;
    assert(!v3::infra_parallel::install_hooks(img, &MH_DisableHook));
    assert(!v3::infra_parallel::ready.load());
    assert(v3::infra_parallel::dispatch == nullptr);
    assert(v3::infra_parallel::run_range == reinterpret_cast<v3::infra_parallel::RangeFn>(&dummy_trampoline));
    assert(v3::infra_parallel::road == nullptr);
    assert(v3::infra_parallel::image == nullptr);

    std::size_t ret_last_disable = 0;
    std::size_t ret_first_remove = mh_mock::log.size();
    unsigned ret_disables = 0, ret_removes = 0;
    bool removed_dispatch = false, removed_range = false, removed_road = false;
    for (std::size_t i = 0; i < mh_mock::log.size(); ++i) {
        if (mh_mock::log[i].kind == mh_mock::Call::Disable) {
            ++ret_disables;
            ret_last_disable = i;
        } else if (mh_mock::log[i].kind == mh_mock::Call::Remove) {
            if (ret_removes == 0) ret_first_remove = i;
            ++ret_removes;
            if (mh_mock::log[i].target == img + 0x147fa50) removed_dispatch = true;
            if (mh_mock::log[i].target == img + 0xdde0f0) removed_range = true;
            if (mh_mock::log[i].target == img + 0xcbb2e0) removed_road = true;
        }
    }
    assert(ret_disables == 2u && ret_removes == 2u && ret_last_disable < ret_first_remove);
    assert(removed_dispatch && !removed_range && removed_road);
    v3::infra_parallel::run_range = nullptr;
#endif
}

void test_mp_gui_diag_player_paths(unsigned char* img) {
    // Populate the 4 M1 hooks required by auto_resync + all 6 auto_resync sites.
    std::memcpy(img + 0x2ddfc10,
                "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x48\x8b\xec\x48\x83\xec\x60\x48", 24);
    std::memcpy(img + 0x3b6f790,
                "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xc9\x48", 24);
    std::memcpy(img + 0x3b7a3f0,
                "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x55\x57\x41\x56\x48\x8d\x6c\x24\xb9\x48\x81\xec\x90\x00", 24);
    std::memcpy(img + 0x3b6d780,
                "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57", 24);
    for (const auto& s : v3::auto_resync::sites) {
        std::memcpy(img + s.rva, s.bytes, 24);
    }

    const uint64_t sim_only = v3::feature::player & v3::feature::detail::kMaskSimulation;
    const void* resync_target = img + v3::auto_resync::sites[0].rva;

    SetEnvironmentVariableW(L"V3PERF_CHECK_RESYNC", L"1");

    // 1) Old 2-arg call with partial mask (no rendering/memory) has feature::player_paths(sim_only)==false.
    mh_mock::reset();
    v3::mp_gui_diag::prepare(img, sim_only);
    assert(!mh_mock::was_created(resync_target));

    // 2) New 3-arg call preserving player_paths=true from v3_simulation installs auto_resync hook.
    mh_mock::reset();
    v3::mp_gui_diag::prepare(img, sim_only, true);
    assert(mh_mock::was_created(resync_target));

    // 3) Explicit player_paths=false without mp_resync_guard keeps auto_resync disabled.
    mh_mock::reset();
    v3::mp_gui_diag::prepare(img, sim_only, false);
    assert(!mh_mock::was_created(resync_target));

    SetEnvironmentVariableW(L"V3PERF_CHECK_RESYNC", nullptr);
}

#ifdef V3_PROFILE
void test_profile_access_hook_conflict_and_weekly(unsigned char* img) {
    // 0) stages.cpp: 0x36af950 pre-claimed by a third-party plugin (even with patched entry bytes)
    //    must degrade cleanly (skip 0x36af950, keep 0x36af840, return true without rolling back core tasks).
    std::memcpy(img + 0x36af840,
                "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\xc6\x01\x00\x48\x8d\x05\x74\x60\xdb\x01\x48\x89\x41\x08", 24);
    std::memcpy(img + 0x36af950,
                "\x40\x53\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\x0d\x10\x14\x5c\x02\x48\x8b\x01\x80\x7b\x20\x00\x74", 24);

    SetEnvironmentVariableA("V3PERF_SKIP_ACCESS_HOOKS", nullptr);
    assert(v3_hook_claim(img + 0x36af950, V3MF_HOOK_RAW, 0) == V3MF_OK);
    img[0x36af950] = 0xe9u; // Simulate external JMP already written to 0x36af950.
    mh_mock::reset();
    assert(prepare_stages_access_hooks(img));
    assert(mh_mock::was_created(img + 0x36af840));
    assert(!mh_mock::was_created(img + 0x36af950));
    assert(stages_access_hooks_skipped() == 1u);
    v3_hook_release(img + 0x36af950, V3MF_HOOK_RAW);

    // Unclaimed mismatch on 0x36af950 must still fail closed.
    mh_mock::reset();
    assert(!prepare_stages_access_hooks(img));
    img[0x36af950] = 0x40u;

    // V3PERF_SKIP_ACCESS_HOOKS=1 skips both 0x36af840 and 0x36af950 cleanly.
    SetEnvironmentVariableA("V3PERF_SKIP_ACCESS_HOOKS", "1");
    mh_mock::reset();
    assert(prepare_stages_access_hooks(img));
    assert(!mh_mock::was_created(img + 0x36af840));
    assert(!mh_mock::was_created(img + 0x36af950));
    assert(stages_access_hooks_skipped() == 2u);
    SetEnvironmentVariableA("V3PERF_SKIP_ACCESS_HOOKS", nullptr);

    // 1) frame_telemetry: pre-claimed 0x36af840 must be skipped cleanly without failing.
    SetEnvironmentVariableA("V3PERF_FRAME_TRACE", "1");
    SetEnvironmentVariableA("V3PERF_SKIP_ACCESS_HOOKS", nullptr);
    assert(v3_hook_claim(img + 0x36af840, V3MF_HOOK_RAW, 0) == V3MF_OK);
    mh_mock::reset();
    assert(v3::frame_telemetry::prepare(img, v3::feature::player));
    assert(!mh_mock::was_created(img + 0x36af840));
    char fbuf[1024]{};
    const auto fn = v3::frame_telemetry::format_summary(fbuf, sizeof(fbuf), 0, 0, 0);
    assert(fn > 0 && std::strstr(fbuf, "lock_hook_skipped=1") != nullptr);
    v3_hook_release(img + 0x36af840, V3MF_HOOK_RAW);

    // 2) frame_telemetry: V3PERF_SKIP_ACCESS_HOOKS=1 also skips 0x36af840 cleanly.
    SetEnvironmentVariableA("V3PERF_SKIP_ACCESS_HOOKS", "1");
    mh_mock::reset();
    assert(v3::frame_telemetry::prepare(img, v3::feature::player));
    assert(!mh_mock::was_created(img + 0x36af840));
    SetEnvironmentVariableA("V3PERF_SKIP_ACCESS_HOOKS", nullptr);
    SetEnvironmentVariableA("V3PERF_FRAME_TRACE", nullptr);

    // 3) cnpm_fast::init_schedule(mode, record, requested_mode):
    //    single-plugin disable of v3_memory/v3_rendering preserves schedule tracing when cnpm_fast stays set.
    const std::wstring player_str = std::to_wstring(v3::feature::player);
    SetEnvironmentVariableW(L"V3PERF_TASK_TEST", player_str.c_str());
    SetEnvironmentVariableW(L"V3PERF_SCHEDULE", L"2");
    const uint64_t sim_only = v3::feature::player & v3::feature::detail::kMaskSimulation;
    const uint64_t no_sim = v3::feature::player & ~v3::feature::detail::kMaskSimulation;
    v3::cnpm_fast::init_schedule(sim_only, true, v3::feature::player);
    assert(v3::cnpm_fast::schedule_tracing() && v3::feature::schedule_mode.load() == 2u);
    v3::cnpm_fast::init_schedule(no_sim, true, v3::feature::player);
    assert(!v3::cnpm_fast::schedule_tracing() && v3::feature::schedule_mode.load() == 0u);
    v3::cnpm_fast::init_schedule(v3::feature::player, true); // 2-arg backward-compat overload
    assert(v3::cnpm_fast::schedule_tracing() && v3::feature::schedule_mode.load() == 2u);
    SetEnvironmentVariableW(L"V3PERF_TASK_TEST", nullptr);
    SetEnvironmentVariableW(L"V3PERF_SCHEDULE", nullptr);
    v3::cnpm_fast::init_schedule(0, false);

    // 4) weekly::prepare(base, mode, requested_mode):
    //    disabling v3_memory/v3_rendering keeps requested==player and queue_eval_fast set -> succeeds.
    //    disabling v3_simulation drops queue_eval_fast -> skips cleanly (returns true, !active()).
    //    requested != player -> rejects (returns false).
    SetEnvironmentVariableW(L"V3PERF_WEEK_WINDOW", L"24,1464");
    SetEnvironmentVariableW(L"V3PERF_TASK_TEST", nullptr);
    SetEnvironmentVariableW(L"V3PERF_SCHEDULE", nullptr);
    assert(!v3::weekly::prepare(img, v3::feature::wait, v3::feature::wait));
    assert(v3::weekly::prepare(img, no_sim, v3::feature::player));
    assert(!v3::weekly::active());

    // Populate tick & task signatures from timing_hooks.hpp and verify single-plugin disable (no memory/rendering).
    std::memcpy(img + 0xcb3dd0,
                "\x40\x55\x53\x56\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec\xf0\x00\x00\x00\x83", 24);
    std::memcpy(img + 0x1480100,
                "\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xe8\xfc\xff\xff\x48\x81\xec", 24);
    std::memcpy(img + 0x1486d62,
                "\x49\x8b\xd7\x49\x8b\xcd\xe8\x93\x93\xff\xff\xc5\xfb\x10\x74\x24\x48\x80\x7c\x24\x50\x00\x75\x2a", 24);
    mh_mock::reset();
    assert(v3::weekly::prepare(img, sim_only, v3::feature::player));
    assert(v3::weekly::active());
    SetEnvironmentVariableW(L"V3PERF_WEEK_WINDOW", nullptr);
}
#endif

struct HostLogCapture {
    int calls = 0;
    int last_level = 0;
    std::string last_tag;
    std::string last_msg;
};
HostLogCapture g_host_log{};

void capture_host_log(int level, const char* tag, const char* fmt, ...) {
    ++g_host_log.calls;
    g_host_log.last_level = level;
    g_host_log.last_tag = tag ? tag : "";
    char buf[512]{};
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    g_host_log.last_msg = buf;
}

void test_diag_log_mirror_and_rotation() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() /
                         ("v3perf_diag_test_" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    g_host_log = {};
    v3::diag::set_host_logger(&capture_host_log);

    // Pre-create > 4 MiB v3perf_error.log to verify 4 MiB rotation before append.
    const fs::path log_file = dir / L"v3perf_error.log";
    const fs::path prev_file = dir / L"v3perf_error.prev.log";
    {
        FILE* f = _wfopen(log_file.c_str(), L"wb");
        assert(f != nullptr);
        std::vector<char> chunk(64 * 1024, 'A');
        for (int i = 0; i < 65; ++i) { // 4160 KiB > 4 MiB
            assert(std::fwrite(chunk.data(), 1, chunk.size(), f) == chunk.size());
        }
        std::fclose(f);
    }

    const std::wstring written = v3::diag::append_error_log(
        dir.wstring(), "v3run", "test_reason", 5u, "line1=a\nline2=b\n");
    assert(written == log_file.wstring());
    assert(fs::exists(prev_file) && fs::file_size(prev_file) > v3::diag::kMaxErrorLogBytes);
    assert(fs::exists(log_file) && fs::file_size(log_file) < 4096u);
    assert(g_host_log.calls == 1 && g_host_log.last_level == v3::diag::kHostLogError);
    assert(g_host_log.last_tag == "v3perf");
    assert(g_host_log.last_msg.find("stage=v3run") != std::string::npos);
    assert(g_host_log.last_msg.find("reason=test_reason") != std::string::npos);
    assert(g_host_log.last_msg.find("line1=a; line2=b") != std::string::npos);

    // runtime_diag::log_runtime_warning mirrors at WARN level even without active file path.
    v3::diag::runtime::log_runtime_warning("warn_reason", "k=1\n");
    assert(g_host_log.calls == 2 && g_host_log.last_level == v3::diag::kHostLogWarn);
    assert(g_host_log.last_msg.find("reason=warn_reason") != std::string::npos);

    // Verify newly added V3PERF_* keys are collected by collect_v3perf_env_overrides().
    SetEnvironmentVariableW(L"V3PERF_DX11_NO_DRIVER_MT", L"auto");
    SetEnvironmentVariableW(L"V3PERF_VFS_NEG_CACHE", L"1");
    SetEnvironmentVariableW(L"V3PERF_SKIP_ACCESS_HOOKS", L"1");
    const std::string env_summary = v3::diag::runtime::collect_v3perf_env_overrides();
    assert(env_summary.find("DX11_NO_DRIVER_MT=auto") != std::string::npos);
    assert(env_summary.find("VFS_NEG_CACHE=1") != std::string::npos);
    assert(env_summary.find("SKIP_ACCESS_HOOKS=1") != std::string::npos);
    SetEnvironmentVariableW(L"V3PERF_DX11_NO_DRIVER_MT", nullptr);
    SetEnvironmentVariableW(L"V3PERF_VFS_NEG_CACHE", nullptr);
    SetEnvironmentVariableW(L"V3PERF_SKIP_ACCESS_HOOKS", nullptr);

    v3::diag::set_host_logger(nullptr);
    fs::remove_all(dir, ec);
}

} // namespace

int main() {
    test_mp_state_single_source();
    test_sanitize_subset_exhaustive();

    // Allocate a ~97 MiB zeroed fake image covering all 1.15.3 RVAs used in tests.
    std::vector<unsigned char> img(0x5c9d6d0u + 64u, 0u);
    test_pace_and_low_mem_decoupling(img.data());
    test_mp_gui_diag_player_paths(img.data());
    test_gfx_driver_opt_registry_and_rollback(img.data());
    test_infra_rollback(img.data());
#ifdef V3_PROFILE
    test_profile_access_hook_conflict_and_weekly(img.data());
#endif
    test_diag_log_mirror_and_rotation();

    std::puts("PASS official_selection_test: sanitize_subset, mp_state, pace/low_mem decoupling, gfx_driver_opt registry+rollback, infra rollback, diag_log");
    return 0;
}
