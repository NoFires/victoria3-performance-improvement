#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include "mob_opt_cache.hpp"
#include "live_logic.hpp"
#include "military_cache.hpp"
#include "../scheduling/mp_state.hpp"
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::mob_opt_cache {
namespace {

using MobOptQueryFn = std::uint8_t (WINAPI*)(const unsigned char* opt,
                                             const unsigned char* form,
                                             void* err);
using RtlDllShutdownFn = BOOLEAN (NTAPI*)();

unsigned char* g_image = nullptr;
MobOptQueryFn g_orig[3]{};
bool g_enabled = false;
bool g_hooked = false;
bool g_empty_ok = false;
bool g_shadow = false;

std::atomic<DWORD> g_fls_slot{FLS_OUT_OF_INDEXES};
std::atomic<RtlDllShutdownFn> g_rtl_shutdown{nullptr};
std::atomic<std::uint64_t> g_reset_epoch{1u};
std::atomic<std::uint8_t> g_tripped{0u};
std::atomic<unsigned long long> g_hits{0u};
std::atomic<unsigned long long> g_misses{0u};
std::atomic<unsigned long long> g_bypass{0u};
std::atomic<unsigned long long> g_empty_hits{0u};
std::atomic<unsigned long long> g_shadow_chk{0u};
std::atomic<unsigned long long> g_shadow_diff{0u};

template <class T>
inline T load(const void* p) noexcept {
    T val;
    std::memcpy(&val, p, sizeof(val));
    return val;
}

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

bool call_target_matches(const unsigned char* base, std::size_t ins_rva,
                         std::uintptr_t expected_target_rva) noexcept {
    if (base[ins_rva] != 0xe8u) return false;
    std::int32_t disp = 0;
    std::memcpy(&disp, base + ins_rva + 1u, sizeof(disp));
    const auto target = static_cast<std::uintptr_t>(
        static_cast<std::intptr_t>(ins_rva + 5u) + disp);
    return target == expected_target_rva;
}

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

bool is_process_terminating() noexcept {
    RtlDllShutdownFn fn = g_rtl_shutdown.load(std::memory_order_acquire);
    if (!fn) {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const FARPROC proc = ntdll ? GetProcAddress(ntdll, "RtlDllShutdownInProgress") : nullptr;
        static_assert(sizeof(fn) == sizeof(proc));
        if (proc) {
            std::memcpy(&fn, &proc, sizeof(fn));
            g_rtl_shutdown.store(fn, std::memory_order_release);
        }
    }
    return fn != nullptr && fn() != 0;
}

VOID WINAPI table_dtor(PVOID ptr) {
    if (!ptr || is_process_terminating()) return;
    HeapFree(GetProcessHeap(), 0, ptr);
}

MobOptCacheTable* get_or_create_table() noexcept {
    const DWORD slot = g_fls_slot.load(std::memory_order_acquire);
    if (slot == FLS_OUT_OF_INDEXES) return nullptr;
    auto* tbl = static_cast<MobOptCacheTable*>(FlsGetValue(slot));
    if (tbl) return tbl;
    tbl = static_cast<MobOptCacheTable*>(
        HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(MobOptCacheTable)));
    if (!tbl) return nullptr;
    static_assert(std::is_trivially_destructible_v<MobOptCacheTable>);
    tbl->init();
    if (!FlsSetValue(slot, tbl)) {
        HeapFree(GetProcessHeap(), 0, tbl);
        return nullptr;
    }
    return tbl;
}

inline std::int32_t game_state_access() noexcept {
    return __atomic_load_n(
        reinterpret_cast<const std::int32_t*>(g_image + kRvaGameStateAccess),
        __ATOMIC_ACQUIRE);
}

bool read_formation_key(const unsigned char* opt, const unsigned char* form,
                        std::uint8_t mode, QueryKey& out) noexcept {
    const auto active_count = load<std::int32_t>(form + kOffFormActiveCount);
    const auto* active_ptr = active_count > 0
                                 ? load<const std::uintptr_t*>(form + kOffFormActivePtr)
                                 : nullptr;
    std::uint64_t active_hash = 0;
    if (!hash_active_options(active_ptr, active_count, active_hash)) return false;
    out.option_ptr = reinterpret_cast<std::uintptr_t>(opt);
    out.formation_ptr = reinterpret_cast<std::uintptr_t>(form);
    out.active_hash = active_hash;
    out.formation_id = load<std::uint32_t>(form + kOffFormId);
    out.country_id = load<std::uint32_t>(form + kOffFormCountryId);
    out.active_count = active_count;
    out.mode = mode;
    return true;
}

// Engine detours intentionally omit noexcept so MSVC C++ exceptions unwind cleanly.
template <std::uint8_t Mode>
std::uint8_t WINAPI on_mob_opt_query(const unsigned char* opt,
                                     const unsigned char* form,
                                     void* err) {
    const MobOptQueryFn orig = g_orig[Mode];
    // Empty-trigger fast path (SP+MP, UI+AI/sim): verified 0xbe179d returns 1 without side effects.
    if constexpr (Mode == kModeCanDeactivate) {
        if (g_enabled && !g_tripped.load(std::memory_order_acquire) && g_empty_ok &&
            opt && form &&
            load<std::uint32_t>(opt + kOffOptCanDeactivate + kOffTriggerCount) == 0u) {
            if (g_shadow) {
                const std::uint8_t ref = orig(opt, form, err);
                g_shadow_chk.fetch_add(1u, std::memory_order_relaxed);
                if (ref == 0u) {
                    g_shadow_diff.fetch_add(1u, std::memory_order_relaxed);
                    g_tripped.store(1u, std::memory_order_release);
                }
                return ref;
            }
            g_empty_hits.fetch_add(1u, std::memory_order_relaxed);
            return 1u;
        }
    } else if constexpr (Mode == kModeCanActivate) {
        if (g_enabled && !g_tripped.load(std::memory_order_acquire) && g_empty_ok &&
            opt && form && err == nullptr &&
            load<std::uint32_t>(opt + kOffOptCanActivate + kOffTriggerCount) == 0u) {
            const std::uint8_t res = on_mob_opt_query<kModeCheckPossible>(opt, form, nullptr);
            if (g_shadow) {
                const std::uint8_t ref = orig(opt, form, nullptr);
                g_shadow_chk.fetch_add(1u, std::memory_order_relaxed);
                if ((res != 0u) != (ref != 0u)) {
                    g_shadow_diff.fetch_add(1u, std::memory_order_relaxed);
                    g_tripped.store(1u, std::memory_order_release);
                }
                return ref;
            }
            g_empty_hits.fetch_add(1u, std::memory_order_relaxed);
            return res;
        }
    }
    if (!g_enabled || g_tripped.load(std::memory_order_acquire) || !g_image ||
        !opt || !form || err != nullptr) {
        if (g_enabled && g_hooked) g_bypass.fetch_add(1u, std::memory_order_relaxed);
        return orig(opt, form, err);
    }
    // Strictly UI read-only: require EGameStateAccess::Interface (== 1), never != 0.
    if (v3::mp_state::role_relaxed(g_image) > 2u || game_state_access() != 1) {
        g_bypass.fetch_add(1u, std::memory_order_relaxed);
        return orig(opt, form, err);
    }
    const UiLogic owner = v3::live_logic(g_image);
    if (!owner.logic) {
        g_bypass.fetch_add(1u, std::memory_order_relaxed);
        return orig(opt, form, err);
    }
    const std::uint64_t ce = v3::pace::command_epoch();
    if (v3::pace::ActivityScope::busy(ce)) {
        g_bypass.fetch_add(1u, std::memory_order_relaxed);
        return orig(opt, form, err);
    }
    QueryKey qk{};
    if (!read_formation_key(opt, form, Mode, qk)) {
        g_bypass.fetch_add(1u, std::memory_order_relaxed);
        return orig(opt, form, err);
    }
    MobOptCacheTable* tbl = get_or_create_table();
    if (!tbl) {
        g_bypass.fetch_add(1u, std::memory_order_relaxed);
        return orig(opt, form, err);
    }

    const std::uint64_t sg = v3::session_reset::generation();
    const std::uint64_t re = g_reset_epoch.load(std::memory_order_acquire);
    const std::uint64_t se = v3::gui_cache::current_sel_epoch();
    const std::uint32_t logic_ver = load<std::uint32_t>(owner.logic + 0x08);
    const EpochKey ek{
        sg, re,
        reinterpret_cast<std::uintptr_t>(owner.app),
        reinterpret_cast<std::uintptr_t>(owner.logic),
        ce, se, logic_ver
    };

    std::uint8_t cached = 0u;
    if (tbl->lookup(ek, qk, cached)) {
        if (g_shadow) {
            const std::uint8_t ref = orig(opt, form, nullptr);
            g_shadow_chk.fetch_add(1u, std::memory_order_relaxed);
            if ((ref != 0u) != (cached != 0u)) {
                g_shadow_diff.fetch_add(1u, std::memory_order_relaxed);
                g_tripped.store(1u, std::memory_order_release);
            }
            return ref;
        }
        g_hits.fetch_add(1u, std::memory_order_relaxed);
        return cached ? 1u : 0u;
    }

    g_misses.fetch_add(1u, std::memory_order_relaxed);
    const std::uint32_t gen_before = tbl->generation();
    const std::uint8_t res = orig(opt, form, nullptr);

    if (g_tripped.load(std::memory_order_acquire) ||
        v3::session_reset::generation() != sg ||
        g_reset_epoch.load(std::memory_order_acquire) != re ||
        v3::mp_state::role_relaxed(g_image) > 2u ||
        game_state_access() != 1 ||
        v3::live_logic(g_image) != owner ||
        load<std::uint32_t>(owner.logic + 0x08) != logic_ver) {
        return res;
    }
    const std::uint64_t ce_after = v3::pace::command_epoch();
    if (ce_after != ce || v3::pace::ActivityScope::busy(ce_after) ||
        v3::gui_cache::current_sel_epoch() != se) {
        return res;
    }
    QueryKey qk_after{};
    if (!read_formation_key(opt, form, Mode, qk_after) ||
        qk_after.formation_id != qk.formation_id ||
        qk_after.country_id != qk.country_id ||
        qk_after.active_count != qk.active_count ||
        qk_after.active_hash != qk.active_hash) {
        return res;
    }
    // Nested CanActivate -> CheckPossible stores mode=2 without advancing generation_.
    tbl->store_if_gen(gen_before, ek, qk, res ? 1u : 0u);
    return res;
}

} // namespace

