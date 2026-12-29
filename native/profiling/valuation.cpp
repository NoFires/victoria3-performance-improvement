#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <cstring>
#include "valuation.hpp"
#include "wave3.hpp"

namespace v3::valuation {
namespace {
using P = void*;
using Byte = unsigned char;
Byte* image{};
int start_hour{}, end_hour{};
long long frequency{};
thread_local unsigned lane = max_lanes;
uintptr_t (WINAPI* original_candidate)(P, P, P, uint32_t, int32_t);
P (WINAPI* original_eval)(P, uint32_t, P, P, P, P, P, P);
P (WINAPI* original_estimate)(P, const Byte*, P);

uintptr_t WINAPI candidate(P pool, P date, P entry, uint32_t flag, int32_t mode) {
    const auto id = trace.token.load();
    if (!id) return original_candidate(pool, date, entry, flag, mode);
    const auto caller = __builtin_return_address(0);
    const bool expected = (caller == image + 0x16bc7cd || caller == image + 0x170c47e)
        && !context.row && mode == 2 && flag == 1 && date && entry;
    struct Leave {
        Context saved;
        uint64_t id;
        ~Leave() {
            if (context.row) trace.leave(id);
            context = saved;
        }
    } leave{context, id};
    context = {trace.enter(id, pool, expected, lane)};
    return original_candidate(pool, date, entry, flag, mode);
}

P WINAPI evaluate(P self, uint32_t kind, P a, P b, P c, P d, P e, P f) {
    Evaluation evaluation(kind);
    return original_eval(self, kind, a, b, c, d, e, f);
}

long long now() noexcept {
    LARGE_INTEGER t{};
    if (!QueryPerformanceCounter(&t)) trace.failed.store(true);
    return t.QuadPart;
}

P WINAPI estimate(P out, const Byte* args, P breakdown) {
    if (!context.row || !context.kind1 || !args || breakdown ||
        __builtin_return_address(0) != image + 0x164de5b)
        return original_estimate(out, args, breakdown);
    if (context.estimating) {
        trace.failed.store(true);
        return original_estimate(out, args, breakdown);
    }
    context.estimating = true;
    struct Leave { ~Leave() { context.estimating = false; } } leave;
    const auto begin = now();
    auto* result = original_estimate(out, args, breakdown);
    const auto dt = now() - begin;
    if (dt < 0) trace.failed.store(true);
    ++context.row->estimates;
    context.row->ticks += dt;
    return result;
}

template<class T> bool hook(unsigned rva, T callback, T& original) {
    return MH_CreateHook(image + rva, reinterpret_cast<void*>(callback),
                         reinterpret_cast<void**>(&original)) == MH_OK;
}
} // namespace

bool prepare(Byte* base, int start, int end, long long qpf) {
    if (!base || start <= 0 || end <= start || end - start > int(capacity * 6) ||
        (end - start) % 6 || qpf <= 0 ||
        GetEnvironmentVariableW(L"V3PERF_WAVE3_MIN_STATES", nullptr, 0) ||
        GetEnvironmentVariableW(L"V3PERF_WAVE3_SHADOW", nullptr, 0)) return false;
    // Include both dispatch sites and the no-breakdown call, in addition
    // to the three function signatures. Never infer mode from job policy.
    if (std::memcmp(base + 0x167f6b0, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x56\x57\x41\x56\x48\x83\xec\x30\x49\x8b\xf8\x4c\x8b\xf2", 24) ||
        std::memcmp(base + 0x16bc7c8, "\xe8\xe3\x2e\xfc\xff\xff\xc3\x41\x3b\xde\x75\xcc\x4c\x8d\x9c\x24\xa0\x01\x00\x00\x49\x8b\x5b\x10", 24) ||
        std::memcmp(base + 0x170c479, "\xe8\x32\x32\xf7\xff\xff\xc3\x3b\xdf\x75\xcc\x3b\xfd\x74\x0b\x41\x8b\xde\xf0\x0f\xc1\x1e\x3b\xdd", 24) ||
        std::memcmp(base + 0x164d390, "\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x89\x54\x24\x10\x55\x56\x57\x41\x54", 24) ||
        std::memcmp(base + 0xc86710, "\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56", 24) ||
        std::memcmp(base + 0x164de56, "\xe8\xb5\x88\x63\xff\x48\x8d\x95\x68\x01\x00\x00\x48\x8d\x8d\x50\x10\x00\x00\xe8\x42\x5e\x62\xff", 24))
        return false;
    image = base;
    start_hour = start;
    end_hour = end;
    frequency = qpf;
    return hook(0x167f6b0, candidate, original_candidate) &&
           hook(0x164d390, evaluate, original_eval) &&
           hook(0xc86710, estimate, original_estimate);
}

bool write(FILE* out) {
    if (!ready((end_hour - start_hour) / 6) ||
        std::fprintf(out, "valuation,3,%lu,%lld,%d,%d,%u\n", GetCurrentProcessId(),
                     frequency, start_hour, end_hour, unsigned(wave3::enabled())) < 0) return false;
    const unsigned n = trace.next.load();
    if (n > max_lanes) return false;
    for (int i = 0; i < (end_hour - start_hour) / 6; ++i) {
        Counts sum;
        unsigned workers = 0;
        for (unsigned j = 0; j < n; ++j) {
            const auto& row = trace.lanes[j].row[i];
            workers += row.candidates != 0;
            sum.add(row);
        }
        Counts helpers, matched;
        helper_totals(i, helpers, matched);
        sum.add(matched);
        if (std::fprintf(out, "%d,%u,%llu,%llu,%llu,%llu,%u,0,%llu",
                start_hour + i * 6, trace.passes[i], sum.evals, sum.kind1,
                sum.estimates, sum.ticks, workers, sum.candidates) < 0 ||
            !wave3::write(out, i) ||
            std::fprintf(out, ",%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                         helpers.evals, helpers.kind1, helpers.estimates, helpers.ticks,
                         matched.evals, matched.kind1, matched.estimates, matched.ticks) < 0)
            return false;
    }
    return true;
}
} // namespace v3::valuation
