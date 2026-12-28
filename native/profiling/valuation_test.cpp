#include "valuation.hpp"
#include <cassert>
#include <thread>

using namespace v3::valuation;
int main() {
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
