#pragma once

#include <windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Clean-room GUI animation runtime-state pool telemetry and fixed-base
// reserve/on-demand-commit arena for Victoria 3 1.15.3
// (pdx_gui_animation_runtime_state.cpp).
//
// Verified 1.15.3 PE facts (victoria3.exe, SHA-256 e7fe351a...):
//   - Manager M = *(widget + 0xe8) -> +0xc0, global RW spinlock @ 0x5c70dcc
//   - Pool at M + 0x08, element stride 0x308 (776 B), growth factor 1.5f @ 0x4b32090:
//       +0x00 data*
//       +0x08 int32_t cap
//       +0x0c int32_t used
//       +0x10 IPdxAllocator* (vtbl[1] = +0x08 alloc(self, sz, align),
//                             vtbl[2] = +0x10 free(self, ptr))
//       +0x18 recursive mutex (0x50 B; lock 0x4411824, unlock 0x441182c)
//       +0x68 int32_t* free_idx  (separate allocator at +0x78)
//       +0x70 int32_t free_cap
//       +0x74 int32_t free_n
//   - Unlocked readers (e.g. 0x2dc0920 at 0x2dc095b/0x2dc09a7) index M+8 without
//     locking M+0x20, so moving/shrinking/evicting live slots is unsafe.
//   - Destructors ~AnimMgr (0x3904e90) -> ~Pool (0x38fcbc0) and Pool::Insert
//     (0x3956990) free pool->data solely via pool->alloc->vtbl[+0x10] (zero
//     direct mi_free bypasses across all 33 imul *, 0x308 functions).
//   - P0-B keeps pool->data fixed at a VirtualAlloc(MEM_RESERVE) base and
//     MEM_COMMITs in 1 MiB chunks on demand: zero double-buffer regrow peak,
//     zero 0x3964db0 deep-move+dtor hitch, zero 1.5x committed slack.
namespace v3::gui_anim_pool {

inline constexpr std::size_t kElemSize = 0x308u;
inline constexpr std::size_t kReserveBytes = 1024ull * 1024ull * 1024ull; // 1 GiB
inline constexpr std::size_t kCommitChunkBytes = 1024ull * 1024ull;       // 1 MiB
inline constexpr std::int32_t kArenaCap = static_cast<std::int32_t>(kReserveBytes / kElemSize);
inline constexpr std::size_t kMaxPools = 8u;
inline constexpr std::size_t kMaxVtables = 128u; // power of 2

inline constexpr std::uintptr_t kRvaPoolInsert = 0x3956990u;
inline constexpr std::uintptr_t kRvaAnimMgrDtor = 0x3904e90u;
inline constexpr std::uintptr_t kRvaPoolDtor = 0x38fcbc0u;
inline constexpr std::uintptr_t kRvaCreateOrGet = 0x3940620u;
inline constexpr std::uintptr_t kRvaWidgetTeardown = 0x3941040u;
inline constexpr std::uintptr_t kRvaMtxLock = 0x4411824u;
inline constexpr std::uintptr_t kRvaMtxUnlock = 0x441182cu;
inline constexpr std::uintptr_t kRvaSpinLock = 0x5c70dccu;

inline constexpr std::size_t kWidgetRecordIdxOff = 0x368u;
inline constexpr std::size_t kMgrPoolOff = 0x08u;

struct PdxAllocVtbl {
    void* (WINAPI* deleting_dtor)(void* self, unsigned flags);
    void* (WINAPI* alloc)(void* self, std::size_t bytes, std::size_t align);
    void (WINAPI* dealloc)(void* self, void* ptr);
};

struct PdxAlloc {
    const PdxAllocVtbl* vtbl;
};

struct PoolHeader {
    unsigned char* data;       // +0x00
    std::int32_t cap;          // +0x08
    std::int32_t used;         // +0x0c
    PdxAlloc* alloc;           // +0x10
    unsigned char mtx[0x50];   // +0x18
    std::int32_t* free_idx;    // +0x68
    std::int32_t free_cap;     // +0x70
    std::int32_t free_n;       // +0x74
};
static_assert(offsetof(PoolHeader, data) == 0x00u);
static_assert(offsetof(PoolHeader, cap) == 0x08u);
static_assert(offsetof(PoolHeader, used) == 0x0cu);
static_assert(offsetof(PoolHeader, alloc) == 0x10u);
static_assert(offsetof(PoolHeader, mtx) == 0x18u);
static_assert(offsetof(PoolHeader, free_idx) == 0x68u);
static_assert(offsetof(PoolHeader, free_cap) == 0x70u);
static_assert(offsetof(PoolHeader, free_n) == 0x74u);

struct VmOps {
    void* (*reserve)(std::size_t bytes) noexcept;
    bool (*commit)(void* addr, std::size_t bytes) noexcept;
    void (*release)(void* addr) noexcept;
};

inline void* win_reserve(std::size_t bytes) noexcept {
    return VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS);
}

