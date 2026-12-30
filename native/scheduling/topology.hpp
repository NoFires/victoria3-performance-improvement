#pragma once

#include <algorithm>
#include <bit>
#include <vector>
#include <windows.h>

#ifdef __MINGW32__
// MinGW 13 ships the import library and record type but omits this declaration.
extern "C" WINBASEAPI BOOL WINAPI GetSystemCpuSetInformation(
    PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
extern "C" WINBASEAPI BOOL WINAPI GetProcessDefaultCpuSets(HANDLE, PULONG, ULONG, PULONG);
extern "C" WINBASEAPI BOOL WINAPI GetThreadSelectedCpuSets(HANDLE, PULONG, ULONG, PULONG);
#endif

namespace v3 {
struct Core {
    WORD group;
    BYTE index, efficiency;
    KAFFINITY siblings;
    bool taken = false;
};

inline void include_cpu(std::vector<Core>& cores, const SYSTEM_CPU_SET_INFORMATION& info) {
    const auto& c = info.CpuSet;
    // Keep Parked cores: Windows 11 dynamically parks idle laptop cores and wakes them under load.
    if ((c.Allocated && !c.AllocatedToTargetProcess) ||
        c.LogicalProcessorIndex >= sizeof(KAFFINITY) * 8) return;
    const auto bit = KAFFINITY{1} << c.LogicalProcessorIndex;
    for (auto& core : cores) {
        if (core.group == c.Group && core.index == c.CoreIndex) {
            core.siblings |= bit;
            return;
        }
    }
    cores.push_back({c.Group, c.CoreIndex, c.EfficiencyClass, bit});
}

inline void sort_cores_by_efficiency(std::vector<Core>& cores) noexcept {
    std::stable_sort(cores.begin(), cores.end(), [](const Core& a, const Core& b) noexcept {
        if (a.efficiency != b.efficiency) return a.efficiency > b.efficiency;
        if (a.group != b.group) return a.group < b.group;
        return a.index < b.index;
    });
}

inline void restrict_cores_to_group_mask(std::vector<Core>& cores, WORD group,
                                         KAFFINITY mask) noexcept {
    if (!mask) {
        cores.clear();
        return;
    }
    std::erase_if(cores, [group, mask](Core& core) noexcept {
        if (core.group != group) return true;
        core.siblings &= mask;
        return core.siblings == 0;
    });
}

inline bool cpu_set_id_allowed(const std::vector<ULONG>& ids,
                               const std::vector<ULONG>& selected,
                               ULONG id) noexcept {
    return (ids.empty() || std::find(ids.begin(), ids.end(), id) != ids.end()) &&
           (selected.empty() || std::find(selected.begin(), selected.end(), id) != selected.end());
}

inline bool build_cores_from_cpu_sets(std::vector<Core>& cores, const BYTE* data, ULONG size,
                                      const std::vector<ULONG>& ids,
                                      const std::vector<ULONG>& selected) {
    cores.clear();
    if (!data || !size) return false;
    for (ULONG offset = 0; offset < size;) {
        if (size - offset < 8) return false;
        const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(data + offset);
        if (info->Size < 8 || info->Size > size - offset) return false;
        offset += info->Size;
        if (info->Type != CpuSetInformation) continue;
        if (info->Size < sizeof(*info)) return false;
        if (cpu_set_id_allowed(ids, selected, info->CpuSet.Id))
            include_cpu(cores, *info);
    }
    sort_cores_by_efficiency(cores);
    return !cores.empty();
}

// Only apply a single-group process affinity mask when the process occupies
// exactly one processor group. Never project a group-relative mask onto others.
inline bool query_single_group_process_affinity(HANDLE process, GROUP_AFFINITY& out) noexcept {
    out = {};
    USHORT group_count = 1;
    WORD group = 0;
    if (!GetProcessGroupAffinity(process, &group_count, &group) || group_count != 1)
        return false;
    DWORD_PTR proc_mask = 0;
    DWORD_PTR sys_mask = 0;
    if (!GetProcessAffinityMask(process, &proc_mask, &sys_mask) || !proc_mask || !sys_mask)
        return false;
    out.Group = group;
    out.Mask = static_cast<KAFFINITY>(proc_mask);
    return true;
}

// The scheduler uses process defaults intersected with process affinity when
// single-group. A helper pool also respects the caller's narrower selection
// without changing any Windows placement settings.
struct CpuSets {
    std::vector<Core> cores;
    std::vector<BYTE> data;
    std::vector<ULONG> ids, selected;

    bool allows(ULONG id) const noexcept {
        return cpu_set_id_allowed(ids, selected, id);
    }

    bool refresh(HANDLE caller = nullptr) {
        cores.clear();
        const auto process = GetCurrentProcess();
        ULONG size = 0, count = 0;
        if (!GetProcessDefaultCpuSets(process, nullptr, 0, &count) && !count) return false;
        ids.resize(count);
        if (count && !GetProcessDefaultCpuSets(process, ids.data(), count, &count)) return false;
        ids.resize(count);
        selected.clear();
        if (caller) {
            count = 0;
            if (!GetThreadSelectedCpuSets(caller, nullptr, 0, &count) && !count) return false;
            selected.resize(count);
            if (count && !GetThreadSelectedCpuSets(caller, selected.data(), count, &count)) return false;
            selected.resize(count);
        }
        GetSystemCpuSetInformation(nullptr, 0, &size, process, 0);
        if (!size) return false;
        data.resize(size);
        if (!GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(
                data.data()), size, &size, process, 0)) return false;
        if (!build_cores_from_cpu_sets(cores, data.data(), size, ids, selected)) return false;
        GROUP_AFFINITY proc_affinity{};
        if (query_single_group_process_affinity(process, proc_affinity))
            restrict_cores_to_group_mask(cores, proc_affinity.Group, proc_affinity.Mask);
        return !cores.empty();
    }

    unsigned budget(const GROUP_AFFINITY& allowed) const noexcept {
        unsigned count = 0;
        for (const auto& core : cores) {
            if (core.group == allowed.Group && (core.siblings & allowed.Mask)) ++count;
        }
        return count ? count : 1u;
    }
};

// Never project a group-relative mask onto another group. Missing or conflicting
// placement information permits just the caller.
inline unsigned caller_cpu_budget() noexcept try {
    const auto caller = GetCurrentThread();
    GROUP_AFFINITY allowed{};
    if (!GetThreadGroupAffinity(caller, &allowed) || !allowed.Mask) return 1;
    CpuSets sets;
    return sets.refresh(caller) ? sets.budget(allowed) : 1;
} catch (...) {
    return 1;
}

// Idea adapted from MIT-licensed Victoria 3 hybrid P+E core sizing formula.
// Returns 0 (keep game default) unless the CPU is hybrid with >=4 P-cores and >=4 E-cores.
constexpr unsigned recommended_hybrid_taskthreads(unsigned phys_p, unsigned phys_e) noexcept {
    if (phys_p < 4u || phys_e < 4u) return 0u;
    const unsigned total = phys_p + phys_e;
    const unsigned weighted = ((phys_p + phys_e / 2u) * 5u - 1u) / 4u;
    return total - 1u < weighted ? total - 1u : weighted;
}

// Stay in the thread's current group. Preserve a placement among equally fast cores.
inline Core* choose_core(std::vector<Core>& cores, const GROUP_AFFINITY& allowed,
                         PROCESSOR_NUMBER& target) {
    Core* best = nullptr;
    const auto previous = target.Group == allowed.Group && target.Number < sizeof(KAFFINITY) * 8
        ? allowed.Mask & (KAFFINITY{1} << target.Number) : 0;
    for (auto& core : cores) {
        if (core.taken || core.group != allowed.Group || !(core.siblings & allowed.Mask))
            continue;
        if (!best || core.efficiency > best->efficiency ||
            (core.efficiency == best->efficiency && (core.siblings & previous)))
            best = &core;
    }
    if (best) {
        auto mask = best->siblings & allowed.Mask;
        if (!(mask & previous))
            target = {best->group, static_cast<BYTE>(std::countr_zero(mask)), 0};
    }
    return best;
}
} // namespace v3
