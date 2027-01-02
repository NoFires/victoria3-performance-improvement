#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <new>
#include "vfs_neg_cache.hpp"

namespace v3::vfs_neg_cache {
namespace {

using StatFn = int (WINAPI*)(void*, const char*, void*);
using OpenImplFn = void* (WINAPI*)(void*, const char*, int);

StatFn orig_stat = nullptr;
OpenImplFn orig_open_impl = nullptr;

enum class RootStatus : std::uint8_t {
    empty = 0,
    building = 1,
    ready = 2,
    not_indexable = 3,
};

struct RootEntry {
    char opaque_raw[kMaxRootPath]{};
    char root_norm[kMaxRootPath]{};
    std::atomic<std::uint8_t> status{0};
    RootClass cls = RootClass::other;
    RootHashSet keys;
};

SRWLOCK g_lock = SRWLOCK_INIT;
RootEntry* g_roots[kMaxRoots]{};
std::size_t g_num_roots = 0u;
std::atomic<const RootEntry*> g_ptr_hint[kPtrHintSlots]{};

char g_game_norm[kMaxRootPath]{};
Mode g_mode = Mode::off;
bool g_hooks_installed = false;
CanaryGate g_canary{};

std::atomic<unsigned> g_roots_indexed{0};
std::atomic<unsigned> g_roots_skipped{0};
std::atomic<unsigned long long> g_keys_total{0};
std::atomic<unsigned long long> g_probes{0};
std::atomic<unsigned long long> g_pred_misses{0};
std::atomic<unsigned long long> g_fast_skips{0};
std::atomic<unsigned long long> g_unsafe_paths{0};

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

inline bool set_physfs_not_found() noexcept {
    unsigned char** slots = nullptr;
    asm volatile("movq %%gs:0x58, %0" : "=r"(slots));
    if (slots && slots[0]) {
        return set_err_not_found(reinterpret_cast<std::int32_t*>(slots[0] + kTlsErrOffset));
    }
    return false;
}

bool verify_signatures(const unsigned char* base) noexcept {
    const std::uintptr_t base_va = reinterpret_cast<std::uintptr_t>(base);
    std::uint64_t desc_va = 0, open_va = 0, stat_va = 0;
    std::memcpy(&desc_va, base + kRvaDirArchiver + 0x10u, sizeof(desc_va));
    std::memcpy(&open_va, base + kRvaDirArchiver + 0x30u + 2u * 8u, sizeof(open_va));
    std::memcpy(&stat_va, base + kRvaDirArchiver + 0x30u + 7u * 8u, sizeof(stat_va));
    std::uint32_t arch_ver = 0, symlinks = 0;
    std::memcpy(&arch_ver, base + kRvaDirArchiver, sizeof(arch_ver));
    std::memcpy(&symlinks, base + kRvaDirArchiver + 0x28u, sizeof(symlinks));
    if (arch_ver != 0u || symlinks != 1u ||
        desc_va != base_va + kRvaDirDescStr ||
        open_va != base_va + kRvaDirOpenReadThunk ||
        stat_va != base_va + kRvaDirStat) {
        return false;
    }
    if (std::strcmp(reinterpret_cast<const char*>(base + kRvaDirDescStr),
                    "Non-archive, direct filesystem I/O") != 0) {
        return false;
    }

    constexpr unsigned char kSigOpenThunk[] = {
        0x41,0xb8,0x72,0x00,0x00,0x00,0xe9,0xc5,0xfe,0xff,0xff
    };
    constexpr unsigned char kSigOpenImpl[] = {
        0x40,0x55,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x20,0x48,0x8d,
        0x6c,0x24,0x20,0x48,0x89,0x5d,0x20,0x45,0x8b,0xf8,0x48,0x89
    };
    constexpr unsigned char kSigStat[] = {
        0x40,0x55,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x20,0x48,0x8d,
        0x6c,0x24,0x20,0x48,0x89,0x5d,0x20,0x45,0x33,0xf6,0x48,0x89
    };
    constexpr unsigned char kSigTlsA[] = {
        0x65,0x48,0x8b,0x04,0x25,0x58,0x00,0x00,0x00,0xba,0x28,0x59,0x00,0x00,0x48,0x8b,0x08,0xc7
    };
    constexpr unsigned char kSigTlsB[] = {
        0x65,0x48,0x8b,0x0c,0x25,0x58,0x00,0x00,0x00,0x41,0xb8,0x28,0x59,0x00,0x00,0x48,0x8b,0x11
    };
    return std::memcmp(base + kRvaDirOpenReadThunk, kSigOpenThunk, sizeof(kSigOpenThunk)) == 0 &&
           std::memcmp(base + kRvaDirOpenReadImpl, kSigOpenImpl, sizeof(kSigOpenImpl)) == 0 &&
           std::memcmp(base + kRvaDirStat, kSigStat, sizeof(kSigStat)) == 0 &&
           std::memcmp(base + kRvaTlsErrSiteA, kSigTlsA, sizeof(kSigTlsA)) == 0 &&
           std::memcmp(base + kRvaTlsErrSiteB, kSigTlsB, sizeof(kSigTlsB)) == 0 &&
           std::memcmp(base + kRvaTlsErrSiteC, kSigTlsB, sizeof(kSigTlsB)) == 0;
}

bool capture_game_norm() noexcept {
    char exe_utf8[kMaxRootPath]{};
    wchar_t exe_w[kMaxRootPath]{};
    const DWORD wn = GetModuleFileNameW(nullptr, exe_w, static_cast<DWORD>(kMaxRootPath));
    if (wn == 0u || wn >= kMaxRootPath) return false;
    const int un = WideCharToMultiByte(CP_UTF8, 0, exe_w, static_cast<int>(wn),
                                       exe_utf8, static_cast<int>(kMaxRootPath - 1u),
                                       nullptr, nullptr);
    if (un <= 0) return false;
    exe_utf8[un] = '\0';
    char norm[kMaxRootPath]{};
    if (!normalize_root_path(exe_utf8, norm, sizeof(norm))) return false;
    // Strip /binaries/victoria3.exe -> <game>
    char* slash = std::strrchr(norm, '/');
    if (!slash) return false;
    *slash = '\0';
    slash = std::strrchr(norm, '/');
    if (!slash || std::strcmp(slash + 1u, "binaries") != 0) return false;
    *slash = '\0';
    if (norm[0] == '\0') return false;
    std::strcpy(g_game_norm, norm);
    return true;
}

bool wide_ascii_to_utf8(const wchar_t* ws, char* out, std::size_t cap) noexcept {
    std::size_t n = 0;
    for (; ws[n] != L'\0'; ++n) {
        if (n + 1u >= cap || ws[n] < 0x20 || ws[n] >= 0x80) return false;
        out[n] = static_cast<char>(ws[n]);
    }
    out[n] = '\0';
    return true;
}

bool enum_dir_recursive(const wchar_t* abs_dir, const char* rel_prefix,
                        std::size_t rel_len, RootHashSet& out, int depth) noexcept {
    if (depth > 32) return false;
    wchar_t pattern[1024]{};
    const std::size_t dir_len = std::wcslen(abs_dir);
    if (dir_len + 3u >= 1024u) return false;
    std::memcpy(pattern, abs_dir, dir_len * sizeof(wchar_t));
    std::size_t p = dir_len;
    if (p > 0u && pattern[p - 1u] != L'\\' && pattern[p - 1u] != L'/') {
        pattern[p++] = L'\\';
    }
    pattern[p++] = L'*';
    pattern[p] = L'\0';

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW(pattern, FindExInfoBasic, &fd,
                                FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        // A vanished directory would leave a partial index for the entire root.
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }

    bool ok = true;
    do {
        const wchar_t* name = fd.cFileName;
        if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) {
            continue;
        }
        // Reject any reparse point (symlink/junction) inside an immutable root.
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
            ok = false;
            break;
        }

