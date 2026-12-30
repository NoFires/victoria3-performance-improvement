#ifndef V3_PROFILE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include "eval_reject_runtime.hpp"

namespace v3::eval_reject {
namespace {
using namespace invest_priority_fast;
using market_delta_fast::load_pod;
using P = void*;
P (WINAPI* original)(P, int, P, P, P, P, P, P);
Byte* image{};
thread_local Loop* current{};
using Count = unsigned long long;
std::atomic<Count> examined{}, rejected[4]{}, changed{}, kinds[3]{};

Reason decision(const PriorityCtx& ctx, const Byte* country, const Byte* bt,
                int kind, const Byte* result) noexcept {
    return decide((bt[0x40] & 0x80) != 0, ctx.cand[kCandField75Off], result[0x45],
                  *ctx.has_any_out, load_pod<std::int64_t>(ctx.cand + kCandField58Off) > 0,
                  load_pod<std::uint32_t>(ctx.owner_country + kCountryIdOff) ==
                  load_pod<std::uint32_t>(country + kCountryIdOff), kind,
                  load_pod<std::int64_t>(result + 0x30) <
                  load_pod<std::int64_t>(image + kRvaHomeThreshold));
}

// The original loop has already selected the mode. Only the call returning
// to 0x166b7ce ignores RAX and restores the candidate on both early exits.
P WINAPI evaluate(P out, int kind, P type, P owner, P state, P sub, P span, P detail) {
    auto* loop = current;
    auto* ctx = loop ? loop->ctx : nullptr;
    if (!ctx || !allowed(__atomic_load_n(image + kRvaMpFlag, __ATOMIC_ACQUIRE) != 0,
                         loop->previous || loop->inside,
                         __builtin_return_address(0) == image + 0x166b7ce, kind) ||
        !out || !state || !type || !span || detail || ctx->owner_country != owner ||
        ctx->p18 != sub || load_pod<P>(ctx->cand + kCandBuildingTypeOff) != type ||
        load_pod<std::uint32_t>(ctx->cand + kCandStateIdOff) !=
            load_pod<std::uint32_t>(static_cast<Byte*>(state) + kStateIdOff))
        return original(out, kind, type, owner, state, sub, span, detail);

    loop->inside = true;
    struct End { Loop* p; ~End() { p->inside = false; } } end{loop};
    const auto* er = static_cast<Byte*>(out);
    const auto* bt = static_cast<Byte*>(type);
    const auto why = decision(*ctx, loop->country, bt, kind, er);
    // Keep the bit-7 exit in observation until it has real replay coverage.
    if (why != Reason::none && (mode == Mode::check || why != Reason::priority)) {
        rejected[static_cast<unsigned>(why)].fetch_add(1, std::memory_order_relaxed);
        kinds[kind].fetch_add(1, std::memory_order_relaxed);
        if constexpr (mode == Mode::fast) return out;
    }
    if constexpr (mode == Mode::check) {
        const auto field = load_pod<std::int64_t>(er + 0x30);
        const auto flag = er[0x45];
        const auto cursor = load_pod<std::uint64_t>(ctx->rng_p10);
        const auto result = original(out, kind, type, owner, state, sub, span, detail);
        examined.fetch_add(1, std::memory_order_relaxed);
        if (field != load_pod<std::int64_t>(er + 0x30) || flag != er[0x45] ||
            cursor != load_pod<std::uint64_t>(ctx->rng_p10) ||
            why != decision(*ctx, loop->country, bt, kind, er))
            changed.fetch_add(1, std::memory_order_relaxed);
        return result;
    }
    return original(out, kind, type, owner, state, sub, span, detail);
}
} // namespace

Loop::Loop(PriorityCtx* c, Byte* target) noexcept : ctx(c), country(target), previous(current) {
    current = this;
}
Loop::~Loop() noexcept { current = previous; }

bool prepare(Byte* base) noexcept {
    if constexpr (mode == Mode::off) return true;
    if (!base ||
        std::memcmp(base + 0x166b7c9, "\xe8\xc2\x1b\xfe\xff\x90\x41\xf6\xc7\x02\x74\x1d\x41\x83\xe7\xfd\x44\x89\xbd\x68\x03\x00\x00\x44", 24) ||
        std::memcmp(base + 0x166b814, "\x83\xfb\x02\x74\x25\x49\x8b\x46\x08\x8b\x48\x18\x48\x8b\x85\x58\x03\x00\x00\x39\x48\x18\x75\x12", 24) ||
        std::memcmp(base + 0x166b82c, "\x48\x8b\x05\xf5\x7e\x5d\x04\x48\x39\x45\x80\x7d\x05\x41\xb0\x01\xeb\x03\x45\x32\xc0\x44\x88\x85", 24) ||
        std::memcmp(base + 0x166b84b, "\x48\x8b\x51\x10\x0f\xb6\x42\x40\xc0\xe8\x07\xa8\x01\x74\x2e\x80\x7d\x95\x00\x75\x06\x80\x79\x75\x00\x75\x37", 27) ||
        std::memcmp(base + 0x166b888, "\x49\x8b\x46\x28\x80\x38\x00\x74\xd5\x45\x84\xc0\x75\xd0\x48\x83\x79\x58\x00\x7e\xc9\x89\x79\x08", 24))
        return false;
    // The parent already checked kRvaCalcEval and both loop call sites.
    image = base;
    return MH_CreateHook(base + kRvaCalcEval, reinterpret_cast<P>(evaluate),
                         reinterpret_cast<P*>(&original)) == MH_OK;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!image || !buf || !cap) return 0;
    const int n = std::snprintf(buf, cap,
        "[eval_reject] check=%u examined=%llu changed=%llu priority=%llu foreign=%llu domestic=%llu k0=%llu k1=%llu k2=%llu\n",
        unsigned(mode == Mode::check), examined.load(), changed.load(),
        rejected[1].load(), rejected[2].load(), rejected[3].load(),
        kinds[0].load(), kinds[1].load(), kinds[2].load());
    if (n > 0 && static_cast<std::size_t>(n) < cap) return static_cast<std::size_t>(n);
    *buf = 0;
    return 0;
}
} // namespace v3::eval_reject
#endif
