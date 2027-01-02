// Offline public SDK host with a private temporary trace. No game image is needed.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../src/performance/plugins/v3_diagnostics.cpp"
#include <bit>
#include <cassert>
#include <cstring>
#include <string>

namespace {
V3PerfBootV1 boot{sizeof(boot), 1, 0, 1, 1, 0};
const V3PerfDiagnosticsV1* diagnostics;

const void* get(const char* name) {
    assert(!std::strcmp(name, V3PERF_BOOT_SERVICE));
    return &boot;
}

int publish(const char* name, const void* table) {
    assert(!std::strcmp(name, V3PERF_DIAGNOSTICS_SERVICE));
    if (diagnostics) return V3MF_EEXIST;
    diagnostics = static_cast<const V3PerfDiagnosticsV1*>(table);
    return V3MF_OK;
}

void test_load() {
    using namespace v3::feature;
    assert(!std::strcmp(v3mf_plugin_manifest.id, "v3_diagnostics"));
    assert(v3mf_plugin_manifest.flags == V3MF_FLAG_EARLY_INIT);
    assert(v3mf_plugin_manifest.min_api_version == 2);
    V3MF_API api{};
    api.api_version = 2;
    api.struct_size = sizeof(api);
    api.register_service = publish;
    assert(v3mf_plugin_load(nullptr) == V3MF_EARG);
    assert(v3mf_plugin_load(&api) == V3MF_EARG);
    api.is_early_init_phase = [] { return 0; };
    assert(v3mf_plugin_load(&api) == V3MF_EPERM);
    api.is_early_init_phase = [] { return 1; };
    api.api_version = 1;
    assert(v3mf_plugin_load(&api) == V3MF_EARG);
    api.api_version = 2;
    assert(v3mf_plugin_load(&api) == V3MF_ENOTFOUND);
    api.get_service = get;
    --boot.struct_size;
    assert(v3mf_plugin_load(&api) == V3MF_ENOTFOUND);
    ++boot.struct_size;
    boot.abi_version = 2;
    assert(v3mf_plugin_load(&api) == V3MF_ENOTFOUND);
    boot.abi_version = 1;
    assert(!diagnostics);

    boot.requested = UINT64_MAX;
    assert(diagnostic_mask(boot) == 0);
    boot.profile = 1;
    const auto all = diagnostic_mask(boot);
    assert(std::popcount(all) == 20 && !(all & (player | mp_join_fast | mp_resync_guard)));
    boot.requested = timing | observe_search | pool | wait;
    assert(v3mf_plugin_load(&api) == V3MF_OK);
    assert(diagnostics && diagnostics->struct_size == sizeof(*diagnostics));
    assert(diagnostics->abi_version == 1 && diagnostics->write);
    assert(diagnostics->mask == (timing | observe_search));
    assert(v3mf_plugin_load(&api) == V3MF_EEXIST);
}

void test_trace() {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    DWORD size = GetTempPathW(MAX_PATH, dir);
    assert(size && size < MAX_PATH && GetTempFileNameW(dir, L"v3d", 0, path));
    const int values[] = {-7, 10, 30};
    unsigned long long counters[66];
    for (unsigned i = 0; i < 66; ++i) counters[i] = UINT64_MAX - i;
    const auto start = GetTickCount64();
    diagnostics->write(path, 1, 17, 1, values, nullptr);
    diagnostics->write(path, 0, 17, 1, values, nullptr);
    diagnostics->write(path, UINT64_MAX, 17, 1, values, counters);
    const auto end = GetTickCount64();

    FILE* file = _wfopen(path, L"r");
    assert(file);
    char line[2048];
    for (int row = 0; row < 2; ++row) {
        assert(std::fgets(line, sizeof(line), file));
        DWORD pid;
        unsigned long long tick;
        assert(std::sscanf(line, "%lu,%llu,", &pid, &tick) == 2);
        assert(pid == GetCurrentProcessId() && tick >= start && tick <= end);
        char prefix[160];
        std::snprintf(prefix, sizeof(prefix), "%lu,%llu,%p,17,1,-7,10,30",
                      GetCurrentProcessId(), tick, static_cast<void*>(GetModuleHandleW(nullptr)));
        std::string expected(prefix);
        if (row) {
            expected += ",18446744073709551615";
            for (auto value : counters) {
                expected += ',';
                expected += std::to_string(value);
            }
        }
        expected += '\n';
        assert(expected == line);
    }
    assert(std::fgetc(file) == EOF && !std::ferror(file));
    assert(!std::fclose(file) && DeleteFileW(path));
}
} // namespace

int main() {
    test_load();
    test_trace();
    std::puts("[diagnostics] PASS: SDK checks, feature mask, 8 and 75 column CSV");
}
