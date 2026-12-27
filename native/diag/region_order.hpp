#pragma once
#include <windows.h>
#include <MinHook.h>
#include <cstdio>
#include <cstring>
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"
#ifdef V3_PROFILE
#include "formation_trace.hpp"
#include "pop_runtime.hpp"
#endif

namespace v3::region_order {
template<class T> inline T read(const void* p, unsigned offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const unsigned char*>(p) + offset, sizeof(value));
    return value;
}

constexpr bool valid_role(unsigned role) noexcept {
#ifdef V3_PROFILE
    return role == 1 || role == 2;
#else
    return role <= 2;
#endif
}

using Advance = std::uintptr_t (WINAPI*)(void*, void*);
inline Advance original{};
inline const unsigned char* image{};
inline constexpr unsigned rva = 0x14867b0;
inline constexpr session_reset::Signature sites[] = {
    {rva, "\x48\x8b\xc4\x48\x89\x50\x10\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\xe8\xfd"},
    {0x1478903, "\xe8\xa8\xde\x00\x00\x90\x88\x1d\xbe\x7f\x7c\x04\x48\x83\x3d\x01\x84\x7f\x04\x00\x74\x2f\x48\x8b"},
    {0x1486d68, "\xe8\x93\x93\xff\xff\xc5\xfb\x10\x74\x24\x48\x80\x7c\x24\x50\x00\x75\x2a\x48\x8d\x8d\x38\x02\x00"},
    {0x14872b3, "\xe8\x48\xed\xff\xff\x48\x8b\x0d\xf9\x32\xfb\x03\x0f\xbf\x05\xf8\x32\xfb\x03\x66\x85\xc0\x79\x44"},
};
inline std::atomic<unsigned> enabled{}, added{}, moved{}, rejected{}, failed{}, unowned{};
inline std::atomic<unsigned> ticks{}, blocked{}, batches{}, busy{};
inline std::atomic<unsigned> entrants{};

// 0x9b5a69 uses signed template+0x10. Keep native membership and reject
// the complete insertion if any prefix key is unordered or non-unique.
inline int insert_tail(const void** data, int n, int capacity) noexcept {
    if (!data || n < 1 || n > capacity || n > 4096 || !data[n-1]) return -1;
    const auto* tail = data[n-1];
    const auto key = read<int>(tail, 0x10);
    int pos = n-1, last = 0;
    for (int i = 0; i < n-1; ++i) {
        if (!data[i]) return -1;
        const auto k = read<int>(data[i], 0x10);
        if ((i && k <= last) || k == key) return -1;
        if (k > key && pos == n-1) pos = i;
        last = k;
    }
    if (pos != n-1) {
        std::memmove(data + pos + 1, data + pos, (n-1-pos)*sizeof(*data));
        data[pos] = tail;
    }
    return pos;
}

#ifdef V3_PROFILE
// One immutable row per item in a completed batch. Original order is row order,
// resulting order is replayed by inserting key at index. No pointers or names.
struct Event {
    std::uint64_t generation;
    unsigned hour, role, count, index;
    int key;
    unsigned secondary;
};
static_assert(sizeof(Event) == 32);
inline Event events[4096]{};
inline std::atomic<unsigned> recorded{}, saved{};
inline std::atomic_flag flushing{};

struct TickCounts {
    std::uint64_t generation;
    unsigned hour, role, tick, command, seed_count;
    unsigned fully_executed_commands, fully_executed_non_ai_commands, sequence;
};
static_assert(sizeof(TickCounts) == 40);
inline TickCounts tick_counts[4096]{};
inline std::atomic<unsigned> tick_recorded{}, tick_saved{}, tick_dropped{}, tick_failed{};

