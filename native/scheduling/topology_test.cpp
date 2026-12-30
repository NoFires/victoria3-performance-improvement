#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "topology.hpp"

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void append_cpu_set(std::vector<BYTE>& buf, ULONG id, WORD group, BYTE lp, BYTE core_index,
                    BYTE efficiency, bool parked = false, bool allocated = false,
                    bool allocated_to_target = false) {
    SYSTEM_CPU_SET_INFORMATION info{};
    info.Size = sizeof(info);
    info.Type = CpuSetInformation;
    info.CpuSet.Id = id;
    info.CpuSet.Group = group;
    info.CpuSet.LogicalProcessorIndex = lp;
    info.CpuSet.CoreIndex = core_index;
    info.CpuSet.EfficiencyClass = efficiency;
    info.CpuSet.Parked = parked ? 1 : 0;
    info.CpuSet.Allocated = allocated ? 1 : 0;
    info.CpuSet.AllocatedToTargetProcess = allocated_to_target ? 1 : 0;
    const auto old = buf.size();
    buf.resize(old + sizeof(info));
    std::memcpy(buf.data() + old, &info, sizeof(info));
}

std::vector<BYTE> make_hybrid_12700h_buffer() {
    std::vector<BYTE> buf;
    // Deliberately emit E-cores first (eff=0, LP 12..19) and P-cores second (eff=1, LP 0..11, SMT).
    for (BYTE e = 0; e < 8; ++e) {
        const BYTE lp = static_cast<BYTE>(12 + e);
        append_cpu_set(buf, 256u + lp, 0, lp, lp, 0, /*parked=*/e >= 2);
    }
    for (BYTE p = 0; p < 6; ++p) {
        const BYTE lp0 = static_cast<BYTE>(p * 2);
        const BYTE lp1 = static_cast<BYTE>(p * 2 + 1);
        append_cpu_set(buf, 256u + lp0, 0, lp0, lp0, 1, /*parked=*/p >= 2);
        append_cpu_set(buf, 256u + lp1, 0, lp1, lp0, 1, /*parked=*/p >= 2);
    }
    return buf;
}

void test_hybrid_efficiency_sorting_and_overflow() {
    const auto buf = make_hybrid_12700h_buffer();
    std::vector<v3::Core> cores;
    check(v3::build_cores_from_cpu_sets(cores, buf.data(), static_cast<ULONG>(buf.size()), {}, {}),
          "build hybrid 12700H cores");
    check(cores.size() == 14, "expected 6P+8E = 14 physical cores");
    for (std::size_t i = 0; i < 6; ++i) {
        check(cores[i].efficiency == 1 && cores[i].index == static_cast<BYTE>(i * 2) &&
                  std::popcount(cores[i].siblings) == 2,
              "P-cores must appear first in ascending core-index order");
    }
    for (std::size_t i = 0; i < 8; ++i) {
        check(cores[6 + i].efficiency == 0 && cores[6 + i].index == static_cast<BYTE>(12 + i) &&
                  std::popcount(cores[6 + i].siblings) == 1,
              "E-cores must follow P-cores in ascending core-index order");
    }

    // 14 busy threads where thread 0 previously sat on E-core LP 12 must place
    // threads 0..5 exclusively on P-cores (promoting thread 0) and overflow 6..13 to E-cores.
    const GROUP_AFFINITY all{(KAFFINITY{1} << 20) - 1, 0, {}};
    for (unsigned t = 0; t < 14; ++t) {
        PROCESSOR_NUMBER target{0, t == 0 ? BYTE{12} : BYTE{0}, 0};
        auto* chosen = v3::choose_core(cores, all, target);
        check(chosen != nullptr, "expected free core for busy thread");
        if (t < 6) {
            check(chosen->efficiency == 1 && target.Number < 12,
                  "top 6 busiest threads must land on P-cores");
        } else {
            check(chosen->efficiency == 0 && target.Number >= 12 && target.Number < 20,
                  "threads 6..13 must overflow onto E-cores");
        }
        chosen->taken = true;
    }
    PROCESSOR_NUMBER extra{0, 0, 0};
    check(v3::choose_core(cores, all, extra) == nullptr, "15th thread must not receive a core");

    // Equal-efficiency tie keeps previous P-core placement to avoid cache bounce.
    for (auto& c : cores) c.taken = false;
    PROCESSOR_NUMBER sticky{0, 5, 0}; // SMT sibling on P-core index 4
    auto* kept = v3::choose_core(cores, all, sticky);
    check(kept && kept->efficiency == 1 && kept->index == 4 && sticky.Number == 5,
          "equal-efficiency tie must preserve previous P-core sibling");

    // Three efficiency classes across two groups sort strictly by (eff desc, group asc, index asc).
    std::vector<v3::Core> tiered{
        {1, 2, 0, KAFFINITY{1} << 2},
        {0, 9, 1, KAFFINITY{1} << 9},
        {1, 0, 2, KAFFINITY{1} << 0},
        {0, 3, 2, KAFFINITY{1} << 3},
        {0, 1, 0, KAFFINITY{1} << 1},
        {0, 2, 1, KAFFINITY{1} << 2},
    };
    v3::sort_cores_by_efficiency(tiered);
    check(tiered[0].efficiency == 2 && tiered[0].group == 0 && tiered[0].index == 3 &&
              tiered[1].efficiency == 2 && tiered[1].group == 1 && tiered[1].index == 0 &&
              tiered[2].efficiency == 1 && tiered[2].group == 0 && tiered[2].index == 2 &&
              tiered[3].efficiency == 1 && tiered[3].group == 0 && tiered[3].index == 9 &&
              tiered[4].efficiency == 0 && tiered[4].group == 0 && tiered[4].index == 1 &&
              tiered[5].efficiency == 0 && tiered[5].group == 1 && tiered[5].index == 2,
          "3-tier efficiency sort order mismatch");
}

