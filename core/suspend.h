// SPDX-License-Identifier: GPL-2.0-or-later
// Telling that the computer slept. A steady clock may stand still meanwhile, and
// then what came before the sleep, or is sent again after it, looks new.
#pragma once

#include <algorithm>
#include <chrono>

namespace charmy {

// ClockPair is two steady clocks read together: one that stands still while the
// computer sleeps, and one that does not.
struct ClockPair {
    std::chrono::nanoseconds awake{}, all{};
};

// asleepFor gives how long the computer has slept in all, from what reads a
// pair. all is read after awake, so one reading that was held up gives too much
// and never too little, and the least of three counts.
template <class Read> std::chrono::nanoseconds asleepFor(Read &&read) {
    const auto once = [&] {
        const ClockPair pair = read();
        return pair.all - pair.awake;
    };
    const auto first = once(), second = once();
    return std::min({first, second, once()});
}

// slept tells whether the computer slept between two of those. Two readings of
// the clocks are never quite together.
constexpr bool slept(std::chrono::nanoseconds before, std::chrono::nanoseconds now) {
    return now - before > std::chrono::milliseconds(250);
}

// readClocks is this computer's pair. On Linux that is CLOCK_MONOTONIC, which is
// also std::chrono::steady_clock, and CLOCK_BOOTTIME. On Windows it is the
// unbiased interrupt time and the interrupt time. The steady clock there goes on
// during sleep, which only makes what waited look older than it is.
ClockPair readClocks();

} // namespace charmy
