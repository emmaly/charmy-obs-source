// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/brings.h"
#include "core/cause.h"
#include "core/settle.h"
#include "tests/check.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>

using namespace charmy;
using namespace std::chrono_literals;

static const MonotonicTime t0{};

static Seen seen(EventKind kind, std::string source = {}, std::string cause = {}) {
    Seen s;
    s.kind = kind;
    s.source = std::move(source);
    s.cause = std::move(cause);
    return s;
}

static Seen text(std::string source, std::string now, std::string cause = {}) {
    Seen s = seen(EventKind::TextChanged, std::move(source), std::move(cause));
    s.text = std::move(now);
    return s;
}

static Seen volume(double percent) {
    Seen s = seen(EventKind::VolumeChanged, "mic");
    s.volume = percent;
    return s;
}

static Seen moved(std::int64_t item, std::string source, double x) {
    Seen s = seen(EventKind::Moved, std::move(source));
    s.holder = "group";
    s.item = item;
    s.x = x;
    s.y = 0;
    return s;
}

static Expected expected(EventKind kind, std::string source, std::string id, MonotonicTime until = t0 + kExpectSoon) {
    return {kind, std::move(source), {}, std::nullopt, std::move(id), until};
}

static Expected expectedText(std::string source, std::string value, std::string id, MonotonicTime until = t0 + kExpectSoon) {
    return {EventKind::TextChanged, std::move(source), {}, std::move(value), std::move(id), until};
}

static const Thing kMic{EventKind::VolumeChanged, "mic", {}, 0};

TEST(cause_mute_in_call) {
    Causes c;
    Seen s;
    {
        const CauseScope scope("c1");
        s = seen(EventKind::Muted, "mic", CauseScope::current());
    }
    CHECK(c.take(s, t0 + 1h) == "c1"); // however late it is drained
    CHECK(c.take(seen(EventKind::Unmuted, "mic", CauseScope::current()), t0) == "");
}

TEST(cause_scope_nests) {
    CHECK(CauseScope::current().empty());
    {
        const CauseScope outer("a");
        {
            const CauseScope inner("b");
            CHECK(CauseScope::current() == "b");
            const CauseScope none("");
            CHECK(CauseScope::current() == "b");
            std::string other = "x";
            std::thread([&] { other = CauseScope::current(); }).join();
            CHECK(other.empty());
        }
        CHECK(CauseScope::current() == "a");
    }
    CHECK(CauseScope::current().empty());
}

// While OBS runs a loop of its own inside a call, what happens there is not the
// call's.
TEST(cause_scope_paused) {
    const CauseScope outer("c1");
    {
        const CauseScope::Paused loop;
        CHECK(CauseScope::current().empty());
        {
            const CauseScope inner("c2");
            CHECK(CauseScope::current() == "c2");
            const CauseScope none("");
            CHECK(CauseScope::current() == "c2");
        }
        const CauseScope none("");
        CHECK(CauseScope::current().empty());
    }
    CHECK(CauseScope::current() == "c1");
}

TEST(cause_text_later) {
    Causes c;
    c.expect(expectedText("txt", "hi", "c1"));
    CHECK(c.take(text("other", "hi"), t0) == "");
    CHECK(c.take(text("txt", "hi"), t0 + 100ms) == "c1");
}

TEST(cause_text_merged_writes) {
    Causes c;
    c.expect(expectedText("txt", "a", "c1"));
    c.expect(expectedText("txt", "b", "c2"));
    c.expect(expectedText("other", "a", "c3"));
    CHECK(c.take(text("txt", "b"), t0) == "c2"); // OBS merged the two
    CHECK(c.take(text("txt", "a"), t0 + 1s) == ""); // the streamer's
    CHECK(c.take(text("other", "a"), t0 + 1s) == "c3");

    // The same text twice, with another between, seen one by one.
    Causes d;
    d.expect(expectedText("txt", "a", "c1"));
    d.expect(expectedText("txt", "b", "c2"));
    d.expect(expectedText("txt", "a", "c3"));
    CHECK(d.take(text("txt", "a"), t0) == "c1");
    CHECK(d.take(text("txt", "b"), t0) == "c2");
    CHECK(d.take(text("txt", "a"), t0) == "c3");
}

