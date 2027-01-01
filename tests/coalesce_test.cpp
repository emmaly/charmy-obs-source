// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/coalesce.h"
#include "tests/check.h"

#include <chrono>
#include <limits>
#include <string>
#include <vector>

using namespace charmy;
using namespace std::chrono_literals;

static const MonotonicTime t0{};

TEST(rate_limit_spends_its_burst_then_refills) {
    RateLimit r(2, 4);
    for (int i = 0; i < 4; ++i) CHECK(r.take(t0));
    CHECK(!r.take(t0));
    CHECK(!r.take(t0 + 499ms));
    CHECK(r.take(t0 + 501ms));
    CHECK(!r.take(t0 + 501ms));
}

TEST(rate_limit_never_holds_more_than_its_burst) {
    RateLimit r(30, 30);
    int taken = 0;
    while (taken < 1000 && r.take(t0 + 24h)) ++taken;
    CHECK(taken == 30);
}

TEST(rate_limit_gains_nothing_from_a_clock_going_back) {
    RateLimit r(1, 1);
    CHECK(r.take(t0 + 10s));
    CHECK(!r.take(t0));
    CHECK(!r.take(t0 + 10s));
    CHECK(r.take(t0 + 11s));
}

TEST(rate_limit_with_nothing_to_give) {
    CHECK(!RateLimit(0, 0).take(t0 + 1h));
    CHECK(!RateLimit(-1, -1).take(t0 + 1h));
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(!RateLimit(nan, nan).take(t0 + 1h));
}

TEST(coalesce_keeps_the_last_value_of_each_key) {
    Coalesce<int> c(250ms, 8);
    CHECK(!c.next());
    CHECK(c.put("a", 1, t0));
    CHECK(c.put("b", 10, t0 + 10ms));
    CHECK(c.put("a", 2, t0 + 249ms));
    CHECK(c.next() == t0 + 250ms);
    CHECK(c.flush(t0 + 249ms).empty());
    CHECK(c.flush(t0 + 250ms) == std::vector<int>{2});
    CHECK(c.flush(t0 + 250ms).empty());
    CHECK(c.flush(t0 + 260ms) == std::vector<int>{10});
    CHECK(c.size() == 0);
}

TEST(coalesce_sends_at_most_four_a_second) {
    Coalesce<int> c(250ms, 8);
    int sent = 0;
    for (int ms = 0; ms < 10000; ++ms) {
        CHECK(c.put("a", ms, t0 + std::chrono::milliseconds(ms)));
        sent += static_cast<int>(c.flush(t0 + std::chrono::milliseconds(ms)).size());
    }
    CHECK(sent > 30 && sent <= 40);
}

TEST(coalesce_is_bounded) {
    Coalesce<std::string> c(250ms, 2);
    CHECK(c.put("a", "1", t0));
    CHECK(c.put("b", "1", t0));
    CHECK(!c.put("c", "1", t0));
    CHECK(c.put("a", "2", t0)); // a key already held still takes a value
    CHECK(c.size() == 2);
    CHECK(c.flush(t0 + 1s) == std::vector<std::string>{"2", "1"});
    CHECK(c.put("c", "1", t0 + 1s));
    c.clear();
    CHECK(c.size() == 0 && c.flush(t0 + 1h).empty());
}
