#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include "topology.hpp"

#include <algorithm>
#include <map>
#include <vector>

namespace {
v3::CpuSets cpus;

// Idea adapted from MIT-licensed Victoria 3 scheduler optimization (runtime-only, no affinity mask changes).
struct PowerThrottlingState {
    ULONG Version;
    ULONG ControlMask;
    ULONG StateMask;
};
constexpr ULONG kPowerThrottlingCurrentVersion = 1;
constexpr ULONG kPowerThrottlingExecutionSpeed = 0x1;
constexpr int kProcessPowerThrottling = 4;
constexpr int kThreadPowerThrottling = 3;
using SetProcessInfoFn = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
using SetThreadInfoFn = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);

bool process_ecoqos_attempted = false;

void disable_process_power_throttling() noexcept {
    if (process_ecoqos_attempted) return;
    process_ecoqos_attempted = true;
    const HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (!k32) return;
    const auto fn = reinterpret_cast<SetProcessInfoFn>(
        reinterpret_cast<void*>(GetProcAddress(k32, "SetProcessInformation")));
    if (!fn) return;
    PowerThrottlingState state{kPowerThrottlingCurrentVersion,
                               kPowerThrottlingExecutionSpeed,
                               0u};
    fn(GetCurrentProcess(), kProcessPowerThrottling, &state, sizeof(state));
}

void disable_thread_power_throttling(HANDLE thread) noexcept {
    static const SetThreadInfoFn fn = []() noexcept -> SetThreadInfoFn {
        const HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        if (!k32) return nullptr;
        return reinterpret_cast<SetThreadInfoFn>(
            reinterpret_cast<void*>(GetProcAddress(k32, "SetThreadInformation")));
    }();
    if (!fn || !thread) return;
    PowerThrottlingState state{kPowerThrottlingCurrentVersion,
                               kPowerThrottlingExecutionSpeed,
                               0u};
    fn(thread, kThreadPowerThrottling, &state, sizeof(state));
}

int thread_priority_tier(HANDLE thread) noexcept {
    const int prio = GetThreadPriority(thread);
    if (prio == THREAD_PRIORITY_ERROR_RETURN) return 0;
    return prio >= THREAD_PRIORITY_NORMAL ? 1 : 0;
}

struct Thread {
    HANDLE handle = nullptr;
    ULONG64 last = 0, delta = 0;
    int priority_tier = 0;
    bool sampled = false, hinted = false, ecoqos_cleared = false;
    PROCESSOR_NUMBER original{}, current{};

    void restore() {
        if (hinted && SetThreadIdealProcessorEx(handle, &original, nullptr)) hinted = false;
    }
    bool place() {
        GROUP_AFFINITY allowed{};
        ULONG selected = 0;
        // Preserve explicit thread CPU sets. Hard affinity is never changed.
        if (!GetThreadSelectedCpuSets(handle, nullptr, 0, &selected) || selected ||
            !GetThreadGroupAffinity(handle, &allowed)) return false;
        PROCESSOR_NUMBER target = current;
        if (!hinted && !GetThreadIdealProcessorEx(handle, &target)) return false;
        auto* core = v3::choose_core(cpus.cores, allowed, target);
        if (!core) return false;
        if (!hinted || target.Group != current.Group || target.Number != current.Number) {
            if (!SetThreadIdealProcessorEx(handle, &target, hinted ? nullptr : &original))
                return false;
            current = target;
            hinted = true;
        }
        if (!ecoqos_cleared) {
            ecoqos_cleared = true;
            disable_thread_power_throttling(handle);
        }
        core->taken = true;
        return true;
    }
    ~Thread() { if (handle) CloseHandle(handle); }
};

// All calls are serialized by the host. Keep the actual handles for restoration,
// since a terminated thread's numeric ID can be assigned to a different thread.
std::map<DWORD, Thread> threads;
std::vector<Thread*> ranked;
ULONGLONG discover_at = 0;

