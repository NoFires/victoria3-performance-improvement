#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>

#include "token_lookup_fast.hpp"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace v3::token_lookup_fast;

// Synthetic MSVC x64 std::string (32 bytes, SSO <= 15).
struct FakeMsvcString {
    union {
        char buf[16];
        char* heap_ptr;
    } storage{};
    std::uint64_t size{0};
    std::uint64_t cap{15};

    FakeMsvcString() = default;
    explicit FakeMsvcString(const char* s) { assign(s); }
    ~FakeMsvcString() {
        if (cap > 15u && storage.heap_ptr) {
            std::free(storage.heap_ptr);
            storage.heap_ptr = nullptr;
        }
    }
    FakeMsvcString(const FakeMsvcString&) = delete;
    FakeMsvcString& operator=(const FakeMsvcString&) = delete;

    void assign(const char* s) {
        if (cap > 15u && storage.heap_ptr) {
            std::free(storage.heap_ptr);
            storage.heap_ptr = nullptr;
        }
        const std::size_t n = std::strlen(s);
        size = n;
        if (n <= 15u) {
            cap = 15u;
            std::memset(storage.buf, 0, sizeof(storage.buf));
            std::memcpy(storage.buf, s, n + 1u);
        } else {
            cap = n;
            storage.heap_ptr = static_cast<char*>(std::malloc(n + 1u));
            assert(storage.heap_ptr != nullptr);
            std::memcpy(storage.heap_ptr, s, n + 1u);
        }
    }

    const char* c_str() const noexcept {
        return cap <= 15u ? storage.buf : storage.heap_ptr;
    }
};
static_assert(sizeof(FakeMsvcString) == 32u);
static_assert(offsetof(FakeMsvcString, size) == kMsvcStringSizeOff);
static_assert(offsetof(FakeMsvcString, cap) == kMsvcStringCapOff);

// Synthetic engine DynamicTokenRegistry matching 1.15.3 offsets (+0x00 lock, +0x48 slots, +0x54 size, +0x60 static_cnt).
struct alignas(64) FakeRegistry {
    std::atomic<std::uint32_t> rw_lock{0};  // bit0=writer, +2=reader
    unsigned char pad0[0x44]{};
    FakeMsvcString** slots{nullptr};        // +0x48
    std::int32_t cap{0};                    // +0x50
    std::int32_t size{0};                   // +0x54
    unsigned char pad1[0x08]{};
    std::int32_t static_count{0};           // +0x60
    unsigned char pad2[0x1c]{};

    std::vector<std::unique_ptr<FakeMsvcString>> owned;
    std::vector<FakeMsvcString**> retired_arrays;
    FakeMsvcString default_str{"<default>"};

    FakeRegistry() = default;
    ~FakeRegistry() {
        std::free(slots);
        for (auto* a : retired_arrays) std::free(a);
    }

    void lock_read() noexcept {
        for (;;) {
            std::uint32_t prev = rw_lock.fetch_add(2u, std::memory_order_acquire);
            if ((prev & 1u) == 0u) return;
            rw_lock.fetch_sub(2u, std::memory_order_relaxed);
            while ((rw_lock.load(std::memory_order_relaxed) & 1u) != 0u) {
                YieldProcessor();
            }
        }
    }
    void unlock_read() noexcept { rw_lock.fetch_sub(2u, std::memory_order_release); }

    void lock_write() noexcept {
        for (;;) {
            std::uint32_t expected = 0u;
            if (rw_lock.compare_exchange_weak(expected, 1u, std::memory_order_acquire, std::memory_order_relaxed)) {
                return;
            }
            YieldProcessor();
        }
    }
    void unlock_write() noexcept { rw_lock.fetch_sub(1u, std::memory_order_release); }

    // Mimic 0x3e44470 growth (including temporary size=0 window and reallocating slots array!).
    void register_token(std::int32_t id, const char* text) {
        assert(id >= 0);
        lock_write();
        if (id >= cap) {
            const std::int32_t grown = (cap == 0) ? 16 : cap * 2;
            const std::int32_t new_cap = (id + 1 > grown) ? (id + 1) : grown;
            auto** next = static_cast<FakeMsvcString**>(std::calloc(static_cast<std::size_t>(new_cap), sizeof(FakeMsvcString*)));
            assert(next != nullptr);
            const std::int32_t old_size = __atomic_load_n(&size, __ATOMIC_RELAXED);
            if (slots && old_size > 0) {
                std::memcpy(next, slots, static_cast<std::size_t>(old_size) * sizeof(FakeMsvcString*));
            }
            // Mirror 0x3e44908: temporarily zero size while replacing slots pointer.
            __atomic_store_n(&size, 0, __ATOMIC_RELEASE);
            FakeMsvcString** old = slots;
            slots = next;
            cap = new_cap;
            if (old) retired_arrays.push_back(old);
            __atomic_store_n(&size, old_size, __ATOMIC_RELEASE);
        }
        assert(id >= 0 && id < cap);
        auto str = std::make_unique<FakeMsvcString>(text);
        slots[id] = str.get();
        owned.push_back(std::move(str));
        const std::int32_t cur_size = __atomic_load_n(&size, __ATOMIC_RELAXED);
        if (id + 1 > cur_size) {
            __atomic_store_n(&size, id + 1, __ATOMIC_RELEASE);
        }
        unlock_write();
    }

