#pragma once

#include <windows.h>
#include <unknwn.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace v3::tex_share {

using Byte = unsigned char;
using Tag = std::uint64_t;

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
inline constexpr std::uintptr_t kRvaTexCreate2D = 0x3c94d80u;
inline constexpr std::uintptr_t kRvaTexCreate2DCall = 0x3c9119fu;
inline constexpr std::uintptr_t kRetTexCreate2D = 0x3c911a4u;
inline constexpr std::uintptr_t kRvaTexDtor = 0x3c94880u;
inline constexpr std::uintptr_t kRvaSubresHelper = 0x3c946e0u;
inline constexpr std::uintptr_t kRvaUsageMap = 0x3c94e23u;
inline constexpr std::uintptr_t kRvaDeviceCall = 0x3c94f2eu;
inline constexpr std::uintptr_t kRvaStoreTex = 0x3c953f1u;
inline constexpr std::uintptr_t kRvaBppFn = 0x3c64540u;
inline constexpr std::uintptr_t kRvaOwnsFlag = 0x3c91154u;
inline constexpr std::uintptr_t kRvaBlockTable = 0x544fc81u;

inline constexpr std::size_t kTexWidthOff = 0x18u;
inline constexpr std::size_t kTexHeightOff = 0x1cu;
inline constexpr std::size_t kTexArrayOff = 0x24u;
inline constexpr std::size_t kTexFmtOff = 0x28u;
inline constexpr std::size_t kTexSampleCountOff = 0x29u;
inline constexpr std::size_t kTexSampleQualityOff = 0x2au;
inline constexpr std::size_t kTexMipsOff = 0x2bu;
inline constexpr std::size_t kTexBindOff = 0x2cu;
inline constexpr std::size_t kTexUsageOff = 0x2du;
inline constexpr std::size_t kTexDimOff = 0x2eu;
inline constexpr std::size_t kTexFlagsOff = 0x2fu;
inline constexpr std::size_t kTexObjOff = 0x30u;
inline constexpr std::size_t kTexOwnsOff = 0x38u;

inline constexpr unsigned kMaxFmt = 0x43u;
inline constexpr unsigned kMaxMips = 16u;
inline constexpr unsigned kMaxSubres = 256u;
inline constexpr unsigned kMinBytes = 4096u;
inline constexpr unsigned kMaxBytes = 8u << 20;
inline constexpr unsigned kSlots = 8192u;
inline constexpr unsigned kMaxProbe = 64u;
inline constexpr std::size_t kDigestBytes = 32u;
inline constexpr std::size_t kSampleChunk = 32u;
inline constexpr std::size_t kSampleBytes = kSampleChunk * 3u;
inline constexpr std::uint64_t kIdleCloseMs = 1500ULL;

// Exact byte 0 of 16-byte entries at 0x544fc81 for fmt 0..0x43 (1.15.3).
inline constexpr Byte kBlockSize[kMaxFmt + 1] = {
    0,  8,  8, 16, 16, 16, 16,  8,  8, 16, 16, 16, 16, 16, 16,
    1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
    1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
    1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
    1,  1,
};

// Exact return of 0x3c64540(fmt) >> 3 for fmt 0..0x43 (1.15.3); used when kBlockSize[fmt] == 1.
inline constexpr Byte kPixelBytes[kMaxFmt + 1] = {
    0,  0,  0,  1,  1,  1,  1,  0,  0,  1,  1,  1,  1,  1,  1,
    2,  2,  2,  1,  2,  4,  4,  1,  2,  4,  1,  2,  4,  1,  2,  4,  3,
    3,  4,  4,  4,  4,  2,  4,  8,  2,  4,  8,  2,  4,  8,  2,  4,  8,
    2,  4,  8,  4,  8, 12, 16,  4,  8, 12, 16,  4,  8, 12, 16,  2,  4,
    4,  8,
};

inline bool verify_block_table(const Byte* base) noexcept {
    if (!base) return false;
    const Byte* tbl = base + kRvaBlockTable;
    for (unsigned f = 1; f <= kMaxFmt; ++f) {
        if (tbl[f * 16u] != kBlockSize[f]) return false;
    }
    return true;
}

struct SubresEntry {
    unsigned mip;        // +0x00
    unsigned cube_face;  // +0x04
    unsigned array_idx;  // +0x08
    unsigned w;          // +0x0c
    unsigned h;          // +0x10
    unsigned pad[3];     // +0x14..+0x1f
    const Byte* data;    // +0x20
};
static_assert(sizeof(SubresEntry) == 0x28);
static_assert(offsetof(SubresEntry, data) == 0x20);