void test_restricted_affinity_and_cpu_sets() {
    const auto buf = make_hybrid_12700h_buffer();
    v3::CpuSets sets;

    // 1. Process affinity restricts hybrid CPU to 2 P-core LPs (one SMT sibling each) + 2 E-cores.
    check(v3::build_cores_from_cpu_sets(sets.cores, buf.data(), static_cast<ULONG>(buf.size()), {}, {}),
          "build cores before affinity restriction");
    const KAFFINITY mask = (KAFFINITY{1} << 1) | (KAFFINITY{1} << 3) |
                           (KAFFINITY{1} << 13) | (KAFFINITY{1} << 18);
    v3::restrict_cores_to_group_mask(sets.cores, 0, mask);
    check(sets.cores.size() == 4, "expected 4 cores under restricted affinity");
    check(sets.cores[0].efficiency == 1 && sets.cores[0].siblings == (KAFFINITY{1} << 1) &&
              sets.cores[1].efficiency == 1 && sets.cores[1].siblings == (KAFFINITY{1} << 3) &&
              sets.cores[2].efficiency == 0 && sets.cores[2].siblings == (KAFFINITY{1} << 13) &&
              sets.cores[3].efficiency == 0 && sets.cores[3].siblings == (KAFFINITY{1} << 18),
          "restricted affinity must trim disallowed SMT siblings and keep P-cores first");

    // Passing a wide allowed mask must still never pick a disallowed core or sibling.
    const GROUP_AFFINITY wide{(KAFFINITY{1} << 20) - 1, 0, {}};
    for (BYTE expected_lp : {BYTE{1}, BYTE{3}, BYTE{13}, BYTE{18}}) {
        PROCESSOR_NUMBER target{0, 0, 0}; // disallowed LP 0
        auto* c = v3::choose_core(sets.cores, wide, target);
        check(c != nullptr && target.Number == expected_lp && (mask & (KAFFINITY{1} << target.Number)),
              "choose_core must stay strictly inside restricted affinity siblings");
        c->taken = true;
    }
    PROCESSOR_NUMBER none{0, 0, 0};
    check(v3::choose_core(sets.cores, wide, none) == nullptr, "no extra core beyond restricted affinity");

    // 2. Single SMT sibling affinity yields 1 core and never picks sibling 0.
    check(v3::build_cores_from_cpu_sets(sets.cores, buf.data(), static_cast<ULONG>(buf.size()), {}, {}),
          "rebuild for single SMT sibling");
    v3::restrict_cores_to_group_mask(sets.cores, 0, KAFFINITY{1} << 1);
    check(sets.cores.size() == 1 && sets.cores[0].siblings == (KAFFINITY{1} << 1),
          "single SMT sibling restriction failed");
    PROCESSOR_NUMBER sib{0, 0, 0};
    check(v3::choose_core(sets.cores, wide, sib) && sib.Number == 1,
          "must select allowed SMT sibling 1, never masked-out sibling 0");
    check(sets.budget(wide) == 1, "single SMT sibling budget must be 1");

    // 3. E-core-only mask stays strictly inside E-cores.
    check(v3::build_cores_from_cpu_sets(sets.cores, buf.data(), static_cast<ULONG>(buf.size()), {}, {}),
          "rebuild for E-core only mask");
    const KAFFINITY e_only = (KAFFINITY{1} << 12) | (KAFFINITY{1} << 15);
    v3::restrict_cores_to_group_mask(sets.cores, 0, e_only);
    check(sets.cores.size() == 2 && sets.cores[0].efficiency == 0 && sets.cores[1].efficiency == 0,
          "E-core only mask must exclude all P-cores");

    // 4. Intersection of process default CPU sets, thread selected CPU sets, and affinity mask.
    const std::vector<ULONG> proc_ids{256u + 4, 256u + 12, 256u + 14};
    check(v3::build_cores_from_cpu_sets(sets.cores, buf.data(), static_cast<ULONG>(buf.size()),
                                        proc_ids, {}),
          "build cores with process default CPU sets");
    check(sets.cores.size() == 3 && sets.cores[0].index == 4 &&
              sets.cores[1].index == 12 && sets.cores[2].index == 14,
          "process default CPU sets filter failed");
    v3::restrict_cores_to_group_mask(sets.cores, 0, (KAFFINITY{1} << 4) | (KAFFINITY{1} << 14));
    check(sets.cores.size() == 2 && sets.cores[0].index == 4 && sets.cores[1].index == 14,
          "intersection of process default CPU sets and affinity mask failed");

    // Thread selected CPU sets narrow further.
    const std::vector<ULONG> thr_ids{256u + 12, 256u + 14};
    check(v3::build_cores_from_cpu_sets(sets.cores, buf.data(), static_cast<ULONG>(buf.size()),
                                        proc_ids, thr_ids),
          "build cores with process + thread CPU sets");
    check(sets.cores.size() == 2 && sets.cores[0].index == 12 && sets.cores[1].index == 14,
          "thread CPU sets intersection failed");

    // Disjoint affinity mask or wrong group or zero mask clears all cores cleanly.
    v3::restrict_cores_to_group_mask(sets.cores, 0, KAFFINITY{1} << 0);
    check(sets.cores.empty() && sets.budget(wide) == 1, "disjoint mask must yield empty cores");
    check(v3::build_cores_from_cpu_sets(sets.cores, buf.data(), static_cast<ULONG>(buf.size()), {}, {}),
          "rebuild for wrong group test");
    v3::restrict_cores_to_group_mask(sets.cores, 1, ~KAFFINITY{0});
    check(sets.cores.empty(), "wrong group must clear group 0 cores");
    check(v3::build_cores_from_cpu_sets(sets.cores, buf.data(), static_cast<ULONG>(buf.size()), {}, {}),
          "rebuild for zero mask test");
    v3::restrict_cores_to_group_mask(sets.cores, 0, 0);
    check(sets.cores.empty(), "zero mask must clear cores");

    // 5. Foreign-allocated CPUs are excluded while parked CPUs remain included.
    std::vector<BYTE> flags_buf;
    append_cpu_set(flags_buf, 1, 0, 0, 0, 1, /*parked=*/false, /*allocated=*/true, /*target=*/false);
    append_cpu_set(flags_buf, 2, 0, 1, 1, 1, /*parked=*/true, /*allocated=*/false, /*target=*/false);
    append_cpu_set(flags_buf, 3, 0, 2, 2, 0, /*parked=*/false, /*allocated=*/true, /*target=*/true);
    check(v3::build_cores_from_cpu_sets(sets.cores, flags_buf.data(),
                                        static_cast<ULONG>(flags_buf.size()), {}, {}),
          "build cores with parked and allocated flags");
    check(sets.cores.size() == 2 && sets.cores[0].index == 1 && sets.cores[1].index == 2,
          "must exclude foreign-allocated CPU and keep parked + self-allocated CPUs");

    // 6. Malformed or non-CpuSet records are handled safely.
    std::vector<BYTE> bad;
    check(!v3::build_cores_from_cpu_sets(sets.cores, nullptr, 0, {}, {}), "null buffer must fail");
    bad.resize(4, 0);
    check(!v3::build_cores_from_cpu_sets(sets.cores, bad.data(), 4, {}, {}), "short buffer must fail");
    bad.assign(12, 0);
    const ULONG bad_size = 4;
    std::memcpy(bad.data(), &bad_size, sizeof(bad_size));
    check(!v3::build_cores_from_cpu_sets(sets.cores, bad.data(), 12, {}, {}), "tiny record size must fail");
    const ULONG over_size = 20;
    std::memcpy(bad.data(), &over_size, sizeof(over_size));
    check(!v3::build_cores_from_cpu_sets(sets.cores, bad.data(), 12, {}, {}), "oversized record must fail");
    // Skip an unknown record type (Size=8, Type=99) before a valid CpuSetInformation record.
    std::vector<BYTE> mixed(8, 0);
    const ULONG unk_size = 8;
    const ULONG unk_type = 99;
    std::memcpy(mixed.data(), &unk_size, sizeof(unk_size));
    std::memcpy(mixed.data() + 4, &unk_type, sizeof(unk_type));
    append_cpu_set(mixed, 10, 0, 3, 3, 1);
    check(v3::build_cores_from_cpu_sets(sets.cores, mixed.data(),
                                        static_cast<ULONG>(mixed.size()), {}, {}) &&
              sets.cores.size() == 1 && sets.cores[0].index == 3,
          "must skip unknown record types cleanly");
}

