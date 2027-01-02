// Experimental 1.15.3 save-buffer growth. No change to data or serialization.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include "save_capacity.hpp"
#include "low_mem_gfx.hpp"
#include "stream_save.hpp"
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"
#include "../scheduling/session_reset.hpp"

namespace {
using namespace v3::save;
using Reserve = void (WINAPI*)(void*, int);
Reserve original;
uintptr_t image;
bool adjust, early_only, small_workers;
enum Key { large, writes, merges, chain, file_ok, sections_ok, valid, reductions,
           old_bytes, new_bytes, applied, format_seen, ownership, payload, prefix_size,
           source_capacity, largest_capacity, largest_id, early_count, before_cap, first_request,
           final_request, previous_cap, planned, skipped, copy_bytes, country_reserves, pop_reserves,
           state_reserves, interest_reserves, small_children, big_children, big_bytes, keys };
std::atomic<unsigned long long> stats[keys]{};

struct Writer {
    unsigned write, database, outer, section, frame, bit;
    Key counter;
    unsigned init;
    bool enabled{};
    std::atomic<uint64_t> next{};
};
Writer writers[] = {
    {0xebb9c3, 0xeaf34d, 0xe8f62a, 0x1473d39, 0x580, 6, pop_reserves, 0xebb7e8},
    {0x9afff3, 0x98b76d, 0x8e77fa, 0x1473db3, 0x5c0, 7, country_reserves, 0x9afe18},
    {0xe186b3, 0xe0acad, 0xde002a, 0x1473e20, 0x5f0, 8, state_reserves, 0xe184d8},
    {0xff0e63, 0xfe3bad, 0x8d31da, 0x1473e96, 0x580, 9, interest_reserves, 0xff0c88},
};

template<class T> bool copy(uintptr_t p, T& out) {
    SIZE_T n = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(p), &out, sizeof(T), &n) &&
           n == sizeof(T);
}

// Shared WriteMembersInParallel constructor. The empty byte array at +0x10
// receives a size hint before the task is queued. IFile::Write grows it normally.
int initial_capacity(void* array, int request, uintptr_t r) {
    if (!small_workers || request != worker_default || !v3::low_mem_gfx::active() ||
        !v3::stream_save::writing_binary()) return request;
    ULONG_PTR low, high;
    GetCurrentThreadStackLimits(&low, &high);
    if (r < low || r + 0x490 > high) return request;
    const auto at = [r](size_t i) {
        uintptr_t value;
        std::memcpy(&value, reinterpret_cast<const void*>(r + i), sizeof(value));
        return value;
    };
    const auto b = reinterpret_cast<uintptr_t>(array);
    if (at(0) != image + 0x9c5e00 || at(0x108) != b - 0x10 ||
        (at(0xf8) & 255) != 1 || static_cast<int>(at(0x100)) || !at(0x198) ||
        at(0x450) != image + 0x3e4be3f) return request;
    Buffer empty;
    int slot;
    if (!copy(b, empty) || empty.owner != image + 0x5439dc0 || empty.data || empty.capacity || empty.size ||
        !copy(b + 0xb0, slot) || slot != static_cast<int>(at(0x1a4))) return request;
    const int slots = static_cast<int>(at(0x1a0));
    if (!slot && slots > 0 && slots <= 16384) {
        for (auto& w : writers) {
            if (!w.enabled || w.bit == 6 || at(0xf0) != image + w.init ||
                at(0x400) != image + w.database || at(0x480) != image + w.outer) continue;
            const int cap = first_capacity(w.next.exchange(0, std::memory_order_relaxed),
                                           v3::session_reset::generation());
#ifdef V3_PROFILE
            if (cap != request) {
                ++stats[big_children];
                stats[big_bytes] += cap;
            }
#endif
            return cap;
        }
    }
    // Building chunks can exceed 1 MiB, so leave their initial reserve native.
    constexpr struct { unsigned init, database, outer; int kib; } paths[] = {
        {0x9ad058, 0x984b8d, 0x8d31da, 256}, {0xebb7e8, 0xeaf34d, 0xe8f62a, 1024},
        {0xb9b678, 0xb8c6ad, 0xa7d83a, 256}, {0x106a848, 0x106297d, 0x1028f8a, 512},
        {0x14bcd28, 0x14ac42d, 0x852a85, 256}, {0xabac48, 0xaaeeed, 0xa5e9b3, 512},
        {0xaba728, 0xaae77d, 0xa97aea, 256},
    };
    for (const auto& path : paths) {
        if (at(0xf0) != image + path.init || at(0x400) != image + path.database ||
            at(0x480) != image + path.outer) continue;
        const int cap = worker_capacity(empty, request, path.kib, slot, static_cast<int>(at(0x1a4)), slots);
#ifdef V3_PROFILE
        if (cap != request) ++stats[small_children];
#endif
        return cap;
    }
    return request;
}

