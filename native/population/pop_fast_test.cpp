#include "pop_fast.hpp"
#include <array>
#include <cassert>
#include <cstdio>

template<bool InPlace>
void check_transfer() {
    using namespace v3::pop_fast::qualifications;
    const auto transfer = v3::pop_fast::qualifications::transfer<InPlace>;
    int occ_a = 1, occ_b = 2, occ_c = 3;
    std::array<const void*, limit + 1> types{&occ_a, &occ_b, &occ_c};
    std::array<Q, limit + 2> x{11, 1000000, 500000, 200000, 12};
    std::array<Q, limit + 2> y{21, 300000, 400000, 100000, 22};
    View a{x.data() + 1, limit, 3}, b{y.data() + 1, limit, 3}, db{types.data(), limit, 3};
    assert(transfer(a, b, db, &occ_a, &occ_b, 10, 5, 4));
    assert(x[1] == 600000 && y[1] == 700000);
    assert(x[2] == 100000 && y[2] == 800000);
    assert(x[3] == 120000 && y[3] == 180000);
    assert(x[0] == 11 && x[4] == 12 && y[0] == 21 && y[4] == 22);

    // Equal from == to takes destination branch.
    a.count = b.count = db.count = 1;
    assert(transfer(a, b, db, &occ_a, &occ_a, 10, 5, 4));
    assert(x[1] == 200000 && y[1] == 900000);
    assert(x[2] == 100000 && y[2] == 800000);
    assert(transfer(a, b, db, &occ_a, &occ_b, 1, 2, 0));
    assert(x[1] == scale && y[1] == 2 * scale);

    types.fill(&occ_c);
    x.fill(maximum * scale);
    y.fill(maximum * scale);
    a.count = b.count = db.count = limit;
    const auto reject = [&](Q source = maximum, Q target = maximum, Q moved = maximum) {
        const auto old_x = x, old_y = y;
        const auto old_types = types;
        assert(!transfer(a, b, db, &occ_a, &occ_b, source, target, moved));
        assert(x == old_x && y == old_y && types == old_types);
    };
    // A late rejection must leave every entry intact for the original function.
    types[limit - 1] = nullptr;
    reject();
    types[limit - 1] = &occ_c;
    x[limit] = -1;
    reject();
    x[limit] = maximum * scale;
    y[limit] = maximum * scale + 1;
    reject();
    y[limit] = maximum * scale;
    b.data = x.data() + 2;
    reject();
    b.data = y.data() + 1;
    db.data = a.data;
    reject();
    db.data = types.data();
    db.capacity = limit - 1;
    reject();
    db.capacity = limit;
    db.count = limit - 1;
    reject();
    a.count = b.count = db.count = 0;
    reject();
    a.capacity = b.capacity = db.capacity = limit + 1;
    a.count = b.count = db.count = limit + 1;
    reject();
    a.capacity = b.capacity = db.capacity = limit;
    a.count = b.count = db.count = limit;
    reject(0, 5, 0);
    reject(10, -1, 0);
    reject(10, 5, -1);
    reject(10, 5, 11);
    reject(maximum + 1);
    reject(maximum, maximum + 1);
    assert(transfer(a, b, db, &occ_a, &occ_b, maximum, maximum, maximum));
    for (int i = 1; i <= limit; ++i)
        assert(x[i] == 0 && y[i] == 2 * maximum * scale);
    assert(x.front() == maximum * scale && x.back() == maximum * scale);
    assert(y.front() == maximum * scale && y.back() == maximum * scale);
}

int main() {
    check_transfer<true>();
    check_transfer<false>();
    std::puts("PASS pop_fast qualifications");
    return 0;
}
