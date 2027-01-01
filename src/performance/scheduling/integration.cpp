#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "topology.hpp"

#include <atomic>
#include <bit>
#include <cstdio>
#include <stdexcept>
#include <vector>

extern "C" __declspec(dllimport) unsigned __stdcall V3ScheduleSample();
extern "C" __declspec(dllimport) void __stdcall V3ScheduleStop();

namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void topology_test() {
    v3::CpuSets sets;
    auto& cores = sets.cores;
    check(sets.allows(53), "unrestricted CPU set");
    sets.ids = {7, 53};
    sets.selected = {53, 80};
    check(!sets.allows(7) && sets.allows(53) && !sets.allows(80), "process and caller CPU sets");
    sets.ids.clear();
    check(sets.allows(80) && !sets.allows(7), "thread CPU set");
    sets.selected.clear();
    SYSTEM_CPU_SET_INFORMATION info{};
    auto& cpu = info.CpuSet;
    cpu.Allocated = 1;
    v3::include_cpu(cores, info);
    check(cores.empty(), "unavailable CPU accepted");
    cpu.Allocated = 0;
    cpu.Parked = 1;
    v3::include_cpu(cores, info);
    check(cores.size() == 1, "parked CPU must stay included");
    cpu.Parked = 0;
    cpu.Allocated = 1;
    cpu.AllocatedToTargetProcess = 1;
    v3::include_cpu(cores, info);
    check(cores.size() == 1, "core deduplication failed");
    cpu.LogicalProcessorIndex = 1;
    v3::include_cpu(cores, info);
    cpu.LogicalProcessorIndex = 2;
    cpu.CoreIndex = 1;
    cpu.EfficiencyClass = 1;
    v3::include_cpu(cores, info);
    GROUP_AFFINITY allowed{6, 0, {}};
    check(sets.budget({3, 0, {}}) == 1 && sets.budget(allowed) == 2, "SMT budget");
    PROCESSOR_NUMBER target{0, 1, 0};
    auto* fast = v3::choose_core(cores, allowed, target);
    check(cores.size() == 2 && fast && target.Number == 2, "SMT or hybrid ordering");
    fast->taken = true;
    check(v3::choose_core(cores, allowed, target) && target.Number == 1, "allowed SMT sibling");
    cores.clear();
    for (unsigned i = 0; i < 96; ++i) {
        cpu.Group = i / 64;
        cpu.CoreIndex = cpu.LogicalProcessorIndex = i % 64;
        v3::include_cpu(cores, info);
    }
    allowed = {KAFFINITY{1} << 31, 1, {}};
    check(sets.budget({~KAFFINITY{0}, 0, {}}) == 64 &&
          sets.budget({~KAFFINITY{0}, 1, {}}) == 32 &&
          sets.budget({~KAFFINITY{0}, 2, {}}) == 1, "cross-group budget");
    check(sets.budget({KAFFINITY{1} << 63 | 1, 0, {}}) == 2, "sparse CPU mask");
    check(cores.size() == 96 && v3::choose_core(cores, allowed, target) &&
          target.Group == 1 && target.Number == 31, "processor group collision");
    allowed.Mask = 0;
    check(!v3::choose_core(cores, allowed, target) && sets.budget(allowed) == 1, "empty affinity accepted");
    // Exact formula: min(p + e - 1, ((p + e/2) * 5 - 1) / 4) for p >= 4 && e >= 4, else 0.
    static_assert(v3::recommended_hybrid_taskthreads(6, 8) == 12u);
    static_assert(v3::recommended_hybrid_taskthreads(8, 8) == 14u);
    static_assert(v3::recommended_hybrid_taskthreads(8, 16) == 19u);
    static_assert(v3::recommended_hybrid_taskthreads(8, 0) == 0u);
    static_assert(v3::recommended_hybrid_taskthreads(2, 8) == 0u);
    static_assert(v3::recommended_hybrid_taskthreads(6, 2) == 0u);
    std::puts("PASS simulated SMT, hybrid, parked, reserved, 96 cores in two groups");
}

// An independent count of physical cores, so SMT siblings do not imply expansion.
unsigned physical_cores(DWORD_PTR mask) {
    DWORD bytes = 0;
    GetLogicalProcessorInformation(nullptr, &bytes);
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(bytes / sizeof(info[0]));
    check(GetLogicalProcessorInformation(info.data(), &bytes), "cannot read CPU topology");
    unsigned count = 0;
    for (const auto& cpu : info)
        if (cpu.Relationship == RelationProcessorCore && (cpu.ProcessorMask & mask)) ++count;
    return count;
}

std::atomic<bool> finished = false;
DWORD WINAPI work(void*) {
    // Remain runnable while sampling, including on a single allowed CPU.
    while (!finished.load(std::memory_order_relaxed)) {
        for (unsigned i = 0; i < 4096; ++i) YieldProcessor();
        Sleep(0);
    }
    return 0;
}