void test_homogeneous_single_and_empty() {
    // Homogeneous 8-core CPU (all eff=0) stays deterministic in (group, index) order.
    std::vector<BYTE> homo;
    for (int i = 7; i >= 0; --i) {
        append_cpu_set(homo, 100u + static_cast<ULONG>(i), 0, static_cast<BYTE>(i),
                       static_cast<BYTE>(i), 0);
    }
    v3::CpuSets sets;
    check(v3::build_cores_from_cpu_sets(sets.cores, homo.data(), static_cast<ULONG>(homo.size()), {}, {}),
          "build homogeneous cores");
    check(sets.cores.size() == 8, "expected 8 homogeneous cores");
    const GROUP_AFFINITY all{0xFF, 0, {}};
    for (BYTE i = 0; i < 8; ++i) {
        check(sets.cores[i].index == i, "homogeneous cores must be ordered ascending");
        PROCESSOR_NUMBER t{0, 0, 0};
        auto* c = v3::choose_core(sets.cores, all, t);
        check(c && c->index == i && t.Number == i, "homogeneous core placement mismatch");
        c->taken = true;
    }

    // Single-core fallback.
    std::vector<BYTE> one;
    append_cpu_set(one, 1, 0, 4, 4, 1);
    check(v3::build_cores_from_cpu_sets(sets.cores, one.data(), static_cast<ULONG>(one.size()), {}, {}),
          "build single core");
    check(sets.cores.size() == 1 && sets.budget({~KAFFINITY{0}, 0, {}}) == 1,
          "single core budget mismatch");
    PROCESSOR_NUMBER t1{0, 0, 0};
    auto* c1 = v3::choose_core(sets.cores, {~KAFFINITY{0}, 0, {}}, t1);
    check(c1 && t1.Number == 4, "single core target mismatch");
    c1->taken = true;
    check(v3::choose_core(sets.cores, {~KAFFINITY{0}, 0, {}}, t1) == nullptr,
          "single core must not double-assign");

    // Empty-list fallbacks.
    sets.cores.clear();
    v3::sort_cores_by_efficiency(sets.cores);
    v3::restrict_cores_to_group_mask(sets.cores, 0, ~KAFFINITY{0});
    check(sets.cores.empty(), "empty list operations must remain empty");
    check(v3::choose_core(sets.cores, all, t1) == nullptr, "empty list must return nullptr");
    check(sets.budget(all) == 1, "empty list budget must be 1");

    // Preserve hybrid sizing formula invariants (including restricted subsets).
    static_assert(v3::recommended_hybrid_taskthreads(6, 8) == 12u);
    static_assert(v3::recommended_hybrid_taskthreads(8, 8) == 14u);
    static_assert(v3::recommended_hybrid_taskthreads(8, 16) == 19u);
    static_assert(v3::recommended_hybrid_taskthreads(4, 4) == 7u);
    static_assert(v3::recommended_hybrid_taskthreads(4, 2) == 0u);
    static_assert(v3::recommended_hybrid_taskthreads(8, 0) == 0u);
    static_assert(v3::recommended_hybrid_taskthreads(2, 8) == 0u);
    static_assert(v3::recommended_hybrid_taskthreads(6, 2) == 0u);
}