        char child_ascii[kMaxRelPath]{};
        if (!wide_ascii_to_utf8(name, child_ascii, sizeof(child_ascii))) {
            // Non-ASCII names are never predicted by normalize_and_hash; skip safely.
            continue;
        }
        char rel[kMaxRelPath]{};
        std::size_t cur_len = 0;
        if (rel_len > 0u) {
            if (rel_len + 1u >= sizeof(rel)) {
                ok = false;
                break;
            }
            std::memcpy(rel, rel_prefix, rel_len);
            rel[rel_len] = '/';
            cur_len = rel_len + 1u;
        }
        const std::size_t clen = std::strlen(child_ascii);
        if (cur_len + clen >= sizeof(rel)) {
            ok = false;
            break;
        }
        std::memcpy(rel + cur_len, child_ascii, clen + 1u);
        cur_len += clen;

        std::uint64_t key_hash = 0;
        if (normalize_and_hash(rel, key_hash) > 0) {
            if (!out.push(key_hash)) {
                ok = false;
                break;
            }
        }

        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            wchar_t child_abs[1024]{};
            const std::size_t wlen = std::wcslen(name);
            if (p + wlen >= 1024u) {
                ok = false;
                break;
            }
            std::memcpy(child_abs, pattern, (p - 1u) * sizeof(wchar_t));
            std::memcpy(child_abs + (p - 1u), name, (wlen + 1u) * sizeof(wchar_t));
            if (!enum_dir_recursive(child_abs, rel, cur_len, out, depth + 1)) {
                ok = false;
                break;
            }
        }
    } while (FindNextFileW(h, &fd) != 0);

    const DWORD last = GetLastError();
    FindClose(h);
    if (ok && last != ERROR_NO_MORE_FILES) ok = false;
    return ok;
}

