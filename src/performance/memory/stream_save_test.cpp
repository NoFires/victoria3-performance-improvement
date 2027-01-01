#include "stream_save.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

using namespace v3::stream_save;

namespace {

struct MockSeg {
    std::vector<std::uint8_t> bytes;
    Buffer buf{};
    int freed = 0;
};

int g_total_freed = 0;
int g_double_free = 0;

void mock_release(Buffer** slot) noexcept {
    if (!slot || !*slot) return;
    auto* m = reinterpret_cast<MockSeg*>(reinterpret_cast<std::uint8_t*>(*slot) -
                                         offsetof(MockSeg, buf));
    if (m->freed != 0) ++g_double_free;
    ++m->freed;
    ++g_total_freed;
    m->buf.data = 0;
    m->buf.size = 0;
    m->buf.capacity = 0;
    // Poison storage to catch any use-after-free reads.
    std::fill(m->bytes.begin(), m->bytes.end(), std::uint8_t(0xdd));
    *slot = nullptr;
}

std::vector<std::uint8_t> make_bytes(std::mt19937& rng, std::size_t n) {
    std::vector<std::uint8_t> v(n);
    for (auto& b : v) b = static_cast<std::uint8_t>(rng() & 0xffu);
    return v;
}

void build_fixture(std::mt19937& rng, std::size_t meta_n,
                   const std::vector<std::size_t>& seg_sizes,
                   std::vector<std::uint8_t>& meta,
                   std::vector<MockSeg>& mocks,
                   std::vector<VirtualSaveStream::Seg>& segs,
                   std::vector<std::uint8_t>& expected) {
    meta = make_bytes(rng, meta_n);
    expected = meta;
    mocks.clear();
    mocks.resize(seg_sizes.size());
    segs.clear();
    segs.reserve(seg_sizes.size());
    for (std::size_t i = 0; i < seg_sizes.size(); ++i) {
        mocks[i].bytes = make_bytes(rng, seg_sizes[i]);
        mocks[i].buf = Buffer{
            reinterpret_cast<std::uintptr_t>(mocks[i].bytes.empty() ? nullptr : mocks[i].bytes.data()),
            static_cast<std::int32_t>(seg_sizes[i]),
            static_cast<std::int32_t>(seg_sizes[i]),
            0x12345678u,
        };
        mocks[i].freed = 0;
        segs.push_back(VirtualSaveStream::Seg{
            &mocks[i].buf,
            mocks[i].bytes.empty() ? nullptr : mocks[i].bytes.data(),
            static_cast<std::uint32_t>(seg_sizes[i]),
        });
        expected.insert(expected.end(), mocks[i].bytes.begin(), mocks[i].bytes.end());
    }
}

void test_store_sequential(std::mt19937& rng) {
    std::vector<std::uint8_t> meta, expected;
    std::vector<MockSeg> mocks;
    std::vector<VirtualSaveStream::Seg> segs;
    build_fixture(rng, 1411, {0, 1, 7, 32768, 0, 1048576, 512, 0, 100000, 0}, meta, mocks, segs, expected);
    auto meta_copy = meta;
    std::array<std::uint8_t, kRingCap> ring{};
    g_total_freed = 0;
    g_double_free = 0;

    {
        VirtualSaveStream s(meta.data(), static_cast<std::uint32_t>(meta.size()),
                            segs.data(), static_cast<std::uint32_t>(segs.size()),
                            ring.data(), &mock_release);
        assert(static_cast<std::size_t>(s.get_size()) == expected.size());
        assert(s.tell() == 0);
        // Zero-length read is a no-op and preserves state.
        assert(s.read(nullptr, 0));
        assert(s.seek(0));

        std::vector<std::uint8_t> got;
        std::vector<std::uint8_t> chunk(0x100000);
        std::size_t rem = expected.size();
        while (rem > 0) {
            const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(rem, 0x100000));
            assert(s.read(chunk.data(), n));
            got.insert(got.end(), chunk.data(), chunk.data() + n);
            rem -= n;
        }
        assert(got == expected);
        assert(s.tell() == static_cast<std::int64_t>(expected.size()));
        assert(s.get_size() == static_cast<std::int64_t>(expected.size()));
        // Reading past EOF fails without advancing tell().
        std::uint8_t one = 0;
        assert(!s.read(&one, 1));
        assert(s.tell() == static_cast<std::int64_t>(expected.size()));
        assert(s.freed_count() == segs.size());
        assert(s.unfreed_count() == 0);
        assert(s.seek_fails() == 0);
    }

    assert(g_double_free == 0);
    assert(g_total_freed == static_cast<int>(segs.size()));
    assert(meta == meta_copy);  // meta prefix is never freed/poisoned.
    for (const auto& m : mocks) assert(m.freed == 1);
}

