// Diagnostic build only. Measure voluntary sub-tick render lock releases, never
// the mandatory scopes around task preparation or command application.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include "../scheduling/features.hpp"

namespace {
using Begin = unsigned char* (WINAPI*)(unsigned char*, unsigned char, unsigned char, const void*);
using End = void (WINAPI*)(unsigned char*);
Begin begin;
End end;
uintptr_t image;
long long budget;
bool skip_allocation;
thread_local unsigned char* scope;
thread_local long long start, last;
std::atomic<unsigned long long> probes{}, entered{}, deferred{}, ticks{}, long_wait{};
std::atomic<unsigned long long> labels{}, avoided{};

struct Label {
    const char* text;
    int length;
    unsigned char flag;
};

bool voluntary(uintptr_t site) {
    return site == 0x147be4a || site == 0x148027d || site == 0x14871aa ||
           site == 0x14ea423 || site == 0x165c77d;
}

unsigned char* WINAPI measure_begin(unsigned char* p, unsigned char enabled,
                                    unsigned char limited, const void* label) {
    const auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - image;
    const bool growth = site == 0xe6c7d2;
    if (limited != 1 || (!growth && !voluntary(site)))
        return begin(p, enabled, limited, label);
    // The targeted temporaries go straight to their destructor. Its only
    // access to the private string is destruction, including inactive scopes.
    Label empty{};
    if (label && (site == 0x147be4a || site == 0x165c77d || growth)) {
        std::memcpy(&empty, label, offsetof(Label, flag) + 1);
        if (empty.length == 19 && !empty.flag &&
            reinterpret_cast<uintptr_t>(empty.text) == image + 0x4788c30) {
            labels.fetch_add(1, std::memory_order_relaxed);
            if (skip_allocation) {
                empty.length = 0;
                label = &empty;
                avoided.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    if ((growth && budget) || enabled != 1 || scope) return begin(p, enabled, limited, label);
    probes.fetch_add(1, std::memory_order_relaxed);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    // Both ctor and dtor always run. The optional test uses the same inactive
    // constructor path as the native MinLockTime threshold, up to 4 ms.
    if (budget && last && now.QuadPart >= last && now.QuadPart - last < budget) {
        deferred.fetch_add(1, std::memory_order_relaxed);
        return begin(p, 0, limited, label);
    }
    auto result = begin(p, enabled, limited, label);
    if (*p == 1) {
        scope = p;
        start = now.QuadPart;
    }
    return result;
}

void WINAPI measure_end(unsigned char* p) {
    if (scope != p) return end(p);
    scope = nullptr;
    const auto before = start;
    end(p);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    last = now.QuadPart;
    entered.fetch_add(1, std::memory_order_relaxed);
    ticks.fetch_add(last - before, std::memory_order_relaxed);
    if (budget && last - before >= budget) long_wait.fetch_add(1, std::memory_order_relaxed);
}
} // namespace

bool prepare_handoffs(unsigned char* base, unsigned mode) {
    const unsigned char ctor[] = {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,
        0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x41,0x0f,0xb6,0xd8};
    const unsigned char dtor[] = {0x48,0x83,0xec,0x28,0x80,0x39,0,0x48,0x89,0x5c,0x24,
        0x38,0x48,0x8b,0xd9,0x0f,0x84,0xdb,0x00,0x00,0x00,0x48,0x8b,0x41};
    const unsigned char gate[] = {0x84,0xdb,0x74,0x10,0x48,0x63,0x05,0x1a,0x80,0xfc,
        0x03,0x48,0x3b,0xc8,0x0f,0x8c,0x8c,0,0,0};
    LARGE_INTEGER hz;
    if (!QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0 ||
        std::memcmp(base + 0x147bb50, ctor, sizeof(ctor)) ||
        std::memcmp(base + 0x147bcd0, dtor, sizeof(dtor)) ||
        std::memcmp(base + 0x147bc0b, gate, sizeof(gate)) ||
        std::memcmp(base + 0xe6c7cd, "\xe8\x7e\xf3\x60\0\x48\x8d\x4d\xa7\xe8\xf5\xf4\x60\0", 14)) return false;
    image = reinterpret_cast<uintptr_t>(base);
    budget = (mode & v3::feature::render_budget) ? hz.QuadPart / 250 : 0;
    skip_allocation = mode & v3::feature::short_label;
    return MH_CreateHook(base + 0x147bcd0, reinterpret_cast<void*>(measure_end),
                         reinterpret_cast<void**>(&end)) == MH_OK &&
           MH_CreateHook(base + 0x147bb50, reinterpret_cast<void*>(measure_begin),
                         reinterpret_cast<void**>(&begin)) == MH_OK;
}

void flush_handoffs(const wchar_t* path) {
    if (auto f = _wfopen(path, L"a")) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        std::fprintf(f, "%lld,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n", now.QuadPart, probes.load(),
                     entered.load(), deferred.load(), ticks.load(), long_wait.load(),
                     labels.load(), avoided.load());
        std::fclose(f);
    }
}
