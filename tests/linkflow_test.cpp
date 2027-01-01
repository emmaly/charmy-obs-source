// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/json.h"
#include "core/linkflow.h"
#include "tests/check.h"

#include <string>
#include <utility>

using namespace charmy;
using namespace std::chrono_literals;
using Ask = LinkFlow::Ask;
using Kind = LinkFlow::Outcome::Kind;

static const LinkFlow::Time t0{1000s};
static const std::string secret = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
static const std::string token = "cobs_123_" + secret;

static std::string startBody(std::string interval = "3", std::string url = "https://ch.army/obs-link?t=x") {
    return R"({"code":"ABCD2345","device":"dev-_1","interval":)" + interval + R"(,"url":")" + url + R"("})";
}

static std::string doneBody(std::string tok = token, std::string id = "123", std::string login = "emmaly") {
    return R"({"channel":")" + login + R"(","channel_id":")" + id + R"(","token":")" + tok + R"("})";
}

static LinkFlow started() {
    LinkFlow f;
    CHECK(f.ask(t0) == Ask::Start);
    CHECK(f.answered(t0, 200, startBody()).kind == Kind::Show);
    return f;
}

TEST(tokens) {
    CHECK(tokenChannel(token) == "123");
    for (const std::string &bad :
         {std::string(), "cobs__" + secret, "cobs_12a_" + secret, "cobs_0_" + secret, "cobs_01_" + secret, "xobs_1_" + secret,
          "cobs_1_" + secret + "A", "cobs_1_" + secret.substr(1), "cobs_1_" + secret.substr(1) + "1",
          "cobs_1_" + secret.substr(1) + "a", "cobs_1_" + secret.substr(1) + "\n", "cobs_123456789012345678901_" + secret,
          " " + token})
        CHECK(tokenChannel(bad).empty());
    CHECK(usableLogin("emmaly_2") && usableLogin("a") && !usableLogin("") && !usableLogin("a b") && !usableLogin("Emmaly"));
    CHECK(!usableLogin(std::string(26, 'a')));
}

TEST(round_trip) {
    LinkFlow f;
    CHECK(f.next() && *f.next() <= t0);
    CHECK(f.ask(t0) == Ask::Start);
    CHECK(f.ask(t0) == Ask::Nothing && !f.next());
    const auto show = f.answered(t0, 200, startBody());
    CHECK(show.kind == Kind::Show && show.code == "ABCD2345" && show.host == "ch.army");
    CHECK(show.url == "https://ch.army/obs-link?t=x");
    CHECK(f.next() == t0 + 3s);
    CHECK(f.ask(t0 + 2999ms) == Ask::Nothing);
    CHECK(f.ask(t0 + 3s) == Ask::Poll);
    CHECK(f.ask(t0 + 30s) == Ask::Nothing);
    CHECK(*json::parse(f.pollBody()).value.find("device")->string() == "dev-_1");
    CHECK(f.answered(t0 + 4s, 202, R"({"status":"waiting"})").kind == Kind::Nothing);
    CHECK(f.next() == t0 + 7s);
    CHECK(f.ask(t0 + 7s) == Ask::Poll);
    const auto done = f.answered(t0 + 8s, 200, doneBody());
    CHECK(done.kind == Kind::Done);
    CHECK(done.result.channelId == "123" && done.result.login == "emmaly" && done.result.token == token);
    CHECK(!f.next() && f.ask(t0 + 60s) == Ask::Nothing);
    CHECK(f.answered(t0 + 60s, 200, doneBody()).kind == Kind::Nothing);
}

TEST(interval_is_clamped) {
    for (const auto &[given, want] : {std::pair{"0", 2s}, {"-5", 2s}, {"1", 2s}, {"2", 2s}, {"30", 30s}, {"9999999999", 30s}}) {
        LinkFlow f;
        (void)f.ask(t0);
        CHECK(f.answered(t0, 200, startBody(given)).kind == Kind::Show);
        CHECK(f.next() == t0 + want);
    }
}