    // Mirror 0x3e44d90 (TokenGetString) exactly (including id == size reading past end if allocated, safe here).
    const void* vanilla_get(std::int32_t id) noexcept {
        lock_read();
        const std::int32_t cur_size = __atomic_load_n(&size, __ATOMIC_RELAXED);
        const void* res = &default_str;
        if (id >= 0 && id < cur_size && slots && slots[id]) {
            res = slots[id];
        }
        unlock_read();
        return res;
    }
};
static_assert(offsetof(FakeRegistry, slots) == kRegSlotsPtrOff);
static_assert(offsetof(FakeRegistry, size) == kRegSizeOff);
static_assert(offsetof(FakeRegistry, static_count) == kRegStaticCountOff);

TokenSideCache::Chunk* test_alloc_chunk() noexcept {
    return static_cast<TokenSideCache::Chunk*>(std::calloc(1, sizeof(TokenSideCache::Chunk)));
}
void test_free_chunk(TokenSideCache::Chunk* c) noexcept {
    std::free(c);
}

struct CaptureStream {
    const void* vtbl{nullptr};
    std::string bytes;
    std::vector<std::uint32_t> slice_lens;
};

void capture_write_slice(void* stream, const StreamSlice* slice) {
    auto* s = static_cast<CaptureStream*>(stream);
    assert(slice != nullptr);
    assert(slice->is_null == 0u);
    assert(slice->data != nullptr);
    assert(slice->data[slice->size] == '\0');
    s->bytes.append(slice->data, slice->size);
    s->slice_lens.push_back(slice->size);
}

void capture_write_bytes(void* stream, const void* data, std::uint32_t len) {
    auto* s = static_cast<CaptureStream*>(stream);
    s->bytes.append(static_cast<const char*>(data), len);
}

struct FakeWriter {
    unsigned char pad0[kWriterStreamOff]{};
    void* stream{nullptr};          // +0x08
    std::int32_t indent{0};         // +0x10
    std::uint8_t binary_flag{0};    // +0x14
    unsigned char pad1[3]{};
};
static_assert(offsetof(FakeWriter, stream) == kWriterStreamOff);
static_assert(offsetof(FakeWriter, indent) == kWriterIndentOff);
static_assert(offsetof(FakeWriter, binary_flag) == kWriterBinaryFlagOff);

void test_env_and_summary() {
    assert(parse_env_enabled(nullptr));
    assert(parse_env_enabled(L""));
    assert(parse_env_enabled(L"1"));
    assert(parse_env_enabled(L"true"));
    assert(!parse_env_enabled(L"0"));
    assert(!parse_env_enabled(L"off"));
    assert(!parse_env_enabled(L"OFF"));
    assert(!parse_env_enabled(L"false"));
    assert(!parse_env_enabled(L"False"));
    assert(parse_env_enabled(L"01"));

    char buf[256]{};
    const std::size_t n = format_summary(buf, sizeof(buf), true, true, true, false, 123, 45, 67, 8);
    assert(n > 0);
    assert(std::strstr(buf, "[token_lookup_fast] enabled=1 tok_hook=1 ind_hook=1 tripped=0 hits=123 misses=45 ind_hits=67 ind_fb=8\n") != nullptr);
    assert(format_summary(buf, 8, true, true, true, false, 1, 2, 3, 4) == 0);
    assert(buf[0] == '\0');
}