// R is the native return slot. Q is the Write return slot, 0x70 higher.
// Match the entire unwind chain before inspecting the completed section list.
int plan(void* array, int request, uintptr_t r) {
    ULONG_PTR low, high;
    GetCurrentThreadStackLimits(&low, &high);
    if (r < low || r + 0x900 > high) return request;
    const auto at = [r](size_t i) {
        uintptr_t value;
        std::memcpy(&value, reinterpret_cast<const void*>(r + i), sizeof(value));
        return value;
    };
    if (at(0) != image + 0x3de2ef4 || at(0x30) != image + 0x3df63b2) return request;
    ++stats[writes];
    for (auto& w : writers) {
        if (at(0x70) != image + w.write || !w.enabled) continue;
        if (!v3::low_mem_gfx::active() || !v3::stream_save::writing_binary()) return request;
        const bool pops = w.bit == 6;
        const auto b = reinterpret_cast<uintptr_t>(array);
        const auto s = w.frame;
        if (at(0x380) != image + w.database || at(0x3d0) != image + 0x3e4be3f ||
            at(0x400) != image + w.outer || at(s - 0x150) != image + 0x3e4be3f ||
            at(s - 0x120) != image + 0x84f99f || at(s - 0xf0) != image + w.section ||
            at(s) != image + 0x14e84d1 || at(s + 0x18) != r + s + 0x38 ||
            at(s + 0x38) != (1u << w.bit) || at(s + 0x40) || static_cast<int>(at(s + 0x48)) != 1 ||
            static_cast<int>(at(0x28)) || at(0x48) != b + 0x18 || at(0x390) != b + 0x70 ||
            !at(0x118) || at(0x68) < at(0x118)) return request;
        const auto offset = at(0x68) - at(0x118);
        if (offset % 8 || offset >= 16384 * 8 || (!pops && offset)) return request;
        const int blocks = static_cast<int>(at(0x124));
        if (w.bit != 7 && (blocks <= 0 || blocks > 16384 || at(0x78) - at(0x118) != 8u * blocks))
            return request;
        Buffer dst;
        uintptr_t vt, mode, target;
        int cursor;
        if (!copy(b, dst) || dst.owner != image + 0x5439dc0 || !dst.data ||
            !copy(b + 0x18, vt) || vt != image + 0x4b31bc8 ||
            !copy(b + 0x28, mode) || mode != 0x100000000ULL ||
            !copy(b + 0x50, target) || target != b ||
            !copy(b + 0x64, cursor) || cursor != dst.size) return request;
        const int bytes = static_cast<int>(at(0x38));
        if (!pops && small_workers && dst.size == 12 && dst.capacity == 16 && bytes == request - 12)
            w.next.store(first_hint(bytes, v3::session_reset::generation()), std::memory_order_relaxed);
        const int proposed = pops ? pop_capacity(dst, request, bytes, offset / 8, blocks)
            : w.bit == 7 ? country_capacity(dst, request, bytes)
                         : database_capacity(dst, request, bytes);
#ifdef V3_PROFILE
        if (proposed != request) ++stats[w.counter];
#endif
        return proposed;
    }
    if (at(0x70) != image + 0x14735c9) return request;
    ++stats[merges];
    const bool reused = at(0x440) == image + 0x3686b34;
    if ((!reused && at(0x440) != image + 0x36867ba) || at(0x2e0) != image + 0x1473071 ||
        at(0x360) != image + 0x1472f31 || at(0x3c0) != image + 0x3e4be3f ||
        at(0x3f0) != image + 0x36c45fd || at(0x6a0) != image + 0x3689672 ||
        at(0x7d0) != image + 0x3688eb8) return request;
    ++stats[chain];
    const auto file = reused ? 0x888 : 0x498;
    const auto address = reinterpret_cast<uintptr_t>(array);
    Buffer dst;
    if (at(0x48) != r + file || at(file) != image + 0x4b31bc8 ||
        at(file + 0x38) != address || static_cast<int>(at(0x28)) ||
        static_cast<int>(at(file + 0x14)) != 1 || (at(file + 0x54) & 65535) ||
        at(0x418) != image + 0x4b30dd0 || static_cast<int>(at(0x428)) || at(0x420) != r + file ||
        !copy(address, dst) || dst.owner != image + 0x5439dc0 ||
        static_cast<int>(at(file + 0x4c)) != dst.size) return request;
    ++stats[file_ok];
    const unsigned format = at(0x670);
    stats[format_seen] = format;
    const bool compact_reusable = reused && format < 2 && v3::low_mem_gfx::active();
    if (early_only && format != 3 && !compact_reusable) return request;
    if (format > 3 || reused != (format < 2) ||
        static_cast<unsigned>(at(file + 0x10)) != 1 - (format & 1) ||
        (reused ? at(0x7d8) != address + 0x19 : address != r + 0x4f8) ||
        at(0x7e0) != r + 0x888 || dst.size < 0 || dst.capacity < dst.size ||
        !dst.data || dst.data > UINTPTR_MAX - dst.capacity) return request;
    ++stats[ownership];
    const auto overlaps = [&](uintptr_t ptr, size_t len) {
        return ptr > UINTPTR_MAX - len ||
               (ptr < dst.data + dst.capacity && dst.data < ptr + len);
    };
    Buffer list;
    if (at(0x318) != 0xeffffffffffffffeULL || at(0x320) != 0xffff ||
        static_cast<int>(at(0x328)) != count || at(0x330) != r + 0x318 ||
        at(0x340) != r + 0x418 || !copy(r + 0xa8, list) ||
        list.size != count || list.capacity != count || overlaps(list.data, sizeof(Section) * count) ||
        list.owner != dst.owner || at(0xf8) != r + 0xa8 ||
        !list.data || at(0x78) != list.data + sizeof(Section) * count ||
        at(0x80) < list.data || at(0x80) >= at(0x78) ||
        (at(0x80) - list.data) % sizeof(Section)) return request;
    const int first = (at(0x80) - list.data) / sizeof(Section);
    Section parts[count];
    if (!copy(list.data, parts)) return request;
    ++stats[sections_ok];
    const int meta = at(0x6a8), leading = at(0x6b0);
    if (meta <= 0 || (reused && leading < 0) ||
        (!reused && static_cast<int>(at(0x524)) != meta)) return request;
    int64_t total = meta + (reused ? 24LL + leading : 0);
    stats[prefix_size] = total;
    int64_t expected_cap = total;
    int lengths[count], largest = 0, id = 0;
    unsigned long long reserved = 0;
    for (int i = 0; i < count; ++i) {
        Buffer src;
        if (parts[i].id != i + 1 + (i >= 59) || overlaps(parts[i].buffer, sizeof(Buffer)) ||
            !copy(parts[i].buffer, src) ||
            src.size < 0 || src.capacity < src.size || (src.size && !src.data) ||
            src.owner != dst.owner || overlaps(src.data, src.capacity)) return request;
        if (i == first && (total != dst.size || src.data != at(0x50) ||
                           src.size != static_cast<int>(at(0x38))))
            return request;
        if (i < first && total + src.size > expected_cap)
            expected_cap = src.size > total ? total + src.size : 2 * total;
        reserved += src.capacity;
        if (src.capacity > largest) {
            largest = src.capacity;
            id = parts[i].id;
        }
        lengths[i] = src.size;
        total += src.size;
    }
    stats[payload] = total;
    stats[source_capacity] = reserved;
    stats[largest_capacity] = largest;
    stats[largest_id] = id;
    ++stats[valid];
    Projection projection{};
    const bool merge = compact_reusable || (format == 3 && expected_cap == dst.capacity);
    const int proposed = capacity(dst, request, first, lengths, reused, merge ? &projection : nullptr);
    if (proposed == request || (early_only && !compact_reusable && !projection.skipped)) return request;
    if (projection.skipped) {
        ++stats[early_count];
        stats[before_cap] = dst.capacity;
        stats[first_request] = request;
        stats[final_request] = projection.final;
        stats[previous_cap] = projection.previous;
        stats[planned] = proposed;
        stats[skipped] = projection.skipped;
        stats[copy_bytes] = projection.copied;
        // Observation will encounter the final request at its original site.
        if (!adjust) return request;
    }
    ++stats[reductions];
    stats[old_bytes] += projection.skipped ? projection.final : request;
    stats[new_bytes] += proposed;
    if (!adjust) return request;
    ++stats[applied];
    return proposed;
}

