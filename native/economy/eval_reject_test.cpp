#include "eval_reject.hpp"
#include "invest_priority_fast.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <thread>

namespace ip = v3::invest_priority_fast;
using namespace v3::eval_reject;

namespace {

struct Candidate {
    bool preferred, has_any, positive58;
};

// Reference the restoring exits of commit_one_state, before score jitter.
Reason reference(Candidate cand, bool bit7, bool er45, bool home, int kind, bool below) {
    const bool bad_home = kind != 2 && home && below;
    if (bit7) {
        if (!er45 && cand.preferred) return Reason::priority;
    } else if (cand.has_any && !bad_home && cand.positive58) {
        return home ? Reason::domestic : Reason::foreign;
    }
    return Reason::none;
}

void test_gates() {
    for (int kind = -1; kind <= 3; ++kind) {
        for (int bits = 0; bits < 8; ++bits) {
            const bool expected = bits == 4 && (kind == 0 || kind == 1 || kind == 2);
            assert(allowed(bits & 1, bits & 2, bits & 4, kind) == expected);
        }
    }
    assert(decide(true, true, false, false, false, false, -1, false) == Reason::none);
    assert(decide(false, false, false, true, true, false, 3, true) == Reason::none);
    assert(stable(Reason::priority) && stable(Reason::foreign));
    assert(!stable(Reason::domestic) && !stable(Reason::none));
}

void test_batch() {
    bool domestic_changed = false;
    for (unsigned bits = 0; bits < 128; ++bits) {
        const Candidate cand{bool(bits & 1), bool(bits & 2), bool(bits & 4)};
        const bool bit7 = bits & 8, home = bits & 16, er45 = bits & 32, below = bits & 64;
        for (int kind = 0; kind <= 2; ++kind) {
            const Reason reason = decide(bit7, cand.preferred, er45, cand.has_any,
                                         cand.positive58, home, kind, below);
            assert(reason == reference(cand, bit7, er45, home, kind, below));
            if (reason == Reason::none) continue;

            // A previous state may win after this slot was precomputed.
            // Check every possible update to the three candidate fields.
            for (unsigned prev = 0; prev < 8; ++prev) {
                const bool pref = prev & 1, low = prev & 2, positive = prev & 4;
                for (int mode = 0; mode <= 2; ++mode) {
                    if (reference(cand, bit7, pref, home, mode, low) != Reason::none) continue;
                    const Candidate winner{pref, mode != 2 && home && low, positive};
                    const Reason live = reference(winner, bit7, er45, home, kind, below);
                    if (stable(reason)) assert(live == reason);
                    if (reason == Reason::domestic && live == Reason::none) domestic_changed = true;
                }
            }
        }
    }
    assert(domestic_changed);
}

void test_draws(std::uint32_t seed) {
    // The flag check precedes a possible mode draw even if both scores
    // can be discarded. A restoring exit consumes no jitter or tie draw.
    std::uint32_t rng[2]{UINT32_MAX, seed};
    std::uint32_t expected[2]{UINT32_MAX, seed};
    constexpr std::int64_t thresholds[]{-1, 0, 5000000, ip::kModePrngMaxScaled};
    for (unsigned i = 0; i < 1024; ++i) {
        const bool flag81 = i & 1, pass = i & 2, draw = i & 4;
        const auto threshold = thresholds[(i >> 3) & 3];
        const bool bit7 = i & 32, home = i & 64;
        const bool below = i & 128;
        const Candidate cand{true, true, true};
        int kind = 1;
        if (ip::slot_passes_flag81(flag81, pass)) {
            if (draw && ip::pick_mode_from_prng(rng, threshold)) kind = 2;
            const Reason reason = decide(bit7, true, false, true, true, home, kind, below);
            if (reason == Reason::none) {
                ip::prng_jitter_factor(rng, 10000);
                ip::prng_jitter_factor(rng, 10000);
            }
        }
        if (!flag81 || pass) {
            int selected = 1;
            if (draw) {
                const auto scaled = ((ip::prng_next_u32(expected) & 0x7fffffffu) % 100000u) * 100u;
                if (scaled <= threshold) selected = 2;
            }
            assert(kind == selected);
            if (reference(cand, bit7, false, home, selected, below) == Reason::none)
                expected[0] += 2; // Simulate a positive score with jitter and no tie.
        }
        assert(rng[0] == expected[0] && rng[1] == expected[1]);
    }
}

} // namespace

int main() {
    test_gates();
    test_batch();
    std::thread other(test_draws, 0x31415926u);
    test_draws(0x12345678u);
    other.join();
    std::puts("PASS eval_reject gates, batch stability and ordered mode draws");
}
