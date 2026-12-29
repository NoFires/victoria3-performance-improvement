#include "features.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <cstdlib>
#include <cxxabi.h>
#include <pthread.h>
#include <string>
#include <time.h>
#include <unistd.h>
#include <unordered_map>

// Opt-in (V3PERF_DIAG=1): wall time of every tick task, and how much of it the calling thread
// spent waiting for the last worker. A sampling profiler cannot attribute that wait to a task.
namespace v3mac::diag {
namespace {

using Execute = void (*)(void*, void*);
using Wait = void (*)(const void*);
Execute execute_original;
Wait wait_original;

struct Row { std::uint64_t calls, wall, wait, worst; };
std::unordered_map<const void*, Row> rows;  // by vtable
pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
thread_local std::uint64_t waited;
thread_local int depth;

std::uint64_t now() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

std::string name(const void* vtable) {
    const auto* info = static_cast<const std::uintptr_t* const*>(vtable)[-1];
    const char* mangled = reinterpret_cast<const char*>(info[1] & ~(std::uintptr_t{1} << 63));
    int status = 0;
    char* text = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
    std::string out = text ? text : mangled;
    std::free(text);
    const auto at = out.find("CTickTask_");
    return out.substr(at == out.npos ? 0 : at, 60);
}

void execute(void* state, void* task) {
    const void* type = *static_cast<void**>(task);
    const auto outer = waited;
    waited = 0;
    ++depth;
    const auto begin = now();
    execute_original(state, task);
    const auto wall = now() - begin;
    --depth;
    pthread_mutex_lock(&mutex);
    auto& row = rows[type];
    ++row.calls;
    row.wall += wall;
    row.wait += waited;
    row.worst = std::max(row.worst, wall);
    pthread_mutex_unlock(&mutex);
    if (wall > 1'000'000'000) log("diag slow %.2fs wait %.2fs %s", wall / 1e9, waited / 1e9, name(type).c_str());
    waited += outer;
}

void wait(const void* self) {
    if (!depth) return wait_original(self);
    const auto begin = now();
    wait_original(self);
    waited += now() - begin;
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    static void *execute_at, *wait_at;
    symbols.push_back({"__ZN12_GLOBAL__N_115ExecuteTickTaskER10CGameStateR15CJominiTickTask", &execute_at});
    symbols.push_back({"__ZNK10CStealTask8WaitImplEv", &wait_at});
    hooks.push_back({&execute_at, reinterpret_cast<void*>(execute), reinterpret_cast<void**>(&execute_original)});
    hooks.push_back({&wait_at, reinterpret_cast<void*>(wait), reinterpret_cast<void**>(&wait_original)});
}

void report() {
    pthread_mutex_lock(&mutex);
    std::vector<std::pair<const void*, Row>> top(rows.begin(), rows.end());
    pthread_mutex_unlock(&mutex);
    std::uint64_t wall = 0, wait = 0;
    for (const auto& [_, r] : top) wall += r.wall, wait += r.wait;
    log("diag tasks=%zu wall=%.2fs wait=%.2fs", top.size(), wall / 1e9, wait / 1e9);
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second.wall > b.second.wall; });
    if (top.size() > 40) top.resize(40);
    for (const auto& [type, r] : top)
        log("diag %8.2fs wait %7.2fs worst %7.1fms calls %6llu %s", r.wall / 1e9, r.wait / 1e9, r.worst / 1e6, r.calls, name(type).c_str());
}

} // namespace v3mac::diag
