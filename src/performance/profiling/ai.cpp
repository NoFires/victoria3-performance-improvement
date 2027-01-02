// Diagnostic build only. Tag each slow span with its native caller's return RVA.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <MinHook.h>
#include <cstdint>
#include <cstring>
#include "predictions.hpp"
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"

void record_stage(int, int, long long, long long);

namespace {
using P = void*;
using Byte = unsigned char;
Byte* image;
long long threshold;
thread_local unsigned supply_depth;
thread_local int distances;
int64_t (WINAPI *root)(int64_t);
bool apply_distance;

// Report one count per completed supply query. A negative tag rejects the run.
int64_t WINAPI route_distance(int64_t n) {
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                     reinterpret_cast<uintptr_t>(image);
    if ((ret != 0xcbf339 && ret != 0xcbf66f) || !supply_depth || distances < 0 ||
        v3::mp_state::role_relaxed(image) != 0u) return root(n);
    int64_t estimate;
    if (!v3::prediction::distance(n, estimate)) return root(n);
    if (distances == INT_MAX) { distances = -1; return root(n); }
    ++distances;
    if (apply_distance) return estimate;
    const auto actual = root(n);
    if (estimate != actual) distances = -1;
    return actual;
}

long long now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

struct Span {
    int kind, site;
    long long start = now();
    ~Span() {
        const auto end = now();
        if (kind == 70 && !--supply_depth && root) {
            record_stage(74, distances, start, end);
            distances = 0;
        }
        if (end - start >= (kind == 73 ? threshold / 20 : threshold))
            record_stage(kind, site, start, end);
    }
};

bool direct(unsigned site, unsigned target) {
    int displacement;
    std::memcpy(&displacement, image + site - 4, sizeof(displacement));
    return image[site - 5] == 0xe8 && site + displacement == target;
}

template<int kind, class Fn, unsigned... sites>
struct Probe;

template<int kind, class R, class... Args, unsigned... sites>
struct Probe<kind, R(Args...), sites...> {
    static inline R (WINAPI *original)(Args...);
    static R WINAPI run(Args... args) {
        const auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
        if (((site != sites) && ...)) return original(args...);
        // These pathfinders serve other tasks too. Keep the 5 us init probe inside AI supply.
        if constexpr (kind > 70) {
            if (!supply_depth) return original(args...);
        }
        if constexpr (kind == 70) ++supply_depth;
        Span timer{kind, static_cast<int>(site)};
        return original(args...);
    }

    template<size_t N>
    static bool watch(unsigned rva, const char (&bytes)[N]) {
        return !std::memcmp(image + rva, bytes, N - 1) && (direct(sites, rva) && ...) &&
               MH_CreateHook(image + rva, reinterpret_cast<P>(run),
                             reinterpret_cast<P*>(&original)) == MH_OK;
    }
};
} // namespace

bool prepare_ai(Byte* base, unsigned mode) {
    LARGE_INTEGER frequency;
    if (!base || !QueryPerformanceFrequency(&frequency)) return false;
    image = base;
    threshold = frequency.QuadPart / 10000; // 100 us
    if (mode & (v3::feature::audit_distance | v3::feature::fast_distance)) {
        if (!direct(0xcbf339, 0x3e5f330) || !direct(0xcbf66f, 0x3e5f330) ||
            std::memcmp(image + 0x3e5f330, "\x4c\x8b\xc9\x48\x83\xf9\x01\x7f\x04\x48\x8b\xc1\xc3\x49\x0f\xbd\xd1\xb9\x40\x00\x00\x00\x74\x09", 24) ||
            std::memcmp(image + 0x3e5f378, "\x49\xf7\xf8\x49\x03\xc0\x48\x99\x48\x2b\xc2\x48\xd1\xf8\x4c\x8b\xc0\x48\x3b\xc1\x7c\xe2\x48\x8b\xc1\xc3", 26) ||
            MH_CreateHook(image + 0x3e5f330, reinterpret_cast<P>(route_distance),
                          reinterpret_cast<P*>(&root)) != MH_OK) return false;
        apply_distance = mode & v3::feature::fast_distance;
    }
    // 60-64 belong to action 20. 65 is shared with 39, 66 covers 39, 67-69 cover 12.
    return Probe<60, void(P, P, P, P), 0x1619aa1>::watch(0x15f9bf0,
               "\x48\x8b\xc4\x4c\x89\x48\x20\x4c\x89\x40\x18\x48\x89\x50\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41") &&
           Probe<61, void(P, P, P, P), 0x1619ab2>::watch(0x15f8460,
               "\x48\x8b\xc4\x4c\x89\x48\x20\x4c\x89\x40\x18\x48\x89\x50\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41") &&
           Probe<62, P(P, P, P, P, P), 0x15fac7a>::watch(0x164c100,
               "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xf0\x48") &&
           Probe<63, P(P, P, P, P, P, P, P), 0x15fb031>::watch(0x1648c10,
               "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
           Probe<64, P(P, P, P), 0x15fa3dd, 0x15f956f>::watch(0x1649ab0,
               "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57\x48\x83\xec\x20\x48\x8b\x7a\x38\x33\xdb\x48\x63") &&
           Probe<64, P(P, P), 0x15f9e76, 0x15fa3fd, 0x15f9593>::watch(0x154f6f0,
               "\x48\x89\x5c\x24\x20\x55\x56\x57\x41\x56\x41\x57\x48\x83\xec\x20\x48\x8b\x5a\x50\x33\xf6\x48\x63") &&
           Probe<65, P(P, P, P, P, P, P), 0x164c335, 0x1600ebd, 0x16013b1>::watch(0x164bda0,
               "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
           Probe<66, void(P, P, P, P), 0x15ff21d>::watch(0x15fe750,
               "\x4c\x8b\xdc\x49\x89\x5b\x08\x49\x89\x73\x18\x4d\x89\x4b\x20\x49\x89\x53\x10\x57\x48\x81\xec\x50") &&
           Probe<66, Byte(P, P, P, P), 0x1600f8a, 0x1601486>::watch(0x15fd5b0,
               "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c") &&
           Probe<67, void(P, P, P, P, P), 0x15f0ce6>::watch(0x15ef8a0,
               "\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec") &&
           Probe<67, void(P, P, P, P, P, P), 0x15f0cc9>::watch(0x15f05f0,
               "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec") &&
           Probe<68, Byte(P, P, P, P, P), 0x15efaa2, 0x15efba4>::watch(0x15ed3c0,
               "\x48\x89\x5c\x24\x10\x4c\x89\x4c\x24\x20\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56") &&
           Probe<69, void(P, P, P, P), 0x15efab7, 0x15f0275>::watch(0x15ee4b0,
               "\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41") &&
           Probe<70, void(P, P, P, P), 0x164bf9d>::watch(0x1543a10,
               "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
           Probe<71, Byte(P, P, P, P), 0x1543c57>::watch(0xcc14c0,
               "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x6c\x24\x20\x55\x41\x56\x41") &&
           Probe<72, Byte(P, P), 0xcc1743>::watch(0xcbee30,
               "\x48\x89\x54\x24\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xe1\x48\x81") &&
           Probe<73, void(P, int, Byte), 0xcbefb4>::watch(0xcbea40,
               "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x20\x45\x33\xf6\x8b\xfa\x44");
}
