#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include "debug_mesh_skip.hpp"
#include <windows.h>
#include <MinHook.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace v3::debug_mesh_skip {
namespace {

using MeshLoadFn = void (WINAPI*)(unsigned char* self);
using MeshObjectCtorFn = void* (WINAPI*)(void* self, unsigned char* mesh_type);

MeshLoadFn g_orig_load = nullptr;
MeshObjectCtorFn g_orig_ctor = nullptr;
bool g_installed = false;

DeferredTable g_table{};
std::atomic<std::uint64_t> g_skipped{0};
std::atomic<std::uint64_t> g_lazy_fallbacks{0};
std::atomic<std::uint64_t> g_table_full{0};
std::atomic<std::uint64_t> g_timeouts{0};

template <std::size_t N>
bool match_bytes(const unsigned char* base, std::size_t rva, const char (&sig)[N]) noexcept {
    return std::memcmp(base + rva, sig, N - 1u) == 0;
}

bool verify_signatures(const unsigned char* base) noexcept {
    if (!base) return false;
    // CMeshType::Load (0x3b03490): unique prologue, `mov r13, rcx` at +0x46, `[r13+0x4c]` check at +0x72.
    if (!match_bytes(base, kRvaMeshTypeLoad,
                     "\x40\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\xb8\xf0\x15\x00\x00\xe8\xca\x24\x91\x00\x48\x2b") ||
        !match_bytes(base, kRvaMeshTypeLoad + 0x46u,
                     "\x4c\x8b\xe9\x33\xdb\x44\x8b\xfb\x89\x9c\x24\x30\x16\x00\x00\x48\x8b\x05\x4c\xd1\x94\x01\x48\x89") ||
        !match_bytes(base, kRvaMeshTypeLoad + 0x72u,
                     "\x41\x39\x5d\x4c\x0f\x85\xd3\x1d\x00\x00\x48\x8d\x8c\x24\x60\x02")) {
        return false;
    }
    // Verify vtable slot 6 points to CMeshType::Load.
    std::uintptr_t slot6 = 0u;
    std::memcpy(&slot6, base + kRvaMeshTypeVtable + kMeshTypeLoadVslot * sizeof(std::uintptr_t),
                sizeof(slot6));
    if (slot6 != reinterpret_cast<std::uintptr_t>(base + kRvaMeshTypeLoad)) {
        return false;
    }
    // CMeshObject::ctor (0x3afe560): unique body at +0x62 (prologue matches 22 functions).
    if (!match_bytes(base, kRvaMeshObjectCtor + 0x62u,
                     "\x48\x89\x51\x50\xc7\x41\x58\xff\xff\xff\xff\x80\x49\x5c\x07\x48\x8d\x05\x40\xac\xff\x00\x48\x89")) {
        return false;
    }
    std::int32_t lea_disp = 0;
    std::memcpy(&lea_disp, base + kRvaMeshObjectCtor + kMeshObjectCtorVtLeaOff + 3u, sizeof(lea_disp));
    const std::uintptr_t vt_target =
        reinterpret_cast<std::uintptr_t>(base + kRvaMeshObjectCtor + kMeshObjectCtorVtLeaOff + 7u) +
        static_cast<std::intptr_t>(lea_disp);
    return vt_target == reinterpret_cast<std::uintptr_t>(base + kRvaMeshObjectVtable);
}

void default_yield(std::uint32_t spin) noexcept {
    if (spin < 64u) {
        YieldProcessor();
    } else if (spin < 256u) {
        SwitchToThread();
    } else {
        Sleep(1u);
    }
}

EnsureResult load_deferred_if_needed(unsigned char* type) {
    if (!type) return EnsureResult::Untracked;
    const auto key = reinterpret_cast<std::uintptr_t>(type);
    const std::uint32_t tid = GetCurrentThreadId();
    const EnsureResult r = g_table.ensure_loaded(
        key, tid, kWaitTimeoutMs,
        [type]() { g_orig_load(type); },
        []() noexcept -> std::uint64_t { return GetTickCount64(); },
        default_yield);
    if (r == EnsureResult::LoadedNow) {
        g_lazy_fallbacks.fetch_add(1u, std::memory_order_relaxed);
    } else if (r == EnsureResult::Timeout) {
        g_timeouts.fetch_add(1u, std::memory_order_relaxed);
    }
    return r;
}

bool should_skip_live_type(const unsigned char* type) noexcept {
    if (!type) return false;
    std::uint32_t type_id = 0u;
    std::int32_t loaded_count = 0;
    std::memcpy(&type_id, type + kMeshTypeIdOff, sizeof(type_id));
    std::memcpy(&loaded_count, type + kMeshLoadedCountOff, sizeof(loaded_count));
    if (type_id != kPdxMeshTypeId || loaded_count != 0) return false;

    MsvcStringView name_view{};
    MsvcStringView path_view{};
    std::memcpy(&name_view, type + kMeshNameOff, sizeof(name_view));
    std::memcpy(&path_view, type + kMeshPathOff, sizeof(path_view));

    char path_buf[kMaxStringLen]{};
    if (!read_msvc_string(path_view, path_buf, sizeof(path_buf))) return false;

    char name_buf[kMaxStringLen]{};
    const bool has_name = read_msvc_string(name_view, name_buf, sizeof(name_buf));
    return should_skip_debug_mesh(type_id, loaded_count, has_name ? name_buf : nullptr, path_buf);
}

void WINAPI on_mesh_type_load(unsigned char* self) {
    if (!self) {
        g_orig_load(self);
        return;
    }
    const auto key = reinterpret_cast<std::uintptr_t>(self);
    if (g_table.find(key) != nullptr) {
        // Subsequent engine Load/Reload on a previously skipped debug mesh:
        // only forward to orig_load if it was already marked Done beforehand.
        if (load_deferred_if_needed(self) == EnsureResult::AlreadyLoaded) {
            g_orig_load(self);
        }
        return;
    }
    if (!should_skip_live_type(self)) {
        g_orig_load(self);
        return;
    }
    const InsertResult ir = g_table.try_insert_deferred(key);
    if (ir == InsertResult::InsertedDeferred) {
        g_skipped.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    if (ir == InsertResult::AlreadyPresent) {
        // Concurrent second Load for the same type: ensure it loads once cleanly.
        if (load_deferred_if_needed(self) == EnsureResult::AlreadyLoaded) {
            g_orig_load(self);
        }
        return;
    }
    g_table_full.fetch_add(1u, std::memory_order_relaxed);
    g_orig_load(self);
}

void* WINAPI on_mesh_object_ctor(void* self, unsigned char* mesh_type) {
    if (mesh_type) {
        load_deferred_if_needed(mesh_type);
    }
    return g_orig_ctor(self, mesh_type);
}

}  // namespace

bool prepare(unsigned char* base, bool enabled) noexcept {
    if (g_installed || !base || !enabled) return true;

    char opt[32]{};
    const DWORD n = GetEnvironmentVariableA("V3PERF_SKIP_DEBUG_MESH", opt, sizeof(opt));
    const bool has_env = (n > 0u && n < sizeof(opt));
    if (!parse_enabled_env(has_env ? opt : nullptr)) return true;

    if (!verify_signatures(base)) return true;

    g_table.reset();
    if (MH_CreateHook(base + kRvaMeshTypeLoad,
                      reinterpret_cast<void*>(&on_mesh_type_load),
                      reinterpret_cast<void**>(&g_orig_load)) != MH_OK) {
        g_orig_load = nullptr;
        return true;
    }
    if (MH_CreateHook(base + kRvaMeshObjectCtor,
                      reinterpret_cast<void*>(&on_mesh_object_ctor),
                      reinterpret_cast<void**>(&g_orig_ctor)) != MH_OK) {
        // Never leave CMeshType::Load skipping without the CMeshObject::ctor lazy fallback.
        MH_RemoveHook(base + kRvaMeshTypeLoad);
        g_orig_load = nullptr;
        g_orig_ctor = nullptr;
        return true;
    }
    g_installed = true;
    return true;
}

Counters stats() noexcept {
    return Counters{
        g_skipped.load(std::memory_order_relaxed),
        g_lazy_fallbacks.load(std::memory_order_relaxed),
        g_table_full.load(std::memory_order_relaxed),
        g_timeouts.load(std::memory_order_relaxed),
    };
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (!buf || cap == 0u) return 0u;
    const Counters c = stats();
    const int n = std::snprintf(
        buf, cap,
        "[debug_mesh_skip] installed=%d skipped=%llu lazy_fallbacks=%llu table_full=%llu timeouts=%llu\n",
        g_installed ? 1 : 0,
        static_cast<unsigned long long>(c.skipped),
        static_cast<unsigned long long>(c.lazy_fallbacks),
        static_cast<unsigned long long>(c.table_full),
        static_cast<unsigned long long>(c.timeouts));
    return n > 0 ? std::min<std::size_t>(static_cast<std::size_t>(n), cap - 1u) : 0u;
}

}  // namespace v3::debug_mesh_skip
