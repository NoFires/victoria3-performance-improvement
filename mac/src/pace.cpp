#include "features.hpp"
#include "pace.hpp"
#include "runtime.hpp"
#include <ApplicationServices/ApplicationServices.h>
#include <atomic>
#include <cstdlib>
#include <pthread.h>
#include <unistd.h>

// During a tick the simulation thread offers the world lock to the renderer whenever this many
// milliseconds have passed since the last offer, then waits for the frame. The game ships with 1.
// The value is read in one place only: CRenderFrameIfNeeded's constructor (100e36244). Raising it
// changes when frames are drawn, never what is simulated.
namespace v3mac::pace {
namespace {

constexpr std::uintptr_t kInterval = 0x106c71c1c;
std::atomic<std::uint64_t> idle_polls, polls;

void* poll(void*) {
    pthread_setname_np("v3perf-pace");
    sleep(5);  // static initialisers of the game register this variable
    std::atomic_ref<int> interval(*at<int*>(kInterval));
    const int native = interval.load();
    const int idle = idle_interval(std::getenv("V3PERF_PACE_MS"));
    if (native < 0 || native >= idle) {
        log("pace inactive native=%d idle=%d", native, idle);
        return nullptr;
    }
    const bool always = std::getenv("V3PERF_PACE_ALWAYS");  // benchmarks: ignore the person at the keyboard
    log("pace native=%d ms idle=%d ms always=%d", native, idle, always);
    for (;;) {
        const double since = always ? kActiveSeconds : CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, kCGAnyInputEventType);
        const int wanted = multiplayer() ? native : choose(since, native, idle);
        if (interval.load(std::memory_order_relaxed) != wanted) interval.store(wanted, std::memory_order_relaxed);
        polls.fetch_add(1, std::memory_order_relaxed);
        idle_polls.fetch_add(wanted == idle, std::memory_order_relaxed);
        usleep(30000);
    }
}

} // namespace

void collect(std::vector<Symbol>&, std::vector<Hook>&) {}  // no hooks

void start() {
    pthread_t thread;
    if (!pthread_create(&thread, nullptr, poll, nullptr)) pthread_detach(thread);
}

void report() { log("pace polls=%llu idle=%llu", polls.load(), idle_polls.load()); }

} // namespace v3mac::pace