void test_cache_invariants_and_boundaries() {
    FakeRegistry reg;
    reg.static_count = 100;
    reg.register_token(0, "zero");
    reg.register_token(17, "\t");
    reg.register_token(50, "short_tok");
    reg.register_token(105, "a_long_dynamic_token_exceeding_sso_15_bytes");

    const unsigned char* reg_ptr = reinterpret_cast<const unsigned char*>(&reg);
    TokenSideCache cache;
    cache.init(&reg_ptr, &reg.default_str, test_alloc_chunk, test_free_chunk);

    // Negative / out-of-range / boundary id == size must NEVER cache.
    bool hit = true;
    const void* r_neg = cache.get_or_orig(-1, [&](std::int32_t id) { return reg.vanilla_get(id); }, &hit);
    assert(!hit && r_neg == &reg.default_str);
    assert(cache.try_get(-1) == nullptr);

    const std::int32_t cur_sz = reg.size;  // 106
    const void* r_eq = cache.get_or_orig(cur_sz, [&](std::int32_t id) { return reg.vanilla_get(id); }, &hit);
    assert(!hit && r_eq == &reg.default_str);
    assert(cache.try_get(cur_sz) == nullptr);

    // Unregistered gap (id=10 < size, slots[10]==nullptr -> returns default_str -> must NOT cache).
    const void* r_gap = cache.get_or_orig(10, [&](std::int32_t id) { return reg.vanilla_get(id); }, &hit);
    assert(!hit && r_gap == &reg.default_str);
    assert(cache.try_get(10) == nullptr);

    // Valid token: miss first, then lock-free hit.
    const void* r_50_1 = cache.get_or_orig(50, [&](std::int32_t id) { return reg.vanilla_get(id); }, &hit);
    assert(!hit && r_50_1 == reg.slots[50]);
    const void* r_50_2 = cache.get_or_orig(50, [&](std::int32_t id) { return reg.vanilla_get(id); }, &hit);
    assert(hit && r_50_2 == reg.slots[50]);

    // Long heap std::string (> 15 bytes SSO).
    const void* r_105 = cache.get_or_orig(105, [&](std::int32_t id) { return reg.vanilla_get(id); }, &hit);
    assert(!hit && r_105 == reg.slots[105]);
    const char* ptr = nullptr;
    std::uint32_t len = 0;
    assert(read_msvc_string_view(r_105, ptr, len));
    assert(len == std::strlen("a_long_dynamic_token_exceeding_sso_15_bytes"));
    assert(std::memcmp(ptr, "a_long_dynamic_token_exceeding_sso_15_bytes", len) == 0);

    // Growth window (size == 0) must force miss/fallback even for cached id!
    const std::int32_t saved_sz = reg.size;
    __atomic_store_n(&reg.size, 0, __ATOMIC_RELEASE);
    assert(cache.try_get(50) == nullptr);
    __atomic_store_n(&reg.size, saved_sz, __ATOMIC_RELEASE);
    assert(cache.try_get(50) == reg.slots[50]);

    // Exiting flag must disable fast path immediately.
    cache.exiting.store(true, std::memory_order_release);
    assert(cache.try_get(50) == nullptr);
    cache.exiting.store(false, std::memory_order_release);
    assert(cache.try_get(50) == reg.slots[50]);

    // Rewrite detection must trip permanently!
    FakeMsvcString rogue("different_ptr");
    cache.publish(50, &rogue);
    assert(cache.tripped.load(std::memory_order_acquire));
    assert(cache.try_get(50) == nullptr);
    assert(cache.try_get(105) == nullptr);

    cache.reset_for_test();
}

