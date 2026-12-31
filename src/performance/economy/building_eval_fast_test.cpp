#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include "building_eval_fast.hpp"

namespace {

using namespace v3::building_eval_fast;
using v3::market_delta_fast::fixed_mul_100k;
using v3::market_delta_fast::load_pod;
using v3::market_delta_fast::store_pod;

struct FakeRef {
    alignas(16) unsigned char bytes[0x20]{};
    std::unordered_map<std::uint16_t, std::int64_t> values;
};

struct FakeNode {
    alignas(16) unsigned char bytes[0x240]{};
    bool has_parent = false;
    std::uint16_t key_b = kInvalidKey16;
    std::int64_t tree_val = 0;
};

struct FakeBuilding {
    alignas(16) unsigned char bytes[0x280]{};
    alignas(16) unsigned char holder[0x60]{};
    bool valid = true;
};

FakeBuilding* g_building = nullptr;
FakeNode* g_node = nullptr;
FakeNode* g_parent_node = nullptr;
std::unordered_map<unsigned char*, FakeRef*> g_refs;
int g_destroy_calls = 0;
unsigned char* g_last_destroyed = nullptr;
int g_accum_calls = 0;
int g_key_b_calls = 0;
int g_lookup_calls = 0;

void reset_state() {
    g_destroy_calls = 0;
    g_last_destroyed = nullptr;
    g_accum_calls = 0;
    g_key_b_calls = 0;
    g_lookup_calls = 0;
}

unsigned char* fake_get_building(unsigned char*, unsigned char*) noexcept {
    return g_building->bytes;
}

bool fake_is_valid(unsigned char* building_plus_8) noexcept {
    return reinterpret_cast<FakeBuilding*>(building_plus_8 - 8u)->valid;
}

void fake_lookup(unsigned char* map_obj, std::int64_t* out, std::uint16_t key) noexcept {
    ++g_lookup_calls;
    auto* const ref = reinterpret_cast<FakeRef*>(map_obj - kRefMapOff);
    const auto it = ref->values.find(key);
    *out = (it != ref->values.end()) ? it->second : 0LL;
}

bool fake_has_parent(unsigned char* node_ptr) noexcept {
    return reinterpret_cast<FakeNode*>(node_ptr)->has_parent;
}

std::int64_t fake_accum(unsigned char* node_ptr, std::int64_t* out, unsigned char** ref_slot) noexcept {
    ++g_accum_calls;
    assert(ref_slot && *ref_slot);
    *out = reinterpret_cast<FakeNode*>(node_ptr)->tree_val;
    return *out;
}

std::uint16_t fake_get_key_b(unsigned char* node_ptr) noexcept {
    ++g_key_b_calls;
    return reinterpret_cast<FakeNode*>(node_ptr)->key_b;
}

void fake_destroy(unsigned char* ref) noexcept {
    ++g_destroy_calls;
    g_last_destroyed = ref;
}

EvalCallbacks make_cb(std::uint16_t global_key, std::int64_t mult) noexcept {
    EvalCallbacks cb{};
    cb.global_key16 = global_key;
    cb.mult = mult;
    cb.get_building = &fake_get_building;
    cb.is_building_valid = &fake_is_valid;
    cb.lookup_map = &fake_lookup;
    cb.node_has_parent = &fake_has_parent;
    cb.accum_tree = &fake_accum;
    cb.get_key_b = &fake_get_key_b;
    cb.destroy_ref = &fake_destroy;
    return cb;
}

void test_env_and_summary() {
    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env(""));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));
    assert(!parse_shadow_env(nullptr));
    assert(!parse_shadow_env("0"));
    assert(parse_shadow_env("1"));

    char buf[256]{};
    const std::size_t n = format_summary(buf, sizeof(buf), 1u, 1u, 10ULL, 2ULL, 1ULL, 0ULL, 10ULL, 0ULL);
    assert(n > 0);
    assert(std::strcmp(
        buf,
        "[building_eval_fast] enabled=1 shadow=1 calls=10 clamped=2 releases=1 "
        "null_refs=0 shadow_checked=10 shadow_mismatches=0\n") == 0);
    assert(format_summary(buf, 8, 1u, 0u, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL) == 0);
    assert(buf[0] == '\0');
}