TEST(cause_streamer_text_same_source) {
    Causes c;
    c.expect(expectedText("txt", "hi", "c1"));
    CHECK(c.take(text("txt", "typed"), t0) == "");
    CHECK(c.take(text("txt", "hi"), t0 + 10ms) == "c1");
    CHECK(c.take(text("txt", "typed more"), t0 + 20ms) == "");

    // One that came inside the call drops what was expected before it.
    Causes d;
    d.expect(expectedText("txt", "a", "c1"));
    d.expect(expectedText("txt", "b", "c2"));
    CHECK(d.take(text("txt", "b", "c2"), t0) == "c2");
    CHECK(d.take(text("txt", "a"), t0) == "");
}

TEST(cause_expires) {
    Causes c;
    c.expect(expectedText("txt", "hi", "c1"));
    CHECK(c.take(text("txt", "hi"), t0 + 2s) == "c1");
    CHECK(c.take(text("txt", "hi"), t0 + 2001ms) == "");
    c.expect(expected(EventKind::SceneChanged, "s2", "c2", expectScene(t0, 300ms)));
    CHECK(c.take(seen(EventKind::SceneChanged, "s1"), t0 + 1s) == "");
    CHECK(c.take(seen(EventKind::SceneChanged, "s2"), t0 + 2300ms) == "c2");
    CHECK(c.take(seen(EventKind::SceneChanged, "s2"), t0 + 2300ms) == ""); // used up
    CHECK(expectScene(t0, 0ms) == t0 + 2s && expectScene(t0, -5ms) == t0 + 2s);
    c.expect(expected(EventKind::SceneChanged, "s2", "c3", t0 + 1h));
    CHECK(c.take(seen(EventKind::SceneChanged, "s2"), t0 + 2h) == "" && c.size() == 0);
}

TEST(cause_refused_is_taken_back) {
    Causes c;
    c.expect(expectedText("txt", "a", "c1"));
    c.expect(expectedText("txt", "b", "c2"));
    c.refused("c1");
    CHECK(c.take(text("txt", "a"), t0) == "");
    CHECK(c.take(text("txt", "b"), t0) == "c2");
}

TEST(cause_animation_running) {
    Causes c;
    c.moving(kMic, {50}, "c1", t0);
    c.moving(kMic, {50.5}, "c1", t0 + 16ms);
    CHECK(c.take(volume(50.5 + 1e-6), t0 + 500ms) == "c1"); // a float's rounding

    // The next value was set, and its signal is still to come.
    c.moving(kMic, {51}, "c1", t0 + 1s);
    c.moving(kMic, {51.5}, "c1", t0 + 2s);
    CHECK(c.take(volume(51), t0 + 2s) == "c1");
    CHECK(c.take(volume(51.5), t0 + 2500ms) == "c1");

    // The streamer took hold of it, and the animation goes on.
    c.moving(kMic, {52}, "c1", t0 + 3s);
    CHECK(c.take(volume(90), t0 + 4s) == "");
    c.moving(kMic, {53}, "c1", t0 + 4s);
    CHECK(c.take(volume(53), t0 + 5s) == "c1");

    // Charmy's set came before the streamer's settled, and settles after it.
    c.moving(kMic, {80}, "c2", t0 + 6s);
    CHECK(c.take(volume(60), t0 + 6s) == "");
    CHECK(c.take(volume(80), t0 + 7s) == "c2");
}

TEST(cause_streamer_after_animation) {
    Causes c;
    c.moving(kMic, {80}, "c1", t0);
    CHECK(c.take(volume(80), t0 + 500ms) == "c1");
    CHECK(c.take(volume(60), t0 + 2s) == "");
    CHECK(c.take(volume(80), t0 + 3s) == ""); // back to what she set
    c.moving(kMic, {80}, "c2", t0 + 4s);      // it was there already, so nothing was seen
    CHECK(c.take(volume(60), t0 + 5s) == "");
    CHECK(c.take(volume(80), t0 + 1min) == "");
    // The cause of a settled value's signal is not read.
    Seen s = volume(10);
    s.cause = "c3";
    CHECK(c.take(s, t0 + 1min) == "");
    c.moving(kMic, {70}, "c4", t0 + 1min);
    CHECK(c.take(seen(EventKind::VolumeChanged, "cam"), t0 + 1min) == "");
    c.moving(kMic, {70}, "", t0 + 1min);
    CHECK(c.take(volume(70), t0 + 1min) == "");
}

