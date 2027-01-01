// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/frames.h"
#include "tests/check.h"

using namespace charmy;
using K = Reassembler::Kind;
using R = Reassembler::Result;
using O = Outbox::Kind;

TEST(whole_message) {
    Reassembler r;
    CHECK(r.add(K::Text, false, "hi", 0) == R::Message);
    CHECK(r.take() == "hi");
    CHECK(r.add(K::Text, false, "", 0) == R::Message);
    CHECK(r.take().empty());
}

TEST(chunks_and_fragments) {
    Reassembler r;
    CHECK(r.add(K::Text, true, "a", 1) == R::More);
    CHECK(r.add(K::Text, true, "b", 0) == R::More);
    CHECK(r.add(K::Text, true, "", 0) == R::More);
    CHECK(r.add(K::Text, false, "c", 1) == R::More);
    CHECK(r.add(K::Text, false, "d", 0) == R::Message);
    CHECK(r.take() == "abcd");
}

TEST(limit_is_on_the_message) {
    Reassembler r(4);
    CHECK(r.add(K::Text, false, "abcd", 0) == R::Message);
    CHECK(r.take() == "abcd");
    CHECK(r.add(K::Text, false, "a", 4) == R::TooBig); // known before it is read
    r.clear();
    CHECK(r.add(K::Text, true, "abc", 0) == R::More);
    CHECK(r.add(K::Text, false, "de", 0) == R::TooBig);
    r.clear();
    CHECK(r.add(K::Text, false, "", static_cast<std::size_t>(-1)) == R::TooBig);
}

TEST(endless_empty_fragments_end) {
    Reassembler r;
    R last = R::More;
    for (int i = 0; i < 100'000 && last == R::More; ++i) last = r.add(K::Text, true, "", 0);
    CHECK(last == R::TooBig);
}

TEST(binary_and_untyped) {
    Reassembler r;
    CHECK(r.add(K::Binary, false, "x", 0) == R::Binary);
    CHECK(r.add(K::Binary, true, "", 5) == R::Binary);
    CHECK(r.add(K::Untyped, true, "x", 0) == R::Unreadable);
    CHECK(Reassembler().add(K::Text, false, std::string(wire::kMaxFrame, 'a'), 0) == R::Message);
}

TEST(outbox_keeps_order_and_the_latest_report) {
    Outbox o;
    CHECK(o.push(O::Report, "r1"));
    CHECK(o.push(O::Result, "a"));
    CHECK(o.push(O::Report, "r2"));
    CHECK(o.push(O::Event, "e"));
    CHECK(o.size() == 3);
    CHECK(o.pop() == "a");
    CHECK(o.pop() == "r2");
    CHECK(o.pop() == "e");
    CHECK(!o.pop());
}

TEST(one_pong_waits) {
    Outbox o;
    CHECK(o.push(O::Result, "a"));
    CHECK(o.push(O::Pong, "p"));
    CHECK(o.push(O::Pong, "p"));
    CHECK(o.size() == 2);
    CHECK(o.pop() == "p"); // ahead of the rest
}

TEST(paused_drops_report_and_events) {
    Outbox o;
    CHECK(o.push(O::Event, "e"));
    CHECK(o.push(O::Report, "r"));
    CHECK(o.push(O::Result, "x"));
    CHECK(o.push(O::Paused, "p"));
    CHECK(o.pop() == "x");
    CHECK(o.pop() == "p");
    CHECK(!o.pop());
}

TEST(pausing_over_and_over_stays_small) {
    Outbox o;
    for (int i = 0; i < 5000; ++i) {
        CHECK(o.push(O::Paused, "p"));
        CHECK(o.push(O::Hello, "h"));
    }
    CHECK(o.size() == 2);
    CHECK(o.pop() == "p");
    CHECK(o.pop() == "h");
}

TEST(outbox_is_bounded) {
    Outbox o;
    CHECK(!o.push(O::Result, std::string(wire::kMaxFrame + 1, 'a')));
    CHECK(!o.push(O::Report, std::string(wire::kMaxFrame + 1, 'a')));
    for (std::size_t i = 0; i < Outbox::kMost; ++i) CHECK(o.push(O::Event, "e"));
    CHECK(!o.push(O::Event, "e"));
    CHECK(!o.push(O::Result, "x"));
    CHECK(o.push(O::Report, "r")); // the few that replace themselves always fit
    CHECK(o.push(O::Pong, "p"));
    CHECK(o.push(O::Paused, "p"));
    CHECK(o.push(O::Event, "e")); // paused made room
    o.clear();
    CHECK(o.size() == 0 && !o.pop());
    const std::string big(wire::kMaxFrame, 'a');
    for (int i = 0; i < 4; ++i) CHECK(o.push(O::Result, big));
    CHECK(!o.push(O::Result, "x"));
    CHECK(o.pop().has_value());
    CHECK(o.push(O::Result, "x"));
}
