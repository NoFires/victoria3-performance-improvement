#pragma once

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <new>

namespace v3 {
// For the pinned 1.15.3 module only. Initialize once before publishing the hooks.
class TaskPool {
    static constexpr size_t batch = 64;
    struct alignas(64) Node {
        SLIST_ENTRY link;
        Node* next;
        void* owner;
        size_t count;
        uint64_t reserved;
        // Keep the native fixed allocator's prefix for read-only inspection.
        uint64_t consumed;
        uint16_t alignment, offset;
    };
    static_assert(sizeof(Node) == 64 && offsetof(Node, consumed) == 48);

    struct alignas(64) Region {
        SLIST_HEADER batches;
        SRWLOCK lock = SRWLOCK_INIT;
        uintptr_t start = 0;
        size_t capacity = 0;
        std::atomic<size_t> committed{0};
        // Slots outside the global list include live objects and FLS caches.
        // Reserve a whole batch before touching the list, even on a cold miss.
        std::atomic<size_t> held{0};
        static constexpr size_t trimming = SIZE_MAX;

        static Node* make_batch(uintptr_t address, size_t stride) {
            Node* head = nullptr;
            for (size_t i = 0; i < batch; ++i) {
                auto* n = new (reinterpret_cast<void*>(address + i * stride)) Node;
                n->next = head;
                n->owner = nullptr;
                n->consumed = stride;
                n->alignment = n->offset = 64;
                head = n;
            }
            head->count = batch;
            return head;
        }
        Node* pop() {
            auto* head = reinterpret_cast<Node*>(InterlockedPopEntrySList(&batches));
            if (head && head->count < batch)
                held.fetch_sub(batch - head->count, std::memory_order_release);
            return head;
        }
        bool hold(size_t count) {
            size_t n = held.load(std::memory_order_relaxed);
            do {
                if (n == trimming) return false;
            } while (!held.compare_exchange_weak(n, n + count, std::memory_order_acquire));
            return true;
        }
        Node* take(size_t stride) {
            if (!hold(batch)) return nullptr; // Native fallback during retirement.
            if (auto* head = pop()) return head;
            // Only the cold commit path needs a lock. Both batch sizes are page multiples.
            AcquireSRWLockExclusive(&lock);
            const size_t used = committed.load(std::memory_order_relaxed);
            const size_t bytes = batch * stride;
            auto* head = pop(); // A worker may have returned a batch while we waited.
            if (!head && used < capacity && VirtualAlloc(reinterpret_cast<void*>(start + used),
                                                        bytes, MEM_COMMIT, PAGE_READWRITE)) {
                head = make_batch(start + used, stride);
                committed.store(used + bytes, std::memory_order_release);
            }
            ReleaseSRWLockExclusive(&lock);
            if (!head) held.fetch_sub(batch, std::memory_order_release);
            return head;
        }
        void give(Node* head, size_t count) {
            head->count = count;
            InterlockedPushEntrySList(&batches, &head->link);
            held.fetch_sub(count, std::memory_order_release);
        }
        void retire(size_t stride) {
            // FLS teardown must not wait on other workers. Keep one warm batch
            // and preserve the entire reservation for private pointer checks.
            const size_t warm = batch * stride;
            if (committed.load(std::memory_order_relaxed) <= warm) return;
            size_t idle = 0;
            if (!held.compare_exchange_strong(idle, trimming, std::memory_order_acquire)) return;
            const auto bytes = committed.load(std::memory_order_relaxed);
            if (bytes > warm && VirtualFree(reinterpret_cast<void*>(start + warm),
                                            bytes - warm, MEM_DECOMMIT)) {
                InitializeSListHead(&batches);
                auto* head = make_batch(start, stride);
                InterlockedPushEntrySList(&batches, &head->link);
                committed.store(warm, std::memory_order_release);
            }
            held.store(0, std::memory_order_release);
        }
    } regions[2]{};

    struct Bin {
        Node* head;
        Node* spare;
        uint32_t count;
        bool borrowed;
    };
    struct Cache {
        Region* regions;
        Bin bins[2];
    };
    DWORD key = FLS_OUT_OF_INDEXES;
    uintptr_t vtable = 0;

    static void CALLBACK release_cache(void* value) {
        auto* c = static_cast<Cache*>(value);
        if (!c) return;
        for (size_t i = 0; i < 2; ++i) {
            auto& b = c->bins[i];
            if (b.head) c->regions[i].give(b.head, b.count);
            if (b.spare) c->regions[i].give(b.spare, batch);
            c->regions[i].retire(i ? 192 : 128);
        }
        HeapFree(GetProcessHeap(), 0, c);
    }