TEST(cause_group_children) {
    Causes c;
    const auto tick = [&](MonotonicTime now) {
        for (std::int64_t item = 1; item <= 3; ++item) {
            Expected e = expected(EventKind::Moved, item == 3 ? "b" : "a", "c1", now + kExpectSoon);
            e.holder = "group";
            e.item = item;
            c.expect(e);
        }
    };
    for (int i = 0; i < 1000; ++i) tick(t0 + i * 16ms);
    CHECK(c.size() == 3); // one for each, however long it moves
    const auto now = t0 + 999 * 16ms + 600ms;
    CHECK(c.take(moved(1, "a", 5), now) == "c1");
    CHECK(c.take(moved(2, "a", 7), now) == "c1"); // the same source, twice in the group
    CHECK(c.take(moved(3, "b", 9), now) == "c1");
    CHECK(c.take(moved(1, "a", 6), now) == "");
    tick(t0 + 20s);
    Seen elsewhere = moved(1, "a", 1);
    elsewhere.holder = "scene";
    CHECK(c.take(elsewhere, t0 + 20s) == "");
    CHECK(c.take(moved(1, "a", 1), t0 + 23s) == "");

    // A place is compared as a whole.
    const Thing thing{EventKind::Moved, "b", "group", 3};
    c.moving(thing, {1, 0, 1, 1, 0}, "c2", t0 + 24s);
    CHECK(c.take(moved(3, "b", 1), t0 + 25s, {1, 0, 1, 1, 90}) == "");
    CHECK(c.take(moved(3, "b", 1), t0 + 25s, {1, 0, 1, 1, 0}) == "c2");
}

// With no stream to start, OBS stops what it started: the stop is the start's.
TEST(cause_a_failed_stream_start) {
    const auto start = [](Causes &c) {
        Command cmd;
        cmd.op = Operation::StreamStart;
        for (Expected &e : bringsOf(cmd, nullptr, "c1", t0, t0)) c.expect(std::move(e));
    };
    Causes c;
    start(c);
    CHECK(c.take(seen(EventKind::RecordingStarted), t0 + 1s) == "c1");
    CHECK(c.take(seen(EventKind::StreamStopped), t0 + 2s) == "c1");
    CHECK(c.take(seen(EventKind::RecordingStopped), t0 + 2s) == "c1");
    CHECK(c.size() == 0);
    // Once it started, a stop is the streamer's.
    Causes d;
    start(d);
    CHECK(d.take(seen(EventKind::StreamStarted), t0 + 1s) == "c1");
    CHECK(d.take(seen(EventKind::RecordingStarted), t0 + 1s) == "c1");
    CHECK(d.take(seen(EventKind::StreamStopped), t0 + 5s) == "" && d.take(seen(EventKind::RecordingStopped), t0 + 5s) == "");
    // And past the 30 s, the same.
    Causes e;
    start(e);
    CHECK(e.take(seen(EventKind::StreamStopped), t0 + 31s) == "");
}

TEST(cause_stream_brings_recording) {
    Causes c;
    for (const EventKind kind : outputKinds(Operation::StreamStart)) c.expect(expected(kind, "", "c1", t0 + kExpectOutput));
    CHECK(c.take(seen(EventKind::RecordingStarted), t0 + 5s) == "c1");
    CHECK(c.take(seen(EventKind::StreamStarted), t0 + 30s) == "c1");
    CHECK(c.take(seen(EventKind::RecordingStarted), t0 + 30s) == "");
    CHECK(c.take(seen(EventKind::RecordingStopped), t0 + 30s) == "");
    CHECK(outputKinds(Operation::StreamStop) == std::vector{EventKind::StreamStopped, EventKind::RecordingStopped});
    CHECK(outputKinds(Operation::ReplaySave) == std::vector{EventKind::ReplaySaved});
    CHECK(outputKinds(Operation::StudioOn) == std::vector{EventKind::StudioEnabled});
    CHECK(outputKinds(Operation::Mute).empty());
}

// restart is Charmy's restart, as OBS does it: both signals come later.
static void restart(Causes &c, const std::string &id, MonotonicTime now) {
    c.expect(expected(EventKind::MediaStarted, "clip", id, now + kExpectSoon));
    c.mediaStarted("clip", id, now);
}

