// Victoria 3 1.15.3. Change only the interval between consecutive empty searches.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <immintrin.h>
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"
#include "../wait/policy.hpp"

namespace {
using Byte = unsigned char;
using Search = Byte (WINAPI*)(Byte*, void**);
using Park = uintptr_t (WINAPI*)(Byte*);
Search original_search;
Park original_park;
Byte* image;
Byte* multiplayer;
unsigned fixed_delay, retry_limit;

constexpr uint64_t search_mode(uint64_t mode, bool combined) {
    return combined ? v3::feature::pause_search : mode & v3::feature::search;
}
static_assert(search_mode(v3::feature::player, false) == 0);
static_assert(search_mode(v3::feature::player, true) == v3::feature::pause_search);
static_assert(search_mode(v3::feature::adaptive_search, false) == v3::feature::adaptive_search);

bool bypass() {
    return multiplayer && __atomic_load_n(multiplayer, __ATOMIC_ACQUIRE) != 0;
}

using Counter = std::atomic<unsigned long long>;
static_assert(Counter::is_always_lock_free);
struct alignas(64) Counts {
    Counter empty{}, claimed{}, other{};
    std::atomic<unsigned> delay{};
};
Counts counts[2][64]; // One owner per live global-pool worker, sampled by the controller.
void increment(Counter& c) {
    c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

// Native wait microseconds round down to zero. Mark actual calls instead.
// A hash collision can only disqualify an empty retry from the experiment.
struct alignas(64) Mark { Counter serial{}; };
Mark marks[128];
Counter& marker(Byte* slot) {
    return marks[(reinterpret_cast<uintptr_t>(slot) >> 5) & 127].serial;
}
uintptr_t WINAPI park(Byte* slot) {
    if (!bypass() && __builtin_return_address(0) == image + 0x3e2112a)
        marker(slot).fetch_add(1, std::memory_order_relaxed);
    return original_park(slot);
}

template<class T> T read(Byte* p) {
    return __atomic_load_n(reinterpret_cast<T*>(p), __ATOMIC_ACQUIRE);
}
bool empty_ring(Byte* head) {
    return read<unsigned>(head) == read<unsigned>(head + 0x40);
}

Byte WINAPI search(Byte* worker, void** out) {
    if (bypass() || __builtin_return_address(0) != image + 0x3e216f6 || !worker || !out)
        return original_search(worker, out);
    auto* pool = read<Byte*>(worker);
    const auto tier = read<unsigned>(worker + 0x3c);
    const auto index = read<unsigned>(worker + 0x38);
    if (!pool || pool != read<Byte*>(image + 0x5ca4530) || tier > 1 || index >= 64)
        return original_search(worker, out);
    auto* queue = pool + (tier ? 0x3c0 : 0x680);
    auto* slots = read<Byte*>(queue);
    const auto size = read<unsigned>(queue + 0x18);
    if (!slots || index >= size || size > 64 || read<Byte*>(queue + 0x88 + index * 8) != worker)
        return original_search(worker, out);

    auto& mark = marker(slots + index * 0xa0);
    const auto before = mark.load(std::memory_order_relaxed);
    const auto keep_running = original_search(worker, out);
    if (bypass()) return keep_running;
    auto& row = counts[tier][index];
    if (keep_running && *out) {
        row.delay.store(0, std::memory_order_relaxed);
        increment(row.claimed);
        return keep_running;
    }
    // The native search has already handled exit, acquisition and all wakeups.
    if (keep_running && mark.load(std::memory_order_relaxed) == before &&
        read<Byte>(worker + 0x13) == 1 && read<int>(queue + 0x40) > 0 &&
        read<int>(queue + 0x80) == 0 && empty_ring(worker + 0x100)) {
        auto* shared = read<Byte*>(queue + 0x298);
        if (shared && empty_ring(shared + 0x80)) {
            increment(row.empty);
            unsigned delay = fixed_delay;
            if (retry_limit) {
                delay = row.delay.load(std::memory_order_relaxed);
                row.delay.store(v3::wait::next_retry(delay, retry_limit), std::memory_order_relaxed);
            }
            for (unsigned i = 0; i < delay; ++i) _mm_pause();
            return keep_running;
        }
    }
    row.delay.store(0, std::memory_order_relaxed);
    increment(row.other);
    return keep_running;
}
} // namespace

bool prepare_search(unsigned char* base, unsigned mode) {
    const bool combined = v3::feature::combined_schedule();
    const auto selected = search_mode(mode, combined);
    if (!selected) return true;
    const auto check = [base]<size_t N>(unsigned rva, const char (&bytes)[N]) {
        return !std::memcmp(base + rva, bytes, N - 1);
    };
    if (!base ||
        !check(0x3e20ff0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83\xec\x40\x48\x8b\xda") ||
        !check(0x3e216f1, "\xe8\xfa\xf8\xff\xff\x84\xc0\x74\x0d") ||
        !check(0x3e1f490, "\x40\x53\x48\x83\xec\x20\x48\x8b\xd9\xe8\x86\x23\x5f\x00\x85\xc0\x75\x5e\x81\x7b\x4c\xff\xff\xff") ||
        !check(0x3e21116, "\x49\x63\x46\x38\x48\x8d\x0c\x80\x48\xc1\xe1\x05\x48\x03\x0e\xe8\x66\xe3\xff\xff") ||
        !check(0x3e1fb38, "\x48\x89\x35\xf1\x49\xe8\x01") ||
        !check(0x3e21375, "\x4e\x8d\x34\xee\x49\x8b\x96\x88\x00\x00\x00\x4d\x89\xbe\x88\x00\x00\x00") ||
        !check(0x3e21039, "\x48\x89\x3b\xf0\xff\x86\x80\x00\x00\x00\x49\x8d\x8e\x00\x01\x00\x00") ||
        !check(0x3e21056, "\x48\x8b\x8e\x98\x02\x00\x00\x48\x83\xe9\x80") ||
        !check(0x3e21092, "\x41\x0f\xb6\x46\x13\x3c\x02\x75\x16") ||
        !check(0x3e210c3, "\x8b\x46\x40\x85\xc0\x0f\x8f\x95\x00\x00\x00")) return false;
    image = base;
    multiplayer = combined ? base + v3::mp_state::kRvaMpRole : nullptr;
    fixed_delay = (selected & v3::feature::pause_search) ? 2 : 0;
    retry_limit = (selected & v3::feature::adaptive_search)
        ? v3::wait::retry_cap(v3::wait::calibrate().pause_ns) : 0;
    return MH_CreateHook(base + 0x3e1f490, reinterpret_cast<void*>(park),
                         reinterpret_cast<void**>(&original_park)) == MH_OK &&
           MH_CreateHook(base + 0x3e20ff0, reinterpret_cast<void*>(search),
                         reinterpret_cast<void**>(&original_search)) == MH_OK;
}

void search_stats(unsigned long long* out) {
    if (!image) return;
    out[0] = out[1] = out[2] = 0;
    for (const auto& tier : counts)
        for (const auto& row : tier) {
            out[0] += row.empty.load(std::memory_order_relaxed);
            out[1] += row.claimed.load(std::memory_order_relaxed);
            out[2] += row.other.load(std::memory_order_relaxed);
        }
}
