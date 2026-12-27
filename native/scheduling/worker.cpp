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

struct Thread {
    HANDLE handle = nullptr;
    ULONG64 last = 0, delta = 0;
    bool sampled = false, hinted = false;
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
    struct Snapshot {
        HANDLE handle = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        ~Snapshot() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } snapshot;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (snapshot.handle == INVALID_HANDLE_VALUE || !Thread32First(snapshot.handle, &entry)) return;
    do {
        const DWORD id = entry.th32ThreadID;
        if (entry.th32OwnerProcessID != pid || id == caller || threads.contains(id)) continue;
        auto& t = threads[id];
        t.handle = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | THREAD_SET_INFORMATION |
                              SYNCHRONIZE, FALSE, id);
        if (!t.handle || GetProcessIdOfThread(t.handle) != pid) threads.erase(id);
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
    if (!cpus.refresh()) {
        V3ScheduleStop();
        return 0;
    }
    const DWORD caller = GetCurrentThreadId();
    std::erase_if(threads, [](const auto& item) {
        return WaitForSingleObject(item.second.handle, 0) == WAIT_OBJECT_0;
    });
    // A full system thread snapshot is expensive. Existing handles suffice
    // between worker-pool changes, while new threads get default OS scheduling.
    const auto now = GetTickCount64();
    if (now >= discover_at) {
        discover(caller);
        discover_at = now + 15000;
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
            ranked.push_back(&t);
        } else t.restore();
        t.last = cycles;
        t.sampled = true;
    }
    std::sort(ranked.begin(), ranked.end(), [](const Thread* a, const Thread* b) {
        return a->delta > b->delta;
    });
    unsigned assigned = 0;
    for (auto* t : ranked) {
        if (assigned < cpus.cores.size() && t->place()) ++assigned;
        else t->restore();
    }
    return assigned;
} catch (...) {
    V3ScheduleStop();
    return 0;
}
