#include "oos_checksum_fast.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace v3::oos_checksum_fast;

namespace {

// Exact byte-by-byte reference matching victoria3.exe 1.15.3 0x3de69f0..0x3de6a4f.
void reference_fletcher(std::uint32_t& s1, std::uint32_t& s2,
                        const unsigned char* data, std::uint32_t len) {
    if (len == 0) return;
    for (std::uint32_t i = 0; i < len; ++i) {
        s1 += data[i];
        if (static_cast<std::int32_t>(s1) > 0xffff) s1 -= 0xffff;
        s2 += s1;
        if (static_cast<std::int32_t>(s2) > 0xffff) s2 -= 0xffff;
    }
}

std::uint32_t ref_fold(std::uint32_t s) {
    return s == 0 ? 0u : ((s - 1u) % 65535u) + 1u;
}

std::uint32_t g_orig_calls = 0;
std::uint32_t g_orig_last_id = 0;
std::uintptr_t g_orig_ret = 0x55aa12345678ULL;

std::uintptr_t fake_orig_token(const void*, std::uint32_t id) {
    ++g_orig_calls;
    g_orig_last_id = id;
    return g_orig_ret;
}

std::uint32_t g_vcall_calls = 0;
std::uint16_t g_vcall_last_id16 = 0;
std::uint32_t g_vcall_last_len = 0;
std::uintptr_t g_vcall_ret = 0x99bbULL;

std::uintptr_t fake_vcall_write(unsigned char*, const void* data, std::uint32_t len) {
    ++g_vcall_calls;
    g_vcall_last_len = len;
    if (data && len == 2u) {
        std::memcpy(&g_vcall_last_id16, data, sizeof(g_vcall_last_id16));
    }
    return g_vcall_ret;
}

void test_fold_fletcher() {
    const std::uint32_t exact_cases[] = {
        0u, 1u, 0xfffeu, 0xffffu, 0x10000u, 0x10001u,
        0x1fffdu, 0x1fffeu, 0x1ffffu, 0x20000u,
        65535u * 3u, 65535u * 1000u, 0xfffffffeu, 0xffffffffu,
    };
    for (std::uint32_t v : exact_cases) {
        assert(fold_fletcher(v) == ref_fold(v));
    }
    assert(fold_fletcher(0u) == 0u);
    assert(fold_fletcher(0xffffu) == 0xffffu);
    assert(fold_fletcher(0x10000u) == 1u);
    assert(fold_fletcher(0x1fffeu) == 0xffffu);
    assert(fold_fletcher(0x1ffffu) == 1u);
    assert(fold_fletcher(0xffffffffu) == 0xffffu);
    std::uint32_t rng = 0x13579bdfu;
    for (int i = 0; i < 10000; ++i) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        assert(fold_fletcher(rng) == ref_fold(rng));
    }
}