inline bool record_tick(const unsigned char* logic, unsigned role, std::uint64_t gen) noexcept {
    if (!formation_trace::enabled.load(std::memory_order_acquire)) return false;
    const unsigned n = tick_recorded.load(std::memory_order_relaxed);
    const auto* serial = read<const unsigned*>(logic, 0x108);
    const int size = read<int>(logic, 0x114);
    if (n >= 4096 || !serial || reinterpret_cast<std::uintptr_t>(serial) % alignof(unsigned) ||
        size < 14 || size > read<int>(logic, 0x110)) {
        ++tick_dropped;
        return false;
    }
    // Save writer 0x1473aa4 indexes the token table at 0x1464210. Read only after the task join.
    const auto value = [serial](int i) { return __atomic_load_n(serial + i, __ATOMIC_RELAXED); };
    tick_counts[n] = {gen, read<unsigned>(logic, 8), role, value(1), value(0),
                      read<unsigned>(image, 0x5c70d8c), value(12), value(13), n};
    tick_recorded.store(n + 1, std::memory_order_release);
    return true;
}

inline void record(Event event) noexcept {
    if (!formation_trace::enabled.load(std::memory_order_acquire)) return;
    const unsigned n = recorded.load(std::memory_order_relaxed);
    if (n < 4096) {
        events[n] = event;
        recorded.store(n + 1, std::memory_order_release);
    } else ++failed;
}

inline void flush_rows(const wchar_t* prefix, const auto* rows, unsigned end,
                       std::atomic<unsigned>& cursor, std::atomic<unsigned>& errors) noexcept {
    const unsigned start = cursor.load();
    if (start < end) {
        wchar_t path[MAX_PATH];
        int n = std::swprintf(path, MAX_PATH, L"%ls\\%ls-%04u.bin",
                               formation_trace::directory, prefix, start);
        auto f = n > 0 && n < MAX_PATH ?
            CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr) :
            INVALID_HANDLE_VALUE;
        if (f != INVALID_HANDLE_VALUE) {
            const DWORD bytes = (end - start) * sizeof(*rows);
            DWORD wrote{};
            bool ok = WriteFile(f, rows + start, bytes, &wrote, nullptr) && wrote == bytes;
            if (CloseHandle(f) && ok) cursor.store(end);
            else ++errors;
        } else ++errors;
    }
}

inline void flush() noexcept {
    if (flushing.test_and_set(std::memory_order_acquire)) return;
    flush_rows(L"region-order", events, recorded.load(std::memory_order_acquire), saved, failed);
    flush_rows(L"tick-counts", tick_counts, tick_recorded.load(std::memory_order_acquire), tick_saved, tick_failed);
    const auto end = pop_witness::recorded.load(std::memory_order_acquire);
    if (pop_runtime::enabled) pop_runtime::reduce(end);
    flush_rows(L"pop-witness", pop_runtime::enabled ? pop_runtime::output : pop_witness::rows,
               end, pop_witness::saved, pop_witness::failed);
    flushing.clear(std::memory_order_release);
}
#endif

inline const unsigned char* running_logic(unsigned role) noexcept {
    if (!valid_role(role) || !__atomic_load_n(image + 0x5c9d6db, __ATOMIC_ACQUIRE) ||
        session_reset::active_hotjoins.load(std::memory_order_acquire)) return nullptr;
    const auto* app = read<const unsigned char*>(image, 0x5c70d70);
    if (!app || __atomic_load_n(reinterpret_cast<const int*>(image + 0x54658c8), __ATOMIC_ACQUIRE) != 2)
        return nullptr;
    // 0x36af687 acquires app+0x590. 0x4411879..0x441195b stores the owning
    // thread and depth. Never obtain the lock or touch the list from a worker.
    if (__atomic_load_n(reinterpret_cast<const DWORD*>(app + 0x5d8), __ATOMIC_ACQUIRE) != GetCurrentThreadId() ||
        __atomic_load_n(reinterpret_cast<const int*>(app + 0x5dc), __ATOMIC_ACQUIRE) <= 0) {
        ++unowned;
        return nullptr;
    }
    if (!pace::settled_game_phase(read<std::uint64_t>(app, 0x588))) return nullptr;
    return read<const unsigned char*>(app, 0x608);
}

