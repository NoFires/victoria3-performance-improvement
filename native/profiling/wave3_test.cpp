#include "wave3.hpp"

#include <cassert>
#include <cstring>
#include <thread>

namespace {
using namespace v3::wave3;

Batch sample() {
    Batch b{};
    b.states = 64;
    b.retries = 1;
    b.committed = 17;
    b.start = 10;
    b.wait_begin = 20;
    b.wait_end = 28;
    b.commit = 30;
    b.finish = 33;
    return b;
}

void batches() {
    Row r{};
    auto b = sample();
    std::thread helpers[max_helpers];
    for (unsigned i = 0; i < max_helpers; ++i)
        helpers[i] = std::thread([&b, i] { b.helper[i] = i % 2 ? 4 : 0; });
    for (auto& t : helpers) t.join();
    assert(r.add(b));
    assert(r.helper_states == 12 && r.states == 64 && r.helpers == 3);
    assert(r.retries == 1 && r.committed == 17);
    assert(r.parallel_ticks == 20 && r.wait_ticks == 8 && r.commit_ticks == 3);
    // A dispatch can complete entirely on the calling thread.
    b = sample();
    b.wait_end = b.wait_begin;
    b.committed = 0;
    b.finish = b.commit;
    assert(r.add(b));
    assert(r.parallel == 2 && r.states == 128 && r.helper_states == 12 && r.helpers == 3);
    assert(r.wait_ticks == 8 && r.commit_ticks == 3 && r.committed == 17);
    b.helper[0] = 65;
    assert(!r.add(b));
    b = sample();
    b.commit = b.wait_end - 1;
    assert(!r.add(b));
    b = sample();
    b.start = b.wait_begin = b.wait_end = b.commit;
    assert(!r.add(b));
    b = sample();
    b.retries = 65;
    assert(!r.add(b));
    b = sample();
    b.committed = 65;
    assert(!r.add(b));
    assert(r.parallel == 2);
    r.parallel_ticks = INT64_MAX - r.commit_ticks;
    assert(!r.add(sample()));
}

void concurrent_entries() {
    Trace t;
    assert(Call(t).index == capacity);
    t.begin(0);
    assert(!t.ready());
    std::thread workers[6];
    for (auto& worker : workers) {
        worker = std::thread([&] {
            for (unsigned j = 0; j < 1000; ++j) {
                Call call(t);
                assert(call.index == 0);
            }
        });
    }
    for (auto& worker : workers) worker.join();
    t.end();
    assert(t.ready() && t.rows[0].calls == 6000);
    assert(Call(t).index == capacity);
    for (unsigned i = 1; i < capacity; ++i) {
        t.begin(i);
        { Call call(t); assert(call.index == i); }
        t.end();
        assert(t.ready() && t.rows[i].calls == 1);
    }
    assert(!t.write(stdout, capacity) && !t.write(nullptr, 0));
    // An inconsistent publication count must never extend the backing array.
    t.sealed.store(capacity + 1);
    assert(!t.write(stdout, capacity));
    t.sealed.store(capacity);
    t.begin(capacity);
    assert(!t.ready());
}

void csv_columns() {
    Trace t;
    t.begin(0);
    {
        Call dispatched(t), fallback(t);
        auto b = sample();
        b.helper[1] = 4;
        b.helper[4] = 7;
        b.retries = 6;
        assert(t.rows[dispatched.index].add(b));
    }
    t.end();
    t.begin(1);
    t.end();
    // The fragment shares its line with counters written by valuation.cpp.
    FILE* out = std::tmpfile();
    assert(out && t.write(out, 0) && t.write(out, 1));
    std::rewind(out);
    char text[128]{};
    assert(std::fgets(text, sizeof(text), out));
    assert(std::strcmp(text, ",2,1,64,53,11,6,2,8,3,20,17,0,0,0,0,0,0,0,0,0,0,0") == 0);
    assert(std::fgetc(out) == EOF);
    std::fclose(out);
}

void invalid_frames() {
    Trace t;
    t.begin(0);
    {
        Call in_flight(t);
        t.end();
        assert(!t.ready());
    }
    assert(!t.ready() && !t.write(stdout, 0));
    Trace skipped;
    skipped.begin(1);
    assert(!skipped.ready());
    Trace overflow;
    overflow.begin(0);
    overflow.gate.fetch_add(UINT32_MAX);
    assert(Call(overflow).index == capacity && overflow.failed.load());
}
} // namespace

int main() {
    batches();
    concurrent_entries();
    csv_columns();
    invalid_frames();
    std::puts("Wave 3: dispatch, helper work, timings, concurrent admission and sealing OK");
}