void discover(DWORD caller) {
    const DWORD pid = GetCurrentProcessId();
    const auto track = [=](DWORD id) {
        if (!id || id == caller || threads.contains(id)) return;
        auto& t = threads[id];
        t.handle = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | THREAD_SET_INFORMATION |
                              SYNCHRONIZE, FALSE, id);
        if (!t.handle || GetProcessIdOfThread(t.handle) != pid) threads.erase(id);
    };

    // Toolhelp remaps the system-wide snapshot for each Thread32Next.
    using Next = LONG (NTAPI*)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, HANDLE*);
    static const auto next = reinterpret_cast<Next>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNextThread")));
    if (next) {
        Thread cursor;
        for (;;) {
            HANDLE handle = nullptr;
            const LONG status = next(GetCurrentProcess(), cursor.handle,
                                     THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &handle);
            if (status == static_cast<LONG>(0x8000001a)) return; // STATUS_NO_MORE_ENTRIES
            if (status != 0 || !handle) break;
            if (cursor.handle) CloseHandle(cursor.handle);
            cursor.handle = handle;
            track(GetThreadId(handle));
        }
    }
    struct Snapshot {
        HANDLE handle = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        ~Snapshot() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } snapshot;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (snapshot.handle == INVALID_HANDLE_VALUE || !Thread32First(snapshot.handle, &entry)) return;
    do {
        if (entry.th32OwnerProcessID == pid) track(entry.th32ThreadID);
    } while (Thread32Next(snapshot.handle, &entry));
}
} // namespace

extern "C" __declspec(dllexport) void __stdcall V3ScheduleStop() {
    for (auto& [id, t] : threads) t.restore();
    threads.clear();
    cpus.cores.clear();
    ranked.clear();
    discover_at = 0;
}

extern "C" __declspec(dllexport) unsigned __stdcall V3ScheduleSample() try {
    disable_process_power_throttling();
    if (!cpus.refresh()) {
        V3ScheduleStop();
        return 0;
    }
    const DWORD caller = GetCurrentThreadId();
    std::erase_if(threads, [](const auto& item) {
        return WaitForSingleObject(item.second.handle, 0) == WAIT_OBJECT_0;
    });
    // Poll faster while under-assigned, then relax once all physical cores are placed.
    const auto now = GetTickCount64();
    const bool discovered = now >= discover_at;
    if (discovered) {
        discover(caller);
    }
    ranked.clear();
    for (auto& [id, t] : threads) {
        ULONG64 cycles = 0;
        if (id == caller || !QueryThreadCycleTime(t.handle, &cycles)) {
            t.restore();
            t.sampled = false;
            continue;
        }
        if (t.sampled && cycles > t.last) {
            t.delta = cycles - t.last;
            t.priority_tier = thread_priority_tier(t.handle);
            ranked.push_back(&t);
        } else t.restore();
        t.last = cycles;
        t.sampled = true;
    }
    // Keep NORMAL+ threads (main/logic & N pool) ahead of BELOW_NORMAL background workers
    // so isolated BN threads cannot steal P-core ideal hints. Equal pairs stay TID-ordered.
    std::stable_sort(ranked.begin(), ranked.end(), [](const Thread* a, const Thread* b) {
        if (a->priority_tier != b->priority_tier) return a->priority_tier > b->priority_tier;
        return a->delta > b->delta;
    });
    // cpus.cores is sorted by EfficiencyClass descending and filtered by allowed
    // process CPU sets/affinity, so busiest threads claim P-cores first before E-cores.
    unsigned assigned = 0;
    for (auto* t : ranked) {
        if (assigned < cpus.cores.size() && t->place()) ++assigned;
        else t->restore();
    }
    if (discovered) {
        discover_at = now + (assigned < cpus.cores.size() ? 2500ULL : 15000ULL);
    }
    return assigned;
} catch (...) {
    V3ScheduleStop();
    return 0;
}