using Make = Byte (WINAPI*)(Byte* self, const SubresEntry* entries, unsigned count);
inline Make original = nullptr;

struct Key {
    unsigned width = 0;
    unsigned height = 0;
    unsigned array_size = 0;
    Byte fmt = 0;
    Byte srgb = 0;
    Byte dim = 0;
    Byte mips = 0;
    Byte sample_quality = 0;
    Byte pad[3]{};

    bool operator==(const Key& o) const noexcept {
        return width == o.width && height == o.height && array_size == o.array_size &&
               fmt == o.fmt && srgb == o.srgb && dim == o.dim && mips == o.mips &&
               sample_quality == o.sample_quality;
    }
};

struct Plan {
    Key key{};
    unsigned count = 0;
    unsigned total_bytes = 0;
    std::uint16_t order[kMaxSubres]{};
    unsigned sizes[kMaxSubres]{};
};

// Pure scalar FIPS 180-4 SHA-256 (zero heap, zero external dependencies, avx=0).
struct Sha256 {
    static constexpr std::uint32_t kRound[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };

    std::uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    std::uint64_t total_len = 0;
    Byte buf[64]{};
    unsigned buf_len = 0;

    static constexpr std::uint32_t rotr(std::uint32_t x, unsigned n) noexcept {
        return (x >> n) | (x << (32u - n));
    }

    void compress(const Byte block[64]) noexcept {
        std::uint32_t w[64]{};
        for (unsigned i = 0; i < 16u; ++i) {
            const unsigned o = i * 4u;
            w[i] = (static_cast<std::uint32_t>(block[o]) << 24) |
                   (static_cast<std::uint32_t>(block[o + 1u]) << 16) |
                   (static_cast<std::uint32_t>(block[o + 2u]) << 8) |
                   static_cast<std::uint32_t>(block[o + 3u]);
        }
        for (unsigned i = 16u; i < 64u; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15u], 7u) ^ rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2u], 17u) ^ rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (unsigned i = 0; i < 64u; ++i) {
            const std::uint32_t s1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t t1 = hh + s1 + ch + kRound[i] + w[i];
            const std::uint32_t s0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = s0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }

    void update(const Byte* data, std::size_t len) noexcept {
        if (!len) return;
        total_len += len;
        std::size_t off = 0;
        if (buf_len != 0u) {
            const std::size_t need = 64u - buf_len;
            const std::size_t take = len < need ? len : need;
            std::memcpy(buf + buf_len, data, take);
            buf_len += static_cast<unsigned>(take);
            off += take;
            if (buf_len == 64u) {
                compress(buf);
                buf_len = 0u;
            }
        }
        while (off + 64u <= len) {
            compress(data + off);
            off += 64u;
        }
        const std::size_t rem = len - off;
        if (rem != 0u) {
            std::memcpy(buf, data + off, rem);
            buf_len = static_cast<unsigned>(rem);
        }
    }

    void update_u32(std::uint32_t v) noexcept {
        const Byte le[4] = {
            static_cast<Byte>(v & 0xffu),
            static_cast<Byte>((v >> 8) & 0xffu),
            static_cast<Byte>((v >> 16) & 0xffu),
            static_cast<Byte>((v >> 24) & 0xffu),
        };
        update(le, 4u);
    }

    void final(Byte out[kDigestBytes]) noexcept {
        const std::uint64_t bits = total_len * 8ULL;
        buf[buf_len++] = 0x80u;
        if (buf_len > 56u) {
            std::memset(buf + buf_len, 0, 64u - buf_len);
            compress(buf);
            buf_len = 0u;
        }
        std::memset(buf + buf_len, 0, 56u - buf_len);
        for (unsigned i = 0; i < 8u; ++i) {
            buf[56u + i] = static_cast<Byte>((bits >> ((7u - i) * 8u)) & 0xffu);
        }
        compress(buf);
        for (unsigned i = 0; i < 8u; ++i) {
            const unsigned o = i * 4u;
            out[o] = static_cast<Byte>((h[i] >> 24) & 0xffu);
            out[o + 1u] = static_cast<Byte>((h[i] >> 16) & 0xffu);
            out[o + 2u] = static_cast<Byte>((h[i] >> 8) & 0xffu);
            out[o + 3u] = static_cast<Byte>(h[i] & 0xffu);
        }
    }
};

