#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstring>
#include "ship_queue_batch_fast.hpp"
#ifdef V3_TASK_QUEUE
#include "../../framework/src/hook_registry.h"
#endif
#include "ship_queue_pass.hpp"
#include "../scheduling/mp_state.hpp"
#include "../scheduling/session_reset.hpp"
#ifdef V3_PROFILE
#include "mp_unlock.hpp"
#endif

namespace v3::ship_queue_batch_fast {
namespace {

using CommandFn = void (WINAPI*)(void*);
using RefreshFn = void (WINAPI*)(void*, void*);
using ScalarFn = std::int64_t* (WINAPI*)(std::int64_t*, void*, void*);

CommandFn orig_command = nullptr;
RefreshFn orig_refresh = nullptr;
ScalarFn orig_scalar = nullptr;
unsigned char* image = nullptr;
thread_local Context ctx{};

std::atomic<unsigned long long> hits{0}, misses{0}, fallbacks{0};
#ifdef V3_PROFILE
std::atomic<unsigned long long> refresh_us{0}, scalar_us{0};
std::int64_t qpf = 0;

std::int64_t now() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

unsigned long long elapsed_us(std::int64_t start) noexcept {
    return static_cast<unsigned long long>((now() - start) * 1000000LL / qpf);
}
#endif

template <typename T>
T load(const unsigned char* p) noexcept {
    T x{};
    std::memcpy(&x, p, sizeof(x));
    return x;
}

Session session() noexcept {
    const std::uint8_t role = v3::mp_state::role_relaxed(image);
#ifdef V3_PROFILE
    const bool allowed = role == 0 || mp_unlock::enabled_for_role(mp_unlock::kUnlockShipQueueBatch, role);
#else
    const bool allowed = player_role(role);
#endif
    const auto* app = load<const unsigned char*>(image + 0x5c70d70);
    const auto* flags = app ? load<const unsigned char*>(app + 0x670) : nullptr;
    return {session_reset::generation(), role,
            allowed && flags && !(load<std::uint32_t>(flags) & (1u << 26))};
}

Key key(void* country) noexcept {
    const auto* c = static_cast<const unsigned char*>(country);
    // 0xd4d5f7..0xd4d712 resolves CShip and CShipTemplateVersion. A missing
    // database can log an error, so the native function must still run.
    return {load<const void*>(c + 0x400), load<const void*>(image + 0x5ca8c68),
            load<const void*>(image + 0x5caca38), load<std::int32_t>(c + 0x40c),
            load<std::int64_t>(image + 0x5c40e08)};
}

std::uintptr_t rva(void* ret) noexcept {
    return reinterpret_cast<std::uintptr_t>(ret) - reinterpret_cast<std::uintptr_t>(image);
}

void WINAPI on_command(void* cmd) {
    CommandScope scope(ctx, rva(__builtin_return_address(0)), session());
    orig_command(cmd);
}

void WINAPI on_refresh(void* mgr, void* country) {
    RefreshScope scope(ctx, mgr ? country : nullptr, rva(__builtin_return_address(0)), session());
#ifdef V3_PROFILE
    const auto start = now();
#endif
    orig_refresh(mgr, country);
#ifdef V3_PROFILE
    refresh_us.fetch_add(elapsed_us(start), std::memory_order_relaxed);
#endif
    hits.fetch_add(ctx.hits, std::memory_order_relaxed);
    misses.fetch_add(ctx.misses, std::memory_order_relaxed);
    fallbacks.fetch_add(ctx.fallbacks, std::memory_order_relaxed);
    ctx.hits = ctx.misses = ctx.fallbacks = 0;
}

std::int64_t* eval_scalar(std::uintptr_t ret, std::int64_t* out, void* country, void* tooltip) {
    if (ctx.stage != Context::Stage::refresh) return orig_scalar(out, country, tooltip);
#ifdef V3_PROFILE
    auto timed = [](std::int64_t* dest, void* owner, void* text) {
        const auto start = now();
        auto* result = orig_scalar(dest, owner, text);
        scalar_us.fetch_add(elapsed_us(start), std::memory_order_relaxed);
        return result;
    };
#else
    auto timed = orig_scalar;
#endif
    return scalar(ctx, ret, out, country, tooltip, timed, session, key);
}

std::int64_t* WINAPI on_scalar(std::int64_t* out, void* country, void* tooltip) {
    return eval_scalar(rva(__builtin_return_address(0)), out, country, tooltip);
}

using QueueFn = void (WINAPI*)(const unsigned char*, unsigned char*);
QueueFn orig_queue = nullptr;
thread_local pass::Scratch scratch{};
std::atomic<unsigned long long> fast_count{0}, prefix_count{0};

template<class Fn>
Fn native(std::uintptr_t address) {
    return reinterpret_cast<Fn>(image + address);
}

bool try_queue(const unsigned char* queue, unsigned char* out) {
    using namespace pass;
    if (ctx.stage != Context::Stage::refresh || session() != ctx.session) return false;
    const auto* app = load<const unsigned char*>(image + 0x5c70d70);
    const auto* flags = app ? load<const unsigned char*>(app + 0x670) : nullptr;
    if (!flags || !can_enter(queue, out, load<unsigned>(flags), true, scratch) ||
        !load<const void*>(image + 0x5c3e220) || !load<const void*>(image + 0x5cac100))
        return false;
    const auto owner_id = load<std::uint32_t>(queue + 0x50);
    using CountryFn = void* (WINAPI*)(const std::uint32_t*);
    auto* owner = static_cast<unsigned char*>(native<CountryFn>(0x735ba0)(&owner_id));
    // 0xd4e170: CCountry+0x10 vcall +8 is 0x728600: id != -1.
    if (!owner || owner != ctx.owner || owner_id == UINT32_MAX ||
        load<std::uint32_t>(owner + 0x18) != owner_id ||
        load<const void*>(owner + 0x10) != image + 0x46cad60 ||
        load<const void*>(image + 0x46cad68) != image + 0x728600) return false;
    auto source = [&] {
        return Range{load<const Entry*>(queue + 0x10), load<std::int32_t>(queue + 0x1c)};
    };
    using BudgetFn = I64* (WINAPI*)(I64*, void*);
    using ModifierFn = I64* (WINAPI*)(const void*, I64*, std::uint16_t);
    using CostFn = I64* (WINAPI*)(Entry, I64*);
    using RateFn = I64* (WINAPI*)(const Modifiers*, I64*, Entry);
    using ComputeFn = Pair* (WINAPI*)(Pair*, I64, I64, I64, I64);
    using AppendFn = Pair* (WINAPI*)(void*, const Pair*);
    Modifiers rates{owner, 0};
    auto prepare_budget = [&]() {
        I64 total = 0, used = 0;
        native<BudgetFn>(0xd4d330)(&total, owner);
        // Replaces the exact null-tooltip call at 0xd4e2a9, after its native prefix.
        eval_scalar(kRetQueue, &used, owner, nullptr);
        const auto* modifiers = load<const unsigned char*>(owner + 0xa28);
        native<ModifierFn>(0x850830)(modifiers + 0x10, &rates.value, load<std::uint16_t>(image + 0x543a294));
        return available(total, used);
    };
    auto compute = [&](Entry item, I64 budget, Pair& pair) {
        const auto amount = load<I64>(item + 0x48);
        I64 cost = 0, rate = 0;
        native<CostFn>(0xd4acf0)(item, &cost);
        native<RateFn>(0xd4cdd0)(&rates, &rate, item);
        native<ComputeFn>(0x8c3fe0)(&pair, rate, amount, budget, cost);
    };
    auto append = [&](const Pair& p) { native<AppendFn>(0x7c5bf0)(out, &p); };
    if (!pass::run(scratch, source, prepare_budget, compute, append)) return false;
    fast_count.fetch_add(1, std::memory_order_relaxed);
    prefix_count.fetch_add(load<std::uint32_t>(out + 12), std::memory_order_relaxed);
    return true;
}

void WINAPI on_queue(const unsigned char* queue, unsigned char* out) {
    if (rva(__builtin_return_address(0)) != 0xd4e9e9 || !try_queue(queue, out))
        orig_queue(queue, out);
}

struct Signature {
    std::uintptr_t rva;
    char bytes[25];
};

constexpr Signature signatures[] = {
    {0xd4e120, "\x48\x8b\xc4\x48\x89\x58\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x68\xb8\x48\x81"},
    {0xd4e9e4, "\xe8\x37\xf7\xff\xff\x45\x33\xe4\x44\x89\x64\x24\x20\x44\x39\x64\x24\x4c\x0f\x8e\xcc\x02\x00\x00"},
    {0xd4d330, "\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x55\x56\x57\x48\x83\xec\x20\x48\x8b\xea\x48\x8b\xf1\x48"},
    {0x850830, "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\x59\x08\x4c\x8b\xd1\x48\x63\x59\x14\x48\x8b\xfa"},
    {0xd4acf0, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x20\x48\x8b\xf9\x48\x8b\xf2"},
    {0xd4cdd0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57\x48\x83\xec\x20\x4d\x8b\x48\x40\xbd\xff\xff\x00"},
    {0x8c3fe0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x48\x8b\x5c\x24\x28\x49\x3b\xd1\x48"},
    {0x7c5bf0, "\x48\x89\x5c\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\xfa\x8b\x49\x08\x48\x63\x43\x0c\x3b"},
    {0x7c5c4b, "\x48\xc1\xe2\x04\xff\x50\x08\x48\x63\x4b\x0c\x48\x8b\xf0\xc5\xf8\x10\x07\x48\x03\xc9\xc5\xf8\x11"},
    {0x7c5cc6, "\x8d\x47\xff\x48\x98\x48\xc1\xe0\x04\x48\x03\x03\x48\x8b\x5c\x24\x40\x48\x83\xc4\x20\x5f\xc3\xcc"},
    {0x735ba0, "\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b"},
    {0xd4e3c0, "\x4c\x8b\x2f\x48\x85\xf6\x0f\x8e\x52\x01\x00\x00\x41\x8b\x55\x08\x41\x8b\xc7\x8b\x4c\x24\x4c\x85"},
    {0xd4e3e0, "\x39\x13\x0f\x84\xed\x00\x00\x00\xff\xc0\x48\x83\xc3\x04\x3b\xc1\x7c\xee\x89\x55\x50\x48\x8d\x55"},
    {0xd4e4d5, "\x83\xf8\xff\x0f\x84\x14\xff\xff\xff\xc5\xf9\xef\xc0\xc5\xfa\x7f\x45\xd0\x48\x8d\x55\xd0\x49\x8b"},
    {0xd4e504, "\xc4\xe1\xf9\x7e\xf0\x48\x2b\xf0\x48\x83\xc7\x08\x48\x8b\x5c\x24\x40\x49\x3b\xfc\x0f\x85\xa2\xfe"},
    {0xd80190, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x65\x48\x8b\x04"},
    {0xd4e290, "\x48\x8b\xd7\x48\x8d\x4d\x50\xe8\x94\xf0\xff\xff\x48\x8b\xd8\x45\x33\xc0\x48\x8b\xd7\x48\x8d\x4d"},
    {0xd4e37c, "\x44\x0f\xb7\x05\x10\xbf\x6e\x04\x48\x8d\x55\x50\xe8\xa3\x24\xb0\xff\x48\x8b\x45\x50\x48\x89\x45"},
    {0xd4e40e, "\xe8\xdd\xc8\xff\xff\x4d\x8b\xc5\x48\x8d\x55\x68\x48\x8d\x4d\xc0\xe8\xad\xe9\xff\xff\x48\x8b\x45"},
    {0x728600, "\x83\x79\x08\xff\x0f\x95\xc0\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x89\x5c\x24\x08\x48\x89\x6c"},
    {0xd4e151, "\x0f\x85\xdf\x03\x00\x00\x8b\x41\x50\x89\x45\x50\x48\x8d\x4d\x50\xe8\x3a\x7a\x9e\xff\x48\x8b\xf8"},
    {0x1512320, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x30\x48\x8b\xf1\x48\x83\xc1"},
    {0x15123b4, "\xe8\x37\xf5\x83\xff\x48\x8b\x5c\x24\x58\x48\x8b\x6c\x24\x60\x48\x83\xc4\x30\x41\x5e\x5f\x5e\xc3"},
    {0xd51800, "\x40\x57\x41\x56\x48\x83\xec\x28\x48\x8b\xba\x90\x0d\x00\x00\x48\x63\x82\x9c\x0d\x00\x00\x4c\x8d"},
    {0xd51a47, "\xe8\xb4\xfd\xff\xff\x48\x8b\xb4\x24\x88\x00\x00\x00\x48\x8b\xac\x24\x80\x00\x00\x00\x48\x83\xc4"},
    {0x1097d23, "\xe8\x18\x7b\x61\x02\x90\xc7\x44\x24\x50\x42\x00\x00\x00\xc7\x44\x24\x54\x03\x00\x00\x00\x48\x8d"},
    {0x1097e85, "\xe8\xb6\x70\x51\x00\x48\x8b\x03\x48\x8b\xcb\xff\x10\x33\xc9\xe8\x77\xf8\x4c\x00\xeb\x08\x48\x8b"},
    {0x1097e9b, "\x48\x8b\x03\x48\x8b\xcb\xff\x10\x83\x3d\x1e\xda\x3c\x04\x02\x74\x1a\x83\x3d\x05\xda\x3c\x04\x01"},
    {0xd4d5c0, "\x48\x89\x5c\x24\x20\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac"},
    {0xd4d36f, "\xe8\x4c\x02\x00\x00\x45\x33\xc0\x48\x8b\xd5\x48\x8d\x4c\x24\x48\xe8\xbc\x05\x00\x00\x48\x8b\x7c"},
    {0xd4e2a9, "\xe8\x12\xf3\xff\xff\x48\x8b\x0b\x48\x2b\x08\x45\x33\xff\x41\x8b\xf7\x48\x85\xc9\x48\x0f\x4f\xf1"},
    {0xd4d5f7, "\x48\x8b\x9a\x00\x04\x00\x00\x48\x63\x82\x0c\x04\x00\x00\x4c\x8d\x3c\x83\x49\x3b\xdf\x0f\x84\x10"},
    {0xd4d722, "\x4c\x8b\x0d\xdf\x36\xef\x04\xb9\x33\xf3\x04\xb5\x48\x8d\x04\x0f\x48\xba\x66\xe6\x09\x6a\x01\x00"},
    {0xd4d7c3, "\x49\x89\x16\x4d\x85\xe4\x0f\x84\x44\x01\x00\x00\x48\x85\xd2\x0f\x8e\x3b\x01\x00\x00\x48\x8d\x05"},
    {0x733c10, "\x48\x83\xec\x58\x48\x8b\x05\x4d\x50\x57\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b"},
    {0xaae900, "\x48\x83\xec\x58\x48\x8b\x05\x2d\xe1\x1f\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b"},
};

} // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;
    for (const auto& sig : signatures) {
        if (std::memcmp(base + sig.rva, sig.bytes, 24) != 0) return false;
    }
#ifdef V3_PROFILE
    LARGE_INTEGER freq{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;
    qpf = freq.QuadPart;
#endif
    image = base;
    struct Hook {
        std::uintptr_t rva;
        void* detour;
        void** original;
    };
    constexpr std::uintptr_t scalar_rva = 0xd4d5c0;
    const Hook hooks[] = {
        {0x1512320, reinterpret_cast<void*>(on_command), reinterpret_cast<void**>(&orig_command)},
        {0xd51800, reinterpret_cast<void*>(on_refresh), reinterpret_cast<void**>(&orig_refresh)},
        {scalar_rva, reinterpret_cast<void*>(on_scalar), reinterpret_cast<void**>(&orig_scalar)},
        {0xd4e120, reinterpret_cast<void*>(on_queue), reinterpret_cast<void**>(&orig_queue)},
    };
    for (const auto& hook : hooks) {
        if (MH_CreateHook(base + hook.rva, hook.detour, hook.original) != MH_OK) {
            for (const auto* p = &hook; p != hooks;) {
                --p;
                MH_RemoveHook(base + p->rva);
                *p->original = nullptr;
            }
            return false;
        }
    }
#ifdef V3_TASK_QUEUE
    v3_hook_counter(base + scalar_rva, "ship_queue.hits", []() -> uint64_t {
        return hits.load(std::memory_order_relaxed);
    });
#endif
    return true;
}

void stats(unsigned long long* out) noexcept {
    if (!out) return;
    out[0] = hits.load(std::memory_order_relaxed);
    out[1] = misses.load(std::memory_order_relaxed);
    out[2] = fallbacks.load(std::memory_order_relaxed);
}

void pass_stats(unsigned long long* out) noexcept {
    if (!out) return;
    out[0] = fast_count.load(std::memory_order_relaxed);
    out[1] = prefix_count.load(std::memory_order_relaxed);
}

#ifdef V3_PROFILE
void timing_stats(unsigned long long* out) noexcept {
    if (!out) return;
    out[0] = refresh_us.load(std::memory_order_relaxed);
    out[1] = scalar_us.load(std::memory_order_relaxed);
}
#endif

} // namespace v3::ship_queue_batch_fast
