#pragma once

#include <algorithm>
#include <cstdint>

namespace v3 {
// Victoria 3 1.15.3 WaitSlot. The only writer remains the game's own notify function.
struct WaitSlot {
    unsigned char sync[0x98];
    unsigned char state;
    unsigned char padding[7];

    unsigned status() const { return __atomic_load_n(&state, __ATOMIC_ACQUIRE); }
};
static_assert(sizeof(WaitSlot) == 0xa0);

struct Batch {
    WaitSlot* slots;
    int count;

    // Once every slot has a pending wake, a further broadcast adds no work.
    // With a racing sleeper we still take the native lock and set its pending bit.
    template<class Signal>
    void notify(int requested, Signal signal) const {
        int first = 0;
        if (requested < count) {
            for (; first < count; ++first) {
                if (slots[first].status() != 1) continue;
                signal(slots + first);
                if (--requested == 0) return;
            }
        }
        for (int i = 0; i < count; ++i)
            if (slots[i].status() != 2) signal(slots + i);
    }

    // Experimental shared-ring policy. Never drop a private-queue notification.
    template<class Signal>
    void notify_pending(int requested, int pending, Signal signal) const {
        int needed = std::min(count, std::max(requested, pending));
        for (int i = 0; i < count; ++i)
            if (slots[i].status() == 2) --needed;
        for (int i = 0; i < count && needed > 0; ++i) {
            if (slots[i].status() == 1) {
                signal(slots + i);
                --needed;
            }
        }
        // Fallback when a worker can be about to enter its wait.
        if (needed > 0)
            for (int i = 0; i < count; ++i)
                if (slots[i].status() != 2) signal(slots + i);
    }
};
} // namespace v3
