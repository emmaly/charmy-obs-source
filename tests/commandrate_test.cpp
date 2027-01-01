// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/commandrate.h"
#include "tests/check.h"

#include <chrono>

using namespace charmy;
using namespace std::chrono_literals;

static const MonotonicTime kStart{std::chrono::hours(1)};

TEST(twenty_a_second_with_a_burst_of_forty) {
    CommandRate rate;
    for (int i = 0; i < 40; ++i) CHECK(rate.take(kStart));
    for (int i = 0; i < 1000; ++i) CHECK(!rate.take(kStart));
    for (int i = 0; i < 20; ++i) CHECK(rate.take(kStart + 1s));
    CHECK(!rate.take(kStart + 1s));
    CHECK(rate.take(kStart + 1050ms));
}

// The window is told of one a second, so no flood reaches the UI thread.
TEST(a_flood_is_told_of_once_a_second) {
    CommandRate rate;
    CHECK(rate.tell(kStart));
    for (int i = 0; i < 1000; ++i) CHECK(!rate.tell(kStart + 500ms));
    CHECK(rate.tell(kStart + 1s) && !rate.tell(kStart + 1s));
    CHECK(rate.tell(kStart + 60s) && !rate.tell(kStart + 60s)); // no more after a quiet time
}