TEST(bad_starts_fail) {
    for (const std::string &body :
         {std::string(), std::string("{}"), std::string("[]"), startBody("\"3\""), startBody("3", "http://ch.army/x"),
          startBody("3", "https://a@ch.army/x"),
          std::string(R"({"code":"A B","device":"d","interval":3,"url":"https://ch.army/x"})"),
          std::string(R"({"code":"ABCD2345","device":"","interval":3,"url":"https://ch.army/x"})"),
          std::string(R"({"code":"<b>x</b>","device":"d","interval":3,"url":"https://ch.army/x"})"),
          startBody() + std::string(20'000, ' ')}) {
        LinkFlow f;
        (void)f.ask(t0);
        const auto o = f.answered(t0, 200, body);
        CHECK(o.kind == Kind::Failed && !o.text.empty() && !f.next());
    }
    for (const long status : {0L, 302L, 403L, 404L, 429L, 500L, 503L}) {
        LinkFlow f;
        (void)f.ask(t0);
        const auto o = f.answered(t0, status, "<secret>");
        CHECK(o.kind == Kind::Failed && !o.text.empty() && o.text.find("secret") == std::string::npos);
    }
}

TEST(a_loopback_page_only_from_a_loopback_server) {
    for (const bool loopback : {false, true}) {
        LinkFlow f(loopback);
        (void)f.ask(t0);
        const auto o = f.answered(t0, 200, startBody("3", "http://127.0.0.1:8080/obs-link?t=x"));
        CHECK(o.kind == (loopback ? Kind::Show : Kind::Failed));
    }
}

TEST(polls_go_on_through_trouble) {
    LinkFlow f = started();
    auto t = t0;
    for (const long status : {0L, 429L, 500L, 502L, 503L, 202L}) {
        t += 3s;
        CHECK(f.ask(t) == Ask::Poll);
        CHECK(f.answered(t, status, "").kind == Kind::Nothing);
    }
}

TEST(polls_end) {
    for (const long status : {410L, 400L, 403L, 404L, 302L, 204L}) {
        LinkFlow f = started();
        (void)f.ask(t0 + 3s);
        const auto o = f.answered(t0 + 3s, status, "");
        CHECK(o.kind == Kind::Failed && !o.text.empty() && !f.next());
    }
}

TEST(bad_results_are_refused_without_naming_the_token) {
    for (const std::string &body : {std::string("{"), std::string("{}"), doneBody("nope"), doneBody(token, "124"),
                                    doneBody(token, "123", "Not A Login"), doneBody(token, "123", "")}) {
        LinkFlow f = started();
        (void)f.ask(t0 + 3s);
        const auto o = f.answered(t0 + 3s, 200, body);
        CHECK(o.kind == Kind::Failed && o.text.find(secret) == std::string::npos);
        // A usable token comes along, so it can be revoked.
        CHECK(o.result.token == (body.find(token) == std::string::npos ? "" : token));
    }
}

TEST(expires) {
    LinkFlow f = started();
    const auto end = t0 + LinkFlow::kLongest;
    CHECK(f.expire(end - 1s).kind == Kind::Nothing);
    CHECK(f.ask(end - 1s) == Ask::Poll);
    CHECK(f.expire(end).kind == Kind::Nothing); // a poll is in flight
    CHECK(f.answered(end, 202, "").kind == Kind::Nothing);
    CHECK(f.ask(end + 1s) == Ask::Nothing);
    CHECK(f.next() && *f.next() <= end);
    CHECK(f.expire(end + 1s).kind == Kind::Failed);
    CHECK(f.expire(end + 1s).kind == Kind::Nothing && !f.next());
}

TEST(a_result_at_the_end_still_counts) {
    LinkFlow f = started();
    CHECK(f.ask(t0 + LinkFlow::kLongest - 1s) == Ask::Poll);
    CHECK(f.answered(t0 + LinkFlow::kLongest + 1s, 200, doneBody()).kind == Kind::Done);
}
