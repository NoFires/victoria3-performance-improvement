#pragma once
#include <cstdint>

namespace v3::save {
struct Buffer {
    uintptr_t data;
    int32_t capacity, size;
    uintptr_t owner;
};
struct Section {
    int32_t id;
    uint32_t padding;
    uintptr_t buffer;
};
static_assert(sizeof(Buffer) == 24 && sizeof(Section) == 16);

struct Projection {
    int final{}, previous{}, skipped{};
    int64_t copied{};
};

// At this reserve all 78 writers have finished. Only the temporary ZIP
// destination can combine allocations. Its projected peak must decrease.
constexpr int count = 78;
constexpr int capacity(const Buffer& dst, int request, int first, const int* lengths, bool reused,
                       Projection* early = nullptr) {
    if (first < 0 || first >= count || !lengths || dst.size < 0 || dst.size > dst.capacity ||
        !dst.data || lengths[first] <= 0 || dst.capacity >= dst.size + int64_t(lengths[first]))
        return request;
    const bool merge = early && !reused && request >= 1048576 && dst.capacity < 1048576;
    int64_t total = dst.size, cap = dst.capacity;
    Projection p{};
    for (int i = first; i < count; ++i) {
        const int64_t need = total + lengths[i];
        if (lengths[i] < 0 || need > INT32_MAX) return request;
        if (need > cap) {
            p.previous = static_cast<int>(cap);
            cap = need > 2 * total ? need : 2 * total;
            if (cap > INT32_MAX) return request;
            if (i == first) {
                if (cap != request) return request;
            } else {
                if (!merge) return request;
                ++p.skipped;
                p.copied += total;
            }
        }
        total = need;
    }
    const int slack = reused ? 4 * 1024 * 1024 : 4096;
    const auto rounded = (total + slack + 4095) & ~int64_t(4095);
    if (rounded >= cap) return request;
    if (p.skipped) {
        p.final = static_cast<int>(cap);
        *early = p;
    }
    return static_cast<int>(rounded);
}
} // namespace v3::save
