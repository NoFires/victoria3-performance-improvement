#pragma once

#include <cstdint>
#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_performance.h"

// The startup thread copies the committed selections before releasing the game.
// No plugin-owned service pointer is consulted by a simulation worker.
namespace v3 {
struct TaskSelection {
    bool memory, diagnostics;
    const V3PerfSimulationV1* simulation;
    const V3PerfRenderingV1* rendering;
    std::uint64_t requested = 0;
};
}
bool V3StartTasks(std::uint64_t mode, bool record, v3::TaskSelection selected);
