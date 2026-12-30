#pragma once
#ifdef V3_PROFILE
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <initializer_list>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include "../scheduling/session_reset.hpp"
#include "../memory/oos_checksum_fast.hpp"

namespace v3::formation_trace {
using u32 = std::uint32_t;
using Bytes = const unsigned char*;
using Write = std::uintptr_t (WINAPI*)(const void*, const void*);
using Check = u32 (WINAPI*)(const void*, u32);
using Token = std::uintptr_t (WINAPI*)(const void*, u32);

template<class T> inline T read(const void* p, unsigned offset) noexcept {
    T v;
    std::memcpy(&v, static_cast<Bytes>(p) + offset, sizeof(v));
    return v;
}

// Rows contain no game strings, object IDs, process addresses or reconstructed fields.
// section = 1 manager, 2 manager cache, 3 per-object cache, 4 database object.
struct Header {
    u32 magic = 0x31354656, role{}, hour{}, sequence{};
    std::uint64_t generation{};
    u32 rows{}, cached{}, database{}, overflow{};
};
struct Row { u32 section_index, token, endpoint; };
struct Batch { Header h; Row data[65536]; };
static_assert(sizeof(Header) == 40 && sizeof(Row) == 12);

inline Batch batch;
inline wchar_t directory[MAX_PATH]{};
inline Bytes image{};
inline std::atomic<unsigned> enabled{}, saved{}, skipped{}, failed{}, serial{};
inline std::atomic_flag owner{};
// One relaxed load in the common case. The TLS writers still own their data.
inline constexpr unsigned formation_bit = 1, object_bit = 2;
inline constexpr unsigned object_mask = object_bit | (object_bit<<1) | (object_bit<<2);
inline std::atomic<unsigned> active{};
inline Check original_check{};
inline Token original_token{};
inline Write original_write[5]{};

// VR51 is a separate, optional snapshot. Keep VF51 rows and their offsets unchanged.
struct RegionKey { std::int32_t rank; u32 key; };
struct Regions { Header h; RegionKey keys[4096]; };
static_assert(sizeof(RegionKey) == 8 && offsetof(Regions, keys) == sizeof(Header));
inline Regions regions;

inline void capture_regions(const void* self, bool emitted) noexcept {
    // 0x151d395..0x151d3ab uses the adjusted writer self. 0x99f850 skips an
    // empty list and visits the other entries in pointer order without sorting.
    auto& h = regions.h;
    h = batch.h;
    h.magic = 0x31355256;
    h.overflow = 1;
    if (!self) return;
    const auto count = read<int>(self, 0x4ec);
    if (count < 0) return;
    h.rows = static_cast<u32>(count);
    if (count > 4096 || count > read<int>(self, 0x4e8) || (count != 0) != emitted) return;
    const auto data = read<Bytes>(self, 0x4e0);
    if (count && !data) return;
    for (int i = 0; i < count; ++i) {
        const auto region = read<Bytes>(data, i * sizeof(void*));
        if (!region) return;
        // Template sort keys (0x9b5a69 and 0x151bc20), never names or pointers.
        regions.keys[i] = {read<std::int32_t>(region, 0x10), read<u32>(region, 0x14)};
    }
    h.overflow = 0;
}

struct Field {
    u32 section_index{}, token{}, candidate{}, before{};
    int depth{};
};
struct Context {
    const void* writer{};
    const void* sink{};
    Field* field{};
    bool complete{};

    u32 state() const noexcept {
        // Same two already-written words consumed at 0x1487922..0x1487928.
        return (read<u32>(sink, 0x38) << 16) | read<u32>(sink, 0x3c);
    }

    void append(u32 value) noexcept {
        if (batch.h.rows < 65536)
            batch.data[batch.h.rows++] = {field->section_index, field->token, value};
        else
            batch.h.overflow = 1;
    }

