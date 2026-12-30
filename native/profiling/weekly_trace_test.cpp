#include "weekly_trace.hpp"
#include "weekly_cost.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using v3::weekly::Frame;
using v3::weekly::Row;

Row& find(Frame& f, std::uintptr_t key) {
    for (auto& row : f.rows) if (row.key == key) return row;
    assert(false);
    return f.rows[0];
}

void intervals() {
    Frame f;
    assert(!f.valid());
    f.end = 5;
    assert(!f.valid());
    f.begin = 5;
    assert(!f.valid());
    f.begin = 6;
    assert(!f.valid());
    f.begin = 1;
    assert(f.valid());
    f.add(16, 1);
    f.add(16, 0);
    f.add(32, 3);
    f.nested = 7;
    assert(f.valid() && find(f, 16).calls == 2 && find(f, 16).ticks == 1);
    f.add(16, 1);
    assert(!f.valid());
    f.end = 6;
    assert(f.valid());
    find(f, 16).ticks = -1;
    assert(!f.valid());
}

void rejection() {
    Frame f;
    f.begin = 1;
    f.end = INT64_MAX;
    assert(!f.add(0, 0));
    assert(!f.add(11, -1));
    assert(f.lost == 2 && !f.valid());
    for (auto& row : f.rows) assert(!row.key && !row.calls && !row.ticks);
    f.lost = UINT32_MAX;
    f.add(0, 0);
    assert(f.lost == UINT32_MAX);

    Frame g;
    g.add(16, INT64_MAX - 1);
    g.add(16, 1);
    g.add(16, 1);
    assert(g.lost == 1 && find(g, 16).ticks == INT64_MAX && find(g, 16).calls == 2);
    g.add(32, 1);
    find(g, 32).calls = UINT32_MAX;
    g.add(32, 1);
    assert(g.lost == 2 && find(g, 32).ticks == 1 && find(g, 32).calls == UINT32_MAX);

    Frame h;
    h.begin = 1;
    h.end = INT64_MAX;
    h.add(16, INT64_MAX - 1);
    assert(h.valid());
    h.add(32, 2);
    assert(!h.valid());
}

void collisions() {
    Frame f;
    f.begin = 1;
    f.end = 24;
    // Both keys hash to the last slot. The second must wrap to slot zero.
    Row* a = f.add(5168, 5);
    Row* b = f.add(10336, 6);
    assert(a == &f.rows[Frame::capacity - 1] && b == &f.rows[0]);
    a->queue_ticks = 5;
    a->queue_calls = 3;
    assert(f.add(5168, 7) == a);
    assert(a->ticks == 12 && b->ticks == 6);
    assert(a->queue_calls == 3 && a->queue_ticks == 5 && b->queue_ticks == 0);
    a->queue_ticks = 13;
    assert(!f.valid());
    a->queue_ticks = 12;
#if UINTPTR_MAX > UINT32_MAX
    constexpr std::uintptr_t high = (std::uintptr_t{1} << 32) + 5168;
    f.add(high, 5);
    assert(find(f, high).ticks == 5 && find(f, 5168).ticks == 12);
#endif
    assert(f.valid());
}

void score_spans() {
    Frame f;
    f.begin = 1;
    f.end = 11;
    auto& r = *f.add(16, 10);
    r.queue_ticks = 4;
    r.queue_calls = 1;
    r.score_ticks = r.mode2_ticks = 6;
    r.score_calls = r.mode2_calls = 2;
    assert(f.valid());
    const Row good = r;
    auto reject = [&](std::uint64_t Row::*field, std::uint64_t value) {
        r.*field = value;
        assert(!f.valid());
        r = good;
    };
    reject(&Row::queue_calls, 0);
    reject(&Row::mode2_calls, 0);
    reject(&Row::mode2_calls, 3);
    reject(&Row::mode2_ticks, 7);
    reject(&Row::score_ticks, 7);
    reject(&Row::score_ticks, UINT64_MAX);
    reject(&Row::queue_ticks, UINT64_MAX);
    r.mode2_ticks = r.mode2_calls = r.score_calls = 0;
    assert(!f.valid());
    r = good;
    r.queue_ticks = r.score_ticks = r.mode2_ticks = 0;
    assert(f.valid());

    Frame mismatch;
    mismatch.begin = 1;
    mismatch.end = 16;
    auto& single = *mismatch.add(16, 15);
    single.score_calls = single.mode2_calls = 1;
    single.score_ticks = 15;
    single.mode2_ticks = 1;
    assert(!mismatch.valid());
    single.mode2_ticks = 15;
    assert(mismatch.valid());

    Frame empty;
    empty.begin = 1;
    empty.end = 2;
    constexpr std::uint64_t Row::* fields[] = {
        &Row::queue_calls, &Row::queue_ticks, &Row::score_calls,
        &Row::score_ticks, &Row::mode2_calls, &Row::mode2_ticks
    };
    for (auto field : fields) {
        empty.rows[0].*field = 1;
        assert(!empty.valid());
        empty.rows[0].*field = 0;
    }
    assert(empty.valid());
}

