#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::stream_save {

struct Buffer {
    std::uintptr_t data;
    std::int32_t capacity;
    std::int32_t size;
    std::uintptr_t owner;
};
static_assert(sizeof(Buffer) == 24);

struct Section {
    std::int32_t id;
    std::uint32_t padding;
    Buffer* buf;
};
static_assert(sizeof(Section) == 16);

inline constexpr std::uint32_t kRingCap = 0x8000u;  // 32 KiB DEFLATE history window.
inline constexpr std::uint32_t kRingMask = kRingCap - 1u;
inline constexpr std::size_t kInlineSegs = 128u;
inline constexpr std::int32_t kMaxSegs = 4096;
inline constexpr std::uint64_t kMaxStreamSize = 0x7fffffffULL;  // Signed 32-bit IFile offsets.

// Pure read-only virtual stream backing Victoria 3's IFile vtable during format 2/3 zipping.
// Segment 0 is a non-owning view of the metadata prefix; segments 1..N are detached Buffer*
// pointers released via `release_fn` as soon as their last byte is copied to the caller.
class VirtualSaveStream {
public:
    struct Seg {
        Buffer* buf = nullptr;
        const std::uint8_t* data = nullptr;
        std::uint32_t size = 0;
        std::uint32_t capacity = size;
    };

    using ReleaseFn = void (*)(Buffer**) noexcept;

    VirtualSaveStream(const std::uint8_t* meta_data, std::uint32_t meta_size,
                      Seg* segs, std::uint32_t seg_count,
                      std::uint8_t* ring, ReleaseFn release_fn) noexcept
        : meta_data_(meta_data),
          meta_size_(meta_size),
          segs_(segs),
          seg_count_(seg_count),
          ring_(ring),
          release_fn_(release_fn) {
        std::uint64_t total = meta_size_;
        for (std::uint32_t i = 0; i < seg_count_; ++i) {
            total += segs_[i].size;
        }
        total_size_ = total;
    }

    ~VirtualSaveStream() noexcept { release_all(); }

    VirtualSaveStream(const VirtualSaveStream&) = delete;
    VirtualSaveStream& operator=(const VirtualSaveStream&) = delete;

    std::int64_t get_size() const noexcept { return static_cast<std::int64_t>(total_size_); }

    std::int64_t tell() const noexcept {
        return static_cast<std::int64_t>(cursor_ - replay_rem_);
    }

    bool seek(std::int64_t pos) noexcept {
        if (pos < 0) {
            ++seek_fails_;
            return false;
        }
        const std::uint64_t upos = static_cast<std::uint64_t>(pos);
        if (upos > total_size_) {
            ++seek_fails_;
            return false;
        }
        const std::uint64_t logical = cursor_ - replay_rem_;
        if (upos == logical) return true;
        if (upos <= cursor_ && (cursor_ - upos) <= ring_filled_) {
            replay_rem_ = static_cast<std::uint32_t>(cursor_ - upos);
            return true;
        }
        ++seek_fails_;
        return false;
    }

