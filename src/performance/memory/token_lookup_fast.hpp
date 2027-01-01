#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace v3::token_lookup_fast {

// Victoria 3 Steam Win64 1.15.3 RVAs (ImageBase 0x140000000).
inline constexpr std::uintptr_t kRvaTokenGetString = 0x3e44d90u;
inline constexpr std::uintptr_t kRvaWriteIndent = 0x3e4ae80u;
inline constexpr std::uintptr_t kRvaWriteToken = 0x3e4b180u;  // Owned by oos_checksum_fast; never double-hooked.
inline constexpr std::uintptr_t kRvaRegistryPtr = 0x5c72830u;
inline constexpr std::uintptr_t kRvaDefaultString = 0x545b9a0u;

// Dynamic token registry offsets (1.15.3 verified on 0x3e44d90, 0x3e4ae80, 0x3e44470, 0x3e4b180).
inline constexpr std::size_t kRegLockOff = 0x00u;
inline constexpr std::size_t kRegSlotsPtrOff = 0x48u;
inline constexpr std::size_t kRegSizeOff = 0x54u;
inline constexpr std::size_t kRegStaticCountOff = 0x60u;

// CWriter offsets (1.15.3 verified on 0x3e4ae80, 0x3e4b180).
inline constexpr std::size_t kWriterStreamOff = 0x08u;
inline constexpr std::size_t kWriterIndentOff = 0x10u;
inline constexpr std::size_t kWriterBinaryFlagOff = 0x14u;
inline constexpr std::size_t kStreamWriteSliceVtblOff = 0x38u;
inline constexpr std::size_t kStreamWriteBytesVtblOff = 0x50u;

// MSVC x64 std::string layout (32 bytes, SSO capacity 15).
inline constexpr std::size_t kMsvcStringSizeOff = 0x10u;
inline constexpr std::size_t kMsvcStringCapOff = 0x18u;
inline constexpr std::size_t kMsvcStringSsoMax = 15u;

// Indent token ID (tab) and chunk width in 0x3e4ae80.
inline constexpr std::int32_t kIndentTokenId = 17;
inline constexpr std::int32_t kIndentChunkMax = 64;
inline constexpr std::uint16_t kBinaryStringTag = 0x0017u;

// 2-level lock-free chunked side cache: 512 chunks * 256 slots = 131,072 tokens, 4 KiB static BSS.
inline constexpr std::size_t kChunkShift = 8u;
inline constexpr std::size_t kChunkSize = std::size_t{1} << kChunkShift;
inline constexpr std::size_t kChunkMask = kChunkSize - 1u;
inline constexpr std::size_t kMaxChunks = 512u;
inline constexpr std::int32_t kMaxCachedTokens = static_cast<std::int32_t>(kMaxChunks * kChunkSize);

// Exact 24-byte prologues (each verified unique cnt=1 in 1.15.3 .text).
inline constexpr unsigned char kSigTokenGetString[24] = {
    0x48, 0x8b, 0x15, 0x99, 0xda, 0xe2, 0x01, 0xb8,
    0x02, 0x00, 0x00, 0x00, 0xf0, 0x0f, 0xc1, 0x02,
    0xa8, 0x01, 0x74, 0x21, 0xf0, 0x83, 0x02, 0xfe,
};
inline constexpr unsigned char kSigWriteIndent[24] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x48, 0x08, 0x48,
    0x81, 0xec, 0xb8, 0x00, 0x00, 0x00, 0x80, 0x79,
    0x14, 0x00, 0x4c, 0x8b, 0xc1, 0x0f, 0x85, 0xaf,
};

// Cross-check offsets inside 0x3e44d90 (TokenGetString) and 0x3e4ae80 (WriteIndent).
inline constexpr std::size_t kTokGlobalDispOff = 0x03u;
inline constexpr std::size_t kTokDefaultDispOff = 0x5au;
inline constexpr std::size_t kIndGlobalDispOff = 0x3du;
inline constexpr std::size_t kIndDefaultDispOff = 0x9au;
inline constexpr std::size_t kIndVtblSlotOff = 0x137u;
inline constexpr unsigned char kIndVtblSlotBytes[4] = {0x4c, 0x8b, 0x40, 0x38};

