// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/arrival.h"
#include "core/suspend.h"
#include "tests/check.h"

#include <chrono>

using namespace charmy;
using namespace std::chrono_literals;

static const MonotonicTime kStart{std::chrono::hours(1)};

TEST(what_came_while_stopped_counts_from_the_last_look) {
    Arrival arrival;
    CHECK(arrival.of(kStart) == kStart); // none yet
    arrival.empty(kStart);
    CHECK(arrival.of(kStart + 100ms) == kStart + 100ms);
    CHECK(arrival.of(kStart + Arrival::kLook) == kStart + Arrival::kLook); // it waited, and something came
    CHECK(arrival.of(kStart + 750ms) == kStart + 750ms && arrival.of(kStart + 750ms + 1ns) == kStart);
    CHECK(arrival.of(kStart + 6s) == kStart);
    arrival.empty(kStart + 6s);
    CHECK(arrival.of(kStart + 6s) == kStart + 6s);
}

TEST(a_sleep_is_a_jump_between_the_clocks) {
    CHECK(!slept(5s, 5s) && !slept(5s, 5s + 250ms) && slept(5s, 5s + 251ms) && slept(0s, 8h));
    CHECK(!slept(5s, 4s)); // it cannot be, and is none
}

TEST(a_reading_that_was_held_up_is_not_a_sleep) {
    int reads = 0;
    const auto held = [&](int at) {
        reads = 0;
        return asleepFor([&] { return ClockPair{100s, 103s + (reads++ == at ? 6s : 0s)}; }); // stopped between the two
    };
    for (const int at : {0, 1, 2, 9}) CHECK(held(at) == 3s && reads == 3);
}

TEST(this_computer_is_awake) {
    const auto before = asleepFor(readClocks);
    CHECK(!slept(before, asleepFor(readClocks)));
    const ClockPair pair = readClocks();
    CHECK(pair.awake > 0s && pair.all >= pair.awake);
}