inline bool settled(const unsigned char* logic, unsigned role, std::uint64_t gen) noexcept {
    return gen == session_reset::generation() &&
           __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) == role &&
           running_logic(role) == logic && logic[0x14e] == 1 &&
           __atomic_load_n(image + 0x5c408cd, __ATOMIC_ACQUIRE) == 1;
}

#ifdef V3_PROFILE
inline bool record_witness(const unsigned char* logic, const unsigned char* state,
                           unsigned role, std::uint64_t gen) noexcept {
    namespace pw = pop_witness;
    const auto hour = read<unsigned>(logic, 8);
    if (!pw::config.contains(hour)) return true;
    const auto index = pw::recorded.load(std::memory_order_relaxed);
    const auto width = pw::config.count, tick = index/width;
    if (tick >= 26) { pw::dropped += width; return true; }
    const auto expected = (tick < 13 ? pw::config.first : pw::config.second) + 6*(tick%13);
    bool current = true;
    for (unsigned k=0; k<width && current; ++k) {
        auto& row = pw::rows[index+k];
        row = {gen,role,hour,pw::config.blocks[k],index+k,0,0,0,0,0,0,0};
        row.error = hour == expected ? pop_runtime::capture(image,state,row) : 6;
        current = settled(logic,role,gen) && read<unsigned>(logic,8) == hour &&
                  read<const unsigned char*>(logic,0x120) == state;
    }
    // Publish the whole tick once. A changed owner invalidates every block,
    // while a failed read discards just the affected block.
    for (unsigned k=0; k<width; ++k) {
        auto& row = pw::rows[index+k];
        const auto error = current ? row.error : 5u;
        if (!error) continue;
        ++pw::rejected;
        row = {gen,role,hour,pw::config.blocks[k],index+k,error,0,0,0,0,0,0};
    }
    pw::recorded.store(index+width,std::memory_order_release);
    return current;
}
#endif

// 0x1486d68 has returned for every task and 0x14872b3 has finished.
// Never observe the vector while the original worker callbacks are running.
inline void finish(const unsigned char* logic, unsigned role, std::uint64_t gen) noexcept {
    ++ticks;
    if (!settled(logic,role,gen)) {
        ++blocked;
        return;
    }
    const auto* state = read<const unsigned char*>(logic, 0x120);
    if (!state) { ++blocked; return; }
#ifdef V3_PROFILE
    if (record_tick(logic, role, gen) && pop_witness::config.first && !record_witness(logic,state,role,gen)) {
        ++blocked;
        return;
    }
#endif
    const int n = read<int>(state, 0x4964);
    if (n == 0) return;
    const int capacity = read<int>(state, 0x4960);
    auto** data = read<const void**>(state, 0x4958);
    constexpr int limit = 256;
    if (!data || n < 0 || n > limit || n > capacity) { ++rejected; return; }

    const void* sorted[limit];
#ifdef V3_PROFILE
    unsigned char positions[limit];
#endif
    std::memcpy(sorted, data, n*sizeof(*data));
    unsigned shifts = 0;
    for (int i = 0; i < n; ++i) {
        const int index = insert_tail(sorted, i+1, limit);
        if (index < 0) { ++rejected; return; }
#ifdef V3_PROFILE
        positions[i] = static_cast<unsigned char>(index);
#endif
        shifts += index != i;
    }
#ifdef V3_PROFILE
    const auto hour = read<unsigned>(logic, 8);
    for (int i = 0; i < n; ++i)
        record({gen, hour, role, unsigned(i+1), positions[i],
                read<int>(data[i], 0x10), read<unsigned>(data[i], 0x14)});
#endif
    if (shifts) std::memcpy(data, sorted, n*sizeof(*data));
    ++batches;
    added += unsigned(n);
    moved += shifts;
}

inline std::uintptr_t dispatch(void* self, void* date, const void* caller) {
    const auto* logic = static_cast<const unsigned char*>(self);
    if (!enabled.load(std::memory_order_acquire) || !logic || date != logic+8 || caller != image+0x1478908)
        return original(self, date);
    const auto role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    if (!valid_role(role)) return original(self, date);
    const auto start_busy = busy.load();
    const auto depth = entrants.fetch_add(1);
    struct Guard { ~Guard() { --entrants; } } guard;
    if (depth) {
        ++busy;
        return original(self, date);
    }
    const auto gen = session_reset::generation();
    const auto result = original(self, date);
    const DWORD error = GetLastError();
    if (entrants.load() == 1 && busy.load() == start_busy) finish(logic,role,gen);
    else ++blocked;
    SetLastError(error);
    return result;
}