void test_deflate_chunk_and_dict_seek(std::mt19937& rng) {
    // Include segments <32 KiB, ==0, spanning 1 MiB boundaries, and >1 MiB.
    const std::vector<std::size_t> sizes = {
        0, 123, 32767, 1, 32768, 0, 500000, 600000, 10000, 1048576, 3333, 0, 1200000, 42, 0
    };
    std::vector<std::uint8_t> meta, expected;
    std::vector<MockSeg> mocks;
    std::vector<VirtualSaveStream::Seg> segs;
    build_fixture(rng, 1400, sizes, meta, mocks, segs, expected);
    auto meta_copy = meta;
    std::array<std::uint8_t, kRingCap> ring{};
    g_total_freed = 0;
    g_double_free = 0;

    {
        VirtualSaveStream s(meta.data(), static_cast<std::uint32_t>(meta.size()),
                            segs.data(), static_cast<std::uint32_t>(segs.size()),
                            ring.data(), &mock_release);
        const std::size_t total = expected.size();
        std::vector<std::uint8_t> dict(kRingCap);
        std::vector<std::uint8_t> chunk(0x100000);
        std::size_t offset = 0;
        std::size_t chunk_idx = 0;
        bool saw_early_free = false;
        while (offset < total) {
            if (chunk_idx > 0) {
                const std::int64_t pos = s.tell();
                assert(pos == static_cast<std::int64_t>(offset));
                assert(s.seek(pos - static_cast<std::int64_t>(kRingCap)));
                assert(s.tell() == static_cast<std::int64_t>(offset - kRingCap));
                assert(s.read(dict.data(), kRingCap));
                assert(std::memcmp(dict.data(), expected.data() + offset - kRingCap, kRingCap) == 0);
                assert(s.tell() == static_cast<std::int64_t>(offset));
                if (s.freed_count() > 0 && offset < total) saw_early_free = true;
            }
            const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(total - offset, 0x100000));
            assert(s.read(chunk.data(), n));
            assert(std::memcmp(chunk.data(), expected.data() + offset, n) == 0);
            offset += n;
            ++chunk_idx;
        }
        assert(saw_early_free);  // Segments were freed progressively mid-stream.
        assert(s.freed_count() == segs.size());
        assert(s.unfreed_count() == 0);
        assert(s.seek_fails() == 0);
    }

    assert(g_double_free == 0);
    assert(g_total_freed == static_cast<int>(segs.size()));
    assert(meta == meta_copy);
}

void test_replay_spanning_forward_and_invalid_seeks(std::mt19937& rng) {
    std::vector<std::uint8_t> meta, expected;
    std::vector<MockSeg> mocks;
    std::vector<VirtualSaveStream::Seg> segs;
    build_fixture(rng, 20000, {30000, 10000, 50000}, meta, mocks, segs, expected);
    std::array<std::uint8_t, kRingCap> ring{};
    g_total_freed = 0;
    g_double_free = 0;

    {
        VirtualSaveStream s(meta.data(), static_cast<std::uint32_t>(meta.size()),
                            segs.data(), static_cast<std::uint32_t>(segs.size()),
                            ring.data(), &mock_release);
        std::vector<std::uint8_t> buf(40000);
        assert(s.read(buf.data(), 40000));
        assert(std::memcmp(buf.data(), expected.data(), 40000) == 0);

        // Seek back 40000 > ring_filled (32768) must fail cleanly without moving tell().
        assert(!s.seek(0));
        assert(!s.seek(-1));
        assert(!s.seek(static_cast<std::int64_t>(expected.size()) + 1));
        assert(s.tell() == 40000);
        assert(s.seek_fails() == 3);

        // Seek back 10000 and read 25000 spanning replay + forward sequential bytes.
        assert(s.seek(30000));
        assert(s.tell() == 30000);
        buf.assign(25000, 0);
        assert(s.read(buf.data(), 25000));
        assert(std::memcmp(buf.data(), expected.data() + 30000, 25000) == 0);
        assert(s.tell() == 55000);

        // Early stop: destructor must release all remaining unconsumed segments cleanly.
        assert(s.unfreed_count() > 0);
    }

    assert(g_double_free == 0);
    assert(g_total_freed == static_cast<int>(segs.size()));
}