inline bool compute_slice_bytes(unsigned fmt, unsigned w, unsigned h,
                                std::uint64_t& out) noexcept {
    if (fmt == 0 || fmt > kMaxFmt || w == 0 || h == 0) return false;
    const unsigned blk = kBlockSize[fmt];
    if (blk == 0) return false;
    std::uint64_t row = 0;
    std::uint64_t rows = 0;
    if (blk != 1) {
        row = ((static_cast<std::uint64_t>(w) + 3ULL) >> 2) * blk;
        rows = (static_cast<std::uint64_t>(h) + 3ULL) >> 2;
    } else {
        const unsigned bpp = kPixelBytes[fmt];
        if (bpp == 0) return false;
        row = static_cast<std::uint64_t>(w) * bpp;
        rows = h;
    }
    if (rows == 0 || row > (kMaxBytes / rows)) return false;
    out = row * rows;
    return out > 0;
}

inline bool build_plan(const Byte* self, const SubresEntry* entries,
                       unsigned count, Plan& out) noexcept {
    if (!self || !entries || count == 0 || count > kMaxSubres) return false;
    IUnknown* existing = nullptr;
    std::memcpy(&existing, self + kTexObjOff, sizeof(existing));
    if (existing != nullptr) return false;
    if (self[kTexOwnsOff] != 1u) return false;
    if (self[kTexUsageOff] != 0u) return false;       // D3D11_USAGE_IMMUTABLE only
    if (self[kTexBindOff] != 1u) return false;        // D3D11_BIND_SHADER_RESOURCE only
    if (self[kTexSampleCountOff] > 1u) return false;  // non-MSAA only

    const Byte dim = self[kTexDimOff];
    if (dim != 2u && dim != 3u && dim != 5u && dim != 6u) return false;
    const Byte mips = self[kTexMipsOff];
    if (mips == 0u || mips > kMaxMips) return false;
    const Byte fmt = self[kTexFmtOff];
    if (fmt == 0u || fmt > kMaxFmt) return false;

    unsigned width = 0, height = 0, raw_array = 0;
    std::memcpy(&width, self + kTexWidthOff, sizeof(width));
    std::memcpy(&height, self + kTexHeightOff, sizeof(height));
    std::memcpy(&raw_array, self + kTexArrayOff, sizeof(raw_array));
    if (width == 0 || height == 0 || raw_array == 0) return false;

    const bool is_cube = (dim == 5u || dim == 6u);
    const std::uint64_t expanded_array =
        is_cube ? static_cast<std::uint64_t>(raw_array) * 6ULL
                : static_cast<std::uint64_t>(raw_array);
    const std::uint64_t expected_count = expanded_array * mips;
    if (expected_count != count) return false;

    out.key = Key{
        width,
        height,
        raw_array,
        fmt,
        static_cast<Byte>(self[kTexFlagsOff] & 1u),
        dim,
        mips,
        self[kTexSampleQualityOff],
        {},
    };
    out.count = count;

    std::uint64_t seen[4]{};
    std::uint64_t total = 0;
    const unsigned max_faces = is_cube ? 6u : 1u;
    for (unsigned i = 0; i < count; ++i) {
        const SubresEntry& e = entries[i];
        if (!e.data || e.mip >= mips || e.array_idx >= raw_array || e.cube_face >= max_faces) {
            return false;
        }
        unsigned exp_w = width >> e.mip;
        unsigned exp_h = height >> e.mip;
        if (exp_w == 0) exp_w = 1;
        if (exp_h == 0) exp_h = 1;
        if (e.w != exp_w || e.h != exp_h) return false;

        const unsigned slice = is_cube ? (e.array_idx * 6u + e.cube_face) : e.array_idx;
        const unsigned idx = slice * mips + e.mip;
        if (idx >= count) return false;
        const std::uint64_t bit = 1ULL << (idx & 63u);
        if ((seen[idx >> 6] & bit) != 0ULL) return false;
        seen[idx >> 6] |= bit;

        std::uint64_t slice_bytes = 0;
        if (!compute_slice_bytes(fmt, e.w, e.h, slice_bytes)) return false;
        if (total > kMaxBytes || slice_bytes > kMaxBytes - total) return false;
        total += slice_bytes;
        out.order[idx] = static_cast<std::uint16_t>(i);
        out.sizes[idx] = static_cast<unsigned>(slice_bytes);
    }

    if (total < kMinBytes) return false;
    out.total_bytes = static_cast<unsigned>(total);
    return true;
}

