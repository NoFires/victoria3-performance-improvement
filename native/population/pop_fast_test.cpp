#include "pop_fast.hpp"
#include <cassert>
#include <cstdio>

int main() {
    using namespace v3::pop_fast::qualifications;
    int occ_a = 1, occ_b = 2, occ_c = 3;
    const void* types_arr[3] = {&occ_a, &occ_b, &occ_c};
    Q left_arr[3] = {1000000, 500000, 200000};
    Q right_arr[3] = {300000, 400000, 100000};
    Result res{};
    assert(predict(res, {left_arr, 3, 3}, {right_arr, 3, 3}, {types_arr, 3, 3},
                   &occ_a, &occ_b, 10, 5, 4));
    assert(res.left[1] == 100000 && res.right[1] == 800000);
    assert(res.left[0] == 600000 && res.right[0] == 700000);
    assert(res.left[2] == 120000 && res.right[2] == 180000);
    // Equal from == to takes destination branch.
    assert(predict(res, {left_arr, 3, 3}, {right_arr, 3, 3}, {types_arr, 3, 3},
                   &occ_a, &occ_a, 10, 5, 4));
    assert(res.left[0] == 600000 && res.right[0] == 700000);
    // Aliasing & out-of-range fallback.
    assert(!predict(res, {left_arr, 3, 3}, {left_arr, 3, 3}, {types_arr, 3, 3},
                    &occ_a, &occ_b, 10, 5, 4));
    assert(!predict(res, {left_arr, 3, 3}, {right_arr, 3, 3}, {types_arr, 3, 3},
                    &occ_a, &occ_b, 0, 5, 0));
    assert(!predict(res, {left_arr, 3, 3}, {right_arr, 3, 3}, {types_arr, 3, 3},
                    &occ_a, &occ_b, 10, 5, 11));

    std::puts("PASS pop_fast qualifications");
    return 0;
}
