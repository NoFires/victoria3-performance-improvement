#pragma once

#include <algorithm>
#include <bit>
#include <vector>
#include <windows.h>

namespace v3 {
struct Core {
    WORD group;
    BYTE index, efficiency;
    KAFFINITY siblings;
    bool taken = false;
};

inline void include_cpu(std::vector<Core>& cores, const SYSTEM_CPU_SET_INFORMATION& info) {
    const auto& c = info.CpuSet;
    if (c.Parked || (c.Allocated && !c.AllocatedToTargetProcess) ||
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
