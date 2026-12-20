#define V3_POPULATION_BUILD
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../pop_batch.hpp"

#include <bit>
#include <optional>
#include <windows.h>

static_assert(sizeof(void*) == 8 && sizeof(V3Totals) == 32);

struct V3Population {
    uint32_t threads;
    size_t active;
    std::optional<v3::PopBatch> batch;
};

static size_t automatic_threads(size_t count) {
    const size_t blocks = (count + v3::PopBatch::grain - 1) / v3::PopBatch::grain;
    if (blocks < v3::PopBatch::min_parallel_blocks) return 1;
    DWORD_PTR mask, system;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &mask, &system)) return 1;
    const size_t available = mask ? std::popcount(mask) : GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    // Budget at least two blocks per participant to amortize dispatch.
    return std::max<size_t>(1, std::min(available, blocks / 2));
}

V3Population* v3_population_create(uint32_t threads) try {
    if (threads > 64) return nullptr;
    return new V3Population{threads, 0, {}};
} catch (...) {
    return nullptr;
}

int v3_population_update(V3Population* handle, const V3Pop* rows, size_t count,
                         const V3Totals** view, size_t* length) try {
    if (view) *view = nullptr;
    if (length) *length = 0;
    // A single state must accommodate every row at maximum workforce and dependents.
    if (!handle || !view || !length || (!rows && count) ||
        count > UINT64_MAX / (2ULL * UINT32_MAX)) return 0;
    if (!count) {
        handle->batch.reset();
        return 1;
    }
    const size_t threads = handle->threads ? handle->threads : automatic_threads(count);
    if (!handle->batch || handle->active != threads) {
        handle->batch.emplace(threads);
        handle->active = threads;
    }
    const auto& result = handle->batch->update({rows, count});
    *view = result.data();
    *length = result.size();
    return 1;
} catch (...) {
    return 0;
}

void v3_population_destroy(V3Population* handle) {
    delete handle;
}
