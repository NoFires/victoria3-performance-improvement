#include "valuation.hpp"
#include <cassert>
#include <thread>

using namespace v3::valuation;

static void test_helpers() {
    int pool{};
    trace.start(2, &pool);
    const auto id = trace.token.load();
    unsigned lane = max_lanes;
    context.row = trace.enter(id, &pool, true, lane);
    assert(context.row && capture_candidate());
    const bool matched = capture_candidate();
    const auto work = [](bool captured) {
        assert(!context.row);
        {
            HelperScope disabled(false, 2, captured, 0);
            assert(!context.row);
        }
        // A worker may execute unrelated work while a candidate is active.
        context.kind1 = true;
        {
            HelperScope helper(true, 2, captured, captured ? 1 : 6);
            assert(context.row && !context.kind1 && !context.estimating);
            Evaluation evaluation(1);
            ++context.row->estimates;
            context.row->ticks += captured ? 7 : 11;
        }
        assert(!context.row && context.kind1);
    };
    std::thread a(work, matched), b(work, false);
    { Evaluation caller(0); }
    a.join();
    b.join();
    assert(context.row->evals == 1 && !context.row->kind1);
    context = {};
    trace.leave(id);
    trace.stop();
    assert(trace.ready() && !capture_candidate());
    Counts all, owned;
    helper_totals(2, all, owned);
    assert(all.evals == 2 && all.kind1 == 2 && all.estimates == 2 && all.ticks == 18);
    assert(owned.evals == 1 && owned.kind1 == 1 && owned.estimates == 1 && owned.ticks == 7);
    auto sum = trace.lanes[lane].row[2];
    sum.add(owned);
    assert(sum.candidates == 1 && sum.evals == 2 && sum.estimates == 1);
    { HelperScope stale(true, 2, true, 1); assert(!context.row && !trace.ready()); }
    trace.failed.store(false);
    { HelperScope invalid(true, capacity, false, 1); assert(!context.row && !trace.ready()); }
    trace.failed.store(false);
    { HelperScope no_helper(true, 2, false, 0); assert(!context.row && !trace.ready()); }
    trace.failed.store(false);
    { HelperScope invalid(true, 2, false, 7); assert(!context.row && !trace.ready()); }
    trace.failed.store(false);
}

int main() {
    test_helpers();
    int pool{}, other{};
    { Pass off(true, &pool); assert(!trace.token.load()); }
    const auto worker = [&] {
        unsigned lane = max_lanes;
        const auto id = trace.token.load();
        assert(!trace.enter(id, &other, true, lane));
        context.row = trace.enter(id, &pool, true, lane);
        assert(context.row);
        {
            Evaluation outer(1);
            { Evaluation inner(0); assert(!context.kind1); }
            assert(context.kind1);
        }
        assert(!context.kind1);
        context = {};
        trace.leave(id);
    };
    uint64_t old{};
    {
        Target target(479);
        { Pass skip(false, &pool); assert(!trace.token.load()); }
        Pass match(true, &pool);
        old = trace.token.load();
        std::thread a(worker), b(worker);
        a.join();
        b.join();
        assert(!trace.ready());
    }
    assert(selected == -1 && trace.ready() && trace.passes[479] == 1);
    Counts sum;
    for (auto& l : trace.lanes) sum.add(l.row[479]);
    assert(sum.candidates == 2 && sum.evals == 4 && sum.kind1 == 2);
    trace.start(479, &pool);
    unsigned lane = max_lanes;
    assert(!trace.enter(old, &pool, true, lane));
    trace.stop();
    assert(!trace.ready());
    trace.failed.store(false);
    trace.start(0, &pool);
    const auto id = trace.token.load();
    assert(trace.enter(id, &pool, true, lane));
    trace.stop();
    trace.leave(id);
    assert(!trace.ready());
    std::puts("valuation_test: ok");
}
