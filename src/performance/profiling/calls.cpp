// Diagnostics for 1.15.3 only. Observe an existing lock at function entry.
// Do not detour the middle of the protected scope or change the acquisition.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include "../scheduling/features.hpp"
#include "../scheduling/mp_state.hpp"

void record_stage(int, int, long long, long long);

namespace {
using Byte = unsigned char;
using Visit = void (WINAPI*)(Byte*, void*);
using Check = void (WINAPI*)(const Byte*, void*, void*, void*, void*);
using Dispatch = void (WINAPI*)(const Byte*, void*, void*, void*, void*);
using Present = Byte (WINAPI*)(const Byte*);
using Groups = const Byte* (WINAPI*)(void*, void*);
Visit visit;
Check check;
Dispatch dispatch;
Present present;
Groups groups;
Byte* image;
bool omit_trivial;
enum Field {
    visits, held, readers, checks, trivial, changed, omitted, samples, elapsed,
    batches, rows, allocated, batch_time, flips, synced, present_time, walks, entries, fields
};
struct alignas(64) Counters {
    std::atomic<unsigned long long> data[fields]{};
    auto add(Field key, unsigned long long n = 1) {
        return data[key].fetch_add(n, std::memory_order_relaxed);
    }
} totals[64];
Counters& local() { return totals[(GetCurrentThreadId() >> 2) & 63]; }

template<class T> T load(const void* p) {
    T v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

void WINAPI on_visit(Byte* node, void* argument) {
    if (node && argument && __builtin_return_address(0) == image + 0x73470e) {
        auto state = __atomic_load_n(reinterpret_cast<unsigned*>(node + 0x74), __ATOMIC_RELAXED);
        auto& c = local();
        c.add(visits);
        if (state & 1) c.add(held);
        if (state > 1) c.add(readers);
    }
    visit(node, argument);
}

void WINAPI on_check(const Byte* action, void* actor, void* target, void* result, void* text) {
    if (__builtin_return_address(0) != image + 0x15ebc00 || text || !action || !actor ||
        !target || !result || load<unsigned long long>(result) != 0 || v3::mp_state::role_relaxed(image) != 0u)
        return check(action, actor, target, result, text);
    auto& c = local();
    const bool sample = !(c.add(checks) & 63);
    // The general-only case builds a one-element scratch map, tests the
    // zero-initialized entry and destroys it without invoking a predicate.
    const bool simple = load<unsigned long long>(action + 0x70) == 1;
    if (simple) c.add(trivial);
    LARGE_INTEGER a, b;
    if (sample) QueryPerformanceCounter(&a);
    if (simple && omit_trivial) c.add(omitted);
    else check(action, actor, target, result, text);
    if (sample) {
        QueryPerformanceCounter(&b);
        c.add(samples);
        c.add(elapsed, b.QuadPart - a.QuadPart);
    }
    if (simple && load<unsigned long long>(result)) c.add(changed);
}

void WINAPI on_batch(const Byte* input, void* output, void* a, void* b, void* source) {
    if (__builtin_return_address(0) != image + 0x15ec828 || !input)
        return dispatch(input, output, a, b, source);
    auto& c = local();
    c.add(batches);
    c.add(allocated, load<unsigned>(input + 8));
    c.add(rows, load<unsigned>(input + 12));
    LARGE_INTEGER start, end;
    QueryPerformanceCounter(&start);
    dispatch(input, output, a, b, source);
    QueryPerformanceCounter(&end);
    c.add(batch_time, end.QuadPart - start.QuadPart);
}

// Time the engine wrapper without changing the swap chain or calling DXGI.
Byte WINAPI on_present(const Byte* chain) {
    if (__builtin_return_address(0) != image + 0x3c80a69 || !chain) return present(chain);
    auto& c = local();
    const bool sync = chain[0x3d] != 0;
    LARGE_INTEGER start, end;
    QueryPerformanceCounter(&start);
    auto result = present(chain);
    QueryPerformanceCounter(&end);
    record_stage(11, sync, start.QuadPart, end.QuadPart);
    c.add(flips);
    if (sync) c.add(synced);
    c.add(present_time, end.QuadPart - start.QuadPart);
    return result;
}

// Count the original nested traversal without dereferencing a population row.
const Byte* WINAPI on_groups(void* index, void* state) {
    const auto outer = groups(index, state);
    if (__builtin_return_address(0) != image + 0xe810f8 || !outer) return outer;
    const auto data = load<const Byte*>(outer);
    const int n = load<int>(outer + 12);
    if (!data || n <= 0 || n > 1024 || n > load<int>(outer + 8)) return outer;
    int total = 0;
    for (int i = 0; i < n; ++i) {
        const auto row = data + i * 24;
        const int length = load<int>(row + 12);
        if (length < 0 || length > 65536 - total || length > load<int>(row + 8)) return outer;
        total += length;
    }
    auto& c = local();
    c.add(walks);
    c.add(entries, total);
    return outer;
}
} // namespace

bool prepare_calls(Byte* base, unsigned mode) {
    if (!(mode & v3::feature::observe_calls)) return true;
    image = base;
    omit_trivial = mode & v3::feature::trivial_action;
    auto matches = [base]<size_t N>(size_t rva, const char (&pattern)[N]) {
        return std::memcmp(base + rva, pattern, N - 1) == 0;
    };
    return matches(0x7978b0, "\x48\x85\xd2\x0f\x84\x77\x03\x00\x00\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41") &&
           matches(0x797995, "\xf0\x41\x0f\xba\x2c\x24\x00\x73\x0d\x66\x90\xf3\x90\xf0\x41\x0f\xba\x2c\x24\x00\x72\xf5") &&
           matches(0x17b3e40, "\x48\x89\x5c\x24\x10\x4c\x89\x4c\x24\x20\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56") &&
           matches(0x15ebbe9, "\x48\x89\x44\x24\x20\x4c\x8d\x4d\xb8\x4c\x8b\xc7\x49\x8b\xd4\x49\x8b\xcf\xe8\x40\x82\x1c\x00") &&
           matches(0x17b3ef0, "\x8b\xdf\x41\xf6\x46\x70\x01\x75\x57") &&
           matches(0x17b40a0, "\x83\x3f\x00\x0f\x86\xa3\x05\x00\x00") &&
           matches(0x16a6480, "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac\x24\x30\xff\xff\xff") &&
           matches(0x15ec823, "\xe8\x58\x9c\x0b\x00\x45\x33\xe4") &&
           load<const Byte*>(base + 0x4b12d68) == base + 0x3ca0d90 &&
           matches(0x3ca0d90, "\x48\x89\x5c\x24\x10\x55\x48\x8d\x6c\x24\xf0\x48\x81\xec\x10\x01\x00\x00\xc5\xf8\x29\xb4\x24\x00") &&
           matches(0x3c80a66, "\xff\x50\x48\x0f\xb6\xe8\x48\x8b") &&
           matches(0xe91370, "\x48\x83\xec\x28\x4c\x8b\xc9\x8b\x42\x08\x8b\xd0\x81\xe2\xff\xff\xff\x00\x3b\x91\xb4\x00\x00\x00") &&
           matches(0xe810f3, "\xe8\x78\x02\x01\x00\x48\x8b\x30\x48\x63\x40\x0c") &&
           MH_CreateHook(base + 0xe91370, reinterpret_cast<void*>(on_groups),
                         reinterpret_cast<void**>(&groups)) == MH_OK &&
           MH_CreateHook(base + 0x3ca0d90, reinterpret_cast<void*>(on_present),
                         reinterpret_cast<void**>(&present)) == MH_OK &&
           MH_CreateHook(base + 0x7978b0, reinterpret_cast<void*>(on_visit),
                         reinterpret_cast<void**>(&visit)) == MH_OK &&
           MH_CreateHook(base + 0x17b3e40, reinterpret_cast<void*>(on_check),
                         reinterpret_cast<void**>(&check)) == MH_OK &&
           MH_CreateHook(base + 0x16a6480, reinterpret_cast<void*>(on_batch),
                         reinterpret_cast<void**>(&dispatch)) == MH_OK;
}

void flush_calls(const wchar_t* path) {
    if (!image) return;
    if (auto f = _wfopen(path, L"a")) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        std::fprintf(f, "%lld", now.QuadPart);
        for (int k = 0; k < fields; ++k) {
            unsigned long long n = 0;
            for (auto& c : totals) n += c.data[k].load(std::memory_order_relaxed);
            std::fprintf(f, ",%llu", n);
        }
        std::fputc('\n', f);
        std::fclose(f);
    }
}
