#pragma once

#include <windows.h>
#include <unknwn.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace v3::mesh_share {

using Byte = unsigned char;
using Tag = std::uint64_t;
struct Desc {
    unsigned length;
    Byte usage, pad[3];
    unsigned flags, stride;
    Byte dynamic;
};
static_assert(offsetof(Desc, dynamic) == 16);
using Make = Byte (WINAPI*)(IUnknown**, const Desc*, unsigned, const Byte*, unsigned);
inline Make original;

inline bool eligible(const Desc& d, unsigned bind, const Byte* bytes, unsigned n) noexcept {
    return bytes && d.length == n && n >= 4096 && n <= 4u * 1024 * 1024 && !d.usage &&
           !d.dynamic && !d.stride && (bind == 1 || bind == 2) && d.flags == bind * 4;
}

// Sample for admission only. Even an exact tag match requires a full comparison.
inline Tag fingerprint(const Byte* p, unsigned n, unsigned bind) noexcept {
    Tag h = n * 0x9e3779b97f4a7c15ULL + bind;
    for (unsigned i = 0; i <= 8; ++i) {
        Tag bits;
        std::memcpy(&bits, p + ((n - 8) * i >> 3), sizeof(bits));
        h = (h ^ bits) * 0x100000001b3ULL;
    }
    return h ^ (h >> 32);
}

struct Entry {
    Tag tag;
    unsigned size, bind;
    Byte* copy;
    IUnknown* object;
};
struct Session {
    void* device;
    unsigned limit, used, committed;
    Entry slots[8192];
};
inline SRWLOCK lock = SRWLOCK_INIT;
inline SRWLOCK close_lock = SRWLOCK_INIT;
inline Session* state;
inline std::atomic<Tag> last{};
inline std::atomic<bool> done{true};

inline unsigned budget(const MEMORYSTATUSEX& m) noexcept {
    if (m.ullAvailPageFile < (2ULL << 30) || m.ullAvailPhys < (1ULL << 30)) return 0;
    const auto free = m.ullAvailPhys < m.ullAvailPageFile ? m.ullAvailPhys : m.ullAvailPageFile;
    return static_cast<unsigned>(free >= (3ULL << 30) ? (24u << 20) : free / 128);
}

inline Session* start(void* device, unsigned limit) noexcept {
    if (!limit) return nullptr;
    auto p = static_cast<Session*>(VirtualAlloc(nullptr, sizeof(Session) + limit, MEM_RESERVE, PAGE_READWRITE));
    if (!p) return nullptr;
    if (!VirtualAlloc(p, sizeof(Session), MEM_COMMIT, PAGE_READWRITE)) {
        VirtualFree(p, 0, MEM_RELEASE);
        return nullptr;
    }
    ::new(p) Session{};
    p->device = device;
    p->limit = limit;
    return p;
}

inline void remember(Session& s, Entry& e, IUnknown* object, const Byte* data) noexcept {
    if (!object || e.object || e.size > s.limit - s.used) return;
    auto p = reinterpret_cast<Byte*>(&s + 1);
    const unsigned need = s.used + e.size;
    if (need > s.committed) {
        unsigned target = (need + 65535) & ~65535u;
        if (target > s.limit) target = s.limit;
        if (!VirtualAlloc(p + s.committed, target - s.committed, MEM_COMMIT, PAGE_READWRITE)) return;
        s.committed = target;
    }
    e.copy = p + s.used;
    std::memcpy(e.copy, data, e.size);
    s.used = need;
    object->AddRef();
    e.object = object;
    last.store(GetTickCount64(), std::memory_order_relaxed);
}

// Keep a tag on first use, copy only on the second, and never wait for a loader.
inline Byte try_share(void* device, IUnknown** out, const Desc* desc, unsigned bind,
                      const Byte* bytes, unsigned n) {
    const Tag tag = fingerprint(bytes, n, bind);
    if (!TryAcquireSRWLockExclusive(&lock)) return original(out, desc, bind, bytes, n);
    if (!state && !done.load(std::memory_order_relaxed)) {
        MEMORYSTATUSEX m{};
        m.dwLength = sizeof(m);
        if (GlobalMemoryStatusEx(&m)) state = start(device, budget(m));
        if (state) last.store(GetTickCount64(), std::memory_order_relaxed);
        else done.store(true, std::memory_order_release);
    }
    bool admit = false;
    if (state && state->device == device) {
        Entry& e = state->slots[tag & 8191];
        if (e.tag == tag && e.bind == bind && e.size == n) {
            if (e.object && !std::memcmp(bytes, e.copy, n)) {
                e.object->AddRef();
                *out = e.object;
                ReleaseSRWLockExclusive(&lock);
                return 1;
            }
            admit = !e.object;
        } else if (!e.object) {
            e = {tag, n, bind, nullptr, nullptr};
        }
    }
    ReleaseSRWLockExclusive(&lock);
    const Byte ok = original(out, desc, bind, bytes, n);
    if (ok && admit && TryAcquireSRWLockExclusive(&lock)) {
        if (state && state->device == device) {
            Entry& e = state->slots[tag & 8191];
            if (e.tag == tag && e.bind == bind && e.size == n) remember(*state, e, *out, bytes);
        }
        ReleaseSRWLockExclusive(&lock);
    }
    return ok;
}

// The first device owns the only loading window. Never reopen on replacement.
// Serialize teardown so every caller waits for in-flight releases to finish.
inline void close() noexcept {
    done.store(true, std::memory_order_release);
    AcquireSRWLockExclusive(&close_lock);
    AcquireSRWLockExclusive(&lock);
    Session* s = state;
    state = nullptr;
    ReleaseSRWLockExclusive(&lock);
    if (s) {
        for (auto& e : s->slots) if (e.object) e.object->Release();
        VirtualFree(s, 0, MEM_RELEASE);
    }
    ReleaseSRWLockExclusive(&close_lock);
}

inline void idle(Tag now) noexcept {
    if (done.load(std::memory_order_relaxed)) return;
    const auto t = last.load(std::memory_order_relaxed);
    if (t && now >= t && now - t >= 1500) close();
}

} // namespace v3::mesh_share
