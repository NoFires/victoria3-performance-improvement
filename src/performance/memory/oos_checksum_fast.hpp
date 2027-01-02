#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../scheduling/mp_state.hpp"

namespace v3::oos_checksum_fast {

inline constexpr std::uintptr_t kTokenWriteRva = 0x3e4b180u;
inline constexpr std::uintptr_t kFletcherUpdateRva = 0x3de69f0u;
inline constexpr std::uintptr_t kTokenMgrPtrRva = 0x5c72830u;
inline constexpr std::size_t kTokenMgrMaxOff = 0x60u;
inline constexpr std::uintptr_t kMpRoleRva = v3::mp_state::kRvaMpRole;
inline constexpr std::uintptr_t kChecksumSinkVtblRva = 0x4b31610u;
inline constexpr std::size_t kWriterSinkOff = 0x08u;
inline constexpr std::size_t kWriterBinaryFlagOff = 0x14u;
inline constexpr std::size_t kSinkS1Off = 0x38u;
inline constexpr std::size_t kSinkS2Off = 0x3cu;
inline constexpr std::size_t kSinkWriteBytesVtblOff = 0x50u;
inline constexpr std::size_t kFletcherChunkSize = 4096u;
inline constexpr std::uint32_t kFletcherSmallLimit = 8u;

inline constexpr char kTokenWriteSig[25] =
    "\x89\x54\x24\x10\x57\x48\x83\xec\x30\x80\x79\x14\x00\x48\x8b\xf9\x0f\x84\xed\x00\x00\x00\x8d\x42";
inline constexpr char kFletcherUpdateSig[25] =
    "\x45\x33\xd2\x45\x8b\xd8\x4c\x8b\xc9\x45\x85\xc0\x74\x51\x8b\x41\x3c\x44\x8b\x41\x38\x66\x66\x66";

template <typename T>
inline T load_pod(const void* p, std::size_t off) noexcept {
    T v{};
    std::memcpy(&v, static_cast<const unsigned char*>(p) + off, sizeof(v));
    return v;
}

template <typename T>
inline void store_pod(void* p, std::size_t off, T v) noexcept {
    std::memcpy(static_cast<unsigned char*>(p) + off, &v, sizeof(v));
}

// Exact branchless fold mod 65535 preserving 0xffff for positive multiples of 65535
// (matching original `if ((int32_t)s > 0xffff) s -= 0xffff` semantics).
inline std::uint32_t fold_fletcher(std::uint32_t s) noexcept {
    s = (s & 0xffffu) + (s >> 16);
    return (s & 0xffffu) + (s >> 16);
}

inline void fletcher_update_2b(std::uint32_t& s1, std::uint32_t& s2,
                               std::uint8_t b0, std::uint8_t b1) noexcept {
    s1 += b0;
    if (s1 > 0xffffu) s1 -= 0xffffu;
    s2 += s1;
    if (s2 > 0xffffu) s2 -= 0xffffu;
    s1 += b1;
    if (s1 > 0xffffu) s1 -= 0xffffu;
    s2 += s1;
    if (s2 > 0xffffu) s2 -= 0xffffu;
}

// Out-of-line chunked loop for payloads > 8 B with 3 register args so the common
// len <= 8 B path keeps a zero-frame leaf shape with a sibling tail-call.
[[gnu::noinline]] inline void fletcher_update_large(unsigned char* sink,
                                                    const unsigned char* data,
                                                    std::uint32_t len) noexcept {
    std::uint32_t s1 = load_pod<std::uint32_t>(sink, kSinkS1Off);
    std::uint32_t s2 = load_pod<std::uint32_t>(sink, kSinkS2Off);
    // Bound each chunk to <= 4096 B: max s1 <= 1,110,015 and
    // max s2 <= 65535 + 4096*65535 + 255*4096*4097/2 = 2,408,114,175 < 2^32.
    std::size_t off = 0;
    while (off < len) {
        const std::size_t rem = len - off;
        const std::size_t chunk = rem < kFletcherChunkSize ? rem : kFletcherChunkSize;
        for (std::size_t i = 0; i < chunk; ++i) {
            s1 += data[off + i];
            s2 += s1;
        }
        s1 = fold_fletcher(s1);
        s2 = fold_fletcher(s2);
        off += chunk;
    }
    store_pod<std::uint32_t>(sink, kSinkS1Off, s1);
    store_pod<std::uint32_t>(sink, kSinkS2Off, s2);
}

// Returns false when inputs are null or initial (s1 | s2) exceeds 0xffff so the
// caller falls back to the native function. Assumes non-overlapping data and sink.
inline bool fletcher_update_chunked(unsigned char* sink,
                                    const unsigned char* data,
                                    std::uint32_t len) noexcept {
    if (len == 0) return true;
    if (!sink || !data) return false;
    std::uint32_t s1 = load_pod<std::uint32_t>(sink, kSinkS1Off);
    std::uint32_t s2 = load_pod<std::uint32_t>(sink, kSinkS2Off);
    if ((s1 | s2) > 0xffffu) return false;
    if (len <= kFletcherSmallLimit) {
        // Max s1 <= 67,575 and max s2 <= 598,995 < 2^32 for len <= 8.
        for (std::uint32_t i = 0; i < len; ++i) {
            s1 += data[i];
            s2 += s1;
        }
        store_pod<std::uint32_t>(sink, kSinkS1Off, fold_fletcher(s1));
        store_pod<std::uint32_t>(sink, kSinkS2Off, fold_fletcher(s2));
        return true;
    }
    fletcher_update_large(sink, data, len);
    return true;
}

inline bool parse_env_enabled(const wchar_t* value) noexcept {
    if (!value || !value[0]) return true;
    return !(value[0] == L'0' && value[1] == L'\0');
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  bool enabled, bool tok_hook, bool fl_hook) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[diag_oos_fast] enabled=%u tok_hook=%u fl_hook=%u\n",
        static_cast<unsigned>(enabled),
        static_cast<unsigned>(tok_hook),
        static_cast<unsigned>(fl_hook));
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

