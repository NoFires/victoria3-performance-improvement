#include "api.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <bit>
#include <cstdio>
#include <type_traits>
#include <vector>
#include <windows.h>
#include <tlhelp32.h>

static_assert(std::is_trivial_v<V3Pop> && std::is_standard_layout_v<V3Pop>);
static_assert(std::is_trivial_v<V3Totals> && std::is_standard_layout_v<V3Totals>);
static_assert(sizeof(V3Pop) == 16 && sizeof(V3Totals) == 32 && offsetof(V3Totals, workforce) == 8);

static size_t thread_count() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    assert(snapshot != INVALID_HANDLE_VALUE);
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    size_t count = 0;
    if (Thread32First(snapshot, &entry)) {
        do {
            count += entry.th32OwnerProcessID == GetCurrentProcessId();
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    assert(count > 0);
    return count;
}

int main() {
    const auto initial = thread_count();
    assert(!v3_population_create(65));
    v3_population_destroy(nullptr);
    const V3Totals* view = nullptr;
    size_t length = 1;
    assert(!v3_population_update(nullptr, nullptr, 0, &view, &length));
    assert(!view && !length);

    auto* automatic = v3_population_create(0);
    assert(automatic && thread_count() == initial);
    std::vector<V3Pop> input(65536, {7, 1, 2, 0});
    auto verify = [&](size_t n, size_t threads) {
        assert(v3_population_update(automatic, input.data(), n, &view, &length));
        assert(length == 1 && (view[0] == V3Totals{7, n, n * 3, 0}));
        assert(thread_count() == initial + threads - 1);
    };
    verify(1, 1);
    DWORD_PTR mask, system;
    HANDLE process = GetCurrentProcess();
    assert(GetProcessAffinityMask(process, &mask, &system));
    if (mask) {
        const auto available = std::popcount(mask);
        const auto expected = std::min(8, available);
        verify(3 * 4096, 1);
        verify(3 * 4096 + 1, std::min(2, available));
        verify(7 * 4096, std::min(3, available));
        verify(7 * 4096 + 1, std::min(4, available));
        verify(32768, std::min(4, available));
        verify(input.size(), expected);
        assert(SetProcessAffinityMask(process, mask & -mask));
        verify(input.size(), 1);
        assert(SetProcessAffinityMask(process, mask));
        verify(input.size(), expected);
    }
    verify(1, 1);
    v3_population_destroy(automatic);

    for (uint32_t threads : {1u, 2u, 4u}) {
        auto* batch = v3_population_create(threads);
        assert(batch && thread_count() == initial);
        std::vector<V3Pop> rows(32768, {0, 2, 3, 1});
        assert(!v3_population_update(batch, nullptr, 1, &view, &length));
        assert(!v3_population_update(batch, rows.data(), SIZE_MAX, &view, &length));
        assert(!v3_population_update(batch, rows.data(), 1, nullptr, &length));
        assert(!v3_population_update(batch, rows.data(), 1, &view, nullptr));
        assert(v3_population_update(batch, nullptr, 0, &view, &length));
        assert(!view && !length && thread_count() == initial);

        const uint64_t max = UINT32_MAX;
        rows.push_back({UINT32_MAX, UINT32_MAX, UINT32_MAX, 1});
        for (unsigned i = 0; i < 2; ++i) {
            assert(v3_population_update(batch, rows.data(), rows.size(), &view, &length));
            assert(view && length == 2);
            assert((view[0] == V3Totals{0, 65536, 163840, 32768}));
            assert((view[1] == V3Totals{UINT32_MAX, max, 2 * max, 1}));
        }
        assert(thread_count() == initial + threads - 1);
        // Updates borrow their input. Releasing it cannot invalidate the view
        // or the next sparse delta against the owned snapshot.
        {
            auto moved = rows;
            moved[4095].workforce = 0;
            moved[4096].literate = UINT32_MAX;
            assert(v3_population_update(batch, moved.data(), moved.size(), &view, &length));
        }
        assert(length == 2 && (view[0] == V3Totals{0, 65534, 163838, 32767 + max}));
        assert(v3_population_update(batch, rows.data(), rows.size(), &view, &length));
        assert(length == 2 && (view[0] == V3Totals{0, 65536, 163840, 32768}));
        rows.back().state = 0;
        assert(v3_population_update(batch, rows.data(), rows.size(), &view, &length));
        assert(length == 1 && (view[0] == V3Totals{0, 65536 + max, 163840 + 2 * max, 32769}));
        assert(v3_population_update(batch, nullptr, 0, &view, &length));
        assert(!view && !length && thread_count() == initial);
        assert(v3_population_update(batch, rows.data(), 1, &view, &length));
        assert(length == 1 && (view[0] == V3Totals{0, 2, 5, 1}));
        assert(!v3_population_update(batch, nullptr, 1, &view, &length));
        assert(!view && !length);
        v3_population_destroy(batch);
        assert(thread_count() == initial);
    }
    std::puts("PASS population DLL: auto sizing, affinity, arguments, lazy workers, totals, migration, reset, destroy");
}