void capacity() {
    Frame f;
    f.begin = 1;
    f.end = 1 + Frame::capacity * 3;
    for (unsigned i = 1; i <= Frame::capacity; ++i) f.add(i * 16, 1);
    for (unsigned i = Frame::capacity; i; --i) f.add(i * 16, 2);
    for (const auto& row : f.rows) assert(row.key && row.calls == 2 && row.ticks == 3);
    assert(f.valid());
    assert(!f.add(17, 0));
    assert(f.lost == 1 && !f.valid());
    f.add(16, 0);
    assert(find(f, 16).calls == 3 && f.lost == 1);
}
void timeline_bounds() {
    v3::profiling::TaskTrace trace;
    Frame frame;
    frame.begin = 100;
    frame.end = 200;
    assert(!trace.enabled() && !trace.reserve(0));
    assert(frame.record({101, 102, 1}, trace) && !trace.enabled());
    assert(trace.reserve(2) && !trace.reserve(2));
    assert(frame.record({103, 110, 1}, trace));
    assert(frame.record({110, 110, 2}, trace));
    assert(frame.valid() && find(frame, 1).ticks == 8);
    assert(!frame.record({111, 112, 2}, trace) && !frame.valid());
    v3::profiling::TaskTrace overlap;
    assert(overlap.reserve(3) && overlap.append({101, 110, 1}));
    assert(!overlap.append({109, 115, 2}));
    assert(!overlap.append({112, 111, 2}));
    assert(!overlap.append({111, 115, 0}));
}

void publication() {
    constexpr v3::weekly::Window window{24, 1464};
    constexpr int ticks = 240, n = ticks + 3;
    std::unique_ptr<Frame[]> frames;
    for (int i = 0; i < ticks; ++i) {
        v3::wave3::begin(i);
        v3::wave3::end();
    }
    v3::profiling::TaskTrace timeline;
    const auto capture = [&] {
        frames = std::make_unique<Frame[]>(n);
        for (int i = 0; i < n; ++i) {
            frames[i].begin = 1;
            frames[i].end = 2;
        }
        assert(timeline.reserve(1) && timeline.append({1, 2, 16}));
    };
    int tasks{}, values{}, summaries{};
    const auto flush = [&](v3::weekly::Publication& output) {
        output.flush(window, frames, n, timeline,
            [&] { assert(timeline.ready()); return ++tasks > 1; },
            [&] { return ++values > 1; },
            [&] { assert(frames); return ++summaries > 1; });
    };
    for (auto* failure : {&v3::valuation::trace.failed, &v3::wave3::trace.failed}) {
        v3::weekly::Publication invalid;
        capture();
        failure->store(true);
        flush(invalid);
        flush(invalid);
        assert(invalid.stopped && !tasks && !values && !summaries);
        assert(!frames && !timeline.enabled());
        failure->store(false);
    }
    v3::weekly::Publication output;
    capture();
    flush(output);
    assert(!output.stopped && tasks == 1 && !values && !summaries && frames && timeline.ready());
    flush(output);
    assert(!output.stopped && tasks == 2 && values == 1 && !summaries);
    assert(frames && !timeline.enabled());
    flush(output);
    assert(!output.stopped && tasks == 2 && values == 2 && summaries == 1 && frames);
    flush(output);
    flush(output);
    assert(output.stopped && tasks == 2 && values == 2 && summaries == 2);
    assert(!frames && !timeline.enabled());
}

// Feed both native serializers to the offline Python reader in tests.bootstrap.
bool fixture(bool tasks) {
    constexpr int n = 60 * 4 + 3;
    auto frames = std::make_unique<Frame[]>(n);
    v3::profiling::TaskTrace trace;
    if (!trace.reserve(n * 2)) return false;
    for (int i = 0; i < n; ++i) {
        auto& frame = frames[i];
        frame.hour = 18 + 6 * i;
        frame.after = frame.hour + 6;
        const auto t = frame.begin = 1'000'000 + 200'000 * i;
        frame.end = t + 50'000;
        if (!frame.record({t + 100, t + 3100 + i, 0x1af}, trace) ||
            !frame.record({t + 4000, t + 6000, 0x1af}, trace)) return false;
    }
    if (tasks) return trace.write(stdout, 1'000'000);
    return v3::weekly::write_trace(stdout, 17, 1'000'000, {24, 1464}, frames.get(), n);
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && !std::strcmp(argv[1], "--tasks")) return fixture(true) ? 0 : 1;
    if (argc == 2 && !std::strcmp(argv[1], "--week")) return fixture(false) ? 0 : 1;
    timeline_bounds();
    publication();
    using v3::weekly::read_window;
    v3::weekly::Window window;
    assert(read_window(L"24,2904", window) && window.start == 24 && window.end == 2904);
    assert(read_window(L"120,1560", window) && window.start == 120 && window.end == 1560);
    for (const auto* text : {L"", L"-24,2856", L"0,2880", L"25,2905", L"24,2910",
                             L"24,2904x", L"24,24", L"24,48", L"24,4294967296",
                             L"2147480760,2147483640"})
        assert(!read_window(text, window));
    assert(!read_window(nullptr, window));
    using namespace v3::weekly;
    Detail detail;
    active_detail = &detail;
    {
        Child outer;
        Child{}.queue(13);
        outer.score(2, 19);
    }
    {
        Child outer;
        Child{}.score(2, 7);
        outer.queue(10);
    }
    try {
        Child unwind;
        throw 1;
    } catch (int) {}
    Child{}.score(0, 3);
    assert(active_detail == &detail);
    active_detail = nullptr;
    Child{}.queue(100);
    assert(detail.queue.ticks == 10 && detail.queue.calls == 1);
    assert(detail.score.ticks == 22 && detail.score.calls == 2);
    assert(detail.mode2.ticks == 19 && detail.mode2.calls == 1);
    intervals();
    rejection();
    collisions();
    score_spans();
    capacity();
    std::puts("weekly_trace_test: intervals, aggregation, capacity and rejection passed");
}