__attribute__((noinline)) void WINAPI reserve(void* array, int n) {
    if (n >= 1024 * 1024 && reinterpret_cast<uintptr_t>(__builtin_return_address(0)) ==
        image + 0x3de2ef4 && v3::mp_state::role_relaxed(reinterpret_cast<const unsigned char*>(image)) == 0u) {
        ++stats[large];
        n = plan(array, n, reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) + 8);
    } else if (n == worker_default && reinterpret_cast<uintptr_t>(__builtin_return_address(0)) ==
               image + 0x9c5e00 && v3::mp_state::role_relaxed(reinterpret_cast<const unsigned char*>(image)) == 0u) {
        n = initial_capacity(array, n, reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) + 8);
    }
    original(array, n);
}
} // namespace

bool prepare_save(unsigned char* base, unsigned mode) {
    if (!(mode & (v3::feature::observe_save | v3::feature::compact_save))) return true;
    image = reinterpret_cast<uintptr_t>(base);
    adjust = mode & v3::feature::compact_save;
    early_only = !(mode & v3::feature::timing);
    auto matches = [base]<size_t N>(size_t rva, const char (&pattern)[N]) {
        return std::memcmp(base + rva, pattern, N - 1) == 0;
    };
    const bool worker = adjust &&
           matches(0x14e84bc, "\x49\x8b\x56\x08\x48\x83\xc2\x70\x4c\x8d\x44\x24\x30\x49\x8b\xc9\xe8\x6f\xb3\xf8\xff\xff\xc3\x41");
    for (auto& w : writers)
        w.enabled = worker && matches(w.write - 18, "\x49\x8b\x4d\x08\x48\x8b\x01\x45\x8b\x41\x1c\x49\x8b\x51\x10\xff\x50\x50\x48\x83\xc7\x08\x48\x3b");
    writers[0].enabled &= matches(0x1473d25, "\x49\x81\xc0\x88\x15\0\0\xba\x60\x31\0\0\x48\x8b\xcb\xe8\x27\xbc\x3d\xff\x90\x48\x8d\x4d");
    writers[1].enabled &= matches(0x1473d9f, "\x4c\x8b\x07\x49\x83\xc0\x08\xba\xbf\x31\0\0\x48\x8b\xcb\xe8\xad\xbb\x3d\xff\x90\x48\x8d\x4d");
    writers[2].enabled &= matches(0x1473e0c, "\x49\x81\xc0\x08\x1c\0\0\xba\xcd\x09\0\0\x48\x8b\xcb\xe8\x40\xbb\x3d\xff\x90\x48\x8d\x4d");
    writers[3].enabled &= matches(0x1473e82, "\x49\x81\xc0\xd8\x08\0\0\xba\xa6\x30\0\0\x48\x8b\xcb\xe8\xca\xba\x3d\xff\x90\x48\x8d\x4d");
    small_workers = worker &&
        matches(0x9c5d80, "\xc6\x83\xc4\x00\x00\x00\x00\x48\x89\x5d\x77\x44\x89\xa3\xc0\x00\x00\x00\x80\x7d\x67\x00\x75\x5b") &&
        matches(0x9c5df3, "\xba\x00\x00\x20\x00\x48\x8b\xcf\xe8\xf0\x60\xe8\xff\x48\x8d\x05\x59\xaa\x16\x04\x48\x89\x45\xbf") &&
        matches(0x9c5fd1, "\x48\x8b\xc8\x49\x8b\x06\x48\x89\x1c\xc8\x41\xff\x46\x0c\x41\xff\xc4\x45\x3b\xe5\x0f\x82\x3a\xfd");
    return matches(0x3686793, "\xe8\xa8\xfb\x76\0") &&
           matches(0x14735c9, "\x48\x83\xc3\x10\x48\x3b\xde\x75\xde") &&
           matches(0x84bef0, "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xd9\x8b\xfa\x3b\x51\x08\x7e\x4a\x48\x8b\x49\x10") &&
           matches(0x3de2ed4, "\x4c\x63\x71\x0c\x41\x8b\xf0\x41\x8d\x3c\x36\x3b\x79\x08\x7e\x10\x43\x8d\x04\x36\x8b\xd7\x3b\xf8\x0f\x4c\xd0\xe8\xfc\x8f\xa6\xfc") &&
           matches(0x3df63a3, "\x48\x8b\x4b\x38\x48\x63\xd6\x48\x03\xd5\xe8\xfe\xca\xfe\xff") &&
           matches(0x14735b0, "\x48\x8b\x53\x08\x49\x8b\x47\x10\x48\x8b\x48\x08\x48\x8b\x01\x44\x8b\x42\x0c\x48\x8b\x12\xff\x50\x50") &&
           MH_CreateHook(base + 0x84bef0, reinterpret_cast<void*>(reserve),
                         reinterpret_cast<void**>(&original)) == MH_OK;
}

// Reuse the three idle batch columns in the existing trace, keeping its ABI.
void save_stats(unsigned long long* out) {
    if (!adjust || !early_only) return;
    out[0] = stats[applied].load();
    out[1] = stats[old_bytes].load();
    out[2] = stats[new_bytes].load();
}

#ifdef V3_PROFILE
void flush_save(const wchar_t* path) {
    if (!image) return;
    if (auto f = _wfopen(path, L"a")) {
        std::fprintf(f, "%llu", GetTickCount64());
        for (auto& n : stats) std::fprintf(f, ",%llu", n.load());
        std::fputc('\n', f);
        std::fclose(f);
    }
}
#endif