TEST(media_end_carries_start) {
    Causes c;
    restart(c, "c1", t0);
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0 + 20ms) == "c1");
    c.mediaPlayed("clip", "", t0 + 20ms);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 2h) == "c1");
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 3h) == "c1"); // with no start between
    CHECK(c.take(seen(EventKind::MediaEnded, "other"), t0 + 2h) == "");

    // The other way around.
    restart(c, "c2", t0 + 4h);
    c.mediaPlayed("clip", "", t0 + 4h);
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0 + 4h) == "c2");
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 5h) == "c2");

    // A paused clip that she plays, with no media_started.
    Causes d;
    d.expect(expected(EventKind::MediaStarted, "clip", "c3"));
    d.mediaPlayed("clip", "", t0 + 20ms);
    CHECK(d.take(seen(EventKind::MediaEnded, "clip"), t0 + 1h) == "c3");

    // Inside a call.
    Causes e;
    CHECK(e.take(seen(EventKind::MediaStarted, "clip", "c4"), t0) == "c4");
    CHECK(e.take(seen(EventKind::MediaEnded, "clip"), t0 + 1h) == "c4");
    e.mediaPlayed("clip", "c5", t0 + 1h);
    CHECK(e.take(seen(EventKind::MediaEnded, "clip"), t0 + 2h) == "c5");
}

TEST(media_streamer_restart_clears) {
    Causes c;
    restart(c, "c1", t0);
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0) == "c1");
    c.mediaPlayed("clip", "", t0);
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0 + 1s) == "");
    c.mediaPlayed("clip", "", t0 + 1s);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 1min) == "");

    restart(c, "c2", t0 + 1h);
    c.mediaPlayed("clip", "", t0 + 1h);
    c.mediaPlayed("clip", "", t0 + 1h + 1min); // the streamer plays it after a pause
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 2h) == "");

    restart(c, "c3", t0 + 3h);
    c.mediaGone("clip");
    CHECK(c.size() == 0);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 3h) == "");
    c.mediaStarted("clip", "c4", t0 + 3h);
    c.mediaStarted("clip", "", t0 + 3h);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 3h) == "");
}

TEST(media_stop_carries_stop) {
    Causes c;
    c.mediaStarted("clip", "c1", t0);
    c.expect(expected(EventKind::MediaEnded, "clip", "c2"));
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 1s) == "c2");
    c.expect(expected(EventKind::MediaEnded, "clip", "c3"));
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 3s) == "c1"); // too late for the stop
}

TEST(media_survives_drop) {
    // Nothing is told of a drop: the state goes, and the causes stay.
    Causes c;
    Settle<double> s;
    c.mediaStarted("clip", "c1", t0);
    c.expect(expectedText("txt", "hi", "c2"));
    c.moving(kMic, {50}, "c3", t0);
    CHECK(!s.put("mic", 1, 50, t0));
    s.clear();
    CHECK(s.size() == 0);
    CHECK(c.take(text("txt", "hi"), t0 + 1s) == "c2");
    CHECK(c.take(volume(50), t0 + 1s) == "c3");
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 1h) == "c1");
    c.clear();
    CHECK(c.size() == 0);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 1h) == "");
}

TEST(media_scene_switch_restart) {
    Causes c;
    c.expect(expected(EventKind::SceneChanged, "s2", "c1"));
    c.expect(expected(EventKind::MediaStarted, "clip", "c1"));
    c.expect(expected(EventKind::MediaStarted, "other", "c1"));
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0 + 1s) == "c1");
    CHECK(c.take(seen(EventKind::SceneChanged, "s2"), t0 + 1s) == "c1");
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 1h) == "c1");
    CHECK(c.take(seen(EventKind::MediaStarted, "other"), t0 + 1h) == ""); // too late
}

TEST(clock_jump) {
    Causes c;
    Settle<double> s;
    RateLimit r(kEventsPerSecond, kEventBurst);
    c.expect(expectedText("txt", "hi", "c1"));
    CHECK(!s.put("mic", 1, 2, t0 + 1h));
    // Back: it waits for no more than it would have.
    CHECK(!s.ready(t0));
    CHECK(s.ready(t0 + 500ms));
    CHECK(c.take(text("txt", "hi"), t0 - 1h) == "c1");
    const auto all = [&](MonotonicTime now) {
        int taken = 0;
        while (taken < 1000 && r.take(now)) ++taken;
        return taken;
    };
    CHECK(all(t0 + 1h) == 30 && all(t0) == 0 && all(t0 + 1h) == 0 && all(t0 + 1h + 2s) == 30);
    // Forward: once, with nothing left of what was expected.
    CHECK(s.take(t0 + 24h) && !s.take(t0 + 24h));
    CHECK(c.take(text("txt", "hi"), t0 + 24h) == "" && c.size() == 0);
    CHECK(all(t0 + 48h) == 30);
}