    void on_token(u32 id) noexcept {
        if (read<int>(writer, 0x10) != field->depth) return;
        // A field key is confirmed by the following '='. Sample BEFORE its key,
        // after every write belonging to the preceding field. Ignore nested values.
        if (id == 1 && field->candidate) {
            append(field->before);
            field->token = field->candidate;
        }
        field->candidate = id >= 0x1b && id <= 0x6fff ? id : 0;
        if (field->candidate) field->before = state();
    }
};
inline thread_local Context* context{};

// VPO1: one opt-in hour, one file per physical block. 0 = live key, 1 = none key,
// 2 = entry end. Other tokens mark the ends of top-level object fields.
struct ObjectHeader {
    u32 magic, role, hour, sequence;
    std::uint64_t generation;
    u32 rows, block, endpoint, error;
    std::uint64_t identity;
};
struct ObjectRow { u32 slot, token, endpoint; };
inline u32 object_hour{}, object_blocks[3]{}, object_count{};

// Keep one matching population and formation frame for a late object trace.
inline bool capture_frame(u32 used, u32 hour) noexcept {
    return used < 128 || (used == 128 && object_hour && hour == object_hour);
}
inline std::atomic<unsigned> object_claimed{};
inline std::atomic<unsigned> object_saved{}, object_failed{};
inline std::atomic<const char*> object_reason{"none"};

struct Objects {
    ObjectHeader h;
    ObjectRow data[32768];
    void reject(const char* reason) {
        if (!h.error) object_reason = reason;
        h.error = 1;
    }
};
static_assert(offsetof(Objects, data)==48 && sizeof(ObjectRow)==12);
inline Objects object_frames[3];

inline bool object_target(const wchar_t* s) {
    auto number = [&s](u32& v) {
        const auto* first = s;
        while (*s >= L'0' && *s <= L'9') {
            const auto digit = static_cast<u32>(*s++ - L'0');
            if (v > (UINT32_MAX - digit)/10) return false;
            v = 10*v + digit;
        }
        return s != first;
    };
    u32 hour{}, blocks[3]{}, count{};
    const auto* start = s;
    if (!number(hour) || !hour || hour%6) return false;
    bool wide = s-start>10;
    while (*s && count<3) {
        if (*s++!=L',') return false;
        const auto* first = s;
        auto& block = blocks[count];
        if (!number(block) || block>=4096 || (count && block<=blocks[count-1])) return false;
        wide |= s-first>4;
        ++count;
    }
    if (*s || (count!=1 && (count!=3 || wide))) return false;
    object_hour = hour;
    object_count = count;
    std::memcpy(object_blocks,blocks,sizeof blocks);
    return true;
}

struct ObjectContext {
    Context stream;
    Bytes page;
    Objects& objects;
    u32 slot{}, kind{}, field{}, candidate{}, before{};
    bool closed{};
    u32 required{};