bool build_root_index(RootEntry& entry) noexcept {
    wchar_t root_w[kMaxRootPath]{};
    const int wn = MultiByteToWideChar(CP_UTF8, 0, entry.opaque_raw, -1,
                                       root_w, static_cast<int>(kMaxRootPath));
    if (wn <= 1) return false;
    const DWORD attrs = GetFileAttributesW(root_w);
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        return false;
    }
    if (!enum_dir_recursive(root_w, "", 0u, entry.keys, 0)) {
        entry.keys.release();
        return false;
    }
    return entry.keys.finalize();
}

inline std::size_t ptr_hint_slot(const void* p) noexcept {
    std::uintptr_t v = reinterpret_cast<std::uintptr_t>(p);
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    return static_cast<std::size_t>(v) & (kPtrHintSlots - 1u);
}

const RootEntry* get_or_build_root(const char* opaque) noexcept {
    if (!opaque || opaque[0] == '\0') return nullptr;
    const std::size_t hint_idx = ptr_hint_slot(opaque);
    const RootEntry* hinted = g_ptr_hint[hint_idx].load(std::memory_order_acquire);
    if (hinted && opaque_matches(hinted->opaque_raw, opaque)) {
        return hinted;
    }

    if (std::strlen(opaque) >= kMaxRootPath) return nullptr;

    AcquireSRWLockExclusive(&g_lock);
    for (std::size_t i = 0; i < g_num_roots; ++i) {
        RootEntry* const e = g_roots[i];
        if (opaque_matches(e->opaque_raw, opaque)) {
            const auto st = static_cast<RootStatus>(e->status.load(std::memory_order_acquire));
            if (st == RootStatus::ready || st == RootStatus::not_indexable) {
                g_ptr_hint[hint_idx].store(e, std::memory_order_release);
            }
            ReleaseSRWLockExclusive(&g_lock);
            return e;
        }
    }
    if (g_num_roots >= kMaxRoots) {
        ReleaseSRWLockExclusive(&g_lock);
        return nullptr;
    }
    RootEntry* const entry = new (std::nothrow) RootEntry();
    if (!entry) {
        ReleaseSRWLockExclusive(&g_lock);
        return nullptr;
    }
    std::strcpy(entry->opaque_raw, opaque);
    const bool norm_ok = normalize_root_path(opaque, entry->root_norm, sizeof(entry->root_norm));
    entry->cls = norm_ok ? classify_normalized_root(entry->root_norm, g_game_norm) : RootClass::other;
    const bool indexable = norm_ok && (entry->cls != RootClass::other);
    entry->status.store(static_cast<std::uint8_t>(indexable ? RootStatus::building : RootStatus::not_indexable),
                        std::memory_order_relaxed);
    g_roots[g_num_roots++] = entry;
    if (!indexable) {
        g_roots_skipped.fetch_add(1u, std::memory_order_relaxed);
        g_ptr_hint[hint_idx].store(entry, std::memory_order_release);
        ReleaseSRWLockExclusive(&g_lock);
        return entry;
    }
    ReleaseSRWLockExclusive(&g_lock);

    // Build index outside lock so concurrent threads fall through natively without blocking.
    if (build_root_index(*entry)) {
        g_keys_total.fetch_add(entry->keys.size(), std::memory_order_relaxed);
        g_roots_indexed.fetch_add(1u, std::memory_order_relaxed);
        entry->status.store(static_cast<std::uint8_t>(RootStatus::ready), std::memory_order_release);
    } else {
        g_roots_skipped.fetch_add(1u, std::memory_order_relaxed);
        entry->status.store(static_cast<std::uint8_t>(RootStatus::not_indexable), std::memory_order_release);
    }
    g_ptr_hint[hint_idx].store(entry, std::memory_order_release);
    return entry;
}

enum class ProbeDecision : std::uint8_t {
    pass = 0,
    fast_skip = 1,
    verify_miss = 2,
};

