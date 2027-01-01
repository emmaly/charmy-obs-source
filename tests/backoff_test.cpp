// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/backoff.h"
#include "tests/check.h"

#include <initializer_list>

using namespace charmy;
using std::chrono::milliseconds;

TEST(waits_double_to_the_most) {
    Backoff b;
    for (const int most : {2, 4, 8, 16, 32, 60, 60}) CHECK(b.next(1.0) == milliseconds(most * 1000));
    CHECK(b.next(0.0) == milliseconds(30'000));
}

TEST(the_first_wait_is_at_least_a_second) {
    Backoff b;
    CHECK(b.next(0.0) == milliseconds(1000));
    b.reset();
    CHECK(b.next(0.5) == milliseconds(1500));
}

TEST(reset_starts_again) {
    Backoff b;
    for (int i = 0; i < 100; ++i) (void)b.next(0.5);
    CHECK(b.next(1.0) == milliseconds(60'000));
    b.reset();
    CHECK(b.next(1.0) == milliseconds(2000));
}

TEST(odd_random_numbers_stay_in_range) {
    for (const double r : {-5.0, 7.0}) {
        Backoff b;
        const auto w = b.next(r);
        CHECK(w >= milliseconds(1000) && w <= milliseconds(2000));
    }
}

TEST(close_codes) {
    CHECK(endingForClose(4009) == Ending::AlreadyConnected);
    CHECK(endingForClose(1008) == Ending::Refused);
    for (const int code : {0, 1000, 1001, 1006, 1011, 4000, 4008, 4010}) CHECK(endingForClose(code) == Ending::Lost);
    for (const int code : {1002, 1003, 1007, 1009}) CHECK(endingForClose(code) == Ending::Protocol);
}

TEST(statuses) {
    CHECK(endingForStatus(0) == Ending::Lost);
    CHECK(endingForStatus(401) == Ending::NotAccepted);
    CHECK(endingForStatus(503) == Ending::NotReady);
    for (const long s : {200L, 301L, 302L, 404L}) CHECK(endingForStatus(s) == Ending::WrongServer);
    for (const long s : {429L, 500L, 502L, 504L, 530L}) CHECK(endingForStatus(s) == Ending::Lost);
}

TEST(only_a_refusal_takes_the_connection_away) {
    for (int i = 0; i <= static_cast<int>(Ending::Refused); ++i) {
        const auto e = static_cast<Ending>(i);
        CHECK(takenAway(e) == (e == Ending::Refused || e == Ending::NotAccepted));
    }
}

TEST(texts) {
    CHECK(statusText(Ending::NotAccepted) ==
          "The server did not accept this connection. Connect again if this continues.");
    for (int i = 0; i <= static_cast<int>(Ending::Refused); ++i) CHECK(!statusText(static_cast<Ending>(i)).empty());
}
