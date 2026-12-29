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
#include "../scheduling/features.hpp"

namespace {
using namespace v3::save;
using Reserve = void (WINAPI*)(void*, int);
Reserve original;
uintptr_t image;
bool adjust, early_only;
enum Key { large, writes, merges, chain, file_ok, sections_ok, valid, reductions,
           old_bytes, new_bytes, applied, format_seen, ownership, payload, prefix_size,
           source_capacity, largest_capacity, largest_id, early_count, before_cap, first_request,
           final_request, previous_cap, planned, skipped, copy_bytes, keys };
std::atomic<unsigned long long> stats[keys]{};

template<class T> bool copy(uintptr_t p, T& out) {
    SIZE_T n = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(p), &out, sizeof(T), &n) &&
           n == sizeof(T);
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
        image + 0x3de2ef4 && !*reinterpret_cast<const unsigned char*>(image + 0x5c9d578)) {
        ++stats[large];
        n = plan(array, n, reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) + 8);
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
