#include "../src/pace.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

int main() {
    using namespace v3mac::pace;
    assert(idle_interval(nullptr) == 50 && idle_interval("") == 50 && idle_interval("x") == 50 && idle_interval("40ms") == 50);
    assert(idle_interval("0") == 0 && idle_interval("80") == 80 && idle_interval("-3") == 0 && idle_interval("5000") == 100);
    assert(choose(0, 1, 50) == 1 && choose(1.49, 1, 50) == 1 && choose(1.5, 1, 50) == 50 && choose(3600, 1, 50) == 50);
    assert(choose(-1, 1, 50) == 1 && choose(std::nan(""), 1, 50) == 1);
    std::puts("pace_test: ok");
}
