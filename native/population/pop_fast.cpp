#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "../scheduling/features.hpp"
#include "pop_fast.hpp"

namespace v3::pop_fast {
namespace {
using QualFn = void (WINAPI*)(unsigned char*, unsigned char*, const unsigned char* const*, const int64_t*);
using DbSlotFn = const unsigned char* const* (WINAPI*)();
using PopSizeFn = const int64_t* (WINAPI*)(const unsigned char*);

QualFn orig_qual = nullptr;
DbSlotFn native_db_slot = nullptr;
PopSizeFn native_pop_size = nullptr;
unsigned char* image = nullptr;
std::atomic<unsigned long long> qual_fast_hits{};

template<class T>
inline T load(const void* p) noexcept {
    T v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template<size_t N>
bool matches(const unsigned char* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

void WINAPI on_qual(unsigned char* a, unsigned char* b,
                    const unsigned char* const* pair, const int64_t* moved_ptr) {
    if (a && b && pair && moved_ptr && pair[0] && pair[1] &&
        image && __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == 0) {
        const auto* const* db_slot = native_db_slot();
        const unsigned char* db = db_slot ? *db_slot : nullptr;
        if (db && load<int32_t>(db + 0xf08) == 0) {
            const qualifications::View a_view{
                load<const void*>(a + 0), load<int32_t>(a + 8), load<int32_t>(a + 12)};
            const qualifications::View b_view{
                load<const void*>(b + 0), load<int32_t>(b + 8), load<int32_t>(b + 12)};
            const qualifications::View types_view{
                load<const void*>(db + 0x80), load<int32_t>(db + 0x88), load<int32_t>(db + 0x8c)};
            if (a_view.count == types_view.count && b_view.count == types_view.count) {
                const int64_t* src_ptr = native_pop_size(pair[0]);
                const int64_t* dst_ptr = native_pop_size(pair[1]);
                if (src_ptr && dst_ptr) {
                    const int64_t source = *src_ptr;
                    if (source == 0) {
                        qual_fast_hits.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                    const int64_t target = *dst_ptr;
                    const int64_t moved = *moved_ptr;
                    const void* from_occ = load<const void*>(pair[0] + 0x10);
                    const void* to_occ = load<const void*>(pair[1] + 0x10);
                    qualifications::Result res{};
                    if (qualifications::predict(res, a_view, b_view, types_view,
                                                from_occ, to_occ, source, target, moved)) {
                        const size_t bytes = sizeof(int64_t) * static_cast<size_t>(a_view.count);
                        std::memcpy(const_cast<void*>(a_view.data), res.left, bytes);
                        std::memcpy(const_cast<void*>(b_view.data), res.right, bytes);
                        qual_fast_hits.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                }
            }
        }
    }
    orig_qual(a, b, pair, moved_ptr);
}
} // namespace

bool prepare(unsigned char* base, uint64_t mode) {
    if (!(mode & feature::pop_qual_fast)) return true;
    image = base;
    if (!matches(base, 0xE83730, "\x48\x89\x5c\x24\x20\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56") ||
        !matches(base, 0xE8731C, "\xe8\x0f\xc4\xff\xff\x48\x8d\x45") ||
        !matches(base, 0x7DC440, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57") ||
        !matches(base, 0xE7A330, "\x40\x53\x48\x83\xec\x30\x48\x8b\x01\x48\x8b\xd9\xff\x50\x08\x84")) {
        return false;
    }
    native_db_slot = reinterpret_cast<DbSlotFn>(base + 0x7DC440);
    native_pop_size = reinterpret_cast<PopSizeFn>(base + 0xE7A330);
    return MH_CreateHook(base + 0xE83730, reinterpret_cast<void*>(on_qual),
                         reinterpret_cast<void**>(&orig_qual)) == MH_OK;
}

void stats(unsigned long long* out) {
    out[0] = qual_fast_hits.load(std::memory_order_relaxed);
}

} // namespace v3::pop_fast