    bool read(void* dst, std::uint32_t len) noexcept {
        if (len == 0u) return true;
        if (!dst) return false;
        const std::uint64_t logical = cursor_ - replay_rem_;
        if (logical > total_size_ || static_cast<std::uint64_t>(len) > total_size_ - logical) {
            return false;
        }

        auto* out = static_cast<std::uint8_t*>(dst);
        std::uint32_t rem = len;

        // Phase 1: replay backward-seek dictionary bytes from the 32 KiB rolling tail ring.
        if (replay_rem_ > 0u) {
            const std::uint32_t take = std::min(rem, replay_rem_);
            const std::uint32_t start = (ring_write_ + kRingCap - replay_rem_) & kRingMask;
            const std::uint32_t first = std::min(take, kRingCap - start);
            std::memcpy(out, ring_ + start, first);
            if (take > first) {
                std::memcpy(out + first, ring_, take - first);
            }
            out += take;
            rem -= take;
            replay_rem_ -= take;
        }

        // Phase 2: consume forward bytes sequentially, releasing each detached segment once drained.
        const auto forward = rem;
        while (rem > 0u) {
            drain_empty_segments();
            if (seg_idx_ == 0u) {
                if (seg_off_ >= meta_size_) {
                    seg_idx_ = 1u;
                    seg_off_ = 0u;
                    continue;
                }
                const std::uint32_t take = std::min(rem, meta_size_ - seg_off_);
                const std::uint8_t* src = meta_data_ + seg_off_;
                std::memcpy(out, src, take);
                out += take;
                rem -= take;
                seg_off_ += take;
                cursor_ += take;
                if (seg_off_ == meta_size_) {
                    seg_idx_ = 1u;
                    seg_off_ = 0u;
                }
            } else {
                const std::uint32_t i = seg_idx_ - 1u;
                if (i >= seg_count_) return false;
                Seg& seg = segs_[i];
                const std::uint32_t take = std::min(rem, seg.size - seg_off_);
                const std::uint8_t* src = seg.data + seg_off_;
                std::memcpy(out, src, take);
                out += take;
                rem -= take;
                seg_off_ += take;
                cursor_ += take;
                if (seg_off_ == seg.size) {
                    release_seg(i);
                    ++seg_idx_;
                    seg_off_ = 0u;
                }
            }
        }

        // Only the final 32 KiB of this read can be replayed. Source segments may be gone.
        append_ring(out - forward, forward);
        drain_empty_segments();
        return true;
    }

    void release_all() noexcept {
        if (!segs_) return;
        for (std::uint32_t i = 0; i < seg_count_; ++i) {
            if (segs_[i].buf) release_seg(i);
        }
        // dispatch_zip may free the overflow descriptors before our destructor runs.
        segs_ = nullptr;
        seg_count_ = 0u;
    }

    std::uint32_t freed_count() const noexcept { return freed_count_; }
    std::uint64_t seek_fails() const noexcept { return seek_fails_; }

    std::uint32_t unfreed_count() const noexcept {
        std::uint32_t n = 0u;
        for (std::uint32_t i = 0; i < seg_count_; ++i) {
            if (segs_[i].buf) ++n;
        }
        return n;
    }

private:
    void append_ring(const std::uint8_t* src, std::uint32_t n) noexcept {
        if (!ring_ || n == 0u) return;
        if (n >= kRingCap) {
            std::memcpy(ring_, src + (n - kRingCap), kRingCap);
            ring_write_ = 0u;
            ring_filled_ = kRingCap;
            return;
        }
        const std::uint32_t first = std::min(n, kRingCap - ring_write_);
        std::memcpy(ring_ + ring_write_, src, first);
        if (n > first) {
            std::memcpy(ring_, src + first, n - first);
        }
        ring_write_ = (ring_write_ + n) & kRingMask;
        ring_filled_ = std::min(kRingCap, ring_filled_ + n);
    }

    void release_seg(std::uint32_t i) noexcept {
        Seg& seg = segs_[i];
        if (!seg.buf) return;
        seg.data = nullptr;
        seg.size = 0u;
        Buffer* slot = seg.buf;
        seg.buf = nullptr;
        if (release_fn_) release_fn_(&slot);
        ++freed_count_;
    }

    void drain_empty_segments() noexcept {
        while (seg_idx_ >= 1u && seg_idx_ <= seg_count_) {
            Seg& seg = segs_[seg_idx_ - 1u];
            if (seg.size != 0u) break;
            if (seg.buf) release_seg(seg_idx_ - 1u);
            ++seg_idx_;
            seg_off_ = 0u;
        }
    }