inline bool win_commit(void* addr, std::size_t bytes) noexcept {
    return VirtualAlloc(addr, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}

inline void win_release(void* addr) noexcept {
    if (addr) VirtualFree(addr, 0, MEM_RELEASE);
}

inline constexpr VmOps kWinVmOps{&win_reserve, &win_commit, &win_release};

inline bool parse_arena_enabled_env(const char* value) noexcept {
    if (!value || !value[0]) return true;
    if (value[0] == '0' && value[1] == '\0') return false;
    if (value[0] == '1' && value[1] == '\0') return true;
    return true;
}

inline std::size_t align_up(std::size_t value, std::size_t gran) noexcept {
    const std::size_t rem = value % gran;
    return rem == 0 ? value : (value + (gran - rem));
}

struct ArenaPoolSlot;

struct ForwardAlloc {
    const PdxAllocVtbl* vtbl;
    PdxAlloc* orig_alloc;
    ArenaPoolSlot* owner;
};

struct ArenaPoolSlot {
    PoolHeader* pool = nullptr;
    unsigned char* arena_base = nullptr;
    std::size_t reserve_bytes = 0;
    std::size_t committed_bytes = 0;
    std::int32_t arena_cap = 0;
    PdxAlloc* orig_alloc = nullptr;
    ForwardAlloc fwd{};
    std::int32_t last_cap = 0;
    std::int32_t last_used = 0;
    std::int32_t last_free_n = 0;
    std::int32_t peak_live = 0;
    bool active = false;
    bool tripped = false;

    std::int32_t committed_capacity() const noexcept {
        const auto count = static_cast<std::int32_t>(committed_bytes / kElemSize);
        return count < arena_cap ? count : arena_cap;
    }
};

struct ArenaStats {
    std::atomic<unsigned long long> pools_seen{0};
    std::atomic<unsigned long long> arenas_attached{0};
    std::atomic<unsigned long long> arenas_released{0};
    std::atomic<unsigned long long> commit_calls{0};
    std::atomic<unsigned long long> committed_peak_bytes{0};
    std::atomic<unsigned long long> fallback_reserve{0};
    std::atomic<unsigned long long> fallback_commit{0};
    std::atomic<unsigned long long> fallback_cap{0};
    std::atomic<unsigned long long> inserts{0};
    std::atomic<unsigned long long> regrows{0};
    std::atomic<unsigned long long> regrow_max_us{0};
};

inline void atomic_max(std::atomic<unsigned long long>& dst, unsigned long long val) noexcept {
    unsigned long long cur = dst.load(std::memory_order_relaxed);
    while (val > cur && !dst.compare_exchange_weak(cur, val, std::memory_order_relaxed)) {}
}

// Fixed-size arena registry managing up to kMaxPools live GUI animation pools.
// All fields are trivially default-initializable (zero atexit / zero emutls).
struct ArenaRegistry {
    SRWLOCK lock = SRWLOCK_INIT;
    ArenaPoolSlot slots[kMaxPools]{};
    ArenaStats stats{};
    std::size_t reserve_bytes = kReserveBytes;
    std::size_t commit_chunk_bytes = kCommitChunkBytes;
    VmOps vm = kWinVmOps;

    static void* WINAPI fwd_dtor(void* self, unsigned) noexcept {
        // Pool never owns orig_alloc; do not delete it here.
        return self;
    }

    static void* WINAPI fwd_alloc(void* self, std::size_t bytes, std::size_t align) noexcept {
        auto* fw = static_cast<ForwardAlloc*>(self);
        if (!fw || !fw->orig_alloc || !fw->orig_alloc->vtbl || !fw->orig_alloc->vtbl->alloc) {
            return nullptr;
        }
        return fw->orig_alloc->vtbl->alloc(fw->orig_alloc, bytes, align);
    }

    static void WINAPI fwd_dealloc(void* self, void* ptr) noexcept;
    static inline constexpr PdxAllocVtbl kFwdVtbl{&fwd_dtor, &fwd_alloc, &fwd_dealloc};

    ArenaPoolSlot* find_or_claim_locked(PoolHeader* pool, bool& newly_seen) noexcept {
        newly_seen = false;
        ArenaPoolSlot* free_slot = nullptr;
        for (std::size_t i = 0; i < kMaxPools; ++i) {
            if (slots[i].pool == pool) return &slots[i];
            if (!free_slot && slots[i].pool == nullptr && !slots[i].active &&
                slots[i].arena_base == nullptr) {
                free_slot = &slots[i];
            }
        }
        if (free_slot) {
            free_slot->pool = pool;
            free_slot->tripped = false;
            free_slot->last_cap = 0;
            free_slot->last_used = 0;
            free_slot->last_free_n = 0;
            free_slot->peak_live = 0;
            newly_seen = true;
            stats.pools_seen.fetch_add(1, std::memory_order_relaxed);
        }
        return free_slot;
    }

    // Must be called while holding pool->mtx (recursive mutex at pool+0x18).
    // Returns true if the arena successfully satisfies [used] without native regrow.
    bool ensure_capacity(PoolHeader* pool, bool arena_enabled, bool& saw_native_growth) noexcept {
        saw_native_growth = false;
        if (!pool) return false;
        AcquireSRWLockExclusive(&lock);
        bool newly_seen = false;
        ArenaPoolSlot* slot = find_or_claim_locked(pool, newly_seen);
        if (!slot) {
            ReleaseSRWLockExclusive(&lock);
            return false;
        }
        const std::int32_t cur_used = pool->used;
        const std::int32_t cur_free = pool->free_n;
        const std::int32_t cur_cap = pool->cap;
        slot->last_used = cur_used;
        slot->last_free_n = cur_free;
        slot->last_cap = cur_cap;
        if (cur_used >= cur_free && (cur_used - cur_free) > slot->peak_live) {
            slot->peak_live = cur_used - cur_free;
        }

        // Fast path: free list satisfies insert without touching backing storage.
        if (cur_free > 0) {
            ReleaseSRWLockExclusive(&lock);
            return slot->active;
        }

        if (!arena_enabled || slot->tripped) {
            saw_native_growth = (!slot->active && cur_used == cur_cap);
            ReleaseSRWLockExclusive(&lock);
            return false;
        }

        const std::int32_t max_slots = static_cast<std::int32_t>(reserve_bytes / kElemSize);
        if (max_slots <= 0 || commit_chunk_bytes < kElemSize) {
            slot->tripped = true;
            ReleaseSRWLockExclusive(&lock);
            return false;
        }

        // Attach strictly when the pool is empty and unallocated (never migrate live data).
        if (!slot->active) {
            if (pool->data != nullptr || cur_used != 0 || cur_cap != 0 || !pool->alloc ||
                !pool->alloc->vtbl || !pool->alloc->vtbl->alloc || !pool->alloc->vtbl->dealloc) {
                saw_native_growth = (cur_used == cur_cap);
                ReleaseSRWLockExclusive(&lock);
                return false;
            }
            const std::size_t res_bytes = static_cast<std::size_t>(max_slots) * kElemSize;
            const std::size_t alloc_res = align_up(res_bytes, commit_chunk_bytes);
            auto* base = static_cast<unsigned char*>(vm.reserve(alloc_res));
            if (!base) {
                slot->tripped = true;
                stats.fallback_reserve.fetch_add(1, std::memory_order_relaxed);
                ReleaseSRWLockExclusive(&lock);
                return false;
            }
            const std::size_t init_commit = commit_chunk_bytes <= alloc_res ? commit_chunk_bytes : alloc_res;
            if (!vm.commit(base, init_commit)) {
                vm.release(base);
                slot->tripped = true;
                stats.fallback_commit.fetch_add(1, std::memory_order_relaxed);
                ReleaseSRWLockExclusive(&lock);
                return false;
            }
            slot->arena_base = base;
            slot->reserve_bytes = alloc_res;
            slot->committed_bytes = init_commit;
            slot->arena_cap = max_slots;
            slot->orig_alloc = pool->alloc;
            slot->fwd = ForwardAlloc{&kFwdVtbl, pool->alloc, slot};
            slot->active = true;
            pool->data = base;
            pool->cap = slot->committed_capacity();
            pool->alloc = reinterpret_cast<PdxAlloc*>(&slot->fwd);
            slot->last_cap = pool->cap;
            stats.arenas_attached.fetch_add(1, std::memory_order_relaxed);
            stats.commit_calls.fetch_add(1, std::memory_order_relaxed);
            atomic_max(stats.committed_peak_bytes, init_commit);
            ReleaseSRWLockExclusive(&lock);
            return true;
        }

        // Arena already active: verify header matches our reservation.
        if (pool->data != slot->arena_base || cur_used < 0) {
            slot->tripped = true;
            ReleaseSRWLockExclusive(&lock);
            return false;
        }

        const std::size_t needed_slots = static_cast<std::size_t>(cur_used) + 1u;
        if (needed_slots > static_cast<std::size_t>(slot->arena_cap)) {
            // Force native regrow path in 0x3956990: alloc new heap buf via orig_alloc,
            // move live elements, call fwd_dealloc(arena_base) to VirtualFree and restore alloc.
            pool->cap = cur_used;
            slot->tripped = true;
            stats.fallback_cap.fetch_add(1, std::memory_order_relaxed);
            ReleaseSRWLockExclusive(&lock);
            return false;
        }

        const std::size_t needed_bytes = needed_slots * kElemSize;
        if (needed_bytes > slot->committed_bytes) {
            const std::size_t target = align_up(needed_bytes, commit_chunk_bytes);
            const std::size_t clamped = target <= slot->reserve_bytes ? target : slot->reserve_bytes;
            const std::size_t delta = clamped - slot->committed_bytes;
            if (!vm.commit(slot->arena_base + slot->committed_bytes, delta)) {
                pool->cap = cur_used;
                slot->tripped = true;
                stats.fallback_commit.fetch_add(1, std::memory_order_relaxed);
                ReleaseSRWLockExclusive(&lock);
                return false;
            }
            slot->committed_bytes = clamped;
            pool->cap = slot->committed_capacity();
            slot->last_cap = pool->cap;
            stats.commit_calls.fetch_add(1, std::memory_order_relaxed);
            atomic_max(stats.committed_peak_bytes, clamped);
        }
        ReleaseSRWLockExclusive(&lock);
        return true;
    }

    void record_post_insert(PoolHeader* pool) noexcept {
        if (!pool) return;
        AcquireSRWLockExclusive(&lock);
        for (std::size_t i = 0; i < kMaxPools; ++i) {
            if (slots[i].pool == pool) {
                slots[i].last_used = pool->used;
                slots[i].last_free_n = pool->free_n;
                slots[i].last_cap = pool->cap;
                if (pool->used >= pool->free_n && (pool->used - pool->free_n) > slots[i].peak_live) {
                    slots[i].peak_live = pool->used - pool->free_n;
                }
                break;
            }
        }
        ReleaseSRWLockExclusive(&lock);
    }

    // Handles arena_base release invoked through ForwardAlloc::dealloc (under ~Pool or fallback).
    bool release_if_owned_arena(ForwardAlloc* fw, void* ptr) noexcept {
        if (!fw) return false;
        AcquireSRWLockExclusive(&lock);
        ArenaPoolSlot* slot = fw->owner;
        if (!slot || slot < slots || slot >= slots + kMaxPools || !ptr || ptr != slot->arena_base) {
            ReleaseSRWLockExclusive(&lock);
            return false;
        }
        PdxAlloc* orig = fw->orig_alloc;
        if (slot->pool && slot->pool->alloc == reinterpret_cast<PdxAlloc*>(fw)) {
            slot->pool->alloc = orig;
        }
        void* base_to_free = slot->arena_base;
        slot->arena_base = nullptr;
        slot->committed_bytes = 0;
        slot->reserve_bytes = 0;
        slot->arena_cap = 0;
        slot->orig_alloc = nullptr;
        slot->active = false;
        const VmOps ops = vm;
        stats.arenas_released.fetch_add(1, std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&lock);
        ops.release(base_to_free);
        return true;
    }

    // Belt-and-suspenders detach after ~AnimMgr returns.
    void detach_pool(PoolHeader* pool) noexcept {
        if (!pool) return;
        void* base_to_free = nullptr;
        VmOps ops{};
        AcquireSRWLockExclusive(&lock);
        for (std::size_t i = 0; i < kMaxPools; ++i) {
            if (slots[i].pool == pool) {
                if (slots[i].active && slots[i].orig_alloc &&
                    pool->alloc == reinterpret_cast<PdxAlloc*>(&slots[i].fwd)) {
                    pool->alloc = slots[i].orig_alloc;
                }
                if (slots[i].arena_base) {
                    base_to_free = slots[i].arena_base;
                    ops = vm;
                    stats.arenas_released.fetch_add(1, std::memory_order_relaxed);
                }
                slots[i].pool = nullptr;
                slots[i].arena_base = nullptr;
                slots[i].reserve_bytes = 0;
                slots[i].committed_bytes = 0;
                slots[i].arena_cap = 0;
                slots[i].orig_alloc = nullptr;
                slots[i].active = false;
                slots[i].tripped = false;
                break;
            }
        }
        ReleaseSRWLockExclusive(&lock);
        if (base_to_free) ops.release(base_to_free);
    }

    void reset_for_test() noexcept {
        AcquireSRWLockExclusive(&lock);
        for (std::size_t i = 0; i < kMaxPools; ++i) {
            if (slots[i].arena_base) vm.release(slots[i].arena_base);
            slots[i] = ArenaPoolSlot{};
        }
        stats.pools_seen.store(0, std::memory_order_relaxed);
        stats.arenas_attached.store(0, std::memory_order_relaxed);
        stats.arenas_released.store(0, std::memory_order_relaxed);
        stats.commit_calls.store(0, std::memory_order_relaxed);
        stats.committed_peak_bytes.store(0, std::memory_order_relaxed);
        stats.fallback_reserve.store(0, std::memory_order_relaxed);
        stats.fallback_commit.store(0, std::memory_order_relaxed);
        stats.fallback_cap.store(0, std::memory_order_relaxed);
        stats.inserts.store(0, std::memory_order_relaxed);
        stats.regrows.store(0, std::memory_order_relaxed);
        stats.regrow_max_us.store(0, std::memory_order_relaxed);
        reserve_bytes = kReserveBytes;
        commit_chunk_bytes = kCommitChunkBytes;
        vm = kWinVmOps;
        ReleaseSRWLockExclusive(&lock);
    }
};

// Fixed-size open-addressing widget vtable histogram for #ifdef V3_PROFILE attribution.
// Tracks exact widget+0x368 transitions (-1 -> >=0 created, >=0 -> -1 torn down).
// Stores RVAs only (never raw virtual addresses).
struct VtableEntry {
    std::uintptr_t rva = 0;
    std::int64_t created = 0;
    std::int64_t torn_down = 0;
    bool used = false;
};

struct VtableHist {
    SRWLOCK lock = SRWLOCK_INIT;
    VtableEntry entries[kMaxVtables]{};
    std::atomic<unsigned long long> overflow{0};
    std::atomic<unsigned long long> created_total{0};
    std::atomic<unsigned long long> torn_down_total{0};

    static std::size_t hash_rva(std::uintptr_t v) noexcept {
        v ^= v >> 33;
        v *= 0xff51afd7ed558ccdULL;
        v ^= v >> 33;
        return static_cast<std::size_t>(v) & (kMaxVtables - 1u);
    }

    void record(std::uintptr_t rva, bool is_create) noexcept {
        if (is_create) created_total.fetch_add(1, std::memory_order_relaxed);
        else torn_down_total.fetch_add(1, std::memory_order_relaxed);
        AcquireSRWLockExclusive(&lock);
        const std::size_t start = hash_rva(rva);
        bool stored = false;
        for (std::size_t step = 0; step < kMaxVtables; ++step) {
            VtableEntry& e = entries[(start + step) & (kMaxVtables - 1u)];
            if (!e.used) {
                e.used = true;
                e.rva = rva;
                e.created = is_create ? 1 : 0;
                e.torn_down = is_create ? 0 : 1;
                stored = true;
                break;
            }
            if (e.rva == rva) {
                if (is_create) ++e.created;
                else ++e.torn_down;
                stored = true;
                break;
            }
        }
        ReleaseSRWLockExclusive(&lock);
        if (!stored) overflow.fetch_add(1, std::memory_order_relaxed);
    }

    std::size_t top_live(VtableEntry* out, std::size_t max_out) noexcept {
        if (!out || max_out == 0) return 0;
        VtableEntry snap[kMaxVtables]{};
        std::size_t count = 0;
        if (!TryAcquireSRWLockShared(&lock)) return 0;
        for (std::size_t i = 0; i < kMaxVtables; ++i) {
            if (entries[i].used && entries[i].created > entries[i].torn_down) {
                snap[count++] = entries[i];
            }
        }
        ReleaseSRWLockShared(&lock);
        std::size_t picked = count < max_out ? count : max_out;
        for (std::size_t i = 0; i < picked; ++i) {
            std::size_t best = i;
            std::int64_t best_live = snap[i].created - snap[i].torn_down;
            for (std::size_t j = i + 1; j < count; ++j) {
                const std::int64_t cand = snap[j].created - snap[j].torn_down;
                if (cand > best_live) {
                    best_live = cand;
                    best = j;
                }
            }
            if (best != i) {
                const VtableEntry tmp = snap[i];
                snap[i] = snap[best];
                snap[best] = tmp;
            }
            out[i] = snap[i];
        }
        return picked;
    }
};

// Runtime entry points wired later in tasks.cpp / build.ps1.
bool prepare(unsigned char* base, std::size_t image_size, bool enable_arena) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

// Internal hookable registry accessor (defined in gui_anim_pool.cpp, safe for inline tests).
inline ArenaRegistry g_registry{};

inline void WINAPI ArenaRegistry::fwd_dealloc(void* self, void* ptr) noexcept {
    auto* fw = static_cast<ForwardAlloc*>(self);
    if (!fw) return;
    PdxAlloc* orig = fw->orig_alloc;
    if (g_registry.release_if_owned_arena(fw, ptr)) return;
    if (orig && orig->vtbl && orig->vtbl->dealloc) {
        orig->vtbl->dealloc(orig, ptr);
    }
}

} // namespace v3::gui_anim_pool