    Cache* create_cache() {
        auto* mem = HeapAlloc(GetProcessHeap(), 0, sizeof(Cache));
        if (!mem) return nullptr;
        auto* c = new (mem) Cache{regions, {}};
        if (FlsSetValue(key, c)) return c;
        HeapFree(GetProcessHeap(), 0, c);
        return nullptr;
    }

public:
    bool init(uintptr_t image_base) {
        if (!image_base || vtable) return false;
        DWORD_PTR mask = 0, system;
        GetProcessAffinityMask(GetCurrentProcess(), &mask, &system);
        const size_t cpus = mask ? std::popcount(mask) : GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        const size_t slots = std::clamp<size_t>(cpus * 16, 64, 1024) * batch;
        auto* memory = VirtualAlloc(nullptr, slots * (128 + 192), MEM_RESERVE, PAGE_READWRITE);
        if (!memory) return false;
        key = FlsAlloc(release_cache);
        if (key == FLS_OUT_OF_INDEXES) {
            VirtualFree(memory, 0, MEM_RELEASE);
            return false;
        }
        for (auto& r : regions) InitializeSListHead(&r.batches);
        regions[0].start = reinterpret_cast<uintptr_t>(memory);
        regions[0].capacity = slots * 128;
        regions[1].start = regions[0].start + regions[0].capacity;
        regions[1].capacity = slots * 192;
        vtable = image_base + 0x4b30790;
        return true;
    }

    void* try_alloc(void* owner, size_t size, uint32_t align) {
        if (!vtable || !owner || align != 64 || (size != 64 && size != 128)) return nullptr;
        uintptr_t vt, capacity;
        std::memcpy(&vt, owner, sizeof(vt));
        if (vt != vtable) return nullptr;
        std::memcpy(&capacity, static_cast<unsigned char*>(owner) + 0x20, sizeof(capacity));
        if (capacity != 0x140000 && capacity != 0x280000) return nullptr;
        auto* c = static_cast<Cache*>(FlsGetValue(key));
        if (!c) c = create_cache();
        if (!c) return nullptr;
        const size_t i = size == 128;
        auto& b = c->bins[i];
        if (!b.head) {
            b.head = b.spare ? b.spare : regions[i].take(size + sizeof(Node));
            if (!b.head) return nullptr;
            b.spare = nullptr;
            b.count = b.head->count;
            b.borrowed = true;
        }
        auto* n = b.head;
        b.head = n->next;
        --b.count;
        n->owner = owner;
        return n + 1;
    }

    // False delegates to native Free. Never send a private address to its free list.
    bool try_free(void* owner, void* ptr) {
        const uintptr_t address = reinterpret_cast<uintptr_t>(ptr);
        const size_t i = address >= regions[1].start;
        auto& r = regions[i];
        const size_t delta = address - r.start;
        if (delta >= r.capacity) return false;
        if (!owner || delta < sizeof(Node) || (delta - sizeof(Node)) % (i ? 192 : 128)) return true;
        auto* c = static_cast<Cache*>(FlsGetValue(key));
        // Stale addresses may race decommit. A non-empty local list already
        // pins this region. Otherwise pin it before checking the prefix.
        const bool pinned = c && (c->bins[i].head || c->bins[i].spare);
        if (!pinned && !r.hold(1)) return true;
        auto* n = reinterpret_cast<Node*>(address - sizeof(Node));
        const bool owned = delta < r.committed.load(std::memory_order_acquire) && n->owner == owner;
        if (!pinned) r.held.fetch_sub(1, std::memory_order_release);
        if (!owned) return true;
        n->owner = nullptr;
        if (!c) c = create_cache();
        if (!c) {
            n->next = nullptr;
            r.give(n, 1);
            return true;
        }
        auto& b = c->bins[i];
        n->next = b.head;
        b.head = n;
        if (++b.count == batch) {
            // Release-only workers should not trap an entire spare batch.
            if (b.spare || !b.borrowed) r.give(n, batch);
            else {
                n->count = batch;
                b.spare = n;
            }
            b.head = nullptr;
            b.count = 0;
        }
        return true;
    }

    size_t committed_bytes() const {
        return regions[0].committed.load() + regions[1].committed.load();
    }
};
} // namespace v3
