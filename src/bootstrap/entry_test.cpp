// Offline host for tests/bootstrap.py. Never start the game or its tasks.
#include <windows.h>
#include "../framework/include/v3mf.h"
#include "../framework/sdk/v3mf_performance.h"
#include "../framework/sdk/v3mf_services.h"
#include "../performance/scheduling/features.hpp"
#include <bit>
#include <cstdio>
#include <filesystem>
#include <string_view>

namespace {
bool check_providers(const V3MF_API* api, std::string_view absent, const V3PerfBootV1& boot) {
    if (v3perf_boot_get(api) != &boot) return false;
    if (!V3MF_HAS(api, get_service_from) ||
        api->get_service_from("v3_memory", V3PERF_RENDERING_SERVICE)) return false;
    const auto valid = [absent](const char* id, const auto* table) {
        if (absent == id ? !table : table && table->struct_size >= sizeof(*table) &&
                                         table->abi_version == 1) return true;
        std::fprintf(stderr, "Unexpected service for %s (expected absent: %s)\n",
                     id, absent == id ? "yes" : "no");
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

bool check_services(std::string_view absent) {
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
    static const V3PerfBootV1 boot{sizeof(boot), 1, v3::feature::player,
        GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", nullptr, 0) > 1, 0,
        GetProcAddress(tasks, "V3FlushDiagnostics") != nullptr};
    // No V3Run or V3StartTasks. Never query the two game-specific flags.
    if (!bind || !publish || !post || !early || !api ||
        bind(reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr)), publish, post) != V3MF_OK ||
        publish(V3PERF_BOOT_SERVICE, &boot) != V3MF_OK ||
        early() != V3MF_OK || !api()->is_early_init_phase() ||
        !check_providers(api(), absent, boot)) return false;
    const auto* game = v3perf_game_get(api());
    if (!game || game->session != v3perf_session_get(api()) || game->gui != v3perf_gui_get(api())) return false;
    const auto epoch = game->gui->gui_dirty_epoch();
    game->gui->mark_gui_dirty();
    game->invalidate_vfs_neg_cache();
    MSG msg{};
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    return !api()->is_early_init_phase() && api()->main_thread_id() == GetCurrentThreadId() &&
           check_providers(api(), absent, boot) &&
           game == v3perf_game_get(api()) && game->gui->gui_dirty_epoch() == epoch + 1 &&
           publish("test.late", game) == V3MF_EBUSY;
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
    if (mode == "services") return check_services(argv[2]) ? 0 : 5;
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