    void skip_empty() {
        while (slot < 1024 && read<u32>(page,slot*0x58+8)==UINT32_MAX) ++slot;
    }
    void add(u32 id, u32 value) {
        auto& h = objects.h;
        if (h.rows < 32768) objects.data[h.rows++] = {slot,id,value};
        else objects.reject("overflow");
    }
    std::uintptr_t token(u32 id, std::uintptr_t caller) {
        auto& h = objects.h;
        const auto depth = read<int>(stream.writer,0x10);
        if (caller == 0xebb624 || caller == 0xebb694) {
            // '=' after the native live ID or tombstone key. No IDs are persisted.
            skip_empty();
            if (kind || slot>=1024 || depth || id!=1) objects.reject("key");
            else {
                kind = caller==0xebb624 ? 1u : 2u;
                auto key = read<u32>(page,slot*0x58+8);
                if (kind==2) key = (key&0xff000000u) | (h.block*1024 + slot);
                for (auto word : {slot,kind,key})
                    for (int shift=0; shift<32; shift+=8)
                        h.identity = (h.identity ^ ((word>>shift)&255)) * 1099511628211ULL;
                add(kind-1,stream.state());
            }
        } else if (caller==0xebb6a1) {
            if (!kind || closed || depth || id!=(kind==1 ? 4u : 0x165u)) objects.reject("close");
            if (kind==1) {
                if (required!=4 || field!=0x5af2) objects.reject("fields");
                add(field,stream.state());
            }
            closed = true;
        } else if (caller==0xebb6ae) {
            if (!closed || depth || id!=16) objects.reject("terminator");
            auto result = v3::oos_checksum_fast::write_token_fast(stream.writer, id, original_token);
            add(2,stream.state());
            ++slot;
            kind = field = candidate = required = 0;
            closed = false;
            return result;
        } else if (kind==1 && depth==1) {
            if (id==1 && candidate) {
                if (field) add(field,before);
                field = candidate;
                // Unconditional top-level fields in the 1.15.3 CPop writer.
                constexpr u32 keys[]{0x5afb,0x4eed,0x5d65,0x5af2};
                if (required<4 && field==keys[required]) ++required;
            }
            candidate = id>=0x1b && id<=0x6fff ? id : 0;
            if (candidate) before = stream.state();
        }
        return v3::oos_checksum_fast::write_token_fast(stream.writer, id, original_token);
    }
};
inline thread_local ObjectContext* object_context{};

// Keep TLS access and its register saves off the inactive token path. Pass the
// actual writer return address through, not this helper's call site.
[[gnu::noinline]] inline std::uintptr_t trace_token(const void* w, u32 id, unsigned mask, const void* caller) {
    if ((mask & object_mask) && object_context && w==object_context->stream.writer)
        return object_context->token(id,reinterpret_cast<std::uintptr_t>(caller) -
                                        reinterpret_cast<std::uintptr_t>(image));
    if ((mask & formation_bit) && context && w == context->writer && context->field)
        context->on_token(id);
    return v3::oos_checksum_fast::write_token_fast(w, id, original_token);
}

inline std::uintptr_t WINAPI on_token(const void* w, u32 id) {
    const auto mask = active.load(std::memory_order_relaxed);
    if (!mask) return v3::oos_checksum_fast::write_token_fast(w, id, original_token);
    return trace_token(w,id,mask,__builtin_return_address(0));
}

template<unsigned Section>
inline std::uintptr_t WINAPI on_write(const void* self, const void* w) {
    auto* c = context;
    if (!c || !w || (Section == 1 ? c->writer != nullptr : c->writer != w))
        return original_write[Section](self, w);
    if constexpr (Section == 1) {
        if (read<Bytes>(w, 0) != image + 0x4b30dd0) return original_write[Section](self, w);
        const void* sink = read<const void*>(w, 8);
        if (!sink || read<Bytes>(sink, 0) != image + 0x4b31610) return original_write[Section](self, w);
        c->writer = w;
        c->sink = sink;
    }
    u32 ordinal = 0;
    if constexpr (Section == 3) ordinal = ++batch.h.cached;
    if constexpr (Section == 4) ordinal = ++batch.h.database;
    Field f{(Section << 24) | ordinal, 0, 0, 0, read<int>(w, 0x10)};
    struct Scope {
        Context* c;
        Field* parent;
        ~Scope() { c->field = parent; }
    } scope{c, c->field};
    c->field = &f;
    auto result = original_write[Section](self, w);
    c->append(c->state());
    if constexpr (Section == 1) {
        capture_regions(self, f.token == 0x5df9);
        c->complete = true;
    }
    return result;
}

inline bool write_frame(const wchar_t* prefix, const void* data, DWORD size,
                        u32 role, u32 sequence, u32 block=UINT32_MAX) noexcept {
    wchar_t path[MAX_PATH];
    const auto* format = block==UINT32_MAX ? L"%ls\\%ls-%u-%04u.bin" : L"%ls\\%ls-%u-%04u-%04u.bin";
    int n = std::swprintf(path, MAX_PATH, format, directory, prefix, role, sequence, block);
    if (n <= 0 || n >= MAX_PATH) return false;
    auto f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote{};
    const bool ok = WriteFile(f, data, size, &wrote, nullptr) && wrote == size;
    return CloseHandle(f) && ok;
}

struct CheckCost {
    unsigned count{};
    std::uint64_t check{}, write{};
};
struct CheckTotals {
    std::uint64_t generation{};
    u32 role{};
    CheckCost pop{}, formation{};
};
inline CheckTotals costs;
inline std::atomic_flag costs_busy{};
inline std::atomic<unsigned> in_checks{}, overlaps{}, lost_checks{};

// The two categories can overlap, including via recursive native calls. Reject
// both timings in that case. Never lock across a native callback or file I/O.
struct CheckTimer {
    const void* logic;
    u32 category, role, hour;
    std::uint64_t generation = session_reset::generation();
    unsigned prior = overlaps.load();
    bool outer = in_checks.fetch_add(1) == 0;
    bool valid = true, complete{};
    CheckCost cost{};

    CheckTimer(const void* p, u32 id, u32 r) : logic(p), category(id), role(r), hour(read<u32>(p,8)) {
        if (!outer) ++overlaps;
    }

