#include "tex_share.hpp"
#include <array>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace ts = v3::tex_share;

namespace {

struct FakeTex final : IUnknown {
    ULONG refs = 0;
    ULONG WINAPI AddRef() override { return ++refs; }
    ULONG WINAPI Release() override {
        assert(refs > 0);
        return --refs;
    }
    HRESULT WINAPI QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
};

std::vector<FakeTex> g_objects;
unsigned g_created = 0;
bool g_fail_create = false;

ts::Byte WINAPI fake_create_tex(ts::Byte* self, const ts::SubresEntry*, unsigned) {
    if (g_fail_create) return 0;
    assert(g_created < g_objects.size());
    IUnknown* p = &g_objects[g_created++];
    p->AddRef();
    std::memcpy(self + ts::kTexObjOff, &p, sizeof(p));
    return 1;
}

void init_tex_obj(ts::Byte* self, unsigned w, unsigned h, unsigned array_sz,
                  ts::Byte fmt, ts::Byte mips, ts::Byte dim = 2u,
                  ts::Byte srgb = 0u, ts::Byte sample_count = 1u,
                  ts::Byte sample_quality = 0u, ts::Byte bind = 1u,
                  ts::Byte usage = 0u, ts::Byte owns = 1u) {
    std::memset(self, 0, 0x40);
    std::memcpy(self + ts::kTexWidthOff, &w, sizeof(w));
    std::memcpy(self + ts::kTexHeightOff, &h, sizeof(h));
    std::memcpy(self + ts::kTexArrayOff, &array_sz, sizeof(array_sz));
    self[ts::kTexFmtOff] = fmt;
    self[ts::kTexSampleCountOff] = sample_count;
    self[ts::kTexSampleQualityOff] = sample_quality;
    self[ts::kTexMipsOff] = mips;
    self[ts::kTexBindOff] = bind;
    self[ts::kTexUsageOff] = usage;
    self[ts::kTexDimOff] = dim;
    self[ts::kTexFlagsOff] = srgb;
    self[ts::kTexOwnsOff] = owns;
}

void assert_sha256(const char* msg, const char* expected_hex) {
    ts::Sha256 sha;
    const std::size_t len = std::strlen(msg);
    sha.update(reinterpret_cast<const ts::Byte*>(msg), len);
    ts::Byte digest[32]{};
    sha.final(digest);

    ts::Sha256 inc;
    for (std::size_t i = 0; i < len; ++i) {
        inc.update(reinterpret_cast<const ts::Byte*>(msg + i), 1);
    }
    ts::Byte digest_inc[32]{};
    inc.final(digest_inc);
    assert(std::memcmp(digest, digest_inc, 32) == 0);

    char hex[65]{};
    for (unsigned i = 0; i < 32; ++i) {
        std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    }
    assert(std::strcmp(hex, expected_hex) == 0);
}

void test_sha256_vectors() {
    assert_sha256("", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    assert_sha256("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert_sha256(
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    // Padding boundaries: 55, 56, 63, 64, 65, 119, 120, 128 bytes.
    for (std::size_t len : {55u, 56u, 63u, 64u, 65u, 119u, 120u, 128u}) {
        std::vector<ts::Byte> data(len);
        for (std::size_t i = 0; i < len; ++i) data[i] = static_cast<ts::Byte>(i * 37u + 11u);
        ts::Sha256 whole, chunked;
        whole.update(data.data(), len);
        for (std::size_t i = 0; i < len; ++i) chunked.update(data.data() + i, 1);
        ts::Byte d1[32]{}, d2[32]{};
        whole.final(d1);
        chunked.final(d2);
        assert(std::memcmp(d1, d2, 32) == 0);
    }
}

void test_block_table_and_memory_gate() {
    std::vector<ts::Byte> fake_img(ts::kRvaBlockTable + (ts::kMaxFmt + 1) * 16, 0);
    for (unsigned f = 1; f <= ts::kMaxFmt; ++f) {
        fake_img[ts::kRvaBlockTable + f * 16] = ts::kBlockSize[f];
    }
    assert(!ts::verify_block_table(nullptr));
    assert(ts::verify_block_table(fake_img.data()));
    fake_img[ts::kRvaBlockTable + 14 * 16] = 8;
    assert(!ts::verify_block_table(fake_img.data()));

    MEMORYSTATUSEX mem{};
    assert(!ts::memory_allows(mem));
    mem.ullAvailPhys = 4ULL << 30;
    mem.ullAvailPageFile = (2ULL << 30) - 1;
    assert(!ts::memory_allows(mem));
    mem.ullAvailPageFile = 5ULL << 30;
    mem.ullAvailPhys = (1ULL << 30) - 1;
    assert(!ts::memory_allows(mem));
    mem.ullAvailPhys = 1ULL << 30;
    mem.ullAvailPageFile = 2ULL << 30;
    assert(ts::memory_allows(mem));
}

void test_plan_validation() {
    // 128x128 BC7 (fmt=14, 16B per 4x4 block) => 16384B mip0 + 4096B mip1 = 20480B.
    std::vector<ts::Byte> mip0(16384, 0x11), mip1(4096, 0x22);
    ts::Byte self[0x40]{};
    init_tex_obj(self, 128, 128, 1, 14, 2);
    ts::SubresEntry entries[2]{};
    entries[0] = {1, 0, 0, 64, 64, {}, mip1.data()};  // deliberately out-of-order
    entries[1] = {0, 0, 0, 128, 128, {}, mip0.data()};
    ts::Plan plan{};
    assert(ts::build_plan(self, entries, 2, plan));
    assert(plan.total_bytes == 20480u);
    assert(plan.order[0] == 1 && plan.order[1] == 0);
    assert(plan.sizes[0] == 16384u && plan.sizes[1] == 4096u);

    IUnknown* non_null = &g_objects[0];
    std::memcpy(self + ts::kTexObjOff, &non_null, sizeof(non_null));
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 14, 2, 2, 0, 1, 0, 1, 1);
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 14, 2, 2, 0, 1, 0, 3, 0);
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 14, 2, 2, 0, 4, 0, 1, 0);
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 14, 2, 2, 0, 1, 0, 1, 0, 0);
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 14, 0);
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 0, 2);
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 0x44, 2);
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 14, 2, 4);  // 3D excluded
    assert(!ts::build_plan(self, entries, 2, plan));
    init_tex_obj(self, 128, 128, 1, 14, 2);
    assert(!ts::build_plan(self, entries, 1, plan));  // missing mip
    entries[0].mip = 0;
    entries[0].w = 128;
    entries[0].h = 128;
    assert(!ts::build_plan(self, entries, 2, plan));
    entries[0] = {1, 0, 0, 64, 64, {}, mip1.data()};
    entries[0].w = 32;
    assert(!ts::build_plan(self, entries, 2, plan));

    // BC1 (fmt=1, 8B per 4x4 block): 64x64 => 2048B (< 4096B rejected), 128x128 => 8192B (ok).
    std::vector<ts::Byte> bc1_small(2048, 0), bc1_ok(8192, 0);
    ts::SubresEntry e_bc1 = {0, 0, 0, 64, 64, {}, bc1_small.data()};
    init_tex_obj(self, 64, 64, 1, 1, 1);
    assert(!ts::build_plan(self, &e_bc1, 1, plan));
    e_bc1 = {0, 0, 0, 128, 128, {}, bc1_ok.data()};
    init_tex_obj(self, 128, 128, 1, 1, 1);
    assert(ts::build_plan(self, &e_bc1, 1, plan) && plan.total_bytes == 8192u);

    // Cube (dim=5, raw_array=1 => 6 faces) RGBA8 32x32 => 24576B.
    std::vector<ts::Byte> face(32 * 32 * 4, 0x55);
    ts::SubresEntry cube[6]{};
    for (unsigned f = 0; f < 6; ++f) {
        cube[f] = {0, 5 - f, 0, 32, 32, {}, face.data()};
    }
    init_tex_obj(self, 32, 32, 1, 20, 1, 5);
    assert(ts::build_plan(self, cube, 6, plan) && plan.total_bytes == 24576u);
    assert(plan.order[0] == 5 && plan.order[5] == 0);

    // Reject > 8 MiB (2048x2048 RGBA8 = 16 MiB).
    std::vector<ts::Byte> tiny(16, 0);
    ts::SubresEntry huge = {0, 0, 0, 2048, 2048, {}, tiny.data()};
    init_tex_obj(self, 2048, 2048, 1, 20, 1);
    assert(!ts::build_plan(self, &huge, 1, plan));

    // Sample count 0 and 1 normalize to the same key.
    init_tex_obj(self, 32, 32, 1, 20, 1, 2, 0, 0);
    ts::SubresEntry rgba = {0, 0, 0, 32, 32, {}, face.data()};
    ts::Plan p0{}, p1{};
    assert(ts::build_plan(self, &rgba, 1, p0));
    init_tex_obj(self, 32, 32, 1, 20, 1, 2, 0, 1);
    assert(ts::build_plan(self, &rgba, 1, p1));
    assert(p0.key == p1.key);
}

