#pragma once
#ifdef V3_PROFILE

#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>
#include "../scheduling/mp_state.hpp"

namespace v3::infra_parallel {

using Byte = unsigned char;
using RoadFn = void (WINAPI*)(void*, Byte, Byte, Byte);
using DispatchFn = void (WINAPI*)(void*, Byte*, void*);
using RangeFn = void (WINAPI*)(void*, void*, const int*, const bool*);

struct Slot {
    void* state;
    Byte kind, enabled, extra;
    unsigned claimed;
};
static_assert(sizeof(Slot) == 16);

// A native chunk walks [begin,end) in order and calls the road setter at most
// once per state. Pack its calls at the front of its own slice, without locks.
struct Slice {
    Slot* next;
    Slot* end;
    bool capture(void* state, Byte kind, Byte enabled, Byte extra) noexcept {
        if (next == end) return false;
        next->state = state;
        next->kind = kind;
        next->enabled = enabled;
        next->extra = extra;
        ++next;
        return true;
    }
};

struct Batch {
    Slot* slots;
    int count;
    std::atomic<unsigned> queued{0};
    std::atomic<unsigned> covered{0};
    std::atomic<unsigned> running{0};
    std::atomic<bool> overlap{false};

    bool claim(int first, int end) noexcept {
        if (first < 0 || end < first || end > count) return false;
        // Use the first slot's spare word in each group of 32. A length sum alone
        // cannot exclude overlap, and road writes may be sparse or absent.
        for (unsigned pos = first; pos < unsigned(end);) {
            const unsigned bit = pos % 32;
            const unsigned n = (std::min)(32 - bit, unsigned(end) - pos);
            const unsigned mask = (UINT32_MAX >> (32 - n)) << bit;
            std::atomic_ref claimed(slots[pos - bit].claimed);
            if (claimed.fetch_or(mask, std::memory_order_relaxed) & mask) return false;
            pos += n;
        }
        return true;
    }

    unsigned commit(RoadFn fn) const {
        if (!queued.load(std::memory_order_relaxed)) return 0;
        unsigned done = 0;
        for (int i = 0; i < count; ++i) {
            const auto& c = slots[i];
            if (!c.state) continue;
            fn(c.state, c.kind, c.enabled, c.extra);
            ++done;
        }
        return done;
    }
};

struct SrwExclusiveGuard {
    SRWLOCK* lock;
    explicit SrwExclusiveGuard(SRWLOCK* l) noexcept : lock(l) { AcquireSRWLockExclusive(lock); }
    ~SrwExclusiveGuard() noexcept { ReleaseSRWLockExclusive(lock); }
    SrwExclusiveGuard(const SrwExclusiveGuard&) = delete;
    SrwExclusiveGuard& operator=(const SrwExclusiveGuard&) = delete;
};

inline const Byte* image = nullptr;
inline DispatchFn dispatch = nullptr;
inline RangeFn run_range = nullptr;
inline RoadFn road = nullptr;
inline thread_local Slice* local = nullptr;
struct RestoreSlice { Slice* saved = local; ~RestoreSlice() { local = saved; } };
inline SRWLOCK writes = SRWLOCK_INIT;
inline std::atomic<void*> owner{nullptr};
inline Batch* active = nullptr;
inline std::atomic_flag busy{};
inline std::atomic<bool> requested{false}, ready{false};
inline std::atomic<unsigned long long> batches{}, states{}, queued{}, committed{}, fallback{}, bad{};
inline std::atomic<unsigned long long> overlapped{}, work_us{}, commit_us{};

template<class T> inline T load(const void* p, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const Byte*>(p) + offset, sizeof(value));
    return value;
}

inline bool matches(const void* closure) noexcept {
    return closure && load<const Byte*>(closure, 0) == image + 0x470cc38;
}

inline bool eligible(const void* desc) noexcept {
    if (!ready.load(std::memory_order_acquire) || bad.load()) return false;
    const auto closure = load<const void*>(desc, 0x88);
    if (matches(closure) && load<int>(desc, 0x90) == 0 && load<int>(desc, 0x94) > 0 &&
        !load<Byte>(desc, 0x9c) && !load<Byte>(desc, 0xb0)) return true;
    ++fallback;
    return false;
}

inline void WINAPI on_road(void* state, Byte kind, Byte enabled, Byte extra) {
    if (__builtin_return_address(0) == image + 0xdde3df && local) {
        if (local->capture(state, kind, enabled, extra)) return;
        // A broken range contract invalidates this run. Never repeat a state.
        ++bad;
        SrwExclusiveGuard lock(&writes);
        return road(state, kind, enabled, extra);
    }
    road(state, kind, enabled, extra);
}