void test_fragmented_replay() {
    // Use a flat, immutable stream as the oracle. Partial replays and seeks
    // within a replay must not shift the history window or release more data.
    static_assert(kRingCap == 32768);
    for (unsigned trial = 0; trial < 32; ++trial) {
        const unsigned seed = 0x30a50000u + trial;
        std::mt19937 rng(seed);
        std::vector<std::size_t> sizes(64);
        for (auto& size : sizes) size = rng() % 5 ? rng() % 8192 : 0;
        std::vector<std::uint8_t> meta, expected;
        std::vector<MockSeg> mocks;
        std::vector<VirtualSaveStream::Seg> segs;
        build_fixture(rng, 1 + rng() % 4096, sizes, meta, mocks, segs, expected);
        std::array<std::uint8_t, kRingCap> ring{};
        std::vector<std::uint8_t> out(kRingCap + 1);
        g_total_freed = g_double_free = 0;
        VirtualSaveStream s(meta.data(), meta.size(), segs.data(), segs.size(), ring.data(), &mock_release);
        long long pos = 0, high = 0;
        std::uint64_t failures = 0;
        for (unsigned step = 0; step < 256; ++step) {
            const auto check = [&](bool ok, const char* what) {
                if (ok) return;
                std::fprintf(stderr, "fragmented replay seed=%u step=%u pos=%lld high=%lld %s\n",
                             seed, step, pos, high, what);
                std::abort();
            };
            if (rng() % 2) {
                const auto low = std::max(0LL, high - kRingCap);
                const auto inside = low + static_cast<long long>(rng()) % (high - low + 1);
                const long long targets[]{low - 1, low, high, high + 1, inside};
                const auto target = targets[rng() % std::size(targets)];
                const bool valid = low <= target && target <= high;
                check(s.seek(target) == valid, "seek");
                if (valid) pos = target;
                else ++failures;
            } else {
                const std::uint32_t n = rng() % 8 ? rng() % 16384 : kRingCap + 1;
                const bool valid = n <= expected.size() - pos;
                check(s.read(out.data(), n) == valid, "read");
                if (valid) {
                    check(std::equal(out.begin(), out.begin() + n, expected.begin() + pos), "bytes");
                    pos += n;
                    high = std::max(high, pos);
                }
            }
            check(s.tell() == pos && s.seek_fails() == failures, "cursor");
            std::size_t end = meta.size();
            for (std::size_t i = 0; i < sizes.size(); ++i) {
                end += sizes[i];
                check(mocks[i].freed == (end <= std::size_t(high)), "segment lifetime");
            }
        }
    }
}

void test_history_after_scratch_reuse(std::mt19937& rng) {
    std::vector<std::uint8_t> meta, expected;
    std::vector<MockSeg> mocks;
    std::vector<VirtualSaveStream::Seg> segs;
    build_fixture(rng, 13, std::vector<std::size_t>(kMaxSegs, 11), meta, mocks, segs, expected);
    alignas(std::uintptr_t) std::array<std::uint8_t, kRingCap> ring{};
    Buffer prefix{reinterpret_cast<std::uintptr_t>(meta.data()), 13, 13, 0};
    assert(validate_unique_and_disjoint(prefix, segs.data(), kMaxSegs,
                                        reinterpret_cast<std::uintptr_t*>(ring.data())));
    g_total_freed = g_double_free = 0;
    VirtualSaveStream stream(meta.data(), 13, segs.data(), kMaxSegs, ring.data(), &mock_release);
    std::vector<std::uint8_t> out(expected.size());
    assert(stream.read(out.data(), 7));
    assert(!stream.seek(8));
    assert(stream.read(out.data() + 7, static_cast<std::uint32_t>(out.size() - 7)));
    assert(out == expected && g_total_freed == kMaxSegs && !g_double_free);
    assert(stream.seek(out.size() - kRingCap));
    assert(stream.read(out.data(), kRingCap));
    assert(std::equal(out.begin(), out.begin() + kRingCap, expected.end() - kRingCap));
}

void test_overflow_descriptor_lifetime(std::mt19937& rng) {
    for (std::size_t count : {kInlineSegs + 1, std::size_t(kMaxSegs)}) {
        std::vector<std::uint8_t> meta, expected;
        std::vector<MockSeg> mocks;
        std::vector<VirtualSaveStream::Seg> segs;
        build_fixture(rng, 1, std::vector<std::size_t>(count, 1), meta, mocks, segs, expected);
        std::array<std::uint8_t, kRingCap> ring{};
        MockSeg next{};
        g_total_freed = g_double_free = 0;
        {
            VirtualSaveStream s(meta.data(), 1, segs.data(), static_cast<std::uint32_t>(count),
                                ring.data(), &mock_release);
            std::uint8_t first[2]{};
            assert(s.read(first, sizeof(first)) && s.freed_count() == 1);
            s.release_all();
            assert(s.freed_count() == count && s.unfreed_count() == 0);
            // dispatch_zip can return the descriptor storage before the stream goes out of scope.
            // Simulate reuse without accessing freed memory.
            segs.front().buf = &next.buf;
        }
        assert(next.freed == 0 && segs.front().buf == &next.buf);
        assert(g_total_freed == static_cast<int>(count) && g_double_free == 0);
    }
}

