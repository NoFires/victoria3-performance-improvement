#include "fast_paths.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <bit>
#include <cassert>
#include <climits>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace v3::ai;

namespace {
struct MockState {
    bool g1 = false, g2 = false, leader = false, same_bloc = false, member = false;
    const void* actor = nullptr;
    const void* target = nullptr;
    const void* manager = nullptr;
    const void* bloc = reinterpret_cast<const void*>(0x12340);
    u32 target_id = 0xCAFEBABEu;
    std::string trace;
};

MockState* g_mock = nullptr;

bool mock_g1(const Scope* s) {
    assert(s->a == g_mock->actor && s->b == g_mock->target && s->manager == g_mock->manager);
    g_mock->trace += '1';
    return g_mock->g1;
}
bool mock_g2(const Scope* s) {
    assert(s->a == g_mock->actor && s->b == g_mock->target && s->manager == g_mock->manager);
    g_mock->trace += '2';
    return g_mock->g2;
}
bool mock_leader(const void* const* p) {
    assert(*p == g_mock->actor);
    g_mock->trace += 'L';
    return g_mock->leader;
}
bool mock_same_bloc(const Pair* p) {
    assert(p->a == g_mock->target && p->b == g_mock->actor);
    g_mock->trace += 'S';
    return g_mock->same_bloc;
}
const void* mock_resolve(const u32* id) {
    assert(*id == g_mock->target_id);
    g_mock->trace += 'R';
    return g_mock->bloc;
}
bool mock_member(const Pair* p) {
    assert(p->a == g_mock->bloc && p->b == g_mock->actor);
    g_mock->trace += 'M';
    return g_mock->member;
}

static void test_diplomacy() {
    alignas(8) unsigned char action[0x80]{};
    alignas(8) unsigned char actor[0x120]{};
    alignas(8) unsigned char target[0x120]{};
    int manager = 0;
    MockState st;
    st.actor = actor;
    st.target = target;
    st.manager = &manager;
    std::memcpy(target + 0x118, &st.target_id, sizeof(st.target_id));
    g_mock = &st;
    Native native{mock_g1, mock_g2, mock_leader, mock_same_bloc, mock_resolve, mock_member};

    for (std::uint64_t bits = 0; bits < 32; ++bits) {
        std::memcpy(action + 0x70, &bits, sizeof(bits));
        for (int mask = 0; mask < 64; ++mask) {
            st.g1 = (mask & 1) != 0;
            st.g2 = (mask & 2) != 0;
            st.leader = (mask & 4) != 0;
            st.same_bloc = (mask & 8) != 0;
            st.member = (mask & 16) != 0;
            st.trace.clear();
            Result out{0, 0};
            assert(evaluate_diplomacy(0x15ebc00u, action, actor, target, &out, nullptr, &manager, native));

            // Independent reference matching 0x17B3E40 two-pass semantics
            std::string ref_trace;
            Result ref{0, 0};
            if (bits == 0 || (bits & 1u)) {
                ref = {0, 0};
            } else {
                bool ok = false;
                u32 fail_pri = 0, fail_reason = 0;
                auto record = [&](u32 p, u32 r) {
                    if (p > fail_pri) { fail_pri = p; fail_reason = r; }
                };
                if (bits & 2u) {
                    ref_trace += '1';
                    if (st.g1) ok = true; else record(3000u, 2u);
                }
                if (!ok && (bits & 4u)) {
                    ref_trace += '2';
                    if (st.g2) ok = true; else record(3000u, 2u);
                }
                if (!ok && (bits & 8u)) {
                    ref_trace += 'L';
                    if (st.leader) {
                        ref_trace += 'S';
                        if (st.same_bloc) ok = true; else record(3000u, 2u);
                    } else record(3000u, 2u);
                }
                if (!ok && (bits & 16u)) {
                    ref_trace += 'R';
                    ref_trace += 'M';
                    if (st.member) ok = true; else record(2000u, 5u);
                }
                if (!ok) ref = {fail_pri, fail_reason};
            }
            assert(out.priority == ref.priority && out.reason == ref.reason);
            assert(st.trace == ref_trace);
        }
    }

    // Guard rejections
    Result out{0, 0};
    std::uint64_t b = 1;
    std::memcpy(action + 0x70, &b, sizeof(b));
    assert(!evaluate_diplomacy(0x15ebc01u, action, actor, target, &out, nullptr, &manager, native));
    assert(!evaluate_diplomacy(0x15ebc00u, action, actor, target, &out, &manager, &manager, native));
    assert(!evaluate_diplomacy(0x15ebc00u, nullptr, actor, target, &out, nullptr, &manager, native));
    assert(!evaluate_diplomacy(0x15ebc00u, action, nullptr, target, &out, nullptr, &manager, native));
    assert(!evaluate_diplomacy(0x15ebc00u, action, actor, nullptr, &out, nullptr, &manager, native));
    assert(!evaluate_diplomacy(0x15ebc00u, action, actor, target, nullptr, nullptr, &manager, native));
    out = {1, 0};
    assert(!evaluate_diplomacy(0x15ebc00u, action, actor, target, &out, nullptr, &manager, native));
    out = {0, 0};
    assert(evaluate_diplomacy(0x15ebc00u, action, actor, target, &out, nullptr, nullptr, native));
    b = 2; std::memcpy(action + 0x70, &b, sizeof(b));
    assert(!evaluate_diplomacy(0x15ebc00u, action, actor, target, &out, nullptr, nullptr, native));
    b = 32; std::memcpy(action + 0x70, &b, sizeof(b));
    assert(!evaluate_diplomacy(0x15ebc00u, action, actor, target, &out, nullptr, &manager, native));
    g_mock = nullptr;
}

int64_t ref_isqrt(int64_t n) {
    if (n <= 1) return n;
    int64_t r = int64_t(1) << ((63 - std::countl_zero(uint64_t(n))) / 2 + 1);
    for (;;) {
        const int64_t next = (n / r + r) / 2;
        if (next >= r) return r;
        r = next;
    }
}

static void test_isqrt() {
    const unsigned saved = _mm_getcsr();
    std::vector<int64_t> samples{INT64_MIN, -2, -1, 0, 1, 2, 3, 4, INT64_MAX};
    std::mt19937_64 rng(42);
    for (int i = 0; i < 512; ++i) {
        samples.push_back(INT64_MIN + i);
        samples.push_back(INT64_MAX - i);
        const int64_t root = 3037000499LL - i;
        for (int d : {-2, -1, 0, 1, 2}) samples.push_back(root * root + d);
    }
    for (int i = 1; i < 63; ++i)
        for (int d : {-1, 0, 1}) samples.push_back((int64_t(1) << i) + d);
    for (int i = 0; i < 10000; ++i) {
        uint64_t root = rng() % 3037000500ULL;
        for (int d : {-1, 0, 1}) samples.push_back(int64_t(root * root) + d);
        int64_t pos = static_cast<int64_t>(rng() & INT64_MAX);
        samples.push_back(pos);
        samples.push_back(-pos);
    }
    for (auto rounding : {_MM_ROUND_NEAREST, _MM_ROUND_UP, _MM_ROUND_DOWN, _MM_ROUND_TOWARD_ZERO}) {
        for (auto precision : {0u, static_cast<unsigned>(_MM_MASK_INEXACT),
                               static_cast<unsigned>(_MM_MASK_INEXACT | _MM_EXCEPT_INEXACT),
                               static_cast<unsigned>(_MM_MASK_INEXACT | _MM_EXCEPT_INVALID | _MM_EXCEPT_DIV_ZERO)}) {
            const unsigned mode = ((saved | _MM_MASK_MASK) & ~(_MM_ROUND_MASK | _MM_MASK_INEXACT | _MM_EXCEPT_MASK)) |
                                  rounding | precision;
            _mm_setcsr(mode);
            for (int64_t n : samples) {
                int64_t out = 0;
                const bool handled = fast_isqrt(n, out);
                assert(_mm_getcsr() == mode);
                if (n <= 1 || (precision & _MM_MASK_INEXACT)) {
                    assert(handled && out == ref_isqrt(n));
                    if (n > 1) {
                        const uint64_t r = static_cast<uint64_t>(out);
                        assert(r * r <= uint64_t(n) && (r + 1) * (r + 1) > uint64_t(n));
                    }
                } else {
                    assert(!handled);
                }
            }
            _mm_setcsr(saved);
        }
    }
}
} // namespace

int main() {
    test_diplomacy();
    test_isqrt();
    std::puts("PASS diplomacy (2048 combos + guards) and fast_isqrt (16 MXCSR modes)");
}