    static std::uint64_t stamp() noexcept {
        const auto error = GetLastError();
        LARGE_INTEGER now{};
        const bool ok = QueryPerformanceCounter(&now);
        SetLastError(error);
        return ok && now.QuadPart > 0 ? now.QuadPart : 0;
    }
    auto measure(std::uint64_t& ticks, auto fn) {
        const auto start = stamp();
        const auto result = fn();
        const auto end = stamp();
        if (!start || end < start) valid = false;
        else ticks += end - start;
        return result;
    }
    u32 call() {
        const auto result = measure(cost.check, [&]{ return original_check(logic,category); });
        complete = true;
        return result;
    }
    ~CheckTimer() noexcept {
        if (!outer || !complete || !valid || in_checks.load()!=1 || overlaps.load()!=prior ||
            generation!=session_reset::generation() ||
            role!=__atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) ||
            hour!=read<u32>(logic,8) || costs_busy.test_and_set(std::memory_order_acquire)) {
            ++lost_checks;
        } else {
            if (costs.generation!=generation || costs.role!=role) costs = {generation,role};
            auto& dst = category==6 ? costs.pop : costs.formation;
            ++dst.count;
            dst.check += cost.check;
            dst.write += cost.write;
            costs_busy.clear(std::memory_order_release);
        }
        --in_checks;
    }
};

// VPP1. The native checksum writer runs one job per 1024 physical Pop slots.
// Keep an explicit empty marker. Completion order is not the merge order.
struct PopHeader {
    u32 magic = 0x31505056, role{}, hour{}, sequence{};
    std::uint64_t generation{};
    u32 rows{}, endpoint{}, parallel{}, error{};
};
struct PopRow { u32 present, endpoint; };
inline constexpr u32 max_blocks = 4096;
struct Pops { PopHeader h; PopRow data[max_blocks]; };
static_assert(sizeof(PopHeader) == 40 && offsetof(Pops, data) == 40 && sizeof(PopRow) == 8);
using Block = bool (WINAPI*)(const void*, const void*, u32);
inline Block original_block{};
inline Pops pops;
inline std::atomic_flag pop_owner{};
inline std::atomic<Bytes> pop_db{};
inline std::atomic<unsigned> pop_serial{}, pop_saved{}, pop_skipped{}, pop_failed{};
inline std::atomic<bool> pop_invalid{};
inline std::atomic<std::uint64_t> pop_slots[max_blocks]{};

inline bool record_objects(const void* db, const void* w, u32 index, u32 lane) {
    auto& objects = object_frames[lane];
    auto& h = objects.h;
    const auto pages = read<Bytes>(db,8);
    const auto page = pages ? read<Bytes>(pages,index*sizeof(void*)) : nullptr;
    const auto sink = w && read<Bytes>(w,0)==image+0x4b30dd0 ? read<Bytes>(w,8) : nullptr;
    if (!page || !sink || read<Bytes>(sink,0)!=image+0x4b31610 || read<int>(w,0x10)) {
        objects.reject(!page ? "page" : (!sink || read<Bytes>(sink,0)!=image+0x4b31610) ? "writer" : "depth");
        return original_block(db,w,index);
    }
    ObjectContext c{{w,sink},page,objects};
    // One active bit per selected job. Returning on one worker must not
    // disable token capture on another worker that is still writing.
    struct Guard {
        ObjectContext* prior;
        unsigned bit;
        ~Guard() { object_context=prior; active.fetch_and(~bit,std::memory_order_relaxed); }
    } guard{object_context,object_bit<<lane};
    object_context = &c;
    active.fetch_or(guard.bit,std::memory_order_relaxed);
    const bool present = original_block(db,w,index);
    c.skip_empty();
    if (c.slot!=1024 || c.kind || c.closed || present!=(h.rows!=0)) objects.reject("slots");
    h.endpoint = present ? c.stream.state() : 0;
    if (h.rows && objects.data[h.rows-1].endpoint!=h.endpoint) objects.reject("tail");
    return present;
}