void reset_tracker(int* device) {
    g_created = 0;
    g_fail_create = false;
    ts::original = fake_create_tex;
    ts::g_hits.store(0);
    ts::g_dedup_bytes.store(0);
    ts::g_stored.store(0);
    ts::g_budget_full.store(0);
    ts::state = ts::start(device);
    assert(ts::state);
    ts::done.store(false, std::memory_order_release);
}

void test_try_share_pairwise_and_flip() {
    g_objects.assign(32, FakeTex{});
    int device = 0, other = 0;
    reset_tracker(&device);

    std::vector<ts::Byte> mip0(16384, 0x33), mip1(4096, 0x44);
    auto request = [&](void* dev, ts::Byte fmt, ts::Byte srgb,
                       const ts::SubresEntry* entries, unsigned count,
                       unsigned w, unsigned h, ts::Byte mips) -> IUnknown* {
        ts::Byte self[0x40]{};
        init_tex_obj(self, w, h, 1, fmt, mips, 2, srgb);
        ts::Plan plan{};
        assert(ts::build_plan(self, entries, count, plan));
        const ts::Byte ok = ts::try_share(dev, self, entries, count, plan);
        assert(bool(ok) != g_fail_create);
        IUnknown* p = nullptr;
        std::memcpy(&p, self + ts::kTexObjOff, sizeof(p));
        if (p) p->Release();
        return p;
    };

    ts::SubresEntry pair_a[2] = {
        {0, 0, 0, 128, 128, {}, mip0.data()},
        {1, 0, 0, 64, 64, {}, mip1.data()},
    };
    ts::SubresEntry pair_a_rev[2] = {pair_a[1], pair_a[0]};

    // Failure on first call must not poison slot.
    g_fail_create = true;
    assert(request(&device, 14, 0, pair_a, 2, 128, 128, 2) == nullptr);
    g_fail_create = false;
    assert(ts::state->count == 0);

    // Pairwise (count == 2) hit even when entry array order is reversed.
    IUnknown* first = request(&device, 14, 0, pair_a, 2, 128, 128, 2);
    assert(first == &g_objects[0] && ts::state->count == 1 && g_objects[0].refs == 1);
    IUnknown* second = request(&device, 14, 0, pair_a_rev, 2, 128, 128, 2);
    assert(second == first && g_objects[0].refs == 1);
    assert(ts::snapshot_stats().hits == 1 && ts::snapshot_stats().dedup_bytes == 20480u);

    // Single-bit flip in mip 1 must NOT match.
    mip1[17] ^= 1;
    assert(request(&device, 14, 0, pair_a, 2, 128, 128, 2) == &g_objects[1]);
    mip1[17] ^= 1;

    // Different sRGB flag must NOT match.
    assert(request(&device, 14, 1, pair_a, 2, 128, 128, 2) == &g_objects[2]);

    // Different device must NOT match.
    assert(request(&other, 14, 0, pair_a, 2, 128, 128, 2) == &g_objects[3]);

    // Lock contention falls through cleanly to original.
    AcquireSRWLockExclusive(&ts::lock);
    assert(request(&device, 14, 0, pair_a, 2, 128, 128, 2) == &g_objects[4]);
    ReleaseSRWLockExclusive(&ts::lock);

    // Large texture (4 MiB = 2048x2048 BC7) ALSO deduplicates on 2nd sight (count == 2)!
    std::vector<ts::Byte> large(2048u * 2048u, 0x7a);
    ts::SubresEntry e_large = {0, 0, 0, 2048, 2048, {}, large.data()};
    IUnknown* l1 = request(&device, 14, 0, &e_large, 1, 2048, 2048, 1);
    IUnknown* l2 = request(&device, 14, 0, &e_large, 1, 2048, 2048, 1);
    assert(l1 == &g_objects[5] && l2 == l1);
    assert(ts::snapshot_stats().hits == 2);
    assert(ts::snapshot_stats().dedup_bytes == 20480u + 4194304u);
    assert(ts::snapshot_stats().budget_full == 0);

    // Idle teardown.
    ts::idle(ts::last.load() + 1499);
    assert(ts::state != nullptr);
    ts::idle(ts::last.load() + 1500);
    assert(ts::state == nullptr && ts::done.load());
    ts::close();
    for (auto& o : g_objects) assert(o.refs == 0);
    assert(request(&device, 14, 0, pair_a, 2, 128, 128, 2) == &g_objects[6] && !ts::state);
}