// String slice passed by pointer to IFile/stream vtable slot +0x38 (16 bytes).
struct StreamSlice {
    const char* data;
    std::uint32_t size;
    std::uint8_t is_null;
    std::uint8_t pad[3];
};
static_assert(sizeof(StreamSlice) == 16u);

using StreamWriteSliceFn = void (*)(void* stream, const StreamSlice* slice);
using StreamWriteBytesFn = void (*)(void* stream, const void* data, std::uint32_t size);

inline bool parse_env_enabled(const wchar_t* value) noexcept {
    if (!value || !value[0]) return true;
    auto eq_ci = [](const wchar_t* a, const wchar_t* b) noexcept {
        for (; *a && *b; ++a, ++b) {
            const wchar_t ca = (*a >= L'A' && *a <= L'Z') ? static_cast<wchar_t>(*a + 32) : *a;
            const wchar_t cb = (*b >= L'A' && *b <= L'Z') ? static_cast<wchar_t>(*b + 32) : *b;
            if (ca != cb) return false;
        }
        return *a == L'\0' && *b == L'\0';
    };
    if (eq_ci(value, L"0") || eq_ci(value, L"off") || eq_ci(value, L"false")) return false;
    return true;
}

inline std::uintptr_t resolve_rip_target(const unsigned char* fn, std::size_t disp_off) noexcept {
    std::int32_t disp = 0;
    std::memcpy(&disp, fn + disp_off, sizeof(disp));
    return reinterpret_cast<std::uintptr_t>(fn + disp_off + 4u) + static_cast<std::intptr_t>(disp);
}

inline bool verify_anchors(const unsigned char* base) noexcept {
    if (!base) return false;
    const unsigned char* tok_fn = base + kRvaTokenGetString;
    const unsigned char* ind_fn = base + kRvaWriteIndent;
    if (std::memcmp(tok_fn, kSigTokenGetString, sizeof(kSigTokenGetString)) != 0) return false;
    if (std::memcmp(ind_fn, kSigWriteIndent, sizeof(kSigWriteIndent)) != 0) return false;
    const std::uintptr_t expected_reg = reinterpret_cast<std::uintptr_t>(base + kRvaRegistryPtr);
    const std::uintptr_t expected_def = reinterpret_cast<std::uintptr_t>(base + kRvaDefaultString);
    if (resolve_rip_target(tok_fn, kTokGlobalDispOff) != expected_reg) return false;
    if (resolve_rip_target(tok_fn, kTokDefaultDispOff) != expected_def) return false;
    if (resolve_rip_target(ind_fn, kIndGlobalDispOff) != expected_reg) return false;
    if (resolve_rip_target(ind_fn, kIndDefaultDispOff) != expected_def) return false;
    if (std::memcmp(ind_fn + kIndVtblSlotOff, kIndVtblSlotBytes, sizeof(kIndVtblSlotBytes)) != 0) {
        return false;
    }
    return true;
}

inline bool read_msvc_string_view(const void* msvc_str, const char*& out_ptr, std::uint32_t& out_len) noexcept {
    if (!msvc_str) return false;
    const auto* raw = static_cast<const unsigned char*>(msvc_str);
    std::uint64_t size = 0;
    std::uint64_t cap = 0;
    std::memcpy(&size, raw + kMsvcStringSizeOff, sizeof(size));
    std::memcpy(&cap, raw + kMsvcStringCapOff, sizeof(cap));
    if (size > 0xffffu || cap < size) return false;
    const char* ptr = nullptr;
    if (cap <= kMsvcStringSsoMax) {
        ptr = reinterpret_cast<const char*>(raw);
    } else {
        std::memcpy(&ptr, raw, sizeof(ptr));
        if (!ptr) return false;
    }
    out_ptr = ptr;
    out_len = static_cast<std::uint32_t>(size);
    return true;
}

// Lock-free 2-level append-only side cache for token id -> const std::string*.
// Invariant (verified on 1.15.3 0x3e44470): registry slots are append-only and never overwritten
// or freed before process teardown. During vector growth, reg->size is temporarily zeroed.
// We NEVER dereference reg->slots without holding the engine spin lock, avoiding any UAF on growth;
// instead we store already-resolved immutable std::string* pointers in our own chunked array and
// gate every hit on `0 <= id < atomic_load(reg->size)`.
struct TokenSideCache {
    struct Chunk {
        std::atomic<const void*> slots[kChunkSize];
    };