inline bool WINAPI on_block(const void* db, const void* w, u32 index) {
    const bool capture = db && pop_db.load(std::memory_order_acquire) == db;
    u32 lane = object_count;
    if (capture && object_hour && object_hour==pops.h.hour && index<pops.h.rows) {
        for (u32 k=0; k<object_count; ++k) {
            if (index==object_blocks[k] && !(object_claimed.fetch_or(1u<<k) & (1u<<k))) lane=k;
        }
    }
    const bool present = lane<object_count ? record_objects(db,w,index,lane) : original_block(db,w,index);
    if (!capture || pop_db.load(std::memory_order_acquire) != db) return present;
    const auto sink = w && read<Bytes>(w, 0) == image + 0x4b30dd0 ? read<Bytes>(w, 8) : nullptr;
    if (!sink || read<Bytes>(sink, 0) != image + 0x4b31610 || index >= pops.h.rows) {
        pop_invalid = true;
        return present;
    }
    // 0xebb985..0xebb9aa skips empty tasks, then merges task+0xb8/+0xbc.
    const u32 value = present ? (read<u32>(sink, 0x38) << 16) | read<u32>(sink, 0x3c) : 0;
    const auto slot = (std::uint64_t{1u + present} << 32) | value;
    if (pop_slots[index].exchange(slot, std::memory_order_release)) pop_invalid = true;
    return present;
}

inline u32 pop_check(CheckTimer& timer) {
    const auto logic = timer.logic;
    if (pop_owner.test_and_set(std::memory_order_acquire)) {
        pop_invalid = true;
        ++pop_skipped;
        return timer.call();
    }
    struct Guard {
        ~Guard() {
            pop_db.store(nullptr, std::memory_order_release);
            pop_owner.clear(std::memory_order_release);
        }
    } guard;
    if (!capture_frame(pop_serial.load(),timer.hour)) {
        ++pop_skipped;
        return timer.call();
    }
    pop_invalid = false;
    auto& h = pops.h;
    h = {};
    h.role = timer.role;
    h.hour = read<u32>(logic, 8);
    h.sequence = ++pop_serial;
    h.generation = session_reset::generation();
    const bool detail = object_hour && h.hour==object_hour;
    if (detail) {
        object_claimed = 0;
        for (u32 k=0; k<object_count; ++k)
            object_frames[k].h = {0x314f5056,h.role,h.hour,h.sequence,h.generation,
                                  0,object_blocks[k],0,0,14695981039346656037ULL};
    }
    // 0x1473d25 -> 0xe8f61c -> 0xeaf33b. Serial writes have no block endpoints.
    const auto state = read<Bytes>(logic, 0x120);
    const auto db = state ? state + 0x1590 : nullptr;
    if (db && read<Bytes>(db, 0) == image + 0x4711ff8) {
        h.parallel = db[0x50] != 0;
        const auto count = read<u32>(db, 0x14);
        if (h.parallel && count && count <= max_blocks) {
            h.rows = count;
            for (u32 i = 0; i < count; ++i) pop_slots[i].store(0, std::memory_order_relaxed);
            pop_db.store(db, std::memory_order_release);
        }
    }
    h.endpoint = timer.call();
    const DWORD error = GetLastError();
    pop_db.store(nullptr, std::memory_order_release);
    h.error = !h.rows || pop_invalid.load() || h.generation != session_reset::generation() ||
        h.role != __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) ||
        h.hour != read<u32>(logic, 8) || state != read<Bytes>(logic, 0x120) ||
        !db || h.rows != read<u32>(db, 0x14) || !db[0x50];
    for (u32 i = 0; !h.error && i < h.rows; ++i) {
        const auto slot = pop_slots[i].load(std::memory_order_acquire);
        if (!slot) h.error = 1;
        else pops.data[i] = {static_cast<u32>(slot >> 32) - 1u, static_cast<u32>(slot)};
    }
    if (h.error) h.rows = 0;
    const bool written = timer.measure(timer.cost.write, [&]{
        return write_frame(L"pops", &pops, sizeof(h) + sizeof(PopRow) * h.rows, h.role, h.sequence);
    });
    if (!written) ++pop_failed;
    else if (h.error) ++pop_skipped;
    else ++pop_saved;
    for (u32 k=0; detail && k<object_count; ++k) {
        auto& objects = object_frames[k];
        const auto& o = objects.h;
        if (!written || h.error) objects.reject("parent");
        else if (!(object_claimed.load() & (1u<<k)) || o.block>=h.rows || !o.rows) objects.reject("block");
        else if (o.endpoint!=pops.data[o.block].endpoint) objects.reject("endpoint");
        if (!o.error && !timer.measure(timer.cost.write, [&]{
                return write_frame(L"objects",&objects,sizeof(o)+sizeof(ObjectRow)*o.rows,o.role,o.sequence,
                                   object_count==1 ? UINT32_MAX : o.block);
            }))
            objects.reject("file");
        if (o.error) ++object_failed;
        else ++object_saved;
    }
    SetLastError(error);
    return h.endpoint;
}