void test_exact_1mib_boundary_and_validation(std::mt19937& rng) {
    // Exact 1 MiB total -> zero backward seeks. 1 MiB + 1 -> one backward seek.
    for (std::size_t extra : {std::size_t(0), std::size_t(1)}) {
        std::vector<std::uint8_t> meta, expected;
        std::vector<MockSeg> mocks;
        std::vector<VirtualSaveStream::Seg> segs;
        build_fixture(rng, 4096, {1048576 - 4096 + extra}, meta, mocks, segs, expected);
        std::array<std::uint8_t, kRingCap> ring{};
        g_total_freed = 0;
        g_double_free = 0;
        VirtualSaveStream s(meta.data(), static_cast<std::uint32_t>(meta.size()),
                            segs.data(), static_cast<std::uint32_t>(segs.size()),
                            ring.data(), &mock_release);
        std::vector<std::uint8_t> chunk(0x100000), dict(kRingCap);
        assert(s.read(chunk.data(), 0x100000));
        assert(std::memcmp(chunk.data(), expected.data(), 0x100000) == 0);
        if (extra == 1) {
            assert(s.freed_count() == 0);
            assert(s.seek(0x100000 - static_cast<std::int64_t>(kRingCap)));
            assert(s.read(dict.data(), kRingCap));
            assert(std::memcmp(dict.data(), expected.data() + 0x100000 - kRingCap, kRingCap) == 0);
            assert(s.read(chunk.data(), 1));
            assert(chunk[0] == expected[0x100000]);
        }
        assert(s.freed_count() == 1);
        assert(g_double_free == 0 && g_total_freed == 1);
    }

    // Pure validation helpers: overlap, duplicates, and owner/size invariants.
    Buffer meta{0x1000, 100, 50, 77};
    assert(validate_buffer_shape(meta, 77, true));
    assert(!validate_buffer_shape(meta, 88, true));
    assert(!validate_buffer_shape(Buffer{0x1000, 40, 50, 77}, 77, true));
    assert(validate_buffer_shape(Buffer{0, 0, 0, 77}, 77, false));
    assert(!validate_buffer_shape(Buffer{0, 0, 0, 77}, 77, true));
    assert(!validate_buffer_shape(Buffer{UINTPTR_MAX - 8, 16, 16, 77}, 77, false));
    assert(ranges_overlap(100, 50, 149, 10));
    assert(!ranges_overlap(100, 50, 150, 10));
    assert(!ranges_overlap(100, 0, 100, 10));

    Buffer b1{0x2000, 64, 64, 77};
    Buffer b2{0x3000, 64, 64, 77};
    Buffer b_ov{0x1020, 64, 64, 77};
    VirtualSaveStream::Seg ok_segs[2] = {
        {&b1, reinterpret_cast<const std::uint8_t*>(b1.data), 64},
        {&b2, reinterpret_cast<const std::uint8_t*>(b2.data), 64},
    };
    std::uintptr_t scratch[2]{};
    assert(validate_unique_and_disjoint(meta, ok_segs, 2, scratch));
    VirtualSaveStream::Seg dup_segs[2] = {ok_segs[0], ok_segs[0]};
    assert(!validate_unique_and_disjoint(meta, dup_segs, 2, scratch));
    VirtualSaveStream::Seg ov_segs[2] = {
        ok_segs[0], {&b_ov, reinterpret_cast<const std::uint8_t*>(b_ov.data), 64}
    };
    assert(!validate_unique_and_disjoint(meta, ov_segs, 2, scratch));

    // Distinct owners must not free the same allocation, even on a partial ZIP read.
    for (std::uintptr_t data : {b1.data, b1.data + 63, meta.data + 50}) {
        b2.data = data;
        ok_segs[1].data = reinterpret_cast<const std::uint8_t*>(data);
        assert(!validate_unique_and_disjoint(meta, ok_segs, 2, scratch));
    }
    b2.data = b1.data + 64;
    ok_segs[1].data = reinterpret_cast<const std::uint8_t*>(b2.data);
    std::swap(ok_segs[0], ok_segs[1]);
    assert(validate_unique_and_disjoint(meta, ok_segs, 2, scratch));
    ok_segs[1].capacity = 65;
    assert(!validate_unique_and_disjoint(meta, ok_segs, 2, scratch));
    VirtualSaveStream::Seg empty[2] = {{&b1}, {&b2}};
    assert(validate_unique_and_disjoint(meta, empty, 2, scratch));
}

}  // namespace

int main() {
    std::mt19937 rng(0x11535641u);
    test_store_sequential(rng);
    test_deflate_chunk_and_dict_seek(rng);
    test_replay_spanning_forward_and_invalid_seeks(rng);
    test_fragmented_replay();
    test_history_after_scratch_reuse(rng);
    test_overflow_descriptor_lifetime(rng);
    test_exact_1mib_boundary_and_validation(rng);
    std::puts("stream_save_test: store, deflate 32K dict seek, replay span, boundary, leak/dup/overlap OK");
    return 0;
}