inline void WINAPI on_range(void* ctx, void* next, const int* range, const bool* last) {
    RestoreSlice restore;
    local = nullptr;
    if (!ctx || ctx != owner.load(std::memory_order_acquire))
        return run_range(ctx, next, range, last);
    auto& batch = *active;
    if (!range || !batch.claim(range[0], range[1])) {
        ++bad;
        return;
    }
    const int first = range[0], end = range[1];
    Slice slice{batch.slots + first, batch.slots + end};
    local = &slice;
    if (first != end && batch.running.fetch_add(1, std::memory_order_relaxed))
        batch.overlap.store(true, std::memory_order_relaxed);
    run_range(ctx, next, range, last);
    if (first != end) batch.running.fetch_sub(1, std::memory_order_relaxed);
    batch.queued.fetch_add(unsigned(slice.next - (batch.slots + first)), std::memory_order_relaxed);
    batch.covered.fetch_add(unsigned(end - first), std::memory_order_relaxed);
}

inline void run_batch(void* task, Byte* desc, void* next) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    auto* closure = load<Byte*>(desc, 0x88);
    const int range[]{load<int>(desc, 0x90), load<int>(desc, 0x94)};
    const auto* vec = load<const Byte*>(closure, 8);
    auto* data = vec ? load<void* const*>(vec, 0) : nullptr;
    const int count = range[1];
    // Fall back before dispatch. Replaying a state after its counters changed is unsafe.
    const auto serial = [&] {
        ++fallback;
        RestoreSlice restore;
        local = nullptr;
        SrwExclusiveGuard lock(&writes);
        const bool last = true;
        return run_range(closure + 8, next, range, &last);
    };
    if (!data || range[0] || count <= 0 || count != load<int>(vec, 12) ||
        load<Byte>(desc, 0x9c) || load<Byte>(desc, 0xb0) || bad.load() ||
        busy.test_and_set(std::memory_order_acquire)) return serial();
    struct Unlock { ~Unlock() { busy.clear(std::memory_order_release); } } unlock;
    std::unique_ptr<Slot[]> slots(new (std::nothrow) Slot[count]{});
    if (!slots) return serial();
    Batch batch{slots.get(), count};
    {
        struct Reset {
            ~Reset() {
                owner.store(nullptr, std::memory_order_release);
                active = nullptr;
            }
        } reset;
        active = &batch;
        // 0xe314c0 passes the address of this closure's vector field to the range body.
        owner.store(closure + 8, std::memory_order_release);
        dispatch(task, desc, next);
    }
    // The native dispatcher has joined all chunks, including those run by its caller.
    const auto joined = Clock::now();
    SrwExclusiveGuard lock(&writes);
    const unsigned done = batch.commit(road);
    if (batch.covered.load() != unsigned(count) || batch.queued.load() != done) ++bad;
    const auto end = Clock::now();
    work_us += std::chrono::duration_cast<std::chrono::microseconds>(joined - start).count();
    commit_us += std::chrono::duration_cast<std::chrono::microseconds>(end - joined).count();
    queued += batch.queued.load();
    committed += done;
    overlapped += batch.overlap.load();
    states += count;
    ++batches;
}

inline void WINAPI on_dispatch(void* task, Byte* desc, void* next) {
    if (!ready.load(std::memory_order_acquire) || __builtin_return_address(0) != image + 0x14803b7 ||
        !desc || !matches(load<void*>(desc, 0x88)))
        return dispatch(task, desc, next);
    const unsigned role = mp_state::role_relaxed(image);
    if (role != 1u && role != 2u) return dispatch(task, desc, next);
    run_batch(task, desc, next);
}

using DisableHookFn = MH_STATUS (WINAPI*)(LPVOID);