inline void extract_stream_slice(const Plan& plan, const SubresEntry* entries,
                                 std::size_t start, Byte out[kSampleChunk]) noexcept {
    std::size_t pos = 0;
    std::size_t filled = 0;
    const std::size_t end = start + kSampleChunk;
    for (unsigned s = 0; s < plan.count && filled < kSampleChunk; ++s) {
        const std::size_t n = plan.sizes[s];
        const std::size_t seg_end = pos + n;
        if (seg_end > start && pos < end) {
            const std::size_t lo = start > pos ? start : pos;
            const std::size_t hi = end < seg_end ? end : seg_end;
            const std::size_t copy_len = hi - lo;
            std::memcpy(out + filled, entries[plan.order[s]].data + (lo - pos), copy_len);
            filled += copy_len;
        }
        pos = seg_end;
    }
}

// Compute domain-separated SHA-256 over Key + every canonical subresource header & payload,
// plus 96B head/mid/tail stream samples for extra defense-in-depth (zero pixel retention).
inline void compute_signature(const Plan& plan, const SubresEntry* entries,
                              Tag& out_tag, Byte out_digest[kDigestBytes],
                              Byte out_sample[kSampleBytes]) noexcept {
    static constexpr Byte kDomain[8] = {'V', '3', 'T', 'X', 'S', 'H', 'A', '1'};
    Sha256 sha;
    sha.update(kDomain, sizeof(kDomain));
    sha.update_u32(plan.key.width);
    sha.update_u32(plan.key.height);
    sha.update_u32(plan.key.array_size);
    sha.update_u32(plan.total_bytes);
    sha.update_u32(plan.count);
    const Byte meta[8] = {
        plan.key.fmt, plan.key.srgb, plan.key.dim, plan.key.mips, plan.key.sample_quality, 0, 0, 0,
    };
    sha.update(meta, sizeof(meta));
    for (unsigned s = 0; s < plan.count; ++s) {
        const SubresEntry& e = entries[plan.order[s]];
        const unsigned n = plan.sizes[s];
        sha.update_u32(s);
        sha.update_u32(e.mip);
        sha.update_u32(e.cube_face);
        sha.update_u32(e.array_idx);
        sha.update_u32(e.w);
        sha.update_u32(e.h);
        sha.update_u32(n);
        sha.update(e.data, n);
    }
    sha.final(out_digest);
    std::memcpy(&out_tag, out_digest, sizeof(out_tag));

    const std::size_t total = plan.total_bytes;
    extract_stream_slice(plan, entries, 0u, out_sample);
    extract_stream_slice(plan, entries, (total - kSampleChunk) >> 1, out_sample + kSampleChunk);
    extract_stream_slice(plan, entries, total - kSampleChunk, out_sample + (kSampleChunk * 2u));
}

struct Entry {
    Tag tag = 0;
    Key key{};
    unsigned size = 0;
    Byte digest[kDigestBytes]{};
    Byte sample[kSampleBytes]{};
    IUnknown* object = nullptr;
};

struct Session {
    void* device = nullptr;
    unsigned count = 0;
    Entry slots[kSlots]{};
};
static_assert(sizeof(Session) < (2u << 20));

struct Stats {
    unsigned long long hits = 0;
    unsigned long long dedup_bytes = 0;
    unsigned long long stored = 0;
    unsigned long long budget_full = 0;
};

inline SRWLOCK lock = SRWLOCK_INIT;
inline SRWLOCK close_lock = SRWLOCK_INIT;
inline Session* state = nullptr;
inline std::atomic<Tag> last{};
inline std::atomic<bool> done{true};
inline std::atomic<unsigned long long> g_hits{0};
inline std::atomic<unsigned long long> g_dedup_bytes{0};
inline std::atomic<unsigned long long> g_stored{0};
inline std::atomic<unsigned long long> g_budget_full{0};

inline Stats snapshot_stats() noexcept {
    return Stats{
        g_hits.load(std::memory_order_relaxed),
        g_dedup_bytes.load(std::memory_order_relaxed),
        g_stored.load(std::memory_order_relaxed),
        g_budget_full.load(std::memory_order_relaxed),
    };
}

inline bool memory_allows(const MEMORYSTATUSEX& m) noexcept {
    return m.ullAvailPageFile >= (2ULL << 30) && m.ullAvailPhys >= (1ULL << 30);
}

