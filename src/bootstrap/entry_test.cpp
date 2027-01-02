// Offline host for tests/bootstrap.py. Never start the game or its tasks.
#include <windows.h>
#include "../framework/include/v3mf.h"
#include "../framework/sdk/v3mf_performance.h"
#include "../framework/sdk/v3mf_services.h"
#include "../performance/scheduling/features.hpp"
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <thread>

namespace {
bool check_providers(const V3MF_API* api, std::string_view absent, const V3PerfBootV1& boot) {
    if (v3perf_boot_get(api) != &boot) return false;
    if (!V3MF_HAS(api, get_service_from) ||
        api->get_service_from("v3_memory", V3PERF_RENDERING_SERVICE)) return false;
    const bool all_disabled = (absent == "none");
    const auto valid = [absent, all_disabled](const char* id, const auto* table) {
        const bool expect_absent = all_disabled || absent == id;
        if (expect_absent ? !table : table && table->struct_size >= sizeof(*table) &&
                                         table->abi_version == 1) return true;
        std::fprintf(stderr, "Unexpected service for %s (expected absent: %s)\n",
                     id, expect_absent ? "yes" : "no");
        return false;
    };
    const auto* scheduler = static_cast<const V3PerfSchedulerV1*>(api->get_service(V3PERF_SCHEDULER_SERVICE));
    const auto* memory = static_cast<const V3PerfMemoryV1*>(api->get_service(V3PERF_MEMORY_SERVICE));
    const auto* simulation = static_cast<const V3PerfSimulationV1*>(api->get_service(V3PERF_SIMULATION_SERVICE));
    const auto* rendering = static_cast<const V3PerfRenderingV1*>(api->get_service(V3PERF_RENDERING_SERVICE));
    if (api->get_service_from("v3_rendering", V3PERF_RENDERING_SERVICE) != rendering) return false;
    const auto* diagnostics = static_cast<const V3PerfDiagnosticsV1*>(api->get_service(V3PERF_DIAGNOSTICS_SERVICE));
    if (!valid("v3_scheduler", scheduler) || !valid("v3_memory", memory) ||
        !valid("v3_simulation", simulation) || !valid("v3_rendering", rendering) ||
        !valid("v3_diagnostics", diagnostics)) return false;
    // Inspect selections without sampling threads or reading game-specific state.
    using namespace v3::feature;
    if (boot.requested == memory_only) {
        if (scheduler && (!scheduler->sample || !scheduler->stop)) return false;
        if (memory && (!memory->snapshot || !memory->commit || memory->mask != memory_only)) return false;
        if (simulation && (simulation->mask != 0 || simulation->player_paths != 0)) return false;
        if (rendering && (rendering->mask != 0 || rendering->scene_caches != 0)) return false;
        if (diagnostics && (!diagnostics->write || diagnostics->mask != 0)) return false;
        return true;
    }
    if (scheduler && (!scheduler->sample || !scheduler->stop || !scheduler->active)) return false;
    if (memory && (!memory->snapshot || !memory->commit || memory->mask != compact_save)) return false;
    if (simulation && (!(simulation->mask & wait) || simulation->player_paths != !boot.profile ||
                       !simulation->wait_rounds || !simulation->wait_cap)) return false;
    if (rendering && (!(rendering->mask & smart_pace) || !rendering->scene_caches ||
                      rendering->pace_ms != 63 || rendering->pace_max_ms != 100 ||
                      rendering->mp_pace_ms != 50)) return false;
    if (diagnostics && (!diagnostics->write || diagnostics->mask)) return false;
    return !memory || !simulation || !rendering ||
           (memory->mask | simulation->mask | rendering->mask) == player;
}

bool check_services(std::string_view absent, uint64_t requested, bool test_session_event_e2e) {
    constexpr auto flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;
    const auto tasks = LoadLibraryExW(std::filesystem::absolute(L"V3Performance/V3TaskQueue.dll").c_str(), nullptr, flags);
    const auto host = LoadLibraryExW(std::filesystem::absolute(L"V3Performance/V3ModFramework.dll").c_str(), nullptr, flags);
    if (!tasks || !host) return false;
    using Bind = int (*)(const unsigned char*, v3mf_register_host_service_fn, v3mf_post_host_event_main_fn);
    const auto bind = std::bit_cast<Bind>(GetProcAddress(tasks, "V3BindFrameworkServices"));
    const auto publish = std::bit_cast<v3mf_register_host_service_fn>(GetProcAddress(host, "v3mf_register_host_service"));
    const auto post = std::bit_cast<v3mf_post_host_event_main_fn>(GetProcAddress(host, "v3mf_post_host_event_main"));
    const auto early = std::bit_cast<v3mf_host_init_early_sync_fn>(GetProcAddress(host, "v3mf_host_init_early_sync"));
    const auto api = std::bit_cast<v3mf_get_api_fn>(GetProcAddress(host, "v3mf_get_api"));
    static V3PerfBootV1 boot{sizeof(boot), 1, v3::feature::player, 0, 0, 0};
    boot.requested = requested;
    boot.record = GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr, 0) > 1;
    boot.explicit_mode = requested != v3::feature::player;
    boot.profile = GetProcAddress(tasks, "V3FlushDiagnostics") != nullptr;
    // No V3Run or V3StartTasks. Never query the two game-specific flags.
    if (!bind || !publish || !post || !early || !api ||
        bind(reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr)), publish, post) != V3MF_OK ||
        publish(V3PERF_BOOT_SERVICE, &boot) != V3MF_OK ||
        early() != V3MF_OK || !api()->is_early_init_phase() ||
        !check_providers(api(), absent, boot)) return false;
    const auto* game = v3perf_game_get(api());
    if (!game || game->session != v3perf_session_get(api()) || game->gui != v3perf_gui_get(api())) return false;
    if (game->session->session_gen() < 1) return false;
    const auto epoch = game->gui->gui_dirty_epoch();
    game->gui->mark_gui_dirty();
    game->invalidate_vfs_neg_cache();

    struct ResetObs {
        std::atomic<unsigned> calls{0};
        std::atomic<uint64_t> last_gen{0};
        std::atomic<uint32_t> last_reason{0};
        std::atomic<DWORD> last_tid{0};
    } obs;
    if (test_session_event_e2e) {
        const auto on_reset = [](const char* name, void* data, void* user) {
            if (!name || std::strcmp(name, V3MF_EVENT_SESSION_RESET) != 0 || !data || !user) return;
            const auto* ev = static_cast<const V3SessionResetEventV1*>(data);
            if (ev->struct_size != sizeof(*ev)) return;
            auto* o = static_cast<ResetObs*>(user);
            o->last_gen.store(ev->session_gen, std::memory_order_release);
            o->last_reason.store(ev->reason, std::memory_order_release);
            o->last_tid.store(GetCurrentThreadId(), std::memory_order_release);
            o->calls.fetch_add(1u, std::memory_order_release);
        };
        if (api()->on_event(V3MF_EVENT_SESSION_RESET, on_reset, &obs) != V3MF_OK) return false;
        V3SessionResetEventV1 direct{sizeof(direct), 'X', 99};
        if (api()->emit_event(V3MF_EVENT_SESSION_RESET, &direct) != V3MF_EPERM) return false;
        // Post two generations from a worker thread; higher generation must supersede before drain.
        int rc1 = V3MF_EFAIL, rc2 = V3MF_EFAIL;
        std::thread([&] {
            const V3SessionResetEventV1 e1{sizeof(e1), 'L', 2};
            const V3SessionResetEventV1 e2{sizeof(e2), 'l', 3};
            rc1 = post(V3MF_EVENT_SESSION_RESET, &e1, sizeof(e1));
            rc2 = post(V3MF_EVENT_SESSION_RESET, &e2, sizeof(e2));
        }).join();
        if (rc1 != V3MF_OK || rc2 != V3MF_OK || obs.calls.load() != 0u) return false;
    }

    MSG msg{};
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    if (api()->is_early_init_phase() || api()->main_thread_id() != GetCurrentThreadId() ||
        !check_providers(api(), absent, boot) ||
        game != v3perf_game_get(api()) || game->gui->gui_dirty_epoch() != epoch + 1 ||
        publish("test.late", game) != V3MF_EBUSY) return false;

    if (test_session_event_e2e) {
        if (obs.calls.load() != 1u || obs.last_gen.load() != 3u || obs.last_reason.load() != 'l' ||
            obs.last_tid.load() != GetCurrentThreadId()) return false;
        // Stale generation must not supersede or deliver; newer generation must deliver on next pump.
        const V3SessionResetEventV1 stale{sizeof(stale), 'D', 2};
        if (post(V3MF_EVENT_SESSION_RESET, &stale, sizeof(stale)) != V3MF_OK) return false;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
        if (obs.calls.load() != 1u || obs.last_gen.load() != 3u) return false;
        const V3SessionResetEventV1 next{sizeof(next), 'R', 4};
        if (post(V3MF_EVENT_SESSION_RESET, &next, sizeof(next)) != V3MF_OK) return false;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
        if (obs.calls.load() != 2u || obs.last_gen.load() != 4u || obs.last_reason.load() != 'R' ||
            obs.last_tid.load() != GetCurrentThreadId()) return false;
    }
    return true;
}