void test_chunked_vs_reference() {
    std::vector<std::uint32_t> lengths;
    // Covers len <= 8 small fast path, 8->9 transition, chunk boundaries, and multi-chunk.
    for (std::uint32_t n = 0; n <= 64; ++n) lengths.push_back(n);
    for (std::uint32_t n : {4095u, 4096u, 4097u, 8192u, 20000u}) lengths.push_back(n);

    const std::pair<std::uint32_t, std::uint32_t> inits[] = {
        {0u, 0u}, {0xffffu, 0u}, {0u, 0xffffu}, {0xffffu, 0xffffu}, {0x1234u, 0xabcdu},
    };

    for (std::uint32_t len : lengths) {
        for (int pattern = 0; pattern < 3; ++pattern) {
            std::vector<unsigned char> buf(len);
            if (pattern == 0) {
                std::memset(buf.data(), 0x00, len);
            } else if (pattern == 1) {
                std::memset(buf.data(), 0xff, len);
            } else {
                std::uint32_t rng = 0x2468ace1u ^ len;
                for (std::uint32_t i = 0; i < len; ++i) {
                    rng = rng * 1664525u + 1013904223u;
                    buf[i] = static_cast<unsigned char>(rng >> 24);
                }
            }
            for (const auto& [init_s1, init_s2] : inits) {
                std::uint32_t rs1 = init_s1, rs2 = init_s2;
                reference_fletcher(rs1, rs2, buf.data(), len);

                unsigned char sink[0x48]{};
                store_pod<std::uint32_t>(sink, kSinkS1Off, init_s1);
                store_pod<std::uint32_t>(sink, kSinkS2Off, init_s2);
                const unsigned char* ptr = len ? buf.data() : nullptr;
                assert(fletcher_update_chunked(sink, ptr, len));
                assert(load_pod<std::uint32_t>(sink, kSinkS1Off) == rs1);
                assert(load_pod<std::uint32_t>(sink, kSinkS2Off) == rs2);
            }
        }
    }

    // len == 0 must succeed without touching sink/data.
    assert(fletcher_update_chunked(nullptr, nullptr, 0u));

    // Invalid guards must return false and leave sink untouched.
    unsigned char sink[0x48]{};
    unsigned char byte = 0x42;
    assert(!fletcher_update_chunked(nullptr, &byte, 1u));
    assert(!fletcher_update_chunked(sink, nullptr, 1u));
    store_pod<std::uint32_t>(sink, kSinkS1Off, 0x10000u);
    store_pod<std::uint32_t>(sink, kSinkS2Off, 0x55u);
    assert(!fletcher_update_chunked(sink, &byte, 1u));
    assert(load_pod<std::uint32_t>(sink, kSinkS1Off) == 0x10000u);
    assert(load_pod<std::uint32_t>(sink, kSinkS2Off) == 0x55u);

    store_pod<std::uint32_t>(sink, kSinkS1Off, 0x11u);
    store_pod<std::uint32_t>(sink, kSinkS2Off, 0x10000u);
    assert(!fletcher_update_chunked(sink, &byte, 1u));
    assert(load_pod<std::uint32_t>(sink, kSinkS1Off) == 0x11u);
    assert(load_pod<std::uint32_t>(sink, kSinkS2Off) == 0x10000u);
}

void test_inline_2b_vs_chunked() {
    const std::uint16_t ids[] = {0u, 1u, 0x00ffu, 0x0100u, 0x5af2u, 0xfffeu, 0xffffu};
    const std::pair<std::uint32_t, std::uint32_t> inits[] = {
        {0u, 0u}, {0xffffu, 0u}, {0u, 0xffffu}, {0xffffu, 0xffffu}, {0xff01u, 0xff02u},
    };
    for (const auto& [init_s1, init_s2] : inits) {
        for (std::uint16_t id : ids) {
            unsigned char bytes[2]{
                static_cast<unsigned char>(id & 0xffu),
                static_cast<unsigned char>((id >> 8) & 0xffu),
            };
            unsigned char sink[0x48]{};
            store_pod<std::uint32_t>(sink, kSinkS1Off, init_s1);
            store_pod<std::uint32_t>(sink, kSinkS2Off, init_s2);
            assert(fletcher_update_chunked(sink, bytes, 2u));

            std::uint32_t s1 = init_s1, s2 = init_s2;
            fletcher_update_2b(s1, s2, bytes[0], bytes[1]);
            assert(s1 == load_pod<std::uint32_t>(sink, kSinkS1Off));
            assert(s2 == load_pod<std::uint32_t>(sink, kSinkS2Off));

            std::uint32_t rs1 = init_s1, rs2 = init_s2;
            reference_fletcher(rs1, rs2, bytes, 2u);
            assert(s1 == rs1 && s2 == rs2);
        }
    }
}

