#pragma once
#ifdef V3_PROFILE
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include "../scheduling/session_reset.hpp"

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
inline std::atomic<bool> active{};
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

inline std::uintptr_t WINAPI on_token(const void* w, u32 id) {
    if (active.load(std::memory_order_relaxed) && context && w == context->writer && context->field)
        context->on_token(id);
    return original_token(w, id);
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

inline bool write_frame(const wchar_t* prefix, const void* data, DWORD size) noexcept {
    wchar_t path[MAX_PATH];
    const auto& h = batch.h;
    int n = std::swprintf(path, MAX_PATH, L"%ls\\%ls-%u-%04u.bin", directory, prefix, h.role, h.sequence);
    if (n <= 0 || n >= MAX_PATH) return false;
    auto f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote{};
    const bool ok = WriteFile(f, data, size, &wrote, nullptr) && wrote == size;
    return CloseHandle(f) && ok;
}

inline bool save() noexcept {
    if (!write_frame(L"formation", &batch, sizeof(Header) + batch.h.rows * sizeof(Row))) return false;
    const auto rows = regions.h.overflow ? 0u : regions.h.rows;
    return write_frame(L"regions", &regions, sizeof(Header) + rows * sizeof(RegionKey));
}

inline u32 WINAPI on_check(const void* logic, u32 category) {
    if (category != 54 || !logic || !enabled.load(std::memory_order_acquire))
        return original_check(logic, category);
    const auto role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    if (role != 1 && role != 2) return original_check(logic, category);
    if (context) {
        struct Pause { Context* old; ~Pause() { context = old; } } pause{context};
        context = nullptr;
        ++skipped;
        return original_check(logic, category);
    }
    if (serial.load(std::memory_order_relaxed) >= 128 || owner.test_and_set(std::memory_order_acquire)) {
        ++skipped;
        return original_check(logic, category);
    }
    struct Guard {
        ~Guard() {
            context = nullptr;
            active.store(false, std::memory_order_relaxed);
            owner.clear(std::memory_order_release);
        }
    } guard;
    Context c;
    batch.h = {};
    auto& h = batch.h;
    h.generation = session_reset::generation();
    h.role = role;
    h.hour = read<u32>(logic, 8);
    h.sequence = ++serial;
    context = &c;
    active.store(true, std::memory_order_relaxed);
    const auto result = original_check(logic, category);
    const DWORD error = GetLastError();
    active.store(false, std::memory_order_relaxed);
    if (!c.complete || session_reset::generation() != h.generation ||
        __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) != role)
        ++skipped;
    else if (save()) ++saved;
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
};

inline void prepare(unsigned char* base, bool m2) noexcept {
    if (!base || !m2) return;
    const auto n = GetEnvironmentVariableW(L"V3PERF_FORMATION_TRACE", directory, MAX_PATH);
    if (!n) return;
    if (n >= MAX_PATH || !valid_dir(directory)) { ++failed; return; }
    for (const auto& h : hooks)
        if (std::memcmp(base + h.rva, h.bytes, 24)) { ++failed; return; }
    image = base;
    void* detours[] = {reinterpret_cast<void*>(on_check), reinterpret_cast<void*>(on_write<1>),
        reinterpret_cast<void*>(on_write<2>), reinterpret_cast<void*>(on_write<3>),
        reinterpret_cast<void*>(on_write<4>), reinterpret_cast<void*>(on_token)};
    void* targets[] = {&original_check, &original_write[1], &original_write[2],
                       &original_write[3], &original_write[4], &original_token};
    for (unsigned i = 0; i < 6; ++i) {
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
    const int n = std::snprintf(buf, cap, "[diag_formation] enabled=%u seen=%u saved=%u skipped=%u failed=%u\n",
                                enabled.load(), serial.load(), saved.load(), skipped.load(), failed.load());
    return n > 0 && static_cast<std::size_t>(n) < cap ? static_cast<std::size_t>(n) : 0;
}
} // namespace v3::formation_trace
#endif