TEST(rate_says_when) {
    RateLimit r(kEventsPerSecond, 2);
    CHECK(r.when(t0) == t0);
    CHECK(r.take(t0) && r.when(t0) == t0 && r.take(t0) && !r.take(t0));
    const auto at = r.when(t0);
    CHECK(at > t0 + 33ms && at < t0 + 35ms && r.when(t0 + 1h) == t0 + 1h && r.take(at));
}

// The UI thread stood still, and what was raised in time is drained late, also
// after something that was raised much later.
TEST(cause_late_drain) {
    Causes c;
    c.expect(expectedText("txt", "hi", "c1"));
    c.expect(expected(EventKind::MediaStarted, "clip", "c2"));
    c.moving(kMic, {50}, "c3", t0);
    CHECK(c.take(text("txt", "typed"), t0 + 20s) == "");
    c.mediaPlayed("other", "", t0 + 20s);
    CHECK(c.take(text("txt", "hi"), t0 + 3s) == ""); // raised too late
    CHECK(c.take(text("txt", "hi"), t0 + 1s) == "c1");
    c.mediaPlayed("clip", "", t0 + 3s); // raised too late
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 4s) == "");
    c.mediaPlayed("clip", "", t0 + 1s);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 4s) == "c2");
    CHECK(c.take(volume(50), t0 + 31s) == "");
    CHECK(c.take(volume(50), t0 + 30s) == "c3");
}

// All of a group's children stand still at once, and the rate lets out 30.
TEST(cause_is_kept_while_the_rate_waits) {
    for (const int children : {120, 250}) {
        Causes c;
        for (int i = 1; i <= children; ++i) {
            Expected e = expected(EventKind::Moved, "s", "c1");
            e.holder = "group";
            e.item = i;
            c.expect(e);
        }
        Settle<int> s([&](const Settle<int>::Settled &one, MonotonicTime raised) {
            return c.take(moved(one.value, "s", 1), raised);
        });
        for (int i = 1; i <= children; ++i) CHECK(!s.put(std::to_string(i), 0, i, t0));
        RateLimit rate(kEventsPerSecond, kEventBurst);
        int told = 0, hers = 0;
        for (MonotonicTime now = t0; now < t0 + 20s; now += 10ms)
            while (s.ready(now) && rate.take(now)) {
                ++told;
                hers += s.take(now)->cause == "c1";
            }
        CHECK(told == children && hers == children);
    }
}

TEST(settled_cause_is_asked_again_after_another_put) {
    std::string cause = "c1";
    MonotonicTime asked;
    Settle<int> s([&](const Settle<int>::Settled &, MonotonicTime raised) {
        asked = raised;
        return cause;
    });
    CHECK(!s.put("a", 0, 1, t0));
    CHECK(s.ready(t0 + 3s) && asked == t0); // when it was raised, and not when it was asked
    cause = "";
    CHECK(!s.put("a", 1, 2, t0 + 3s));
    CHECK(!s.ready(t0 + 3s) && s.take(t0 + 4s)->cause.empty() && asked == t0 + 3s);
}

TEST(cause_in_call_uses_its_own) {
    Causes c;
    c.expect(expected(EventKind::StudioEnabled, "", "c1"));
    CHECK(c.take(seen(EventKind::StudioEnabled, "", "c2"), t0) == "c2");
    CHECK(c.take(seen(EventKind::StudioEnabled), t0) == "c1");
    // A settled value's cause is not read.
    Expected e = expected(EventKind::Moved, "a", "c3");
    e.holder = "group"; // and its item is any
    c.expect(e);
    Seen s = moved(7, "a", 1);
    s.cause = "c4";
    CHECK(c.take(s, t0) == "c3");
}

TEST(cause_filter_is_the_one) {
    Causes c;
    Expected e = expected(EventKind::FilterEnabled, "cam", "c1");
    e.value = "f1";
    c.expect(e);
    Seen s = seen(EventKind::FilterEnabled, "cam");
    s.filter = "f2";
    CHECK(c.take(s, t0) == "");
    s.filter = "f1";
    CHECK(c.take(s, t0) == "c1");
}

TEST(cause_expected_text_is_as_told) {
    Causes c;
    c.expect(expectedText("txt", "a\r\nb", "c1"));
    c.expect(expectedText("txt", "c", "c1"));
    CHECK(c.size() == 2); // another value is another
    CHECK(c.take(text("txt", "a\nb"), t0) == "c1" && c.take(text("txt", "c"), t0) == "c1");
}