inline std::uintptr_t WINAPI on_advance(void* self, void* date) {
    return dispatch(self, date, __builtin_return_address(0));
}

inline void prepare(unsigned char* base, bool m2) noexcept {
    if (!base || !m2) return;
#ifdef V3_PROFILE
    wchar_t mode[2]{};
    if (GetEnvironmentVariableW(L"V3PERF_REGION_ORDER", mode, 2) != 1 ||
        mode[0] != L'1') return;
#endif
    for (const auto& site : sites)
        if (std::memcmp(base + site.rva, site.bytes, 24)) { ++failed; return; }
    void* trampoline{};
    if (MH_CreateHook(base+rva, reinterpret_cast<void*>(on_advance), &trampoline) != MH_OK) {
        ++failed;
        return;
    }
    if (!trampoline) {
        MH_RemoveHook(base+rva);
        ++failed;
        return;
    }
    original = reinterpret_cast<Advance>(trampoline);
    image = base;
#ifdef V3_PROFILE
    pop_witness::prepare(base);
    pop_runtime::prepare();
#endif
    enabled.store(1, std::memory_order_release);
}

inline std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!buf || !cap || (!enabled.load() && !failed.load())) return 0;
    const auto error = GetLastError();
#ifdef V3_PROFILE
    flush();
    const unsigned saved_count = saved.load();
#else
    constexpr unsigned saved_count = 0;
#endif
    int n = std::snprintf(buf, cap,
        "[diag_region_order] enabled=%u added=%u moved=%u rejected=%u unowned=%u saved=%u failed=%u "
        "ticks=%u batches=%u blocked=%u busy=%u\n",
        enabled.load(), added.load(), moved.load(), rejected.load(), unowned.load(), saved_count, failed.load(),
        ticks.load(), batches.load(), blocked.load(), busy.load());
#ifdef V3_PROFILE
    if (n > 0 && static_cast<std::size_t>(n) < cap && formation_trace::enabled.load()) {
        const int m = std::snprintf(buf + n, cap - n,
            "[diag_tick_counts] recorded=%u saved=%u dropped=%u failed=%u\n",
            tick_recorded.load(), tick_saved.load(), tick_dropped.load(), tick_failed.load());
        if (m > 0 && static_cast<std::size_t>(m) < cap - n) n += m;
        else buf[n] = '\0';
        if (pop_witness::config.first || pop_witness::failed.load()) {
            namespace pw = pop_witness;
            const int len = std::snprintf(buf + n, cap - n,
                "[diag_pop_witness] recorded=%u saved=%u rejected=%u dropped=%u failed=%u\n",
                pw::recorded.load(), pw::saved.load(), pw::rejected.load(), pw::dropped.load(), pw::failed.load());
            if (len > 0 && static_cast<std::size_t>(len) < cap - n) n += len;
            else buf[n] = '\0';
            namespace rt = pop_runtime;
            if (rt::enabled) {
                const int k = std::snprintf(buf + n, cap - n,
                    "[diag_pop_runtime] enabled=1 queued=%u reduced=%u reused=%u pages=%u "
                    "fallback=%u off_thread=%u patched=%u\n",
                    pw::recorded.load(), rt::reduced.load(), rt::reused.load(), rt::pages.load(),
                    rt::fallback.load(), rt::off_thread.load(), rt::patched.load());
                if (k > 0 && static_cast<std::size_t>(k) < cap - n) n += k;
                else buf[n] = '\0';
            }
        }
    }
#endif
    SetLastError(error);
    return n > 0 && static_cast<std::size_t>(n) < cap ? static_cast<std::size_t>(n) : 0;
}
} // namespace v3::region_order