bool prepare(unsigned char* base, bool enable) noexcept {
    g_image = base;
    g_enabled = false;
    g_hooked = false;
    g_empty_ok = false;
    g_shadow = false;
    g_tripped.store(0u, std::memory_order_release);
    if (!base || !enable) return true;

    char env[16]{};
    if (read_env("V3PERF_MOB_OPT_CACHE", env, sizeof(env)) && std::strcmp(env, "0") == 0) {
        return true;
    }
    if (read_env("V3PERF_MOB_OPT_SHADOW", env, sizeof(env)) && std::strcmp(env, "1") == 0) {
        g_shadow = true;
    }

    constexpr const char kCanActivateSig48[] =
        "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55"
        "\x41\x56\x41\x57\x48\x8d\x6c\x24\x90\x48\x81\xec\x70\x01\x00\x00"
        "\x49\x8b\xd8\x48\x8b\xfa\x48\x8b\xf1\xe8\xa2\xfd\xff\xff\x84\xc0";
    constexpr const char kCanDeactivateSig40[] =
        "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x55"
        "\x41\x56\x41\x57\x48\x8d\x6c\x24\x90\x48\x81\xec\x70\x01\x00\x00"
        "\x49\x8b\xf0\x48\x8b\xda\x48\x8b";
    constexpr const char kCheckPossibleSig24[] =
        "\x48\x89\x5c\x24\x18\x48\x89\x74\x24\x20\x55\x57\x41\x54\x41\x56"
        "\x41\x57\x48\x8d\x6c\x24\x90\x48";

    if (!matches(base, kRvaCanActivate, kCanActivateSig48) ||
        !matches(base, kRvaCanDeactivate, kCanDeactivateSig40) ||
        !matches(base, kRvaCheckPossible, kCheckPossibleSig24) ||
        !matches(base, kRvaAccessCheck1, "\x83\x3d\x7b\x00\x00\x04\x00") ||
        !matches(base, kRvaAccessCheck2, "\x48\x8b\x05\xff\xb4\x80\x04")) {
        return true;
    }

    if (g_fls_slot.load(std::memory_order_acquire) == FLS_OUT_OF_INDEXES) {
        const DWORD slot = FlsAlloc(table_dtor);
        if (slot == FLS_OUT_OF_INDEXES) return true;
        g_fls_slot.store(slot, std::memory_order_release);
    }

    void* t0 = base + kRvaCanActivate;
    void* t1 = base + kRvaCanDeactivate;
    void* t2 = base + kRvaCheckPossible;
    if (MH_CreateHook(t0, reinterpret_cast<void*>(on_mob_opt_query<kModeCanActivate>),
                      reinterpret_cast<void**>(&g_orig[kModeCanActivate])) != MH_OK) {
        g_orig[kModeCanActivate] = nullptr;
        return true;
    }
    if (MH_CreateHook(t1, reinterpret_cast<void*>(on_mob_opt_query<kModeCanDeactivate>),
                      reinterpret_cast<void**>(&g_orig[kModeCanDeactivate])) != MH_OK) {
        MH_RemoveHook(t0);
        g_orig[kModeCanActivate] = nullptr;
        g_orig[kModeCanDeactivate] = nullptr;
        return true;
    }
    if (MH_CreateHook(t2, reinterpret_cast<void*>(on_mob_opt_query<kModeCheckPossible>),
                      reinterpret_cast<void**>(&g_orig[kModeCheckPossible])) != MH_OK) {
        MH_RemoveHook(t1);
        MH_RemoveHook(t0);
        g_orig[kModeCanActivate] = nullptr;
        g_orig[kModeCanDeactivate] = nullptr;
        g_orig[kModeCheckPossible] = nullptr;
        return true;
    }

    g_empty_ok =
        matches(base, kRvaTriggerEmptyCheck, "\x83\x79\x3c\x00\x75\x07\xb0\x01") &&
        call_target_matches(base, kRvaCallCanActivateTrigger, kRvaTriggerEval) &&
        call_target_matches(base, kRvaCallCanDeactivateTrigger, kRvaTriggerEval);
    g_enabled = true;
    g_hooked = true;
    return true;
}

void reset_session() noexcept {
    g_reset_epoch.fetch_add(1u, std::memory_order_release);
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    const Stats s{
        static_cast<std::uint8_t>(g_enabled ? 1u : 0u),
        static_cast<std::uint8_t>(g_hooked ? 1u : 0u),
        static_cast<std::uint8_t>(g_shadow ? 1u : 0u),
        g_tripped.load(std::memory_order_acquire),
        g_hits.load(std::memory_order_relaxed),
        g_misses.load(std::memory_order_relaxed),
        g_bypass.load(std::memory_order_relaxed),
        g_empty_hits.load(std::memory_order_relaxed),
        g_shadow_chk.load(std::memory_order_relaxed),
        g_shadow_diff.load(std::memory_order_relaxed)
    };
    return format_summary(s, buf, cap);
}

} // namespace v3::mob_opt_cache