void test_concurrent_8_readers_1_writer() {
    FakeRegistry reg;
    reg.static_count = 128;
    for (std::int32_t i = 0; i < 64; ++i) {
        std::string name = "init_tok_" + std::to_string(i);
        reg.register_token(i, name.c_str());
    }

    const unsigned char* reg_ptr = reinterpret_cast<const unsigned char*>(&reg);
    TokenSideCache cache;
    cache.init(&reg_ptr, &reg.default_str, test_alloc_chunk, test_free_chunk);

    std::atomic<bool> start{false};
    std::atomic<bool> writer_done{false};
    std::atomic<std::uint64_t> total_lookups{0};
    std::atomic<std::uint64_t> total_hits{0};
    std::atomic<std::uint64_t> errors{0};

    constexpr std::int32_t kMaxTok = 2048;

    std::thread writer([&] {
        while (!start.load(std::memory_order_acquire)) YieldProcessor();
        for (std::int32_t i = 64; i < kMaxTok; ++i) {
            std::string name = "dyn_tok_" + std::to_string(i);
            reg.register_token(i, name.c_str());
            if ((i & 31) == 0) std::this_thread::yield();
        }
        writer_done.store(true, std::memory_order_release);
    });

    std::vector<std::thread> readers;
    for (int t = 0; t < 8; ++t) {
        readers.emplace_back([&, t] {
            while (!start.load(std::memory_order_acquire)) YieldProcessor();
            std::uint32_t rng = 0x9e3779b9u ^ static_cast<std::uint32_t>(t * 2654435761u);
            std::uint64_t local_lookups = 0;
            std::uint64_t local_hits = 0;
            for (int iter = 0; iter < 15000 || !writer_done.load(std::memory_order_acquire); ++iter) {
                rng ^= rng << 13;
                rng ^= rng >> 17;
                rng ^= rng << 5;
                // Exercise negative, registered, boundary, and unregistered IDs.
                const std::int32_t id = (iter % 97 == 0) ? -1
                                      : (iter % 43 == 0) ? (kMaxTok + 5)
                                                         : static_cast<std::int32_t>(rng % static_cast<std::uint32_t>(kMaxTok + 16));
                bool hit = false;
                const void* got = cache.get_or_orig(id, [&](std::int32_t q) { return reg.vanilla_get(q); }, &hit);
                if (!got) {
                    errors.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
                if (got != &reg.default_str) {
                    const char* p = nullptr;
                    std::uint32_t n = 0;
                    if (!read_msvc_string_view(got, p, n) || n < 8u) {
                        errors.fetch_add(1, std::memory_order_relaxed);
                        break;
                    }
                    // Verify suffix matches exact numeric token ID.
                    std::string expected_suffix = "_" + std::to_string(id);
                    if (n < expected_suffix.size() ||
                        std::memcmp(p + (n - expected_suffix.size()), expected_suffix.data(), expected_suffix.size()) != 0) {
                        errors.fetch_add(1, std::memory_order_relaxed);
                        break;
                    }
                }
                ++local_lookups;
                if (hit) ++local_hits;
                if (iter > 40000) break;
            }
            total_lookups.fetch_add(local_lookups, std::memory_order_relaxed);
            total_hits.fetch_add(local_hits, std::memory_order_relaxed);
        });
    }

    start.store(true, std::memory_order_release);
    writer.join();
    for (auto& r : readers) r.join();

    assert(errors.load() == 0u);
    assert(!cache.tripped.load());
    assert(total_lookups.load() >= 120000u);
    assert(total_hits.load() > 0u);
    cache.reset_for_test();
}

void test_write_indent_and_write_token_parity() {
    // 1. WriteIndent parity across indent = -1..200 (exact 64-byte chunk boundaries).
    FakeMsvcString tab_tok("\t");
    FakeMsvcString space_tok(" ");
    FakeMsvcString multi_tok("  ");
    FakeMsvcString empty_tok("");

    for (std::int32_t ind = -1; ind <= 200; ++ind) {
        CaptureStream cs;
        FakeWriter w;
        w.stream = &cs;
        w.indent = ind;
        w.binary_flag = 0;
        assert(write_indent_fast(&w, &tab_tok, capture_write_slice));
        if (ind <= 0) {
            assert(cs.bytes.empty() && cs.slice_lens.empty());
        } else {
            assert(cs.bytes.size() == static_cast<std::size_t>(ind));
            for (char c : cs.bytes) assert(c == '\t');
            // Verify exact 64-byte chunk pattern.
            std::int32_t rem = ind;
            std::size_t idx = 0;
            while (rem > 0) {
                const std::uint32_t exp = static_cast<std::uint32_t>(rem < 64 ? rem : 64);
                assert(idx < cs.slice_lens.size() && cs.slice_lens[idx] == exp);
                rem -= static_cast<std::int32_t>(exp);
                ++idx;
            }
            assert(idx == cs.slice_lens.size());
        }
    }

    // Non-tab 1-byte indent char (" ").
    {
        CaptureStream cs;
        FakeWriter w;
        w.stream = &cs;
        w.indent = 70;
        w.binary_flag = 0;
        assert(write_indent_fast(&w, &space_tok, capture_write_slice));
        assert(cs.bytes == std::string(70, ' '));
        assert(cs.slice_lens.size() == 2u && cs.slice_lens[0] == 64u && cs.slice_lens[1] == 6u);
    }

    // Binary mode is a no-op; multi-byte or empty token 17 cleanly declines (returns false).
    {
        CaptureStream cs;
        FakeWriter w;
        w.stream = &cs;
        w.indent = 5;
        w.binary_flag = 1;
        assert(write_indent_fast(&w, &multi_tok, capture_write_slice));
        assert(cs.bytes.empty());

        w.binary_flag = 0;
        assert(!write_indent_fast(&w, &multi_tok, capture_write_slice));
        assert(!write_indent_fast(&w, &empty_tok, capture_write_slice));
    }

    // 2. WriteToken dynamic + static + text helper parity.
    FakeRegistry reg;
    reg.static_count = 100;
    reg.register_token(5, "country");
    reg.register_token(120, "dynamic_mod_token_long_name");
    const unsigned char* reg_ptr = reinterpret_cast<const unsigned char*>(&reg);
    TokenSideCache cache;
    cache.init(&reg_ptr, &reg.default_str, test_alloc_chunk, test_free_chunk);
    // Warm cache.
    cache.get_or_orig(5, [&](std::int32_t id) { return reg.vanilla_get(id); });
    cache.get_or_orig(120, [&](std::int32_t id) { return reg.vanilla_get(id); });

    // Binary static token (id <= 100) -> 2-byte LE id; control tokens 0x10..0x12 -> no-op.
    {
        CaptureStream cs;
        FakeWriter w;
        w.stream = &cs;
        w.binary_flag = 1;
        assert(write_token_dynamic_or_text_fast(&w, 0x10, cache, capture_write_slice, capture_write_bytes));
        assert(write_token_dynamic_or_text_fast(&w, 0x11, cache, capture_write_slice, capture_write_bytes));
        assert(write_token_dynamic_or_text_fast(&w, 0x12, cache, capture_write_slice, capture_write_bytes));
        assert(cs.bytes.empty());

        assert(write_token_dynamic_or_text_fast(&w, 5, cache, capture_write_slice, capture_write_bytes));
        assert(cs.bytes.size() == 2u && static_cast<unsigned char>(cs.bytes[0]) == 5u && cs.bytes[1] == 0);

        // Binary dynamic token (id=120 > 100) -> 0x0017 tag + u16 len + UTF-8 bytes.
        cs.bytes.clear();
        assert(write_token_dynamic_or_text_fast(&w, 120, cache, capture_write_slice, capture_write_bytes));
        const std::string exp_s = "dynamic_mod_token_long_name";
        assert(cs.bytes.size() == 4u + exp_s.size());
        std::uint16_t tag = 0, len16 = 0;
        std::memcpy(&tag, cs.bytes.data(), 2);
        std::memcpy(&len16, cs.bytes.data() + 2, 2);
        assert(tag == kBinaryStringTag);
        assert(len16 == exp_s.size());
        assert(cs.bytes.substr(4) == exp_s);
    }

    // Text mode token -> exact slice write.
    {
        CaptureStream cs;
        FakeWriter w;
        w.stream = &cs;
        w.binary_flag = 0;
        assert(write_token_dynamic_or_text_fast(&w, 5, cache, capture_write_slice, capture_write_bytes));
        assert(write_token_dynamic_or_text_fast(&w, 120, cache, capture_write_slice, capture_write_bytes));
        assert(cs.bytes == "countrydynamic_mod_token_long_name");
    }

    cache.reset_for_test();
}

// End-to-end live MinHook + real `v3_token_get_string_thunk` + `hook_write_indent` test!
// Reserves a virtual span matching 1.15.3 RVAs (0 bytes RAM for uncommitted holes) and commits
// ONLY the 4 pages containing 0x3e44d90, 0x3e4ae80, 0x545b9a0, and 0x5c72830 (16 KiB total).
struct RegState {
    std::uint64_t r8, r9, r10, r11;
    std::uint64_t xmm[6][2];
    const void* ret_val;
};
static_assert(offsetof(RegState, r8) == 0x00u);
static_assert(offsetof(RegState, r9) == 0x08u);
static_assert(offsetof(RegState, r10) == 0x10u);
static_assert(offsetof(RegState, r11) == 0x18u);
static_assert(offsetof(RegState, xmm) == 0x20u);
static_assert(offsetof(RegState, ret_val) == 0x80u);

static const void* g_live_default_str = nullptr;
static std::atomic<int> g_live_orig_tok_calls{0};

// Called via tail-jump from synthetic `TokenGetString` at `fake_base + 0x3e44d90 + 0x35`
// AFTER the prologue spinlock `lock xadd [rdx], 2` has acquired the read lock.
// Deliberately trashes r8..r11 and xmm0..xmm5 so any missing save/restore in the REAL
// `v3_token_get_string_thunk` (from token_lookup_fast.cpp) will fail immediately!
extern "C" const void* WINAPI live_clobber_token_body(std::int32_t id, FakeRegistry* reg) noexcept {
    g_live_orig_tok_calls.fetch_add(1, std::memory_order_relaxed);
    const std::int32_t cur_size = __atomic_load_n(&reg->size, __ATOMIC_RELAXED);
    const void* res = g_live_default_str;
    if (id >= 0 && id < cur_size && reg->slots && reg->slots[id]) {
        res = reg->slots[id];
    }
    reg->unlock_read();
    __asm__ volatile(
        ".intel_syntax noprefix\n\t"
        "mov r8,  0xdeadbeef00000008\n\t"
        "mov r9,  0xdeadbeef00000009\n\t"
        "mov r10, 0xdeadbeef0000000a\n\t"
        "mov r11, 0xdeadbeef0000000b\n\t"
        "pcmpeqd xmm0, xmm0\n\t"
        "pcmpeqd xmm1, xmm1\n\t"
        "pcmpeqd xmm2, xmm2\n\t"
        "pcmpeqd xmm3, xmm3\n\t"
        "pcmpeqd xmm4, xmm4\n\t"
        "pcmpeqd xmm5, xmm5\n\t"
        ".att_syntax prefix\n"
        :
        :
        : "r8", "r9", "r10", "r11", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5");
    return res;
}

extern "C" void run_target_reg_probe(RegState* out, const RegState* in, std::int32_t id, void* target_fn);
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl run_target_reg_probe\n"
    ".def run_target_reg_probe; .scl 2; .type 32; .endef\n"
    ".p2align 4\n"
    "run_target_reg_probe:\n"
    "push rbx\n\t"
    "push r12\n\t"
    "sub rsp, 0x28\n\t"
    "mov rbx, rcx\n\t"               // rbx = out
    "mov r12, r9\n\t"                // r12 = target_fn
    "mov ecx, r8d\n\t"               // ecx = id
    "mov r8,  qword ptr [rdx + 0x00]\n\t"
    "mov r9,  qword ptr [rdx + 0x08]\n\t"
    "mov r10, qword ptr [rdx + 0x10]\n\t"
    "mov r11, qword ptr [rdx + 0x18]\n\t"
    "movdqu xmm0, xmmword ptr [rdx + 0x20]\n\t"
    "movdqu xmm1, xmmword ptr [rdx + 0x30]\n\t"
    "movdqu xmm2, xmmword ptr [rdx + 0x40]\n\t"
    "movdqu xmm3, xmmword ptr [rdx + 0x50]\n\t"
    "movdqu xmm4, xmmword ptr [rdx + 0x60]\n\t"
    "movdqu xmm5, xmmword ptr [rdx + 0x70]\n\t"
    "call r12\n\t"
    "mov qword ptr [rbx + 0x00], r8\n\t"
    "mov qword ptr [rbx + 0x08], r9\n\t"
    "mov qword ptr [rbx + 0x10], r10\n\t"
    "mov qword ptr [rbx + 0x18], r11\n\t"
    "movdqu xmmword ptr [rbx + 0x20], xmm0\n\t"
    "movdqu xmmword ptr [rbx + 0x30], xmm1\n\t"
    "movdqu xmmword ptr [rbx + 0x40], xmm2\n\t"
    "movdqu xmmword ptr [rbx + 0x50], xmm3\n\t"
    "movdqu xmmword ptr [rbx + 0x60], xmm4\n\t"
    "movdqu xmmword ptr [rbx + 0x70], xmm5\n\t"
    "mov qword ptr [rbx + 0x80], rax\n\t"
    "add rsp, 0x28\n\t"
    "pop r12\n\t"
    "pop rbx\n\t"
    "ret\n"
    ".att_syntax prefix\n");

void test_live_minhook_thunk_and_indent() {
    assert(!verify_anchors(nullptr));

    // Reserve virtual span covering 0x0..0x5c80000 and commit only 4 pages (16 KiB).
    constexpr std::size_t kSpan = 0x5c80000u;
    auto* base = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, kSpan, MEM_RESERVE, PAGE_NOACCESS));
    assert(base != nullptr);

    auto commit_page = [&](std::uintptr_t rva, DWORD prot) {
        void* p = VirtualAlloc(base + (rva & ~std::uintptr_t{0xfffu}), 0x1000u, MEM_COMMIT, prot);
        assert(p != nullptr);
    };
    commit_page(kRvaTokenGetString, PAGE_EXECUTE_READWRITE);
    commit_page(kRvaWriteIndent, PAGE_EXECUTE_READWRITE);
    commit_page(kRvaDefaultString, PAGE_READWRITE);
    commit_page(kRvaRegistryPtr, PAGE_READWRITE);

    FakeRegistry reg;
    reg.static_count = 100;
    reg.register_token(17, "\t");
    reg.register_token(42, "live_hooked_token");
    reg.register_token(120, "live_dynamic_long_token_exceeding_sso");

    // Place default string at base + kRvaDefaultString and registry pointer at base + kRvaRegistryPtr.
    std::memcpy(base + kRvaDefaultString, &reg.default_str, sizeof(FakeMsvcString));
    g_live_default_str = base + kRvaDefaultString;
    const unsigned char* reg_addr = reinterpret_cast<const unsigned char*>(&reg);
    std::memcpy(base + kRvaRegistryPtr, &reg_addr, sizeof(reg_addr));

    // Assemble synthetic runnable TokenGetString at base + kRvaTokenGetString.
    unsigned char* tok_fn = base + kRvaTokenGetString;
    std::memset(tok_fn, 0xcc, 0x80);
    std::memcpy(tok_fn, kSigTokenGetString, sizeof(kSigTokenGetString));
    // At +0x35 (je target from +0x12): `mov rax, &live_clobber_token_body; jmp rax` (12 bytes).
    tok_fn[0x35] = 0x48;
    tok_fn[0x36] = 0xb8;
    const std::uintptr_t body_addr = reinterpret_cast<std::uintptr_t>(&live_clobber_token_body);
    std::memcpy(tok_fn + 0x37, &body_addr, sizeof(body_addr));
    tok_fn[0x3f] = 0xff;
    tok_fn[0x40] = 0xe0;
    // At +0x57: `lea rax, [rip + 0x1616bb2]; ret` (cross-checked by verify_anchors).
    const unsigned char lea_def[8] = {0x48, 0x8d, 0x05, 0xb2, 0x6b, 0x61, 0x01, 0xc3};
    std::memcpy(tok_fn + 0x57, lea_def, sizeof(lea_def));

    // Assemble synthetic runnable WriteIndent at base + kRvaWriteIndent.
    unsigned char* ind_fn = base + kRvaWriteIndent;
    std::memset(ind_fn, 0xcc, 0x150);
    std::memcpy(ind_fn, kSigWriteIndent, sizeof(kSigWriteIndent));
    // Complete 6-byte `jne` at +0x15..+0x1a (`0f 85 af 00 00 00`), then at +0x1b fallback body:
    // `mov dword ptr [rcx + 0x10], -999; add rsp, 0xb8; ret` (sets sentinel indent = -999).
    ind_fn[0x18] = 0x00;
    ind_fn[0x19] = 0x00;
    ind_fn[0x1a] = 0x00;
    const unsigned char ind_fb_body[15] = {
        0xc7, 0x41, 0x10, 0x19, 0xfc, 0xff, 0xff,  // mov dword ptr [rcx+0x10], -999
        0x48, 0x81, 0xc4, 0xb8, 0x00, 0x00, 0x00,  // add rsp, 0xb8
        0xc3,                                       // ret
    };
    std::memcpy(ind_fn + 0x1b, ind_fb_body, sizeof(ind_fb_body));
    // Write exact RIP displacements for verify_anchors (+0x3d -> 0x5c72830, +0x9a -> 0x545b9a0) and +0x137.
    const std::int32_t ind_reg_disp = static_cast<std::int32_t>(
        static_cast<std::intptr_t>(kRvaRegistryPtr) - static_cast<std::intptr_t>(kRvaWriteIndent + kIndGlobalDispOff + 4u));
    const std::int32_t ind_def_disp = static_cast<std::int32_t>(
        static_cast<std::intptr_t>(kRvaDefaultString) - static_cast<std::intptr_t>(kRvaWriteIndent + kIndDefaultDispOff + 4u));
    std::memcpy(ind_fn + kIndGlobalDispOff, &ind_reg_disp, sizeof(ind_reg_disp));
    std::memcpy(ind_fn + kIndDefaultDispOff, &ind_def_disp, sizeof(ind_def_disp));
    std::memcpy(ind_fn + kIndVtblSlotOff, kIndVtblSlotBytes, sizeof(kIndVtblSlotBytes));

    // Anchor check: reject corrupted byte, accept valid image.
    ind_fn[kIndVtblSlotOff] ^= 0xffu;
    assert(!verify_anchors(base));
    ind_fn[kIndVtblSlotOff] ^= 0xffu;
    assert(verify_anchors(base));

    FlushInstructionCache(GetCurrentProcess(), tok_fn, 0x80);
    FlushInstructionCache(GetCurrentProcess(), ind_fn, 0x150);

    assert(MH_Initialize() == MH_OK);

    // Env disable check: V3PERF_TOKEN_LOOKUP_FAST=0 must leave hooks uninstalled.
    SetEnvironmentVariableW(L"V3PERF_TOKEN_LOOKUP_FAST", L"0");
    assert(prepare(base, true));
    assert(active_cache() == nullptr);
    assert(lookup_token_fast(42) == nullptr);
    SetEnvironmentVariableW(L"V3PERF_TOKEN_LOOKUP_FAST", nullptr);

    // Real install + enable via MinHook!
    assert(prepare(base, true));
    assert(prepare(base, true));  // Idempotent second call must not clobber state.
    assert(active_cache() != nullptr);
    assert(MH_EnableHook(MH_ALL_HOOKS) == MH_OK);

    RegState in{};
    in.r8 = 0x1000000000000008ULL;
    in.r9 = 0x2000000000000009ULL;
    in.r10 = 0x300000000000000aULL;
    in.r11 = 0x400000000000000bULL;
    for (int i = 0; i < 6; ++i) {
        in.xmm[i][0] = 0xa000000000000000ULL + static_cast<std::uint64_t>(i * 2);
        in.xmm[i][1] = 0xb000000000000000ULL + static_cast<std::uint64_t>(i * 2 + 1);
    }

    auto verify_regs = [&](const RegState& out) {
        assert(out.r8 == in.r8);
        assert(out.r9 == in.r9);
        assert(out.r10 == in.r10);
        assert(out.r11 == in.r11);
        for (int i = 0; i < 6; ++i) {
            assert(out.xmm[i][0] == in.xmm[i][0]);
            assert(out.xmm[i][1] == in.xmm[i][1]);
        }
    };

    // Call 1 (miss -> runs real MinHook trampoline + clobbering orig body): registers must survive!
    g_live_orig_tok_calls.store(0);
    RegState out1{};
    run_target_reg_probe(&out1, &in, 42, tok_fn);
    assert(out1.ret_val == reg.slots[42]);
    assert(g_live_orig_tok_calls.load() == 1);
    verify_regs(out1);

    // Call 2 (lock-free cache hit -> orig body must NOT run): registers must still survive!
    RegState out2{};
    run_target_reg_probe(&out2, &in, 42, tok_fn);
    assert(out2.ret_val == reg.slots[42]);
    assert(g_live_orig_tok_calls.load() == 1);
    assert(lookup_token_fast(42) == reg.slots[42]);
    verify_regs(out2);

    // Live WriteIndent hook via fake_base + kRvaWriteIndent using real stream vtable slot +0x38.
    using LiveWriteIndentFn = void(WINAPI*)(void*);
    auto live_write_indent = reinterpret_cast<LiveWriteIndentFn>(ind_fn);

    // Regression: binary_flag != 0 and indent <= 0 must short-circuit BEFORE touching
    // [0x5c72830] or calling g_orig_token_get(17), even when *reg_ptr_slot == nullptr!
    {
        const unsigned char* null_reg = nullptr;
        std::memcpy(base + kRvaRegistryPtr, &null_reg, sizeof(null_reg));
        const int calls_before = g_live_orig_tok_calls.load();

        FakeWriter w_bin{};
        w_bin.stream = nullptr;
        w_bin.indent = 12;
        w_bin.binary_flag = 1;
        live_write_indent(&w_bin);
        assert(w_bin.indent == 12);

        FakeWriter w_zero{};
        w_zero.stream = nullptr;
        w_zero.indent = 0;
        w_zero.binary_flag = 0;
        live_write_indent(&w_zero);
        assert(w_zero.indent == 0);

        FakeWriter w_neg{};
        w_neg.stream = nullptr;
        w_neg.indent = -3;
        w_neg.binary_flag = 0;
        live_write_indent(&w_neg);
        assert(w_neg.indent == -3);

        assert(g_live_orig_tok_calls.load() == calls_before);
        std::memcpy(base + kRvaRegistryPtr, &reg_addr, sizeof(reg_addr));
    }

    void* fake_vtbl[16]{};
    fake_vtbl[kStreamWriteSliceVtblOff / sizeof(void*)] = reinterpret_cast<void*>(&capture_write_slice);
    CaptureStream cs;
    cs.vtbl = fake_vtbl;
    FakeWriter w;
    w.stream = &cs;
    w.indent = 70;
    w.binary_flag = 0;
    live_write_indent(&w);
    assert(w.indent == 70);  // Fast path ran (fallback would have set -999).
    assert(cs.bytes == std::string(70, '\t'));
    assert(cs.slice_lens.size() == 2u && cs.slice_lens[0] == 64u && cs.slice_lens[1] == 6u);

    // Summary check before shutdown (3 short-circuit ind_hits + 1 real 70-tab ind_hit = 4).
    char sum_buf[256]{};
    assert(summary(sum_buf, sizeof(sum_buf)) > 0u);
    assert(std::strstr(sum_buf, "enabled=1 tok_hook=1 ind_hook=1 tripped=0") != nullptr);
#ifdef V3_PROFILE
    assert(std::strstr(sum_buf, "hits=1 misses=1 ind_hits=4 ind_fb=0") != nullptr);
#endif

    // Shutdown must disable fast path immediately and route WriteIndent to fallback!
    shutdown();
    assert(lookup_token_fast(42) == nullptr);
    live_write_indent(&w);
    assert(w.indent == -999);

    assert(MH_DisableHook(MH_ALL_HOOKS) == MH_OK);
    assert(MH_Uninitialize() == MH_OK);
    VirtualFree(base, 0, MEM_RELEASE);
}

} // namespace

int main() {
    test_env_and_summary();
    test_cache_invariants_and_boundaries();
    test_concurrent_8_readers_1_writer();
    test_write_indent_and_write_token_parity();
    test_live_minhook_thunk_and_indent();
    std::printf("PASS token_lookup_fast: env, boundaries, growth, trip, 8R/1W concurrency, indent/token parity, live MinHook SSE2 thunk & WriteIndent\n");
    return 0;
}