void test_5000_pairwise_zero_overflow() {
    constexpr unsigned kN = 5000u;
    g_objects.assign(kN + 4u, FakeTex{});
    int device = 0;
    reset_tracker(&device);

    // 32x32 RGBA8 = 4096B (exact kMinBytes).
    std::vector<ts::Byte> pixels(4096, 0);
    ts::Byte self[0x40]{};
    init_tex_obj(self, 32, 32, 1, 20, 1);
    ts::SubresEntry entry = {0, 0, 0, 32, 32, {}, pixels.data()};
    ts::Plan plan{};
    assert(ts::build_plan(self, &entry, 1, plan));

    // Pass 1: store 5,000 unique textures.
    for (unsigned i = 0; i < kN; ++i) {
        std::memcpy(pixels.data(), &i, sizeof(i));
        IUnknown* zero = nullptr;
        std::memcpy(self + ts::kTexObjOff, &zero, sizeof(zero));
        assert(ts::try_share(&device, self, &entry, 1, plan) == 1);
        IUnknown* p = nullptr;
        std::memcpy(&p, self + ts::kTexObjOff, sizeof(p));
        assert(p == &g_objects[i]);
        p->Release();
    }
    assert(ts::snapshot_stats().stored == kN);
    assert(ts::snapshot_stats().budget_full == 0);
    assert(ts::snapshot_stats().hits == 0);

    // Pass 2: every single one of the 5,000 hits on 2nd sight!
    for (unsigned i = 0; i < kN; ++i) {
        std::memcpy(pixels.data(), &i, sizeof(i));
        IUnknown* zero = nullptr;
        std::memcpy(self + ts::kTexObjOff, &zero, sizeof(zero));
        assert(ts::try_share(&device, self, &entry, 1, plan) == 1);
        IUnknown* p = nullptr;
        std::memcpy(&p, self + ts::kTexObjOff, sizeof(p));
        assert(p == &g_objects[i]);
        p->Release();
    }
    assert(ts::snapshot_stats().hits == kN);
    assert(ts::snapshot_stats().dedup_bytes == static_cast<unsigned long long>(kN) * 4096ULL);
    assert(ts::snapshot_stats().budget_full == 0);

    ts::close();
    for (auto& o : g_objects) assert(o.refs == 0);
}

