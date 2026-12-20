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
    std::vector<v3::Core> cores;
    SYSTEM_CPU_SET_INFORMATION info{};
    auto& cpu = info.CpuSet;
    cpu.Parked = 1;
    v3::include_cpu(cores, info);
    cpu.Parked = 0;
    cpu.Allocated = 1;
    v3::include_cpu(cores, info);
    check(cores.empty(), "unavailable CPU accepted");
    cpu.AllocatedToTargetProcess = 1;
    v3::include_cpu(cores, info);
    cpu.LogicalProcessorIndex = 1;
    v3::include_cpu(cores, info);
    cpu.LogicalProcessorIndex = 2;
    cpu.CoreIndex = 1;
    cpu.EfficiencyClass = 1;
    v3::include_cpu(cores, info);
    GROUP_AFFINITY allowed{6, 0, {}};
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
    check(cores.size() == 96 && v3::choose_core(cores, allowed, target) &&
          target.Group == 1 && target.Number == 31, "processor group collision");
    allowed.Mask = 0;
    check(!v3::choose_core(cores, allowed, target), "empty affinity accepted");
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
    while (!finished.load(std::memory_order_relaxed)) {
        for (unsigned i = 0; i < 4096; ++i) YieldProcessor();
        Sleep(1);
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

unsigned sample() {
    // A topology refresh may invalidate the previous cycle baseline.
    Sleep(1050);
    unsigned assigned = V3ScheduleSample();
    if (!assigned) {
        Sleep(1050);
        assigned = V3ScheduleSample();
    }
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
    const auto first = static_cast<BYTE>(std::countr_zero(test.original));
    const DWORD_PTR single = DWORD_PTR{1} << first;
    // Give both threads a known original hint that also survives the restricted mask.
    PROCESSOR_NUMBER baseline{0, first, 0};
    for (auto& thread : test.workers) {
        thread = CreateThread(nullptr, 0, work, nullptr, 0, nullptr);
        check(thread && SetThreadIdealProcessorEx(thread, &baseline, nullptr), "cannot start worker");
    }
    check(V3ScheduleSample() == 0, "first sample must establish a baseline");
    const auto initial = sample();
    check(cores > 1 ? initial >= 2 : initial == 1, "initial placement failed");

    check(SetProcessAffinityMask(GetCurrentProcess(), single), "cannot narrow process affinity");
    const auto narrow = sample();
    check(narrow == 1, "expected one hint under a one-CPU mask");

    check(SetProcessAffinityMask(GetCurrentProcess(), test.original), "cannot restore process affinity");
    const auto expanded = sample();
    if (cores > 1) {
        check(expanded >= 2, "scheduler did not expand after mask restoration");
        check(ideal(test.workers[0]) != ideal(test.workers[1]), "workers share a CPU hint");
    } else {
        check(expanded == 1, "single-core placement changed");
    }
    V3ScheduleStop();
    for (HANDLE thread : test.workers)
        check(ideal(thread) == first, "stop did not restore the original hint");
    std::printf("PASS allowed=%d physical=%u hints=%u/%u/%u restored=yes\n",
                std::popcount(test.original), cores, initial, narrow, expanded);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL scheduler: %s\n", e.what());
    return 1;
}