TEST(cause_refreshed) {
    Causes c;
    c.expect(expected(EventKind::MediaStarted, "clip", "c1", t0 + 10s));
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0) == "c1");
    c.expect(expected(EventKind::MediaStarted, "clip", "c1", t0 + 2s)); // both halves again, and no sooner over
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0 + 5s) == "c1");

    // A refreshed one is the newest.
    Causes d;
    for (std::size_t i = 0; i < Causes::kMost; ++i) d.expect(expected(EventKind::Muted, std::to_string(i), "c1"));
    d.expect(expected(EventKind::Muted, "0", "c1"));
    d.expect(expected(EventKind::Muted, "more", "c1"));
    CHECK(d.take(seen(EventKind::Muted, "0"), t0) == "c1" && d.take(seen(EventKind::Muted, "1"), t0) == "");
    // But a text stays before what came after it.
    Causes e;
    e.expect(expectedText("txt", "a", "c1"));
    e.expect(expectedText("txt", "b", "c2"));
    e.expect(expectedText("txt", "a", "c1"));
    CHECK(e.take(text("txt", "b"), t0) == "c2" && e.take(text("txt", "a"), t0) == "");
}

TEST(cause_value_set_again) {
    Causes c;
    c.moving(kMic, {1}, "c1", t0);
    c.moving(kMic, {2}, "c2", t0);
    c.moving(kMic, {2}, "c2", t0);
    CHECK(c.take(volume(1), t0) == "c1"); // the one before is still it
    CHECK(c.take(volume(1), t0) == "");   // once
}

TEST(cause_place_is_compared_as_a_whole) {
    Causes c;
    const Thing thing{EventKind::Moved, "a", "group", 1};
    c.moving(thing, {1, 0, 1, 1, 0, 0, 0, 0}, "c1", t0);
    CHECK(c.take(moved(1, "a", 1), t0) == "");
    CHECK(c.take(moved(1, "a", 1), t0, {1, 0, 1}) == "");
    CHECK(c.take(moved(1, "a", 1), t0, {1, 0, 1, 1, 0, 0, 0, 0}) == "c1");
}

TEST(media_play_uses_its_own) {
    Causes c;
    c.expect(expected(EventKind::MediaStarted, "clip", "c1"));
    c.mediaPlayed("clip", "c2", t0);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0) == "c2");
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0) == "c1");

    Causes d;
    d.expect(expected(EventKind::MediaStarted, "clip", "c1"));
    d.mediaPlayed("clip", "", t0);
    d.mediaPlayed("clip", "", t0 + 1s); // the streamer's
    CHECK(d.take(seen(EventKind::MediaEnded, "clip"), t0 + 1s) == "");
}

// A start that is not hers also takes what is left of hers.
TEST(media_streamer_start_ends_a_half_used_one) {
    Causes c;
    c.expect(expected(EventKind::MediaStarted, "clip", "c1")); // by a scene, so no play comes
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0) == "c1");
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0 + 1s) == "");
    c.mediaPlayed("clip", "", t0 + 1s);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 1s) == "");

    Causes d;
    d.expect(expected(EventKind::MediaStarted, "clip", "c1")); // of a paused one, so no start comes
    d.mediaPlayed("clip", "", t0);
    d.mediaPlayed("clip", "", t0 + 1s);
    CHECK(d.take(seen(EventKind::MediaStarted, "clip"), t0 + 1s) == "");
}

TEST(media_play_is_the_newest_started) {
    Causes c;
    c.expect(expected(EventKind::MediaStarted, "clip", "c1"));
    c.expect(expected(EventKind::MediaStarted, "clip", "c2"));
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0) == "c1");
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0) == "c2");
    c.mediaPlayed("clip", "", t0);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0) == "c2");
}

TEST(media_start_ends_an_expected_stop) {
    for (const bool play : {false, true}) {
        Causes c;
        c.expect(expected(EventKind::MediaEnded, "clip", "c1"));
        c.mediaStarted("clip", "c0", t0); // her own act: the end of before may be in the queue
        CHECK(c.size() == 2);
        if (play) c.mediaPlayed("clip", "", t0);
        else CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0) == "");
        CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 1s) == "");
    }
}

