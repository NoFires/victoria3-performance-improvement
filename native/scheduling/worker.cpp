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

#ifdef __MINGW32__
// MinGW 13 ships the import library and record type but omits this declaration.
extern "C" WINBASEAPI BOOL WINAPI GetSystemCpuSetInformation(
    PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
extern "C" WINBASEAPI BOOL WINAPI GetProcessDefaultCpuSets(HANDLE, PULONG, ULONG, PULONG);
extern "C" WINBASEAPI BOOL WINAPI GetThreadSelectedCpuSets(HANDLE, PULONG, ULONG, PULONG);
#endif

namespace {
std::vector<v3::Core> cores;

bool refresh_cores() {
    static std::vector<BYTE> data;
    static std::vector<ULONG> ids;
    const auto process = GetCurrentProcess();
    ULONG size = 0, count = 0;
    if (!GetProcessDefaultCpuSets(process, nullptr, 0, &count) && !count) return false;
    ids.resize(count);
    if (count && !GetProcessDefaultCpuSets(process, ids.data(), count, &count)) return false;
    ids.resize(count);
    GetSystemCpuSetInformation(nullptr, 0, &size, process, 0);
    if (!size) return false;
    data.resize(size);
    if (!GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(
            data.data()), size, &size, process, 0)) return false;
    cores.clear();
    for (ULONG offset = 0; offset < size;) {
        if (size - offset < 8) return false;
        auto* info = reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(data.data() + offset);
        if (info->Size < 8 || info->Size > size - offset) return false;
        offset += info->Size;
        if (info->Type != CpuSetInformation) continue;
        if (info->Size < sizeof(*info)) return false;
        if (ids.empty() || std::find(ids.begin(), ids.end(), info->CpuSet.Id) != ids.end())
            v3::include_cpu(cores, *info);
    }
    return !cores.empty();
}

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
        auto* core = v3::choose_core(cores, allowed, target);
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
    cores.clear();
    ranked.clear();
    discover_at = 0;
}

extern "C" __declspec(dllexport) unsigned __stdcall V3ScheduleSample() try {
    if (!refresh_cores()) {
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
        if (assigned < cores.size() && t->place()) ++assigned;
        else t->restore();
    }
    return assigned;
} catch (...) {
    V3ScheduleStop();
    return 0;
}
