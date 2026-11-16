#pragma once

#include <std/sys/crt.h>
#include <std/sys/types.h>

namespace cx {
    // Monotonic microseconds since some unspecified epoch. Never jumps
    // backwards, unaffected by wall-clock adjustments. The single clock shared
    // by mol/frame deadlines and mol/host waits, so a deadline computed by one
    // is valid for the other.
    inline u64 nowUs() noexcept {
        return stl::monotonicNowUs();
    }

    // A wait deadline with this value means "sleep until an event arrives".
    inline constexpr u64 foreverUs = ~u64(0);

    // A deadline with this value means "do not block".
    inline constexpr u64 noWaitUs = 0;
}