struct BlockingTex final : IUnknown {
    HANDLE entered = nullptr;
    HANDLE proceed = nullptr;
    std::atomic<ULONG> refs{1};
    std::atomic<unsigned> release_calls{0};
    std::atomic<unsigned> release_finished{0};
    ULONG WINAPI AddRef() override { return refs.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG WINAPI Release() override {
        release_calls.fetch_add(1, std::memory_order_relaxed);
        if (entered) SetEvent(entered);
        if (proceed) WaitForSingleObject(proceed, 5000);
        release_finished.fetch_add(1, std::memory_order_release);
        return refs.fetch_sub(1, std::memory_order_acq_rel) - 1;
    }
    HRESULT WINAPI QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
};

DWORD WINAPI close_thread(LPVOID) {
    ts::close();
    return 0;
}

void test_close_waits() {
    BlockingTex tex;
    tex.entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    tex.proceed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    assert(tex.entered && tex.proceed);

    int device = 0;
    ts::state = ts::start(&device);
    assert(ts::state);
    ts::state->slots[0].object = &tex;
    ts::done.store(false, std::memory_order_release);

    HANDLE t1 = CreateThread(nullptr, 0, close_thread, nullptr, 0, nullptr);
    assert(t1 && WaitForSingleObject(tex.entered, 5000) == WAIT_OBJECT_0);
    HANDLE t2 = CreateThread(nullptr, 0, close_thread, nullptr, 0, nullptr);
    assert(t2 && WaitForSingleObject(t2, 50) == WAIT_TIMEOUT);
    assert(tex.release_finished.load(std::memory_order_acquire) == 0);

    assert(SetEvent(tex.proceed));
    assert(WaitForSingleObject(t1, 5000) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(t2, 5000) == WAIT_OBJECT_0);
    CloseHandle(t1);
    CloseHandle(t2);
    CloseHandle(tex.entered);
    CloseHandle(tex.proceed);
    assert(tex.release_calls.load() == 1 && tex.release_finished.load() == 1);
    assert(tex.refs.load() == 0 && !ts::state && ts::done.load());
}

} // namespace

int main() {
    g_objects.assign(32, FakeTex{});
    test_sha256_vectors();
    test_block_table_and_memory_gate();
    test_plan_validation();
    test_try_share_pairwise_and_flip();
    test_5000_pairwise_zero_overflow();
    test_close_waits();
    std::puts("PASS tex_share_test: SHA-256 vectors, plans, pairwise up to 8 MiB, 5000 zero-overflow, close sync");
    return 0;
}