    using AllocChunkFn = Chunk* (*)() noexcept;
    using FreeChunkFn = void (*)(Chunk*) noexcept;

    std::atomic<Chunk*> chunks[kMaxChunks]{};
    std::atomic<bool> tripped{false};
    std::atomic<bool> exiting{false};
    const void* default_str{nullptr};
    const unsigned char* const* reg_ptr_slot{nullptr};
    AllocChunkFn alloc_chunk{nullptr};
    FreeChunkFn free_chunk{nullptr};

    void init(const unsigned char* const* reg_slot,
              const void* def_str,
              AllocChunkFn alloc_fn,
              FreeChunkFn free_fn) noexcept {
        reg_ptr_slot = reg_slot;
        default_str = def_str;
        alloc_chunk = alloc_fn;
        free_chunk = free_fn;
        tripped.store(false, std::memory_order_release);
        exiting.store(false, std::memory_order_release);
    }

    // Test-only teardown (never called while reader threads are live in production).
    void reset_for_test() noexcept {
        exiting.store(true, std::memory_order_release);
        for (std::size_t i = 0; i < kMaxChunks; ++i) {
            Chunk* c = chunks[i].exchange(nullptr, std::memory_order_acq_rel);
            if (c && free_chunk) free_chunk(c);
        }
        tripped.store(false, std::memory_order_release);
        exiting.store(false, std::memory_order_release);
    }

    const unsigned char* load_registry() const noexcept {
        if (!reg_ptr_slot) return nullptr;
        return __atomic_load_n(reg_ptr_slot, __ATOMIC_ACQUIRE);
    }

    std::int32_t load_live_size(const unsigned char* reg) const noexcept {
        if (!reg) return 0;
        return __atomic_load_n(reinterpret_cast<const std::int32_t*>(reg + kRegSizeOff),
                               __ATOMIC_ACQUIRE);
    }

    std::int32_t load_static_count(const unsigned char* reg) const noexcept {
        if (!reg) return 0;
        return __atomic_load_n(reinterpret_cast<const std::int32_t*>(reg + kRegStaticCountOff),
                               __ATOMIC_ACQUIRE);
    }

    // Pure lock-free probe. Returns cached const std::string* on hit, nullptr on miss/disabled.
    const void* try_get(std::int32_t id) const noexcept {
        if (exiting.load(std::memory_order_relaxed) || tripped.load(std::memory_order_relaxed)) {
            return nullptr;
        }
        if (id < 0 || id >= kMaxCachedTokens) return nullptr;
        const unsigned char* reg = load_registry();
        const std::int32_t sz = load_live_size(reg);
        if (sz <= 0 || id >= sz) return nullptr;
        const std::size_t ci = static_cast<std::size_t>(id) >> kChunkShift;
        const Chunk* c = chunks[ci].load(std::memory_order_acquire);
        if (!c) return nullptr;
        return c->slots[static_cast<std::size_t>(id) & kChunkMask].load(std::memory_order_acquire);
    }

    // Publish a verified non-default answer obtained from the engine's original TokenGetString.
    // Self-verifying: if a slot ever observes a different pointer, latches `tripped = true`.
    void publish(std::int32_t id, const void* ans) noexcept {
        if (!ans || ans == default_str) return;
        if (exiting.load(std::memory_order_relaxed) || tripped.load(std::memory_order_relaxed)) return;
        if (id < 0 || id >= kMaxCachedTokens) return;
        const unsigned char* reg = load_registry();
        const std::int32_t sz = load_live_size(reg);
        // Strictly reject id >= sz (including vanilla's id == sz boundary and sz == 0 during growth).
        if (sz <= 0 || id >= sz) return;

        const std::size_t ci = static_cast<std::size_t>(id) >> kChunkShift;
        Chunk* c = chunks[ci].load(std::memory_order_acquire);
        if (!c) {
            if (!alloc_chunk) return;
            Chunk* fresh = alloc_chunk();
            if (!fresh) return;
            Chunk* expected = nullptr;
            if (!chunks[ci].compare_exchange_strong(expected, fresh,
                                                    std::memory_order_release,
                                                    std::memory_order_acquire)) {
                if (free_chunk) free_chunk(fresh);
                c = expected;
            } else {
                c = fresh;
            }
            if (!c) return;
        }

        auto& slot = c->slots[static_cast<std::size_t>(id) & kChunkMask];
        const void* expected = nullptr;
        if (!slot.compare_exchange_strong(expected, ans,
                                          std::memory_order_release,
                                          std::memory_order_acquire)) {
            if (expected != ans) {
                tripped.store(true, std::memory_order_release);
            }
        }
    }

