#ifdef V3_PROFILE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include "dependency_join.hpp"
#include "mp_state.hpp"
#include "multicore_boost.hpp"
#include "session_reset.hpp"

namespace v3::dependency_join {
namespace {
Byte* image;
using Split = unsigned char (WINAPI*)(void*, void*, void*, std::uintptr_t, void*);
using Submit = void (WINAPI*)(Byte*, int, std::uintptr_t, void*);
using Join = void (WINAPI*)(Byte*);
using Claim = bool (WINAPI*)(Byte*);
Split split;
Submit submit;
Join join, clear;
Claim claim;
std::atomic<unsigned long long> pairs{}, helped{}, ready{}, skipped{};

bool single() noexcept {
    return v3::mp_state::role_acquire(image) == 0u;
}

struct Batch;
thread_local Batch* active{};
struct Batch {
    Batch* previous = active;
    std::uint64_t session = session_reset::generation();
    Byte* second{};
    bool eligible;

    explicit Batch(const void* site) noexcept
        : eligible(!previous && site == image + 0x147fd95 && single()) { active = this; }
    ~Batch() { active = previous; }
    bool valid() const noexcept { return eligible && session == session_reset::generation() && single(); }
};

unsigned char WINAPI on_split(void* label, void* range, void* job, std::uintptr_t arg, void* work) {
    Batch batch(__builtin_return_address(0));
    v3::multicore_boost::notify_split_enter(static_cast<const unsigned char*>(job));
    const unsigned char ret = split(label, range, job, arg, work);
    v3::multicore_boost::notify_split_exit();
    return ret;
}

void WINAPI on_submit(Byte* group, int count, std::uintptr_t arg, void* source) {
    submit(group, count, arg, source);
    if (active && __builtin_return_address(0) == image + 0x147f8b1 && active->valid())
        active->second = group;
}

void join_at(Byte* group, const void* site) {
    if (!single()) return join(group);
    Group a;
    const auto* methods = image + 0x46be910;
    if (!a.bind(group, methods)) return join(group);
    if (active && active->second && site == image + 0x147f8c9) {
        auto* batch = active;
        Byte* second = batch->second;
        batch->second = nullptr;
        Group b;
        if (batch->valid() && read<Byte*>(group) == image + 0x4754c30 &&
            read<Byte*>(second) == image + 0x4746d48 && b.bind(second, methods)) {
            pairs.fetch_add(1, std::memory_order_relaxed);
            const auto n = assist(a, b, claim, [batch] { return batch->valid(); });
            if (n) helped.fetch_add(n, std::memory_order_relaxed);
        }
    }
    // For the verified handle class both virtual methods are no-ops after
    // completion. Always retain native reference release and list ownership.
    if (a.pending() != a.count || !single()) return join(group);
    ready.fetch_add(1, std::memory_order_relaxed);
    skipped.fetch_add(a.count, std::memory_order_relaxed);
    clear(group + 8);
}

void WINAPI on_join(Byte* group) {
    join_at(group, __builtin_return_address(0));
}
} // namespace

bool prepare(Byte* base) {
    image = base;
    const auto match = [base](std::size_t rva, const auto& bytes) {
        return std::memcmp(base + rva, bytes, sizeof(bytes) - 1) == 0;
    };
    if (!match(0x147f100, "\x48\x8b\xc4\x48\x89\x58\x10\x4c\x89\x48\x20\x48\x89\x48\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56") ||
        !match(0x14b01a0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x20\x4c\x89\x44\x24\x18\x55\x41\x56\x41") ||
        !match(0x3e1fd90, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\x79\x08\x48\x8d\x71\x08\x48") ||
        !match(0x147fd90, "\xe8\x6b\xf3\xff\xff") ||
        !match(0x147f8ac, "\xe8\xef\x08\x03\x00\x48\x8b\xfe\x48\x89\x75\x77\x48\x8d\x4d\xef\xe8\x0f\x01\x20\xff\x48\x8b\xcb\xe8\xc7\x04\x9a\x02\x48\x8b\xcf\xe8\xbf\x04\x9a\x02") ||
        !match(0x7a43c0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xf9\x8b\x41\x0c\x85\xc0\x7e") ||
        !match(0x3e1fc10, "\x40\x53\x48\x83\xec\x20\x48\x8b\x59\x18\x48\x85\xdb\x74\x2b\x8b\x43\x60\x85\xc0\x75\x24\xb9\x01") ||
        !match(0x3e1fbc0, "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x48\x8b\x59\x18\x48\x8b\xf9\x48\x85\xdb\x74\x23\x8b\x43") ||
        !match(0x3e1fc06, "\xe9\x35\xd8\x55\xfe") ||
        !match(0x3e1fe07, "\xe9\xb4\x45\x98\xfc") ||
        read<Byte*>(base + 0x46be918) != base + 0x3e1fc10 ||
        read<Byte*>(base + 0x46be920) != base + 0x3e1fbc0) return false;
    claim = reinterpret_cast<Claim>(base + 0x3e1fc10);
    clear = reinterpret_cast<Join>(base + 0x7a43c0);
    const auto install = [base](unsigned rva, auto hook, auto& original) {
        return MH_CreateHook(base + rva, reinterpret_cast<void*>(hook),
                             reinterpret_cast<void**>(&original)) == MH_OK;
    };
    return install(0x147f100, on_split, split) && install(0x14b01a0, on_submit, submit) &&
           install(0x3e1fd90, on_join, join);
}

void stats(unsigned long long* out) noexcept {
    out[0] = pairs.load(std::memory_order_relaxed);
    out[1] = helped.load(std::memory_order_relaxed);
    out[2] = ready.load(std::memory_order_relaxed);
    out[3] = skipped.load(std::memory_order_relaxed);
}
} // namespace v3::dependency_join
#endif
