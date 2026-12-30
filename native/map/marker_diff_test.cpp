#include "marker_diff.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <vector>

template<class T>
void check_width() {
    using v3::marker_diff::List;
    constexpr unsigned W = sizeof(T);
    for (int n : {0, 1, 7, 8, 9, 16, 64}) {
        std::vector<T> a(static_cast<size_t>(n));
        std::vector<T> b(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            a[i] = static_cast<T>(i * 3 + 1);
            b[i] = a[i];
        }
        List la{a.empty() ? nullptr : a.data(), n, n};
        List lb{b.empty() ? nullptr : b.data(), n, n};
        assert(v3::marker_diff::unchanged<W>(&la, &lb));
        if (n == 0) {
            List lb_nonnull{reinterpret_cast<const void*>(0x2000), 0, 0};
            assert(v3::marker_diff::unchanged<W>(&la, &lb_nonnull));
            assert(v3::marker_diff::unchanged<W>(&lb_nonnull, &la));
            assert(!v3::marker_diff::unchanged<W>(&la, &la));
            List neg{nullptr, 0, -1};
            assert(!v3::marker_diff::unchanged<W>(&neg, &lb));
            List bad_cap{nullptr, -1, 0};
            assert(!v3::marker_diff::unchanged<W>(&bad_cap, &lb));
        } else {
            // Same list struct
            assert(!v3::marker_diff::unchanged<W>(&la, &la));
            // Overlapping backing store
            assert(!v3::marker_diff::unchanged<W>(&la, &la));
            List lo{a.data(), n, n};
            assert(!v3::marker_diff::unchanged<W>(&la, &lo));
            // Invalid capacity
            List bad_cap{a.data(), n - 1, n};
            assert(!v3::marker_diff::unchanged<W>(&bad_cap, &lb));
            assert(!v3::marker_diff::unchanged<W>(&la, &bad_cap));
            // Null pointer
            List null_d{nullptr, n, n};
            assert(!v3::marker_diff::unchanged<W>(&null_d, &lb));
            assert(!v3::marker_diff::unchanged<W>(&la, &null_d));
            assert(!v3::marker_diff::unchanged<W>(nullptr, &lb));
            assert(!v3::marker_diff::unchanged<W>(&la, nullptr));
            // Different count
            List short_b{b.data(), n, n - 1};
            assert(!v3::marker_diff::unchanged<W>(&la, &short_b));
            // Reversed order (differs when n >= 2)
            std::vector<T> rev(b.rbegin(), b.rend());
            List lrev{rev.data(), n, n};
            assert(v3::marker_diff::unchanged<W>(&la, &lrev) == (n == 1));
            // Last element difference
            b.back() ^= 1;
            assert(!v3::marker_diff::unchanged<W>(&la, &lb));
            b.back() ^= 1;
            // High-bit difference
            b[0] ^= static_cast<T>(1ULL << (W * 8 - 1));
            assert(!v3::marker_diff::unchanged<W>(&la, &lb));
            b[0] ^= static_cast<T>(1ULL << (W * 8 - 1));
            // Duplicates identical still hit
            std::vector<T> d1(static_cast<size_t>(n), static_cast<T>(42));
            std::vector<T> d2(static_cast<size_t>(n), static_cast<T>(42));
            List ld1{d1.data(), n, n};
            List ld2{d2.data(), n, n};
            assert(v3::marker_diff::unchanged<W>(&ld1, &ld2));
        }
    }
    // Partial overlap
    std::vector<T> buf(24, static_cast<T>(7));
    List p1{buf.data(), 10, 10};
    List p2{buf.data() + 9, 10, 10};
    assert(!v3::marker_diff::unchanged<W>(&p1, &p2));
    List p3{buf.data() + 10, 10, 10};
    assert(v3::marker_diff::unchanged<W>(&p1, &p3));
}

int main() {
    check_width<uint32_t>();
    check_width<uint64_t>();
    std::puts("PASS marker diff unchanged<4> and unchanged<8> boundary checks");
}