    // Lookup with engine fallback on miss. `orig_fn(id)` must call the original TokenGetString.
    template <typename OrigFn>
    const void* get_or_orig(std::int32_t id, OrigFn&& orig_fn, bool* out_hit = nullptr) noexcept {
        if (const void* cached = try_get(id)) {
            if (out_hit) *out_hit = true;
            return cached;
        }
        if (out_hit) *out_hit = false;
        const void* ans = orig_fn(id);
        if (ans) publish(id, ans);
        return ans;
    }
};

// Emulate WriteIndent (0x3e4ae80) without taking the registry spin lock.
// Returns true if handled completely (exact byte/chunk parity), false to fall back to orig.
// Intentionally NOT noexcept: invokes engine virtual stream write_fn which may throw.
inline bool write_indent_fast(void* writer,
                              const void* tok17_str,
                              StreamWriteSliceFn write_slice_override = nullptr) {
    if (!writer) return false;
    const auto* wb = static_cast<const unsigned char*>(writer);
    if (wb[kWriterBinaryFlagOff] != 0) return true;  // Binary mode is a no-op.
    std::int32_t indent = 0;
    std::memcpy(&indent, wb + kWriterIndentOff, sizeof(indent));
    if (indent <= 0) return true;  // indent <= 0 is a no-op.

    const char* tok_ptr = nullptr;
    std::uint32_t tok_len = 0;
    if (!read_msvc_string_view(tok17_str, tok_ptr, tok_len)) return false;
    // Vanilla's 0x3e4af8d loop steps `rdi` by 1 byte per copy; only 1-byte non-NUL indent tokens
    // (standard "\t") have well-defined buffer contents without trailing stack bytes.
    if (tok_len != 1u || tok_ptr[0] == '\0') return false;

    void* stream = nullptr;
    std::memcpy(&stream, wb + kWriterStreamOff, sizeof(stream));
    if (!stream) return false;

    StreamWriteSliceFn write_fn = write_slice_override;
    if (!write_fn) {
        const unsigned char* vtbl = nullptr;
        std::memcpy(&vtbl, stream, sizeof(vtbl));
        if (!vtbl) return false;
        std::memcpy(&write_fn, vtbl + kStreamWriteSliceVtblOff, sizeof(write_fn));
        if (!write_fn) return false;
    }

    const char ch = tok_ptr[0];
    if (ch == '\t') {
        static constexpr char kTabs[kIndentChunkMax + 1] =
            "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t"
            "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t"
            "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t"
            "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t";
        std::int32_t rem = indent;
        while (rem > 0) {
            const std::int32_t chunk = rem < kIndentChunkMax ? rem : kIndentChunkMax;
            StreamSlice slice{kTabs + (kIndentChunkMax - chunk), static_cast<std::uint32_t>(chunk), 0u, {0, 0, 0}};
            write_fn(stream, &slice);
            rem -= chunk;
        }
        return true;
    }

    char buf[kIndentChunkMax + 1];
    const std::int32_t fill_len = indent < kIndentChunkMax ? indent : kIndentChunkMax;
    std::memset(buf, static_cast<unsigned char>(ch), static_cast<std::size_t>(fill_len));
    buf[fill_len] = '\0';
    std::int32_t rem = indent;
    while (rem > 0) {
        const std::int32_t chunk = rem < kIndentChunkMax ? rem : kIndentChunkMax;
        buf[chunk] = '\0';
        StreamSlice slice{buf, static_cast<std::uint32_t>(chunk), 0u, {0, 0, 0}};
        write_fn(stream, &slice);
        rem -= chunk;
    }
    return true;
}

