#pragma once
#include <algorithm>
#include <cstdlib>

namespace v3mac::pace {

inline constexpr int kDefault = 50, kMaximum = 100;
inline constexpr double kActiveSeconds = 1.5;

inline int idle_interval(const char* text) {
    if (!text || !*text) return kDefault;
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    return *end ? kDefault : static_cast<int>(std::clamp(value, 0L, long{kMaximum}));
}

// Any recent keyboard or mouse input restores the native interval. A failed query (negative or
// NaN) counts as activity.
inline int choose(double seconds_since_input, int native, int idle) {
    return seconds_since_input >= kActiveSeconds ? idle : native;
}

} // namespace v3mac::pace