// What was raised before a command is not its, however late it is drained.
TEST(cause_not_from_before_the_command) {
    Causes c;
    Expected e = expected(EventKind::MediaStarted, "clip", "c1", t0 + 12s);
    e.from = t0 + 10s;
    c.expect(e);
    c.mediaStarted("clip", "c1", t0 + 10s);
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0 + 9s) == "");
    c.mediaPlayed("clip", "", t0 + 9s);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 9500ms) == ""); // the streamer's, from before
    CHECK(c.take(seen(EventKind::MediaStarted, "clip"), t0 + 10s) == "c1");
    c.mediaPlayed("clip", "", t0 + 10s);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 1min) == "c1");

    Causes d;
    Expected out = expected(EventKind::StreamStarted, "", "c1", t0 + 40s);
    out.from = t0 + 10s;
    d.expect(out);
    CHECK(d.take(seen(EventKind::StreamStarted), t0 + 9s) == "");
    CHECK(d.take(seen(EventKind::StreamStarted), t0 + 11s) == "c1");

    // A tick of an animation does not move the start of what it expects.
    Causes a;
    Expected first = expected(EventKind::Moved, "s", "c1", t0 + 2s), next = first;
    first.from = t0;
    next.from = t0 + 1s;
    next.until = t0 + 3s;
    a.expect(first);
    a.expect(next);
    CHECK(a.take(seen(EventKind::Moved, "s"), t0 + 500ms) == "c1");

    // Her earlier command's end, drained after her next act.
    Causes b;
    b.mediaStarted("clip", "c1", t0);
    b.mediaStarted("clip", "c2", t0 + 10s);
    CHECK(b.take(seen(EventKind::MediaEnded, "clip"), t0 + 9s) == "c1");
    CHECK(b.take(seen(EventKind::MediaEnded, "clip"), t0 + 11s) == "c2");

    // The end she expects is from after the start that was there.
    Causes f;
    Expected stop = expected(EventKind::MediaEnded, "clip", "c3", t0 + 12s);
    stop.from = t0 + 10s;
    f.expect(stop);
    CHECK(f.take(seen(EventKind::MediaStarted, "clip"), t0 + 9s) == "");
    CHECK(f.take(seen(EventKind::MediaEnded, "clip"), t0 + 11s) == "c3");
}

TEST(cause_a_group_is_one) {
    Causes c;
    Expected e = expected(EventKind::Moved, "", "c1");
    e.holder = "group";
    e.stays = true;
    for (int i = 0; i < 1000; ++i) c.expect(e);
    CHECK(c.size() == 1);
    for (std::int64_t i = 1; i <= 250; ++i) CHECK(c.take(moved(i, "s" + std::to_string(i), 1), t0 + 1s) == "c1");
    const Thing thing{EventKind::Moved, "s", "group", 1};
    CHECK(c.movedBy(thing, t0 + 1s, {}) == "c1" && c.movedBy(thing, t0 + 3s, {}) == "");
    CHECK(c.movedBy(thing, When(t0 - 5s, t0 + 9s), {}) == "c1" && c.movedBy(thing, When(t0 + 3s, t0 + 9s), {}) == "");
    CHECK(c.movedBy({EventKind::Moved, "s", "other", 1}, t0, {}) == "" && c.movedBy({EventKind::VolumeChanged, "s", "group", 1}, t0, {}) == "");
    CHECK(c.take(moved(1, "s", 1), t0 + 3s) == "");
}

TEST(cause_kinds_have_their_own_room) {
    Causes c;
    c.expect(expected(EventKind::StreamStarted, "", "c1"));
    c.expect(expected(EventKind::SceneChanged, "s", "c2"));
    for (int i = 0; i < 400; ++i) {
        Expected e = expected(EventKind::Moved, "m" + std::to_string(i), "c3");
        c.expect(e);
        c.expect(expectedText("t" + std::to_string(i), "x", "c4"));
        e.kind = EventKind::MediaEnded;
        c.expect(e);
    }
    CHECK(c.size() == 3 * Causes::kMost + 2);
    CHECK(c.take(seen(EventKind::StreamStarted), t0) == "c1" && c.take(seen(EventKind::SceneChanged, "s"), t0) == "c2");
}

TEST(cause_collection_gone_keeps_outputs) {
    Causes c;
    c.expect(expected(EventKind::StreamStarted, "", "c1"));
    c.expect(expected(EventKind::SceneChanged, "s", "c2"));
    c.expect(expected(EventKind::MediaStarted, "clip", "c3"));
    c.mediaStarted("clip", "c3", t0);
    c.moving(kMic, {1}, "c3", t0);
    c.collectionGone();
    CHECK(c.size() == 1 && c.take(seen(EventKind::StreamStarted), t0) == "c1");
}