// Reusable lock-free WriteToken helper for Wave 3 oos_checksum_fast.hpp integration
// (does NOT hook 0x3e4b180 here; covers binary dynamic tokens AND text tokens with exact parity).
// Returns true if handled completely, false if caller should fall back to orig WriteToken.
// Intentionally NOT noexcept: invokes engine virtual stream methods which may throw.
inline bool write_token_dynamic_or_text_fast(void* writer,
                                             std::int32_t id,
                                             const TokenSideCache& cache,
                                             StreamWriteSliceFn write_slice_override = nullptr,
                                             StreamWriteBytesFn write_bytes_override = nullptr) {
    if (!writer) return false;
    const auto* wb = static_cast<const unsigned char*>(writer);
    void* stream = nullptr;
    std::memcpy(&stream, wb + kWriterStreamOff, sizeof(stream));
    if (!stream) return false;

    const unsigned char* vtbl = nullptr;
    if (!write_slice_override || !write_bytes_override) {
        std::memcpy(&vtbl, stream, sizeof(vtbl));
        if (!vtbl) return false;
    }

    if (wb[kWriterBinaryFlagOff] != 0) {
        // Binary mode: skip control tokens 0x10..0x12.
        if (static_cast<std::uint32_t>(id - 0x10) <= 2u) return true;
        const unsigned char* reg = cache.load_registry();
        const std::int32_t static_cnt = cache.load_static_count(reg);
        if (static_cnt <= 0) return false;
        StreamWriteBytesFn write_bytes = write_bytes_override;
        if (!write_bytes) {
            std::memcpy(&write_bytes, vtbl + kStreamWriteBytesVtblOff, sizeof(write_bytes));
            if (!write_bytes) return false;
        }
        if (id <= static_cnt) {
            const std::uint16_t id16 = static_cast<std::uint16_t>(id & 0xffff);
            write_bytes(stream, &id16, 2u);
            return true;
        }
        const void* tok_str = cache.try_get(id);
        if (!tok_str) return false;
        const char* ptr = nullptr;
        std::uint32_t len = 0;
        if (!read_msvc_string_view(tok_str, ptr, len)) return false;
        const std::uint16_t tag = kBinaryStringTag;
        const std::uint16_t len16 = static_cast<std::uint16_t>(len);
        write_bytes(stream, &tag, 2u);
        write_bytes(stream, &len16, 2u);
        write_bytes(stream, ptr, len16);
        return true;
    }

    // Text mode: look up cached token string without taking spin lock.
    const void* tok_str = cache.try_get(id);
    if (!tok_str) return false;
    const char* ptr = nullptr;
    std::uint32_t len = 0;
    if (!read_msvc_string_view(tok_str, ptr, len)) return false;
    // Match vanilla's strlen behavior: reject embedded NULs (fall back to orig).
    if (len > 0u && std::memchr(ptr, '\0', len) != nullptr) return false;
    StreamWriteSliceFn write_slice = write_slice_override;
    if (!write_slice) {
        std::memcpy(&write_slice, vtbl + kStreamWriteSliceVtblOff, sizeof(write_slice));
        if (!write_slice) return false;
    }
    StreamSlice slice{ptr, len, 0u, {0, 0, 0}};
    write_slice(stream, &slice);
    return true;
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  bool enabled, bool tok_hook, bool ind_hook, bool tripped,
                                  unsigned long long tok_hits, unsigned long long tok_misses,
                                  unsigned long long ind_hits, unsigned long long ind_fb) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[token_lookup_fast] enabled=%u tok_hook=%u ind_hook=%u tripped=%u "
        "hits=%llu misses=%llu ind_hits=%llu ind_fb=%llu\n",
        static_cast<unsigned>(enabled),
        static_cast<unsigned>(tok_hook),
        static_cast<unsigned>(ind_hook),
        static_cast<unsigned>(tripped),
        tok_hits, tok_misses, ind_hits, ind_fb);
    if (n <= 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

// Runtime lifecycle & Wave 3 reuse APIs (implemented in token_lookup_fast.cpp).
bool prepare(unsigned char* base, bool enable) noexcept;
void shutdown() noexcept;
const void* lookup_token_fast(std::int32_t id) noexcept;
const TokenSideCache* active_cache() noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::token_lookup_fast
