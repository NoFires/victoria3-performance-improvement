#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "oos_checksum_fast.hpp"

namespace v3::oos_checksum_fast {
namespace {

using TokenWriteFn = std::uintptr_t (WINAPI*)(const void*, std::uint32_t);
using FletcherUpdateFn = void (WINAPI*)(unsigned char*, const unsigned char*, std::uint32_t);

TokenWriteFn orig_token_write = nullptr;
FletcherUpdateFn orig_fletcher_update = nullptr;

bool env_flag_enabled(const wchar_t* name) noexcept {
    wchar_t buf[16]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, 16);
    if (n == 0 || n >= 16) return true;
    return parse_env_enabled(buf);
}

[[gnu::noinline]] void cold_fletcher_fallback(unsigned char* sink,
                                               const unsigned char* data,
                                               std::uint32_t len) noexcept {
    orig_fletcher_update(sink, data, len);
}

std::uintptr_t WINAPI hook_token_write(const void* w, std::uint32_t id) {
    return write_token_fast(w, id, orig_token_write);
}

void WINAPI hook_fletcher_update(unsigned char* sink,
                                 const unsigned char* data,
                                 std::uint32_t len) {
    if (len == 0) return;
    if (!g_enabled.load(std::memory_order_acquire) || !sink || !data ||
        __atomic_load_n(g_image + kMpRoleRva, __ATOMIC_RELAXED) > 2u) {
        cold_fletcher_fallback(sink, data, len);
        return;
    }
    std::uint32_t s1 = load_pod<std::uint32_t>(sink, kSinkS1Off);
    std::uint32_t s2 = load_pod<std::uint32_t>(sink, kSinkS2Off);
    if ((s1 | s2) > 0xffffu) {
        cold_fletcher_fallback(sink, data, len);
        return;
    }
    if (len <= kFletcherSmallLimit) {
        for (std::uint32_t i = 0; i < len; ++i) {
            s1 += data[i];
            s2 += s1;
        }
        store_pod<std::uint32_t>(sink, kSinkS1Off, fold_fletcher(s1));
        store_pod<std::uint32_t>(sink, kSinkS2Off, fold_fletcher(s2));
        return;
    }
    fletcher_update_large(sink, data, len);
}

} // namespace

bool prepare(unsigned char* base, bool enabled, bool skip_token_hook) noexcept {
    g_enabled.store(false, std::memory_order_release);
    g_tok_hooked.store(false, std::memory_order_release);
    g_fl_hooked.store(false, std::memory_order_release);
    if (!enabled || !base || !env_flag_enabled(L"V3PERF_OOS_CHECKSUM_FAST")) return true;
    const bool hook_fletcher = env_flag_enabled(L"V3PERF_OOS_FLETCHER");
    if (std::memcmp(base + kTokenWriteRva, kTokenWriteSig, 24) != 0 ||
        (hook_fletcher && std::memcmp(base + kFletcherUpdateRva, kFletcherUpdateSig, 24) != 0)) {
        return true;
    }
    g_image = base;
    if (!skip_token_hook) {
        if (MH_CreateHook(base + kTokenWriteRva,
                          reinterpret_cast<void*>(hook_token_write),
                          reinterpret_cast<void**>(&orig_token_write)) != MH_OK) {
            return false;
        }
    }
    if (hook_fletcher) {
        if (MH_CreateHook(base + kFletcherUpdateRva,
                          reinterpret_cast<void*>(hook_fletcher_update),
                          reinterpret_cast<void**>(&orig_fletcher_update)) != MH_OK) {
            if (!skip_token_hook) {
                MH_RemoveHook(base + kTokenWriteRva);
            }
            return false;
        }
    }
    g_tok_hooked.store(!skip_token_hook, std::memory_order_release);
    g_fl_hooked.store(hook_fletcher, std::memory_order_release);
    g_enabled.store(true, std::memory_order_release);
    return true;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
#ifdef V3_PROFILE
    if (!buf || !cap) return 0;
    const bool en = g_enabled.load(std::memory_order_acquire);
    if (!en) return 0;
    return format_summary(buf, cap, en,
                          g_tok_hooked.load(std::memory_order_relaxed),
                          g_fl_hooked.load(std::memory_order_relaxed));
#else
    (void)buf;
    (void)cap;
    return 0;
#endif
}

} // namespace v3::oos_checksum_fast
