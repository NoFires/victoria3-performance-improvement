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

constexpr int worker_default = 2 << 20;
constexpr int worker_capacity(const Buffer& dst, int request, int kib, int slot, int used, int slots) {
    if ((kib != 256 && kib != 512 && kib != 1024) || request != worker_default || dst.data || dst.size || dst.capacity ||
        slot != used || used < 0 || used >= slots || slots < 8 || slots > 16384) return request;
    return kib * 1024;
}

// One single-use first-block size hint per database, no retained task pointers.
// Use only native doubling steps up to 32 MiB and invalidate on a new session.
constexpr uint64_t first_hint(int bytes, uint64_t session) {
    if (bytes <= worker_default || bytes > (32 << 20) || session > UINT32_MAX) return 0;
    int cap = worker_default;
    while (cap < bytes) cap *= 2;
    return (session << 32) | static_cast<unsigned>(cap);
}
constexpr int first_capacity(uint64_t hint, uint64_t session) {
    return hint && (hint >> 32) == session ? static_cast<int>(hint & UINT32_MAX) : worker_default;
}

// States and interest groups must append at least the database end token.
// If this first write fills its request, fold in the next native doubling.
constexpr int database_capacity(const Buffer& dst, int request, int bytes) {
    if (dst.size != 12 || dst.capacity != 16 || request < 1048576 ||
        request > INT32_MAX / 4 || bytes != request - dst.size) return request;
    return 2 * request;
}

// Estimate once, from the completed prefix and current block only. Ignore all
// page-aligned capacities (including ours) so a miss grows normally.
constexpr int pop_capacity(const Buffer& dst, int request, int bytes, int done, int blocks) {
    const bool early = 4LL * done < blocks;
    if (done < (early ? 8 : 16) || blocks > 16384 ||
        (early ? 6LL : 3LL) * done < blocks || 2LL * done >= blocks ||
        dst.size <= 0 || dst.size > dst.capacity || !(dst.capacity & 4095) ||
        2LL * dst.size != request ||
        int64_t(dst.size) + bytes <= dst.capacity) return request;
    const int64_t mean = (int64_t(dst.size) + done - 1) / done;
    if (bytes < mean - mean / 8 || bytes > mean + mean / 8) return request;
    // One growth sooner, project from the prefix average. With blocks up to B
    // the next two native doublings require at least 2R-2B and 4R-6B.
    // Allow 40% growth, including unused slack in the current block for the suffix.
    if (early) {
        const int64_t block = (7 * mean + 4) / 5;
        const int64_t target = (dst.size + block * (blocks - done) + 4095) & ~int64_t(4095);
        if (target > 4LL * request - 6 * block || target > INT32_MAX / 4) return request;
        return static_cast<int>(target);
    }
    // Allow another block for the suffix and 50% for variation in unseen blocks.
    const int64_t block = bytes > mean ? bytes : mean;
    const int64_t tail = (block * (blocks - done + 1) * 3 + 1) / 2;
    const auto target = (dst.size + tail + 4095) & ~int64_t(4095);
    if (target < 5LL * request / 4 || target > 2 * (request - block) ||
        target > INT32_MAX / 2) return request;
    return static_cast<int>(target);
}

// The first large binary countries block can fill the destination exactly.
// Leave room for closing tokens and trailing fields. Larger tails grow normally.
constexpr int country_capacity(const Buffer& dst, int request, int bytes) {
    constexpr int slack = 64 * 1024;
    if (dst.size != 12 || dst.capacity != 16 || request < 1048576 ||
        request > INT32_MAX / 2 - slack || bytes != request - dst.size)
        return request;
    return request + slack;
}

struct Projection {
    int final{}, previous{}, skipped{};
    int64_t copied{};
};

// All 78 writers have finished. Only combine growths if the projected peak decreases.
constexpr int count = 78;
constexpr int capacity(const Buffer& dst, int request, int first, const int* lengths, bool reused,
                       Projection* early = nullptr) {
    if (first < 0 || first >= count || !lengths || dst.size < 0 || dst.size > dst.capacity ||
        !dst.data || lengths[first] <= 0 || dst.capacity >= dst.size + int64_t(lengths[first]))
        return request;
    const bool merge = early && request >= 1048576 && (reused || dst.capacity < 1048576);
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