inline Session* start(void* device) noexcept {
    auto* p = static_cast<Session*>(
        VirtualAlloc(nullptr, sizeof(Session), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!p) return nullptr;
    ::new (p) Session{};
    p->device = device;
    return p;
}

inline bool entry_matches(const Entry& e, Tag tag, const Key& key, unsigned size,
                          const Byte digest[kDigestBytes],
                          const Byte sample[kSampleBytes]) noexcept {
    return e.object != nullptr && e.tag == tag && e.size == size && e.key == key &&
           std::memcmp(e.digest, digest, kDigestBytes) == 0 &&
           std::memcmp(e.sample, sample, kSampleBytes) == 0;
}

// Compute SHA-256 + 96B edge samples outside lock; store compact 8192-slot open-addressed
// table (< 2 MiB, zero 64 MiB copy pool) covering pairwise (count == 2) duplicates up to 8 MiB.
// CreateTexture2D and Release stay strictly outside lock.
inline Byte try_share(void* device, Byte* self, const SubresEntry* entries,
                      unsigned count, const Plan& plan) {
    Tag tag = 0;
    Byte digest[kDigestBytes]{};
    Byte sample[kSampleBytes]{};
    compute_signature(plan, entries, tag, digest, sample);

    if (!TryAcquireSRWLockExclusive(&lock)) return original(self, entries, count);
    if (!state && !done.load(std::memory_order_relaxed)) {
        MEMORYSTATUSEX m{};
        m.dwLength = sizeof(m);
        if (GlobalMemoryStatusEx(&m) && memory_allows(m)) state = start(device);
        if (state) last.store(GetTickCount64(), std::memory_order_relaxed);
        else done.store(true, std::memory_order_release);
    }

    bool same_device = (state != nullptr && state->device == device);
    if (same_device) {
        const unsigned base_idx = static_cast<unsigned>(tag) & (kSlots - 1u);
        for (unsigned p = 0; p < kMaxProbe; ++p) {
            Entry& e = state->slots[(base_idx + p) & (kSlots - 1u)];
            if (!e.object) break;
            if (entry_matches(e, tag, plan.key, plan.total_bytes, digest, sample)) {
                e.object->AddRef();
                std::memcpy(self + kTexObjOff, &e.object, sizeof(e.object));
                last.store(GetTickCount64(), std::memory_order_relaxed);
                g_hits.fetch_add(1, std::memory_order_relaxed);
                g_dedup_bytes.fetch_add(plan.total_bytes, std::memory_order_relaxed);
                ReleaseSRWLockExclusive(&lock);
                return 1;
            }
        }
    }
    ReleaseSRWLockExclusive(&lock);

    const Byte ok = original(self, entries, count);
    if (ok && same_device && TryAcquireSRWLockExclusive(&lock)) {
        if (state && state->device == device) {
            IUnknown* created = nullptr;
            std::memcpy(&created, self + kTexObjOff, sizeof(created));
            if (created != nullptr) {
                bool inserted = false;
                bool duplicate = false;
                const unsigned base_idx = static_cast<unsigned>(tag) & (kSlots - 1u);
                for (unsigned p = 0; p < kMaxProbe; ++p) {
                    Entry& e = state->slots[(base_idx + p) & (kSlots - 1u)];
                    if (!e.object) {
                        e.tag = tag;
                        e.key = plan.key;
                        e.size = plan.total_bytes;
                        std::memcpy(e.digest, digest, kDigestBytes);
                        std::memcpy(e.sample, sample, kSampleBytes);
                        created->AddRef();
                        e.object = created;
                        ++state->count;
                        last.store(GetTickCount64(), std::memory_order_relaxed);
                        g_stored.fetch_add(1, std::memory_order_relaxed);
                        inserted = true;
                        break;
                    }
                    if (entry_matches(e, tag, plan.key, plan.total_bytes, digest, sample)) {
                        duplicate = true;
                        break;
                    }
                }
                if (!inserted && !duplicate) {
                    g_budget_full.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        ReleaseSRWLockExclusive(&lock);
    }
    return ok;
}

// Single loading window owned by the first device. Lock order: close_lock -> lock.
inline void close() noexcept {
    done.store(true, std::memory_order_release);
    AcquireSRWLockExclusive(&close_lock);
    AcquireSRWLockExclusive(&lock);
    Session* s = state;
    state = nullptr;
    ReleaseSRWLockExclusive(&lock);
    if (s) {
        for (auto& e : s->slots) {
            if (e.object) e.object->Release();
        }
        VirtualFree(s, 0, MEM_RELEASE);
    }
    ReleaseSRWLockExclusive(&close_lock);
}

inline void idle(Tag now) noexcept {
    if (done.load(std::memory_order_relaxed)) return;
    const auto t = last.load(std::memory_order_relaxed);
    if (t && now >= t && now - t >= kIdleCloseMs) close();
}

} // namespace v3::tex_share