    const std::uint8_t* meta_data_ = nullptr;
    std::uint32_t meta_size_ = 0u;
    Seg* segs_ = nullptr;
    std::uint32_t seg_count_ = 0u;
    std::uint8_t* ring_ = nullptr;
    ReleaseFn release_fn_ = nullptr;
    std::uint64_t total_size_ = 0u;
    std::uint64_t cursor_ = 0u;
    std::uint32_t seg_idx_ = 0u;
    std::uint32_t seg_off_ = 0u;
    std::uint32_t ring_write_ = 0u;
    std::uint32_t ring_filled_ = 0u;
    std::uint32_t replay_rem_ = 0u;
    std::uint32_t freed_count_ = 0u;
    std::uint64_t seek_fails_ = 0u;
};

// Pure pointer/range validation helper shared by stream_save.cpp and stream_save_test.cpp.
inline bool ranges_overlap(std::uintptr_t a, std::size_t a_len,
                           std::uintptr_t b, std::size_t b_len) noexcept {
    if (a_len == 0u || b_len == 0u) return false;
    if (a > UINTPTR_MAX - a_len || b > UINTPTR_MAX - b_len) return true;
    return a < b + b_len && b < a + a_len;
}

inline bool validate_buffer_shape(const Buffer& b, std::uintptr_t expected_owner,
                                  bool require_nonempty) noexcept {
    if (b.owner != expected_owner) return false;
    if (b.size < 0 || b.capacity < b.size) return false;
    if (require_nonempty && b.size == 0) return false;
    if ((b.size > 0 || b.capacity > 0) && b.data == 0) return false;
    if (b.capacity > 0 && b.data > UINTPTR_MAX - static_cast<std::size_t>(b.capacity)) return false;
    return true;
}

inline bool validate_unique_and_disjoint(const Buffer& meta,
                                         const VirtualSaveStream::Seg* segs,
                                         std::uint32_t seg_count,
                                         std::uintptr_t* scratch_ptrs) noexcept {
    const auto data = [segs](std::uintptr_t i) {
        return reinterpret_cast<std::uintptr_t>(segs[i].data);
    };
    for (std::uint32_t i = 0; i < seg_count; ++i) {
        const std::uintptr_t p = reinterpret_cast<std::uintptr_t>(segs[i].buf);
        scratch_ptrs[i] = p;
        if (ranges_overlap(meta.data, meta.capacity, data(i), segs[i].capacity)) {
            return false;
        }
    }
    std::sort(scratch_ptrs, scratch_ptrs + seg_count);
    for (std::uint32_t i = 1; i < seg_count; ++i) {
        if (scratch_ptrs[i] == scratch_ptrs[i - 1]) return false;
    }
    // A detached buffer owns its whole allocation. Check it without changing stream order.
    for (std::uint32_t i = 0; i < seg_count; ++i) scratch_ptrs[i] = i;
    std::sort(scratch_ptrs, scratch_ptrs + seg_count,
              [data](auto a, auto b) { return data(a) < data(b); });
    for (std::uint32_t i = 1; i < seg_count; ++i) {
        const auto prev = scratch_ptrs[i - 1];
        const auto begin = data(prev);
        const auto next = data(scratch_ptrs[i]);
        if (begin && (next == begin || next - begin < segs[prev].capacity)) return false;
    }
    return true;
}

// Runtime hook lifecycle (implemented in stream_save.cpp).
// `hook_zip`: pass true in Release, false in V3_PROFILE where join_deflate owns 0x3ba8dd0
// and delegates ret == image + 0x36868bd to dispatch_zip().
using ZipFn = bool (*)(unsigned char*, unsigned char*, const void*, int, int);

bool prepare(unsigned char* base, bool enabled, bool hook_zip = true);
bool writing_binary() noexcept;
bool dispatch_zip(unsigned char* archive, unsigned char* input, const void* name,
                  int method, int level, ZipFn orig_zip);
// Writes 6 unsigned long long values:
// [0]=saves_streamed, [1]=fallbacks, [2]=segs_freed, [3]=bytes_streamed,
// [4]=peak_bytes_saved, [5]=seek_fails.
void stats(unsigned long long* out) noexcept;

}  // namespace v3::stream_save