struct TestProcess {
    DWORD_PTR original = 0;
    HANDLE workers[2]{};
    ~TestProcess() {
        if (original) SetProcessAffinityMask(GetCurrentProcess(), original);
        V3ScheduleStop();
        finished = true;
        for (HANDLE thread : workers) {
            if (!thread) continue;
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
    }
};

unsigned ideal(HANDLE thread) {
    PROCESSOR_NUMBER cpu{};
    check(GetThreadIdealProcessorEx(thread, &cpu), "cannot read thread hint");
    return cpu.Number;
}

unsigned sample(unsigned expected, bool probe = false) {
    // Sample again when the topology refresh resets the cycle baseline or
    // a core is temporarily parked during a mask transition. The process-wide
    // sample can also include transient startup threads alongside the probe.
    const auto deadline = GetTickCount64() + 3000;
    unsigned assigned;
    do {
        Sleep(25);
        assigned = V3ScheduleSample();
    } while ((probe ? assigned != expected : assigned < expected) && GetTickCount64() < deadline);
    return assigned;
}
} // namespace

int main() try {
    topology_test();
    if (GetActiveProcessorGroupCount() != 1) {
        std::puts("SKIP process mask test requires a single processor group");
        return 0;
    }
    TestProcess test;
    DWORD_PTR system = 0;
    check(GetProcessAffinityMask(GetCurrentProcess(), &test.original, &system) && test.original,
          "cannot read process affinity");
    const unsigned cores = physical_cores(test.original);
    const unsigned expected = cores > 1 ? 2u : 1u;
    // The lowest allowed CPU may be parked. Probe with just one worker so
    // that a single placement cannot belong to the other worker.
    test.workers[0] = CreateThread(nullptr, 0, work, nullptr, 0, nullptr);
    check(test.workers[0] != nullptr, "cannot start probe worker");
    check(V3ScheduleSample() == 0, "probe must establish a baseline");
    check(sample(1, true) == 1, "expected one probe worker placement");
    const auto first = ideal(test.workers[0]);
    V3ScheduleStop();
    check(first < sizeof(DWORD_PTR) * 8 && (test.original & (DWORD_PTR{1} << first)),
          "worker hint outside process affinity");
    const DWORD_PTR single = DWORD_PTR{1} << first;
    PROCESSOR_NUMBER baseline{0, static_cast<BYTE>(first), 0};
    test.workers[1] = CreateThread(nullptr, 0, work, nullptr, 0, nullptr);
    check(test.workers[1] != nullptr, "cannot start second worker");
    for (auto thread : test.workers)
        check(SetThreadIdealProcessorEx(thread, &baseline, nullptr), "cannot set baseline hint");

    // Sample promptly before Windows can park the chosen core again.
    check(V3ScheduleSample() == 0, "first sample must establish a baseline");
    const auto initial = sample(expected);
    const unsigned initial_budget = v3::caller_cpu_budget();
    check(initial_budget && initial_budget <= cores, "budget exceeds physical cores");
    check(cores > 1 ? initial >= 2 : initial == 1, "initial placement failed");
    check(SetProcessAffinityMask(GetCurrentProcess(), single), "cannot narrow process affinity");
    const auto narrow = sample(1);
    const unsigned narrow_budget = v3::caller_cpu_budget();
    check(narrow_budget == 1, "pool budget ignores a one-CPU mask");
    check(narrow == 1, "expected one hint under a one-CPU mask");

    check(SetProcessAffinityMask(GetCurrentProcess(), test.original), "cannot restore process affinity");
    const auto expanded = sample(expected);
    const unsigned expanded_budget = v3::caller_cpu_budget();
    check(expanded_budget && expanded_budget <= cores, "invalid restored budget");
    if (cores > 1) {
        check(expanded >= 2, "scheduler did not expand after mask restoration");
        check(ideal(test.workers[0]) != ideal(test.workers[1]), "workers share a CPU hint");
    } else {
        check(expanded == 1, "single-core placement changed");
    }
    V3ScheduleStop();
    for (HANDLE thread : test.workers)
        check(ideal(thread) == first, "stop did not restore the original hint");
    DWORD before = 0, after = 0;
    check(GetProcessHandleCount(GetCurrentProcess(), &before), "cannot count process handles");
    for (int i = 0; i < 4; ++i) {
        check(V3ScheduleSample() == 0, "rediscovery must establish a new baseline");
        V3ScheduleStop();
    }
    check(GetProcessHandleCount(GetCurrentProcess(), &after) && after <= before,
          "thread discovery leaked handles");
    std::printf("PASS allowed=%d physical=%u hints=%u/%u/%u budget=%u/%u/%u restored=yes\n",
                std::popcount(test.original), cores, initial, narrow, expanded,
                initial_budget, narrow_budget, expanded_budget);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL scheduler: %s\n", e.what());
    return 1;
}