void test_write_token_paths() {
    std::vector<unsigned char> base_vec(kMpRoleRva + 16u, 0);
    unsigned char* base = base_vec.data();
    unsigned char mgr[0x80]{};
    unsigned char writer[0x20]{};
    unsigned char sink[0x48]{};
    unsigned char alt_vtbl[0x60]{};

    store_pod<const unsigned char*>(base, kTokenMgrPtrRva, mgr);
    store_pod<std::int32_t>(mgr, kTokenMgrMaxOff, 0x7000);
    store_pod<unsigned char*>(writer, kWriterSinkOff, sink);
    writer[kWriterBinaryFlagOff] = 1;
    store_pod<const unsigned char*>(sink, 0, base + kChecksumSinkVtblRva);
    store_pod<std::uint32_t>(sink, kSinkS1Off, 0x1234u);
    store_pod<std::uint32_t>(sink, kSinkS2Off, 0x5678u);

    // Roles 0, 1, 2 must all take the inline fast path.
    for (unsigned role : {0u, 1u, 2u}) {
        base[kMpRoleRva] = static_cast<unsigned char>(role);
        const std::uint32_t prev_s1 = load_pod<std::uint32_t>(sink, kSinkS1Off);
        const std::uint32_t prev_s2 = load_pod<std::uint32_t>(sink, kSinkS2Off);
        std::uint32_t es1 = prev_s1, es2 = prev_s2;
        const std::uint32_t id = 0x5af2u + role;
        const unsigned char b[2]{
            static_cast<unsigned char>(id & 0xffu),
            static_cast<unsigned char>((id >> 8) & 0xffu),
        };
        reference_fletcher(es1, es2, b, 2u);
        g_orig_calls = 0;
        assert(write_token_fast_with_base(base, writer, id, fake_orig_token) == 0);
        assert(g_orig_calls == 0);
        assert(load_pod<std::uint32_t>(sink, kSinkS1Off) == es1);
        assert(load_pod<std::uint32_t>(sink, kSinkS2Off) == es2);
    }

    // Tokens 0x10, 0x11, 0x12 must skip without touching sink or calling orig.
    base[kMpRoleRva] = 1;
    const std::uint32_t s1_keep = load_pod<std::uint32_t>(sink, kSinkS1Off);
    const std::uint32_t s2_keep = load_pod<std::uint32_t>(sink, kSinkS2Off);
    for (std::uint32_t id : {0x10u, 0x11u, 0x12u}) {
        g_orig_calls = 0;
        assert(write_token_fast_with_base(base, writer, id, fake_orig_token) == 0);
        assert(g_orig_calls == 0);
        assert(load_pod<std::uint32_t>(sink, kSinkS1Off) == s1_keep);
        assert(load_pod<std::uint32_t>(sink, kSinkS2Off) == s2_keep);
    }

    // Signed boundary: id == max_token takes fast path; id == max_token + 1 falls back.
    g_orig_calls = 0;
    assert(write_token_fast_with_base(base, writer, 0x7000u, fake_orig_token) == 0);
    assert(g_orig_calls == 0);
    assert(write_token_fast_with_base(base, writer, 0x7001u, fake_orig_token) == g_orig_ret);
    assert(g_orig_calls == 1 && g_orig_last_id == 0x7001u);

    // Negative signed int32_t id (matches original signed `cmp edx, ecx; jle`).
    g_orig_calls = 0;
    assert(write_token_fast_with_base(base, writer, 0x80001234u, fake_orig_token) == 0);
    assert(g_orig_calls == 0);

    // role > 2 falls back.
    for (unsigned role : {3u, 255u}) {
        base[kMpRoleRva] = static_cast<unsigned char>(role);
        g_orig_calls = 0;
        assert(write_token_fast_with_base(base, writer, 0x123u, fake_orig_token) == g_orig_ret);
        assert(g_orig_calls == 1);
    }
    base[kMpRoleRva] = 2;

    // Text mode ([w+0x14] == 0) falls back.
    writer[kWriterBinaryFlagOff] = 0;
    g_orig_calls = 0;
    assert(write_token_fast_with_base(base, writer, 0x123u, fake_orig_token) == g_orig_ret);
    assert(g_orig_calls == 1);
    writer[kWriterBinaryFlagOff] = 1;

    // Null mgr falls back.
    store_pod<const unsigned char*>(base, kTokenMgrPtrRva, nullptr);
    g_orig_calls = 0;
    assert(write_token_fast_with_base(base, writer, 0x123u, fake_orig_token) == g_orig_ret);
    assert(g_orig_calls == 1);
    store_pod<const unsigned char*>(base, kTokenMgrPtrRva, mgr);

    // Null writer / null sink / null vtbl / null vtbl[0x50] all fall back cleanly.
    g_orig_calls = 0;
    assert(write_token_fast_with_base(base, nullptr, 0x123u, fake_orig_token) == g_orig_ret);
    store_pod<unsigned char*>(writer, kWriterSinkOff, nullptr);
    assert(write_token_fast_with_base(base, writer, 0x123u, fake_orig_token) == g_orig_ret);
    store_pod<unsigned char*>(writer, kWriterSinkOff, sink);
    store_pod<const unsigned char*>(sink, 0, nullptr);
    assert(write_token_fast_with_base(base, writer, 0x123u, fake_orig_token) == g_orig_ret);
    std::memset(alt_vtbl, 0, sizeof(alt_vtbl));
    store_pod<const unsigned char*>(sink, 0, alt_vtbl);
    assert(write_token_fast_with_base(base, writer, 0x123u, fake_orig_token) == g_orig_ret);
    assert(g_orig_calls == 4u);

    // Alternate sink vtable uses direct lock-free vtbl[0x50] call with 2B little-endian id.
    store_pod<decltype(&fake_vcall_write)>(alt_vtbl, kSinkWriteBytesVtblOff, fake_vcall_write);
    store_pod<const unsigned char*>(sink, 0, alt_vtbl);
    g_orig_calls = 0;
    g_vcall_calls = 0;
    assert(write_token_fast_with_base(base, writer, 0x1234u, fake_orig_token) == g_vcall_ret);
    assert(g_orig_calls == 0 && g_vcall_calls == 1 && g_vcall_last_len == 2u && g_vcall_last_id16 == 0x1234u);

    // Checksum sink vtable with out-of-range s1/s2 routes to vtbl[0x50] (still lock-free).
    store_pod<decltype(&fake_vcall_write)>(base + kChecksumSinkVtblRva, kSinkWriteBytesVtblOff, fake_vcall_write);
    store_pod<const unsigned char*>(sink, 0, base + kChecksumSinkVtblRva);
    store_pod<std::uint32_t>(sink, kSinkS1Off, 0x10000u);
    g_vcall_calls = 0;
    assert(write_token_fast_with_base(base, writer, 0x4321u, fake_orig_token) == g_vcall_ret);
    assert(g_vcall_calls == 1 && g_vcall_last_id16 == 0x4321u);

    // g_enabled == false delegates straight to orig.
    g_enabled.store(false);
    g_image = base;
    g_orig_calls = 0;
    assert(write_token_fast(writer, 0x55u, fake_orig_token) == g_orig_ret);
    assert(g_orig_calls == 1 && g_orig_last_id == 0x55u);

    char line[128]{};
    const std::size_t n = format_summary(line, sizeof(line), true, true, false);
    assert(n == std::strlen(line));
    assert(std::strcmp(line, "[diag_oos_fast] enabled=1 tok_hook=1 fl_hook=0\n") == 0);
    assert(format_summary(line, 12u, true, true, true) == 0);
}

void test_env_parsing() {
    assert(parse_env_enabled(nullptr));
    assert(parse_env_enabled(L""));
    assert(parse_env_enabled(L"1"));
    assert(parse_env_enabled(L"00"));
    assert(parse_env_enabled(L"true"));
    assert(!parse_env_enabled(L"0"));
}

} // namespace

int main() {
    test_fold_fletcher();
    test_chunked_vs_reference();
    test_inline_2b_vs_chunked();
    test_write_token_paths();
    test_env_parsing();
    std::puts("ok: oos_checksum_fast fold, small/chunked Fletcher-16, inline 2B, token leaf path, fallbacks, env");
    return 0;
}