TEST(cause_the_newest_of_what_settles) {
    Causes c;
    for (const char *id : {"c1", "c2"}) {
        Expected e = expected(EventKind::Moved, "a", id);
        e.holder = "group";
        e.item = 1;
        c.expect(e);
    }
    CHECK(c.take(moved(1, "a", 5), t0) == "c2" && c.size() == 0);
}

TEST(media_watched_anew) {
    Causes c;
    c.expect(expected(EventKind::MediaStarted, "clip", "c1")); // by a scene, and no one heard it start
    CHECK(c.take(text("txt", "x"), t0 + 30s) == "");           // it ran out
    c.mediaNow("clip", true, t0 + 30s);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 2h) == "c1");
    c.mediaNow("clip", false, t0 + 2h);
    CHECK(c.size() == 0);

    Causes d; // a start was heard since, so it is not that
    d.expect(expected(EventKind::MediaStarted, "clip", "c1", t0 + 1s));
    CHECK(d.take(seen(EventKind::MediaStarted, "clip"), t0 + 5s) == "");
    d.mediaNow("clip", true, t0 + 6s);
    CHECK(d.take(seen(EventKind::MediaEnded, "clip"), t0 + 7s) == "");

    Causes e; // it is still to come
    e.expect(expected(EventKind::MediaStarted, "clip", "c1"));
    e.mediaNow("clip", false, t0 + 1s);
    e.mediaNow("clip", true, t0 + 30s);
    CHECK(e.take(seen(EventKind::MediaEnded, "clip"), t0 + 2h) == "c1");

    Causes f; // her act is later than what she may have started
    f.expect(expected(EventKind::MediaStarted, "clip", "c1"));
    f.mediaStarted("clip", "c2", t0 + 5s);
    f.mediaNow("clip", true, t0 + 6s);
    CHECK(f.take(seen(EventKind::MediaEnded, "clip"), t0 + 7s) == "c2");
    f.expect(expected(EventKind::MediaStarted, "clip", "c3"));
    f.refused("c3");
    f.mediaGone("clip");
    f.mediaNow("clip", true, t0 + 8s);
    CHECK(f.size() == 0);
}

TEST(media_past_the_most_are_one) {
    Causes c;
    Expected e = expected(EventKind::MediaStarted, "", "c1");
    e.stays = true;
    e.among = {"a", "b"};
    c.expect(e);
    CHECK(c.take(seen(EventKind::MediaStarted, "a"), t0) == "c1" && c.take(seen(EventKind::MediaStarted, "b"), t0) == "c1");
    CHECK(c.take(seen(EventKind::MediaStarted, "z"), t0) == "");
    c.mediaPlayed("b", "", t0 + 1s);
    CHECK(c.take(seen(EventKind::MediaEnded, "a"), t0 + 1h) == "c1");
    CHECK(c.take(seen(EventKind::MediaEnded, "b"), t0 + 1h) == "c1");
    CHECK(c.take(seen(EventKind::MediaStarted, "a"), t0 + 3s) == "");
}

TEST(unheard_runs_out) {
    Causes c;
    c.expect(expected(EventKind::MediaStarted, "clip", "c1"));
    CHECK(c.take(text("txt", "x"), t0 + kExpectSoon + Causes::kGrace + 1s) == "" && c.size() == 0);
    c.mediaNow("clip", true, t0 + 1h);
    CHECK(c.take(seen(EventKind::MediaEnded, "clip"), t0 + 2h) == "");
}

TEST(causes_are_bounded) {
    Causes c;
    for (int i = 0; i < 300; ++i) {
        const std::string n = std::to_string(i);
        c.expect(expectedText("t" + n, "x", "e" + n));
        c.mediaStarted("m" + n, "c" + n, t0);
        c.moving({EventKind::VolumeChanged, "v" + n, {}, 0}, {1}, "v" + n, t0);
    }
    CHECK(c.size() == 3 * Causes::kMost);
    CHECK(c.take(text("t43", "x"), t0) == "" && c.take(text("t44", "x"), t0) == "e44");
    CHECK(c.take(seen(EventKind::MediaEnded, "m43"), t0) == "" && c.take(seen(EventKind::MediaEnded, "m44"), t0) == "c44");
    c.mediaStarted("m45", "again", t0); // the newest now
    c.mediaStarted("new", "x", t0);
    c.mediaStarted("newer", "x", t0);
    CHECK(c.take(seen(EventKind::MediaEnded, "m45"), t0) == "again");
    c.expect(expected(EventKind::Muted, "x", ""));
    CHECK(c.take(seen(EventKind::Muted, "x"), t0) == "");
}