// Single-pass lookup + decision (zero duplicate hash/search in measure mode).
ProbeDecision probe_decision(void* opaque_raw, const char* fname) noexcept {
    if (g_mode == Mode::off || g_canary.is_tripped() || !opaque_raw || !fname) {
        return ProbeDecision::pass;
    }
    const RootEntry* const entry = get_or_build_root(static_cast<const char*>(opaque_raw));
    if (!entry ||
        static_cast<RootStatus>(entry->status.load(std::memory_order_acquire)) != RootStatus::ready) {
        return ProbeDecision::pass;
    }
    g_probes.fetch_add(1u, std::memory_order_relaxed);
    std::uint64_t key_hash = 0;
    if (normalize_and_hash(fname, key_hash) < 0) {
        g_unsafe_paths.fetch_add(1u, std::memory_order_relaxed);
        return ProbeDecision::pass;
    }
    if (entry->keys.contains(key_hash) || !entry->keys.current()) return ProbeDecision::pass;

    g_pred_misses.fetch_add(1u, std::memory_order_relaxed);
    if (g_mode == Mode::on) {
        return g_canary.should_verify() ? ProbeDecision::verify_miss : ProbeDecision::fast_skip;
    }
    return ProbeDecision::verify_miss;
}

int WINAPI on_stat(void* opaque, const char* fname, void* statbuf) {
    switch (probe_decision(opaque, fname)) {
    case ProbeDecision::fast_skip:
        if (!set_physfs_not_found()) break;
        g_fast_skips.fetch_add(1u, std::memory_order_relaxed);
        return 0;
    case ProbeDecision::verify_miss: {
        const int real_rc = orig_stat(opaque, fname, statbuf);
        g_canary.record_verify(real_rc != 0);
        return real_rc;
    }
    case ProbeDecision::pass:
        break;
    }
    return orig_stat(opaque, fname, statbuf);
}

void* WINAPI on_open_impl(void* opaque, const char* fname, int mode) {
    if (mode != 'r') return orig_open_impl(opaque, fname, mode);
    switch (probe_decision(opaque, fname)) {
    case ProbeDecision::fast_skip:
        if (!set_physfs_not_found()) break;
        g_fast_skips.fetch_add(1u, std::memory_order_relaxed);
        return nullptr;
    case ProbeDecision::verify_miss: {
        void* const real_io = orig_open_impl(opaque, fname, mode);
        g_canary.record_verify(real_io != nullptr);
        return real_io;
    }
    case ProbeDecision::pass:
        break;
    }
    return orig_open_impl(opaque, fname, mode);
}

} // namespace

bool prepare(unsigned char* base, bool enable) noexcept {
    g_mode = Mode::off;
    g_hooks_installed = false;
    orig_stat = nullptr;
    orig_open_impl = nullptr;
    g_canary.reset();
    g_roots_indexed.store(0u, std::memory_order_relaxed);
    g_roots_skipped.store(0u, std::memory_order_relaxed);
    g_keys_total.store(0u, std::memory_order_relaxed);
    g_probes.store(0u, std::memory_order_relaxed);
    g_pred_misses.store(0u, std::memory_order_relaxed);
    g_fast_skips.store(0u, std::memory_order_relaxed);
    g_unsafe_paths.store(0u, std::memory_order_relaxed);

    if (!enable || !base) return true;

    char env_buf[32]{};
    if (read_env("V3PERF_VFS_NEG_CACHE", env_buf, sizeof(env_buf)) &&
        !parse_enabled_env(env_buf)) {
        return true;
    }
    Mode requested = Mode::on;
    if (read_env("V3PERF_VFS_NEG_CACHE_MODE", env_buf, sizeof(env_buf))) {
        requested = parse_mode_env(env_buf);
    }
    if (requested == Mode::off) return true;

    if (!capture_game_norm() || !verify_signatures(base)) return true;

    if (MH_CreateHook(base + kRvaDirStat,
                      reinterpret_cast<void*>(&on_stat),
                      reinterpret_cast<void**>(&orig_stat)) != MH_OK) {
        orig_stat = nullptr;
        return true;
    }
    if (MH_CreateHook(base + kRvaDirOpenReadImpl,
                      reinterpret_cast<void*>(&on_open_impl),
                      reinterpret_cast<void**>(&orig_open_impl)) != MH_OK) {
        MH_RemoveHook(base + kRvaDirStat);
        orig_stat = nullptr;
        orig_open_impl = nullptr;
        return true;
    }
    g_mode = requested;
    g_hooks_installed = true;
    return true;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!g_hooks_installed && g_mode == Mode::off) return 0;
    return format_summary(
        buf, cap,
        g_mode,
        g_canary.is_tripped() ? 1u : 0u,
        g_roots_indexed.load(std::memory_order_relaxed),
        g_roots_skipped.load(std::memory_order_relaxed),
        g_keys_total.load(std::memory_order_relaxed),
        g_probes.load(std::memory_order_relaxed),
        g_pred_misses.load(std::memory_order_relaxed),
        g_fast_skips.load(std::memory_order_relaxed),
        g_unsafe_paths.load(std::memory_order_relaxed),
        g_canary.checked_total.load(std::memory_order_relaxed),
        g_canary.mismatches.load(std::memory_order_relaxed));
}

} // namespace v3::vfs_neg_cache