void test_normal_and_clamp_and_refcount() {
    FakeBuilding bldg;
    FakeNode node, parent;
    FakeRef ref_b, ref_s;
    g_building = &bldg;
    g_node = &node;
    g_parent_node = &parent;
    store_pod<unsigned char*>(bldg.holder + kHolderRefPtrOff, ref_b.bytes);
    store_pod<unsigned char*>(bldg.bytes + kBuildingRefHolderOff, bldg.holder);

    alignas(16) unsigned char bt[0x200]{};
    alignas(16) unsigned char state[0x1a00]{};
    store_pod<unsigned char*>(bt + kBuildingTypeNodeOff, node.bytes);
    store_pod<unsigned char*>(node.bytes + kNodeParent218Off, parent.bytes);
    store_pod<unsigned char*>(state + kStateRefPtrOff, ref_s.bytes);

    // Case 1: valid building selects holder->+0x50; refcount starts at 1, returns to 1 (no destroy).
    bldg.valid = true;
    store_pod<std::int32_t>(ref_b.bytes + kRefCountOff, 1);
    store_pod<std::uint16_t>(node.bytes + kNodeKey1c2Off, 7u);
    ref_b.values[7u] = 25000LL;
    ref_b.values[99u] = 10000LL; // global_key16
    ref_b.values[13u] = 5000LL;  // key_b
    parent.has_parent = true;
    parent.tree_val = 15000LL;   // sum = 40000 < 100000
    node.key_b = 13u;

    reset_state();
    bool null_ref = false, clamped = false, released = false;
    const std::int64_t mult = 250000LL; // 2.5
    const std::int64_t res = eval_1868f70_core(bt, state, make_cb(99u, mult),
                                               &null_ref, &clamped, &released);
    assert(res == 15000LL + fixed_mul_100k(40000LL, mult));
    assert(load_pod<std::int32_t>(ref_b.bytes + kRefCountOff) == 1);
    assert(!null_ref && !clamped && !released);
    assert(g_destroy_calls == 0 && g_accum_calls == 1 && g_key_b_calls == 1);

    // Case 2: invalid building selects state+0x1928; sum >= 100000 clamps without calling key_b.
    bldg.valid = false;
    store_pod<std::int32_t>(ref_s.bytes + kRefCountOff, 2);
    ref_s.values[7u] = 90000LL;
    parent.tree_val = 20000LL; // sum = 110000 >= 100000
    reset_state();
    null_ref = clamped = released = false;
    const std::int64_t res2 = eval_1868f70_core(bt, state, make_cb(99u, mult),
                                                &null_ref, &clamped, &released);
    assert(res2 == kClampThreshold);
    assert(load_pod<std::int32_t>(ref_s.bytes + kRefCountOff) == 2);
    assert(!null_ref && clamped && !released);
    assert(g_key_b_calls == 0 && g_destroy_calls == 0);

    // Case 3: refcount starts at 0 -> single inc to 1, single dec to 0 triggers destroy ONCE!
    bldg.valid = true;
    store_pod<std::int32_t>(ref_b.bytes + kRefCountOff, 0);
    parent.has_parent = false;
    store_pod<std::uint16_t>(node.bytes + kNodeKey1c2Off, kInvalidKey16);
    node.key_b = kInvalidKey16;
    reset_state();
    null_ref = clamped = released = false;
    const std::int64_t res3 = eval_1868f70_core(bt, state, make_cb(99u, mult),
                                                &null_ref, &clamped, &released);
    assert(res3 == 10000LL);
    assert(load_pod<std::int32_t>(ref_b.bytes + kRefCountOff) == 0);
    assert(released && g_destroy_calls == 1 && g_last_destroyed == ref_b.bytes);
}

void test_fixed_mul_boundaries() {
    // Near/beyond safe fast-path bias 0xb504f333 and negative inputs.
    const std::int64_t vals[] = {
        0LL, 1LL, -1LL, 99999LL, 100000LL, -99999LL,
        0xb504f332LL, 0xb504f333LL, -0xb504f333LL, -0xb504f334LL,
        5000000000LL, -5000000000LL
    };
    for (std::int64_t s : vals) {
        for (std::int64_t m : vals) {
            const std::int64_t base_sum = 12345LL;
            const std::int64_t got = combine_eval_score(s, base_sum, m);
            if (s >= kClampThreshold) {
                assert(got == kClampThreshold);
            } else {
                const std::int64_t expect = wrap_add(base_sum, fixed_mul_100k(s, m));
                assert(got == expect);
            }
        }
    }
}

void test_refcount_zero_release_on_clamped_exit() {
    FakeBuilding bldg;
    FakeNode node, parent;
    FakeRef ref_b;
    g_building = &bldg;
    store_pod<unsigned char*>(bldg.holder + kHolderRefPtrOff, ref_b.bytes);
    store_pod<unsigned char*>(bldg.bytes + kBuildingRefHolderOff, bldg.holder);
    alignas(16) unsigned char bt[0x200]{};
    alignas(16) unsigned char state[0x1a00]{};
    store_pod<unsigned char*>(bt + kBuildingTypeNodeOff, node.bytes);
    store_pod<unsigned char*>(node.bytes + kNodeParent218Off, parent.bytes);
    store_pod<std::uint16_t>(node.bytes + kNodeKey1c2Off, 1u);
    store_pod<std::int32_t>(ref_b.bytes + kRefCountOff, 0);
    ref_b.values[1u] = kClampThreshold;
    parent.has_parent = false;

    reset_state();
    bool clamped = false, released = false;
    const std::int64_t got = eval_1868f70_core(bt, state, make_cb(2u, 100000LL),
                                               nullptr, &clamped, &released);
    assert(got == kClampThreshold && clamped && released && g_destroy_calls == 1);
}

} // namespace

int main() {
    test_env_and_summary();
    test_normal_and_clamp_and_refcount();
    test_fixed_mul_boundaries();
    test_refcount_zero_release_on_clamped_exit();
    std::printf("building_eval_fast_test PASS\n");
    return 0;
}
