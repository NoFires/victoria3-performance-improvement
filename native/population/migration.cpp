#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include "migration.hpp"
#include "lookup.hpp"
#include "../scheduling/features.hpp"
#ifdef V3_PROFILE
#include <cstdio>
#endif

namespace v3::migration {
namespace {
Copy original, empty;
Reserve reserve;
uintptr_t base;
std::atomic<unsigned long long> saved{}, considered{}, contiguous{}, avoided_bytes{};
std::atomic<unsigned long long> direct_hits{};

Find find;
thread_local Lookup lookup;
std::atomic<bool> active{};
bool direct;
#ifdef V3_PROFILE
std::atomic<unsigned long long> bound{}, consumed{}, misses{}, different{}, avoided{};
#endif

const void** WINAPI find_once(const void* table, const void** out, const void* key) {
    if (__atomic_load_n(reinterpret_cast<const unsigned char*>(base + 0x5c9d578),
                        __ATOMIC_ACQUIRE) != 0) {
        lookup = {};
        return find(table, out, key);
    }
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - base;
    Lookup item;
    if ((ret != outer_find && ret != inner_find) || !lookup.take(ret, table, item))
        return find(table, out, key);
#ifdef V3_PROFILE
    consumed.fetch_add(1, std::memory_order_relaxed);
#endif
    if (direct) {
        const auto result = item.read(find, base, out, key);
#ifdef V3_PROFILE
        if (reinterpret_cast<uintptr_t>(*out) == base + 0x5cac454)
            misses.fetch_add(1, std::memory_order_relaxed);
#endif
        return result;
    }
#ifdef V3_PROFILE
    const auto result = find(table, out, key);
    const void* value = nullptr;
    const auto other = find(item.source, &value, key);
    Fields f;
    std::memcpy(&f, static_cast<const unsigned char*>(table) + 8, sizeof(f));
    const bool miss = reinterpret_cast<uintptr_t>(*out) == end_slot(f);
    if (miss) misses.fetch_add(1, std::memory_order_relaxed);
    if (result != out || other != &value || miss != (reinterpret_cast<uintptr_t>(value) == item.end) ||
        (!miss && std::memcmp(static_cast<const unsigned char*>(*out) + 4,
                              static_cast<const unsigned char*>(value) + 4, 8)))
        different.fetch_add(1, std::memory_order_relaxed);
    return result;
#else
    return find(table, out, key);
#endif
}

template<bool record>
const void* WINAPI copy_table(void* dst, const void* src) {
    const auto at = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - base;
    const auto role = __atomic_load_n(reinterpret_cast<const unsigned char*>(base + 0x5c9d578),
                                      __ATOMIC_ACQUIRE);
    if (role > 2) {
        lookup = {};
        return original(dst, src);
    }
    Lookup item;
    if (find && lookup.table &&
        (role != 0 || lookup.table == dst || at == outer_return || at == inner_return ||
         at == 0x14ee575 || at == 0x14eea73)) {
        lookup = {};
    } else if (role == 0 && find && active.load(std::memory_order_acquire) && !lookup.table &&
               item.bind(base, at, dst, src)) {
        if (direct) {
            empty(dst, src);
            lookup = item;
            direct_hits.fetch_add(1, std::memory_order_relaxed);
#ifdef V3_PROFILE
            bound.fetch_add(1, std::memory_order_relaxed);
            Fields f;
            std::memcpy(&f, static_cast<const unsigned char*>(src) + 8, sizeof(f));
            avoided.fetch_add(end_slot(f) + 12 - f.slots, std::memory_order_relaxed);
#endif
            return dst;
        }
#ifdef V3_PROFILE
        if (!copy_slots(base, at, dst, src, empty, reserve)) return original(dst, src);
        lookup = item;
        bound.fetch_add(1, std::memory_order_relaxed);
        contiguous.fetch_add(1, std::memory_order_relaxed);
        return dst;
#else
        return original(dst, src);
#endif
    }
    std::size_t bytes = 0;
    if (reserve && copy_slots(base, at, dst, src, empty, reserve, record ? &bytes : nullptr)) {
        if constexpr (record) {
            contiguous.fetch_add(1, std::memory_order_relaxed);
            if (bytes) avoided_bytes.fetch_add(bytes, std::memory_order_relaxed);
        }
        return dst;
    }
    if (at != outer_return && at != inner_return) return original(dst, src);
    const void* result = copy_or_forward(base, at, dst, src, original, empty);
    if constexpr (record) {
        considered.fetch_add(1, std::memory_order_relaxed);
        if (result == src) saved.fetch_add(1, std::memory_order_relaxed);
    }
    return result;
}

// A reset can occur between the final copy and its lookup. Keep a real table
// in that case and let the engine search it without a pending TLS binding.
constexpr uint64_t lookup_flags(uint64_t mode) noexcept {
    if (mode & feature::mp_resync_guard) return 0;
#ifdef V3_PROFILE
    return mode & (feature::migration_direct_lookup | feature::audit_lookup | feature::direct_lookup);
#else
    return mode & feature::migration_direct_lookup;
#endif
}
static_assert(lookup_flags(feature::player) == feature::migration_direct_lookup);
static_assert(!lookup_flags(feature::player | feature::mp_resync_guard));
#ifdef V3_PROFILE
static_assert(!lookup_flags(feature::copy_slots | feature::direct_lookup | feature::mp_resync_guard));
static_assert(lookup_flags(feature::copy_slots | feature::audit_lookup) == feature::audit_lookup);
#endif
} // namespace

bool prepare(unsigned char* image, uint64_t mode, bool record) {
    // Require both producer and consumer sequences. In particular the consumer
    // must copy from the return value, never the first temporary on the stack.
    const unsigned char copy_head[] = {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,
        0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x40,0x48,0x8b,0xda,0x48,0x8b,0xf9};
    const unsigned char empty_head[] = {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,
        0x48,0x8b,0xda,0x48,0x8b,0xf9,0xe8,0x6b,0x09,0x3f,0xff,0x48,0x89,0x47,0x08};
    const unsigned char outer1[] = {0x48,0x83,0xc2,0x10,0x48,0x8d,0x8d,0x98,0,0,0,0xe8,
        0xc8,0x43,0x0a,0,0x90,0x83,0xce,0x01};
    const unsigned char outer2[] = {0x48,0x8b,0xd0,0x48,0x8d,0x4d,0xc0,0xe8,0x9b,0x43,0x0a,0};
    const unsigned char inner1[] = {0x48,0x83,0xc2,0x10,0x48,0x8d,0x4d,0x70,0xe8,0xd1,0x3e,
        0x0a,0,0x90,0x83,0xce,0x08,0xeb,0x1c};
    const unsigned char inner2[] = {0x48,0x8b,0xd0,0x48,0x8d,0x4d,0xc0,0xe8,0x9d,0x3e,0x0a,0};
    if (std::memcmp(image + copy_rva, copy_head, sizeof(copy_head)) ||
        std::memcmp(image + empty_rva, empty_head, sizeof(empty_head)) ||
        std::memcmp(image + 0x14ee538, outer1, sizeof(outer1)) ||
        std::memcmp(image + 0x14ee569, outer2, sizeof(outer2)) ||
        std::memcmp(image + 0x14eea32, inner1, sizeof(inner1)) ||
        std::memcmp(image + 0x14eea67, inner2, sizeof(inner2))) return false;
    base = reinterpret_cast<uintptr_t>(image);
    empty = reinterpret_cast<Copy>(image + empty_rva);
    if (mode & feature::copy_slots) {
        const unsigned char head[] = {0x40,0x56,0x48,0x83,0xec,0x40,0x8d,0x42,0xff,0x48,
            0x8b,0xf1,0x83,0xf8,0x1d,0x0f,0x87,0x21,0x01,0,0,0x8b,0xca,0x48};
        auto methods = *reinterpret_cast<void***>(image + 0x5439dc0);
        if (methods != reinterpret_cast<void**>(image + 0x46ab458) ||
            methods[1] != image + 0x67bfe0 || methods[2] != image + 0x67c020 ||
            std::memcmp(image + reserve_rva, head, sizeof(head))) return false;
        reserve = reinterpret_cast<Reserve>(image + reserve_rva);
    }
    if (const auto flags = lookup_flags(mode)) {
        const bool diag_lookup = (flags & (feature::audit_lookup | feature::direct_lookup)) != 0;
        if ((diag_lookup && !record) ||
            std::memcmp(image + 0x996ad0, "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x48\x8b\x59\x08\x4c\x8b\xd9\x48\x63\x79\x14\x4c\x8b\xd2", 24) ||
            std::memcmp(image + 0x996b6c, "\x49\x89\x02\x49\x8b\xc2\xc3", 7) ||
            std::memcmp(image + 0x14ee5d6, "\x4d\x8b\xc5\x48\x8d\x55\xe8\x48\x8d\x4d\xc0\xe8\xea\x84\x4a\xff", 16) ||
            std::memcmp(image + 0x14eead4, "\x4c\x8b\x44\x24\x68\x48\x8d\x55\xf8\x48\x8d\x4d\xc0\xe8\xea\x7f\x4a\xff", 18) ||
            std::memcmp(image + 0x9ac870, "\x48\x8d\x05\xd1\xfb\x2f\x05", 7) ||
            MH_CreateHook(image + 0x996ad0, reinterpret_cast<void*>(find_once),
                          reinterpret_cast<void**>(&find)) != MH_OK) return false;
        direct = (flags & (feature::migration_direct_lookup | feature::direct_lookup)) != 0;
    }
    const auto copy = record ? copy_table<true> : copy_table<false>;
    return MH_CreateHook(image + copy_rva, reinterpret_cast<void*>(copy),
                         reinterpret_cast<void**>(&original)) == MH_OK;
}

void activate_lookup() {
    if (find) active.store(true, std::memory_order_release);
}

unsigned long long direct_lookup_count() noexcept {
    return direct_hits.load(std::memory_order_relaxed);
}

#ifdef V3_PROFILE
void flush_lookup(const wchar_t* path) {
    if (!active.load(std::memory_order_acquire)) return;
    if (auto file = _wfopen(path, L"a")) {
        std::fprintf(file, "%llu,%llu,%llu,%lld,%llu\n", bound.load(), consumed.load(),
                     misses.load(), direct ? -1LL : static_cast<long long>(different.load()), avoided.load());
        std::fclose(file);
    }
}
#endif

void stats(unsigned long long* out) {
    out[0] = considered.load(std::memory_order_relaxed);
    out[1] = saved.load(std::memory_order_relaxed);
    out[2] = contiguous.load(std::memory_order_relaxed);
    out[3] = avoided_bytes.load(std::memory_order_relaxed);
}
} // namespace v3::migration