inline const unsigned char* g_image{nullptr};
inline std::atomic<bool> g_enabled{false};
inline std::atomic<bool> g_tok_hooked{false};
inline std::atomic<bool> g_fl_hooked{false};

template <typename OrigFn>
[[gnu::noinline]] inline std::uintptr_t cold_token_fallback(
    const void* w, std::uint32_t id, OrigFn orig) noexcept {
    return orig(w, id);
}

// Exactly 4 register parameters on Windows x64 so the caller can sibling tail-call
// without allocating a stack frame.
template <typename OrigFn>
[[gnu::noinline]] inline std::uintptr_t cold_token_vcall(
    const void* w, std::uint32_t id, unsigned char* sink, OrigFn orig) noexcept {
    const auto* vtbl = load_pod<const unsigned char*>(sink, 0);
    if (!vtbl) return orig(w, id);
    using WriteBytesFn = std::uintptr_t (*)(unsigned char*, const void*, std::uint32_t);
    const auto write_bytes = load_pod<WriteBytesFn>(vtbl, kSinkWriteBytesVtblOff);
    if (!write_bytes) return orig(w, id);
    const std::uint16_t id16 = static_cast<std::uint16_t>(id & 0xffffu);
    return write_bytes(sink, &id16, 2u);
}

// Lock-free token write fast path matching victoria3.exe 1.15.3 0x3e4b180..0x3e4b282.
// [0x5c72830] and [mgr+0x60] are written once during startup / TokenManager construction.
// No TLS or per-call counters in any build configuration (Release and V3_PROFILE emit
// identical hot-path instructions).
template <typename OrigFn>
inline std::uintptr_t write_token_fast_with_base(const unsigned char* base,
                                                 const void* w,
                                                 std::uint32_t id,
                                                 OrigFn orig) noexcept {
    if (!base || !w) return cold_token_fallback(w, id, orig);
    if (v3::mp_state::role_relaxed(base) > 2u) {
        return cold_token_fallback(w, id, orig);
    }
    const auto* wb = static_cast<const unsigned char*>(w);
    if (wb[kWriterBinaryFlagOff] == 0) {
        return cold_token_fallback(w, id, orig);
    }
    if ((id - 0x10u) <= 2u) {
        return 0;
    }
    const auto* mgr = __atomic_load_n(
        reinterpret_cast<const unsigned char* const*>(base + kTokenMgrPtrRva),
        __ATOMIC_RELAXED);
    if (!mgr) {
        return cold_token_fallback(w, id, orig);
    }
    const std::int32_t max_token = __atomic_load_n(
        reinterpret_cast<const std::int32_t*>(mgr + kTokenMgrMaxOff),
        __ATOMIC_RELAXED);
    // Match original signed comparison: `cmp edx, ecx; jle 0x3e4b268`.
    if (static_cast<std::int32_t>(id) > max_token) {
        return cold_token_fallback(w, id, orig);
    }
    auto* sink = load_pod<unsigned char*>(wb, kWriterSinkOff);
    if (!sink) {
        return cold_token_fallback(w, id, orig);
    }
    const auto* vtbl = load_pod<const unsigned char*>(sink, 0);
    if (!vtbl) {
        return cold_token_fallback(w, id, orig);
    }
    if (vtbl == base + kChecksumSinkVtblRva) {
        std::uint32_t s1 = load_pod<std::uint32_t>(sink, kSinkS1Off);
        std::uint32_t s2 = load_pod<std::uint32_t>(sink, kSinkS2Off);
        if ((s1 | s2) <= 0xffffu) {
            fletcher_update_2b(s1, s2,
                               static_cast<std::uint8_t>(id & 0xffu),
                               static_cast<std::uint8_t>((id >> 8) & 0xffu));
            store_pod<std::uint32_t>(sink, kSinkS1Off, s1);
            store_pod<std::uint32_t>(sink, kSinkS2Off, s2);
            return 0;
        }
    }
    return cold_token_vcall(w, id, sink, orig);
}

template <typename OrigFn>
inline std::uintptr_t write_token_fast(const void* w,
                                       std::uint32_t id,
                                       OrigFn orig) noexcept {
    if (!g_enabled.load(std::memory_order_acquire)) {
        return cold_token_fallback(w, id, orig);
    }
    return write_token_fast_with_base(g_image, w, id, orig);
}

bool prepare(unsigned char* base, bool enabled, bool skip_token_hook = false) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::oos_checksum_fast
