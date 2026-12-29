#include "features.hpp"
#include <cstdlib>
#include <cstring>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <string>
#include <unistd.h>

namespace v3mac {

// arm64 slice of Steam 1.15.3 (build 27028128)
const std::uint8_t kGameUuid[16] = {0x4C, 0xCF, 0x8C, 0xCB, 0x47, 0x65, 0x33, 0x0C,
                                    0xA3, 0x04, 0x46, 0x36, 0x88, 0x8A, 0x65, 0x58};
namespace {

struct Feature {
    const char* name;
    void (*collect)(std::vector<Symbol>&, std::vector<Hook>&);
    void (*report)();
    void (*start)() = nullptr;     // called once the hooks are in place
    const char* opt_in = nullptr;  // off unless this environment variable is set
    bool on = false;
};
Feature features[] = {
    {"ship_queue", ship_queue::collect, ship_queue::report},
    {"goods", goods::collect, goods::report},
    {"invest", invest::collect, invest::report},
    {"migration_lookup", migration_lookup::collect, migration_lookup::report},
    {"profession_cap", profession_cap::collect, profession_cap::report},
    {"unit_number", unit_number::collect, unit_number::report},
    {"pace", pace::collect, pace::report, pace::start},
    {"diag", diag::collect, diag::report, nullptr, "V3PERF_DIAG"},
};

void* reporter(void*) {
    pthread_setname_np("v3perf-report");
    for (;;) {
        sleep(30);
        for (const auto& f : features)
            if (f.on) f.report();
    }
}

__attribute__((constructor)) void start() {
    char path[4096];
    std::uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size)) return;
    const char* name = std::strrchr(path, '/');
    if (std::strcmp(name ? name + 1 : path, "victoria3")) return;  // inherited by a child process
    if (!uuid_matches()) return log("inactive reason=game_build_mismatch");
    std::vector<Symbol> symbols;
    std::vector<Hook> hooks;
    std::string names;
    for (auto& f : features) {
        if (!(f.on = enabled(f.name) && (!f.opt_in || std::getenv(f.opt_in)))) continue;
        f.collect(symbols, hooks);
        names += names.empty() ? "" : ",";
        names += f.name;
    }
    if (names.empty()) return log("inactive reason=all_features_off");
    if (!resolve(symbols)) return log("inactive reason=missing_symbols");
    for (auto& h : hooks) h.target = *static_cast<void**>(h.target);
    if (!install(hooks.data(), hooks.size())) return log("inactive reason=hook_failed");
    log("active features=%s hooks=%zu", names.c_str(), hooks.size());
    for (const auto& f : features)
        if (f.on && f.start) f.start();
    if (!counting()) return;
    pthread_t thread;
    if (!pthread_create(&thread, nullptr, reporter, nullptr)) pthread_detach(thread);
}

} // namespace
} // namespace v3mac
