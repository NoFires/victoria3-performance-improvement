#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "../scheduling/features.hpp"
#include "fast_paths.hpp"
#include "mp_unlock.hpp"

namespace v3::ai {
namespace {
using DiplomacyFn = void (WINAPI*)(const void*, void*, void*, Result*, const void*);
using IsqrtFn = int64_t (WINAPI*)(int64_t);

DiplomacyFn orig_diplomacy = nullptr;
IsqrtFn orig_isqrt = nullptr;
unsigned char* image = nullptr;
Native native_helpers{};
std::atomic<unsigned long long> diplo_fast_hits{};

template<class T>
T load(const void* p) noexcept {
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

template<size_t N>
bool matches(const unsigned char* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

const void* resolve_diplo_manager() noexcept {
    if (!load<uint8_t>(image + 0x54658c8)) return nullptr;
    const auto* app = load<const unsigned char*>(image + 0x5c70d70);
    if (!app) return nullptr;
    const auto* logic = load<const unsigned char*>(app + 0x608);
    if (!logic) return nullptr;
    const auto* world = load<const unsigned char*>(logic + 0x120);
    return world ? (world + 0x1e38) : nullptr;
}

void WINAPI on_diplomacy(const void* action, void* actor, void* target,
                         Result* out, const void* text) {
    const auto ret = static_cast<u32>(reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                                      reinterpret_cast<uintptr_t>(image));
    const auto role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    if (ret == 0x15ebc00u && !text && action && actor && target && out &&
        (!role || v3::mp_unlock::enabled_for_role(v3::mp_unlock::kUnlockDiplomacy, role)) &&
        out->priority == 0 && out->reason == 0) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, static_cast<const unsigned char*>(action) + 0x70, sizeof(bits));
        if (bits <= 31u) {
            const void* manager = (!bits || (bits & 1u)) ? nullptr : resolve_diplo_manager();
            if (evaluate_diplomacy(ret, action, actor, target, out, text, manager, native_helpers)) {
                diplo_fast_hits.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
    }
    orig_diplomacy(action, actor, target, out, text);
}

int64_t WINAPI on_isqrt(int64_t n) {
    if (n <= 1) return n;
    int64_t est = 0;
    if (fast_isqrt(n, est)) return est;
    return orig_isqrt(n);
}
} // namespace

bool prepare(unsigned char* base, uint64_t mode, bool) {
    image = base;
    const bool timed = (mode & feature::observe_calls) != 0;
    if ((mode & feature::diplomacy_fast) && !timed) {
        if (!matches(base, 0x17b3e40, "\x48\x89\x5c\x24\x10\x4c\x89\x4c\x24\x20\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56") ||
            !matches(base, 0x15ebbe9, "\x48\x89\x44\x24\x20\x4c\x8d\x4d\xb8\x4c\x8b\xc7\x49\x8b\xd4\x49\x8b\xcf\xe8\x40\x82\x1c\x00") ||
            !matches(base, 0x17b3ef0, "\x8b\xdf\x41\xf6\x46\x70\x01\x75\x57") ||
            !matches(base, 0x17b40a0, "\x83\x3f\x00\x0f\x86\xa3\x05\x00\x00") ||
            !matches(base, 0x17d7a20, "\x4c\x8b\x41\x08\x41\xb9\x01\x00\x00\x00\x48\x8b\x11\x48\x8b\x49") ||
            !matches(base, 0x17d7ac0, "\x4c\x8b\x01\x41\xb9\x01\x00\x00\x00\x48\x8b\x51\x08\x48\x8b\x49") ||
            !matches(base, 0xca18a0, "\x48\x8b\x09\xe9\x18\x3f\xfd\xff\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc") ||
            !matches(base, 0xca1900, "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x48\x8b\x01\x48\x8b\x79") ||
            !matches(base, 0x733ce0, "\x48\x83\xec\x58\x48\x8b\x05\xfd\x4c\x57\x05\x8b\x11\x48\x85\xc0") ||
            !matches(base, 0xca1740, "\x48\x8b\x41\x08\x33\xd2\x44\x8b\x48\x18\x48\x8b\x01\x48\x63\x48"))
            return false;
        native_helpers = Native{
            reinterpret_cast<bool (*)(const Scope*)>(base + 0x17d7a20),
            reinterpret_cast<bool (*)(const Scope*)>(base + 0x17d7ac0),
            reinterpret_cast<bool (*)(const void* const*)>(base + 0xca18a0),
            reinterpret_cast<bool (*)(const Pair*)>(base + 0xca1900),
            reinterpret_cast<const void* (*)(const u32*)>(base + 0x733ce0),
            reinterpret_cast<bool (*)(const Pair*)>(base + 0xca1740),
        };
        if (MH_CreateHook(base + 0x17b3e40, reinterpret_cast<void*>(on_diplomacy),
                          reinterpret_cast<void**>(&orig_diplomacy)) != MH_OK) return false;
    }
    if ((mode & feature::fast_isqrt) && !timed) {
        if (!matches(base, 0x3e5f330, "\x4c\x8b\xc9\x48\x83\xf9\x01\x7f\x04\x48\x8b\xc1\xc3\x49\x0f\xbd\xd1\xb9\x40\x00\x00\x00\x74\x09") ||
            !matches(base, 0x3e5f378, "\x49\xf7\xf8\x49\x03\xc0\x48\x99\x48\x2b\xc2\x48\xd1\xf8\x4c\x8b\xc0\x48\x3b\xc1\x7c\xe2\x48\x8b\xc1\xc3") ||
            MH_CreateHook(base + 0x3e5f330, reinterpret_cast<void*>(on_isqrt),
                          reinterpret_cast<void**>(&orig_isqrt)) != MH_OK) return false;
    }
    return true;
}

void stats(unsigned long long* out) {
    out[0] = diplo_fast_hits.load(std::memory_order_relaxed);
}

} // namespace v3::ai
