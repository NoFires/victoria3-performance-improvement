#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <cassert>
#include <cstring>
#include "schedule_trace.hpp"

int main() {
    using namespace v3::schedule_trace;
    auto& t = tasks[0];
    long long time = 10;
    bool sp = true;
    const auto single = [&] { return sp; };
    const auto clock = [&] { return time; };
    const auto sample = [&](Cpu& c) {
        c = {Count(time) * 10000, Count(time) * 20000};
        return true;
    };
    int runs = 0;
    auto run = [&] { ++runs; };
    measure(t.key, single, [&] {
        time += 4;
        wait([&] { wait([&] { time += 7; }, clock); }, clock);
        measure(t.key, single, run, clock, sample);
        wait([&] { time += 2; }, clock);
        time += 3;
    }, clock, sample);
    assert(!current && t.calls == 1 && t.wall == 16 && t.owner == 160000 && t.process == 320000);
    assert(t.waits == 2 && t.wait_ticks == 9 && t.after_wait == 3);
    measure(0, single, run, clock, sample);
    sp = false;
    measure(t.key, single, run, clock, sample);
    assert(runs == 3 && t.calls == 1 && !t.lost);
    sp = true;
    measure(t.key, single, [&] { sp = false; }, clock, sample);
    sp = true;
    measure(t.key, single, [] { ++v3::session_reset::g_session_gen; }, clock, sample);
    measure(t.key, single, run, clock, [](Cpu&) { return false; });
    measure(t.key, single, [&] { wait([&] { --time; }, clock); }, clock, sample);
    assert(runs == 4 && t.lost == 4 && t.calls == 1);
    try {
        measure(t.key, single, [] { throw 1; }, clock, sample);
        assert(false);
    } catch (int) { assert(!current); }
    char buf[1024]{};
    assert(!format(buf, sizeof buf));
    enabled = true;
    const auto written = format(buf, sizeof buf);
    assert(written == std::strlen(buf));
    assert(std::strstr(buf, "key=5c762b0 n=1 lost=4"));
    assert(std::strstr(buf, "owner_ms=16.000 process_ms=32.000 waits=2"));
    assert(std::strstr(buf, "key=5c73650 n=0"));
    assert(!format(buf, 10) && !buf[0]);
}