bool check_entry(bool plugin) {
    const auto path = std::filesystem::absolute(
        plugin ? L"plugins\\V3PerformanceLoader.dll" : L"version.dll");
    const auto module = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        std::fprintf(stderr, "Could not load test entry (%lu)\n", GetLastError());
        return false;
    }
    for (auto name : {
        "GetFileVersionInfoA", "GetFileVersionInfoW", "GetFileVersionInfoByHandle",
        "GetFileVersionInfoExA", "GetFileVersionInfoExW",
        "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeW",
        "GetFileVersionInfoSizeExA", "GetFileVersionInfoSizeExW",
        "VerFindFileA", "VerFindFileW", "VerInstallFileA", "VerInstallFileW",
        "VerLanguageNameA", "VerLanguageNameW", "VerQueryValueA", "VerQueryValueW"
    }) {
        if (bool(GetProcAddress(module, name)) == plugin) {
            std::fprintf(stderr, "Unexpected export status for %s\n", name);
            return false;
        }
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::string_view mode = argv[1];
    if (mode == "services") return check_services(argv[2], v3::feature::player, false) ? 0 : 5;
    if (mode == "services_memory_only") return check_services(argv[2], v3::feature::memory_only, false) ? 0 : 5;
    if (mode == "session_reset_e2e") return check_services(argv[2], v3::feature::player, true) ? 0 : 5;
    if ((mode == "standard" || mode == "both") && !check_entry(false)) return 3;
    if ((mode == "plugin" || mode == "both") && !check_entry(true)) return 4;
    if (std::string_view(argv[2]) == "active") {
        const auto deadline = GetTickCount64() + 5000;
        while (!std::filesystem::exists(L"V3Performance\\v3perf_error.log")
               && GetTickCount64() < deadline) Sleep(10);
    }
    // Let any second activation complete before the parent checks the log.
    Sleep(200);
    return 0;
}