inline bool install_hooks(Byte* base, DisableHookFn disable_fn) noexcept {
    ready.store(false, std::memory_order_release);
    if (!base) return false;
    image = base;
    const auto match = [base](unsigned rva, const char (&signature)[25]) {
        return std::memcmp(base + rva, signature, 24) == 0;
    };
    if (!match(0x147fa50, "\x4c\x89\x44\x24\x18\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x08\xfe\xff") ||
        !match(0x14803a2, "\xa8\x01\x74\x16\x4c\x8d\x45\x30\x48\x8d\x54\x24\x50\x49\x8b\xce\xe8\x99\xf6\xff\xff\xe9\xb1\x00") ||
        !match(0xe314c0, "\x48\x83\xc1\x08\xe9\x27\xcc\xfa\xff\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x8d\x05\x61\xb7\x8d\x03\x48") ||
        !match(0xdde0f0, "\x48\x89\x5c\x24\x08\x44\x88\x4c\x24\x20\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56") ||
        !match(0xdde405, "\xff\xc6\x41\x3b\xf6\x48\x8d\x1d\x6f\x0f\xed\x04\x0f\x85\x29\xfd\xff\xff\x48\x8b\x9c\x24\x10\x06") ||
        !match(0xcbb2e0, "\x48\x89\x5c\x24\x18\x48\x89\x6c\x24\x20\x56\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec\x30\x83") ||
        !match(0xdde3cd, "\x44\x0f\xb6\x0d\xb3\x0f\x92\x03\xb2\x04\x49\x8b\xcd\xe8\x01\xcf\xed\xff\x48\x8b\x44\x24\x48\x48") ||
        load<const Byte*>(base + 0x470cc38, 16) != base + 0xe314c0) {
        image = nullptr;
        return false;
    }
    // The detailed stage profiler may already own the dispatcher.
    struct Hook { unsigned rva; void* fn; void** orig; };
    const Hook hooks[]{
        {0x147fa50, reinterpret_cast<void*>(on_dispatch), reinterpret_cast<void**>(&dispatch)},
        {0xdde0f0, reinterpret_cast<void*>(on_range), reinterpret_cast<void**>(&run_range)},
        {0xcbb2e0, reinterpret_cast<void*>(on_road), reinterpret_cast<void**>(&road)}
    };
    unsigned created = 0;
    for (const auto& h : hooks) {
        *h.orig = nullptr;
        if (MH_CreateHook(base + h.rva, h.fn, h.orig) != MH_OK || !*h.orig) {
            if (*h.orig) {
                MH_RemoveHook(base + h.rva);
                *h.orig = nullptr;
            }
            while (created) {
                --created;
                MH_RemoveHook(base + hooks[created].rva);
                *hooks[created].orig = nullptr;
            }
            image = nullptr;
            return false;
        }
        ++created;
    }
    unsigned enabled = 0;
    for (const auto& h : hooks) {
        const MH_STATUS en_st = MH_EnableHook(base + h.rva);
        if (en_st != MH_OK && en_st != MH_ERROR_ENABLED) {
            bool can_remove[std::size(hooks)]{};
            for (std::size_t i = 0; i < std::size(hooks); ++i) can_remove[i] = true;
            // Disable previously enabled hooks before removing; retain trampoline and orig
            // pointer for any active hook whose disable fails (V3MF_HOOK_RETAINED safety rule).
            while (enabled) {
                --enabled;
                if (disable_fn) {
                    const MH_STATUS dis_st = disable_fn(base + hooks[enabled].rva);
                    can_remove[enabled] = (dis_st == MH_OK || dis_st == MH_ERROR_DISABLED);
                } else {
                    can_remove[enabled] = false;
                }
            }
            for (std::size_t i = std::size(hooks); i > 0; --i) {
                if (can_remove[i - 1]) {
                    MH_RemoveHook(base + hooks[i - 1].rva);
                    *hooks[i - 1].orig = nullptr;
                }
            }
            image = nullptr;
            return false;
        }
        ++enabled;
    }
    ready.store(true, std::memory_order_release);
    return true;
}

inline void install(Byte* base) noexcept {
    wchar_t value[2]{};
    if (GetEnvironmentVariableW(L"V3PERF_INFRA_PARALLEL", value, 2) != 1 || value[0] != L'1') return;
    requested.store(true);
#ifdef V3_TASK_QUEUE
    install_hooks(base, &MH_DisableHook);
#else
    install_hooks(base, nullptr);
#endif
}

inline std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!requested.load()) return 0;
    const int n = std::snprintf(buf, cap,
        "[diag_infra_parallel] ready=%u batches=%llu states=%llu queued=%llu committed=%llu "
        "fallback=%llu bad=%llu overlapped=%llu work_us=%llu commit_us=%llu\n",
        unsigned(ready.load()), batches.load(), states.load(), queued.load(), committed.load(),
        fallback.load(), bad.load(), overlapped.load(), work_us.load(), commit_us.load());
    if (n > 0 && std::size_t(n) < cap) return std::size_t(n);
    if (cap) buf[0] = '\0';
    return 0;
}

} // namespace v3::infra_parallel
#endif
