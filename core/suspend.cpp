// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/suspend.h"

#if defined(_WIN32)
#include <windows.h>

#include <realtimeapiset.h>
#elif defined(__linux__)
#include <time.h>
#else
// For macOS, first find out on the system itself whether its
// std::chrono::steady_clock goes on while the computer sleeps, and which two
// clocks make the pair.
#error "how to tell that the computer slept is not chosen for this system yet"
#endif

namespace charmy {

#ifdef _WIN32

ClockPair readClocks() {
    // Both count 100 ns, and move with the same tick.
    using Ticks = std::chrono::duration<long long, std::ratio<1, 10'000'000>>;
    ULONGLONG awake = 0, all = 0;
    (void)::QueryUnbiasedInterruptTime(&awake); // fails only for a null pointer
    ::QueryInterruptTime(&all);
    return {Ticks(static_cast<long long>(awake)), Ticks(static_cast<long long>(all))};
}

#else

namespace {

std::chrono::nanoseconds read(clockid_t clock) {
    timespec t{};
    (void)::clock_gettime(clock, &t); // never fails for these two
    return std::chrono::seconds(t.tv_sec) + std::chrono::nanoseconds(t.tv_nsec);
}

} // namespace

ClockPair readClocks() {
    const auto awake = read(CLOCK_MONOTONIC);
    return {awake, read(CLOCK_BOOTTIME)};
}

#endif

} // namespace charmy