inline bool save() noexcept {
    if (!write_frame(L"formation", &batch, sizeof(Header) + batch.h.rows * sizeof(Row), batch.h.role, batch.h.sequence)) return false;
    const auto rows = regions.h.overflow ? 0u : regions.h.rows;
    return write_frame(L"regions", &regions, sizeof(Header) + rows * sizeof(RegionKey), batch.h.role, batch.h.sequence);
}

inline u32 WINAPI on_check(const void* logic, u32 category) {
    if ((category != 54 && category != 6) || !logic || !enabled.load(std::memory_order_acquire))
        return original_check(logic, category);
    const auto role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    if (role != 1 && role != 2) return original_check(logic, category);
    CheckTimer timer(logic,category,role);
    if (category == 6) return pop_check(timer);
    if (context) {
        struct Pause { Context* old; ~Pause() { context = old; } } pause{context};
        context = nullptr;
        ++skipped;
        return timer.call();
    }
    if (owner.test_and_set(std::memory_order_acquire)) {
        ++skipped;
        return timer.call();
    }
    struct Guard {
        void stop() noexcept {
            context = nullptr;
            active.fetch_and(~formation_bit, std::memory_order_relaxed);
        }
        ~Guard() {
            if (context) stop();
            owner.clear(std::memory_order_release);
        }
    } guard;
    if (!capture_frame(serial.load(std::memory_order_relaxed),timer.hour)) {
        ++skipped;
        return timer.call();
    }
    Context c;
    batch.h = {};
    auto& h = batch.h;
    h.generation = session_reset::generation();
    h.role = role;
    h.hour = read<u32>(logic, 8);
    h.sequence = ++serial;
    context = &c;
    active.fetch_or(formation_bit, std::memory_order_relaxed);
    const auto result = timer.call();
    const DWORD error = GetLastError();
    guard.stop();
    if (!c.complete || session_reset::generation() != h.generation ||
        __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) != role)
        ++skipped;
    else if (timer.measure(timer.cost.write,save)) ++saved;
    else ++failed;
    SetLastError(error);
    return result;
}

// Accept only a pre-existing local drive directory beneath a literal .local component.
// No directory creation, UNC paths, traversal, reparse points or replacement of evidence.
inline bool valid_dir(wchar_t* path) noexcept {
    if (!path || !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path[1] != L':' || path[2] != L'\\' || !std::wcsstr(path, L"\\.local\\") ||
        std::wcspbrk(path + 2, L"/:*?\"<>|") || std::wcslen(path) > MAX_PATH - 32) return false;
    for (wchar_t* start = path + 3; ; ) {
        auto* end = std::wcschr(start, L'\\');
        if (end) *end = 0;
        const auto size = std::wcslen(start);
        const DWORD attr = GetFileAttributesW(path);
        const bool ok = size && start[size-1] != L'.' && start[size-1] != L' ' &&
            attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
            !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
        if (end) *end = L'\\';
        if (!ok || !end) return ok;
        start = end + 1;
    }
}