void test_live_process_affinity_restriction() {
    if (GetActiveProcessorGroupCount() != 1) {
        std::puts("SKIP live process affinity test requires a single processor group");
        return;
    }
    struct RestoreAffinity {
        DWORD_PTR orig = 0;
        ~RestoreAffinity() {
            if (orig) SetProcessAffinityMask(GetCurrentProcess(), orig);
        }
    } guard;

    DWORD_PTR sys_mask = 0;
    check(GetProcessAffinityMask(GetCurrentProcess(), &guard.orig, &sys_mask) && guard.orig,
          "cannot query process affinity mask");
    GROUP_AFFINITY single_group{};
    check(v3::query_single_group_process_affinity(GetCurrentProcess(), single_group) &&
              single_group.Group == 0 &&
              single_group.Mask == static_cast<KAFFINITY>(guard.orig),
          "query_single_group_process_affinity mismatch on single-group host");

    v3::CpuSets sets;
    check(sets.refresh(), "live CpuSets::refresh failed");
    const std::size_t initial_cores = sets.cores.size();
    check(initial_cores >= 1, "expected at least 1 live core");
    for (std::size_t i = 1; i < sets.cores.size(); ++i) {
        check(sets.cores[i - 1].efficiency >= sets.cores[i].efficiency,
              "live cores must be sorted by EfficiencyClass descending");
    }
    for (const auto& c : sets.cores) {
        check(c.group == 0 && (c.siblings & guard.orig) != 0 &&
                  (c.siblings & ~guard.orig) == 0,
              "live core siblings must lie strictly within process affinity mask");
    }

    const KAFFINITY one_lp = KAFFINITY{1} << std::countr_zero(sets.cores[0].siblings);
    check(SetProcessAffinityMask(GetCurrentProcess(), static_cast<DWORD_PTR>(one_lp)),
          "cannot narrow live process affinity mask");
    check(sets.refresh(), "live CpuSets::refresh failed under single-LP mask");
    check(sets.cores.size() == 1 && sets.cores[0].siblings == one_lp,
          "refresh must converge strictly to single-LP affinity mask");
    check(v3::caller_cpu_budget() == 1, "caller_cpu_budget must return 1 under single-LP mask");

    check(SetProcessAffinityMask(GetCurrentProcess(), guard.orig),
          "cannot restore live process affinity mask");
    guard.orig = 0;
    check(sets.refresh() && sets.cores.size() == initial_cores,
          "refresh did not restore original live core count");
}
} // namespace

int main() try {
    test_hybrid_efficiency_sorting_and_overflow();
    test_restricted_affinity_and_cpu_sets();
    test_homogeneous_single_and_empty();
    test_live_process_affinity_restriction();
    std::puts("PASS topology_test: hybrid P-core ordering, restricted affinity/CPU sets, homogeneous/single/empty, live mask");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL topology_test: %s\n", e.what());
    return 1;
}
