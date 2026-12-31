#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "action_runtime_fast.hpp"
#include "navy_ai_prep_fast.hpp"

namespace v3::navy_ai_prep_fast {
namespace {

using CollectFn = void (WINAPI*)(unsigned char*, PdxPtrArray*, void*, std::int32_t);
using GetDivisorFn = std::int32_t (WINAPI*)(const unsigned char*);
using ArrayAssignFn = void (WINAPI*)(PdxPtrArray*, const unsigned char**, std::int32_t);
using AllocFn = void* (WINAPI*)(void*, std::size_t, std::size_t);

CollectFn orig_167e0f0 = nullptr;
GetDivisorFn fn_get_divisor = nullptr;
ArrayAssignFn fn_array_assign = nullptr;

unsigned char* g_image = nullptr;
std::uintptr_t g_image_base = 0;
bool g_enabled = false;
bool g_shadow = false;
std::atomic<std::uint8_t> g_shadow_tripped{0};

#ifdef V3_PROFILE
std::atomic<unsigned long long> g_fast_hits{0};
std::atomic<unsigned long long> g_fallbacks{0};
std::atomic<unsigned long long> g_shadow_checked{0};
std::atomic<unsigned long long> g_shadow_mismatches{0};
#endif

bool read_env(const char* name, char* out, DWORD cap) noexcept {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const DWORD n = GetEnvironmentVariableA(name, out, cap);
    if (n == 0u || n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

bool append_pair(PdxPtrArray* out, const FilterResult& r) noexcept {
    if (r.count == 0) return true;
    if (out->size < 0 || out->cap < out->size || r.count < 0 ||
        out->size > INT32_MAX - r.count) {
        return false;
    }
    const std::int32_t need = out->size + r.count;
    if (need > out->cap) {
        if (!out->alloc) return false;
        auto* const vtbl = load_u<void* const*>(out->alloc);
        const std::int32_t new_cap = (std::max)(need, 2);
        auto* const buf = static_cast<const unsigned char**>(
            reinterpret_cast<AllocFn>(vtbl[1])(
                out->alloc, static_cast<std::size_t>(new_cap) * sizeof(const unsigned char*), 8u));
        if (!buf) return false;
        fn_array_assign(out, buf, new_cap);
    }
    if (!out->data) return false;
    for (std::int32_t i = 0; i < r.count; ++i) {
        out->data[out->size++] = r.entries[i];
    }
    return true;
}

void WINAPI on_167e0f0(unsigned char* country_ai,
                       PdxPtrArray* out_vec_ptr,
                       void* out_vec_id,
                       std::int32_t tick_offset) {
    const std::uintptr_t ret_rva =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - g_image_base;
    if (ret_rva == v3::action_runtime_fast::kRvaGeneralRet) {
        if (v3::action_runtime_fast::try_collect(
                country_ai,
                reinterpret_cast<unsigned char*>(out_vec_ptr),
                reinterpret_cast<unsigned char*>(out_vec_id),
                tick_offset,
                ret_rva)) {
            return;
        }
        return orig_167e0f0(country_ai, out_vec_ptr, out_vec_id, tick_offset);
    }
    const auto role = g_image ? __atomic_load_n(g_image + kRvaMpFlag, __ATOMIC_RELAXED) : 0u;
    if (!g_enabled || g_shadow_tripped.load(std::memory_order_relaxed) != 0u ||
        role > 2u || ret_rva != kRvaRet165be55 || !country_ai || !out_vec_ptr) {
        return orig_167e0f0(country_ai, out_vec_ptr, out_vec_id, tick_offset);
    }

    const auto* const begin = load_u<const unsigned char*>(country_ai + kCountryAiEntriesOff);
    const std::int32_t total = load_u<std::int32_t>(country_ai + kCountryAiCountOff);
    const std::int32_t base_off = load_u<std::int32_t>(country_ai + kCountryAiBaseOff);

#ifdef V3_PROFILE
    if (g_shadow) {
        const FilterResult fast = collect_wanted_pair(
            begin, total, base_off, tick_offset,
            [](const unsigned char* e) noexcept { return fn_get_divisor(e); });
        orig_167e0f0(country_ai, out_vec_ptr, out_vec_id, tick_offset);
        if (fast.ok) {
            bool orig_16 = false, orig_26 = false;
            scan_type_bits(*out_vec_ptr, orig_16, orig_26);
            g_fast_hits.fetch_add(1u, std::memory_order_relaxed);
            g_shadow_checked.fetch_add(1u, std::memory_order_relaxed);
            if (fast.has_16 != orig_16 || fast.has_26 != orig_26) {
                g_shadow_mismatches.fetch_add(1u, std::memory_order_relaxed);
                g_shadow_tripped.store(1u, std::memory_order_release);
            }
        } else {
            g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
        }
        return;
    }
#endif

    const FilterResult fast = collect_wanted_pair(
        begin, total, base_off, tick_offset,
        [](const unsigned char* e) noexcept { return fn_get_divisor(e); });
    if (!fast.ok || !append_pair(out_vec_ptr, fast)) {
#ifdef V3_PROFILE
        g_fallbacks.fetch_add(1u, std::memory_order_relaxed);
#endif
        return orig_167e0f0(country_ai, out_vec_ptr, out_vec_id, tick_offset);
    }
#ifdef V3_PROFILE
    g_fast_hits.fetch_add(1u, std::memory_order_relaxed);
#endif
}

} // namespace

bool prepare(unsigned char* base, bool enable) {
    g_image = base;
    g_image_base = reinterpret_cast<std::uintptr_t>(base);
    g_enabled = false;
    g_shadow = false;
    g_shadow_tripped.store(0u, std::memory_order_relaxed);
    if (!enable || !base) return true;

    char env_buf[16]{};
    if (read_env("V3PERF_NAVY_AI_PREP_FAST", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
#ifdef V3_PROFILE
    if (read_env("V3PERF_NAVY_AI_PREP_SHADOW", env_buf, sizeof(env_buf))) {
        g_shadow = parse_shadow_env(env_buf);
    }
#endif

    if (!matches(base, kRvaCollectEntries, kSigCollectEntries) ||
        !matches(base, kRvaSite165be50, kSigSite165be50) ||
        !matches(base, kRvaGetDivisor, kSigGetDivisor) ||
        !matches(base, kRvaArrayAssign, kSigArrayAssign)) {
        return true;
    }

    fn_get_divisor = reinterpret_cast<GetDivisorFn>(base + kRvaGetDivisor);
    fn_array_assign = reinterpret_cast<ArrayAssignFn>(base + kRvaArrayAssign);

    if (MH_CreateHook(base + kRvaCollectEntries,
                      reinterpret_cast<void*>(&on_167e0f0),
                      reinterpret_cast<void**>(&orig_167e0f0)) != MH_OK) {
        return true;
    }
    g_enabled = true;
    return true;
}

#ifdef V3_PROFILE
std::size_t summary(char* buf, std::size_t cap) {
    if (!g_image) return 0;
    return format_summary(
        buf, cap,
        g_enabled ? 1u : 0u,
        g_shadow ? 1u : 0u,
        g_fast_hits.load(std::memory_order_relaxed),
        g_fallbacks.load(std::memory_order_relaxed),
        g_shadow_checked.load(std::memory_order_relaxed),
        g_shadow_mismatches.load(std::memory_order_relaxed));
}
#endif

} // namespace v3::navy_ai_prep_fast