struct Signature {
    std::uintptr_t rva;
    const char (&bytes)[25];
};
inline constexpr Signature hooks[] = {
    {0x14877d0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55\x41\x56\x41\x57\x48\x8d\x6c\x24"},
    {0x151d2e0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x30\x48\x8b\xf2\x48\x8b\xf9\xe8\xa6\x55"},
    {0x151d3c0, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x55\x41\x56\x48\x83\xec\x50"},
    {0x152b220, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x50\x48\x8b\xda\x4c\x8d\x41"},
    {0x152a410, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x56\x41\x57\x48\x8d\x6c\x24"},
    {0x3e4b180, "\x89\x54\x24\x10\x57\x48\x83\xec\x30\x80\x79\x14\x00\x48\x8b\xf9\x0f\x84\xed\x00\x00\x00\x8d\x42"},
    {0xebb580, "\x48\x89\x5c\x24\x18\x57\x41\x56\x41\x57\x48\x83\xec\x20\x48\x8b\x41\x08\x48\x8b\xda\x4d\x63\xf8"},
};

inline void prepare(unsigned char* base, bool m2) noexcept {
    if (!base || !m2) return;
    const auto n = GetEnvironmentVariableW(L"V3PERF_FORMATION_TRACE", directory, MAX_PATH);
    if (!n) return;
    if (n >= MAX_PATH || !valid_dir(directory)) { ++failed; return; }
    for (const auto& h : hooks)
        if (std::memcmp(base + h.rva, h.bytes, 24)) { ++failed; return; }
    wchar_t spec[32]{};
    const auto len = GetEnvironmentVariableW(L"V3PERF_POP_OBJECT_TRACE",spec,32);
    if (len>=32 || (len && !object_target(spec))) {
        ++object_failed;
        object_reason = "spec";
    }
    if (object_hour && (std::memcmp(base+0xebb61f,"\xe8\x5c\xfb\xf8\x02",5) ||
        std::memcmp(base+0xebb68f,"\xe8\xec\xfa\xf8\x02",5) ||
        std::memcmp(base+0xebb69c,"\xe8\xdf\xfa\xf8\x02",5) ||
        std::memcmp(base+0xebb6a9,"\xe8\xd2\xfa\xf8\x02",5))) {
        ++object_failed;
        object_reason = "signature";
        object_hour = 0;
    }
    image = base;
    void* detours[] = {reinterpret_cast<void*>(on_check), reinterpret_cast<void*>(on_write<1>),
        reinterpret_cast<void*>(on_write<2>), reinterpret_cast<void*>(on_write<3>),
        reinterpret_cast<void*>(on_write<4>), reinterpret_cast<void*>(on_token),
        reinterpret_cast<void*>(on_block)};
    void* targets[] = {&original_check, &original_write[1], &original_write[2],
                       &original_write[3], &original_write[4], &original_token, &original_block};
    for (unsigned i = 0; i < 7; ++i) {
        if (MH_CreateHook(base + hooks[i].rva, detours[i], static_cast<void**>(targets[i])) != MH_OK) {
            while (i) MH_RemoveHook(base + hooks[--i].rva);
            ++failed;
            return;
        }
    }
    enabled.store(1, std::memory_order_release);
}

inline std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!buf || !cap || (!enabled.load() && !failed.load())) return 0;
    const int n = std::snprintf(buf, cap, "[diag_formation] enabled=%u seen=%u saved=%u skipped=%u failed=%u\n"
                                "[diag_pop_blocks] seen=%u saved=%u skipped=%u failed=%u\n",
                                enabled.load(), serial.load(), saved.load(), skipped.load(), failed.load(),
                                pop_serial.load(), pop_saved.load(), pop_skipped.load(), pop_failed.load());
    if (n<=0 || static_cast<std::size_t>(n)>=cap) return 0;
    std::size_t used = n;
    if (object_hour || object_failed) {
        const auto k = std::snprintf(buf+n,cap-n,"[diag_pop_objects] saved=%u failed=%u reason=%s\n",
                                     object_saved.load(),object_failed.load(),object_reason.load());
        if (k<=0 || static_cast<std::size_t>(k)>=cap-used) { buf[used]=0; return used; }
        used += k;
    }
    LARGE_INTEGER freq{};
    if (!enabled.load() || !QueryPerformanceFrequency(&freq) || freq.QuadPart<=0 ||
        costs_busy.test_and_set(std::memory_order_acquire)) return used;
    const auto sample = costs;
    costs_busy.clear(std::memory_order_release);
    const double ms = 1000.0 / freq.QuadPart;
    const auto k = std::snprintf(buf+used,cap-used,
        "[diag_check_time] role=%u gen=%llu n6=%u check6_ms=%.3f write6_ms=%.3f "
        "n54=%u check54_ms=%.3f write54_ms=%.3f overlap=%u lost=%u\n",
        sample.role,sample.generation,sample.pop.count,sample.pop.check*ms,sample.pop.write*ms,
        sample.formation.count,sample.formation.check*ms,sample.formation.write*ms,
        overlaps.load(),lost_checks.load());
    if (k<=0 || static_cast<std::size_t>(k)>=cap-used) { buf[used]=0; return used; }
    return used+k;
}
} // namespace v3::formation_trace
#endif
